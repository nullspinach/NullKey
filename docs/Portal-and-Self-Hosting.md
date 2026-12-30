# Web Bluetooth Portal, Self-Hosting & Wire Protocol

The NullKey Sync Portal is a **single static HTML file** (`index.html` / `portal/nullkey_ble_portal.html`) plus `manifest.json` and `sw.js`. It has **zero backend, zero analytics, zero external fonts/scripts**, and a strict Content-Security-Policy (`connect-src 'self'`).

**You never have to trust our hosted site.** Read the code, verify `SHA256SUMS`, run it offline on `127.0.0.1`, or host your own copy.

---

## Option A — Use the Official Hosted Portal
Open **[https://nullkey-nullspinach.vercel.app/](https://nullkey-nullspinach.vercel.app/)** (alias: `https://nullkey-five.vercel.app`).

| Device | Browser | Notes |
|---|---|---|
| **iPhone / iPad** | **Bluefy** *(free on App Store)* | Apple WebKit blocks Web Bluetooth in Safari, Chrome, and Firefox on iOS. Use the portal's built-in **on-screen PIN pad** & **`Keys`** soft keyboard. |
| **Android** | **Chrome / Edge / Brave** | Native Web Bluetooth support |
| **Windows / macOS / Linux** | **Chrome / Edge / Brave** | Native Web Bluetooth support |

> **Your Wi-Fi & 5G stay connected the entire time!** Unlike old Wi-Fi SoftAP portals, you can freely copy/paste passwords and 2FA codes from your old password manager while syncing.

---

## Option B — Run Locally Offline (Zero Internet)

Web Bluetooth treats `http://127.0.0.1` and `http://localhost` as secure contexts:

```bash
git clone https://github.com/nullspinach/NullKey.git
cd NullKey
python3 -m http.server 8000 --bind 127.0.0.1
```

Open **`http://127.0.0.1:8000/`** in Chrome or Edge. *(Zero packets leave your machine.)*

---

## Option C — Host Your Own HTTPS Copy (Works With iPhone Bluefy)

Deploy **just 3 static files** from the repo root (or `portal/`):
- `index.html` *(identical to `portal/nullkey_ble_portal.html`)*
- `manifest.json`
- `sw.js`

*(Optional: include `vercel.json` / `_headers` for `X-Content-Type-Options: nosniff`, `X-Frame-Options: DENY`, `Referrer-Policy: no-referrer`, and `Cache-Control: no-cache` on `sw.js`.)*

- **GitHub Pages:** Fork this repo → **Settings → Pages → Deploy from branch (`main`, `/root`)** (`.nojekyll` is already included).
- **Vercel / Netlify / Cloudflare Pages:** Drag-and-drop a folder containing `index.html`, `manifest.json`, and `sw.js`.

> **AGPL-3.0 reminder:** If you host a **modified** version of the portal for others to use over the network, GNU AGPL-3.0 requires publishing your modified source code and preserving the copyright/license notice.

---

## Verify Zero Data Exfiltration Yourself

1. Open DevTools (`F12`) → **Network** tab *before* tapping **Connect NullKey**.
2. Observe **0 outbound network requests** during pairing, PIN auth, listing, editing, and bulk uploading.
3. Inspect line 7 of `index.html`:
   ```html
   <meta http-equiv="Content-Security-Policy"
         content="default-src 'self' 'unsafe-inline' data:; connect-src 'self'; img-src 'self' data:; base-uri 'none'; form-action 'none'">
   ```
4. Check file integrity against [`../SHA256SUMS`](../SHA256SUMS).

---

## Using the Portal (Step by Step)

1. Unlock NullKey on the Cardputer-Adv and press **`Fn + P`**.
2. Tap **Connect NullKey** in the browser and pick **`NullKey-1`** (or `-2` / `-3`).
3. On first pairing, enter the **6-digit `BLE LINK KEY`** displayed on the Cardputer (this bonds LE SC + MITM).
4. Once bonded, the Cardputer switches its box to **`PORTAL PIN`** — enter that separate 6-digit one-time PIN using the on-screen keypad (or keyboard).
5. UTC clock syncs automatically on unlock (`Clock ✓ HH:MM UTC`).
6. Use the 3 tabs:
   - **`Vault Ledger`** — search, edit (leave blank to keep existing password/2FA/note), or delete entries.
   - **`Bulk + CSV`** — paste Bitwarden CSV, Chrome CSV, or `title,user,pass,totp_or_otpauth,note` lines. `otpauth://` URIs auto-extract issuer, user, hash, digits, and period. **Upload All** stages rows in RAM and writes **once atomically** to SD!
   - **`Add / Edit`** — single entry form with CSPRNG password generator (**Gen**).
7. Tap **Save & Exit** (or press **`Fn + P`** / **`Esc`** on Cardputer) when done.

---

## BLE Sync GATT Protocol Reference (`hid_ble.c` + `ble_portal.c`)

For independent audits or building your own client:

| Name | 128-bit UUID | Flags | Purpose |
|---|---|---|---|
| **Service** | `7a9e0001-4b2c-4f8d-9c31-6e5a8d10b4c7` | Primary | Advertised in legacy Scan Response (`29 B ≤ 31 B`) only when `Fn+P` is active |
| **`CMD_RX`** | `7a9e0002-4b2c-4f8d-9c31-6e5a8d10b4c7` | `AUTH_W \| AUTH_WNR` | Framed JSON command chunks (gated by `s_sync_active` + strict SC+MITM+16B key) |
| **`RSP_TX`** | `7a9e0003-4b2c-4f8d-9c31-6e5a8d10b4c7` | `NOTIFY` | Framed JSON response chunks (gated by strict sec + bond + 16B key + CCCD) |
| **`INFO`** | `7a9e0004-4b2c-4f8d-9c31-6e5a8d10b4c7` | `AUTH_R` | 6 bytes: `[ver=1, active, chunk_lo, chunk_hi, 0, 0]` |

### 4-Byte Frame Header
```text
Byte 0: (0x10 << 0) | kind    // 0x11 = CMD, 0x12 = RSP
Byte 1: flags                 // 0x01 FIRST, 0x02 LAST, 0x04 ABORT
Byte 2: seq                   // 0..255 rolling command id
Byte 3: frag                  // 0..N fragment index
Bytes 4..: UTF-8 JSON payload (max reassembled command: 2048 B)
```

### Supported JSON Commands
| `c` | Auth? | Fields | Response |
|---|---|---|---|
| `AUTH` | No | `pin` (6 digits) | `{ok:1, tok, max, count, mtu}` (5 fails → `423` + session kill) |
| `TIME` | `tok` | `utc` (`2026..2099` epoch) | `{ok:1, st:"OK"}` |
| `LIST` | `tok` | — | Stream of `t:"h"`, `t:"i"` (never includes passwords/secrets/notes), `t:"e"` |
| `ENTRY` | `tok` | `stage`, `idx`, `type`, `title`, `user`, `pass`, `totp`, `alg`, `dig`, `per`, `note`, `fav` | `{ok:1, st:"STAGED"\|"OK"}` |
| `COMMIT` | `tok` | — | Writes staged batch in 1 atomic SD write (`{ok:1, st:"OK"}` or rollback) |
| `DISCARD` | `tok` | — | Drops staged RAM entries |
| `DEL` | `tok` | `idx` | Deletes entry & saves atomically |
| `STOP` | `tok` | — | Closes portal & wipes session PIN/token |
