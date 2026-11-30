#include <bit>
#define TESLA_INIT_IMPL
#include <tesla.hpp>
#include <switube/ipc_protocol.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace {
using Item = tsl::elm::ListItem;
Service service{};

Result enableMusicAtBoot() {
    FsFileSystem sd{};
    Result rc = fsOpenSdCardFileSystem(&sd);
    if (R_FAILED(rc)) return rc;

    constexpr const char *flags = "/atmosphere/contents/4200000000484D59/flags";
    constexpr const char *bootFlag = "/atmosphere/contents/4200000000484D59/flags/boot2.flag";
    constexpr const char *parkedFlag = "/atmosphere/contents/4200000000484D59/flags/boot2.homenx-disabled";
    FsDirEntryType type{};
    rc = fsFsGetEntryType(&sd, flags, &type);
    if (R_FAILED(rc)) rc = fsFsCreateDirectory(&sd, flags);
    else if (type != FsDirEntryType_Dir) rc = MAKERESULT(Module_Libnx, LibnxError_BadInput);
    if (R_SUCCEEDED(rc)) {
        Result flagRc = fsFsGetEntryType(&sd, bootFlag, &type);
        if (R_SUCCEEDED(flagRc)) rc = 0;
        else {
            Result parkedRc = fsFsGetEntryType(&sd, parkedFlag, &type);
            if (R_SUCCEEDED(parkedRc)) rc = fsFsRenameFile(&sd, parkedFlag, bootFlag);
            else rc = fsFsCreateFile(&sd, bootFlag, 0, 0);
        }
    }
    if (R_SUCCEEDED(rc)) rc = fsFsCommit(&sd);
    fsFsClose(&sd);
    return rc;
}

bool browse(u32 command, const std::string &query = {}, u64 generation = 0, u32 index = 0) {
    if (!serviceIsActive(&service))
        return false;
    SwitubeIpcBrowseRequest request{};
    request.generation = generation;
    request.index = index;
    std::snprintf(request.query, sizeof(request.query), "%s", query.c_str());
    return R_SUCCEEDED(serviceDispatchIn(&service, command, request));
}

void showError(std::string &message, const char *action, Result rc) {
    char text[96];
    std::snprintf(text, sizeof(text), "%s (0x%X)", action, rc);
    message = text;
}

class Results : public tsl::Gui {
    std::string query, message;
    tsl::elm::List *list{};
    u64 previous = 0, lastPoll = 0;
    bool waiting = false;
    bool downloads = false;
    bool playlists = false;
    bool queue = false;
    std::string pageTitle;
    std::string requestedTitle;
    std::vector<Item *> queueRows;

  public:
    explicit Results(std::string text, bool local = false, bool saved = false, bool queued = false)
        : query(std::move(text)), downloads(local), playlists(saved), queue(queued) {}
    tsl::elm::Element *createUI() override {
        auto *frame = new tsl::elm::HeaderOverlayFrame(115);
        frame->setHeader(new tsl::elm::CustomDrawer([this](auto *r, int x, int y, int w, int) {
            r->drawString(!pageTitle.empty() ? pageTitle.c_str() : playlists ? "Playlists" : downloads ? "Downloads" : query.empty() ? "Discover" : query.c_str(), false, x + 24, y + 50, 29, 0xFFFF,
                          w - 48);
            r->drawString(message.c_str(), false, x + 24, y + 86, 17, 0xFFCA, w - 48);
        }));
        list = new tsl::elm::List();
        frame->setContent(list);
        SwitubeIpcBrowseHeader page{};
        if (serviceIsActive(&service) &&
            R_SUCCEEDED(serviceDispatchOut(&service, SwitubeIpcCommand_GetBrowseHeader, page))) {
            previous = page.generation;
            if (queue) {
                SwitubeIpcStatus status{};
                waiting = false;
                message = R_SUCCEEDED(serviceDispatchOut(&service, SwitubeIpcCommand_GetStatus, status)) && status.queue_count
                    ? "A Play    X Remove from queue" : "Queue is empty";
                for (u32 i = 0; i < std::min(status.queue_count, 256u); ++i) {
                    SwitubeIpcBrowseItem entry{};
                    if (R_FAILED(serviceDispatchInOut(&service, SwitubeIpcCommand_GetQueueItem, i, entry)) ||
                        entry.generation != status.reserved0) break;
                    auto *row = new Item(entry.name, entry.subtitle);
                    row->setValue("X Remove");
                    queueRows.push_back(row);
                    row->setClickListener([i, generation=status.reserved0](u64 keys) {
                        if (!(keys & HidNpadButton_A)) return false;
                        SwitubeIpcBrowseRequest request{};
                        request.generation = generation;
                        request.index = i;
                        serviceDispatchIn(&service, SwitubeIpcCommand_PlayQueueItem, request);
                        return true;
                    });
                    list->addItem(row);
                }
            } else {
                waiting = browse(playlists ? SwitubeIpcCommand_ListPlaylists : downloads ? SwitubeIpcCommand_BrowseLibrary : query.empty() ? SwitubeIpcCommand_BrowseHome : SwitubeIpcCommand_BrowseSearch, query);
            }
        }
        message = waiting ? "Finding songs…" : "Music service unavailable. Go back to reconnect.";
        return frame;
    }
    bool handleInput(u64 keys, u64, const HidTouchState &, HidAnalogStickState,
                     HidAnalogStickState) override {
        if (!queue || !(keys & HidNpadButton_X)) return false;
        auto *focused = getFocusedElement();
        auto found = std::find(queueRows.begin(), queueRows.end(), focused);
        if (found == queueRows.end()) return false;
        const u32 index = static_cast<u32>(found - queueRows.begin());
        Result rc = serviceDispatchIn(&service, SwitubeIpcCommand_RemoveQueueItem, index);
        if (R_FAILED(rc)) showError(message, "Remove queue item failed", rc);
        else message = "Song removed. Reopen Queue to refresh the list.";
        return true;
    }
    void update() override {
        auto now = armGetSystemTick();
        if ((!waiting && requestedTitle.empty()) || armTicksToNs(now - lastPoll) < 250000000)
            return;
        lastPoll = now;
        SwitubeIpcBrowseHeader page{};
        Result rc = serviceDispatchOut(&service, SwitubeIpcCommand_GetBrowseHeader, page);
        if (R_FAILED(rc)) {
            waiting = false;
            showError(message, "Music service disconnected", rc);
            return;
        }
        if (!waiting) {
            SwitubeIpcStatus current{};
            if (page.state == SwitubeBrowseState_Error) {
                message = page.message;
                requestedTitle.clear();
            } else if (R_SUCCEEDED(serviceDispatchOut(&service, SwitubeIpcCommand_GetStatus, current)) &&
                       current.playback_state == SwitubePlaybackState_Playing &&
                       requestedTitle.compare(0, std::strlen(current.title), current.title) == 0 &&
                       current.title[0]) {
                message = "Playing: " + requestedTitle;
                requestedTitle.clear();
            }
            return;
        }
        if (page.generation == previous || page.state == SwitubeBrowseState_Loading)
            return;
        waiting = false;
        if (page.state == SwitubeBrowseState_Error) {
            message = page.message;
            return;
        }
        if (playlists) pageTitle = page.title;
        message = playlists && pageTitle == "Playlists" ? (page.item_count ? "Select a playlist" : "No saved queues. Save one in CardsNX.") : "Select a song to play";
        for (u32 i = 0; i < std::min(page.item_count, 32u); ++i) {
            SwitubeIpcBrowseItem item{};
            rc = serviceDispatchInOut(&service, SwitubeIpcCommand_GetBrowseItem, i, item);
            if (R_FAILED(rc) || item.generation != page.generation)
                break;
            auto *row = new Item(item.name, item.subtitle);
            if (item.kind != SwitubeBrowseItemKind_Track) {
                row->setClickListener([this, gen=page.generation, i](u64 keys) {
                    if (!(keys & HidNpadButton_A)) return false;
                    if (browse(SwitubeIpcCommand_BrowseOpen, "", gen, i)) {
                        removeFocus();
                        list->clear();
                        previous = gen;
                        waiting = true;
                        requestedTitle.clear();
                    }
                    return true;
                });
                list->addItem(row);
                continue;
            }
            row->setClickListener([this, gen = page.generation, i, title = std::string(item.name)](u64 keys) {
                if (!(keys & HidNpadButton_A))
                    return false;
                requestedTitle = title;
                message = browse(SwitubeIpcCommand_BrowsePlay, "", gen, i) ? "Opening stream…"
                                                                           : "Play request failed";
                return true;
            });
            list->addItem(row);
        }
    }
};

constexpr int KeyColumns = 10;
const char *const keyLabels[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0",     "q",   "w",   "e", "r",
                                 "t", "y", "u", "i", "o", "p", "a", "s", "d", "f",     "g",   "h",   "j", "k",
                                 "l", "-", "z", "x", "c", "v", "b", "n", "m", "Space", "Del", "Find"};
class Keyboard : public tsl::elm::Element {
    std::string query;
    int selected = 0;
    void selectKey() {
        const std::string key = keyLabels[selected];
        if (key == "Find")
            submit();
        else if (key == "Del")
            erase();
        else if (query.size() < 100)
            query += key == "Space" ? " " : key;
    }

  public:
    void erase() {
        if (!query.empty())
            query.pop_back();
    }
    void submit() {
        if (!query.empty())
            tsl::changeTo<Results>(query);
    }
    bool input(u64 keys) {
        if (keys & HidNpadButton_Plus)
            submit();
        else if (keys & HidNpadButton_X)
            erase();
        else if (keys & HidNpadButton_A)
            selectKey();
        else if (keys & HidNpadButton_AnyRight)
            selected = selected / 10 * 10 + (selected + 1) % 10;
        else if (keys & HidNpadButton_AnyLeft)
            selected = selected / 10 * 10 + (selected + 9) % 10;
        else if (keys & HidNpadButton_AnyDown)
            selected = (selected + 10) % 40;
        else if (keys & HidNpadButton_AnyUp)
            selected = (selected + 30) % 40;
        else
            return false;
        return true;
    }
    void layout(u16, u16, u16, u16) override {}
    void draw(tsl::gfx::Renderer *r) override {
        int x = getX(), y = getY(), width = getWidth(), cell = width / KeyColumns;
        r->drawString(query.empty() ? "Artist or song" : query.c_str(), false, x, y + 32, 24, 0xFFFF, width);
        r->drawRect(x, y + 47, width, 2, 0xFFBA);
        for (int i = 0; i < 40; ++i) {
            int left = x + i % 10 * cell, top = y + 76 + i / 10 * 56;
            r->drawRect(left, top, cell - 3, 51, i == selected ? 0xF875 : 0xF333);
            r->drawString(keyLabels[i], false, left + 4, top + 31, i >= 37 ? 11 : 21, 0xFFFF, cell - 6);
        }
        r->drawString("X  Delete       +  Find songs", false, x, y + 350, 17, 0xFFCA, width);
    }
    bool onTouch(tsl::elm::TouchEvent event, s32 x, s32 y, s32, s32, s32, s32) override {
        if (event != tsl::elm::TouchEvent::Release)
            return false;
        int col = x - getX(), row = y - getY() - 76, cell = getWidth() / 10;
        if (col < 0 || col >= cell * 10 || row < 0 || row >= 224)
            return false;
        selected = row / 56 * 10 + col / cell;
        selectKey();
        return true;
    }
};
class Search : public tsl::Gui {
    Keyboard *keyboard{};
    tsl::elm::Element *createUI() override {
        auto *frame = new tsl::elm::OverlayFrame("Search", "YouTube Music");
        keyboard = new Keyboard();
        frame->setContent(keyboard);
        return frame;
    }
    bool handleInput(u64 keys, u64, const HidTouchState &, HidAnalogStickState,
                     HidAnalogStickState) override {
        return keyboard->input(keys);
    }
};

class Player : public tsl::Gui {
    SwitubeIpcStatus status{};
    std::string connection = "Connecting…";
    tsl::elm::TrackBar *volume{};
    Item *play{};
    Item *enableReboot{};
    Item *autoAdvanceItem{};
    int pendingVolume = -1;
    int pendingSeek = -1;
    tsl::elm::TrackBar *seek{};
    u64 lastPoll = 0, statusAt = 0; // (statusAt: when the status was read)
    bool checkedInstall = false;
    bool installed = false;
    u64 launchTick = 0;

    void checkInstall() {
        checkedInstall = true;
        FsFileSystem sd{};
        Result rc = fsOpenSdCardFileSystem(&sd);
        if (R_FAILED(rc)) { showError(connection, "Read SD card", rc); return; }
        FsDirEntryType type{};
        rc = fsFsGetEntryType(&sd, "/atmosphere/contents/4200000000484D59/exefs.nsp", &type);
        if (R_FAILED(rc) || type != FsDirEntryType_File) {
            showError(connection, "Check music exefs.nsp", rc);
        } else {
            installed = true;
            connection = "Music module is off. Select Enable & reboot to start YouTube Music.";
        }
        fsFsClose(&sd);
    }

    void startInstalledModule() {
        if (serviceIsActive(&service) || launchTick) return;
        installed = false;
        checkInstall();
        if (!installed) return;
        Result rc = pmdmntInitialize();
        if (R_SUCCEEDED(rc)) {
            u64 pid;
            rc = pmdmntGetProcessId(&pid, HOMENX_MUSIC_PROGRAM_ID);
            pmdmntExit();
            if (R_SUCCEEDED(rc)) {
                connection = "Process running; waiting for music IPC.";
                launchTick = armGetSystemTick();
                return;
            }
        }
        rc = enableMusicAtBoot();
        if (R_FAILED(rc)) showError(connection, "Enable music at boot", rc);
        else {
            connection = "Enabled for next boot. Rebooting…";
            rc = appletRequestToReboot();
            if (R_FAILED(rc)) showError(connection, "Request reboot", rc);
        }
    }

    void control(u32 command) {
        if (!serviceIsActive(&service))
            return;
        auto rc = serviceDispatch(&service, command);
        if (R_FAILED(rc))
            showError(connection, "Playback request failed", rc);
    }
    // The header: a turning record, the song, bars that move with it, and where it's at.
    static constexpr int kHeaderH = 236;
    static tsl::Color mix(tsl::Color a, tsl::Color b, int t, int n) { // a to b, t of n
        auto ch = [&](int from, int to) { return static_cast<u8>(from + (to - from) * t / n); };
        return tsl::Color(ch(a.r, b.r), ch(a.g, b.g), ch(a.b, b.b), ch(a.a, b.a));
    }
    static void pill(tsl::gfx::Renderer *r, int x, int y, int w, int h, tsl::Color c) { // round ends (solid colours)
        const int rad = h / 2;
        if (w < h) w = h;
        r->drawCircle(x + rad, y + rad, rad, true, c);
        r->drawCircle(x + w - rad - 1, y + rad, rad, true, c);
        r->drawRect(x + rad, y, w - 2 * rad, h, c);
    }
    void drawHeader(tsl::gfx::Renderer *r, int x, int y, int w) {
        const tsl::Color top(0x3, 0x1, 0x5, 0xF), bottom(0x1, 0x1, 0x2, 0xF), none(0, 0, 0, 0);
        const tsl::Color pink(0xF, 0x4, 0x8, 0xF), violet(0x8, 0x6, 0xF, 0xF), white(0xF, 0xF, 0xF, 0xF);
        const tsl::Color soft(0xB, 0xB, 0xD, 0xF), track(0x3, 0x3, 0x4, 0xF);
        for (int i = 0; i < kHeaderH; i += 4) r->drawRect(x, y + i, w, 4, mix(top, bottom, i, kHeaderH));
        const bool playing = status.playback_state == SwitubePlaybackState_Playing;
        u64 pos = status.position_ms; // (moves on between the service's answers, 4 a second)
        if (playing && statusAt) pos += armTicksToNs(armGetSystemTick() - statusAt) / 1000000ULL;
        if (status.duration_ms) pos = std::min<u64>(pos, status.duration_ms);
        const float t = static_cast<float>(armTicksToNs(armGetSystemTick()) / 1000000ULL) / 1000.f;

        // Where it's from, and whether it plays.
        r->drawString("YouTube Music", false, x + 24, y + 36, 16, soft);
        const char *state = !serviceIsActive(&service) ? "OFFLINE" : playing ? "PLAYING" : status.title[0] ? "PAUSED" : "READY";
        const int cw = static_cast<int>(r->drawString(state, false, 0, 0, 13, none).first) + 26;
        pill(r, x + w - 24 - cw, y + 17, cw, 26, playing ? pink : track);
        r->drawString(state, false, x + w - 24 - cw + 13, y + 35, 13, white);

        // The record: it turns while the song plays.
        const int cx = x + 84, cy = y + 116;
        r->drawCircle(cx, cy, 61, true, mix(top, pink, 3, 10));
        r->drawCircle(cx, cy, 55, true, tsl::Color(0x1, 0x1, 0x1, 0xF));
        for (int rad : {49, 43, 37, 31}) r->drawCircle(cx, cy, rad, false, tsl::Color(0x2, 0x2, 0x3, 0xF));
        const float spin = static_cast<float>(pos) / 1000.f * 3.5f; // (33 rpm, near enough)
        r->drawCircle(cx + static_cast<int>(std::cos(spin) * 42.f), cy + static_cast<int>(std::sin(spin) * 42.f), 3, true,
                      tsl::Color(0x6, 0x6, 0x7, 0xF));
        r->drawCircle(cx, cy, 20, true, pink);
        r->drawCircle(cx, cy, 13, true, violet);
        r->drawCircle(cx + static_cast<int>(std::cos(spin) * 8.f), cy + static_cast<int>(std::sin(spin) * 8.f), 2, true, white);
        r->drawCircle(cx, cy, 3, true, bottom);

        // The song, and little bars that move with it.
        const int tx = x + 160, tw = w - 160 - 24;
        r->drawString(status.title[0] ? status.title : "HomeNX Music", false, tx, y + 98, 22, white, tw);
        r->drawString(status.artist[0] ? status.artist : "Pick a song below", false, tx, y + 126, 16, soft, tw);
        for (int i = 0; i < 6; ++i) {
            const float k = playing ? 0.5f + 0.5f * std::sin(t * (5.f + i * 1.3f) + i * 1.7f) : 0.f;
            const int bh = 4 + static_cast<int>(k * 18.f);
            r->drawRect(tx + i * 8, y + 162 - bh, 5, bh, mix(violet, pink, i, 5));
        }

        // Where it's at.
        const int bx = x + 24, bw = w - 48, by = y + 184;
        pill(r, bx, by, bw, 6, track);
        const int filled = status.duration_ms ? static_cast<int>(pos * static_cast<u64>(bw) / status.duration_ms) : 0;
        if (filled > 6) pill(r, bx, by, filled, 6, pink);
        if (status.duration_ms) r->drawCircle(bx + filled, by + 3, 7, true, white);
        if (!connection.empty()) {
            r->drawString(connection.c_str(), false, bx, y + 220, 15, tsl::Color(0xF, 0xA, 0x6, 0xF), bw);
            return;
        }
        char at[16], all[16];
        std::snprintf(at, sizeof(at), "%u:%02u", static_cast<unsigned>(pos / 60000), static_cast<unsigned>(pos / 1000 % 60));
        std::snprintf(all, sizeof(all), "%u:%02u", static_cast<unsigned>(status.duration_ms / 60000),
                      static_cast<unsigned>(status.duration_ms / 1000 % 60));
        r->drawString(at, false, bx, y + 220, 15, soft);
        const int aw = static_cast<int>(r->drawString(all, false, 0, 0, 15, none).first);
        r->drawString(all, false, bx + bw - aw, y + 220, 15, soft);
    }

  public:
    tsl::elm::Element *createUI() override {
        auto *frame = new tsl::elm::HeaderOverlayFrame(kHeaderH);
        frame->setHeader(new tsl::elm::CustomDrawer(
            [this](auto *r, int x, int y, int w, int) { drawHeader(r, x, y, w); }));
        auto *list = new tsl::elm::List();
        auto row = [list](const char *title, auto action) {
            auto *item = new Item(title);
            item->setClickListener([action](u64 keys) {
                if (!(keys & HidNpadButton_A))
                    return false;
                action();
                return true;
            });
            list->addItem(item);
            return item;
        };
        enableReboot = row("Enable YouTube Music & reboot", [this] { startInstalledModule(); });
        enableReboot->setValue("A");
        play = row("Play / pause", [this] { control(SwitubeIpcCommand_PlayPause); });
        play->setValue("Y");
        list->addItem(new tsl::elm::CategoryHeader("L  Previous     R  Next     •     Music volume"));
        volume = new tsl::elm::TrackBar("♪");
        volume->setValueChangedListener([this](u8 value) { pendingVolume = value; });
        list->addItem(volume);
        seek = new tsl::elm::TrackBar("Seek");
        seek->setValueChangedListener([this](u8 value) { pendingSeek = value; });
        list->addItem(seek);
        autoAdvanceItem = row("Auto-play next song", [this] {
            if (!serviceIsActive(&service)) return;
            u32 value = (status.flags & SwitubeStatusFlag_AutoAdvance) ? 0u : 1u;
            Result rc = serviceDispatchIn(&service, SwitubeIpcCommand_SetAutoAdvance, value);
            if (R_FAILED(rc)) showError(connection, "Auto-play setting failed", rc);
        });
        autoAdvanceItem->setValue("Off");
        row("Queue", [] { tsl::changeTo<Results>(std::string{}, false, false, true); });
        row("Find a song", [] { tsl::changeTo<Search>(); });
        row("Playlists", [] { tsl::changeTo<Results>(std::string{}, false, true); });
        row("Downloads", [] { tsl::changeTo<Results>(std::string{}, true); });
        row("Discover songs", [] { tsl::changeTo<Results>(std::string{}); });
        frame->setContent(list);
        return frame;
    }
    bool handleInput(u64 keys, u64, const HidTouchState &, HidAnalogStickState,
                     HidAnalogStickState) override {
        if ((keys & HidNpadButton_X) && !serviceIsActive(&service)) startInstalledModule();
        else if (keys & HidNpadButton_L)
            control(SwitubeIpcCommand_Previous);
        else if (keys & HidNpadButton_R)
            control(SwitubeIpcCommand_Next);
        else if (keys & HidNpadButton_Y)
            control(SwitubeIpcCommand_PlayPause);
        else
            return false;
        return true;
    }
    void update() override {
        auto now = armGetSystemTick();
        if (armTicksToNs(now - lastPoll) < 250000000)
            return;
        lastPoll = now;
        if (!serviceIsActive(&service)) {
            auto name = smEncodeName(HOMENX_MUSIC_SERVICE);
            u8 registered = 0;
            Result rc = tipcDispatchInOut(smGetServiceSessionTipc(), 65100, name, registered);
            if (R_FAILED(rc)) {
                showError(connection, "Check music service", rc);
                return;
            }
            if (!registered) {
                if (!checkedInstall) checkInstall();
                if (launchTick && armTicksToNs(now-launchTick) > 8000000000ULL) {
                    launchTick = 0;
                    u64 pid;
                    Result probe = pmdmntInitialize();
                    if (R_SUCCEEDED(probe)) {
                        probe = pmdmntGetProcessId(&pid, HOMENX_MUSIC_PROGRAM_ID);
                        pmdmntExit();
                        connection = R_SUCCEEDED(probe) ? "Process running; music IPC unavailable."
                                                        : "Process exited before music IPC.";
                    } else showError(connection, "Query music process", probe);
                }
                return;
            }
            checkedInstall = false;
            launchTick = 0;
            rc = smGetService(&service, HOMENX_MUSIC_SERVICE);
            if (R_FAILED(rc)) {
                showError(connection, "Connect to music service", rc);
                return;
            }
        }
        if (pendingVolume >= 0) {
            u32 value = pendingVolume * 10;
            if (R_SUCCEEDED(serviceDispatchIn(&service, SwitubeIpcCommand_SetVolume, value)))
                pendingVolume = -1;
        }
        if (pendingSeek >= 0) {
            u32 value = status.duration_ms * static_cast<u32>(pendingSeek) / 100;
            if (R_SUCCEEDED(serviceDispatchIn(&service, SwitubeIpcCommand_Seek, value))) pendingSeek = -1;
        }
        Result rc = serviceDispatchOut(&service, SwitubeIpcCommand_GetStatus, status);
        if (R_FAILED(rc)) {
            serviceClose(&service);
            status = {};
            showError(connection, "Music service disconnected", rc);
            return;
        }
        statusAt = armGetSystemTick();
        connection.clear();
        if (pendingVolume < 0)
            volume->setProgress(std::min(status.volume_permille / 10, 100u));
        if (pendingSeek < 0) {
            const u32 progress = status.duration_ms ? std::min(100u, status.position_ms * 100u / status.duration_ms) : 0;
            seek->setProgress(progress);
        }
        autoAdvanceItem->setValue((status.flags & SwitubeStatusFlag_AutoAdvance) ? "On" : "Off");
        if (enableReboot) enableReboot->setText("YouTube Music is ready");
        play->setText(status.playback_state == SwitubePlaybackState_Playing ? "Pause" : "Play");
        SwitubeIpcBrowseHeader page{};
        if (R_SUCCEEDED(serviceDispatchOut(&service, SwitubeIpcCommand_GetBrowseHeader, page)) &&
            page.state == SwitubeBrowseState_Error)
            connection = page.message;
    }
};
class Overlay : public tsl::Overlay {
    void initServices() override { smInitialize(); }
    void exitServices() override {
        serviceClose(&service);
        smExit();
    }
    std::unique_ptr<tsl::Gui> loadInitialGui() override { return initially<Player>(); }
};
} // namespace
int main(int argc, char **argv) { return tsl::loop<Overlay>(argc, argv); }
