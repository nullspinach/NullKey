# Troubleshooting & FAQ

### "When NullKey connects to my iPhone, the iPhone keyboard disappears!"
Normal iOS behavior for **any** Bluetooth keyboard. Three fixes:
1. **Best (`Build #18+`):** Press **`Fn+K`** on Cardputer to pop/hide the iPhone touch keyboard system-wide *without disconnecting Bluetooth*. *(Remember one-time Forget + re-pair after upgrading to #18.)*
2. **Inside the web portal:** Use the built-in tactile **PIN pad** and **`Keys`** inline soft keyboard.
3. **Quick drop:** Press **`Fn+B`** (`BT OFF (AIR-GAP)`) to restore the iPhone keyboard instantly; press **`Fn+B`** again to reconnect.

*(On Android, enable **Settings → System → Keyboard → Physical keyboard → Show on-screen keyboard** once.)*

### "Safari says Web Bluetooth is unavailable on iPhone."
Apple WebKit blocks Web Bluetooth in Safari, Chrome, and Firefox on iOS — even over HTTPS. Install **Bluefy** (free on the App Store) and open **`https://nullkey-nullspinach.vercel.app/`** (or your self-hosted HTTPS URL) inside Bluefy. Normal Bluetooth **typing** needs **no app at all**.

### "How do I know the hosted website isn't stealing my passwords?"
1. **Zero backend & zero telemetry:** It's 100% static HTML/JS/CSS with `connect-src 'self'` CSP — open DevTools (`F12`) → **Network** and verify **0 outbound requests**.
2. **Passwords aren't even sent on `LIST`:** The firmware only sends titles, usernames, and metadata.
3. **Don't trust us — self-host it!** Follow **[Portal-and-Self-Hosting.md](Portal-and-Self-Hosting.md)** to run offline on `127.0.0.1` or deploy your own copy under **[AGPL-3.0](../LICENSE)**.

### "Battery shows `98%` plugged in while OFF, but drops when turned ON."
The Cardputer-Adv's physical side slide switch disconnects the battery when `OFF` — so plugged in + `OFF` measures the charger rail (`~4.15–4.20 V`), **not** a full cell. **Turn the side switch `ON` to charge properly!** In `Fn+H`, the diagnostics card shows `CHG ON` (or `CHG FUL`) + `x.xxV`.

### "iPhone shows 'Cannot Use Accessory: This accessory uses too much power' over USB-C."
The Stamp-S3A charges its LiPo directly from USB-C `VBUS` regardless of USB descriptors, so on a low battery iOS may reject wired accessories. **Use BLE mode (default!)** — zero cable, zero power popup, works universally. USB HID also works on iPhone when battery charge draw is lower.

### "`Fn+K` says `RE-PAIR FOR FN+K`."
Your phone cached the older Build ≤ #17.1 HID report map without Report ID `2`. Open Bluetooth settings → **NullKey** → **Forget This Device**, then re-pair once.

### "TOTP codes are rejected by Google/GitHub."
Check the top-right badge on the `2FA AUTH` wall:
- If **`NO CLK`**, wait 1–2 s after pairing with an iPhone (`0x1805` CTS auto-sync), OR open `Fn+P` (browser syncs UTC automatically), OR press `S` to set manually.
- If slightly off by a few seconds, use **`-` / `+`** on the `2FA AUTH` wall (`Fn` + `-`/`+` for ±30 s).

### "Wrong characters typed (e.g. `y`/`z` swapped or `@` wrong)."
Press **`Fn+H → LAYOUT`** (or `L` on `SCR_TRANSPORT`) and match your target OS keyboard layout (`US`, `UK`, `DE`, `FR`, `ES`). **Always use `US` on iOS/macOS.**

### "`SAVE FAIL: IO` or `BATT CRITICAL: PLUG USB`."
- Make sure the FAT32 MicroSD card is firmly seated and unlocked/writable.
- If battery voltage is below **`3.25 V`** unplugged, plug in USB-C before saving so the card cannot brownout mid-write.

### "I forgot my master passphrase!"
`NSK2` has no backdoor. Lock screen → `Fn+H` → **`RESET / NEW VAULT`** → type **`RESET`** + `Enter`. This safely moves the old file to `/sd/NULLKEY.OLD` (never permanently erased) and starts fresh setup.

### "Vault says `DAMAGED / GCM AUTH FAILED`."
If `/sd/NULLKEY.BAK` exists, press **`R`** on the lock screen to restore the previous atomic backup.
