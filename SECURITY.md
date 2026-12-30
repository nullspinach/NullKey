# Security Policy & Threat Model (`NSK2` — Build #18 / `v1.0.0`)

## Cryptographic Design

- **Container:** Fixed `64 KiB` (`65,536 B`) CSPRNG-padded binary envelope (`/sd/NULLKEY.VLT`). One master passphrase unlocks 2 logical menus (`PASSWORDS` and `2FA AUTH`).
- **Envelope Encryption:** Random 256-bit `DEK` encrypts inner `VLT2` payload via **streaming `AES-256-GCM`** (`128-bit` tag, fresh `96-bit` nonce per save, zero full-file heap allocation on save).
- **Key Wrapping:** Up to 2 slots (`Master`, optional `Recovery` via `tools/nullkey_companion.py`), each deriving a `256-bit` `KEK` via **`PBKDF2-HMAC-SHA256`** (`50,000` default iterations, selectable `50K / 100K / 150K`, max `2,000,000`, `128-bit` salt). Header bytes `0x00..0x2B` and **all key slots** are bound as GCM AAD.
- **Bounds & Format Validation:** Overflow-safe header validation (`payload_len <= sz - hdr - slots - tag`), strict checks on `type`, `totp_alg`, `totp_digits`, `totp_period`, `layout_ovr`, and `cadence_ovr`.
- **Radio-Off Entropy:** Early boot enables `bootloader_random_enable()` **before** `adc_oneshot` init to seed a SHA-256 CTR-DRBG mixed with `esp_fill_random()` on every call (ratcheted forward for backtracking resistance).
- **Atomic Persistence:** Writes `/sd/NK_SAVE.TMP` → `fflush` + `fsync` → renames previous valid `.VLT` to `.BAK` → renames `.TMP` to `.VLT`, rolling back `.BAK` on failure. Critical battery write guard blocks saves when unplugged and `< 3,250 mV`.
- **Rollback Guard:** Monotonic `vault_seq` (`uint64_t`) inside encrypted payload compared against NVS `last_seq`.
- **RAM Hygiene:** `ns_memzero()` volatile barrier wipes `DEK`, `KEK`, plaintext vault, session passphrase, setup temp buffers, typing buffer, portal RX/command buffers, and QR encoder workspaces.
- **Zero-Log Posture:** `CONFIG_ESP_CONSOLE_NONE=y`, `CONFIG_BOOT_ROM_LOG_ALWAYS_OFF=y`, `CONFIG_BT_NIMBLE_LOG_LEVEL_NONE=y`, `CONFIG_TINYUSB_DEBUG_LEVEL=0`, and **`0` log/`printf` hits** across active `firmware/main/*.{c,h,inc}`.

## Hardened Standalone BLE Stack (`hid_ble.c`)

- **LE Secure Connections ONLY:** `CONFIG_BT_NIMBLE_SM_LEGACY=n`, `CONFIG_BT_NIMBLE_SM_SC=y`, `CONFIG_BT_NIMBLE_SM_SC_ONLY=1`, `CONFIG_BT_NIMBLE_SM_LVL=3`, `ble_hs_cfg.sm_sec_lvl = 3`.
- **MITM Passkey Display:** `BLE_SM_IO_CAP_DISP_ONLY` with a fresh CSPRNG 6-digit passkey shown only during `BLE_GAP_EVENT_PASSKEY_ACTION`.
- **No Just Works fallback:** Rejects non-`DISP` IO modes; `ENC_CHANGE` terminates and deletes peers unless `encrypted && authenticated && bonded && key_size == 16`.
- **Protected GATT:** All HIDS characteristics (`0x2A4A`, `0x2A4B`, `0x2A4C`, `0x2A4D` × 3 including Report ID `2` Consumer Control `0x01AE`, `0x2A4E`, `0x2A22`, `0x2A32`) and report descriptors require `READ_ENC | READ_AUTHEN` (plus `WRITE_ENC | WRITE_AUTHEN` where writable).
- **Strict Subscription Gating:** Every keyboard, consumer (`0x01AE`), and sync notification checks `running && connected && encrypted && authenticated && bonded && key16_ok && cccd_subscribed`.
- **Silent CTS Clock Client (`0x1805`):** Starts only `1.2 s` **after** strict SC+MITM+bonded auth completes. Reads `0x2A0F` (TZ/DST) *before* `0x2A2B` (Current Time) and rejects unknown sentinels (`tz_q == -128` or outside `[-48, 56]`, `dst_q == 255` or not in `{0,2,4,8}`) so local time is never mistaken for UTC. Generation counter invalidates stale callbacks on disconnect.
- **Controlled Re-Pairing:** `REPEAT_PAIRING` only clears a stale peer during an explicit user-opened pairing window (`Fn+B` / `R` / `S` / `Fn+P`), never on unsolicited reconnects.

## Opt-In BLE Sync Portal (`Fn+P` — `ble_portal.c` + `portal_core.c`)

- **No Wi-Fi SoftAP, no backend, no internet interception.** Phone Wi-Fi/5G stays connected throughout.
- **Dual authentication:** Requires (1) bonded BLE LE SC + MITM 16 B key **and** (2) per-session CSPRNG **6-digit Portal PIN** checked in constant time (`ns_ct_eq`) with 5-strike lockout + 600 ms delay + 10-minute inactivity timeout.
- **Host-task isolation:** NimBLE host task (`4 KB` stack) only validates 4-byte framing and copies into a static buffer; all JSON parsing, crypto, and SD saves run strictly on the `16 KB` main task.
- **Passwords never leave the device** in `LIST` responses (`portal_core_format_item_json()` omits `password`, `totp_secret`, and `note`).
- **Open-source browser client:** Strict `<meta http-equiv="Content-Security-Policy" content="default-src 'self' 'unsafe-inline' data:; connect-src 'self'; img-src 'self' data:; base-uri 'none'; form-action 'none'">`, zero external assets, zero analytics, **GNU AGPL-3.0-or-later**. Anyone can verify `SHA256SUMS`, run locally on `127.0.0.1`, or self-host.

## Safe USB CDC Command Whitelist (optional `HID+SYNC` mode only)

Disabled in BLE-first mode and in `PURE HID` (`0x4003`) mode:
- `STATUS` — non-secret slot, SD, lock, clock, heap, battery, count, `.BAK` flag
- `TIME <unix_utc>` — only when unlocked or in `SCR_CLOCK_SYNC`
- `GET_VAULT_ENC` — raw encrypted `.VLT` bytes only
- `PUT_VAULT_ENC <len>` — locked only; validates full `NSK2` header, battery check, atomic `.BAK` rollback
- `OLD_FIRMWARE` — locked only; switches boot slot back to `ota_0`

## Honest Limitations & Non-Goals

The `ESP32-S3FN8` has **no Secure Element**, **no fuel-gauge IC**, and **0 MB PSRAM**:
- **NOT defended against:** Offline GPU cracking of a weak master passphrase, physical JTAG/memory extraction of *unlocked* RAM, host OS keyloggers/malware, or AiTM phishing proxies.
- **Best practices:** Use the built-in **6-word Diceware generator** (or longer), lock immediately (`Ctrl+L` / hold `Esc`), enable `SCRN OFF`, and store an offline backup of `/sd/NULLKEY.VLT`.
- **eFuses:** Flash Encryption & Secure Boot v2 are unburned on development/dual-boot builds so users can flash freely and keep `ota_0`.

## Reporting Vulnerabilities

Open a private security advisory on GitHub (**Security → Report a vulnerability**) at `https://github.com/nullspinach/NullKey/security/advisories`, or open a non-sensitive issue if it contains no exploit material.
