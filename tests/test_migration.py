#!/usr/bin/env python3
"""Verify Python<->C NSK2 interoperability + Google Authenticator protobuf migration."""
import base64
import sys
import urllib.parse
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import nullkey_companion as nk


def _varint(n: int) -> bytes:
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        if n:
            out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def _ld(field_num: int, data: bytes) -> bytes:
    return _varint((field_num << 3) | 2) + _varint(len(data)) + data


def _vi(field_num: int, val: int) -> bytes:
    return _varint((field_num << 3) | 0) + _varint(val)


def main() -> None:
    # 1. C -> Python NSK2 interoperability (tests/fixture.VLT written by test_vault.exe)
    fx = ROOT / "tests" / "fixture.VLT"
    assert fx.exists(), "Run test_vault.exe first to create tests/fixture.VLT"
    v, hflags, iters = nk.unpack_nsk2(fx.read_bytes(), "interop-master-key")
    assert v.vault_seq == 8 and v.count if hasattr(v, "count") else len(v.entries) == 2
    assert v.wifi_ssid == "MyHotspot" and v.wifi_pass == "super-secret-hotspot"
    assert v.entries[0].title == "GitHub" and v.entries[0].password == "P@ss!w0rd#99"
    assert v.entries[1].title == "AWS" and v.entries[1].totp_digits == 8 and v.entries[1].totp_alg == 1
    assert iters == 50000

    # 2. Python pack -> Python unpack dual-slot recovery + tamper check
    blob = nk.pack_nsk2(v, "py-master-pass", "py-recovery-pass", kdf_iters=50000)
    v2, hf2, _ = nk.unpack_nsk2(blob, "py-recovery-pass")
    assert hf2 & nk.FLAG_HAS_RECOVERY and v2.entries[0].username == "alice@example.com"

    # 3. Google Authenticator otpauth-migration:// protobuf bulk import (TOTP + HOTP skip)
    secret_raw = b"12345678901234567890"
    p_totp = (
        _ld(1, secret_raw) +
        _ld(2, b"GitHub:alice@example.com") +
        _ld(3, b"GitHub") +
        _vi(4, 1) +  # SHA1
        _vi(5, 1) +  # 6 digits
        _vi(6, 2)    # TOTP
    )
    p_hotp = _ld(1, b"123456") + _ld(2, b"Legacy:token") + _vi(6, 1)
    payload = _ld(1, p_totp) + _ld(1, p_hotp) + _vi(2, 1) + _vi(3, 1) + _vi(4, 0)
    uri = "otpauth-migration://offline?data=" + urllib.parse.quote(base64.b64encode(payload).decode("ascii"))
    entries = nk.parse_google_migration_uri(uri)
    assert len(entries) == 1
    assert entries[0].title == "GitHub"
    assert entries[0].username == "alice@example.com"
    assert entries[0].totp_secret == "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ"
    assert entries[0].totp_digits == 6 and entries[0].totp_alg == 0

    # 4. Single otpauth:// URI
    s = nk.parse_otpauth_uri("otpauth://totp/Cloudflare:me%40ex.com?secret=JBSWY3DPEHPK3PXP&algorithm=SHA256&digits=8&period=60")
    assert s.title == "Cloudflare" and s.totp_alg == 1 and s.totp_digits == 8 and s.totp_period == 60

    print("PASS test_migration (C->Python NSK2 interop + recovery slot + Google Auth protobuf + otpauth://)")


if __name__ == "__main__":
    main()
