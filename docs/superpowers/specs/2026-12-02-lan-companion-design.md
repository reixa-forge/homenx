# LAN companion app — design (2026-12-02)

## Intent
The CardsNX companion web app (phone remote, now-playing, album, games, achievements, settings) today talks to the
Switch through a third-party Cloudflare relay (`wss://homenx-companion.4demsher.workers.dev`) and is loaded from
`homenx.pages.dev/app`. **Privacy is the reason for this change:** none of the user's data may pass through a third
party. The phone must talk to the Switch directly on the local network, from any phone's web browser, and later
from an Android app.

## Goals
- The Switch's daemon serves the companion page and its files, and the WebSocket the page uses, on the LAN.
- The phone ↔ Switch message protocol stays the same (`{"cmd":...}` from the phone, `{"type":...}` + binary
  screen frames from the Switch), so the existing page logic keeps working.
- Zero outbound connections from the companion feature: no relay, no pages.dev, no CDN, no third-party images.
- Works in any phone browser on the same Wi‑Fi (Android Chrome, iOS Safari, Firefox).

## Non-goals
- Remote access from outside the home network.
- The Android app (later, separate plan: a WebView wrapper + LAN discovery of the Switch).
- HTTPS/TLS on the LAN.
- Changing the message protocol or adding features to the page.

## Anti-goals (failure even if it works)
- Any request from the page or daemon to homenx.pages.dev, cardsnx.pages.dev, the workers.dev relay, jsdelivr,
  Google Fonts, tinfoil.media, i.ytimg.com or any other non-LAN host.
- Anyone on the LAN able to read the user's data or control the Switch without the pairing key.
- Destabilising the daemon (it's a sysmodule: memory, sockets and threads are tight).

## Constraints (from the code)
- Current client: `projects/daemon/src/companion.hpp` (~880 lines), one thread (`threadFunc`), uses
  `presence::detail::Gateway` (a curl CONNECT_ONLY WebSocket *client*) and `ensureNet()` from `presence.hpp`.
  Socket init (`presence.hpp:556`) uses small buffers and `sb_efficiency = 4`; a listening socket + clients must
  fit this budget (raise only if needed, and say why).
- Config: `sdmc:/config/CardsNX/companion.json` `{"enabled":bool,"key":"<32 lowercase hex>"}` (unchanged).
- Pairing UI: `projects/cards/src/CardsActivity.cpp` ~8736 builds a QR of `https://homenx.pages.dev/app/#k=<key>`;
  the settings toggle at ~9894; the comment at ~367 describes the relay.
- Page source: saved from homenx.pages.dev/app into `companion-src/` (repo root, untracked): `index.html`
  (57 KB, 974 lines), `manifest.webmanifest`, `sw.js`, `cards-180/192/512.png`. Other files there (4904-byte
  files with junk names, `manifest.json`, `assets/icon.jpg`) are the site's 404 page — discard. The page is part
  of HomeNX (TERMS.md: the homenx.pages.dev site is HomeNX, GPL-3.0), so copying it into this repo is allowed.
- What the relay did that the daemon must now do (from `index.html` `connect()`, ~line 765):
  - on connect, the phone gets `{"type":"hello","online":<bool>,"state":<last state msg or null>}`;
  - `{"type":"online","online":bool}` when the Switch side comes/goes (with a direct link the Switch is online
    whenever the socket is open; `hello` with `online:true` is enough, `online` messages are not needed);
  - fan-out: every message from the Switch goes to every connected phone; every phone message goes to the Switch.
- Browser limits on plain `http://` (not a secure context): no service worker, no `getUserMedia` (in-page QR
  scanning), no PWA install prompt. `localStorage`/IndexedDB work, keyed by origin (`http://<ip>:<port>`).

## Approaches considered
1. **Daemon hosts page + WebSocket on one port (chosen).** One page, one protocol, every browser and the future
   Android WebView behave the same.
2. Native Android app with its own protocol — fails "any phone's browser", doubles client code. Dropped.
3. Self-hosted relay on the user's PC — needs a PC running, adds nothing over 1. Dropped.
Page: **(a) adapt the existing page (chosen)**, not (b) write a new one.

## Design

### Daemon: LAN server (replaces the relay client)
- Listen on TCP `0.0.0.0:8765` (Claude's call) while the companion is enabled; close the listener and all clients
  when it's disabled. Non-blocking sockets polled from the existing companion thread (no new threads).
- At most **2** phones connected at once (Claude's call); a 3rd WebSocket gets HTTP 503. HTTP file requests are
  served and closed (`Connection: close`), one at a time.
- HTTP `GET` only; anything else → 405. Request line + headers capped (e.g. 4 KB) → 431/400 beyond.
- Routes:
  - `/` and `/index.html`, and other files → served from `sdmc:/switch/CardsNX/companion/` with a fixed
    extension→MIME map (html, js, json/webmanifest, png, jpg, woff2, svg, txt). Reject `..`, backslashes,
    absolute paths, anything outside that folder → 404. `Cache-Control: no-cache`.
  - `/ws?key=<key>` → WebSocket upgrade (RFC 6455: `Sec-WebSocket-Accept` = base64(SHA-1(key + GUID))). Wrong or
    missing key → 403 before upgrading; compare in constant time.
  - `/icon/<16-hex tid>?key=<key>` → the game's icon JPEG from `control_cache::readIcon(tid)` (key required:
    the icon list reveals the game library). Missing → 404.
- WebSocket framing: accept masked client frames (text, binary ignored, ping→pong, close); reject frames
  > 64 KB from the phone (close 1009). Send unmasked text and binary frames; screen frames go only to phones that
  asked (current `g_screenWanted` logic works on "any phone watching").
- On a new phone: send `hello` (`online:true`, last `state` message), then behave as today (the page asks for
  games/profile/etc. itself).
- Outgoing messages that today go to `gw.sendText/sendBinary` go to every connected phone (a small
  `Hub` replacing `Gateway` in `companion.hpp` with `sendText`, `sendBinary`, `poll(msgs)`, `isOpen` = any phone
  connected). `answer(gw, m)` replies go to all phones (simplest; the page tolerates unsolicited messages).
- When no phone is connected, skip work that only feeds phones (state, album pushes, screen) to save the
  Switch's CPU/battery.
- Delete `kRelayHost` and the relay connect path. No outbound sockets remain in `companion.hpp`.

### Page (`romfs`-free: shipped as files on the SD)
- Source of truth: `projects/companion/web/` (new) — `index.html`, `manifest.webmanifest`, icons, `jsQR.js`
  (jsqr@1.4.0, Apache-2.0, from npm), `lexend.woff2` (`@fontsource-variable/lexend` 5.3.0
  `lexend-latin-wght-normal.woff2`, OFL-1.1), license notices for both.
- Edits to `index.html`:
  - WebSocket: `` `${location.protocol === "https:" ? "wss" : "ws"}://${location.host}/ws?key=${key}` `` —
    remove `RELAY`.
  - Game icons: `tinfoil(tid)` → `` `/icon/${tid}?key=${key}` ``.
  - Music art: drop `i.ytimg.com`; show the placeholder.
  - jsQR from `./jsQR.js`; font from `./lexend.woff2`.
  - Remove every link to homenx/cardsnx.pages.dev and github (legal/about links → plain text "see the Switch's
    Settings > About" or remove).
  - In-page QR scanner: show only where `navigator.mediaDevices?.getUserMedia` exists (it won't on http); add
    a manual "paste pairing link/key" field if not already present.
  - Service worker: remove registration and `sw.js` (can't run on http).
  - Strip the `#k=` from the URL after storing (already done).
- Build/packaging: CI/`build.*` copy `projects/companion/web/*` to `switch/CardsNX/companion/` in
  HomeNX-full.zip (and the frontend zip, so the in-app updater ships page updates).
- A CI/test check: grep the shipped page for `https?://` / `wss?://` hosts — fail on anything except
  `www.w3.org` (SVG namespace).

### Switch UI (CardsNX pairing screen)
- QR = `http://<switch-ip>:8765/#k=<key>`; show `<switch-ip>:8765` as text under it. IP from
  `nifmGetCurrentIpAddress`; if not connected, show "Connect to Wi‑Fi first" instead of a QR.
- Update the comment at ~367 and the toggle's description: no relay; phone must be on the same Wi‑Fi.
- PRIVACY.md / README: the companion now talks to the Switch directly on your network; nothing is sent
  elsewhere.

### Robustness calls (Claude's, from the builder check)
- **Failed keys:** after a wrong/missing key on `/ws` or `/icon`, ignore new connections from that IP for 2 s
  (accept and close at once). Small `listen` backlog (2). Keeps LAN hammering from starving the loop.
- **Backpressure:** each phone has at most one partly-sent frame buffered. While a phone's buffer is non-empty,
  new screen frames are dropped *for that phone* (never block, never queue more); text messages queue up to
  256 KB per phone, beyond that the phone is disconnected. A phone that hasn't read anything for 30 s while data
  is pending is disconnected.
- **Last state:** the loop already keeps the last `state` JSON (`lastSent`); `hello` reuses it (no new buffer).
- **Sockets:** listener + 2 phone WebSockets + 1 HTTP request in flight = 4 sockets, beside the Discord status
  and API calls sharing `ensureNet()`'s socket init. The builder checks the configured limits in
  `presence.hpp` (`socketInitialize` config) and raises them only as needed, recording why.
- **Network start:** the companion already calls `ensureNet()` itself (shared network start, independent of the
  Discord status being on) — unchanged.
- **Page missing on the SD:** `/` serves a tiny built-in HTML page saying "Companion page not installed —
  update HomeNX" (no external links).
- **Updates:** page files are read per request (no long-held handles), so the in-app updater can overwrite them.
- **Verification:** host-side tests + the no-external-hosts check in CI; the user does a manual phone check
  (Android Chrome and one other browser) on hardware.

## Known trade-offs (accepted)
- Plain HTTP: someone on the same Wi‑Fi can read traffic (and the key in it). The key stops strangers without
  network access from controlling the Switch; it does not hide data from someone sniffing the LAN.
- If the Switch's IP changes, the saved link breaks and the page's storage (key, cached games) is per-origin:
  re-scan the QR. (The Android app will fix this with discovery.)
- No app install / offline page in browsers.

## Left to the builder
- Exact non-blocking socket loop and buffer sizes, within the daemon's socket budget.
- SHA-1 source for the handshake (mbedtls if linked, else a small local implementation with a test vector).
- Host-side unit tests for: HTTP request parsing, path sanitising, WebSocket accept key (RFC 6455 example:
  `dGhlIHNhbXBsZSBub25jZQ==` → `s3pPLMBiTxaQ9kYGzzhZRbK+xOo=`), frame encode/decode — keep these pieces in a
  header with no libnx dependency so `tests/` can build them.

## Addendum (2026-12-02, after the final review)
WebCodecs (`VideoDecoder`) is secure-context only, so the page's screen watching doesn't work over plain http. The user chose a browser fallback: when `VideoDecoder` is missing, the page plays the same H.264 stream through Media Source Extensions (`ManagedMediaSource` on Safari) using the vendored jmuxer 2.1.4 (MIT). Slightly higher latency than WebCodecs is accepted. The daemon side is unchanged.
