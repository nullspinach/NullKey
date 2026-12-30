# 2FA (TOTP) & Clock Sync Guide

NullKey supports **RFC 6238 TOTP** (`SHA-1`, `SHA-256`, `SHA-512`, `6` or `8` digits, `30` or `60 s` periods) completely offline — with **account linking** and **automatic Bluetooth clock sync**.

---

## 1. Adding 2FA Secrets

### Method A — BLE Sync Portal (`Fn+P`, Fastest!)
1. Unlock NullKey → press **`Fn+P`** → open **[https://nullkey-nullspinach.vercel.app/](https://nullkey-nullspinach.vercel.app/)** (or your self-hosted copy; use **Bluefy** on iOS).
2. In **Add / Edit** or **Bulk + CSV**, paste either:
   - A raw Base32 key (e.g. `JBSWY3DPEHPK3PXP`), **OR**
   - A full `otpauth://totp/...` URI (auto-parses issuer, account, algorithm, digits, period).
3. If entered alongside a Login entry, NullKey automatically creates the linked 2FA entry and attaches **`@LINK:<title>`** — so opening that account immediately reveals **`4 2FA`**!

### Method B — Directly on Cardputer-Adv
1. From Home, press **`2`** (`2FA AUTH`) → **`Ctrl+N`**.
2. Fill `TITLE`, `USER`, `TOTP B32`, `ALG/DIG` (`Space` = SHA1/256/512, `D` = 6/8 digits, `P` = 30/60 s), `NOTE` → **`SAVE`**.
3. Press **`L`** on any 2FA seed to link (or unlink) it to an existing account.
4. *(Rename-safe!)* Renaming the linked account later — either on-device or in the portal — automatically updates `@LINK:<new_title>`.

### Method C — Google Authenticator Export (`otpauth-migration://`)
Use the offline Python companion script on PC:
```bash
python tools/nullkey_companion.py --help
```
Never paste real 2FA exports into random websites — decode them strictly offline!

---

## 2. Syncing UTC Time (4 Ways)

TOTP codes depend on accurate UTC time. Cardputer-Adv has no built-in battery-backed RTC, so NullKey gives you **4 ways** to sync:

| Method | How it works | When to use |
|---|---|---|
| **1. Silent BLE CTS (`0x1805`)** *(Auto!)* | `1.2 s` after pairing with an iPhone (strict SC+MITM bond), NullKey automatically reads `0x2A0F` (TZ/DST) + `0x2A2B` (Current Time) and converts to UTC (`BT CLOCK SYNCED`). | **Everyday default on iPhone!** Zero app, zero Wi-Fi disconnect! |
| **2. BLE Sync Portal (`Fn+P`)** | Portal sends exact browser `Date.now()` UTC automatically on unlock (or click **Sync Clock**). | Android / PC / anytime you want an instant manual refresh |
| **3. External I2C RTC** | Auto-probes `DS3231` (`0x68`) or `BM8563` (`0x51`) on `I2C_NUM_1` at boot & in `SCR_CLOCK_SYNC → 1`. | Optional hardware mod |
| **4. Manual UTC + Fine Nudge** | `SCR_CLOCK_SYNC → 3` (`YYYY-MM-DD HH:MM`), plus **`-` / `+`** on the 2FA Wall (`±1 s`, or **`Fn + - / +`** for `±30 s`). | Total air-gap with no phone |

### `< 2 s` Roll Boundary Guard
If you arm `4 TOTP` and press `Enter` with `≤ 2 s` left on the current code, NullKey automatically displays `WAIT..` and waits for the fresh 30 s window before typing — so your code never expires mid-login!
