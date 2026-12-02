# CardsNX Android companion app — design (2026-12-02)

## Intent
A real native Android app for the CardsNX/HomeNX companion. Today the phone uses the web page the Switch serves
on the LAN (`projects/companion/web/index.html`, port 8765). The user wants **an app, not a web page in an app:
clean, sleek, beautiful and fast.** The LAN-only privacy rule from the LAN companion work stays: the app talks to
the user's Switch on the home network and to nothing else.

## Goals
- Native Kotlin + Jetpack Compose (Material 3) app with feature parity with the web page.
- Feels fast: opens instantly with the last known data (cached), smooth 60/120 fps scrolling and transitions,
  no web views anywhere.
- Pairs by scanning the Switch's QR (`http://<ip>:8765/#k=<32 hex key>`) with the camera, or by pasting the link.
- Finds the Switch again by itself when its IP changes (no re-scan).
- Screen watching with Android's hardware H.264 decoder (lower latency than any browser path).
- Built, tested and published by GitHub Actions as an APK on the fork's `latest` release.

## Non-goals
- iPhone (Flutter was considered and dropped).
- Google Play distribution (sideloaded APK).
- Background service, push notifications, home-screen widgets (can come later).
- Changes to the Switch side. The daemon's protocol and routes stay exactly as they are.
- Remote access outside the home network.

## Anti-goals (failure even if it works)
- Any WebView, or reusing the HTML page inside the app.
- Any network traffic to anything but the paired Switch on the LAN: no analytics, crash reporters, Firebase,
  Google Play Services, ad SDKs, remote fonts or image CDNs.
- Janky or slow UI (blocking the main thread on network/decoding, layout jumps while data loads).

## Constraints
- **Protocol (unchanged, source of truth: `projects/daemon/src/companion.hpp` `answer()`/`threadFunc()` and
  `projects/companion/web/index.html` `connect()`):**
  - WebSocket `ws://<ip>:8765/ws?key=<key>`; wrong key → HTTP 403 (and a 2 s per-IP cooldown on the Switch).
  - Switch → phone text JSON `type`s: `hello` (`online`, `state`), `state` (`playing{name,tid?,since}|null`,
    `battery`, `charging`, `todayMinutes`; at least every ~27 s), `games` (`[{tid,name}]`), `homebrew`
    (`list[{name,path}]`), `pic` (base64 JPEG in parts: `kind` photo|avatar|friend, `key`, `part`, `parts`, `data`,
    photo extras `game`, `video`), `profile`, `friends` (`[{id,name,status,last,fav}]`), `achievements`
    (`watching,hours,played,earned[],left[]`), `settings` (`values{...}`), `music`, `sys` (`brightness`),
    `toast` (`text`), `alert` (`text`).
  - Switch → phone binary: screen frames, byte 0 = 1 for a keyframe else 0, then one H.264 Annex-B access unit.
  - Phone → Switch `{"cmd":...}`: `games`, `launch{tid}`, `album{after|before}`, `profile`, `friends{have[]}`,
    `achievements`, `settings`, `set{key,value}`, `pad{b,x,y,rx,ry}`, `screen` (repeat every 4 s while watching),
    `screen_off`, `type{text}`, `key{k}`, `music{a,v?}`, `sys{brightness?}`, `power{p:1 sleep|2 off|3 restart}`,
    `find`, `homebrew`, `nro{path}`.
  - `GET /icon/<16 hex tid>?key=<key>` → game icon JPEG (`Cache-Control: private, max-age=86400`).
  - At most 2 phones at once. The Switch pings after 25 s quiet and drops a phone silent for 60 s.
- Settings keys, ranges and defaults: `kKnobs` in `companion.hpp` (ints with lo..hi, booleans where lo = -1).
- Pad bitmask and key codes: as the web page's remote uses them (`data-b`, `data-key` in index.html).
- The cloud environment can't reach Google Maven/Gradle; **all Android builds and tests run in GitHub Actions.**
- Repo rules from earlier work: commit straight to master; never commit keys or secrets.

## Approaches considered
1. **Kotlin + Jetpack Compose (chosen).** Native rendering, Material 3, smallest APK, direct access to MediaCodec
   for screen watching.
2. Flutter — also native-drawn and could later target iPhone, but a bigger APK and native plug-ins needed for
   video and QR anyway. Dropped (Android only).
3. React Native / JS frameworks — closer to "a web page in an app", which the user doesn't want. Dropped.

## Design

### Project
- Location `projects/companion/android/` (Gradle Kotlin DSL, version catalog). App name **CardsNX**, package
  `dev.reixaforge.cardsnx` (Claude's call), icon from `projects/companion/web/cards-512.png` (adaptive icon).
- minSdk 26, targetSdk/compileSdk 35, Kotlin 2.x, Compose BOM (current stable at build time).
- Dependencies (allowlist — CI fails on anything else): AndroidX core/activity/lifecycle/navigation/datastore,
  Compose (material3, icons-extended), OkHttp (WebSocket + HTTP), kotlinx-serialization-json,
  kotlinx-coroutines, CameraX + `com.google.zxing:core` (offline QR), Coil 3 (OkHttp network fetcher, disk cache).
  No `com.google.android.gms`, `com.google.firebase`, `mlkit` or analytics/crash libraries.
- Permissions: `INTERNET`, `ACCESS_NETWORK_STATE`, `ACCESS_WIFI_STATE` (subnet for discovery), `CAMERA`
  (pairing only, asked when the user taps Scan). Cleartext traffic allowed (the Switch serves plain http/ws).

### Architecture
- Single activity, Compose navigation. Layers:
  - `protocol/`: data classes for every message above, a `decode(text): SwitchMessage` and `encode(cmd)`;
    pure Kotlin, unit-tested on the JVM.
  - `connection/`: `SwitchConnection` — one OkHttp WebSocket, states `Disconnected | Connecting | Online`,
    exponential reconnect (1 s → 15 s), 60 s silence watchdog (same rule as the page), `send(cmd)`, a `Flow` of
    messages and a `Flow` of binary frames. Pauses when the app is in the background (no background service),
    reconnects on resume.
  - `pairing/`: stored Switch (key, last IP, Switch name if known) in DataStore; QR/link parsing
    (`http://<ip>:8765/#k=<32 hex>` or a bare key); **discovery**: if the last IP fails, probe the phone's
    Wi-Fi /24 on port 8765 in parallel (short timeouts), and accept the first host that upgrades `/ws?key=` and
    sends `hello`; save the new IP. Respect the Switch's 2 s cooldown: one wrong-key attempt per host per scan.
  - `data/`: repositories that keep the latest games, homebrew, profile, friends, achievements, settings and
    album thumbnails, cached on disk (JSON + images) so screens render instantly on launch, then refresh.
  - `ui/`: screens below, one ViewModel each.
- Picture parts reassembled per `kind:key` (ignore orphan parts, as the page does).

### Screens (parity with the page's tabs: home, album, remote, me, awards, settings)
- **Pairing** (first run / "Pair another Switch"): Scan QR (CameraX preview + ZXing), or paste link/key.
- **Home**: connection pill, what's playing (icon, name, "for 1 h 20 min"), battery (+charging), played today;
  games grid with icons (`/icon/`), tap → sheet with Launch; homebrew list (search) → Open.
- **Album**: grid of screenshots/video thumbnails, newest first, "Load older"; viewer with pinch zoom;
  Save to the phone's Pictures/CardsNX (MediaStore; no storage permission on API 29+), Share.
- **Remote**: controller (D-pad, ABXY, L/R/ZL/ZR, +/−, Home, Capture, two sticks; haptic feedback;
  sends `pad` like the page incl. the 2.5 s keep-alive while held), typing box (`type`), Enter/Delete keys,
  music card (title, artist, play/pause/next/prev, volume), brightness slider, find controllers,
  sleep/off/restart with confirm.
- **Watch screen**: full-screen landscape `SurfaceView`, `MediaCodec` H.264 decoder fed with access units,
  starts at the first keyframe, sends `screen` every 4 s and `screen_off` on exit; drops late frames to stay live.
- **Me**: profile (avatar, name, friend code, total play time, most played), friends (avatars, online status,
  favourites first).
- **Awards**: earned (by game, tier, date) and still to get.
- **Settings**: the Switch's settings from `settings` (sliders/switches by `kKnobs` ranges) and app settings
  (forget this Switch, pair another, about/licences).
- Toasts/alerts from the Switch as Material snackbars.

### Look and feel
- Dark theme matching the page's palette (night `#070b1d`, panels `#10162f`/`#161e3d`, teal accent), Lexend
  bundled as a font resource, Material 3 components restyled to it; edge-to-edge, predictive back,
  shared-element transitions for game → sheet and photo → viewer, skeletons instead of spinners.
- Performance budget: cold start to Home with cached data < 1 s on a mid-range phone; no main-thread
  JSON parsing or base64 decoding; images decoded off-thread at display size.

### Calls from the builder check (Claude's)
- **Discovery and the 2-phone cap:** the Switch answers a 3rd `/ws` with HTTP 503 (refuses; never evicts). A
  probe that gets `101` + `hello` closes at once (code 1000) and is counted as found; `503` = "this is the Switch,
  but two phones are already connected" (show that to the user); `403` = a CardsNX Switch with a different key
  (show "this Switch was re-paired; scan its QR again"). Probes never retry a host inside its 2 s cooldown.
- **No local Gradle:** CI uses `gradle/actions/setup-gradle` with a pinned Gradle version (no wrapper jar
  committed; `gradle` runs directly). Work is split into small steps that each get a CI run; failed early runs
  are expected and fixed in the next commit.
- **Release asset:** `android.yml` creates the `latest` release only if missing and otherwise only uploads
  `CardsNX-companion.apk` with `--clobber`; it never edits notes or other assets (no race with `switch.yml`).
- **Screen watching:** the stream is the Switch recorder's 1280x720 at 30 fps H.264. Drop policy as the page:
  if the decoder falls more than ~8 frames behind, skip to the next keyframe. Done = smooth on the user's phone
  with no growing delay over 5 minutes.

### Build and release (GitHub Actions)
- New workflow `.github/workflows/android.yml` on `push` to master touching `projects/companion/android/**` and on
  `workflow_dispatch`: JDK 17, `gradle test lint assembleRelease`, dependency allowlist check, a no-hosts check
  (no hard-coded hostnames/URLs in `src/main` except the Switch URL templates), upload
  `CardsNX-companion.apk` to the `latest` release.
- Release signing from GitHub secrets (`ANDROID_KEYSTORE_B64`, `ANDROID_KEYSTORE_PASSWORD`, `ANDROID_KEY_ALIAS`,
  `ANDROID_KEY_PASSWORD`); without them the job fails rather than ship a differently signed APK. **User decision:**
  Claude generates one permanent RSA-4096 keystore (validity 30 years) with `keytool`, stores it as those secrets
  on reixa-forge/homenx, and puts a backup (`cardsnx-release.jks` + passwords) in the user's local repo folder under
  a git-ignored `keys/` directory for the user to keep safe. The keystore is never committed.

### Testing
- JVM unit tests: protocol decode/encode for every message type (fixtures captured from the daemon's JSON
  builders), QR/link parsing, picture-part reassembly, pad bitmask, reconnect/backoff and watchdog timing (fake
  clock), discovery candidate ordering.
- Compose UI tests (Robolectric in CI) for pairing and Home rendering from cached data.
- A fake Switch for tests: an OkHttp `MockWebServer` WebSocket speaking the protocol.
- Manual on-device check by the user on each release.

## Left to the builder
- Exact library versions (current stable), module split (single `app` module is fine), navigation details,
  animation specs, icon set, string wording (plain English, matching the page's tone).
