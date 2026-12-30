<div align="center">

# NullKey · 零鍵

**Offline-first hardware password manager & TOTP 2FA authenticator for the M5Stack Cardputer-ADV.**

[Open BLE Portal ↗](https://nullspinach.github.io/NullKey/) · [How It Works](#how-to-use-the-ble-portal) · [Security Model](#security-model)

<img src="previews/nullkey_ble_portal_preview.png" width="900" alt="NullKey Web Bluetooth companion portal in washi paper styling with calligraphic ensō brush stroke, Buddy leaf-key emblem, and vermilion hanko seal">

</div>

NullKey keeps your encrypted vault (`NSK2` · AES-256-GCM + PBKDF2-SHA256) strictly on your Cardputer-ADV microSD card and types passwords and live 2FA codes straight over **Bluetooth Low Energy HID** — zero cables, zero cloud, zero logs.

This repository currently hosts the **zero-backend Web Bluetooth companion portal** on GitHub Pages (firmware source release coming after hardware verification & docs polish).

## Live Companion Portal

**[https://nullspinach.github.io/NullKey/](https://nullspinach.github.io/NullKey/)**

- **iPhone / iPad:** Open the link above in **[Bluefy](https://apps.apple.com/app/bluefy-web-ble-browser/id1492822055)** (Apple blocks Web Bluetooth in Safari). Once loaded, the service worker caches it for offline use while keeping Wi-Fi/5G alive.
- **Android / Windows / macOS / Linux:** Open directly in **Chrome**, **Edge**, or **Brave**.
- **Typing passwords:** Standard BLE keyboard typing works system-wide on iOS, Android, macOS, Windows, and Linux with **no app required**.

## How to Use the BLE Portal

1. Unlock NullKey on your Cardputer-ADV and press **`Fn + P`** (no reboot required).
2. Open **[nullspinach.github.io/NullKey](https://nullspinach.github.io/NullKey/)** and tap **Connect NullKey**.
3. On first pairing, enter the **BLE Link Key** shown on the Cardputer display.
4. Once bonded, enter the rotating **6-digit Portal PIN** shown on screen.
5. UTC clock syncs automatically on unlock. Add single entries, paste CSVs (Bitwarden/Chrome headers auto-detected), or bind `otpauth://` / Base32 2FA seeds in one atomic encrypted SD write.

## Security Model

- **Zero backend / zero telemetry:** `connect-src 'self'` CSP, no external scripts, fonts, or analytics.
- **Double-gated sync service:** Custom GATT service (`7a9e0001-4b2c-4f8d-9c31-6e5a8d10b4c7`) is opt-in via `Fn + P` and requires **both** LE Secure Connections + MITM 6-digit passkey bond **and** the on-screen 6-digit Portal PIN (5 failed attempts lock and wipe the session).
- **Encrypted vault at rest:** `NSK2 v2` container with PBKDF2-SHA256 + AES-256-GCM on microSD; zero UART/serial logging in firmware.
- **Automatic cleanup:** Uncommitted bulk uploads, PIN, session token, and RX reassembly buffers are wiped on exit, disconnect, timeout, or `Ctrl + L`.

## Preview

<p align="center">
  <img src="previews/nullkey_boot_keyturn.gif" width="480" alt="NullKey Key-Turn boot animation starring Buddy">
</p>

## License

MIT © 2026 nullspinach
