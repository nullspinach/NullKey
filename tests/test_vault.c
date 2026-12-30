#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "crypto_vault.h"

int main(void)
{
    static vault_data_t v;
    static vault_data_t out;
    vault_wipe(&v);
    v.vault_seq = 7;
    v.flags = 1;
    strcpy(v.wifi_ssid, "MyHotspot");
    strcpy(v.wifi_pass, "super-secret-hotspot");
    v.count = 2;

    v.entries[0].type = ENTRY_LOGIN;
    v.entries[0].flags = ENTRY_FLAG_FAV | ENTRY_FLAG_HAS_TOTP;
    v.entries[0].totp_alg = 0;
    v.entries[0].totp_digits = 6;
    v.entries[0].totp_period = 30;
    strcpy(v.entries[0].title, "GitHub");
    strcpy(v.entries[0].username, "alice@example.com");
    strcpy(v.entries[0].password, "P@ss!w0rd#99");
    strcpy(v.entries[0].totp_secret, "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ");
    strcpy(v.entries[0].note, "backup: 1122-3344");

    v.entries[1].type = ENTRY_TOTP_ONLY;
    v.entries[1].totp_alg = 1;
    v.entries[1].totp_digits = 8;
    v.entries[1].totp_period = 60;
    strcpy(v.entries[1].title, "AWS");
    strcpy(v.entries[1].totp_secret, "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQGEZA");

    static uint8_t box[NSK2_DEFAULT_BLOCK];
    size_t out_len = 0;
    uint8_t dek1[NSK2_DEK_SIZE], dek2[NSK2_DEK_SIZE];
    vault_err_t e = nsk2_pack_mem(&v, "master-leaf-pass", "recovery-code-xyz",
                                  50000, NSK2_FLAG_SPLIT_TOTP,
                                  NSK2_DEFAULT_BLOCK, box, sizeof box, &out_len, dek1);
    assert(e == VLT_OK && out_len == NSK2_DEFAULT_BLOCK);
    assert(memcmp(box, "NSK2", 4) == 0);

    /* Ensure plaintext secrets do NOT appear anywhere in the container! */
    for (size_t i = 0; i + 12 <= out_len; ++i) {
        assert(memcmp(box + i, "P@ss!w0rd#99", 12) != 0);
        assert(memcmp(box + i, "super-secret", 12) != 0);
    }

    /* Unlock with Slot 0 (Master) */
    uint16_t hf = 0; uint32_t iters = 0;
    assert(nsk2_unpack_mem(box, out_len, "master-leaf-pass", &out, &hf, &iters, dek2) == VLT_OK);
    assert(iters == 50000 && (hf & NSK2_FLAG_SPLIT_TOTP) && (hf & NSK2_FLAG_HAS_RECOVERY));
    assert(ns_ct_eq(dek1, dek2, NSK2_DEK_SIZE));
    assert(out.vault_seq == 7 && out.count == 2);
    assert(strcmp(out.wifi_ssid, "MyHotspot") == 0);
    assert(strcmp(out.entries[0].password, "P@ss!w0rd#99") == 0);
    assert(strcmp(out.entries[1].title, "AWS") == 0 && out.entries[1].totp_digits == 8);

    /* Unlock with Slot 1 (Recovery) */
    vault_wipe(&out);
    assert(nsk2_unpack_mem(box, out_len, "recovery-code-xyz", &out, NULL, NULL, dek2) == VLT_OK);
    assert(ns_ct_eq(dek1, dek2, NSK2_DEK_SIZE));
    assert(strcmp(out.entries[0].username, "alice@example.com") == 0);

    /* Wrong passphrase fails cleanly & wipes output */
    assert(nsk2_unpack_mem(box, out_len, "wrong-passphrase", &out, NULL, NULL, dek2) == VLT_ERR_AUTH);

    /* Tamper tests: flip bit in header (AAD), slot 0, slot 1, and ciphertext */
    box[0x06] ^= 0x04; /* header flag AAD */
    assert(nsk2_unpack_mem(box, out_len, "master-leaf-pass", &out, NULL, NULL, dek2) != VLT_OK);
    box[0x06] ^= 0x04;

    box[NSK2_HDR_SIZE + 5] ^= 0x01; /* slot 0 salt */
    assert(nsk2_unpack_mem(box, out_len, "master-leaf-pass", &out, NULL, NULL, dek2) == VLT_ERR_AUTH);
    /* Slot 1 also rejects because data AAD binds ALL slots! */
    assert(nsk2_unpack_mem(box, out_len, "recovery-code-xyz", &out, NULL, NULL, dek2) == VLT_ERR_AUTH);
    box[NSK2_HDR_SIZE + 5] ^= 0x01;

    box[NSK2_HDR_SIZE + 2 * NSK2_SLOT_SIZE + 4] ^= 0x80; /* ciphertext byte */
    assert(nsk2_unpack_mem(box, out_len, "master-leaf-pass", &out, NULL, NULL, dek2) == VLT_ERR_AUTH);
    box[NSK2_HDR_SIZE + 2 * NSK2_SLOT_SIZE + 4] ^= 0x80;

    /* Padding byte modification does not break valid ciphertext (noise tail) */
    box[NSK2_DEFAULT_BLOCK - 1] ^= 0xFF;
    assert(nsk2_unpack_mem(box, out_len, "master-leaf-pass", &out, NULL, NULL, dek2) == VLT_OK);

    /* File atomic save + load + wipe verification */
    const char *path = "tests/tmp_vault.VLT";
    const char *bak  = "tests/tmp_vault.BAK";
    assert(nsk2_save_file(path, bak, &v, "file-pass-key", NULL, 50000, 0) == VLT_OK);
    assert(nsk2_file_exists(path));
    v.vault_seq = 8;
    assert(nsk2_save_file(path, bak, &v, "file-pass-key", NULL, 50000, 0) == VLT_OK);
    assert(nsk2_file_exists(bak));
    assert(nsk2_load_file(path, "file-pass-key", &out, NULL, NULL) == VLT_OK && out.vault_seq == 8);
    assert(nsk2_load_file(bak,  "file-pass-key", &out, NULL, NULL) == VLT_OK && out.vault_seq == 7);
    remove(path); remove(bak);

    /* Wipe & constant-time compare */
    uint8_t secret[32];
    memset(secret, 0xAA, sizeof secret);
    ns_memzero(secret, sizeof secret);
    uint8_t zeros[32] = {0};
    assert(ns_ct_eq(secret, zeros, sizeof secret));

    /* CSPRNG password & Diceware generator */
    char pw[64], dw[96];
    assert(ns_gen_password(pw, 24, GEN_LOWER | GEN_UPPER | GEN_DIGITS | GEN_SYMBOLS));
    assert(strlen(pw) == 24 && ns_passphrase_bits(pw) >= 140);
    assert(ns_gen_diceware(dw, sizeof dw, 8));
    assert(ns_passphrase_bits(dw) == 72);

    /* Export a fixture container for Python<->C interop test */
    FILE *fx = fopen("tests/fixture.VLT", "wb");
    assert(fx != NULL);
    assert(nsk2_pack_mem(&v, "interop-master-key", NULL, 50000, 0,
                         NSK2_DEFAULT_BLOCK, box, sizeof box, &out_len, NULL) == VLT_OK);
    assert(fwrite(box, 1, out_len, fx) == out_len);
    fclose(fx);

    printf("PASS test_vault (NSK2 envelope, dual-slot, tamper/AAD, atomic BAK, wipe, Diceware=%s)\n", dw);
    return 0;
}
