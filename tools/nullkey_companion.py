#!/usr/bin/env python3
"""
NullSpinach · NullKey Offline Companion CLI
- Convert KeePass CSV, Bitwarden JSON, otpauth:// URIs, and Google Authenticator
  otpauth-migration://offline?data=... bulk exports into encrypted NSK2 vaults.
- Interoperates byte-for-byte with firmware/main/crypto_vault.c.
- Sync UTC clock or transfer encrypted-only blobs over safe USB CDC.
"""
from __future__ import annotations

import argparse
import base64
import csv
import hashlib
import json
import os
import struct
import sys
import time
import urllib.parse
from dataclasses import dataclass, field
from pathlib import Path
from typing import List, Optional, Tuple

from cryptography.hazmat.primitives.ciphers.aead import AESGCM

NSK2_HDR_SIZE = 44
NSK2_SLOT_SIZE = 76
NSK2_SALT_SIZE = 16
NSK2_NONCE_SIZE = 12
NSK2_DEK_SIZE = 32
NSK2_TAG_SIZE = 16
NSK2_DEFAULT_BLOCK = 65536
NSK2_DEFAULT_ITERS = 150000
NSK2_MIN_ITERS = 50000
NSK2_MAX_ITERS = 2000000

FLAG_SPLIT_TOTP = 1 << 0
FLAG_HAS_RECOVERY = 1 << 1
FLAG_IS_TOTP_VAULT = 1 << 2

ENTRY_LOGIN = 0
ENTRY_TOTP_ONLY = 1
ENTRY_NOTE = 2

ENTRY_FLAG_FAV = 1 << 0
ENTRY_FLAG_HAS_TOTP = 1 << 1


@dataclass
class Entry:
    title: str
    username: str = ""
    password: str = ""
    totp_secret: str = ""
    note: str = ""
    entry_type: int = ENTRY_LOGIN
    fav: bool = False
    totp_alg: int = 0       # 0=SHA1, 1=SHA256, 2=SHA512
    totp_digits: int = 6    # 6 or 8
    totp_period: int = 30   # 30 or 60
    layout_ovr: int = 0
    cadence_ovr: int = 0


@dataclass
class Vault:
    vault_seq: int = 1
    flags: int = 0
    wifi_ssid: str = ""
    wifi_pass: str = ""
    entries: List[Entry] = field(default_factory=list)


def _put_str8(s: str) -> bytes:
    b = s.encode("utf-8")[:255]
    return bytes([len(b)]) + b


def _put_str16(s: str) -> bytes:
    b = s.encode("utf-8")[:65535]
    return struct.pack("<H", len(b)) + b


def _get_str8(buf: bytes, pos: int) -> Tuple[str, int]:
    ln = buf[pos]
    pos += 1
    return buf[pos:pos + ln].decode("utf-8"), pos + ln


def _get_str16(buf: bytes, pos: int) -> Tuple[str, int]:
    (ln,) = struct.unpack_from("<H", buf, pos)
    pos += 2
    return buf[pos:pos + ln].decode("utf-8"), pos + ln


def serialize_vault(v: Vault) -> bytes:
    if len(v.entries) > 64:
        raise ValueError(f"Vault exceeds 64-entry firmware limit ({len(v.entries)})")
    out = bytearray(b"VLT2")
    out += struct.pack("<QHH", v.vault_seq, len(v.entries), v.flags)
    out += _put_str8(v.wifi_ssid)
    out += _put_str8(v.wifi_pass)
    for e in v.entries:
        ef = (ENTRY_FLAG_FAV if e.fav else 0) | (ENTRY_FLAG_HAS_TOTP if e.totp_secret else 0)
        out += bytes([e.entry_type, ef, e.totp_alg, e.totp_digits, e.totp_period, e.layout_ovr, e.cadence_ovr])
        out += _put_str8(e.title[:35])
        out += _put_str8(e.username[:63])
        out += _put_str8(e.password[:95])
        out += _put_str8(e.totp_secret[:79])
        out += _put_str16(e.note[:255])
    return bytes(out)


def deserialize_vault(buf: bytes) -> Vault:
    if len(buf) < 16 or buf[:4] != b"VLT2":
        raise ValueError("Invalid VLT2 inner magic")
    seq, count, flags = struct.unpack_from("<QHH", buf, 4)
    pos = 16
    ssid, pos = _get_str8(buf, pos)
    wpass, pos = _get_str8(buf, pos)
    entries: List[Entry] = []
    for _ in range(count):
        etype, ef, alg, digits, period, lay, cad = buf[pos:pos + 7]
        pos += 7
        title, pos = _get_str8(buf, pos)
        user, pos = _get_str8(buf, pos)
        pw, pos = _get_str8(buf, pos)
        totp, pos = _get_str8(buf, pos)
        note, pos = _get_str16(buf, pos)
        entries.append(Entry(
            title=title, username=user, password=pw, totp_secret=totp, note=note,
            entry_type=etype, fav=bool(ef & ENTRY_FLAG_FAV),
            totp_alg=alg, totp_digits=digits or 6, totp_period=period or 30,
            layout_ovr=lay, cadence_ovr=cad,
        ))
    if pos != len(buf):
        raise ValueError("Trailing bytes in VLT2 payload")
    return Vault(vault_seq=seq, flags=flags, wifi_ssid=ssid, wifi_pass=wpass, entries=entries)


def _derive_kek(passphrase: str, salt: bytes, iters: int) -> bytes:
    return hashlib.pbkdf2_hmac("sha256", passphrase.encode("utf-8"), salt, iters, dklen=NSK2_DEK_SIZE)


def pack_nsk2(v: Vault, master_pass: str, recovery_pass: Optional[str] = None,
              kdf_iters: int = NSK2_DEFAULT_ITERS, header_flags: int = 0,
              block_size: int = NSK2_DEFAULT_BLOCK) -> bytes:
    if not master_pass:
        raise ValueError("Master passphrase required")
    if not (NSK2_MIN_ITERS <= kdf_iters <= NSK2_MAX_ITERS):
        raise ValueError("kdf_iters out of bounds")
    plain = serialize_vault(v)
    slot_count = 2 if recovery_pass else 1
    if slot_count == 2:
        header_flags |= FLAG_HAS_RECOVERY
    else:
        header_flags &= ~FLAG_HAS_RECOVERY
    slots_bytes = slot_count * NSK2_SLOT_SIZE
    used = NSK2_HDR_SIZE + slots_bytes + len(plain) + NSK2_TAG_SIZE
    if used > block_size:
        raise ValueError(f"Vault too large ({used} > {block_size})")

    data_nonce = os.urandom(NSK2_NONCE_SIZE)
    hdr = b"NSK2" + struct.pack("<HHBBHII", 2, header_flags, 1, slot_count, 0, kdf_iters, block_size)
    hdr += data_nonce + struct.pack("<I", len(plain)) + b"\x00" * 8
    assert len(hdr) == NSK2_HDR_SIZE

    dek = os.urandom(NSK2_DEK_SIZE)
    slots = bytearray()
    for idx, pw in enumerate([master_pass] + ([recovery_pass] if recovery_pass else [])):
        salt = os.urandom(NSK2_SALT_SIZE)
        wnonce = os.urandom(NSK2_NONCE_SIZE)
        kek = _derive_kek(pw, salt, kdf_iters)
        aad = hdr + bytes([idx]) + salt + wnonce
        wrapped_and_tag = AESGCM(kek).encrypt(wnonce, dek, aad)
        slots += salt + wnonce + wrapped_and_tag

    data_aad = hdr + bytes(slots)
    ct_and_tag = AESGCM(dek).encrypt(data_nonce, plain, data_aad)
    blob = hdr + bytes(slots) + ct_and_tag
    if len(blob) < block_size:
        blob += os.urandom(block_size - len(blob))
    return blob


def unpack_nsk2(blob: bytes, passphrase: str) -> Tuple[Vault, int, int]:
    if len(blob) < NSK2_HDR_SIZE + NSK2_SLOT_SIZE + NSK2_TAG_SIZE or blob[:4] != b"NSK2":
        raise ValueError("Invalid NSK2 container")
    ver, hflags, kdf_id, slot_count, reserved, kdf_iters, block_size = struct.unpack_from("<HHBBHII", blob, 4)
    if ver != 2 or kdf_id != 1 or reserved != 0 or not (1 <= slot_count <= 2) or block_size != len(blob):
        raise ValueError("Unsupported or corrupt NSK2 header")
    data_nonce = blob[0x14:0x20]
    (payload_len,) = struct.unpack_from("<I", blob, 0x20)
    hdr = blob[:NSK2_HDR_SIZE]
    slots_bytes = slot_count * NSK2_SLOT_SIZE
    slots = blob[NSK2_HDR_SIZE:NSK2_HDR_SIZE + slots_bytes]

    dek = None
    for idx in range(slot_count):
        sl = slots[idx * NSK2_SLOT_SIZE:(idx + 1) * NSK2_SLOT_SIZE]
        salt, wnonce, w_and_tag = sl[:16], sl[16:28], sl[28:76]
        kek = _derive_kek(passphrase, salt, kdf_iters)
        aad = hdr + bytes([idx]) + salt + wnonce
        try:
            dek = AESGCM(kek).decrypt(wnonce, w_and_tag, aad)
            break
        except Exception:
            continue
    if dek is None:
        raise ValueError("Authentication failed (wrong passphrase or tampered slot)")

    ct_start = NSK2_HDR_SIZE + slots_bytes
    ct_and_tag = blob[ct_start:ct_start + payload_len + NSK2_TAG_SIZE]
    data_aad = hdr + slots
    plain = AESGCM(dek).decrypt(data_nonce, ct_and_tag, data_aad)
    return deserialize_vault(plain), hflags, kdf_iters


# ---------------- Protobuf parser for Google Authenticator export ----------------

def _read_varint(buf: bytes, pos: int) -> Tuple[int, int]:
    shift = 0
    val = 0
    while True:
        b = buf[pos]
        pos += 1
        val |= (b & 0x7F) << shift
        if not (b & 0x80):
            return val, pos
        shift += 7


def _parse_otp_params(msg: bytes) -> Optional[Entry]:
    pos = 0
    secret = b""
    name = ""
    issuer = ""
    alg_enum = 1
    digits_enum = 1
    otp_type = 2
    while pos < len(msg):
        tag, pos = _read_varint(msg, pos)
        field_num, wire = tag >> 3, tag & 7
        if wire == 2:
            ln, pos = _read_varint(msg, pos)
            val = msg[pos:pos + ln]
            pos += ln
            if field_num == 1:
                secret = val
            elif field_num == 2:
                name = val.decode("utf-8", errors="replace")
            elif field_num == 3:
                issuer = val.decode("utf-8", errors="replace")
        elif wire == 0:
            val, pos = _read_varint(msg, pos)
            if field_num == 4:
                alg_enum = val
            elif field_num == 5:
                digits_enum = val
            elif field_num == 6:
                otp_type = val
        else:
            break
    if otp_type == 1:
        print(f"SKIP HOTP (unsupported in v1): {issuer or name}", file=sys.stderr)
        return None
    if not secret:
        return None
    b32 = base64.b32encode(secret).decode("ascii").rstrip("=")
    alg_map = {1: 0, 2: 1, 3: 2}
    digits = 8 if digits_enum == 2 else 6
    title = issuer or (name.split(":", 1)[0] if ":" in name else name) or "2FA"
    user = name.split(":", 1)[1].strip() if ":" in name else name
    return Entry(
        title=title[:35], username=user[:63], totp_secret=b32,
        entry_type=ENTRY_TOTP_ONLY, totp_alg=alg_map.get(alg_enum, 0),
        totp_digits=digits, totp_period=30,
    )


def parse_google_migration_uri(uri: str) -> List[Entry]:
    parsed = urllib.parse.urlparse(uri.strip())
    if parsed.scheme != "otpauth-migration":
        raise ValueError("Expected otpauth-migration:// URI")
    qs = urllib.parse.parse_qs(parsed.query)
    if "data" not in qs:
        raise ValueError("Missing data parameter")
    raw = base64.b64decode(qs["data"][0])
    entries: List[Entry] = []
    pos = 0
    while pos < len(raw):
        tag, pos = _read_varint(raw, pos)
        field_num, wire = tag >> 3, tag & 7
        if wire == 2 and field_num == 1:
            ln, pos = _read_varint(raw, pos)
            e = _parse_otp_params(raw[pos:pos + ln])
            pos += ln
            if e:
                entries.append(e)
        elif wire == 2:
            ln, pos = _read_varint(raw, pos)
            pos += ln
        elif wire == 0:
            _, pos = _read_varint(raw, pos)
        else:
            break
    return entries


def parse_otpauth_uri(uri: str) -> Entry:
    parsed = urllib.parse.urlparse(uri.strip())
    if parsed.scheme != "otpauth" or parsed.netloc.lower() != "totp":
        raise ValueError("Only otpauth://totp/... is supported")
    qs = urllib.parse.parse_qs(parsed.query)
    secret = qs.get("secret", [""])[0].replace(" ", "").upper()
    if not secret:
        raise ValueError("Missing TOTP secret")
    label = urllib.parse.unquote(parsed.path.lstrip("/"))
    issuer = qs.get("issuer", [""])[0] or (label.split(":", 1)[0] if ":" in label else label)
    user = label.split(":", 1)[1].strip() if ":" in label else label
    alg_s = qs.get("algorithm", ["SHA1"])[0].upper()
    alg = {"SHA1": 0, "SHA256": 1, "SHA512": 2}.get(alg_s, 0)
    digits = 8 if qs.get("digits", ["6"])[0] == "8" else 6
    period = 60 if qs.get("period", ["30"])[0] == "60" else 30
    return Entry(title=issuer[:35], username=user[:63], totp_secret=secret,
                 entry_type=ENTRY_TOTP_ONLY, totp_alg=alg, totp_digits=digits, totp_period=period)


def import_keepass_csv(path: Path) -> List[Entry]:
    out: List[Entry] = []
    with path.open("r", encoding="utf-8-sig", newline="") as f:
        for row in csv.DictReader(f):
            title = (row.get("Title") or row.get("name") or "").strip()
            if not title:
                continue
            totp = (row.get("TOTP Seed") or row.get("totp") or "").strip()
            if totp.startswith("otpauth://"):
                totp = parse_otpauth_uri(totp).totp_secret
            out.append(Entry(
                title=title[:35],
                username=(row.get("Username") or row.get("username") or "").strip()[:63],
                password=(row.get("Password") or row.get("password") or "")[:95],
                totp_secret=totp[:79],
                note=(row.get("Notes") or row.get("notes") or "")[:255],
            ))
    return out


def import_bitwarden_json(path: Path) -> List[Entry]:
    doc = json.loads(path.read_text(encoding="utf-8"))
    out: List[Entry] = []
    for item in doc.get("items", []):
        if item.get("type") not in (1, 2):
            continue
        login = item.get("login") or {}
        totp = (login.get("totp") or "").strip()
        alg, digits, period = 0, 6, 30
        if totp.startswith("otpauth://"):
            pe = parse_otpauth_uri(totp)
            totp, alg, digits, period = pe.totp_secret, pe.totp_alg, pe.totp_digits, pe.totp_period
        out.append(Entry(
            title=(item.get("name") or "Entry")[:35],
            username=(login.get("username") or "")[:63],
            password=(login.get("password") or "")[:95],
            totp_secret=totp[:79],
            note=(item.get("notes") or "")[:255],
            entry_type=ENTRY_NOTE if item.get("type") == 2 else ENTRY_LOGIN,
            fav=bool(item.get("favorite", False)),
            totp_alg=alg, totp_digits=digits, totp_period=period,
        ))
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description="NullKey offline companion CLI")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_sync = sub.add_parser("sync-time", help="Sync UTC clock over USB CDC")
    p_sync.add_argument("--port", required=True)

    p_stat = sub.add_parser("status", help="Read non-secret device STATUS")
    p_stat.add_argument("--port", required=True)

    p_build = sub.add_parser("pack", help="Create NSK2 vault from CSV/JSON/migration URI")
    p_build.add_argument("--out", required=True, type=Path)
    p_build.add_argument("--passphrase", required=True)
    p_build.add_argument("--recovery", default=None)
    p_build.add_argument("--keepass-csv", type=Path)
    p_build.add_argument("--bitwarden-json", type=Path)
    p_build.add_argument("--gauth-uri", action="append", default=[])
    p_build.add_argument("--wifi-ssid", default="")
    p_build.add_argument("--wifi-pass", default="")
    p_build.add_argument("--iters", type=int, default=NSK2_DEFAULT_ITERS)

    p_push = sub.add_parser("push-enc", help="Push pre-encrypted NSK2 file over USB CDC")
    p_push.add_argument("--port", required=True)
    p_push.add_argument("--file", required=True, type=Path)

    args = ap.parse_args()
    if args.cmd == "pack":
        v = Vault(vault_seq=1, wifi_ssid=args.wifi_ssid, wifi_pass=args.wifi_pass)
        if args.keepass_csv:
            v.entries.extend(import_keepass_csv(args.keepass_csv))
        if args.bitwarden_json:
            v.entries.extend(import_bitwarden_json(args.bitwarden_json))
        for u in args.gauth_uri:
            if u.startswith("otpauth-migration://"):
                v.entries.extend(parse_google_migration_uri(u))
            else:
                v.entries.append(parse_otpauth_uri(u))
        blob = pack_nsk2(v, args.passphrase, args.recovery, kdf_iters=args.iters)
        args.out.write_bytes(blob)
        print(f"Wrote {len(blob)} bytes ({len(v.entries)} entries) -> {args.out}")
        return 0

    import serial  # local import so offline pack needs no serial port
    with serial.Serial(args.port, 115200, timeout=2) as ser:
        if args.cmd == "status":
            ser.write(b"STATUS\n")
            print(ser.readline().decode("utf-8", errors="replace").strip())
        elif args.cmd == "sync-time":
            ser.write(f"TIME {int(time.time())}\n".encode("ascii"))
            print(ser.readline().decode("utf-8", errors="replace").strip())
        elif args.cmd == "push-enc":
            data = args.file.read_bytes()
            if data[:4] != b"NSK2":
                print("ERROR: file is not NSK2 encrypted", file=sys.stderr)
                return 1
            ser.write(f"PUT_VAULT_ENC {len(data)}\n".encode("ascii"))
            ready = ser.readline().decode("utf-8", errors="replace").strip()
            if ready != "READY":
                print(f"ERROR: device replied {ready!r}", file=sys.stderr)
                return 1
            ser.write(data)
            print(ser.readline().decode("utf-8", errors="replace").strip())
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
