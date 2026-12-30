# Self-Hosting & Verifying the NullKey Portal

The NullKey Web Bluetooth portal is **100% static client-side HTML/JS/CSS** with **zero backend, zero analytics, zero external fonts/scripts**, and a strict Content-Security-Policy (`connect-src 'self'`).

You never have to trust our hosted copy (`https://nullkey-nullspinach.vercel.app/`) — inspect the source, verify the SHA-256 checksums, and run or host it yourself in under a minute.

## Files needed (3 static files)
- `index.html` (source copy in `portal/nullkey_ble_portal.html`)
- `manifest.json` (`portal/manifest.json`)
- `sw.js` (`portal/sw.js`)

## Option 1: Run locally (offline, no internet)
Web Bluetooth allows `http://localhost` and `http://127.0.0.1` as secure contexts:

```bash
cd portal
python3 -m http.server 8000 --bind 127.0.0.1
```

Rename or copy `nullkey_ble_portal.html` to `index.html` if you want it served at `http://127.0.0.1:8000/`, then open it in **Chrome / Edge** on desktop or Android.

## Option 2: Host your own HTTPS copy (for iPhone / Bluefy)
iOS browsers require **HTTPS** and the free **Bluefy** app for Web Bluetooth (Apple WebKit blocks Web Bluetooth in Safari/Chrome/Firefox on iOS). Deploy the 3 static files to any free static host:
- **Vercel / Netlify / Cloudflare Pages:** upload the folder containing `index.html`, `manifest.json`, and `sw.js`.
- **GitHub Pages:** fork `https://github.com/nullspinach/NullKey` and enable Pages on `main` root (`.nojekyll` is already included).

## Option 3: Verify our hosted copy yourself
1. Open DevTools (`F12`) → **Network** tab before tapping **Connect**. You should see **0** outbound requests to third-party servers.
2. Check the `Content-Security-Policy` `<meta>` tag at line 7: `connect-src 'self'` blocks `fetch()` / `XMLHttpRequest` / WebSockets to any external origin.
3. Compare SHA-256 hashes against `SHA256SUMS` in the repo root.
4. Security note: all vault mutations require a **bonded BLE LE Secure Connections + MITM 6-digit passkey** link **plus** a per-session random **6-digit Portal PIN** shown only on the Cardputer screen.

## License
Released under the [MIT License](LICENSE). You are free to inspect, audit, modify, and self-host your own copy.
