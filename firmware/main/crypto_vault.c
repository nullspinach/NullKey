#include "crypto_vault.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef HOST
#include <unistd.h>
#include "esp_random.h"
#else
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#include <io.h>
#else
#include <unistd.h>
#endif
#endif

#include "mbedtls/gcm.h"
#include "mbedtls/md.h"
#include "mbedtls/pkcs5.h"

static const char *const DICEWARE_WORDS[512] = {
#include "diceware.inc"
};

void ns_memzero(void *ptr, size_t len)
{
    if (!ptr || len == 0) return;
    volatile uint8_t *p = (volatile uint8_t *)ptr;
    while (len--) *p++ = 0;
}

bool ns_ct_eq(const void *a, const void *b, size_t len)
{
    const volatile uint8_t *x = (const volatile uint8_t *)a;
    const volatile uint8_t *y = (const volatile uint8_t *)b;
    uint8_t diff = 0;
    for (size_t i = 0; i < len; ++i) diff |= (uint8_t)(x[i] ^ y[i]);
    return diff == 0;
}

#ifndef HOST
static void wr_u64(uint8_t *p, uint64_t v);
static uint8_t s_drbg_key[32];
static uint64_t s_drbg_ctr;
static bool s_drbg_seeded;
#endif

void ns_csprng_seed(const uint8_t *entropy, size_t len)
{
#ifndef HOST
    if (!entropy || len == 0) return;
    const mbedtls_md_info_t *info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (!info) return;
    uint8_t next[32];
    mbedtls_md_context_t ctx;
    mbedtls_md_init(&ctx);
    if (mbedtls_md_setup(&ctx, info, 0) == 0 &&
        mbedtls_md_starts(&ctx) == 0 &&
        mbedtls_md_update(&ctx, s_drbg_key, sizeof s_drbg_key) == 0 &&
        mbedtls_md_update(&ctx, entropy, len) == 0 &&
        mbedtls_md_finish(&ctx, next) == 0) {
        memcpy(s_drbg_key, next, sizeof s_drbg_key);
        s_drbg_seeded = true;
    }
    mbedtls_md_free(&ctx);
    ns_memzero(next, sizeof next);
#else
    (void)entropy; (void)len;
#endif
}

void ns_csprng(uint8_t *out, size_t len)
{
    if (!out || len == 0) return;
#ifndef HOST
    /* Mix hardware esp_fill_random() with SHA-256 CTR-DRBG seeded while bootloader_random was active */
    const mbedtls_md_info_t *info = s_drbg_seeded ? mbedtls_md_info_from_type(MBEDTLS_MD_SHA256) : NULL;
    if (!info) {
        esp_fill_random(out, len);
        return;
    }
    uint8_t hw[32], digest[32];
    size_t off = 0;
    while (off < len) {
        esp_fill_random(hw, sizeof hw);
        uint64_t c = ++s_drbg_ctr;
        uint8_t ctr_b[8];
        wr_u64(ctr_b, c);
        mbedtls_md_context_t ctx;
        mbedtls_md_init(&ctx);
        if (mbedtls_md_setup(&ctx, info, 0) == 0 &&
            mbedtls_md_starts(&ctx) == 0 &&
            mbedtls_md_update(&ctx, s_drbg_key, sizeof s_drbg_key) == 0 &&
            mbedtls_md_update(&ctx, hw, sizeof hw) == 0 &&
            mbedtls_md_update(&ctx, ctr_b, sizeof ctr_b) == 0 &&
            mbedtls_md_finish(&ctx, digest) == 0) {
            size_t take = len - off;
            if (take > 32) take = 32;
            memcpy(out + off, digest, take);
            off += take;
            /* Ratchet state forward for backtracking resistance */
            if (mbedtls_md_starts(&ctx) == 0 &&
                mbedtls_md_update(&ctx, s_drbg_key, sizeof s_drbg_key) == 0 &&
                mbedtls_md_update(&ctx, digest, sizeof digest) == 0 &&
                mbedtls_md_finish(&ctx, s_drbg_key) != 0) {
                /* keep prior key */
            }
        } else {
            mbedtls_md_free(&ctx);
            esp_fill_random(out + off, len - off);
            break;
        }
        mbedtls_md_free(&ctx);
    }
    ns_memzero(hw, sizeof hw);
    ns_memzero(digest, sizeof digest);
#elif defined(_WIN32)
    NTSTATUS st = BCryptGenRandom(NULL, out, (ULONG)len, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (st != 0) abort();
#else
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f || fread(out, 1, len, f) != len) abort();
    fclose(f);
#endif
}

static uint16_t rd_u16(const uint8_t *p)
{
    return (uint16_t)((unsigned)p[0] | ((unsigned)p[1] << 8));
}

static uint32_t rd_u32(const uint8_t *p)
{
    return (uint32_t)rd_u16(p) | ((uint32_t)rd_u16(p + 2) << 16);
}

static uint64_t rd_u64(const uint8_t *p)
{
    return (uint64_t)rd_u32(p) | ((uint64_t)rd_u32(p + 4) << 32);
}

static void wr_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void wr_u32(uint8_t *p, uint32_t v)
{
    wr_u16(p, (uint16_t)(v & 0xFFFFu));
    wr_u16(p + 2, (uint16_t)(v >> 16));
}

static void wr_u64(uint8_t *p, uint64_t v)
{
    wr_u32(p, (uint32_t)(v & 0xFFFFFFFFu));
    wr_u32(p + 4, (uint32_t)(v >> 32));
}

void vault_wipe(vault_data_t *v)
{
    if (!v) return;
    ns_memzero(v, sizeof *v);
}

typedef bool (*ns_sink_t)(void *ctx, const uint8_t *data, size_t len);

static bool put_str8_s(ns_sink_t sink, void *ctx, const char *s)
{
    size_t len = s ? strlen(s) : 0;
    if (len > 255) return false;
    uint8_t b = (uint8_t)len;
    if (!sink(ctx, &b, 1)) return false;
    return len == 0 || sink(ctx, (const uint8_t *)s, len);
}

static bool put_str16_s(ns_sink_t sink, void *ctx, const char *s)
{
    size_t len = s ? strlen(s) : 0;
    if (len > 65535) return false;
    uint8_t b[2];
    wr_u16(b, (uint16_t)len);
    if (!sink(ctx, b, 2)) return false;
    return len == 0 || sink(ctx, (const uint8_t *)s, len);
}

static vault_err_t vault_serialize_stream(const vault_data_t *v, ns_sink_t sink, void *ctx)
{
    if (!v || !sink || v->count > VAULT_MAX_ENTRIES) return VLT_ERR_PARAM;
    uint8_t hdr[16];
    memcpy(hdr, "VLT2", 4);
    wr_u64(hdr + 4, v->vault_seq);
    wr_u16(hdr + 12, v->count);
    wr_u16(hdr + 14, v->flags);
    if (!sink(ctx, hdr, sizeof hdr)) return VLT_ERR_OVERFLOW;
    if (!put_str8_s(sink, ctx, v->wifi_ssid)) return VLT_ERR_OVERFLOW;
    if (!put_str8_s(sink, ctx, v->wifi_pass)) return VLT_ERR_OVERFLOW;
    for (uint16_t i = 0; i < v->count; ++i) {
        const vault_entry_t *e = &v->entries[i];
        uint8_t meta[7] = {
            e->type, e->flags, e->totp_alg, e->totp_digits,
            e->totp_period, e->layout_ovr, e->cadence_ovr
        };
        if (!sink(ctx, meta, sizeof meta)) return VLT_ERR_OVERFLOW;
        if (!put_str8_s(sink, ctx, e->title)) return VLT_ERR_OVERFLOW;
        if (!put_str8_s(sink, ctx, e->username)) return VLT_ERR_OVERFLOW;
        if (!put_str8_s(sink, ctx, e->password)) return VLT_ERR_OVERFLOW;
        if (!put_str8_s(sink, ctx, e->totp_secret)) return VLT_ERR_OVERFLOW;
        if (!put_str16_s(sink, ctx, e->note)) return VLT_ERR_OVERFLOW;
    }
    return VLT_OK;
}

typedef struct {
    uint8_t *buf;
    size_t cap;
    size_t pos;
} mem_sink_t;

static bool mem_sink_cb(void *ctx, const uint8_t *data, size_t len)
{
    mem_sink_t *m = (mem_sink_t *)ctx;
    if (m->pos + len > m->cap) return false;
    if (len) memcpy(m->buf + m->pos, data, len);
    m->pos += len;
    return true;
}

vault_err_t vault_serialize(const vault_data_t *v, uint8_t *out, size_t out_cap, size_t *out_len)
{
    if (!v || !out || !out_len || v->count > VAULT_MAX_ENTRIES) return VLT_ERR_PARAM;
    mem_sink_t ms = { out, out_cap, 0 };
    vault_err_t err = vault_serialize_stream(v, mem_sink_cb, &ms);
    if (err != VLT_OK) return err;
    *out_len = ms.pos;
    return VLT_OK;
}

static bool get_str8(const uint8_t *buf, size_t total, size_t *pos, char *out, size_t out_cap)
{
    if (*pos + 1 > total) return false;
    size_t len = buf[(*pos)++];
    if (*pos + len > total || len + 1 > out_cap) return false;
    if (len) memcpy(out, buf + *pos, len);
    out[len] = '\0';
    *pos += len;
    return true;
}

static bool get_str16(const uint8_t *buf, size_t total, size_t *pos, char *out, size_t out_cap)
{
    if (*pos + 2 > total) return false;
    size_t len = rd_u16(buf + *pos);
    *pos += 2;
    if (*pos + len > total || len + 1 > out_cap) return false;
    if (len) memcpy(out, buf + *pos, len);
    out[len] = '\0';
    *pos += len;
    return true;
}

vault_err_t vault_deserialize(const uint8_t *buf, size_t len, vault_data_t *out)
{
    if (!buf || !out) return VLT_ERR_PARAM;
    vault_wipe(out);
    if (len < 16 || memcmp(buf, "VLT2", 4) != 0) return VLT_ERR_FORMAT;
    size_t pos = 4;
    out->vault_seq = rd_u64(buf + pos); pos += 8;
    out->count = rd_u16(buf + pos); pos += 2;
    out->flags = rd_u16(buf + pos); pos += 2;
    if (out->count > VAULT_MAX_ENTRIES) {
        vault_wipe(out);
        return VLT_ERR_FORMAT;
    }
    if (!get_str8(buf, len, &pos, out->wifi_ssid, sizeof out->wifi_ssid) ||
        !get_str8(buf, len, &pos, out->wifi_pass, sizeof out->wifi_pass)) {
        vault_wipe(out);
        return VLT_ERR_FORMAT;
    }
    for (uint16_t i = 0; i < out->count; ++i) {
        if (pos + 7 > len) { vault_wipe(out); return VLT_ERR_FORMAT; }
        vault_entry_t *e = &out->entries[i];
        e->type = buf[pos++];
        e->flags = buf[pos++];
        e->totp_alg = buf[pos++];
        e->totp_digits = buf[pos++];
        e->totp_period = buf[pos++];
        e->layout_ovr = buf[pos++];
        e->cadence_ovr = buf[pos++];
        if (e->type > ENTRY_NOTE || e->totp_alg > 2 ||
            e->layout_ovr > 5 || e->cadence_ovr > 4 ||
            (e->totp_digits != 0 && e->totp_digits != 6 && e->totp_digits != 8) ||
            (e->totp_period != 0 && e->totp_period != 30 && e->totp_period != 60)) {
            vault_wipe(out);
            return VLT_ERR_FORMAT;
        }
        if (!get_str8(buf, len, &pos, e->title, sizeof e->title) ||
            !get_str8(buf, len, &pos, e->username, sizeof e->username) ||
            !get_str8(buf, len, &pos, e->password, sizeof e->password) ||
            !get_str8(buf, len, &pos, e->totp_secret, sizeof e->totp_secret) ||
            !get_str16(buf, len, &pos, e->note, sizeof e->note)) {
            vault_wipe(out);
            return VLT_ERR_FORMAT;
        }
    }
    if (pos != len) {
        vault_wipe(out);
        return VLT_ERR_FORMAT;
    }
    return VLT_OK;
}

static bool derive_kek(const char *pass, const uint8_t salt[NSK2_SALT_SIZE],
                       uint32_t iters, uint8_t out_kek[NSK2_DEK_SIZE])
{
    if (!pass || !*pass) return false;
    int rc = mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256,
                                           (const unsigned char *)pass,
                                           strlen(pass),
                                           salt, NSK2_SALT_SIZE,
                                           iters,
                                           NSK2_DEK_SIZE,
                                           out_kek);
    return rc == 0;
}

static bool wrap_dek_slot(const uint8_t hdr[NSK2_HDR_SIZE],
                          uint8_t slot_idx,
                          const char *pass,
                          uint32_t iters,
                          const uint8_t dek[NSK2_DEK_SIZE],
                          uint8_t out_slot[NSK2_SLOT_SIZE])
{
    uint8_t *salt = out_slot;
    uint8_t *nonce = out_slot + NSK2_SALT_SIZE;
    uint8_t *wrapped = out_slot + NSK2_SALT_SIZE + NSK2_NONCE_SIZE;
    uint8_t *tag = wrapped + NSK2_DEK_SIZE;

    ns_csprng(salt, NSK2_SALT_SIZE);
    ns_csprng(nonce, NSK2_NONCE_SIZE);

    uint8_t kek[NSK2_DEK_SIZE];
    if (!derive_kek(pass, salt, iters, kek)) {
        ns_memzero(kek, sizeof kek);
        return false;
    }

    uint8_t aad[NSK2_HDR_SIZE + 1 + NSK2_SALT_SIZE + NSK2_NONCE_SIZE];
    memcpy(aad, hdr, NSK2_HDR_SIZE);
    aad[NSK2_HDR_SIZE] = slot_idx;
    memcpy(aad + NSK2_HDR_SIZE + 1, salt, NSK2_SALT_SIZE);
    memcpy(aad + NSK2_HDR_SIZE + 1 + NSK2_SALT_SIZE, nonce, NSK2_NONCE_SIZE);

    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    int rc = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, kek, 256);
    if (rc == 0) {
        rc = mbedtls_gcm_crypt_and_tag(&gcm, MBEDTLS_GCM_ENCRYPT,
                                       NSK2_DEK_SIZE,
                                       nonce, NSK2_NONCE_SIZE,
                                       aad, sizeof aad,
                                       dek, wrapped,
                                       NSK2_TAG_SIZE, tag);
    }
    mbedtls_gcm_free(&gcm);
    ns_memzero(kek, sizeof kek);
    return rc == 0;
}

static bool unwrap_dek_slot(const uint8_t hdr[NSK2_HDR_SIZE],
                            uint8_t slot_idx,
                            const uint8_t slot[NSK2_SLOT_SIZE],
                            const char *pass,
                            uint32_t iters,
                            uint8_t out_dek[NSK2_DEK_SIZE])
{
    const uint8_t *salt = slot;
    const uint8_t *nonce = slot + NSK2_SALT_SIZE;
    const uint8_t *wrapped = slot + NSK2_SALT_SIZE + NSK2_NONCE_SIZE;
    const uint8_t *tag = wrapped + NSK2_DEK_SIZE;

    uint8_t kek[NSK2_DEK_SIZE];
    if (!derive_kek(pass, salt, iters, kek)) {
        ns_memzero(kek, sizeof kek);
        return false;
    }

    uint8_t aad[NSK2_HDR_SIZE + 1 + NSK2_SALT_SIZE + NSK2_NONCE_SIZE];
    memcpy(aad, hdr, NSK2_HDR_SIZE);
    aad[NSK2_HDR_SIZE] = slot_idx;
    memcpy(aad + NSK2_HDR_SIZE + 1, salt, NSK2_SALT_SIZE);
    memcpy(aad + NSK2_HDR_SIZE + 1 + NSK2_SALT_SIZE, nonce, NSK2_NONCE_SIZE);

    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    int rc = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, kek, 256);
    if (rc == 0) {
        rc = mbedtls_gcm_auth_decrypt(&gcm, NSK2_DEK_SIZE,
                                      nonce, NSK2_NONCE_SIZE,
                                      aad, sizeof aad,
                                      tag, NSK2_TAG_SIZE,
                                      wrapped, out_dek);
    }
    mbedtls_gcm_free(&gcm);
    ns_memzero(kek, sizeof kek);
    if (rc != 0) ns_memzero(out_dek, NSK2_DEK_SIZE);
    return rc == 0;
}

vault_err_t nsk2_pack_mem(const vault_data_t *v,
                          const char *master_pass,
                          const char *recovery_pass,
                          uint32_t kdf_iters,
                          uint16_t header_flags,
                          uint32_t block_size,
                          uint8_t *out_buf,
                          size_t out_cap,
                          size_t *out_len,
                          uint8_t out_dek[NSK2_DEK_SIZE])
{
    if (!v || !master_pass || !*master_pass || !out_buf || !out_len) return VLT_ERR_PARAM;
    if (kdf_iters < NSK2_MIN_ITERS || kdf_iters > NSK2_MAX_ITERS) return VLT_ERR_PARAM;
    if (block_size < 4096) block_size = NSK2_DEFAULT_BLOCK;
    if (out_cap < block_size) return VLT_ERR_OVERFLOW;

    uint8_t slot_count = (recovery_pass && *recovery_pass) ? 2 : 1;
    if (slot_count == 2) header_flags |= NSK2_FLAG_HAS_RECOVERY;
    else header_flags &= (uint16_t)~NSK2_FLAG_HAS_RECOVERY;

    size_t slots_bytes = (size_t)slot_count * NSK2_SLOT_SIZE;
    size_t max_payload = block_size - NSK2_HDR_SIZE - slots_bytes - NSK2_TAG_SIZE;

    /* Serialize inner plaintext VLT2 directly into out_buf ciphertext region (zero extra 64 KB malloc!) */
    uint8_t *slots = out_buf + NSK2_HDR_SIZE;
    uint8_t *ct = slots + slots_bytes;
    size_t plain_len = 0;
    vault_err_t ser = vault_serialize(v, ct, max_payload, &plain_len);
    if (ser != VLT_OK) {
        ns_memzero(ct, max_payload);
        return ser;
    }

    uint8_t *hdr = out_buf;
    memset(hdr, 0, NSK2_HDR_SIZE);
    memcpy(hdr, "NSK2", 4);
    wr_u16(hdr + 0x04, 2);
    wr_u16(hdr + 0x06, header_flags);
    hdr[0x08] = 1; /* PBKDF2-HMAC-SHA256 */
    hdr[0x09] = slot_count;
    wr_u16(hdr + 0x0A, 0);
    wr_u32(hdr + 0x0C, kdf_iters);
    wr_u32(hdr + 0x10, block_size);
    uint8_t *data_nonce = hdr + 0x14;
    ns_csprng(data_nonce, NSK2_NONCE_SIZE);
    wr_u32(hdr + 0x20, (uint32_t)plain_len);

    uint8_t dek[NSK2_DEK_SIZE];
    ns_csprng(dek, sizeof dek);

    bool ok = wrap_dek_slot(hdr, 0, master_pass, kdf_iters, dek, slots);
    if (ok && slot_count == 2) {
        ok = wrap_dek_slot(hdr, 1, recovery_pass, kdf_iters, dek, slots + NSK2_SLOT_SIZE);
    }
    if (!ok) {
        ns_memzero(dek, sizeof dek);
        ns_memzero(ct, plain_len);
        return VLT_ERR_AUTH;
    }

    uint8_t *tag = ct + plain_len;
    size_t data_aad_len = NSK2_HDR_SIZE + slots_bytes;

    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    int rc = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, dek, 256);
    if (rc == 0) {
        /* In-place AES-256-GCM encryption: input == output (ct) */
        rc = mbedtls_gcm_crypt_and_tag(&gcm, MBEDTLS_GCM_ENCRYPT,
                                       plain_len,
                                       data_nonce, NSK2_NONCE_SIZE,
                                       out_buf, data_aad_len,
                                       ct, ct,
                                       NSK2_TAG_SIZE, tag);
    }
    mbedtls_gcm_free(&gcm);

    if (rc != 0) {
        ns_memzero(dek, sizeof dek);
        ns_memzero(out_buf, block_size);
        return VLT_ERR_AUTH;
    }

    /* Pad remaining container bytes with CSPRNG noise to hide vault size */
    size_t used = NSK2_HDR_SIZE + slots_bytes + plain_len + NSK2_TAG_SIZE;
    if (used < block_size) ns_csprng(out_buf + used, block_size - used);

    if (out_dek) memcpy(out_dek, dek, NSK2_DEK_SIZE);
    ns_memzero(dek, sizeof dek);
    *out_len = block_size;
    return VLT_OK;
}

vault_err_t nsk2_unpack_mem(const uint8_t *in_buf,
                            size_t in_len,
                            const char *passphrase,
                            vault_data_t *out_v,
                            uint16_t *out_header_flags,
                            uint32_t *out_kdf_iters,
                            uint8_t out_dek[NSK2_DEK_SIZE])
{
    if (!in_buf || !passphrase || !*passphrase || !out_v) return VLT_ERR_PARAM;
    if (in_len < NSK2_HDR_SIZE + NSK2_SLOT_SIZE + NSK2_TAG_SIZE) return VLT_ERR_FORMAT;
    if (memcmp(in_buf, "NSK2", 4) != 0) return VLT_ERR_FORMAT;

    uint16_t ver = rd_u16(in_buf + 0x04);
    uint16_t hflags = rd_u16(in_buf + 0x06);
    uint8_t kdf_id = in_buf[0x08];
    uint8_t slot_count = in_buf[0x09];
    uint16_t reserved = rd_u16(in_buf + 0x0A);
    uint32_t kdf_iters = rd_u32(in_buf + 0x0C);
    uint32_t block_size = rd_u32(in_buf + 0x10);
    const uint8_t *data_nonce = in_buf + 0x14;
    uint32_t payload_len = rd_u32(in_buf + 0x20);

    if (ver != 2 || kdf_id != 1 || reserved != 0) return VLT_ERR_FORMAT;
    if (slot_count == 0 || slot_count > NSK2_MAX_SLOTS) return VLT_ERR_FORMAT;
    if (kdf_iters < NSK2_MIN_ITERS || kdf_iters > NSK2_MAX_ITERS) return VLT_ERR_FORMAT;
    if (block_size != in_len) return VLT_ERR_FORMAT;

    size_t slots_bytes = (size_t)slot_count * NSK2_SLOT_SIZE;
    if (slots_bytes + NSK2_HDR_SIZE + NSK2_TAG_SIZE > in_len) return VLT_ERR_FORMAT;
    if (payload_len > in_len - NSK2_HDR_SIZE - slots_bytes - NSK2_TAG_SIZE) return VLT_ERR_FORMAT;

    const uint8_t *slots = in_buf + NSK2_HDR_SIZE;
    uint8_t dek[NSK2_DEK_SIZE];
    bool unlocked = false;
    for (uint8_t i = 0; i < slot_count; ++i) {
        if (unwrap_dek_slot(in_buf, i, slots + i * NSK2_SLOT_SIZE, passphrase, kdf_iters, dek)) {
            unlocked = true;
            break;
        }
    }
    if (!unlocked) return VLT_ERR_AUTH;

    const uint8_t *ct = slots + slots_bytes;
    const uint8_t *tag = ct + payload_len;
    size_t data_aad_len = NSK2_HDR_SIZE + slots_bytes;

    uint8_t *plain = (uint8_t *)malloc(payload_len ? payload_len : 1);
    if (!plain) { ns_memzero(dek, sizeof dek); return VLT_ERR_OVERFLOW; }

    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    int rc = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, dek, 256);
    if (rc == 0) {
        rc = mbedtls_gcm_auth_decrypt(&gcm, payload_len,
                                      data_nonce, NSK2_NONCE_SIZE,
                                      in_buf, data_aad_len,
                                      tag, NSK2_TAG_SIZE,
                                      ct, plain);
    }
    mbedtls_gcm_free(&gcm);

    if (rc != 0) {
        ns_memzero(dek, sizeof dek);
        ns_memzero(plain, payload_len);
        free(plain);
        return VLT_ERR_AUTH;
    }

    vault_err_t d = vault_deserialize(plain, payload_len, out_v);
    ns_memzero(plain, payload_len);
    free(plain);
    if (d != VLT_OK) {
        ns_memzero(dek, sizeof dek);
        return d;
    }

    if (out_dek) memcpy(out_dek, dek, NSK2_DEK_SIZE);
    ns_memzero(dek, sizeof dek);
    if (out_header_flags) *out_header_flags = hflags;
    if (out_kdf_iters) *out_kdf_iters = kdf_iters;
    return VLT_OK;
}

static void sync_file(FILE *f)
{
    fflush(f);
#if defined(_WIN32) && defined(HOST)
    (void)_commit(_fileno(f));
#else
    (void)fsync(fileno(f));
#endif
}

static bool count_sink_cb(void *ctx, const uint8_t *data, size_t len)
{
    (void)data;
    *(size_t *)ctx += len;
    return true;
}

typedef struct {
    mbedtls_gcm_context *gcm;
    FILE *f;
    uint8_t in_buf[256];
    uint8_t out_buf[256 + 16];
    size_t in_len;
    bool io_err;
} gcm_file_sink_t;

static bool gcm_file_flush(gcm_file_sink_t *s)
{
    if (s->in_len == 0) return true;
    size_t olen = 0;
    if (mbedtls_gcm_update(s->gcm, s->in_buf, s->in_len, s->out_buf, sizeof s->out_buf, &olen) != 0) {
        s->io_err = true;
        return false;
    }
    if (olen && fwrite(s->out_buf, 1, olen, s->f) != olen) {
        s->io_err = true;
        return false;
    }
    s->in_len = 0;
    return true;
}

static bool gcm_file_sink_cb(void *ctx, const uint8_t *data, size_t len)
{
    gcm_file_sink_t *s = (gcm_file_sink_t *)ctx;
    while (len > 0) {
        size_t space = sizeof(s->in_buf) - s->in_len;
        size_t take = len < space ? len : space;
        memcpy(s->in_buf + s->in_len, data, take);
        s->in_len += take;
        data += take;
        len -= take;
        if (s->in_len == sizeof(s->in_buf) && !gcm_file_flush(s)) return false;
    }
    return true;
}

/* Zero-malloc streaming NSK2 save: works even under tight BLE / Wi-Fi heap! */
vault_err_t nsk2_save_file(const char *path,
                           const char *bak_path,
                           const vault_data_t *v,
                           const char *master_pass,
                           const char *recovery_pass,
                           uint32_t kdf_iters,
                           uint16_t header_flags)
{
    if (!path || !v || !master_pass || !*master_pass) return VLT_ERR_PARAM;
    if (kdf_iters < NSK2_MIN_ITERS || kdf_iters > NSK2_MAX_ITERS) return VLT_ERR_PARAM;

    const uint32_t block_size = NSK2_DEFAULT_BLOCK;
    uint8_t slot_count = (recovery_pass && *recovery_pass) ? 2 : 1;
    if (slot_count == 2) header_flags |= NSK2_FLAG_HAS_RECOVERY;
    else header_flags &= (uint16_t)~NSK2_FLAG_HAS_RECOVERY;

    size_t slots_bytes = (size_t)slot_count * NSK2_SLOT_SIZE;
    size_t max_payload = block_size - NSK2_HDR_SIZE - slots_bytes - NSK2_TAG_SIZE;

    size_t plain_len = 0;
    vault_err_t err = vault_serialize_stream(v, count_sink_cb, &plain_len);
    if (err != VLT_OK) return err;
    if (plain_len > max_payload) return VLT_ERR_OVERFLOW;

    /* Pure 8.3 temp filename so FAT32 works cleanly even without LFN */
    char tmp_path[128];
    const char *slash = strrchr(path, '/');
    if (slash) {
        size_t dlen = (size_t)(slash - path + 1);
        if (dlen + 12 >= sizeof tmp_path) return VLT_ERR_PARAM;
        memcpy(tmp_path, path, dlen);
        strcpy(tmp_path + dlen, "NK_SAVE.TMP");
    } else {
        strcpy(tmp_path, "NK_SAVE.TMP");
    }

    uint8_t aad[NSK2_HDR_SIZE + NSK2_MAX_SLOTS * NSK2_SLOT_SIZE];
    uint8_t *hdr = aad;
    uint8_t *slots = aad + NSK2_HDR_SIZE;
    memset(hdr, 0, NSK2_HDR_SIZE);
    memcpy(hdr, "NSK2", 4);
    wr_u16(hdr + 0x04, 2);
    wr_u16(hdr + 0x06, header_flags);
    hdr[0x08] = 1; /* PBKDF2-HMAC-SHA256 */
    hdr[0x09] = slot_count;
    wr_u16(hdr + 0x0A, 0);
    wr_u32(hdr + 0x0C, kdf_iters);
    wr_u32(hdr + 0x10, block_size);
    uint8_t *data_nonce = hdr + 0x14;
    ns_csprng(data_nonce, NSK2_NONCE_SIZE);
    wr_u32(hdr + 0x20, (uint32_t)plain_len);

    uint8_t dek[NSK2_DEK_SIZE];
    ns_csprng(dek, sizeof dek);
    bool wrap_ok = wrap_dek_slot(hdr, 0, master_pass, kdf_iters, dek, slots);
    if (wrap_ok && slot_count == 2) {
        wrap_ok = wrap_dek_slot(hdr, 1, recovery_pass, kdf_iters, dek, slots + NSK2_SLOT_SIZE);
    }
    if (!wrap_ok) {
        ns_memzero(dek, sizeof dek);
        return VLT_ERR_AUTH;
    }

    FILE *f = fopen(tmp_path, "wb");
    if (!f) {
        ns_memzero(dek, sizeof dek);
        return VLT_ERR_IO;
    }

    size_t data_aad_len = NSK2_HDR_SIZE + slots_bytes;
    bool ok = (fwrite(aad, 1, data_aad_len, f) == data_aad_len);

    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    uint8_t tag[NSK2_TAG_SIZE] = {0};
    gcm_file_sink_t gs;
    memset(&gs, 0, sizeof gs);
    gs.gcm = &gcm;
    gs.f = f;

    if (ok &&
        mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, dek, 256) == 0 &&
        mbedtls_gcm_starts(&gcm, MBEDTLS_GCM_ENCRYPT, data_nonce, NSK2_NONCE_SIZE) == 0 &&
        mbedtls_gcm_update_ad(&gcm, aad, data_aad_len) == 0 &&
        vault_serialize_stream(v, gcm_file_sink_cb, &gs) == VLT_OK &&
        gcm_file_flush(&gs)) {
        size_t fin_len = 0;
        if (mbedtls_gcm_finish(&gcm, gs.out_buf, sizeof gs.out_buf, &fin_len, tag, NSK2_TAG_SIZE) == 0) {
            if (fin_len && fwrite(gs.out_buf, 1, fin_len, f) != fin_len) ok = false;
            if (ok && fwrite(tag, 1, NSK2_TAG_SIZE, f) != NSK2_TAG_SIZE) ok = false;
        } else {
            ok = false;
        }
    } else {
        ok = false;
    }
    mbedtls_gcm_free(&gcm);
    ns_memzero(&gs, sizeof gs);
    ns_memzero(dek, sizeof dek);
    ns_memzero(tag, sizeof tag);

    /* Stream CSPRNG padding up to fixed block_size without big RAM buffer */
    size_t used = data_aad_len + plain_len + NSK2_TAG_SIZE;
    uint8_t pad[256];
    while (ok && used < block_size) {
        size_t chunk = block_size - used;
        if (chunk > sizeof pad) chunk = sizeof pad;
        ns_csprng(pad, chunk);
        if (fwrite(pad, 1, chunk, f) != chunk) ok = false;
        used += chunk;
    }
    ns_memzero(pad, sizeof pad);

    if (ok) sync_file(f);
    if (fclose(f) != 0) ok = false;
    if (!ok) {
        (void)remove(tmp_path);
        return VLT_ERR_IO;
    }

    bool had_orig = nsk2_file_exists(path);
    bool moved_bak = false;
    if (bak_path && had_orig) {
        (void)remove(bak_path);
        if (rename(path, bak_path) != 0) {
            (void)remove(tmp_path);
            return VLT_ERR_IO;
        }
        moved_bak = true;
    } else if (had_orig || !bak_path) {
        if (remove(path) != 0 && errno != ENOENT) {
            (void)remove(tmp_path);
            return VLT_ERR_IO;
        }
    } else {
        /* Corrupt/unrecognized file at path: best-effort replace without wiping .BAK */
        (void)remove(path);
    }
    if (rename(tmp_path, path) != 0) {
        if (moved_bak && bak_path) (void)rename(bak_path, path);
        return VLT_ERR_IO;
    }
    return VLT_OK;
}

/* Streaming NSK2 load: never allocates the full 64 KB container buffer */
vault_err_t nsk2_load_file(const char *path,
                           const char *passphrase,
                           vault_data_t *out_v,
                           uint16_t *out_header_flags,
                           uint32_t *out_kdf_iters)
{
    if (!path || !passphrase || !*passphrase || !out_v) return VLT_ERR_PARAM;
    FILE *f = fopen(path, "rb");
    if (!f) return errno == ENOENT ? VLT_ERR_MISSING : VLT_ERR_IO;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < (long)(NSK2_HDR_SIZE + NSK2_SLOT_SIZE + NSK2_TAG_SIZE) || sz > 262144L) {
        fclose(f);
        return VLT_ERR_FORMAT;
    }

    uint8_t aad[NSK2_HDR_SIZE + NSK2_MAX_SLOTS * NSK2_SLOT_SIZE];
    if (fread(aad, 1, NSK2_HDR_SIZE, f) != NSK2_HDR_SIZE || memcmp(aad, "NSK2", 4) != 0) {
        fclose(f);
        return VLT_ERR_FORMAT;
    }
    uint16_t ver = rd_u16(aad + 0x04);
    uint16_t hflags = rd_u16(aad + 0x06);
    uint8_t kdf_id = aad[0x08];
    uint8_t slot_count = aad[0x09];
    uint16_t reserved = rd_u16(aad + 0x0A);
    uint32_t kdf_iters = rd_u32(aad + 0x0C);
    uint32_t block_size = rd_u32(aad + 0x10);
    const uint8_t *data_nonce = aad + 0x14;
    uint32_t payload_len = rd_u32(aad + 0x20);

    if (ver != 2 || kdf_id != 1 || reserved != 0 ||
        slot_count == 0 || slot_count > NSK2_MAX_SLOTS ||
        kdf_iters < NSK2_MIN_ITERS || kdf_iters > NSK2_MAX_ITERS ||
        block_size != (uint32_t)sz) {
        fclose(f);
        return VLT_ERR_FORMAT;
    }
    size_t slots_bytes = (size_t)slot_count * NSK2_SLOT_SIZE;
    if (NSK2_HDR_SIZE + slots_bytes + NSK2_TAG_SIZE > (size_t)sz ||
        payload_len > (size_t)sz - NSK2_HDR_SIZE - slots_bytes - NSK2_TAG_SIZE ||
        payload_len > 40960u) {
        fclose(f);
        return VLT_ERR_FORMAT;
    }
    if (fread(aad + NSK2_HDR_SIZE, 1, slots_bytes, f) != slots_bytes) {
        fclose(f);
        return VLT_ERR_IO;
    }

    uint8_t dek[NSK2_DEK_SIZE];
    bool unlocked = false;
    for (uint8_t i = 0; i < slot_count; ++i) {
        if (unwrap_dek_slot(aad, i, aad + NSK2_HDR_SIZE + i * NSK2_SLOT_SIZE, passphrase, kdf_iters, dek)) {
            unlocked = true;
            break;
        }
    }
    if (!unlocked) {
        fclose(f);
        return VLT_ERR_AUTH;
    }

    size_t alloc_sz = payload_len ? payload_len : 1;
    uint8_t *plain = (uint8_t *)malloc(alloc_sz);
    if (!plain) {
        ns_memzero(dek, sizeof dek);
        fclose(f);
        return VLT_ERR_OVERFLOW;
    }

    size_t data_aad_len = NSK2_HDR_SIZE + slots_bytes;
    uint8_t chunk[256];
    uint8_t file_tag[NSK2_TAG_SIZE] = {0}, calc_tag[NSK2_TAG_SIZE] = {0};
    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    bool ok = (mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, dek, 256) == 0 &&
               mbedtls_gcm_starts(&gcm, MBEDTLS_GCM_DECRYPT, data_nonce, NSK2_NONCE_SIZE) == 0 &&
               mbedtls_gcm_update_ad(&gcm, aad, data_aad_len) == 0);
    size_t rem = payload_len, out_pos = 0;
    uint8_t dec_buf[256 + 16];
    while (ok && rem > 0) {
        size_t take = rem > sizeof chunk ? sizeof chunk : rem;
        if (fread(chunk, 1, take, f) != take) { ok = false; break; }
        size_t olen = 0;
        if (mbedtls_gcm_update(&gcm, chunk, take, dec_buf, sizeof dec_buf, &olen) != 0 ||
            out_pos + olen > alloc_sz) {
            ok = false; break;
        }
        if (olen) memcpy(plain + out_pos, dec_buf, olen);
        out_pos += olen;
        rem -= take;
    }
    ns_memzero(dec_buf, sizeof dec_buf);
    if (ok && fread(file_tag, 1, NSK2_TAG_SIZE, f) != NSK2_TAG_SIZE) ok = false;
    if (ok) {
        size_t flen = 0;
        uint8_t tail[16];
        if (mbedtls_gcm_finish(&gcm, tail, sizeof tail, &flen, calc_tag, NSK2_TAG_SIZE) != 0) {
            ok = false;
        } else {
            if (flen && out_pos + flen <= alloc_sz) memcpy(plain + out_pos, tail, flen);
            else if (flen) ok = false;
            out_pos += flen;
        }
        ns_memzero(tail, sizeof tail);
    }
    mbedtls_gcm_free(&gcm);
    fclose(f);
    ns_memzero(chunk, sizeof chunk);
    ns_memzero(dek, sizeof dek);

    if (!ok || out_pos != payload_len || !ns_ct_eq(file_tag, calc_tag, NSK2_TAG_SIZE)) {
        ns_memzero(plain, alloc_sz);
        free(plain);
        return VLT_ERR_AUTH;
    }

    vault_err_t d = vault_deserialize(plain, payload_len, out_v);
    ns_memzero(plain, alloc_sz);
    free(plain);
    if (d != VLT_OK) return d;
    if (out_header_flags) *out_header_flags = hflags;
    if (out_kdf_iters) *out_kdf_iters = kdf_iters;
    return VLT_OK;
}

bool nsk2_file_exists(const char *path)
{
    if (!path) return false;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    uint8_t magic[4] = {0};
    bool ok = (fread(magic, 1, 4, f) == 4) && (memcmp(magic, "NSK2", 4) == 0);
    fclose(f);
    return ok;
}

static uint32_t rand_uniform(uint32_t bound)
{
    if (bound <= 1) return 0;
    uint32_t threshold = (uint32_t)(0u - bound) % bound;
    for (;;) {
        uint32_t r = 0;
        ns_csprng((uint8_t *)&r, sizeof r);
        if (r >= threshold) return r % bound;
    }
}

bool ns_gen_password(char *out, size_t length, uint32_t flags)
{
    if (!out || length < 4 || length >= ENTRY_PASS_MAX) return false;
    static const char *LO_FULL = "abcdefghijklmnopqrstuvwxyz";
    static const char *UP = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    static const char *DI = "0123456789";
    static const char *SY = "!@#$%^&*()-_=+[]{}?:,.";

    char pool[128];
    size_t pn = 0;
    if (flags & GEN_LOWER)   { memcpy(pool + pn, LO_FULL, 26); pn += 26; }
    if (flags & GEN_UPPER)   { memcpy(pool + pn, UP, 26); pn += 26; }
    if (flags & GEN_DIGITS)  { memcpy(pool + pn, DI, 10); pn += 10; }
    if (flags & GEN_SYMBOLS) { size_t sn = strlen(SY); memcpy(pool + pn, SY, sn); pn += sn; }
    if (pn == 0) return false;

    for (size_t i = 0; i < length; ++i) {
        out[i] = pool[rand_uniform((uint32_t)pn)];
    }
    out[length] = '\0';
    return true;
}

bool ns_gen_diceware(char *out, size_t out_cap, size_t word_count)
{
    if (!out || out_cap < 8 || word_count == 0 || word_count > 12) return false;
    size_t pos = 0;
    for (size_t i = 0; i < word_count; ++i) {
        const char *w = DICEWARE_WORDS[rand_uniform(512)];
        size_t wl = strlen(w);
        if (pos + wl + (i ? 1 : 0) + 1 > out_cap) {
            out[0] = '\0';
            return false;
        }
        if (i) out[pos++] = '-';
        memcpy(out + pos, w, wl);
        pos += wl;
    }
    out[pos] = '\0';
    return true;
}

unsigned ns_passphrase_bits(const char *pass)
{
    if (!pass || !*pass) return 0;
    size_t len = strlen(pass);
    /* Detect genuine hyphenated Diceware style: >=4 lowercase words of length >=3 */
    int hyphens = 0, word_len = 0, good_words = 0;
    bool only_low_hyph = true;
    for (size_t i = 0; i <= len; ++i) {
        unsigned char c = (unsigned char)pass[i];
        if (c == '-' || c == '\0') {
            if (word_len >= 3) ++good_words;
            else only_low_hyph = false;
            word_len = 0;
            if (c == '-') ++hyphens;
        } else if (c >= 'a' && c <= 'z') {
            ++word_len;
        } else {
            only_low_hyph = false;
        }
    }
    if (only_low_hyph && hyphens >= 3 && good_words == hyphens + 1) {
        return (unsigned)(good_words * 9); /* 9 bits/word from 512-word pool */
    }
    bool has_lo = false, has_up = false, has_dg = false, has_sy = false;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)pass[i];
        if (c >= 'a' && c <= 'z') has_lo = true;
        else if (c >= 'A' && c <= 'Z') has_up = true;
        else if (c >= '0' && c <= '9') has_dg = true;
        else has_sy = true;
    }
    unsigned pool = (has_lo ? 26u : 0u) + (has_up ? 26u : 0u) + (has_dg ? 10u : 0u) + (has_sy ? 32u : 0u);
    double bpc = 0.0;
    if (pool >= 94) bpc = 6.55;
    else if (pool >= 62) bpc = 5.95;
    else if (pool >= 52) bpc = 5.70;
    else if (pool >= 36) bpc = 5.17;
    else if (pool >= 26) bpc = 4.70;
    else if (pool >= 10) bpc = 3.32;
    return (unsigned)(len * bpc);
}
