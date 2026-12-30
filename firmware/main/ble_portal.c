#include "ble_portal.h"
#include "hid_ble.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "freertos/task.h"

#define BLE_FRAME_VER       0x10u
#define BLE_KIND_CMD        0x01u
#define BLE_KIND_RSP        0x02u
#define BLE_FLAG_FIRST      0x01u
#define BLE_FLAG_LAST       0x02u
#define BLE_FLAG_ABORT      0x04u
#define BLE_RX_MAX          2048u

static portMUX_TYPE s_rx_lock = portMUX_INITIALIZER_UNLOCKED;
static char s_rx_buf[BLE_RX_MAX];
static size_t s_rx_len;
static uint8_t s_rx_seq;
static uint8_t s_rx_next_frag;
static bool s_rx_in_prog;
static volatile bool s_cmd_ready;
static volatile uint8_t s_cmd_seq;
static char s_cmd_buf[BLE_RX_MAX];
static size_t s_cmd_len;
static volatile bool s_disc_flag;

static volatile bool s_active;
static bool s_stop_after_reply;
static ble_portal_stop_cb_t s_on_stop;
static uint32_t s_rx_cmds;
static uint32_t s_tx_frames;
static uint32_t s_tx_err;

static void clear_rx_locked(void)
{
    ns_memzero(s_rx_buf, sizeof s_rx_buf);
    s_rx_len = 0;
    s_rx_next_frag = 0;
    s_rx_in_prog = false;
}

/* Runs in NimBLE host task (4 KB stack): ONLY validates 4-byte framing & copies into static buffer. */
static void on_ble_rx(const uint8_t *data, size_t len)
{
    if (!data || len == 0) {
        portENTER_CRITICAL(&s_rx_lock);
        clear_rx_locked();
        portEXIT_CRITICAL(&s_rx_lock);
        if (s_active) s_disc_flag = true;
        return;
    }
    if (!s_active || len < 4) return;
    uint8_t ver_kind = data[0];
    uint8_t flags = data[1];
    uint8_t seq = data[2];
    uint8_t frag = data[3];
    const uint8_t *pay = data + 4;
    size_t plen = len - 4;

    if ((ver_kind & 0xF0u) != BLE_FRAME_VER || (ver_kind & 0x0Fu) != BLE_KIND_CMD) return;

    portENTER_CRITICAL(&s_rx_lock);
    if (flags & BLE_FLAG_ABORT) {
        clear_rx_locked();
        portEXIT_CRITICAL(&s_rx_lock);
        return;
    }
    if (s_cmd_ready) {
        /* Main task is still executing previous command; drop cleanly rather than corrupting buffer. */
        portEXIT_CRITICAL(&s_rx_lock);
        ++s_tx_err;
        return;
    }
    if (flags & BLE_FLAG_FIRST) {
        clear_rx_locked();
        if (frag != 0) {
            portEXIT_CRITICAL(&s_rx_lock);
            return;
        }
        s_rx_seq = seq;
        s_rx_next_frag = 0;
        s_rx_in_prog = true;
    }
    if (!s_rx_in_prog || seq != s_rx_seq || frag != s_rx_next_frag) {
        clear_rx_locked();
        portEXIT_CRITICAL(&s_rx_lock);
        return;
    }
    if (s_rx_len + plen >= BLE_RX_MAX) {
        clear_rx_locked();
        portEXIT_CRITICAL(&s_rx_lock);
        ++s_tx_err;
        return;
    }
    if (plen > 0) {
        memcpy(s_rx_buf + s_rx_len, pay, plen);
        s_rx_len += plen;
    }
    ++s_rx_next_frag;
    if (flags & BLE_FLAG_LAST) {
        s_rx_buf[s_rx_len] = '\0';
        memcpy(s_cmd_buf, s_rx_buf, s_rx_len + 1);
        s_cmd_len = s_rx_len;
        s_cmd_seq = s_rx_seq;
        s_cmd_ready = true;
        clear_rx_locked();
    }
    portEXIT_CRITICAL(&s_rx_lock);
}

static size_t tx_payload_cap(void)
{
    uint16_t mtu = hid_ble_sync_mtu();
    if (mtu < 23) mtu = 23;
    size_t att_pay = (size_t)mtu - 3u;
    if (att_pay > 244u) att_pay = 244u;
    return att_pay > 4u ? (att_pay - 4u) : 16u;
}

static bool send_framed(uint8_t seq, const char *json, size_t len)
{
    size_t cap = tx_payload_cap();
    uint8_t pkt[244];
    size_t off = 0;
    uint8_t frag = 0;
    do {
        size_t take = len - off;
        if (take > cap) take = cap;
        uint8_t flags = 0;
        if (frag == 0) flags |= BLE_FLAG_FIRST;
        if (off + take >= len) flags |= BLE_FLAG_LAST;
        pkt[0] = (uint8_t)(BLE_FRAME_VER | BLE_KIND_RSP);
        pkt[1] = flags;
        pkt[2] = seq;
        pkt[3] = frag;
        if (take > 0) memcpy(pkt + 4, json + off, take);
        if (!hid_ble_sync_notify(pkt, 4u + take)) {
            ++s_tx_err;
            return false;
        }
        ++s_tx_frames;
        off += take;
        ++frag;
    } while (off < len);
    return true;
}

static void send_str_rsp(uint8_t seq, const char *json)
{
    (void)send_framed(seq, json, strlen(json));
}

static void send_err_rsp(uint8_t seq, const char *err, int code)
{
    char buf[128];
    snprintf(buf, sizeof buf, "{\"ok\":0,\"code\":%d,\"err\":\"%.60s\"}", code, err ? err : "err");
    send_str_rsp(seq, buf);
}

/* Minimal zero-malloc flat JSON extractor (supports string escapes, ints, uint64, bool). */
static const char *find_json_val(const char *json, const char *key)
{
    size_t kl = strlen(key);
    const char *p = json;
    while ((p = strchr(p, '"')) != NULL) {
        ++p;
        if (strncmp(p, key, kl) == 0 && p[kl] == '"') {
            const char *q = p + kl + 1;
            while (*q && isspace((unsigned char)*q)) ++q;
            if (*q == ':') {
                ++q;
                while (*q && isspace((unsigned char)*q)) ++q;
                return q;
            }
        }
        /* Skip rest of string token cleanly */
        while (*p && *p != '"') {
            if (*p == '\\' && p[1]) ++p;
            ++p;
        }
        if (*p == '"') ++p;
    }
    return NULL;
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static bool json_get_str(const char *json, const char *key, char *out, size_t cap)
{
    if (!out || cap == 0) return false;
    out[0] = '\0';
    const char *v = find_json_val(json, key);
    if (!v || *v != '"') return false;
    ++v;
    size_t j = 0;
    while (*v && *v != '"' && j + 1 < cap) {
        if (*v == '\\' && v[1]) {
            ++v;
            char c = *v;
            if (c == 'n') out[j++] = '\n';
            else if (c == 'r') out[j++] = '\r';
            else if (c == 't') out[j++] = '\t';
            else if (c == 'u' && v[1] && v[2] && v[3] && v[4]) {
                int a = hex_nibble(v[1]), b = hex_nibble(v[2]),
                    c1 = hex_nibble(v[3]), d = hex_nibble(v[4]);
                if (a >= 0 && b >= 0 && c1 >= 0 && d >= 0) {
                    uint16_t cp = (uint16_t)((a << 12) | (b << 8) | (c1 << 4) | d);
                    out[j++] = (cp >= 32 && cp <= 126) ? (char)cp : '?';
                }
                v += 4;
            } else {
                out[j++] = c;
            }
        } else {
            out[j++] = *v;
        }
        ++v;
    }
    out[j] = '\0';
    return true;
}

static bool json_get_i64(const char *json, const char *key, int64_t *out)
{
    const char *v = find_json_val(json, key);
    if (!v || !out) return false;
    if (*v == 't') { *out = 1; return true; }
    if (*v == 'f') { *out = 0; return true; }
    char *endp = NULL;
    long long val = strtoll(v, &endp, 10);
    if (endp == v) return false;
    *out = (int64_t)val;
    return true;
}

static void exec_cmd(uint8_t seq, const char *json)
{
    char cmd[16] = {0};
    char tok[48] = {0};
    if (!json_get_str(json, "c", cmd, sizeof cmd)) {
        send_err_rsp(seq, "bad cmd", 400);
        return;
    }
    ++s_rx_cmds;

    if (strcmp(cmd, "AUTH") == 0) {
        char pin[16] = {0};
        char out_tok[33] = {0};
        (void)json_get_str(json, "pin", pin, sizeof pin);
        int rc = portal_core_auth(pin, out_tok);
        ns_memzero(pin, sizeof pin);
        if (rc != 0) {
            vTaskDelay(pdMS_TO_TICKS(600));
            send_err_rsp(seq, rc == 423 ? "locked" : "wrong pin", rc);
            if (rc == 423) s_stop_after_reply = true;
            return;
        }
        char rsp[160];
        snprintf(rsp, sizeof rsp,
                 "{\"ok\":1,\"tok\":\"%s\",\"max\":%u,\"count\":%u,\"mtu\":%u}",
                 out_tok, (unsigned)VAULT_MAX_ENTRIES, (unsigned)portal_core_count(),
                 (unsigned)hid_ble_sync_mtu());
        ns_memzero(out_tok, sizeof out_tok);
        send_str_rsp(seq, rsp);
        ns_memzero(rsp, sizeof rsp);
        return;
    }

    (void)json_get_str(json, "tok", tok, sizeof tok);
    if (!portal_core_check_tok(tok)) {
        ns_memzero(tok, sizeof tok);
        send_err_rsp(seq, "auth", 401);
        return;
    }

    if (strcmp(cmd, "TIME") == 0) {
        int64_t utc = 0;
        bool ok = false;
        if (!json_get_i64(json, "utc", &utc) || utc <= 0) {
            send_err_rsp(seq, "range", 400);
        } else {
            const char *msg = portal_core_time(tok, (uint64_t)utc, &ok);
            if (ok) send_str_rsp(seq, "{\"ok\":1,\"st\":\"OK\"}");
            else send_err_rsp(seq, msg, 400);
        }
    } else if (strcmp(cmd, "LIST") == 0) {
        uint16_t cnt = portal_core_count();
        char hdr[80];
        snprintf(hdr, sizeof hdr, "{\"ok\":1,\"t\":\"h\",\"max\":%u,\"count\":%u}",
                 (unsigned)VAULT_MAX_ENTRIES, (unsigned)cnt);
        send_str_rsp(seq, hdr);
        for (uint16_t i = 0; i < cnt; ++i) {
            char item[360];
            char row[400];
            if (!portal_core_format_item_json(i, item, sizeof item)) break;
            snprintf(row, sizeof row, "{\"ok\":1,\"t\":\"i\",\"d\":%s}", item);
            if (!send_framed(seq, row, strlen(row))) break;
            vTaskDelay(pdMS_TO_TICKS(6)); /* smooth pacing for iOS Bluefy notifications */
        }
        send_str_rsp(seq, "{\"ok\":1,\"t\":\"e\"}");
    } else if (strcmp(cmd, "ENTRY") == 0) {
        portal_entry_req_t *req = (portal_entry_req_t *)calloc(1, sizeof *req);
        if (!req) {
            send_err_rsp(seq, "oom", 500);
        } else {
            int64_t iv = 0;
            if (json_get_i64(json, "stage", &iv)) req->stage = (iv != 0);
            req->idx = -1;
            if (json_get_i64(json, "idx", &iv)) req->idx = (int)iv;
            if (json_get_i64(json, "type", &iv)) req->type = (int)iv;
            if (json_get_i64(json, "alg", &iv)) req->alg = (int)iv;
            req->digits = 6;
            if (json_get_i64(json, "dig", &iv)) req->digits = (int)iv;
            req->period = 30;
            if (json_get_i64(json, "per", &iv)) req->period = (int)iv;
            if (json_get_i64(json, "fav", &iv)) req->fav = (iv != 0);
            (void)json_get_str(json, "title", req->title, sizeof req->title);
            (void)json_get_str(json, "user", req->user, sizeof req->user);
            (void)json_get_str(json, "pass", req->pass, sizeof req->pass);
            (void)json_get_str(json, "totp", req->raw_totp, sizeof req->raw_totp);
            (void)json_get_str(json, "note", req->note, sizeof req->note);
            bool ok = false;
            const char *st = portal_core_entry(tok, req, &ok);
            ns_memzero(req, sizeof *req);
            free(req);
            if (ok) {
                char rsp[64];
                snprintf(rsp, sizeof rsp, "{\"ok\":1,\"st\":\"%s\"}", st);
                send_str_rsp(seq, rsp);
            } else {
                send_err_rsp(seq, st, strcmp(st, "save_fail") == 0 ? 500 : 400);
            }
        }
    } else if (strcmp(cmd, "COMMIT") == 0) {
        bool ok = false;
        const char *st = portal_core_commit(tok, &ok);
        if (ok) send_str_rsp(seq, "{\"ok\":1,\"st\":\"OK\"}");
        else send_err_rsp(seq, st, 500);
    } else if (strcmp(cmd, "DISCARD") == 0) {
        bool ok = false;
        (void)portal_core_discard(tok, &ok);
        send_str_rsp(seq, "{\"ok\":1,\"st\":\"OK\"}");
    } else if (strcmp(cmd, "DEL") == 0) {
        int64_t iv = -1;
        bool ok = false;
        if (!json_get_i64(json, "idx", &iv)) {
            send_err_rsp(seq, "idx", 400);
        } else {
            const char *st = portal_core_del(tok, (int)iv, &ok);
            if (ok) send_str_rsp(seq, "{\"ok\":1,\"st\":\"OK\"}");
            else send_err_rsp(seq, st, strcmp(st, "save_fail") == 0 ? 500 : 400);
        }
    } else if (strcmp(cmd, "STOP") == 0) {
        send_str_rsp(seq, "{\"ok\":1,\"st\":\"BYE\"}");
        s_stop_after_reply = true;
    } else {
        send_err_rsp(seq, "unknown", 400);
    }
    ns_memzero(tok, sizeof tok);
}

bool ble_portal_start(vault_data_t *main_vault,
                      portal_save_cb_t on_save_main,
                      portal_clock_cb_t on_clock,
                      ble_portal_stop_cb_t on_stop)
{
    if (s_active) return true;
    if (!main_vault) return false;
    if (!portal_core_start(main_vault, on_save_main, on_clock)) return false;

    portENTER_CRITICAL(&s_rx_lock);
    clear_rx_locked();
    ns_memzero(s_cmd_buf, sizeof s_cmd_buf);
    s_cmd_len = 0;
    s_cmd_ready = false;
    portEXIT_CRITICAL(&s_rx_lock);

    s_disc_flag = false;
    s_stop_after_reply = false;
    s_on_stop = on_stop;
    s_rx_cmds = 0;
    s_tx_frames = 0;
    s_tx_err = 0;
    s_active = true;

    if (!hid_ble_sync_set_active(true, on_ble_rx)) {
        s_active = false;
        portal_core_stop();
        return false;
    }
    return true;
}

void ble_portal_stop(void)
{
    if (!s_active) return;
    s_active = false;
    (void)hid_ble_sync_set_active(false, NULL);
    portENTER_CRITICAL(&s_rx_lock);
    clear_rx_locked();
    ns_memzero(s_cmd_buf, sizeof s_cmd_buf);
    s_cmd_len = 0;
    s_cmd_ready = false;
    portEXIT_CRITICAL(&s_rx_lock);
    s_disc_flag = false;
    s_stop_after_reply = false;
    portal_core_stop();
    s_on_stop = NULL;
}

void ble_portal_tick(void)
{
    if (!s_active) return;
    if (s_cmd_ready) {
        char local_cmd[BLE_RX_MAX];
        uint8_t seq = 0;
        portENTER_CRITICAL(&s_rx_lock);
        memcpy(local_cmd, s_cmd_buf, s_cmd_len + 1);
        seq = s_cmd_seq;
        ns_memzero(s_cmd_buf, sizeof s_cmd_buf);
        s_cmd_len = 0;
        s_cmd_ready = false;
        portEXIT_CRITICAL(&s_rx_lock);
        exec_cmd(seq, local_cmd);
        ns_memzero(local_cmd, sizeof local_cmd);
    }
    if (s_stop_after_reply || s_disc_flag || portal_core_tick()) {
        ble_portal_stop_cb_t cb = s_on_stop;
        ble_portal_stop();
        if (cb) cb();
    }
}

void ble_portal_get_info(ble_portal_info_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    out->active = s_active;
    out->subscribed = hid_ble_sync_subscribed();
    out->mtu = hid_ble_sync_mtu();
    if (!s_active) return;
    portal_core_info_t ci;
    portal_core_get_info(&ci);
    out->client_authed = ci.authed;
    out->rem_sec = ci.rem_sec;
    strncpy(out->pin, ci.pin, sizeof out->pin - 1);
    snprintf(out->diag, sizeof out->diag, "MTU%u S%u R%u T%u E%u",
             (unsigned)out->mtu, out->subscribed ? 1u : 0u,
             (unsigned)(s_rx_cmds % 100u), (unsigned)(s_tx_frames % 1000u),
             (unsigned)(s_tx_err % 100u));
}

bool ble_portal_take_dirty(void)
{
    return portal_core_take_dirty();
}
