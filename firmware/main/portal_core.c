#include "portal_core.h"
#include "totp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef HOST
static int64_t s_host_now_us;
void portal_core_host_set_time_us(int64_t now_us) { s_host_now_us = now_us; }
static int64_t now_us(void) { return s_host_now_us; }
#else
#include "esp_timer.h"
static int64_t now_us(void) { return esp_timer_get_time(); }
#endif

#define PORTAL_TIMEOUT_US    (600LL * 1000000LL)
#define PORTAL_MAX_PIN_FAILS 5u

static vault_data_t *s_vault;
static portal_save_cb_t s_on_save;
static portal_clock_cb_t s_on_clock;
static bool s_active;
static bool s_authed;
static bool s_dirty;
static bool s_stage_active;
static bool s_locked_out;
static uint16_t s_stage_orig_count;
static uint8_t s_pin_fails;
static char s_pin[8];
static char s_token[33];
static int64_t s_deadline_us;

static uint8_t rand_uniform_u8(uint8_t bound)
{
    if (bound <= 1) return 0;
    unsigned limit = 256u - (256u % bound);
    for (;;) {
        uint8_t b = 0;
        ns_csprng(&b, 1);
        if ((unsigned)b < limit) return (uint8_t)(b % bound);
    }
}

static void rand_chars(char *out, size_t n, const char *alphabet)
{
    uint8_t an = (uint8_t)strlen(alphabet);
    for (size_t i = 0; i < n; ++i) out[i] = alphabet[rand_uniform_u8(an)];
    out[n] = '\0';
}

static void copy_cstr(char *dst, size_t cap, const char *src)
{
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t n = strnlen(src, cap - 1);
    if (n > 0) memcpy(dst, src, n);
    dst[n] = '\0';
}

void portal_strip_ctrl(char *s, bool keep_nl)
{
    if (!s) return;
    size_t w = 0;
    for (size_t i = 0; s[i]; ++i) {
        unsigned char c = (unsigned char)s[i];
        if ((c >= 32 && c <= 126) || (keep_nl && c == '\n')) s[w++] = (char)c;
    }
    s[w] = '\0';
}

int portal_find_linked_totp_idx(const vault_data_t *v, const char *acct_title)
{
    if (!v || !acct_title || !acct_title[0]) return -1;
    char prefix[ENTRY_TITLE_MAX + 8];
    snprintf(prefix, sizeof prefix, "@LINK:%s", acct_title);
    size_t plen = strlen(prefix);
    for (uint16_t i = 0; i < v->count; ++i) {
        const vault_entry_t *e = &v->entries[i];
        if (!e->totp_secret[0]) continue;
        if (strncmp(e->note, prefix, plen) == 0 && (e->note[plen] == '\0' || e->note[plen] == '\n')) {
            return (int)i;
        }
    }
    return -1;
}

void portal_set_note_link(char *note, size_t cap, const char *acct_title)
{
    char tail[ENTRY_NOTE_MAX];
    tail[0] = '\0';
    if (strncmp(note, "@LINK:", 6) == 0) {
        const char *nl = strchr(note, '\n');
        if (nl) strncpy(tail, nl + 1, sizeof tail - 1);
        tail[sizeof tail - 1] = '\0';
    } else {
        strncpy(tail, note, sizeof tail - 1);
        tail[sizeof tail - 1] = '\0';
    }
    if (!acct_title || !acct_title[0]) {
        snprintf(note, cap, "%s", tail);
    } else if (tail[0]) {
        snprintf(note, cap, "@LINK:%s\n%.180s", acct_title, tail);
    } else {
        snprintf(note, cap, "@LINK:%s", acct_title);
    }
}

static void discard_stage_internal(void)
{
    if (s_stage_active && s_vault) {
        while (s_vault->count > s_stage_orig_count) {
            ns_memzero(&s_vault->entries[--s_vault->count], sizeof s_vault->entries[0]);
        }
        s_stage_active = false;
        s_dirty = false;
    }
}

static void json_escape(const char *src, char *dst, size_t cap)
{
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 3 < cap; ++i) {
        char c = src[i];
        if (c == '"' || c == '\\') { dst[j++] = '\\'; dst[j++] = c; }
        else if ((unsigned char)c >= 32) dst[j++] = c;
    }
    dst[j] = '\0';
}

static void touch_deadline(void)
{
    s_deadline_us = now_us() + PORTAL_TIMEOUT_US;
}

bool portal_core_start(vault_data_t *vault,
                       portal_save_cb_t on_save,
                       portal_clock_cb_t on_clock)
{
    if (!vault) return false;
    s_vault = vault;
    s_on_save = on_save;
    s_on_clock = on_clock;
    s_active = true;
    s_authed = false;
    s_dirty = false;
    s_stage_active = false;
    s_locked_out = false;
    s_stage_orig_count = 0;
    s_pin_fails = 0;
    rand_chars(s_pin, 6, "0123456789");
    rand_chars(s_token, 32, "0123456789abcdef");
    touch_deadline();
    return true;
}

void portal_core_stop(void)
{
    if (!s_active && !s_vault) return;
    discard_stage_internal();
    s_active = false;
    s_authed = false;
    s_locked_out = false;
    s_stage_orig_count = 0;
    s_pin_fails = 0;
    ns_memzero(s_pin, sizeof s_pin);
    ns_memzero(s_token, sizeof s_token);
    s_vault = NULL;
    s_on_save = NULL;
    s_on_clock = NULL;
}

bool portal_core_tick(void)
{
    if (!s_active) return false;
    if (s_locked_out) return true;
    return now_us() >= s_deadline_us;
}

int portal_core_auth(const char *pin, char out_tok[33])
{
    if (!s_active || s_locked_out) return 423;
    if (pin && strlen(pin) == 6 && ns_ct_eq(pin, s_pin, 6)) {
        s_pin_fails = 0;
        s_authed = true;
        touch_deadline();
        if (out_tok) memcpy(out_tok, s_token, 33);
        return 0;
    }
    ++s_pin_fails;
    if (s_pin_fails >= PORTAL_MAX_PIN_FAILS) {
        s_locked_out = true;
        return 423;
    }
    return 403;
}

bool portal_core_check_tok(const char *tok)
{
    if (!s_active || !s_authed || !tok) return false;
    if (strlen(tok) != 32 || strlen(s_token) != 32) return false;
    return ns_ct_eq(tok, s_token, 32);
}

bool portal_core_take_dirty(void)
{
    bool d = s_dirty;
    s_dirty = false;
    return d;
}

void portal_core_get_info(portal_core_info_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    out->active = s_active;
    out->authed = s_authed;
    out->dirty = s_dirty;
    out->staging = s_stage_active;
    if (!s_active) return;
    copy_cstr(out->pin, sizeof out->pin, s_pin);
    int64_t rem = (s_deadline_us - now_us()) / 1000000LL;
    out->rem_sec = rem > 0 ? (uint32_t)rem : 0;
}

uint16_t portal_core_count(void)
{
    return (s_active && s_vault) ? s_vault->count : 0;
}

bool portal_core_format_item_json(uint16_t idx, char *out, size_t cap)
{
    if (!s_active || !s_vault || !out || cap == 0 || idx >= s_vault->count) return false;
    const vault_entry_t *e = &s_vault->entries[idx];
    char t[80], u[140];
    json_escape(e->title, t, sizeof t);
    json_escape(e->username, u, sizeof u);
    bool has_t = (e->totp_secret[0] != '\0') || (portal_find_linked_totp_idx(s_vault, e->title) >= 0);
    int n = snprintf(out, cap,
                     "{\"i\":%u,\"type\":%u,\"fav\":%d,\"title\":\"%s\",\"user\":\"%s\",\"has_totp\":%d,\"alg\":%u,\"dig\":%u,\"per\":%u}",
                     (unsigned)idx, (unsigned)e->type, (e->flags & ENTRY_FLAG_FAV) ? 1 : 0,
                     t, u, has_t ? 1 : 0, (unsigned)e->totp_alg,
                     (unsigned)(e->totp_digits ? e->totp_digits : 6),
                     (unsigned)(e->totp_period ? e->totp_period : 30));
    return n > 0 && (size_t)n < cap;
}

const char *portal_core_entry(const char *tok, const portal_entry_req_t *req, bool *out_ok)
{
    if (out_ok) *out_ok = false;
    if (!portal_core_check_tok(tok) || !s_vault || !req) return "auth";

    vault_entry_t *e = (vault_entry_t *)calloc(1, sizeof *e);
    if (!e) return "oom";

    e->type = (uint8_t)((req->type >= 0 && req->type <= 2) ? req->type : 0);
    e->totp_alg = (uint8_t)((req->alg >= 0 && req->alg <= 2) ? req->alg : 0);
    e->totp_digits = (req->digits == 8) ? 8 : 6;
    e->totp_period = (req->period == 60) ? 60 : 30;
    if (req->fav) e->flags |= ENTRY_FLAG_FAV;

    copy_cstr(e->title, sizeof e->title, req->title);
    copy_cstr(e->username, sizeof e->username, req->user);
    copy_cstr(e->password, sizeof e->password, req->pass);
    copy_cstr(e->note, sizeof e->note, req->note);

    char raw_totp[164];
    copy_cstr(raw_totp, sizeof raw_totp, req->raw_totp);
    portal_strip_ctrl(raw_totp, false);
    portal_strip_ctrl(e->title, false);
    portal_strip_ctrl(e->username, false);
    portal_strip_ctrl(e->password, false);
    portal_strip_ctrl(e->note, true);

    const char *ret = NULL;
    if (!e->title[0]) {
        ret = "title required";
    } else if (req->stage && req->idx != -1) {
        ret = "stage add only";
    } else if (req->idx < -1 || req->idx >= (int)s_vault->count) {
        ret = "invalid idx";
    } else if (strlen(raw_totp) >= ENTRY_TOTP_MAX) {
        ret = "totp too long";
    } else {
        if (raw_totp[0]) {
            uint8_t dec[64];
            if (totp_base32_decode(raw_totp, dec, sizeof dec) <= 0) {
                ns_memzero(dec, sizeof dec);
                ret = "invalid base32";
            } else {
                ns_memzero(dec, sizeof dec);
                copy_cstr(e->totp_secret, sizeof e->totp_secret, raw_totp);
                e->flags |= ENTRY_FLAG_HAS_TOTP;
            }
        }
    }
    ns_memzero(raw_totp, sizeof raw_totp);
    if (ret) {
        ns_memzero(e, sizeof *e);
        free(e);
        return ret;
    }

    bool is_edit = (req->idx >= 0);
    bool need_save = false;
    bool staged_ok = false;
    vault_entry_t *backup_e = (vault_entry_t *)calloc(1, sizeof *backup_e);
    vault_entry_t *backup_t = (vault_entry_t *)calloc(1, sizeof *backup_t);
    uint16_t orig_count = s_vault->count;
    int linked_idx = -1;
    int backup_t_idx = -1;
    char old_title[ENTRY_TITLE_MAX] = {0};

    if (!backup_e || !backup_t) {
        ret = "oom";
    } else if (is_edit && ((s_vault->entries[req->idx].type == ENTRY_TOTP_ONLY) != (e->type == ENTRY_TOTP_ONLY))) {
        ret = "cannot switch 2fa type";
    } else if (e->type == ENTRY_TOTP_ONLY) {
        if (is_edit) {
            *backup_e = s_vault->entries[req->idx];
            if (!e->totp_secret[0]) memcpy(e->totp_secret, backup_e->totp_secret, sizeof e->totp_secret);
            if (!e->note[0]) memcpy(e->note, backup_e->note, sizeof e->note);
            if (!e->totp_secret[0]) {
                ret = "totp key required";
            } else {
                e->layout_ovr = backup_e->layout_ovr;
                e->cadence_ovr = backup_e->cadence_ovr;
                e->flags |= ENTRY_FLAG_HAS_TOTP;
                s_vault->entries[req->idx] = *e;
                need_save = true;
            }
        } else if (!e->totp_secret[0]) {
            ret = "totp key required";
        } else if (s_vault->count >= VAULT_MAX_ENTRIES) {
            ret = "vault full";
        } else {
            if (req->stage && !s_stage_active) {
                s_stage_orig_count = s_vault->count;
                s_stage_active = true;
            }
            s_vault->entries[s_vault->count++] = *e;
            if (req->stage) { staged_ok = true; s_dirty = true; }
            else need_save = true;
        }
    } else {
        bool need_totp = (e->totp_secret[0] != '\0');
        if (is_edit) {
            copy_cstr(old_title, sizeof old_title, s_vault->entries[req->idx].title);
            linked_idx = portal_find_linked_totp_idx(s_vault, old_title);
        }
        int add_slots = (is_edit ? 0 : 1) + ((need_totp && linked_idx < 0) ? 1 : 0);
        if (s_vault->count + add_slots > (int)VAULT_MAX_ENTRIES) {
            ret = "vault full";
        } else {
            if (req->stage && !s_stage_active) {
                s_stage_orig_count = s_vault->count;
                s_stage_active = true;
            }
            if (is_edit) {
                *backup_e = s_vault->entries[req->idx];
                if (!e->password[0]) memcpy(e->password, backup_e->password, sizeof e->password);
                if (!e->note[0]) memcpy(e->note, backup_e->note, sizeof e->note);
                e->layout_ovr = backup_e->layout_ovr;
                e->cadence_ovr = backup_e->cadence_ovr;
            }
            vault_entry_t *te = NULL;
            if (need_totp || (is_edit && linked_idx >= 0 && strcmp(old_title, e->title) != 0)) {
                if (linked_idx >= 0) {
                    *backup_t = s_vault->entries[linked_idx];
                    backup_t_idx = linked_idx;
                    te = &s_vault->entries[linked_idx];
                } else if (need_totp) {
                    te = &s_vault->entries[s_vault->count++];
                    memset(te, 0, sizeof *te);
                    te->type = ENTRY_TOTP_ONLY;
                }
                if (te) {
                    if (need_totp) {
                        te->flags |= ENTRY_FLAG_HAS_TOTP;
                        te->totp_alg = e->totp_alg;
                        te->totp_digits = e->totp_digits;
                        te->totp_period = e->totp_period;
                        copy_cstr(te->title, sizeof te->title, e->title);
                        copy_cstr(te->username, sizeof te->username, e->username);
                        copy_cstr(te->totp_secret, sizeof te->totp_secret, e->totp_secret);
                    }
                    portal_set_note_link(te->note, sizeof te->note, e->title);
                }
            }
            if (is_edit && !need_totp && backup_e->totp_secret[0]) {
                memcpy(e->totp_secret, backup_e->totp_secret, sizeof e->totp_secret);
                e->totp_alg = backup_e->totp_alg;
                e->totp_digits = backup_e->totp_digits;
                e->totp_period = backup_e->totp_period;
                e->flags |= ENTRY_FLAG_HAS_TOTP;
            } else {
                ns_memzero(e->totp_secret, sizeof e->totp_secret);
                e->flags &= (uint8_t)~ENTRY_FLAG_HAS_TOTP;
            }
            if (is_edit) s_vault->entries[req->idx] = *e;
            else s_vault->entries[s_vault->count++] = *e;
            if (req->stage) { staged_ok = true; s_dirty = true; }
            else need_save = true;
        }
    }

    if (staged_ok) {
        touch_deadline();
        if (out_ok) *out_ok = true;
        ret = "STAGED";
    } else if (need_save) {
        touch_deadline();
        bool saved_ok = s_on_save ? s_on_save() : false;
        if (saved_ok) {
            s_stage_active = false;
            s_dirty = false;
            if (out_ok) *out_ok = true;
            ret = "OK";
        } else {
            while (s_vault->count > orig_count) {
                ns_memzero(&s_vault->entries[--s_vault->count], sizeof s_vault->entries[0]);
            }
            if (is_edit && req->idx < orig_count && backup_e) s_vault->entries[req->idx] = *backup_e;
            if (backup_t_idx >= 0 && backup_t_idx < orig_count && backup_t) {
                s_vault->entries[backup_t_idx] = *backup_t;
            }
            s_dirty = s_stage_active;
            ret = "save_fail";
        }
    }

    if (backup_e) { ns_memzero(backup_e, sizeof *backup_e); free(backup_e); }
    if (backup_t) { ns_memzero(backup_t, sizeof *backup_t); free(backup_t); }
    ns_memzero(e, sizeof *e);
    free(e);
    return ret ? ret : "err";
}

const char *portal_core_commit(const char *tok, bool *out_ok)
{
    if (out_ok) *out_ok = false;
    if (!portal_core_check_tok(tok) || !s_vault) return "auth";
    if (!s_stage_active && !s_dirty) {
        if (out_ok) *out_ok = true;
        return "OK";
    }
    bool had_stage = s_stage_active;
    uint16_t orig = s_stage_orig_count;
    touch_deadline();
    bool ok = s_on_save ? s_on_save() : false;
    if (!ok && had_stage) {
        while (s_vault->count > orig) {
            ns_memzero(&s_vault->entries[--s_vault->count], sizeof s_vault->entries[0]);
        }
    }
    if (ok || had_stage) s_stage_active = false;
    s_dirty = (!ok && !had_stage);
    if (out_ok) *out_ok = ok;
    return ok ? "OK" : "save_fail";
}

const char *portal_core_discard(const char *tok, bool *out_ok)
{
    if (out_ok) *out_ok = false;
    if (!portal_core_check_tok(tok) || !s_vault) return "auth";
    discard_stage_internal();
    touch_deadline();
    if (out_ok) *out_ok = true;
    return "OK";
}

const char *portal_core_del(const char *tok, int idx, bool *out_ok)
{
    if (out_ok) *out_ok = false;
    if (!portal_core_check_tok(tok) || !s_vault) return "auth";
    if (idx < 0 || idx >= (int)s_vault->count) return "range";
    vault_entry_t *saved_e = (vault_entry_t *)malloc(sizeof *saved_e);
    if (!saved_e) return "oom";
    *saved_e = s_vault->entries[idx];
    uint16_t orig_count = s_vault->count;
    for (int i = idx; i + 1 < s_vault->count; ++i) s_vault->entries[i] = s_vault->entries[i + 1];
    --s_vault->count;
    ns_memzero(&s_vault->entries[s_vault->count], sizeof s_vault->entries[0]);
    touch_deadline();
    bool ok = s_on_save ? s_on_save() : false;
    if (ok) {
        s_stage_active = false;
        s_dirty = false;
    } else {
        for (int i = orig_count - 1; i > idx; --i) s_vault->entries[i] = s_vault->entries[i - 1];
        s_vault->entries[idx] = *saved_e;
        s_vault->count = orig_count;
        s_dirty = false;
    }
    ns_memzero(saved_e, sizeof *saved_e);
    free(saved_e);
    if (out_ok) *out_ok = ok;
    return ok ? "OK" : "save_fail";
}

const char *portal_core_time(const char *tok, uint64_t utc, bool *out_ok)
{
    if (out_ok) *out_ok = false;
    if (!portal_core_check_tok(tok)) return "auth";
    if (utc < 1767225600ULL || utc >= 4102444800ULL) return "range";
    touch_deadline();
    if (s_on_clock) s_on_clock(utc);
    if (out_ok) *out_ok = true;
    return "OK";
}
