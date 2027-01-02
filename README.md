<div align="center">

<img src="previews/nullkey_boot_keyturn.gif" width="480" alt="NullKey Key-Turn Boot Animation">

# NullSpinach · NullKey (`零鍵`)

**Offline-first hardware password manager & TOTP 2FA authenticator for the M5Stack Cardputer-Adv**  
*Small leaf. Big dreams. No logs.*

[![License: AGPL-3.0-or-later](https://img.shields.io/badge/License-AGPL--3.0--or--later-B53A29.svg?style=flat-square)](LICENSE)
[![Platform](https://img.shields.io/badge/Hardware-M5Stack%20Cardputer--Adv%20(ESP32--S3)-1F2F3E.svg?style=flat-square)](docs/Hardware-and-Battery.md)
[![Cipher](https://img.shields.io/badge/Vault-NSK2%20%7C%20AES--256--GCM%20%7C%20PBKDF2-446234.svg?style=flat-square)](docs/Security-and-Architecture.md)
[![BLE](https://img.shields.io/badge/BLE-LE%20SC%20%2B%20MITM%20%2B%20CTS%20%2B%200x01AE-1F2F3E.svg?style=flat-square)](docs/Security-and-Architecture.md)
[![Logs](https://img.shields.io/badge/Runtime%20Logs-ZERO-1A1916.svg?style=flat-square)](SECURITY.md)
[![Release](https://img.shields.io/badge/Release-v1.0.0-E63224.svg?style=flat-square)](https://github.com/nullspinach/NullKey/releases/tag/v1.0.0)
[![Live Portal](https://img.shields.io/badge/BLE%20Portal-Live%20%26%20Self--Hostable-B53A29.svg?style=flat-square)](https://nullkey-nullspinach.vercel.app/)

**[Live Web Portal](https://nullkey-nullspinach.vercel.app/)** · **[v1.0.0 Releases](https://github.com/nullspinach/NullKey/releases)** · **[Full Wiki / Docs](#-complete-documentation-wiki)** · **[Self-Host Guide](docs/Portal-and-Self-Hosting.md)** · **[Security Policy](SECURITY.md)**

</div>

---

## Why NullKey?

Most hardware password managers rely on closed firmware, proprietary desktop apps, or cloud portals you just have to *trust*. **NullKey (`零鍵`)** is completely open source under **[GNU AGPL-3.0-or-later](LICENSE)** — **firmware, companion script, cryptographic format, and the Web Bluetooth sync portal**. If anyone modifies it or hosts a modified portal, they must publish their source too.

- **Zero Wi-Fi, zero cloud, zero backend, zero logs.** Your vault stays encrypted on your MicroSD card (`/sd/NULLKEY.VLT`).
- **Works universally over Bluetooth LE** (and optional USB-C HID) — **verified on iPhone 15 Pro, Android, Windows, macOS, and Linux**.
- **One-tap iPhone touch keyboard toggle (`Fn+K`)** — pops or hides iOS's native keyboard system-wide *without disconnecting Bluetooth* (Consumer Control `0x01AE` `AL Keyboard Layout`).
- **Silent automatic Bluetooth clock sync (`0x1805` CTS)** — pulls accurate UTC time straight from your iPhone 1.2 s after pairing so TOTP 2FA works with **no app and no Wi-Fi disconnect**.
- **Open-source Kyoto *washi* Web Bluetooth portal (`Fn+P`)** — use our zero-backend hosted copy at **[nullkey-nullspinach.vercel.app](https://nullkey-nullspinach.vercel.app/)**, run it offline on `127.0.0.1`, or host your own copy in 60 seconds.

---

## Visual Preview

<div align="center">
  <img src="previews/nullkey_ble_portal_preview.png" width="760" alt="NullKey Japanese-Art Offline Web Bluetooth Sync Portal">
  <br>
  <sub><b>Web Bluetooth Sync Portal (v18.1)</b> — zero external assets, strict <code>connect-src 'self'</code> CSP, Washi light / Sumi dark themes, tactile PIN pad, built-in <code>Keys</code> soft keyboard for iOS Bluefy, and Bitwarden / Chrome CSV bulk import.</sub>
</div>

<br>

<div align="center">
  <img src="previews/nullkey_full_ui_suite.png" width="760" alt="NullKey Full 18-Screen Cardputer-Adv UI Suite">
  <br>
  <sub><b>18 handcrafted pixel screens</b> on the 240×135 ST7789V2 display — <b>6 lock-screen skins</b>, <b>100 palettes</b> (<code>Fn+C</code>), and <b>100 NullSpinach Buddy reactions</b> (<code>Fn+G</code>).</sub>
</div>

---

## Architecture at a Glance

```mermaid
flowchart LR
    subgraph Host["Phone / Laptop (iOS, Android, PC, Mac, Linux)"]
        OS["OS Keyboard Receiver\n(HID Boot / Report)"]
        CTS["Clock Source\n(CTS 0x1805 / TZ 0x2A0F)"]
        Browser["Open-Source Static Portal\n(Chrome / Edge / iOS Bluefy)\n0 Backend · connect-src 'self'"]
    end

    subgraph Adv["M5Stack Cardputer-Adv (ESP32-S3FN8 · Zero Logs)"]
        BLE["NimBLE HOGP Stack\nLE SC + MITM Passkey + 16B Key\nReport ID 1: KBD · ID 2: 0x01AE"]
        USB["Optional TinyUSB HID\n(Fn+H -> BT/USB -> 1)\nSafe CDC Whitelist"]
        Core["portal_core + app_main\nRAM-Only Plaintext\nAuto-Lock + Quick-PIN"]
        Crypto["NSK2 Crypto Engine\nPBKDF2-SHA256 + AES-256-GCM\n64 KiB CSPRNG Padded"]
        SD["MicroSD (/sd/NULLKEY.VLT)\nAtomic .TMP -> fsync -> .BAK"]
    end

    OS <-->|"Encrypted HID"| BLE
    CTS -->|"1.2s Post-Auth UTC"| BLE
    Browser <-->|"Framed GATT 7a9e0001..0004\n+ 6-Digit Portal PIN"| BLE
    OS <-->|"Optional Wired"| USB
    BLE <--> Core
    USB <--> Core
    Core <--> Crypto
    Crypto <--> SD
```

---

## Feature Matrix (Build #18 · `v1.0.0`)

| Capability | Details |
|---|---|
| **Bluetooth HID Keyboard** | Standalone NimBLE HOGP (`0x180A`, `0x180F`, `0x1812`), LE Secure Connections ONLY, MITM 6-digit passkey, 16-byte key, 3 pairing slots (`NullKey-1..3`), auto-re-pair guards |
| **iOS Touch Keyboard Toggle** | **`Fn+K`** sends Consumer Control `0x01AE` (`AL Keyboard Layout`) — shows/hides iOS keyboard without disconnecting BLE |
| **Silent BLE Clock Sync** | Automatic **Current Time Service (`0x1805`)** client (`0x2A0F` + `0x2A2B`) with `-128` / `255` unknown sentinel guards, TZ/DST → UTC conversion |
| **Optional USB-C HID** | Single-interface Pure Boot Keyboard (`0x4003`) or Composite `HID+SYNC` (`0x4001`, non-secret CDC whitelist). Switch anytime in `Fn+H → BT/USB → 1` |
| **5 Keyboard Layouts** | `US-QWERTY`, `UK-QWERTY`, `DE-QWERTZ`, `FR-AZERTY`, `ES-QWERTY` with pre-type dead-key rejection |
| **Vault Encryption (`NSK2`)** | Single `/sd/NULLKEY.VLT`, `64 KiB` CSPRNG-padded, random 256-bit `DEK`, streaming `AES-256-GCM` + header/slots AAD, `PBKDF2-HMAC-SHA256` (`50K` / `100K` / `150K`, max `2M`), atomic `.TMP → fsync → .BAK → .VLT` |
| **2 Menus, 1 Passphrase** | **`[1] PASSWORDS`** (logins + secure notes) and **`[2] 2FA AUTH`** (RFC 6238 SHA-1/256/512, 6/8 digits, 30/60 s, `<2s` roll guard, rename-safe `@LINK:` account binding) |
| **Wireless Sync Portal (`Fn+P`)** | Zero-cable Web Bluetooth GATT (`7a9e0001..0004`), single + bulk CSV import (Bitwarden/Chrome auto-detect), `otpauth://` parser, atomic 1-write commit, keeps phone Wi-Fi/5G alive |
| **Hardware UX & Battery** | Filtered `GPIO 10` 2:1 LiPo OCV meter, instant laptop C-to-C charging detection (`usb_serial_jtag_is_connected`), `4×7` lightning bolt + `CHG ON`/`CHG FUL`, `SCRN OFF` timeout (`15/30/60/120S/OFF`), `Fn+M` mute, 6 lock skins, 100 palettes, 100 Buddy faces |
| **Reveal & QR Fallback** | `V` chunked 15 s auto-wipe reveal, `Q` on-device ISO/IEC 18004 Level-L QR V1–V5 generator |
| **Zero-Log Build** | `CONFIG_ESP_CONSOLE_NONE=y`, `CONFIG_BOOT_ROM_LOG_ALWAYS_OFF=y`, `CONFIG_BT_NIMBLE_LOG_LEVEL_NONE=y`, `0` log/printf hits in active `firmware/main/` |

---

## Complete Documentation Wiki

Everything about NullKey lives cleanly inside **`docs/`** — readable right here on GitHub or offline in the cloned repo:

| Guide | What's inside |
|---|---|
| **[Controls & Shortcuts Wiki](docs/Controls.md)** | Every single key & global hotkey (`Fn+M`, `Fn+B`, `Fn+K`, `Fn+P`, `Fn+H`, `Fn+C`, `Fn+G`, `Fn+T`, `Ctrl+L`, hold `Esc`) across all **18 screens** |
| **[Hardware, Pinout & Battery](docs/Hardware-and-Battery.md)** | Exact Cardputer-Adv / Stamp-S3A pin map, why the side switch must be `ON` to charge, `4×7` bolt & `CHG ON`/`CHG FUL`, `SCRN OFF`, iPhone USB-C power note |
| **[Web Portal & Self-Hosting](docs/Portal-and-Self-Hosting.md)** | Use our hosted portal vs offline `127.0.0.1` vs self-hosting on Vercel/Netlify/Pages, Bluefy iOS setup, CSV bulk import, CSP verification, full **BLE GATT wire protocol** |
| **[2FA & Clock Sync Guide](docs/Google-2FA-Guide.md)** | Adding TOTP seeds, linking accounts (`@LINK:`), Google Authenticator migration (`otpauth-migration://`), all 4 clock sync methods, `<2s` roll guard |
| **[Security & `NSK2` Architecture](docs/Security-and-Architecture.md)** | Threat model, byte-exact `NSK2` file format, streaming AES-GCM, radio-off TRNG/DRBG, BLE LE SC + MITM design, CDC whitelist, honest hardware limits |
| **[Flashing & Building from Source](docs/Flashing-and-Building.md)** | Installing `v1.0.0` binaries (safe dual-boot `ota_1` vs fresh `0x0` merged image — with backup warnings!), ESP-IDF v5.5 build, `-Wall -Wextra -Werror` host test suite |
| **[Troubleshooting & FAQ](docs/Troubleshooting-FAQ.md)** | iPhone keyboard hidden, Safari Web Bluetooth, `98%` while OFF, `Forget This Device`, `SAVE FAIL`, `.BAK` restore, `.OLD` reset, privacy skeptic FAQ |
| **[Printable PDF Manuals](docs/NullKey_Blueprint.pdf)** | [NullKey_Blueprint.pdf](docs/NullKey_Blueprint.pdf) (architecture & specs) · [NullKey_Help_Guide.pdf](docs/NullKey_Help_Guide.pdf) (pocket user guide) |
| **[Security Policy](SECURITY.md)** | Threat scope, cryptographic summary, honest non-goals, responsible disclosure |

---

## 60-Second Quick Start

1. **Flash `v1.0.0`** from [Releases](https://github.com/nullspinach/NullKey/releases) — see [Flashing & Building](docs/Flashing-and-Building.md) (always back up your existing flash before writing `0x0`!).
2. **Insert a FAT32 MicroSD card** and power on (**side switch `ON`**).
3. **Complete the 4-step Setup Wizard**: choose keyboard layout (`US` for iOS/macOS) → KDF speed (`50K ~2s` default) → set Master Passphrase (or **`Ctrl+R`** for 6-word Diceware!) → optional RAM-only Quick-PIN.
4. **Pair your phone/PC**: NullKey boots in **BLE mode** (`NullKey-1`). Pair from Bluetooth settings and confirm the **6-digit BLE Link Key** shown on screen.
   - **iPhone tip:** tap any URL bar and hit **`Fn+K`** to toggle the iPhone touch keyboard without disconnecting.
5. **Add passwords & 2FA**: unlock, press **`Fn+P`**, open **[nullkey-nullspinach.vercel.app](https://nullkey-nullspinach.vercel.app/)** (use **Bluefy** on iOS, **Chrome/Edge** on Android/PC) — or **[host your own copy](docs/Portal-and-Self-Hosting.md)** — enter the **Portal PIN** shown on the Cardputer, and bulk-import!
6. **Type anywhere**: pick an entry → **`1` User / `2` Pass / `3` Full / `4` 2FA / `5` Note** → **`Enter`**.

---

## Repository Layout

```text
NullKey/
├── firmware/
│   ├── main/                 # Active zero-log ESP-IDF C firmware (16 source modules)
│   ├── CMakeLists.txt
│   ├── partitions.csv        # Dual-OTA 8 MB layout (ota_0 preserved, ota_1 @ 0x400000)
│   └── sdkconfig.defaults    # Zero-log, LE SC ONLY, MAX_CCCDS=20, no Wi-Fi/NCM
├── portal/
│   ├── nullkey_ble_portal.html  # Single-file offline Kyoto washi Web Bluetooth portal
│   ├── manifest.json            # PWA manifest
│   └── sw.js                    # Same-origin offline service worker (v18.1)
├── index.html / manifest.json / sw.js / .nojekyll  # Mirror of portal/ for instant static hosting
├── tools/
│   ├── idf.ps1               # Portable ESP-IDF v5.5 PowerShell wrapper
│   ├── nullkey_companion.py  # Offline NSK2 / Google Authenticator migration / CDC tool
│   └── palettes.py           # 100-palette generator
├── tests/                    # Host unit tests (keymap, layouts, TOTP, vault, UI, migration)
├── docs/                     # Complete encyclopedia + Blueprint & Help Guide PDFs
├── previews/                 # Boot GIF, portal render, UI suite, lock concepts, palettes
├── LICENSE                   # Full GNU AGPL-3.0-or-later text
├── NOTICE                    # Copyright & NullSpinach / NullKey trademark notice
├── SECURITY.md               # Security policy & honest hardware limitations
├── THIRD-PARTY-NOTICES.txt   # Upstream open-source attributions
└── SHA256SUMS                # Release & portal integrity checksums
```

---

## Verifying Integrity

Compare downloaded binaries or the hosted portal against [`SHA256SUMS`](SHA256SUMS):

```bash
sha256sum -c SHA256SUMS
```

Or on Windows PowerShell:

```powershell
Get-FileHash .\nullkey.bin -Algorithm SHA256
```

You can also inspect the live portal with DevTools (`F12`) → **Network**: **0 outbound requests** are ever made, and `<meta http-equiv="Content-Security-Policy" ... connect-src 'self'>` enforces that at the browser level.

---

## Honest Scope

The M5Stack Cardputer-Adv (`ESP32-S3FN8`) has **no hardware Secure Element**, **no dedicated fuel-gauge IC**, and **0 MB PSRAM**. Read [SECURITY.md](SECURITY.md) before trusting any microcontroller with high-value accounts — use a strong passphrase (6–8 Diceware words), lock immediately (`Ctrl+L` / hold `Esc`), and keep an offline encrypted backup of `/sd/NULLKEY.VLT`.

---

## License & Brand Notice

**GNU Affero General Public License v3.0 or later (`AGPL-3.0-or-later`)** — see [LICENSE](LICENSE), [NOTICE](NOTICE), and [THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt).

If you modify NullKey or host a modified version of the NullKey Web Bluetooth portal for others to use over a network, **you must keep the copyright/license notice and publish your complete corresponding source code under AGPL-3.0**. Unofficial forks are welcome — please clearly label them as modified builds and do not impersonate official `NullSpinach` / `NullKey` releases.

---

## NullSpinach Suite

| Project | What it is | Stack |
| --- | --- | --- |
| **[SpinchyBoot · `零起`](https://github.com/nullspinach/SpinchyBoot)** | Multi-ROM microSD shrine bootloader — drop-in `.bin`, isolated `NVS`, SHA-256 verify, 3-tier recovery | ESP32-S3 · C99 · AGPL-3.0 |
| **[NullKey · `零鍵`](https://github.com/nullspinach/NullKey)** | Offline hardware password manager & TOTP 2FA authenticator with Web Bluetooth sync portal | ESP32-S3 · BLE · AGPL-3.0 |
| **[Side A](https://github.com/nullspinach/Side-A)** | Offline MP3 + WAV music player with animated MJPEG covers, 400 Buddy moves & 100 palettes | ESP32-S3 · C · MIT |
| **[Ghost Route](https://nullspinach.github.io/nullspinach/)** | Browser CTF with 5 isometric mazes, 10 original cases & built-in decoding workbench | JS · Web Crypto · Browser |

<div align="center">
  <sub>Made with ink, pixels, and paranoia by <b>NullSpinach</b> · 零鍵</sub>
</div>
