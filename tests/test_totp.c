#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "totp.h"

int main(void)
{
    /* RFC 6238 Appendix B official test vectors (secret = "12345678901234567890") */
    const char *sec_sha1 = "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ";
    /* SHA-256 secret (32 bytes): "12345678901234567890123456789012" */
    const char *sec_sha256 = "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQGEZA====";
    /* SHA-512 secret (64 bytes): "1234567890...34" */
    const char *sec_sha512 =
        "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ"
        "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQGEZDGNA=";

    struct { uint64_t t; const char *s1, *s256, *s512; } vecs[] = {
        {59ULL,          "94287082", "46119246", "90693936"},
        {1111111109ULL,  "07081804", "68084774", "25091201"},
        {1111111111ULL,  "14050471", "67062674", "99943326"},
        {1234567890ULL,  "89005924", "91819424", "93441116"},
        {2000000000ULL,  "69279037", "90698825", "38618901"},
        {20000000000ULL, "65353130", "77737706", "47863826"},
    };

    char code[16];
    uint8_t rem = 0;
    for (size_t i = 0; i < sizeof vecs / sizeof vecs[0]; ++i) {
        assert(totp_generate(sec_sha1, vecs[i].t, TOTP_ALG_SHA1, 8, 30, code, sizeof code, &rem));
        assert(strcmp(code, vecs[i].s1) == 0);
        assert(totp_generate(sec_sha256, vecs[i].t, TOTP_ALG_SHA256, 8, 30, code, sizeof code, &rem));
        assert(strcmp(code, vecs[i].s256) == 0);
        assert(totp_generate(sec_sha512, vecs[i].t, TOTP_ALG_SHA512, 8, 30, code, sizeof code, &rem));
        assert(strcmp(code, vecs[i].s512) == 0);
    }

    /* 6-digit forgiving Base32 with spaces/hyphens/lowercase */
    assert(totp_generate("gezd-gnbv gy3t qojq gezd-gnbv gy3t qojq", 59ULL, TOTP_ALG_SHA1, 6, 30, code, sizeof code, &rem));
    assert(strcmp(code, "287082") == 0);
    assert(rem == 1); /* 30 - (59 % 30) = 1s left! */

    char spaced[16];
    totp_format_spaced(code, spaced, sizeof spaced);
    assert(strcmp(spaced, "287 082") == 0);

    /* Reject bad Base32 characters */
    uint8_t raw[32];
    assert(totp_base32_decode("JBSWY3DP!189", raw, sizeof raw) < 0);
    assert(!totp_generate("INVALID!KEY", 59ULL, TOTP_ALG_SHA1, 6, 30, code, sizeof code, NULL));
    assert(!totp_generate(sec_sha1, 59ULL, TOTP_ALG_SHA1, 7, 30, code, sizeof code, NULL));
    assert(!totp_generate(sec_sha1, 59ULL, TOTP_ALG_SHA1, 6, 15, code, sizeof code, NULL));

    printf("PASS test_totp (RFC 6238 SHA1/SHA256/SHA512 x 6 timestamps + Base32 edge cases)\n");
    return 0;
}
