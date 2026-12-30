# Security & `NSK2` Architecture Deep Dive (Build #18)

## `NSK2` Vault Binary Format (`/sd/NULLKEY.VLT`)

Every vault file is fixed-padded with CSPRNG bytes to **`65,536 B` (`64 KiB`)** so file size leaks nothing about how many accounts or how long your passwords are.

```text
Offset   Size     Field
────────────────────────────────────────────────────────────────
0x00     4 B      Magic: "NSK2"
0x04     2 B      Version: 2 (little-endian)
0x06     2 B      header_flags (bit0 split, bit1 recovery, bit2 totp)
0x08     1 B      kdf_id (1 = PBKDF2-HMAC-SHA256)
0x09     1 B      slot_count (1 = Master only, 2 = Master + Recovery)
0x0A     2 B      reserved (0)
0x0C     4 B      kdf_iters (default 50,000; range 50,000..2,000,000)
0x10     4 B      block_size (65,536 B)
0x14    12 B      payload GCM nonce (fresh CSPRNG per save)
0x20     4 B      plaintext payload_len
0x24     8 B      reserved / padding -> total header = 44 B (0x2C)
────────────────────────────────────────────────────────────────
0x2C   76 B × N   Key Wrap Slots (1..2 slots):
                    16 B salt + 12 B wrap_nonce + 32 B wrapped_DEK + 16 B GCM tag
────────────────────────────────────────────────────────────────
...     var       AES-256-GCM encrypted inner VLT2 payload
                  (AAD = Header[0..43] || Slots[0..76*N - 1])
...    pad        CSPRNG random padding up to block_size - 16
end-16   16 B     AES-256-GCM authentication tag
```

### Capacity & Entry Limits (`crypto_vault.h`)
- **Max entries:** **`64`** (`VAULT_MAX_ENTRIES`) — note a Login **with** a linked 2FA seed uses 2 slots (`1` Login + `1` `ENTRY_TOTP_ONLY` linked via `@LINK:<title>`).
- **Field caps:** `title` 35 chars · `username` 63 chars · `password` 95 chars · `totp_secret` 79 chars · `note` 255 chars.
- **Anti-rollback:** Encrypted `vault_seq` (`uint64_t`) increments on every save and is checked against NVS `last_seq` on unlock.

### Atomic Save Pipeline (Power-Loss Safe)
1. Refuse unplugged saves if battery `< 3,250 mV`.
2. Stream-encrypt `VLT2` directly to `/sd/NK_SAVE.TMP` (zero full-file RAM buffer needed!).
3. `fflush()` + `fsync()` + check `fclose() == 0`.
4. Rename previous valid `/sd/NULLKEY.VLT` → `/sd/NULLKEY.BAK`.
5. Rename `/sd/NK_SAVE.TMP` → `/sd/NULLKEY.VLT`. On failure, roll back `.BAK` → `.VLT`.

---

## BLE HOGP & Security Stack (`hid_ble.c`)

- **Standard Services:**
  - `0x180A` Device Information (`NullSpinach` / `NullKey-Adv` / `NSK2-0001`, PnP ID `0x303A:0x4002`)
  - `0x180F` Battery Service (`0x2A19`, Read + Notify, live filtered LiPo `%`)
  - `0x1812` HID Service (`Report Mode` + `Boot Mode`):
    - **Report ID `1` Input** (`8 B`): standard keyboard modifier + reserved + 6 keycodes
    - **Report ID `1` Output** (`1 B`): host LED state
    - **Report ID `2` Input** (`1 B`): Consumer Control **`0x01AE` (`AL Keyboard Layout`)** (`Input Data,Var,Abs`, 1-bit toggle + 7-bit const pad) — pops/hides iOS/iPadOS touch keyboard without disconnecting BLE!
- **Custom Opt-In Service:** `7a9e0001-4b2c-4f8d-9c31-6e5a8d10b4c7` (only advertised in Scan Response while `Fn+P` is active; `11 B name + 18 B UUID128 = 29 B ≤ 31 B`).
- **GATT Client:** Current Time Service (`0x1805`) reading `0x2A0F` (Local Time Info) + `0x2A2B` (Current Time) `1.2 s` post-auth.
- **Key NimBLE `sdkconfig` Hardening:**
  - `CONFIG_BT_NIMBLE_MAX_CCCDS=20` (5 notify chars × 3 bonds = 15 ≤ 20 — prevents silent CCCD eviction!)
  - `CONFIG_BT_NIMBLE_ATT_PREFERRED_MTU=247`
  - `CONFIG_BT_NIMBLE_SM_LEGACY=n`, `SM_SC=y`, `SM_SC_ONLY=1`, `SM_LVL=3`
  - `CONFIG_BT_NIMBLE_LOG_LEVEL_NONE=y`
  - `CONFIG_ESP_MAIN_TASK_STACK_SIZE=16384` (all JSON parsing/crypto/SD writes execute here, never on the `4 KB` NimBLE host task!)
  - **No Wi-Fi / no lwIP / no CDC-NCM / no TLS cert bundle** — saves `~135 KB` flash and shrinks the attack surface drastically.

---

## Key Firmware Modules (`firmware/main/`)

| File | Responsibility |
|---|---|
| `app_main.c` | State machine across 18 screens, hotkeys, NVS prefs, auto-lock, charging poll, CDC whitelist |
| `board.c` | ST7789V2 striped DMA display, `TCA8418` kbd, `SPI2` SD mount, filtered battery OCV, `BMI270` IMU, WS2812 RMT |
| `crypto_vault.c` | `NSK2` streaming envelope encryption, PBKDF2-SHA256, CTR-DRBG, Diceware, `ns_memzero`, `ns_ct_eq` |
| `totp.c` | RFC 6238 `SHA-1` / `SHA-256` / `SHA-512` + strict Base32 decoder |
| `hid_ble.c` | Hardened NimBLE HOGP (`Report ID 1 + 2`), `0x1805` CTS client, `nksync` GATT service |
| `hid_usb.c` | Optional TinyUSB Pure HID (`0x4003`) / Composite HID+CDC (`0x4001`) |
| `hid_layouts.c` | `US / UK / DE / FR / ES` scancode maps + dead-key rejection |
| `portal_core.c` | Transport-agnostic portal auth, PIN rate-limit, staging, `@LINK:` preservation, JSON formatting |
| `ble_portal.c` | 4-byte BLE framing, host-task handoff, flat JSON extractor, command dispatcher |
| `clock_sync.c` | `DS3231` / `BM8563` I2C RTC driver, manual UTC parser, BLE CTS `0x1805` UTC converter |
| `ns_keymap.c` | `TCA8418` 56-key matrix decoder + dynamic nav/text toggle |
| `qrcode_min.c` | ISO/IEC 18004 Level-L Versions 1–5 QR encoder |
| `ui_art.c` / `buddy.c` | 18 screens, 6 lock skins, 100 palettes, 100 Buddy faces, `4×7` bolt icon |
| `sound_fx.c` | `ES8311` synth jingle & clicks (`Fn+M` mute) |

For threat model & non-goals, see **[../SECURITY.md](../SECURITY.md)**.
