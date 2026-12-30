# Controls & Keyboard Shortcuts Wiki (Build #18 / `v1.0.0`)

Complete key-by-key reference across **all 18 screens** of NullKey on the M5Stack Cardputer-Adv (`TCA8418` 56-key matrix).

> **Navigation note on Cardputer-Adv:** On menus/lists (non-text screens), the physical arrow-labeled keys **`;` (Up)**, **`.` (Down)**, **`,` (Left)**, **`/` (Right)** act directly as arrow keys. While typing text (`SCR_LOCK`, `SCR_SETUP` passphrase steps, `SCR_ADD_EDIT`, `SCR_RESET_VAULT`, manual clock input), hold **`Fn` + `;` / `.` / `,` / `/`** to move fields without typing punctuation.

---

## Global Hotkeys (Work on Nearly Every Screen)

| Shortcut | Action | Notes |
|---|---|---|
| **`Fn + M`** | Mute / unmute `ES8311` synth sound FX | Saved to NVS (`SOUND: ON` / `SOUND: MUTED`) |
| **`Fn + B`** | Toggle Bluetooth **`BLE ↔ AIR-GAP`** | Drops BT cleanly (saves battery, frees iOS keyboard, keeps laptop C-to-C charging detection intact). Pressing again turns BLE back on and opens `TRANSPORT`. Blocked during Quick-PIN lock. |
| **`Fn + K`** | **Toggle iOS / iPadOS touch keyboard** | Sends BLE Consumer Control **`0x01AE` (`AL Keyboard Layout`)** — shows/hides the iPhone/iPad native keyboard *without disconnecting BT*. *(One-time Forget + re-pair required after upgrading from Build ≤ #17.1.)* |
| **`Fn + P`** | Open / close **BLE Sync Portal** | Zero cable, keeps phone Wi-Fi/5G alive. If pressed while locked, prompts unlock then opens portal automatically. Blocked during Quick-PIN lock. |
| **`Ctrl + L`** | **Instant full RAM wipe & lock** | Zeroes vault, keys, drafts, QR buffer, and Quick-PIN; closes portal if active |
| **`Hold ESC` (0.8 s)** | Instant full RAM wipe & lock | Quick panic lock from any unlocked screen |

---

## Screen-by-Screen Reference

### 1. Boot Screen (`SCR_BOOT`)
- Plays the **2.18 s Key-Turn** animation + synth chime.
- **Any key** skips straight to Setup (if SD mounted & no vault) or Lock.

### 2. Lock Screen (`SCR_LOCK`)
| Key | Action |
|---|---|
| `a–z`, `0–9`, symbols, `Backspace` | Type master passphrase |
| `Hold Fn + V` | Peek passphrase while held |
| `Ctrl + H` | Toggle **Hide Length** anti-shoulder-surf shimmer (saved to NVS) |
| `Enter` | Decrypt `/sd/NULLKEY.VLT` (`PBKDF2-SHA256` + `AES-256-GCM`) |
| `Esc` | Black out screen immediately (any key wakes) |
| `Fn + C` | Browse **100 color palettes** |
| `Fn + H` | Open **Settings / Diagnostics Menu** |
| `R` *(when `NO SD`)* | Retry mounting MicroSD card |
| `R` *(when `DAMAGED` & `.BAK` exists)* | Restore `/sd/NULLKEY.BAK` → `/sd/NULLKEY.VLT` |

**Quick-PIN mode** *(optional RAM-only lock after auto-lock timeout; cold-wipes after 15 min or 3 wrong tries)*:
- `0–9` + `Backspace` + `Enter` to re-unlock
- `M` wipes RAM immediately and returns to Master Passphrase lock
- `Esc` blacks out display

### 3. First-Boot Setup Wizard (`SCR_SETUP` — 4 steps)
- **Step 1/4 Welcome:** `L` cycles keyboard layout (`US/UK/DE/FR/ES`), `K` cycles unlock speed (`50K ~2s` / `100K ~4s` / `150K ~6s`), `Fn+M` toggles sound, `R` retries SD, `Enter` proceeds.
- **Step 2/4 Master:** Type passphrase (min 8 chars) **OR** press **`Ctrl + R`** to roll a CSPRNG **6-word Diceware passphrase**. Write it down! `Enter` proceeds; `Esc` goes back.
- **Step 3/4 Confirm:** Re-type passphrase to create `/sd/NULLKEY.VLT`. `Esc` lets you go back and view/edit step 2.
- **Step 4/4 Quick-PIN (Optional):** Enter 4–6 digits + `Enter` (RAM-only, lost on reboot), or **`S` / `Esc`** to skip.

### 4. Home (`SCR_HOME`)
| Key | Action |
|---|---|
| `1` or `Enter` (left card) | Open **`PASSWORDS`** menu (logins & secure notes) |
| `2` or `Enter` (right card) | Open **`2FA AUTH`** menu (live TOTP codes) |
| `Left` / `Right` / `Up` / `Down` / `Tab` | Switch selection |
| `Fn + T` | Jump straight to `2FA AUTH` |
| `Fn + H` / `Fn + C` / `Fn + G` | Menu / 100 Palettes / 100 Buddy Faces |

### 5. Passwords Hub (`SCR_HUB`)
| Key | Action |
|---|---|
| Type any text / `Backspace` | Live case-insensitive search (title & username) |
| `Up` / `Down` | Move 1 entry |
| `Left` / `Right` | Jump 4 entries (1 page) |
| `Tab` | Cycle filter: `ALL` → `PWD` → `FAV` → `NOTE` |
| `Enter` | Open entry detail |
| `Ctrl + N` | Add new account/note on device |
| `Fn + T` / `Fn + H` / `Fn + C` / `Fn + G` | 2FA Wall / Menu / Palettes / Faces |
| `Esc` | Back to Home |

### 6. Entry Detail (`SCR_DETAIL`)
| Key (Account) | Key (2FA Entry) | Action |
|---|---|---|
| `1` | — | Arm **Username** |
| `2` | — | Arm **Password** |
| `3` | — | Arm **Full** (`user` + `Tab` + `password` + `Enter`) |
| `4` | `4` | Arm **Live TOTP 2FA** *(shows automatically if embedded or `@LINK:`ed; `<2s` roll wait guard)* |
| `5` | — | Arm **Note** |
| **`Enter`** *(when armed)* | **`Enter`** *(when armed)* | **Type armed payload** over active BLE / USB HID |
| `V` | — | 15 s auto-wipe chunked reveal (color-coded digits/letters/symbols) |
| `Q` | — | 15 s auto-wipe **QR Code** fallback (ISO/IEC 18004 Level-L V1–V5) |
| `E` | `E` | Edit entry |
| `D` (twice) | `D` (twice) | Erase entry (confirmation required) |
| — | `L` | Link / unlink this 2FA seed to an account (`@LINK:<title>`) |
| — | `S` | Open Clock Sync screen |
| `Esc` | `Esc` | Disarm (first press) / Go back (second press) |

### 7. 2FA Auth Wall (`SCR_TOTP_WALL`)
| Key | Action |
|---|---|
| `Up` / `Down` | Select 2FA seed |
| `Enter` | Open 2FA detail (pre-armed to type code!) |
| `Ctrl + N` | Add new 2FA seed on device |
| `L` | Link / unlink selected 2FA seed to an account |
| `E` | Edit selected 2FA seed |
| `S` | Open Clock Sync screen |
| `-` / `+` *(hold `Fn` for ±30 s)* | Fine clock nudge (`±1 s` / `±30 s`, capped ±3600 s) |
| `Esc` | Back to Home |

### 8. Link Picker (`SCR_LINK_PICK`)
- `Up` / `Down` selects `(NONE / UNLINK)` or any account title.
- `Enter` writes `@LINK:<title>` to the 2FA entry and saves atomically to SD. *(Renaming an account later — either on-device or via the portal — automatically updates the `@LINK:` reference!)*
- `Esc` cancels.

### 9. Add / Edit Entry (`SCR_ADD_EDIT`)
- **Account mode (7 fields):** `TYPE` (`Space`/`Enter` toggles `LOGIN`↔`NOTE`), `TITLE`, `USER`, `PASS`, `NOTE`, `FAV` (`Space`/`Enter`), `SAVE` (`Enter`). Press **`Ctrl + G`** on any field to generate a CSPRNG **20-char strong password**.
- **2FA mode (6 fields):** `TITLE`, `USER`, `TOTP B32`, `ALG/DIG` (`Space`/`Enter` cycles `SHA1/256/512`, `D` toggles `6/8` digits, `P` toggles `30/60 s`), `NOTE`, `SAVE` (`Enter`).
- **`Fn + ;` / `.`** moves between fields; `Esc` drops unsaved edits.

### 10. Transport / Bluetooth / USB (`SCR_TRANSPORT`)
| Key | Action |
|---|---|
| `1` | Switch to **USB HID** (`PURE` or `SYNC`, configurable via `U`) |
| `2` | Switch to **BLE HID** (LE SC + MITM 6-digit passkey) |
| `3` | Switch to **AIR-GAP** (all radios off) |
| `B` | Toggle **default boot transport** (`BLE` ↔ `USB`, persisted in NVS) |
| `U` *(locked only)* | Toggle USB descriptor: **`PURE HID`** (`0x4003`) ↔ **`HID+SYNC`** (`0x4001`), reboots cleanly |
| `S` | Cycle BLE slot **`NullKey-1` / `NullKey-2` / `NullKey-3`** & re-advertise |
| `R` *(in BLE mode)* | Re-open pairing/advertising window (120 s) |
| `F` *(press twice)* | Forget **all** stored BLE bonds |
| `L` | Cycle target keyboard layout (`US/UK/DE/FR/ES`) |
| `D` | Cycle typing cadence (`5 / 12 / 25 / 40 ms` per keystroke) |
| `Esc` | Back |

### 11. Settings & Diagnostics Menu (`SCR_MENU` — `Fn+H`)
Right panel shows live **RAM free (`KB`)**, **battery `%` + `+`/`F`**, **voltage (`x.xxV`)**, **SD status**, **IMU status**, and **`CHG ON` / `CHG FUL` / `NO LOGS`**.

| # | Setting | Options |
|---|---|---|
| 0 | `SKIN` | 6 lock skins: `CIPHER DIAL`, `TERMINAL`, `BUNKER`, `LEAF IMPRINT`, `NIGHT WINDOW`, `HIGH VOLT` |
| 1 | `PALETTE` | 100 curated themes (`Fn+C`) |
| 2 | `BLE SYNC` | Open wireless sync portal (`Fn+P`) — jumps straight to Lock if locked |
| 3 | `BT/USB` | Open Transport screen (`Fn+B`) |
| 4 | `LAYOUT` | `US`, `UK`, `DE`, `FR`, `ES` |
| 5 | `AUTOLOCK` | `30S`, `60S`, `120S`, `255S` |
| 6 | `SCRN OFF` | Backlight idle timeout: `15S`, `30S`, `60S`, `120S`, `OFF` (never dims during boot, pairing, typing, or active portal) |
| 7 | `HIDE LEN` | Anti-shoulder-surf fixed-width passphrase mask |
| 8 | `SOUND FX` | `ON` / `OFF` (`Fn+M`) |
| 9 | `MOTION` | `FULL` / `REDUCED` (skips boot animation & dial spin) |
| 10 | `BUDDY` | 100 reactions gallery (`Fn+G`) |
| 11 | `CLOCK` | Clock / UTC Sync screen |
| 12 | `QUICK GUIDE` | 3-page onboard cheat sheet |
| 13 | `RESET / NEW VAULT` | Locked only — moves current vault safely to `/sd/NULLKEY.OLD` after typing `RESET` |

### 12. Clock / UTC Sync (`SCR_CLOCK_SYNC`)
- `1`: Probe external I2C RTC (`DS3231` at `0x68` or `BM8563` at `0x51`).
- `2`: USB CDC `TIME <epoch>` fallback (`HID+SYNC` mode).
- `3`: Manual `YYYY-MM-DD HH:MM` UTC entry (`Enter` saves; `Fn+;/.` leaves field).
- `4`: Launch BLE Sync Portal (auto-syncs exact UTC from browser!).
- *(Note: BLE **Current Time Service `0x1805`** also syncs silently whenever you connect to an iPhone!)*

### 13. Other Screens
- **Reveal / QR (`SCR_REVEAL_QR`):** `V` switches to chunked text, `Q` switches to QR, `Esc` hides immediately (auto-wipes after 15 s).
- **100 Palettes (`SCR_COLORS`):** Arrows move (`Left/Right` ±1, `Up/Down` ±10), `Enter` saves, `Esc` cancels.
- **100 Buddy Faces (`SCR_FACES`):** Arrows move (`Left/Right` ±1, `Up/Down` ±10), `Esc`/`G` exits.
- **BLE Sync Portal (`SCR_BLE_PORTAL`):** Shows live `BLE LINK KEY` during pairing vs **`PORTAL PIN`** once paired, plus `MTU` / subscribe / RX / TX / Err counters. Press `Fn+P` or `Esc` to exit cleanly.
- **Quick Guide (`SCR_GUIDE`):** `Left`/`Right`/`Enter` pages 1–3, `Esc` closes.
- **Reset Vault (`SCR_RESET_VAULT`):** Type exact word **`RESET`** + `Enter` to move `/sd/NULLKEY.VLT` → `/sd/NULLKEY.OLD` and launch fresh setup.
