#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NSK2_HDR_SIZE        44u
#define NSK2_SLOT_SIZE       76u
#define NSK2_SALT_SIZE       16u
#define NSK2_NONCE_SIZE      12u
#define NSK2_DEK_SIZE        32u
#define NSK2_TAG_SIZE        16u
#define NSK2_MAX_SLOTS       2u
#define NSK2_DEFAULT_BLOCK   65536u
#define NSK2_DEFAULT_ITERS   50000u
#define NSK2_MIN_ITERS       50000u
#define NSK2_MAX_ITERS       2000000u

#define NSK2_FLAG_SPLIT_TOTP    (1u << 0)
#define NSK2_FLAG_HAS_RECOVERY  (1u << 1)
#define NSK2_FLAG_IS_TOTP_VAULT (1u << 2)

#define VAULT_MAX_ENTRIES    64u
#define ENTRY_TITLE_MAX      36u
#define ENTRY_USER_MAX       64u
#define ENTRY_PASS_MAX       96u
#define ENTRY_TOTP_MAX       80u
#define ENTRY_NOTE_MAX       256u
#define WIFI_SSID_MAX        33u
#define WIFI_PASS_MAX        65u

#define ENTRY_FLAG_FAV       (1u << 0)
#define ENTRY_FLAG_HAS_TOTP  (1u << 1)

#define GEN_LOWER            (1u << 0)
#define GEN_UPPER            (1u << 1)
#define GEN_DIGITS           (1u << 2)
#define GEN_SYMBOLS          (1u << 3)

typedef enum {
    ENTRY_LOGIN = 0,
    ENTRY_TOTP_ONLY = 1,
    ENTRY_NOTE = 2,
} entry_type_t;

typedef struct {
    uint8_t type;
    uint8_t flags;
    uint8_t totp_alg;     /* 0=SHA1, 1=SHA256, 2=SHA512 */
    uint8_t totp_digits;  /* 6 or 8 */
    uint8_t totp_period;  /* 30 or 60 */
    uint8_t layout_ovr;   /* 0=global, 1..5 */
    uint8_t cadence_ovr;  /* 0=global, 1..4 */
    char title[ENTRY_TITLE_MAX];
    char username[ENTRY_USER_MAX];
    char password[ENTRY_PASS_MAX];
    char totp_secret[ENTRY_TOTP_MAX];
    char note[ENTRY_NOTE_MAX];
} vault_entry_t;

typedef struct {
    uint64_t vault_seq;
    uint16_t flags;
    uint16_t count;
    char wifi_ssid[WIFI_SSID_MAX];
    char wifi_pass[WIFI_PASS_MAX];
    vault_entry_t entries[VAULT_MAX_ENTRIES];
} vault_data_t;

typedef enum {
    VLT_OK = 0,
    VLT_ERR_IO,
    VLT_ERR_MISSING,
    VLT_ERR_FORMAT,
    VLT_ERR_AUTH,
    VLT_ERR_OVERFLOW,
    VLT_ERR_PARAM,
} vault_err_t;

/* Hardened memory hygiene, constant-time compare, and TRNG/CTR-DRBG CSPRNG */
void ns_memzero(void *ptr, size_t len);
bool ns_ct_eq(const void *a, const void *b, size_t len);
void ns_csprng_seed(const uint8_t *entropy, size_t len);
void ns_csprng(uint8_t *out, size_t len);

/* Wipe vault struct and all secret fields cleanly */
void vault_wipe(vault_data_t *v);

/* Serialize/deserialize inner plaintext VLT2 buffer (host-testable) */
vault_err_t vault_serialize(const vault_data_t *v, uint8_t *out, size_t out_cap, size_t *out_len);
vault_err_t vault_deserialize(const uint8_t *buf, size_t len, vault_data_t *out);

/* Pack/unpack NSK2 padded envelope in memory (interoperable with Python tool) */
vault_err_t nsk2_pack_mem(const vault_data_t *v,
                          const char *master_pass,
                          const char *recovery_pass, /* NULL for single slot */
                          uint32_t kdf_iters,
                          uint16_t header_flags,
                          uint32_t block_size,
                          uint8_t *out_buf,
                          size_t out_cap,
                          size_t *out_len,
                          uint8_t out_dek[NSK2_DEK_SIZE]);

vault_err_t nsk2_unpack_mem(const uint8_t *in_buf,
                            size_t in_len,
                            const char *passphrase,
                            vault_data_t *out_v,
                            uint16_t *out_header_flags,
                            uint32_t *out_kdf_iters,
                            uint8_t out_dek[NSK2_DEK_SIZE]);

/* Atomic MicroSD / filesystem persistence (.TMP -> fsync -> .BAK -> .VLT) */
vault_err_t nsk2_save_file(const char *path,
                           const char *bak_path,
                           const vault_data_t *v,
                           const char *master_pass,
                           const char *recovery_pass,
                           uint32_t kdf_iters,
                           uint16_t header_flags);

vault_err_t nsk2_load_file(const char *path,
                           const char *passphrase,
                           vault_data_t *out_v,
                           uint16_t *out_header_flags,
                           uint32_t *out_kdf_iters);

/* Check if a valid NSK2 header exists without decrypting */
bool nsk2_file_exists(const char *path);

/* CSPRNG password & Diceware passphrase generators + entropy estimator */
bool ns_gen_password(char *out, size_t length, uint32_t flags);
bool ns_gen_diceware(char *out, size_t out_cap, size_t word_count);
unsigned ns_passphrase_bits(const char *pass);
