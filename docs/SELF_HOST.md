# Self-Hosting Guide

See the complete guide, verification checklist, and BLE wire protocol in **[Portal-and-Self-Hosting.md](Portal-and-Self-Hosting.md)**.

### TL;DR (3 static files: `index.html`, `manifest.json`, `sw.js`)
- **Offline local (Chrome/Edge):** `python3 -m http.server 8000 --bind 127.0.0.1` → `http://127.0.0.1:8000/`
- **Self-hosted HTTPS (iOS Bluefy):** Drop those 3 files onto Vercel, Netlify, Cloudflare Pages, or fork this repo and enable GitHub Pages (`.nojekyll` is already in the root).
- **License:** [GNU AGPL-3.0-or-later](../LICENSE). Modified hosted portals must publish their corresponding source code under AGPL-3.0.
