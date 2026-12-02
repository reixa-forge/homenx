# CardsNX Android Companion Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A native Android app (CardsNX) that does everything the LAN companion web page does, talking only to the paired Switch.

**Architecture:** One Gradle `app` module in `projects/companion/android/`. Pure-Kotlin layers (`protocol`, `pairing`, `connection`, `data`) are JVM-unit-tested; Compose UI on top. Every build and test runs in GitHub Actions (`android.yml`); the cloud sandbox cannot reach Google Maven or Gradle.

**Tech Stack:** Kotlin 2.x, Jetpack Compose + Material 3, OkHttp (WebSocket/HTTP, MockWebServer in tests), kotlinx-serialization-json, kotlinx-coroutines, DataStore, CameraX + `com.google.zxing:core`, Coil 3, MediaCodec, Robolectric, GitHub Actions.

**Spec:** `docs/superpowers/specs/2026-12-02-android-companion-design.md`

## Global Constraints

- Location `projects/companion/android/`; single module `app`; app name `CardsNX`; applicationId/namespace `dev.reixaforge.cardsnx`.
- minSdk 26, targetSdk 35, compileSdk 35, JDK 17, Gradle pinned in CI via `gradle/actions/setup-gradle` (`gradle-version: 8.11.1`); no wrapper jar committed.
- Dependencies limited to: AndroidX (core, activity, lifecycle, navigation, datastore, camera), Compose BOM (material3, icons-extended, ui-test), OkHttp + mockwebserver, kotlinx-serialization-json, kotlinx-coroutines(+test), `com.google.zxing:core`, Coil 3 (+ okhttp network), Robolectric, JUnit4. Forbidden group prefixes: `com.google.android.gms`, `com.google.firebase`, `com.google.mlkit`, anything analytics/crash/ads. No WebView anywhere.
- Network: only the paired Switch. URL templates exactly `ws://<ip>:8765/ws?key=<key>` and `http://<ip>:8765/icon/<TID16>?key=<key>`; port `8765`. No other hostnames or URLs in `src/main`.
- Protocol (unchanged; source of truth `projects/daemon/src/companion.hpp` and `projects/companion/web/index.html`):
  - Switch → phone types: `hello{online,state}`, `state{playing{name,tid?,since}|null,battery,charging,todayMinutes}`, `games{games[{tid,name}]}`, `homebrew{list[{name,path}]}`, `pic{kind photo|avatar|friend,key,part,parts,data,game?,video?}`, `profile{name,code,minutes,games,top[{tid,name,minutes,last}]}`, `friends{friends[{id,name,status,last,fav}]}`, `achievements{watching,hours,played,earned[{game,name,about,tier,when}],left[{name,about,tier}]}`, `settings{values{}}`, `music{on,playing?,title?,artist?,volume?,id?}`, `sys{brightness}`, `toast{text}`, `alert{text}`; unknown types ignored.
  - Binary: byte0 `1` keyframe / `0` not, then one H.264 Annex-B access unit.
  - Phone → Switch: `games`, `launch{tid}`, `album{after}`/`album{before}`, `profile`, `friends{have[]}`, `achievements`, `settings`, `set{key,value}`, `pad{b,x,y,rx,ry}`, `screen` (every 4000 ms while watching), `screen_off`, `type{text}`, `key{k}` (40 Enter, 42 Delete), `music{a: toggle|next|prev|volume, v?}`, `sys{brightness?}`, `power{p: 1 sleep|2 off|3 restart}`, `find`, `homebrew`, `nro{path}`.
  - Pad bits: A0 B1 X2 Y3 L6 R7 ZL8 ZR9 Plus10 Minus11 Left12 Up13 Right14 Down15 Home18 Capture19; sticks in −1..1, y up = positive, rounded to 2 decimals; resend the whole pad every 2500 ms while anything is held.
  - Settings knobs (`kKnobs`): ints style 0..3, layout 0..1, accent 0..6, glass 0..2, launchStyle 0..5, haze 0..80, musicVolume 0..100, soundVolume 0..100; booleans motion, bgMotion, clock24, showFree, showTemp, music, shuffle, sounds, notificationCards.
  - `/ws` answers: `101`+`hello` = found; `403` = Switch with another key; `503` = two phones already connected.
- Connection: reconnect backoff 1000 ms doubling to 15000 ms; close if no message for 60000 ms; paused when the app is in the background.
- Screen stream 1280x720 at 30 fps; if the decoder is > 8 frames behind, drop until the next keyframe.
- Look: dark; night `#070b1d`, panel `#10162f`, panel-2 `#161e3d`, teal accent `#5cc8ff`; font Lexend variable TTF (`https://raw.githubusercontent.com/google/fonts/main/ofl/lexend/Lexend%5Bwght%5D.ttf`, 175,756 bytes, OFL) bundled as `res/font/lexend.ttf` with its `OFL.txt` as `res/raw/lexend_license.txt` (fetched with curl at implementation time; the URL is a build-time source, not referenced from `src/main` code).
- Signing: release signing only from secrets `ANDROID_KEYSTORE_B64`, `ANDROID_KEYSTORE_PASSWORD`, `ANDROID_KEY_ALIAS`, `ANDROID_KEY_PASSWORD`; the job fails without them. Never commit a keystore.
- Release asset `CardsNX-companion.apk` on release `latest` of `reixa-forge/homenx`: create the release only if missing, otherwise only `gh release upload --clobber` that one asset.
- Verification for every task = the `android.yml` run for your pushed commit is green (`gh run list -R reixa-forge/homenx -w android.yml`, `gh run watch <id> --exit-status`). Push with `git -c push.negotiate=true push origin master`.
- Commits: author `reixa-forge <reixa-forge@users.noreply.github.com>`; end messages with `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>` and `Claude-Session: https://claude.ai/code/session_01JBKsaRxS5cuYvWHrwkQuBx`.

## Review Focus

1. The Switch's IP changes overnight (DHCP): the app finds it on the /24 without a re-scan → Task 3 test `discovery_finds_moved_switch`.
2. A malformed or unknown message (new type, missing field, broken base64 part) never crashes or disconnects → Task 2 test `unknown_and_malformed_messages_are_ignored`.
3. Phone switches Wi-Fi off/on or app goes background and back: exactly one connection afterwards, no duplicate sockets → Task 4 test `pause_resume_keeps_one_socket`.
4. Two phones already connected (503) or Switch re-paired (403): the user sees a clear message, the app doesn't hammer the Switch → Task 4 test `busy_and_wrong_key_stop_retrying_fast`.
5. Leaving the Watch screen mid-stream releases the decoder and sends `screen_off` → Task 9 test `leaving_watch_sends_screen_off_and_releases`.

---

### Task 1: Project skeleton, CI, signing, release

**Files:**
- Create: `projects/companion/android/settings.gradle.kts`, `build.gradle.kts`, `gradle.properties`, `gradle/libs.versions.toml`, `app/build.gradle.kts`, `app/proguard-rules.pro`, `app/src/main/AndroidManifest.xml`, `app/src/main/java/dev/reixaforge/cardsnx/{CardsNxApp.kt,MainActivity.kt}`, `app/src/main/res/` (adaptive launcher icon from `projects/companion/web/cards-512.png` + `cards-192.png`, `values/strings.xml`, `values/themes.xml`, `xml/network_security_config.xml` allowing cleartext), `app/src/test/java/dev/reixaforge/cardsnx/SmokeTest.kt`
- Create: `.github/workflows/android.yml`, `tools/check_android_app.py`
- Modify: `.gitignore` (Android build outputs under `projects/companion/android/`)

**Interfaces:**
- Produces: buildable `app` module with all Global-Constraints dependencies declared in the catalog; `MainActivity` showing a Compose placeholder "CardsNX"; `tools/check_android_app.py <android dir> <deps.txt>` — exit 1 on a forbidden dependency group (from `gradle :app:dependencies --configuration releaseRuntimeClasspath` output) or on any `https?://`/`wss?://` literal in `app/src/main` other than the two Switch templates, or any `WebView` reference.

- [ ] **Step 1:** `SmokeTest.appIdIsCardsNx` asserts `BuildConfig.APPLICATION_ID == "dev.reixaforge.cardsnx"`.
- [ ] **Step 2:** workflow `android.yml`: on `push` (paths `projects/companion/android/**`, `.github/workflows/android.yml`, `tools/check_android_app.py`) and `workflow_dispatch`; ubuntu-latest; setup-java 17 (temurin); setup-gradle 8.11.1; in `projects/companion/android`: `gradle :app:testDebugUnitTest :app:lintRelease :app:assembleRelease`; dependency dump + `python3 tools/check_android_app.py`; decode `ANDROID_KEYSTORE_B64` to `$RUNNER_TEMP/release.jks` and pass signing via env → `signingConfigs.release` reads `System.getenv`; fail if secrets missing; on master: create `latest` if missing, upload `app/build/outputs/apk/release/app-release.apk` as `CardsNX-companion.apk` with `--clobber`; also upload it as a workflow artifact.
- [ ] **Step 3:** Push; expected first-run failures are fixed in follow-up commits until the run is green and the release asset exists (`gh release view latest -R reixa-forge/homenx --json assets -q '.assets[].name'` lists `CardsNX-companion.apk`).
- [ ] **Step 4:** Verify `python3 tools/check_android_app.py` fails on a scratch copy with an added `com.google.firebase` line and a `WebView` import (run locally against a temp dir, not committed).
- [ ] **Step 5:** Commit(s) — "android: CardsNX app skeleton and CI".

### Task 2: Protocol model

**Files:**
- Create: `app/src/main/java/dev/reixaforge/cardsnx/protocol/{Messages.kt,Commands.kt,Codec.kt,PicAssembler.kt,Pad.kt}`
- Test: `app/src/test/java/dev/reixaforge/cardsnx/protocol/{CodecTest.kt,PicAssemblerTest.kt,PadTest.kt}`, fixtures `app/src/test/resources/fixtures/*.json` (one per Switch message type, written from the daemon's JSON builders in `companion.hpp`)

**Interfaces:**
- Produces:
  - `sealed interface SwitchMessage` with data classes `Hello(online: Boolean, state: SwitchState?)`, `SwitchState(playing: Playing?, battery: Int, charging: Boolean, todayMinutes: Int)`, `Playing(name: String, tid: String?, since: Long)`, `Games(games: List<Game>)`, `Game(tid: String, name: String)`, `Homebrew(list: List<HomebrewApp>)`, `HomebrewApp(name: String, path: String)`, `PicPart(kind: String, key: String, part: Int, parts: Int, data: String, game: String?, video: Boolean)`, `Profile(name, code, minutes: Long, games: Int, top: List<PlayedGame>)`, `PlayedGame(tid, name, minutes: Long, last: Long)`, `Friends(friends: List<Friend>)`, `Friend(id, name, status: Int, last: Long, fav: Boolean)`, `Achievements(watching: Boolean, hours: Long, played: Int, earned: List<Earned>, left: List<Left>)`, `Earned(game, name, about, tier: Int, `when`: Long)`, `Left(name, about, tier: Int)`, `Settings(values: Map<String, JsonPrimitive>)`, `Music(on: Boolean, playing: Boolean, title: String, artist: String, volume: Int, id: String)`, `Sys(brightness: Int)`, `Toast(text)`, `Alert(text)`, `object Unknown`.
  - `object Codec { fun decode(text: String): SwitchMessage; fun encode(cmd: Command): String }` — `decode` never throws (malformed → `Unknown`).
  - `sealed interface Command` covering every phone → Switch command in Global Constraints (e.g. `Launch(tid)`, `AlbumAfter(key)`, `AlbumBefore(key)`, `FriendsCmd(have: List<String>)`, `Set(key, value: JsonPrimitive)`, `PadCmd(b: Long, x: Float, y: Float, rx: Float, ry: Float)`, `Type(text)`, `Key(k: Int)`, `MusicCmd(a: String, v: Int?)`, `SysCmd(brightness: Int?)`, `Power(p: Int)`, `Nro(path)`, plus objects `GamesCmd, ProfileCmd, AchievementsCmd, SettingsCmd, Screen, ScreenOff, Find, HomebrewCmd`).
  - `class PicAssembler { fun add(p: PicPart): Pic? }`, `data class Pic(kind, key, jpeg: ByteArray, game: String?, video: Boolean)`; restarts an entry when `parts` changes; duplicate parts ignored; bad base64 → entry dropped, no throw; keeps at most 16 incomplete entries (oldest evicted).
  - `enum class PadButton(val bit: Int)` with the bits from Global Constraints; `fun padBits(held: Set<PadButton>): Long`; `fun stickValue(v: Float): Float` (clamp −1..1, round to 2 decimals).
- [ ] **Step 1: Tests:** `decode_every_fixture` (each fixture decodes to its class with exact field values), `encode_commands` (exact JSON strings, e.g. `encode(PadCmd(1 shl 0 or 1 shl 13, 0.5f, -1f, 0f, 0f))` == `{"cmd":"pad","b":8193,"x":0.5,"y":-1.0,"rx":0.0,"ry":0.0}` — field order and number format as kotlinx emits; assert by parsing JSON, not string compare, except `{"cmd":"games"}`), `unknown_and_malformed_messages_are_ignored` (`{"type":"zzz"}`, `not json`, `{"type":"state"}` missing fields, `[]` → `Unknown`; `Games` with one bad entry keeps the good ones), `pic_reassembles_out_of_order`, `pic_duplicate_and_bad_base64`, `pad_bits_match_page` (A→1, Up→8192, Home→262144, Capture→524288), `stick_rounding_and_clamp`.
- [ ] **Step 2:** Push; CI red on missing classes.
- [ ] **Step 3:** Implement with kotlinx-serialization (`Json { ignoreUnknownKeys = true; isLenient = true; explicitNulls = false }`), decoding by `type` field.
- [ ] **Step 4:** Push; CI green.
- [ ] **Step 5:** Commit — "android: protocol model".

### Task 3: Pairing and discovery

**Files:**
- Create: `app/src/main/java/dev/reixaforge/cardsnx/pairing/{PairingLink.kt,PairedSwitch.kt,PairingStore.kt,Discovery.kt}`
- Test: `app/src/test/java/dev/reixaforge/cardsnx/pairing/{PairingLinkTest.kt,DiscoveryTest.kt}`

**Interfaces:**
- Produces:
  - `data class PairedSwitch(val key: String, val ip: String?)`; `object PairingLink { fun parse(input: String): PairedSwitch? }` — accepts `http://<ip>:8765/#k=<32 hex>` (any case, whitespace trimmed; key lower-cased), `…?k=` variants, and a bare 32-hex key (ip null); rejects anything else.
  - `class PairingStore(dataStore: DataStore<Preferences>) { val paired: Flow<PairedSwitch?>; suspend fun save(s: PairedSwitch); suspend fun forget() }`.
  - `enum class ProbeResult { Found, WrongKey, Busy, Nothing }`; `fun interface Prober { suspend fun probe(ip: String, key: String): ProbeResult }`.
  - `class Discovery(private val prober: Prober, private val parallelism: Int = 32) { suspend fun find(key: String, lastIp: String?, phoneIp: String, prefixLength: Int): DiscoveryResult }` with `sealed interface DiscoveryResult { data class Found(val ip: String); data class Busy(val ip: String); data class WrongKey(val ip: String); object NotFound }`. Order: `lastIp` first, then the rest of the subnet (only /24 or smaller; larger prefixes are clamped to the phone's /24) excluding network/broadcast and the phone's own IP. First `Found` wins and cancels the rest; if none, `Busy` beats `WrongKey` beats `NotFound`. Each host probed once.
- [ ] **Step 1: Tests:** `parses_qr_link`, `parses_bare_key`, `rejects_garbage` (`http://1.2.3.4:8765/#k=xyz`, 31-hex, empty), `discovery_tries_last_ip_first` (fake prober records order), `discovery_finds_moved_switch` (last IP 192.168.1.20 → Nothing; 192.168.1.37 → Found; result Found("192.168.1.37"), and the phone's own IP never probed), `discovery_busy_and_wrong_key` (only 503 host → Busy; only 403 → WrongKey), `discovery_probes_each_host_once`.
- [ ] **Step 2–4:** red push, implement, green push.
- [ ] **Step 5:** Commit — "android: pairing link, store and discovery".

### Task 4: Switch connection

**Files:**
- Create: `app/src/main/java/dev/reixaforge/cardsnx/connection/{SwitchConnection.kt,OkHttpProber.kt,Clock.kt}`
- Test: `app/src/test/java/dev/reixaforge/cardsnx/connection/{SwitchConnectionTest.kt,OkHttpProberTest.kt}` (OkHttp `MockWebServer` WebSocket; virtual time via `kotlinx-coroutines-test`)

**Interfaces:**
- Consumes: `Codec`, `Command`, `SwitchMessage` (Task 2); `PairedSwitch`, `Prober`, `ProbeResult`, `Discovery` (Task 3).
- Produces:
  - `sealed interface LinkState { object NotPaired; object Connecting; data class Online(val ip: String); object Busy; object WrongKey; object Offline }`.
  - `class SwitchConnection(client: OkHttpClient, scope: CoroutineScope, discovery: Discovery, network: NetworkInfo, onIpChanged: suspend (String) -> Unit, clock: Clock = SystemClock)` with `val state: StateFlow<LinkState>`, `val messages: SharedFlow<SwitchMessage>`, `val frames: SharedFlow<ByteArray>` (binary, extraBufferCapacity 16, DROP_OLDEST), `fun start(paired: PairedSwitch)`, `fun pause()`, `fun resume()`, `fun stop()`, `fun send(cmd: Command): Boolean` (false when not Online).
  - `interface NetworkInfo { fun phoneIpv4(): Pair<String, Int>? }` (IP, prefix) — Android impl via `ConnectivityManager.getLinkProperties` in Task 6.
  - `class OkHttpProber(client: OkHttpClient) : Prober` — opens `ws://ip:8765/ws?key=`, 1500 ms connect timeout; on `hello` closes with 1000 → Found; HTTP 403 → WrongKey; 503 → Busy; anything else → Nothing.
  - Behaviour: Online after `hello`; 60000 ms without any message → close and reconnect; backoff 1000 → 2000 → … → 15000 ms; after a failed connect to the known IP run `Discovery`; `Busy`/`WrongKey` states retry no faster than every 15000 ms; `pause()` closes the socket and stops retries, `resume()` connects once.
- [ ] **Step 1: Tests:** `connects_and_goes_online_on_hello`, `decodes_text_and_forwards_binary`, `send_encodes_commands`, `watchdog_reconnects_after_60s_silence`, `backoff_doubles_to_15s`, `pause_resume_keeps_one_socket` (pause, resume ×3 → server saw exactly one open socket at the end), `busy_and_wrong_key_stop_retrying_fast` (503 server: ≤ 2 attempts in 20 s virtual), `moved_switch_uses_discovery_and_reports_new_ip`, `prober_results` (101+hello / 403 / 503 / refused).
- [ ] **Step 2–4:** red push, implement, green push.
- [ ] **Step 5:** Commit — "android: Switch connection".

### Task 5: Data layer and cache

**Files:**
- Create: `app/src/main/java/dev/reixaforge/cardsnx/data/{SwitchRepository.kt,DiskCache.kt,AlbumStore.kt,IconLoader.kt}`
- Test: `app/src/test/java/dev/reixaforge/cardsnx/data/{SwitchRepositoryTest.kt,AlbumStoreTest.kt}`

**Interfaces:**
- Consumes: `SwitchConnection`, `SwitchMessage`, `Command`, `PicAssembler` (Tasks 2–4).
- Produces:
  - `class SwitchRepository(connection, cache: DiskCache, album: AlbumStore, scope)` exposing `StateFlow`s: `state: StateFlow<SwitchState?>`, `games: StateFlow<List<Game>>` (sorted by name, case-insensitive), `homebrew`, `profile: StateFlow<Profile?>`, `friends`, `achievements: StateFlow<Achievements?>`, `settings: StateFlow<Map<String, JsonPrimitive>>`, `music: StateFlow<Music?>`, `brightness: StateFlow<Int?>`, `avatars: StateFlow<Map<String, File>>` (`"me"` and friend ids), `notices: SharedFlow<String>` (toast/alert text); on each `Online` it sends `games`, `homebrew`, `album{after: newest key or ""}`; `refresh(tab: Tab)` sends what the page's `ask(tab)` sends (`enum class Tab { Home, Album, Remote, Me, Awards, Settings }`).
  - `class DiskCache(dir: File)` — JSON snapshots of games/homebrew/profile/friends/achievements/settings, written off the main thread, loaded at startup so flows start non-empty.
  - `class AlbumStore(dir: File) { val photos: StateFlow<List<Photo>>; fun add(pic: Pic) }`, `data class Photo(key: String, file: File, game: String, video: Boolean)`, newest first by key; files `album/<key>.jpg`.
  - `fun iconUrl(ip: String, key: String, tid: String): String` = the `/icon/` template; `IconLoader` = Coil `ImageLoader` with OkHttp, 50 MB disk cache, memory cache, key `tid` (not URL, so IP changes don't refetch).
- [ ] **Step 1: Tests:** `cache_restores_after_restart`, `online_requests_initial_data`, `refresh_me_sends_profile_and_friends_with_have`, `photos_newest_first_and_deduped`, `toast_and_alert_become_notices`, `icon_url_template`.
- [ ] **Step 2–4:** red push, implement, green push.
- [ ] **Step 5:** Commit — "android: repository and caches".

### Task 6: Theme, app shell, Pairing and Home

**Files:**
- Create: `app/src/main/java/dev/reixaforge/cardsnx/ui/{theme/Theme.kt,theme/Type.kt,AppNav.kt,AppViewModel.kt,pairing/PairingScreen.kt,pairing/QrScanner.kt,home/HomeScreen.kt,home/GameSheet.kt,components/*.kt}`, `app/src/main/java/dev/reixaforge/cardsnx/AndroidNetworkInfo.kt`, `app/src/main/res/font/lexend.ttf`
- Modify: `MainActivity.kt`, `CardsNxApp.kt` (manual DI: one `OkHttpClient`, `SwitchConnection`, `SwitchRepository`)
- Test: `app/src/test/java/dev/reixaforge/cardsnx/ui/{PairingScreenTest.kt,HomeScreenTest.kt}` (Robolectric + compose ui-test)

**Interfaces:**
- Consumes: Tasks 2–5.
- Produces: `CardsTheme { }` (colors from Global Constraints, Lexend typography); bottom navigation Home / Album / Remote / Me / Awards / Settings (Material icons); `AppViewModel` owning lifecycle → `connection.pause()/resume()` (ProcessLifecycleOwner); status pill (`Connecting…`, `Switch online`, `Two phones are already connected`, `This Switch was paired again — scan its QR code`, `Can't find your Switch on this Wi-Fi`).
- Font: as Global Constraints (download both files with curl; commit them).
- [ ] **Step 1: Tests:** `pairing_paste_link_saves_switch`, `pairing_rejects_bad_input_with_message`, `home_shows_cached_games_without_network`, `home_status_pill_texts` (each `LinkState` → its text), `game_sheet_launch_sends_launch`.
- [ ] **Step 2–4:** red push, implement (Pairing: Scan button asks CAMERA permission, CameraX `ImageAnalysis` + ZXing `QRCodeReader` on a background executor, first valid `PairingLink` wins; paste field; Home: playing card with icon, battery/charging, played today, games grid (adaptive, icons via `IconLoader`, shared-element to `GameSheet` with Launch), homebrew list with search and Open confirm), green push.
- [ ] **Step 5:** Commit — "android: theme, shell, pairing and home".

### Task 7: Album, Me, Awards

**Files:**
- Create: `app/src/main/java/dev/reixaforge/cardsnx/ui/{album/AlbumScreen.kt,album/PhotoViewer.kt,album/SavePhoto.kt,me/MeScreen.kt,awards/AwardsScreen.kt}`
- Test: `app/src/test/java/dev/reixaforge/cardsnx/ui/{AlbumScreenTest.kt,MeScreenTest.kt,AwardsScreenTest.kt}`

**Interfaces:**
- Consumes: `SwitchRepository`, `AlbumStore`, `Photo` (Task 5).
- Produces: Album grid (newest first, video badge, "Load older" sends `album{before: oldest key}`), viewer (pinch zoom, swipe), Save → MediaStore `Pictures/CardsNX/<key>.jpg` (API 29+; API 26–28 asks WRITE_EXTERNAL_STORAGE `maxSdkVersion=28`), Share via `FileProvider`. Me: avatar, name, friend code formatted `SW-xxxx-xxxx-xxxx` exactly as the page's `friendCode()`, total hours, most played list with icons, friends (favourites first, then online, then name). Awards: earned grouped by game with tier and date, then "Still to get".
- [ ] **Step 1: Tests:** `album_load_older_sends_before_oldest`, `save_writes_to_mediastore` (Robolectric shadow), `friend_code_format_matches_page`, `friends_sorted_favourites_online_name`, `awards_grouped_by_game`.
- [ ] **Step 2–4:** red, implement, green.
- [ ] **Step 5:** Commit — "android: album, me, awards".

### Task 8: Remote and Settings

**Files:**
- Create: `app/src/main/java/dev/reixaforge/cardsnx/ui/{remote/RemoteScreen.kt,remote/PadController.kt,remote/Stick.kt,settings/SettingsScreen.kt}`
- Test: `app/src/test/java/dev/reixaforge/cardsnx/ui/{PadControllerTest.kt,SettingsScreenTest.kt}`

**Interfaces:**
- Consumes: `PadButton`, `padBits`, `stickValue`, `Command` (Task 2); `SwitchRepository` (Task 5).
- Produces: `class PadController(send: (Command) -> Boolean, scope: CoroutineScope, clock: Clock)` with `press(b)`, `release(b)`, `stick(left: Boolean, x: Float, y: Float)`, `releaseAll()`; sends a `PadCmd` on every change (stick moves throttled to one per 70 ms), resends every 2500 ms while anything is held or a stick is off-centre, `releaseAll()` on screen exit. Remote screen: D-pad, ABXY, L/R/ZL/ZR, +/−, Home, Capture, two sticks (haptic tick on press), typing field + Send (`type`), Enter (40) / Delete (42), music card (title/artist, prev/toggle/next, volume slider → `music{a:"volume",v}`), brightness slider (`sys{brightness}`), Find controllers, Sleep/Off/Restart with confirm dialogs; polls `music` every 4000 ms while the screen is visible. Settings: one row per `kKnobs` key (slider with the int range, switch for booleans) → `set{key,value}`; app section: Forget this Switch, Pair another Switch, licences (Lexend OFL, jsQR not used, ZXing Apache-2.0, OkHttp/Coil Apache-2.0).
- [ ] **Step 1: Tests:** `press_release_sends_bits`, `held_button_resent_every_2500ms`, `stick_throttled_to_70ms`, `release_all_on_exit`, `settings_slider_sends_clamped_int`, `settings_switch_sends_bool`.
- [ ] **Step 2–4:** red, implement, green.
- [ ] **Step 5:** Commit — "android: remote and settings".

### Task 9: Watch screen

**Files:**
- Create: `app/src/main/java/dev/reixaforge/cardsnx/ui/watch/{WatchScreen.kt,H264Player.kt,FrameGate.kt}`
- Test: `app/src/test/java/dev/reixaforge/cardsnx/ui/watch/{FrameGateTest.kt,WatchLifecycleTest.kt}`

**Interfaces:**
- Consumes: `SwitchConnection.frames`, `Command.Screen/ScreenOff` (Tasks 2, 4).
- Produces: `class FrameGate(maxBehind: Int = 8) { fun accept(frame: ByteArray, queued: Int): ByteArray? }` — returns the Annex-B payload (byte0 stripped) or null; nothing until the first keyframe; when `queued > maxBehind` drops until the next keyframe. `class H264Player(surface: Surface)` — `MediaCodec` `video/avc` 1280x720, low-latency flag where supported (`KEY_LOW_LATENCY` API 30+), feed with timestamps from arrival time, render immediately, `release()`. `WatchScreen`: full-screen landscape (`requestedOrientation`), immersive, `SurfaceView`; on enter sends `screen` and repeats every 4000 ms; on exit sends `screen_off` and releases the player; shows "Waiting for the game's picture…" until the first frame renders.
- [ ] **Step 1: Tests:** `gate_waits_for_keyframe`, `gate_drops_to_next_keyframe_when_behind`, `leaving_watch_sends_screen_off_and_releases` (fake player + fake connection), `screen_repeats_every_4s`.
- [ ] **Step 2–4:** red, implement, green.
- [ ] **Step 5:** Commit — "android: watch the screen".
