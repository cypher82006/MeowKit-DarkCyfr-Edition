# Deploying MeowKit-S3 WebFlasher to `flash.darkcyfr.xyz`

The `webflasher/` directory is a 100% static HTTPS web app (no backend, no external JS CDNs — `esptool-js` is vendored locally in `vendor/esptool-js.bundle.js`).

## Option 1: Cloudflare Pages (Recommended — Free & Instant HTTPS)
1. Push `MeowKit-DarkCyfr-Edition` (or copy `webflasher/` into its own repo).
2. In Cloudflare Dashboard → **Workers & Pages → Create → Pages → Connect to Git**.
3. Set:
   - **Build command:** *(leave empty)*
   - **Build output directory:** `webflasher`
4. Under **Custom Domains**, add `flash.darkcyfr.xyz` (Cloudflare auto-creates the CNAME + TLS cert).
5. Done! Visit `https://flash.darkcyfr.xyz` in Chrome, Edge, Brave, or Opera.

## Option 2: Self-Host via Cloudflare Tunnel (Blackwood / Synology)
1. Copy `webflasher/` to your static web root (e.g., `/srv/webflasher` served by Nginx/Caddy on port `8088`).
2. Add a public hostname route in your Cloudflare Zero-Trust Tunnel:
   - **Hostname:** `flash.darkcyfr.xyz`
   - **Service:** `http://localhost:8088`
3. Ensure Nginx/Caddy serves `.bin` with `application/octet-stream` and no proxy buffering limits below 20 MB.

## Updating Firmware Releases
1. Build in PlatformIO (`pio run`).
2. Run the automated packager:
   ```powershell
   powershell -ExecutionPolicy Bypass -File .\tools\export_webflasher_bin.ps1 -Version v1.3.0
   ```
3. Commit and push `webflasher/firmware/` — Cloudflare Pages auto-redeploys in ~20 seconds.
