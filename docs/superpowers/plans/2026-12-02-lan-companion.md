# LAN Companion Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The phone companion app talks to the Switch directly on the LAN: the daemon serves the page, game icons and the WebSocket; no relay, no third-party hosts.

**Architecture:** Two new header-only, libnx-free pieces in `projects/daemon/src/` — `lan_http.hpp` (HTTP/WebSocket parsing and encoding, SHA-1, path rules) and `lan_server.hpp` (a non-blocking POSIX-socket server, polled from the existing companion thread). Both build and are tested on the host. `companion.hpp` swaps its relay `Gateway` for `LanServer`. The page moves into the repo (`projects/companion/web/`), stripped of external hosts, and ships to `switch/CardsNX/companion/`.

**Tech Stack:** C++20 (libnx/devkitA64 on device, g++ on host), POSIX sockets, plain HTML/JS, GitHub Actions.

**Spec:** `docs/superpowers/specs/2026-12-02-lan-companion-design.md`

## Global Constraints

- Port `8765`; listen on `0.0.0.0`; `listen` backlog `2`.
- At most `2` phone WebSockets; a 3rd gets HTTP `503`.
- Pages from `sdmc:/switch/CardsNX/companion/`; on the host tests, any root dir passed in.
- Routes: files (GET only, else `405`); `/ws?key=<key>` (wrong/missing key → `403` before upgrade, constant-time compare); `/icon/<16 hex tid>?key=<key>` (key required, missing icon → `404`).
- Request line + headers cap `4096` bytes → `431`. Phone frames > `65536` bytes → close `1009`.
- Failed key from an IP → that IP's new connections are accepted and closed at once for `2000` ms.
- Backpressure: at most one partly sent frame per phone; screen (binary) frames dropped for a phone with unsent bytes; queued text per phone > `256 KB` → disconnect; unsent bytes with no send progress for `30000` ms → disconnect.
- On a new phone: send `{"type":"hello","online":true,"state":<last state JSON or null>}`.
- Missing page file for `/` → built-in page with text `Companion page not installed — update HomeNX` and no links.
- Zero outbound connections from the companion; the shipped page contains no `http(s)://`/`ws(s)://` host except `www.w3.org`.
- Pairing QR: `http://<switch-ip>:8765/#k=<key>`; text under it `<switch-ip>:8765`; no IP → `Connect to Wi‑Fi first` instead of a QR.
- Vendored: jsQR `1.4.0` (`dist/jsQR.js`, Apache-2.0); `@fontsource-variable/lexend` `5.3.0` `files/lexend-latin-wght-normal.woff2` (OFL-1.1).
- `lan_http.hpp` / `lan_server.hpp` must not include libnx headers (`<switch.h>`), so `tests/` can build them with host g++.
- Commits: author `reixa-forge <reixa-forge@users.noreply.github.com>`; end each message with
  `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>` and `Claude-Session: https://claude.ai/code/session_01JBKsaRxS5cuYvWHrwkQuBx`.

## Review Focus

1. A phone that reconnects again and again (the page retries with backoff) must not leak sockets: after 20 connect/close cycles, `phones()==0` and a new phone still connects. → Task 2 test `reconnect_cycles`.
2. An HTTP request arriving in several TCP pieces (slow Wi‑Fi) is still answered. → Task 2 test `split_request`.
3. A phone that stops reading (Wi‑Fi drop mid-screen-share) must not grow memory: unsent bytes stay ≤ one frame while binary frames are dropped, then it's dropped after 30 s. → Task 2 test `stalled_reader`.
4. Encoded or tricky paths (`/%2e%2e/x`, `/..%2fx`, `/a/../b`, `/.hidden`, `//etc/passwd`, `\\x`) never escape the page folder. → Task 1 test `paths`.
5. Turning the companion off with phones connected closes every socket and the listener (port free again). → Task 2 test `stop_closes_all`.

---

### Task 1: `lan_http.hpp` — HTTP/WebSocket building blocks

**Files:**
- Create: `projects/daemon/src/lan_http.hpp`
- Create: `tests/lan_http_test.cpp`
- Create: `tests/run_lan_companion.sh` (builds and runs every `tests/lan_*_test.cpp` with the sanitizer flags used by `tests/run_cards_personalization.sh`, `-Iprojects/daemon/src`, timeout 20 s each)
- Modify: `.github/workflows/switch.yml` — in the "Host tests" step (job that runs `tests/run_cards_personalization.sh`), add `bash tests/run_lan_companion.sh`

**Interfaces (namespace `switchu::daemon::lan`):**
- Produces:
  - `struct Request { std::string method, path, query; std::map<std::string, std::string> headers; };` (header names lowercased; `path` without `?query`)
  - `enum class Parse { Incomplete, Ok, Bad, TooLarge };`
  - `Parse parseRequest(std::string_view buf, Request& out, size_t& consumed);` (TooLarge when no `\r\n\r\n` within 4096 bytes)
  - `std::string queryParam(std::string_view query, std::string_view name);` ("" if absent; no percent-decoding)
  - `std::optional<std::string> safeRelativePath(std::string_view urlPath);` (`"/"` → `"index.html"`; rejects `%`, `\`, NUL, `..`, any segment starting with `.`, empty segments, non-leading-`/`)
  - `const char* mimeFor(std::string_view file);` (html, js, json, webmanifest, png, jpg/jpeg, woff2, svg, txt; else `nullptr`)
  - `std::array<uint8_t, 20> sha1(std::string_view data);`
  - `std::string base64(const uint8_t* data, size_t n);`
  - `std::string wsAccept(std::string_view clientKey);`
  - `bool keysEqual(std::string_view a, std::string_view b);` (constant time over the longer length; false on length mismatch)
  - `bool parseTid(std::string_view hex16, uint64_t& out);` (exactly 16 hex digits)
  - `std::string encodeFrame(uint8_t opcode, const void* data, size_t n);` (FIN set, unmasked, 7/16/64-bit lengths)
  - `struct Frame { uint8_t opcode = 0; std::string payload; };`
  - `enum class FrameParse { Incomplete, Ok, Bad, TooLarge };`
  - `FrameParse decodeFrame(std::string_view buf, Frame& out, size_t& consumed, size_t maxPayload = 65536);` (requires mask bit; FIN=0 or opcode 0 → Bad)
  - `std::string httpResponse(int status, std::string_view reason, std::string_view contentType, std::string_view body, std::string_view extraHeaders = {});` (adds `Content-Length`, `Connection: close`, `Cache-Control: no-cache`)
  - `inline constexpr std::string_view kMissingPage` (HTML containing `Companion page not installed — update HomeNX`, no `http`)

- [ ] **Step 1: Write the failing tests** in `tests/lan_http_test.cpp` (plain `main()` + `assert`, as in `tests/plus_menu_test.cpp`), one block per name:
  - `sha1_vectors`: `sha1("abc")` hex = `a9993e364706816aba3e25717850c26c9cd0d89d`; `sha1("")` = `da39a3ee5e6b4b0d3255bfef95601890afd80709`; a 1,000,000×`'a'` input = `34aa973cd4c4daa4f61eeb2bdbad27316534016f`.
  - `ws_accept`: `wsAccept("dGhlIHNhbXBsZSBub25jZQ==") == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="`.
  - `parse_request`: full GET with `Upgrade: websocket` header parses Ok, `path=="/ws"`, `queryParam(query,"key")` returns the key, `headers["upgrade"]=="websocket"`; the same bytes cut before `\r\n\r\n` → Incomplete; 5000 bytes with no terminator → TooLarge; `"garbage\r\n\r\n"` → Bad.
  - `paths`: `"/"`→`index.html`; `"/jsQR.js"`→`jsQR.js`; nullopt for each of `/%2e%2e/x`, `/..%2fx`, `/a/../b`, `/.hidden`, `//etc/passwd`, `/a\\b`, `""`, `"x"`.
  - `mime`: `mimeFor("index.html")` starts with `text/html`; `"x.woff2"` → `font/woff2`; `"x.exe"` → nullptr.
  - `frames`: a masked client text frame (build it in the test with mask `{1,2,3,4}`) for `"{\"cmd\":\"games\"}"` decodes Ok with opcode 1 and that payload; truncated → Incomplete; unmasked → Bad; payload length 65537 → TooLarge; `encodeFrame(2, buf, 70000)` header is `0x82 0x7F` + 8-byte length; `encodeFrame(1,"hi",2)` == `"\x81\x02hi"`.
  - `keys_tids`: `keysEqual("ab","ab")`, `!keysEqual("ab","ac")`, `!keysEqual("ab","abc")`; `parseTid("0100000000010000", t)` → t `0x0100000000010000`; `"0100"` and `"zz00000000010000"` rejected.
- [ ] **Step 2: Run** `bash tests/run_lan_companion.sh` — expected: compile failure (`lan_http.hpp` missing).
- [ ] **Step 3: Implement** `projects/daemon/src/lan_http.hpp` (header-only, `inline`, std only; SHA-1 per FIPS 180-1).
- [ ] **Step 4: Run** `bash tests/run_lan_companion.sh` — expected: `LAN http tests passed.` and exit 0, no sanitizer reports.
- [ ] **Step 5: Commit** (`lan_http.hpp`, test, runner, workflow) — "daemon: LAN HTTP/WebSocket helpers for the companion".

### Task 2: `lan_server.hpp` — the non-blocking server

**Files:**
- Create: `projects/daemon/src/lan_server.hpp`
- Create: `tests/lan_server_test.cpp` (real loopback sockets, port 0, fake clock)

**Interfaces (namespace `switchu::daemon::lan`):**
- Consumes: everything from Task 1.
- Produces:
  - `struct ServerConfig { uint16_t port = 8765; std::string root; std::string key; size_t maxPhones = 2; std::function<std::vector<uint8_t>(uint64_t)> icon; std::function<uint64_t()> nowMs; };`
  - `class LanServer` with:
    - `bool start(const ServerConfig& cfg);` (socket, `SO_REUSEADDR`, bind, listen(2), non-blocking; false on failure)
    - `void stop();` (closes listener and every socket; idempotent; destructor calls it)
    - `bool listening() const; uint16_t port() const;` (actual bound port, for port 0)
    - `void setKey(std::string key);`
    - `size_t phones() const;`
    - `void pump(std::vector<std::string>& in, std::vector<int>& joined);` — one pass, never blocks: accept, read, answer HTTP (files / icon / errors, then close), upgrade `/ws`, decode frames (text → `in`; ping → pong; close → close), flush pending output, apply the cooldown/backpressure/idle rules. `joined` gets the ids of phones upgraded in this pass.
    - `void sendText(const std::string& json);` and `void sendText(const char* data, size_t n);` (all phones)
    - `void sendTextTo(int phoneId, const std::string& json);`
    - `void sendBinary(const void* data, size_t n);` (per phone: skipped while it has unsent bytes)
    - `size_t pendingBytes(int phoneId) const;`
  - Phone ids are unique for the server's life (not reused).
  - At most 1 plain-HTTP connection is handled at a time; further connections wait in the listen backlog (not accepted) until it closes. Phone WebSockets don't count toward this. An HTTP connection without a complete request after `5000` ms is closed.
  - Use only POSIX (`<sys/socket.h>`, `<netinet/in.h>`, `<arpa/inet.h>`, `<fcntl.h>`, `<poll.h>`, `<unistd.h>`); pass `MSG_NOSIGNAL` where defined (`#ifdef`); files read with `std::ifstream` per request (no long-held handles).

- [ ] **Step 1: Write the failing tests** in `tests/lan_server_test.cpp`. A test helper pumps the server in a loop (≤ 2 s) while a client socket does blocking I/O with a timeout. Root is a temp dir containing `index.html` = `<p>hi</p>`. Fake clock `uint64_t g_now` returned by `nowMs`. Blocks:
  - `serves_files`: `GET / ` → `200`, `Content-Type: text/html`, body `<p>hi</p>`; `GET /nope.js` → `404`; `POST /` → `405`; `GET /../x` → `404`.
  - `missing_page`: root without `index.html`, `GET /` → `200` with body == `kMissingPage`.
  - `ws_key`: `/ws?key=<wrong>` → `403` and no upgrade; `/ws?key=<right>` → `101` with the correct `Sec-WebSocket-Accept`; `pump` reports the id in `joined`; a masked text frame from the client appears in `in`; `sendTextTo(id, "{\"type\":\"x\"}")` reaches the client as one text frame.
  - `cooldown`: after a wrong key, a correct `/ws` request at `g_now+500` is closed with no response bytes; at `g_now+2001` it upgrades.
  - `phone_cap`: 2 phones upgrade; the 3rd gets `503`.
  - `icon`: `icon` callback returns `{0xFF,0xD8,0xFF}` for tid `0x0100000000010000`, empty otherwise; `/icon/0100000000010000?key=<right>` → `200 image/jpeg` with those 3 bytes; other tid → `404`; wrong key → `403`.
  - `split_request`: send the `GET /` request in two writes 50 ms apart → `200`.
  - `reconnect_cycles`: 20× (upgrade, close client); then `phones()==0` and a new phone upgrades.
  - `stalled_reader`: one phone never reads; call `sendBinary` with 256 KB frames 200 times while pumping; assert `pendingBytes(id) <= 256*1024 + 14` throughout; advance `g_now` by 30001 and pump → `phones()==0`.
  - `oversize_frame`: client sends a 70000-byte masked frame → server sends close frame with code `1009` and drops the phone.
  - `slow_client`: a client connects and sends nothing; at `g_now+5001` it is closed and a `GET /` from a second client gets `200`.
  - `stop_closes_all`: 2 phones connected; `stop()` → both clients read EOF; `start()` on the same port succeeds again.
- [ ] **Step 2: Run** `bash tests/run_lan_companion.sh` — expected: compile failure (`lan_server.hpp` missing).
- [ ] **Step 3: Implement** `projects/daemon/src/lan_server.hpp`.
- [ ] **Step 4: Run** `bash tests/run_lan_companion.sh` — expected: both test programs pass, no sanitizer reports, under 20 s each.
- [ ] **Step 5: Commit** — "daemon: non-blocking LAN server for the companion".

### Task 3: Companion thread uses `LanServer` (relay removed)

**Files:**
- Modify: `projects/daemon/src/companion.hpp` (header comment lines 1–9; `kRelayHost` line 24; every `Gateway&` parameter: `sendPicture` 124, `sendShots` 201, `sendProfile` 243, `sendFriends` 332, `answer` 633; `threadFunc` 711–851)
- Modify: `projects/daemon/src/presence.hpp:556-569` (`ensureNet`: `sb_efficiency` 4 → 7, comment: listener + 2 phones + 1 HTTP request + Discord gateway + API call + 1 spare; ≈ +480 KB of the daemon's 8 MB heap)

**Interfaces:**
- Consumes: `LanServer`, `ServerConfig` (Task 2); `switchu::control_cache::readIcon(uint64_t)` from `<switchu/control_cache.hpp>`.
- Produces: unchanged public API (`start`, `stop`, `takeLaunch`, `takeSettingsNews`, `takePower`).

- [ ] **Step 1: Replace the transport.** Functions that took `Gateway& gw` take `LanServer& gw` (keep the name `gw` to keep the diff small); `gw.sendText(msg, k)` at line 143 uses `LanServer::sendText(const char*, size_t)`. Server config: `port 8765`, `root "sdmc:/switch/CardsNX/companion"`, `key cfg.key`, `maxPhones 2`, `icon = control_cache::readIcon`, `nowMs` = the thread's `now`.
- [ ] **Step 2: Rewrite the loop's connection part:** enabled + `ensureNet()` → `start` if not listening (retry every 5 s on failure); key changed → `setKey`; disabled → `stop`. Each pass: `pump(msgs, joined)`; for each joined id `sendTextTo(id, hello)` with `hello = {"type":"hello","online":true,"state":<lastSent or null>}`; then `answer(gw, m)` per message. When `phones()==0`, skip state sends, album pushes and screen frames (still pump; keep play-time counting); keep `g_screenWanted` timeout logic. Sleep 8 ms while watching the screen, else 50 ms (the server must answer HTTP promptly).
- [ ] **Step 3: Delete** `kRelayHost`, the `gw.open(...)`/`failures`/`retryAt` relay reconnect logic and the relay wording in comments; rewrite the header comment for the LAN server. Raise `sb_efficiency` in `presence.hpp` as stated above.
- [ ] **Step 4: Verify** `grep -nE "Gateway|kRelayHost|workers\.dev|pages\.dev|gw\.open" projects/daemon/src/companion.hpp` → no output; `bash tests/run_lan_companion.sh` still passes. (The Switch build is verified by CI at the end; there is no local devkitPro.)
- [ ] **Step 5: Commit** — "daemon: companion serves phones on the LAN; relay client removed".

### Task 4: The page in the repo, with no external hosts

**Files:**
- Create: `projects/companion/web/index.html` (from `/home/claude/companion-src/index.html`), `manifest.webmanifest`, `cards-180.png`, `cards-192.png`, `cards-512.png` (from `/home/claude/companion-src/`), `jsQR.js`, `lexend.woff2`, `LICENSE.jsQR` (Apache-2.0 text from the npm package), `LICENSE.lexend` (OFL-1.1 text from the npm package)
- Create: `tools/check_companion_page.py`
- Modify: `.github/workflows/switch.yml` — Host tests step: `python3 tools/check_companion_page.py`; every place that assembles `dist/frontend/switch/CardsNX/` (next to the `cards-romfs` copy): `mkdir -p dist/frontend/switch/CardsNX/companion && cp -r projects/companion/web/. dist/frontend/switch/CardsNX/companion/` and `test -s dist/frontend/switch/CardsNX/companion/index.html` beside the other `test -s` lines. Mirror the copy in `build.sh`/`build.ps1` only if they assemble `dist/frontend`.
- Modify: `THIRD_PARTY_NOTICES.md` — add jsQR 1.4.0 (Apache-2.0) and Lexend (OFL-1.1).

**Interfaces:**
- Consumes: routes from Task 2 (`/ws?key=`, `/icon/<tid>?key=`); page served at `/`.
- Produces: `tools/check_companion_page.py [dir]` (default `projects/companion/web`): exit 1 and print `file:line host` for every `(https?|wss?)://host` except `www.w3.org`; exit 0 and print `companion page: no external hosts` otherwise.

- [ ] **Step 1: Write the check first** and run `python3 tools/check_companion_page.py /home/claude/companion-src` — expected: exit 1 listing at least `homenx-companion.4demsher.workers.dev`, `tinfoil.media`, `i.ytimg.com`, `cdn.jsdelivr.net`.
- [ ] **Step 2: Copy and vendor:** `npm pack jsqr@1.4.0 @fontsource-variable/lexend@5.3.0` in a temp dir; take `dist/jsQR.js`, `files/lexend-latin-wght-normal.woff2` (→ `lexend.woff2`), and each package's LICENSE.
- [ ] **Step 3: Edit `index.html`:**
  - `RELAY` constant removed; `connect()` opens `` `${location.protocol === "https:" ? "wss" : "ws"}://${location.host}/ws?key=${key}` ``.
  - `tinfoil(tid)` returns `` tid ? `/icon/${tid}?key=${key}` : "" `` (use whatever variable holds the stored key at call time).
  - Music art (`i.ytimg.com`, ~line 842): no background image; the existing placeholder styling shows.
  - jsQR `<script>`/loader → `./jsQR.js`; `@font-face` url → `./lexend.woff2`.
  - Every `pages.dev` / github link removed or replaced by plain text `Settings > About on your Switch`.
  - QR scanner UI shown only when `navigator.mediaDevices && navigator.mediaDevices.getUserMedia`; the unpaired screen always offers a text field to paste the pairing link or the 32-hex key (accept either; extract `k=` from a link), stored like the QR path stores it.
  - Remove the service worker registration (line ~971); do not ship `sw.js`.
  - `manifest.webmanifest`: keep, icons pointing at the shipped PNGs.
- [ ] **Step 4: Verify** `python3 tools/check_companion_page.py` → `companion page: no external hosts`, exit 0; `node -e` syntax check of each inline `<script>` block (extract with a short script; `new Function(src)` must not throw); `grep -c "sw.js" projects/companion/web/index.html` → 0.
- [ ] **Step 5: Commit** — "companion: page served by the Switch, no external hosts".

### Task 5: Pairing on the Switch and user-facing text

**Files:**
- Modify: `projects/cards/src/CardsActivity.cpp` — `openCompanionQr` (~8736–8751), `drawCompanionQr` (text under the QR), comment at ~367–368, toggle description at ~9894–9898
- Modify: `PRIVACY.md` (companion section), `README.md` (only if it mentions the relay or homenx.pages.dev/app)

**Interfaces:**
- Consumes: `readConsoleSettings().ip` (`projects/cards/src/Library.cpp:2630`) for the Switch's IP, or the same `nifmGetCurrentIpAddress` formatting if that function isn't reachable from `CardsActivity`.

- [ ] **Step 1: QR:** `link = "http://" + ip + ":8765/#k=" + key`; `m_qrText = ip + ":8765"`. Empty IP → no QR modules (`m_qrSize = 0`), `m_qrText = "Connect to Wi‑Fi first"`; draw `m_qrText` under the code area (check how `m_qrText` is drawn today and keep that spot).
- [ ] **Step 2: Text:** comment at ~367: the daemon serves the companion on the LAN (port 8765), no relay. Toggle description: `Your Switch on your phone, on the same Wi‑Fi: what's playing, the battery and your games`. Replace the `openCompanionQr` comment (drop "adds the app to its Home Screen"). PRIVACY.md: the companion talks to the Switch directly on your network; nothing goes to any server; traffic is unencrypted on your Wi‑Fi.
- [ ] **Step 3: Verify** `grep -n "pages.dev/app\|workers.dev" projects/cards/src/CardsActivity.cpp PRIVACY.md README.md` → no output; `python3 tools/check_cards_lang.py` passes; `bash tests/run_cards_personalization.sh` passes (if `nlohmann/json.hpp` is missing on the host, install `nlohmann-json3-dev` or note it in the report).
- [ ] **Step 4: Commit** — "cards: pair the companion with the Switch's LAN address".

### Task 6: Screen watching over plain http (MSE fallback)

Added after the final review: WebCodecs (`VideoDecoder`) exists only in secure contexts, so on `http://<switch-ip>:8765` screen watching was dead. The user chose a browser fallback. Media Source Extensions (and Safari's `ManagedMediaSource`) are not secure-context gated.

**Files:**
- Create: `projects/companion/web/jmuxer.min.js` (jmuxer `2.1.4`, `dist/jmuxer.min.js`, MIT, from npm), `projects/companion/web/LICENSE.jmuxer`
- Modify: `projects/companion/web/index.html` (the screen section: `onFrame`, `watch`, `stopWatching`, the screen view markup, and the C1 interim hiding of the Watch button)
- Modify: `THIRD_PARTY_NOTICES.md` (jmuxer 2.1.4, MIT)
- Create: `tests/companion_screen_smoke.py` (manual/dev check, not wired into CI: needs Google Chrome)

**Interfaces:**
- Consumes: binary WebSocket messages from the Switch, unchanged: byte 0 = `1` for a keyframe else `0`, then one H.264 Annex-B access unit; the page sends `{"cmd":"screen"}` every 4 s while watching.
- Produces: in the page, `watch()` picks the path: `"VideoDecoder" in window` → existing WebCodecs canvas path, unchanged; else `window.ManagedMediaSource || window.MediaSource` → MSE path; else the existing "not available" message.

- [ ] **Step 1: Write the smoke test** `tests/companion_screen_smoke.py` (Python Playwright, `executable_path="/opt/google/chrome/chrome"` overridable by env `CHROME`): generate a 3 s 640x360 30 fps H.264 Annex-B stream with ffmpeg (`-c:v libx264 -profile:v high -g 30 -bsf:v h264_mp4toannexb -f h264`), split it into access units (keyframe flag = AU contains NAL type 5). Serve `projects/companion/web` with `http.server` on 127.0.0.1. `add_init_script`: delete `window.VideoDecoder` and `window.EncodedVideoChunk` (forces the MSE path), set `localStorage["homenx.key"]` to 32 hex, and replace `window.WebSocket` with a fake that opens, sends `{"type":"hello","online":true,"state":null}`, and after it receives `{"cmd":"screen"}` delivers the access units as `ArrayBuffer`s at 30 fps. Click the Watch control. Assert within 10 s: the MSE `<video>` has `readyState >= 2` and `currentTime > 0`, and no page errors. A second case without deleting `MediaSource` *and* `ManagedMediaSource` too → the "not available" message shows and no exception.
- [ ] **Step 2: Run** `python3 tests/companion_screen_smoke.py` — expected: FAIL (no MSE path yet).
- [ ] **Step 3: Implement** in `index.html`: load `./jmuxer.min.js` lazily (inject a `<script>` once, on the first MSE watch). MSE path: a `<video muted playsinline autoplay>` in the screen view (set `disableRemotePlayback = true` for ManagedMediaSource), `new JMuxer({ node: video, mode: "video", flushingTime: 0, clearBuffer: true, debug: false })`; wait for the first keyframe, then `feed({ video: data })` per frame; keep latency low — when `buffered.end(last) - currentTime > 0.5`, jump `currentTime` to `end - 0.1`; `stopWatching()` destroys the muxer and hides the video. The Watch button is shown when either path exists; the canvas path stays the first choice. Remove the interim hide rule only where MSE now covers it.
- [ ] **Step 4: Verify** `python3 tests/companion_screen_smoke.py` passes both cases; `python3 tools/check_companion_page.py` passes (jmuxer has no external hosts); node syntax check of inline scripts.
- [ ] **Step 5: Commit** — "companion: watch the screen over plain http (MSE fallback)".
