#pragma once
// The companion web app: this Switch's side, served on the home network. With CardsNX's Settings >
// Internet > Companion app on (config/CardsNX/companion.json: {"enabled":true,"key":"<32 hex>"}),
// the daemon listens on port 8765 (lan_server.hpp): a phone on the same Wi-Fi opens the page
// (sdmc:/switch/CardsNX/companion), the title icons (/icon/<tid>) and a WebSocket (/ws), each with
// ?key=. Up to 2 phones at once. Each gets a hello with the last state, then what's playing, the
// battery and today's play time, and each new screenshot. The web app asks for the rest
// ({"cmd":...}): games, launch (main.cpp hands it to the menu), album, profile, friends,
// achievements, settings and set (CardsNX takes config/CardsNX/companion_set.json). Pictures go as
// base64 parts ({"type":"pic"}). It uses the Discord status's network pieces (presence.hpp): the
// newlib heap (the server's buffers too) and the shared network start.
#include "achievements_watch.hpp"
#include "lan_server.hpp"
#include "presence.hpp"
#include "remote.hpp"
#include <switube/ipc_protocol.h>

#include <switchu/achievements.hpp>
#include <switchu/control_cache.hpp>

#include <filesystem>
#include <memory>

namespace switchu::daemon::companion {
namespace detail {
using namespace switchu::daemon::presence::detail;
using switchu::daemon::lan::LanServer;

inline constexpr uint16_t kPort = 8765;
inline constexpr const char* kPageDir = "sdmc:/switch/CardsNX/companion"; // (no trailing slash: the server adds it)
inline constexpr size_t kMaxPhones = 2;
inline constexpr const char* kPhoneSettings = "sdmc:/config/CardsNX/companion_set.json";
inline constexpr const char* kCardsSettings = "sdmc:/config/CardsNX/settings.json";
inline Thread g_thread;
inline std::atomic<bool> g_run{false};
inline bool g_started = false;
inline std::atomic<u64> g_launch{0};           // a game the phone asked for (main.cpp takes it to the menu)
inline std::atomic<bool> g_settingsNew{false}; // the phone changed settings (main.cpp tells the menu)
inline u64 g_screenUntil = 0;                  // the phone watches the screen until then (ms; it asks again every few seconds)

struct Cfg {
    bool enabled = false;
    std::string key;
};

inline Cfg readCfg() {
    Cfg c;
    try {
        std::ifstream f("sdmc:/config/CardsNX/companion.json");
        if (!f) return c;
        const auto j = nlohmann::json::parse(f, nullptr, false);
        if (!j.is_object()) return c;
        c.enabled = j.contains("enabled") && j["enabled"].is_boolean() && j["enabled"].get<bool>();
        if (j.contains("key") && j["key"].is_string()) c.key = j["key"].get<std::string>();
        bool hex = c.key.size() == 32;
        for (char ch : c.key) hex = hex && ((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'));
        if (!hex) c.enabled = false;
    } catch (...) {
        c.enabled = false;
    }
    return c;
}

inline u64 msNow() { return armTicksToNs(armGetSystemTick()) / 1'000'000ULL; }

// A buffer from newlib's heap, freed on every way out (the server can throw: bad_alloc).
struct NlFree {
    void operator()(void* p) const { nlFree(p); }
};
template <class T> using NlPtr = std::unique_ptr<T, NlFree>;

// What the phones sent and who came in, kept until the companion thread's loop answers them (a
// picture's sending pumps the server too: see roomToSend). The phones' ids: the newest few (one
// that's gone has nothing waiting). The last state sent (or kept, with no phone): each new phone's
// hello. Only the companion thread touches these.
inline std::vector<std::string> g_inbox;
inline std::vector<int> g_joined, g_phoneIds;
inline std::string g_lastState;

// The phones that just came in: each gets its hello before anything else, and is counted in
// roomToSend's wait from now on.
// What happened to the phones (who came, who left and why, errors): config/CardsNX/companion.log,
// kept small. For finding out why a phone keeps reconnecting.
inline void clog(const char* fmt, ...) {
    constexpr const char* kPath = "sdmc:/config/CardsNX/companion.log";
    FILE* f = std::fopen(kPath, "a");
    if (!f) return;
    std::fseek(f, 0, SEEK_END);
    if (std::ftell(f) > 64 * 1024) {
        std::fclose(f);
        f = std::fopen(kPath, "w");
        if (!f) return;
    }
    std::fprintf(f, "[%lld] ", static_cast<long long>(std::time(nullptr)));
    va_list args;
    va_start(args, fmt);
    std::vfprintf(f, fmt, args);
    va_end(args);
    std::fputc('\n', f);
    std::fclose(f);
}

inline void greetJoined(LanServer& gw) {
    for (const int id : g_joined) {
        clog("phone %d joined (%zu connected)", id, gw.phones());
        g_phoneIds.push_back(id);
        if (g_phoneIds.size() > 4) g_phoneIds.erase(g_phoneIds.begin());
        gw.sendTextTo(id, "{\"type\":\"hello\",\"online\":true,\"state\":"
                              + (g_lastState.empty() ? std::string("null") : g_lastState) + "}");
    }
    g_joined.clear();
}

// Text queued for a phone past 256 KB drops it, and a picture is many 96 KB parts: before each
// part, wait (pumping, so the page and icons are still served) until every phone has at most
// 64 KB still to take. After 5 s it goes anyway (a phone that stopped reading is dropped by the
// server). False when no phone is left or the companion is stopping.
inline bool roomToSend(LanServer& gw) {
    constexpr size_t kRoom = 64 * 1024;
    const u64 until = msNow() + 5000;
    while (gw.phones() && g_run.load()) {
        size_t most = 0;
        for (const int id : g_phoneIds) most = std::max(most, gw.pendingBytes(id));
        if (most <= kRoom || msNow() > until) return true;
        svcSleepThread(5'000'000ULL);
        gw.pump(g_inbox, g_joined);
        greetJoined(gw);
    }
    return false;
}

inline std::string hex16(u64 v) {
    char buf[17];
    std::snprintf(buf, sizeof(buf), "%016lX", static_cast<unsigned long>(v));
    return buf;
}

// The software on this Switch, by name: HomeNX's icon cache knows every title it has seen.
inline std::vector<std::pair<u64, std::string>> knownGames() {
    std::vector<std::pair<u64, std::string>> out;
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(switchu::control_cache::kCacheDir, ec)) {
        const std::string file = e.path().filename().string();
        if (file.size() != 21 || file.compare(16, 5, ".meta") != 0) continue;
        const u64 tid = std::strtoull(file.substr(0, 16).c_str(), nullptr, 16);
        switchu::control_cache::Meta meta;
        if (!tid || !switchu::control_cache::readMeta(tid, meta)) continue;
        const char* name = meta.name[0] ? meta.name : meta.english_name;
        if (name[0]) out.emplace_back(tid, name);
    }
    return out;
}

inline std::string gamesJson() {
    std::string out = "{\"type\":\"games\",\"games\":[";
    bool first = true;
    for (const auto& [tid, name] : knownGames()) {
        out += std::string(first ? "" : ",") + "{\"tid\":\"" + hex16(tid) + "\",\"name\":" + jsonText(name) + "}";
        first = false;
    }
    return out + "]}";
}

// Today's date where the Switch is (for "played today").
inline int today() {
    TimeCalendarTime t{};
    TimeCalendarAdditionalInfo info{};
    if (R_FAILED(timeToCalendarTimeWithMyRule(static_cast<u64>(std::time(nullptr)), &t, &info))) return 0;
    return t.year * 10000 + t.month * 100 + t.day;
}

// Who's playing: the last user, else the first.
inline AccountUid user() {
    AccountUid uid{};
    if (R_SUCCEEDED(accountGetLastOpenedUser(&uid)) && accountUidIsValid(&uid)) return uid;
    AccountUid all[ACC_USER_LIST_SIZE]{};
    s32 n = 0;
    if (R_SUCCEEDED(accountListAllUsers(all, ACC_USER_LIST_SIZE, &n)) && n > 0) return all[0];
    return AccountUid{};
}

inline size_t base64(const u8* in, size_t n, char* out) {
    static constexpr char kAbc[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t k = 0;
    for (size_t i = 0; i < n; i += 3) {
        const u32 v = (static_cast<u32>(in[i]) << 16) | (i + 1 < n ? static_cast<u32>(in[i + 1]) << 8 : 0u)
                    | (i + 2 < n ? static_cast<u32>(in[i + 2]) : 0u);
        out[k++] = kAbc[(v >> 18) & 63];
        out[k++] = kAbc[(v >> 12) & 63];
        out[k++] = i + 1 < n ? kAbc[(v >> 6) & 63] : '=';
        out[k++] = i + 2 < n ? kAbc[v & 63] : '=';
    }
    return k;
}

// A JPEG to the phones, in parts of up to 96 KB of base64 (each waits for room: roomToSend):
// {"type":"pic","kind":...,"key":...,<meta>"part":i,"parts":n,"data":"..."}; `meta` is more fields,
// each with its comma. All of it in newlib's heap.
inline bool sendPicture(LanServer& gw, const char* kind, const std::string& key, const std::string& meta, const u8* jpg, size_t n) {
    constexpr size_t kPart = 96 * 1024; // (a multiple of 4)
    const size_t textLen = (n + 2) / 3 * 4;
    const NlPtr<char> text(static_cast<char*>(nlMalloc(textLen + 1)));
    if (!text) return false;
    base64(jpg, n, text.get());
    const size_t parts = (textLen + kPart - 1) / kPart;
    const std::string head = std::string("{\"type\":\"pic\",\"kind\":\"") + kind + "\",\"key\":" + jsonText(key) + "," + meta;
    const size_t room = head.size() + 64;
    const NlPtr<char> msg(static_cast<char*>(nlMalloc(room + kPart + 2)));
    bool ok = msg != nullptr;
    for (size_t i = 0; ok && i < parts; ++i) {
        if (!roomToSend(gw)) {
            ok = false;
            break;
        }
        const size_t from = i * kPart, len = std::min(kPart, textLen - from);
        size_t k = static_cast<size_t>(std::snprintf(msg.get(), room, "%s\"part\":%u,\"parts\":%u,\"data\":\"", head.c_str(),
                                                     static_cast<unsigned>(i), static_cast<unsigned>(parts)));
        std::memcpy(msg.get() + k, text.get() + from, len);
        k += len;
        msg.get()[k++] = '"';
        msg.get()[k++] = '}';
        gw.sendText(msg.get(), k);
    }
    return ok;
}

// ---- The Album: screenshots by when they were taken (YYYYMMDDhhmmss and their number that second).
inline std::string shotKey(const CapsAlbumFileId& id) {
    const CapsAlbumFileDateTime& t = id.datetime;
    char key[24];
    std::snprintf(key, sizeof(key), "%04u%02u%02u%02u%02u%02u%02u", t.year, t.month, t.day, t.hour, t.minute, t.second, t.id);
    return key;
}

struct Shot {
    CapsAlbumEntry entry;
    std::string key;
};

// The screenshots and videos taken after `after` (and before `before`, when given: the phone
// asking for older ones): the newest `most` of them, oldest first (`most` 0: none, just the
// count). `count`, if given, gets how many there are.
inline constexpr u8 kAlbumKinds = CapsAlbumFileContentsFlag_ScreenShot | CapsAlbumFileContentsFlag_Movie;
inline bool isVideo(const CapsAlbumEntry& e) {
    return e.file_id.content == CapsAlbumFileContents_Movie || e.file_id.content == CapsAlbumFileContents_ExtraMovie;
}
inline std::vector<Shot> newShots(const std::string& after, size_t most, u64* count, const std::string& before = {}) {
    std::vector<Shot> out;
    if (count) *count = 0;
    if (R_FAILED(capsaInitialize())) return out;
    for (const CapsAlbumStorage storage : {CapsAlbumStorage_Nand, CapsAlbumStorage_Sd}) {
        u64 n = 0, got = 0;
        if (R_FAILED(capsaGetAlbumFileCountEx0(storage, kAlbumKinds, &n)) || n == 0) continue;
        if (count) *count += n;
        if (!most) continue;
        const NlPtr<CapsAlbumEntry> holder(static_cast<CapsAlbumEntry*>(nlCalloc(n, sizeof(CapsAlbumEntry))));
        CapsAlbumEntry* list = holder.get();
        if (!list) continue;
        if (R_SUCCEEDED(capsaGetAlbumFileListEx0(storage, kAlbumKinds, &got, list, n)))
            for (u64 i = 0; i < std::min(got, n); ++i) {
                std::string key = shotKey(list[i].file_id);
                if (key <= after || (!before.empty() && key >= before)) continue;
                if (out.size() < most) {
                    out.push_back({list[i], std::move(key)});
                    continue;
                }
                auto oldest = std::min_element(out.begin(), out.end(), [](const Shot& a, const Shot& b) { return a.key < b.key; });
                if (key > oldest->key) *oldest = {list[i], std::move(key)};
            }
    }
    capsaExit();
    std::sort(out.begin(), out.end(), [](const Shot& a, const Shot& b) { return a.key < b.key; });
    return out;
}

// Each one as a "photo" picture with its game's name; the newest key sent back. A video goes as
// its Album thumbnail marked "video" (the video itself, tens of MB, plays on the Switch).
inline std::string sendShots(LanServer& gw, const std::vector<Shot>& shots, std::string newest) {
    for (const Shot& s : shots) {
        if (!gw.phones() || !g_run.load()) break; // (they left, or stopping: the rest stay new for next time)
        const bool video = isVideo(s.entry);
        const u64 size = video ? 0x50000 : s.entry.size;
        if (size && size <= 0x200000) {
            const NlPtr<u8> jpg(static_cast<u8*>(nlMalloc(size)));
            u64 got = 0;
            bool ok = false;
            if (jpg && R_SUCCEEDED(capsaInitialize())) {
                const Result rc = video ? capsaLoadAlbumFileThumbnail(&s.entry.file_id, &got, jpg.get(), size)
                                        : capsaLoadAlbumFile(&s.entry.file_id, &got, jpg.get(), size);
                ok = R_SUCCEEDED(rc) && got > 0 && got <= size;
                capsaExit();
            }
            if (ok) {
                const u64 app = s.entry.file_id.application_id;
                sendPicture(gw, "photo", s.key, std::string(video ? "\"video\":true," : "") + "\"game\":"
                            + jsonText(app ? gameName(app) : std::string()) + ",", jpg.get(), got);
            }
        }
        if (s.key > newest) newest = s.key;
    }
    return newest;
}

// ---- Profile: name, picture, friend code and play time.
inline void openFriends() {
    if (R_FAILED(friendsInitialize(FriendsServiceType_Administrator))) friendsInitialize(FriendsServiceType_System);
}

inline std::string friendCode(AccountUid uid) {
    std::string code;
    openFriends();
    const NlPtr<FriendsUserSetting> set(static_cast<FriendsUserSetting*>(nlCalloc(1, sizeof(FriendsUserSetting))));
    if (set && R_SUCCEEDED(friendsGetUserSetting(uid, set.get())))
        code.assign(set->friend_code, strnlen(set->friend_code, sizeof(set->friend_code)));
    friendsExit();
    return code;
}

inline void sendProfile(LanServer& gw) {
    const AccountUid uid = user();
    std::string name;
    NlPtr<u8> avatar;
    u32 avatarSize = 0;
    AccountProfile prof;
    if (accountUidIsValid(&uid) && R_SUCCEEDED(accountGetProfile(&prof, uid))) {
        AccountProfileBase base{};
        AccountUserData data{};
        if (R_SUCCEEDED(accountProfileGet(&prof, &data, &base))) name.assign(base.nickname, strnlen(base.nickname, sizeof(base.nickname)));
        u32 size = 0;
        if (R_SUCCEEDED(accountProfileGetImageSize(&prof, &size)) && size > 0 && size <= 0x40000
            && (avatar.reset(static_cast<u8*>(nlMalloc(size))), avatar)
            && R_FAILED(accountProfileLoadImage(&prof, avatar.get(), size, &avatarSize)))
            avatarSize = 0;
        accountProfileClose(&prof);
    }
    // Play time: this user's, every game HomeNX knows, the most played first.
    struct Played {
        u64 tid, minutes;
        s64 last;
        std::string name;
    };
    std::vector<Played> played;
    u64 total = 0;
    if (accountUidIsValid(&uid) && R_SUCCEEDED(pdmqryInitialize())) {
        for (auto& [tid, game] : knownGames()) {
            PdmPlayStatistics st{};
            if (R_FAILED(pdmqryQueryPlayStatisticsByApplicationIdAndUserAccountId(tid, uid, false, &st)) || !st.playtime) continue;
            const u64 minutes = st.playtime / 60'000'000'000ULL;
            const s64 last = st.last_timestamp_user && st.last_timestamp_user < 100'000'000ULL
                           ? static_cast<s64>(pdmPlayTimestampToPosix(static_cast<u32>(st.last_timestamp_user)))
                           : static_cast<s64>(st.last_timestamp_user);
            total += minutes;
            played.push_back({tid, minutes, last, std::move(game)});
        }
        pdmqryExit();
    }
    std::sort(played.begin(), played.end(), [](const Played& a, const Played& b) { return a.minutes > b.minutes; });
    std::string out = "{\"type\":\"profile\",\"name\":" + jsonText(name) + ",\"code\":" + jsonText(friendCode(uid))
                    + ",\"minutes\":" + std::to_string(total) + ",\"games\":" + std::to_string(played.size()) + ",\"top\":[";
    for (size_t i = 0; i < played.size() && i < 12; ++i)
        out += std::string(i ? "," : "") + "{\"tid\":\"" + hex16(played[i].tid) + "\",\"name\":" + jsonText(played[i].name)
             + ",\"minutes\":" + std::to_string(played[i].minutes) + ",\"last\":" + std::to_string(played[i].last) + "}";
    gw.sendText(out + "]}");
    if (avatarSize) sendPicture(gw, "avatar", "me", "", avatar.get(), avatarSize);
}

// ---- Friends: the console's list (the friends service keeps it offline too). The layouts and
// commands are FriendStore.cpp's (HomeNX's friends screen), which has the notes.
struct UserPresence {
    AccountUid uid;
    s64 lastOnline;
    u32 status;
    u8 samePresenceGroup;
    u8 pad[3];
    u8 appKeyValue[0xC0];
};
static_assert(sizeof(UserPresence) == 0xE0);

struct FriendImpl {
    AccountUid uid;
    u64 networkId;
    char nickname[0x21];
    u8 pad[7];
    UserPresence presence;
    u8 favourite;
    u8 isNew;
    u8 unknown[6];
    u8 valid;
    u8 reserved[0x200 - 0x129];
};
static_assert(sizeof(FriendImpl) == 0x200);

inline constexpr int kMaxFriends = 300;

inline Result getFriendList(Service* s, AccountUid uid, FriendImpl* list, s32& count, bool offsetFirst) {
    count = 0;
    if (!offsetFirst) {
        struct { AccountUid uid; u8 filter[0x10]; u64 pidPlaceholder; s32 offset; u32 pad; } in{uid, {}, 0, 0, 0};
        return serviceDispatchInOut(s, 10101, in, count, .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
                                    .buffers = {{list, sizeof(FriendImpl) * kMaxFriends}}, .in_send_pid = true);
    }
    struct { s32 offset; u32 pad; AccountUid uid; u8 filter[0x10]; u64 pidPlaceholder; } in{0, 0, uid, {}, 0};
    return serviceDispatchInOut(s, 10101, in, count, .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
                                .buffers = {{list, sizeof(FriendImpl) * kMaxFriends}}, .in_send_pid = true);
}

// The list, then the pictures the phone doesn't have yet (`have`: their ids).
inline void sendFriends(LanServer& gw, const std::vector<std::string>& have) {
    const AccountUid uid = user();
    const NlPtr<FriendImpl> holder(static_cast<FriendImpl*>(nlCalloc(kMaxFriends, sizeof(FriendImpl))));
    FriendImpl* list = holder.get();
    if (!list || !accountUidIsValid(&uid)) {
        gw.sendText("{\"type\":\"friends\",\"friends\":[]}");
        return;
    }
    openFriends();
    Service* s = friendsGetServiceSession_IFriendsService();
    s32 count = 0;
    if (R_FAILED(getFriendList(s, uid, list, count, false)) || count == 0) getFriendList(s, uid, list, count, true);
    count = std::clamp(count, 0, kMaxFriends);
    std::string out = "{\"type\":\"friends\",\"friends\":[";
    for (s32 i = 0; i < count; ++i) {
        const FriendImpl& f = list[i];
        out += std::string(i ? "," : "") + "{\"id\":\"" + hex16(f.networkId) + "\",\"name\":"
             + jsonText(std::string(f.nickname, strnlen(f.nickname, sizeof(f.nickname)))) + ",\"status\":"
             + std::to_string(f.presence.status) + ",\"last\":" + std::to_string(f.presence.lastOnline)
             + ",\"fav\":" + (f.favourite ? "true" : "false") + "}";
    }
    gw.sendText(out + "]}");
    constexpr size_t kImage = 0x20000;
    const NlPtr<u8> image(static_cast<u8*>(nlMalloc(kImage)));
    for (s32 i = 0; image && i < count; ++i) {
        const std::string id = hex16(list[i].networkId);
        if (std::find(have.begin(), have.end(), id) != have.end()) continue;
        struct { AccountUid uid; u64 networkId; } in{uid, list[i].networkId};
        s32 size = 0;
        if (R_SUCCEEDED(serviceDispatchInOut(s, 10110, in, size, .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
                                             .buffers = {{image.get(), kImage}}))
            && size > 0 && static_cast<size_t>(size) <= kImage)
            sendPicture(gw, "friend", id, "", image.get(), static_cast<size_t>(size));
    }
    friendsExit();
}

// ---- Achievements: what HomeNX has awarded (config/CardsNX/achievements.txt) and what's left.
inline std::string achievementsJson() {
    namespace ach = switchu::achievements;
    const ach::Earned e = ach::load();
    std::map<u64, std::string> names;
    std::string out = std::string("{\"type\":\"achievements\",\"watching\":") + (switchu::daemon::achievements_watch::detail::g_started ? "true" : "false")
                    + ",\"hours\":" + std::to_string(e.totalSeconds / 3600) + ",\"played\":" + std::to_string(e.gamesPlayed) + ",\"earned\":[";
    bool first = true;
    for (const auto& [k, when] : e.when) {
        const size_t sp = k.find(' ');
        if (sp == std::string::npos) continue;
        const std::string who = k.substr(0, sp), id = k.substr(sp + 1);
        std::string game;
        if (who != "all") {
            const u64 tid = std::strtoull(who.c_str(), nullptr, 16);
            auto it = names.find(tid);
            if (it == names.end()) it = names.emplace(tid, gameName(tid)).first;
            game = it->second;
        }
        const ach::Milestone* m = ach::milestone(id.c_str());
        const std::string name = m ? std::string(m->name) : id.rfind("p.", 0) == 0 ? id.substr(2) : id;
        out += std::string(first ? "" : ",") + "{\"game\":" + jsonText(game) + ",\"name\":" + jsonText(name) + ",\"about\":"
             + jsonText(m ? m->about : "") + ",\"tier\":" + std::to_string(m ? static_cast<int>(m->tier) : 0)
             + ",\"when\":" + std::to_string(when) + "}";
        first = false;
    }
    out += "],\"left\":[";
    first = true;
    for (const ach::Milestone& m : ach::kOverall) {
        if (e.when.count(ach::overallKey(m.id))) continue;
        out += std::string(first ? "" : ",") + "{\"name\":" + jsonText(m.name) + ",\"about\":" + jsonText(m.about)
             + ",\"tier\":" + std::to_string(static_cast<int>(m.tier)) + "}";
        first = false;
    }
    return out + "]}";
}

// ---- Settings: a few of CardsNX's (its settings.json), changed through companion_set.json.
struct Knob {
    const char* key;
    int lo, hi, def; // lo -1: on or off
};
inline constexpr Knob kKnobs[] = {
    {"style", 0, 3, 0},           {"layout", 0, 1, 0},          {"accent", 0, 6, 0},         {"glass", 0, 2, 1},
    {"launchStyle", 0, 5, 0},     {"haze", 0, 80, 45},          {"musicVolume", 0, 100, 60}, {"soundVolume", 0, 100, 80},
    {"motion", -1, 1, 1},         {"bgMotion", -1, 1, 1},       {"clock24", -1, 1, 1},       {"showFree", -1, 1, 1},
    {"showTemp", -1, 1, 1},       {"music", -1, 1, 1},          {"shuffle", -1, 1, 0},       {"sounds", -1, 1, 1},
    {"notificationCards", -1, 1, 1},
};

inline nlohmann::json readJson(const char* path) {
    std::ifstream f(path);
    auto j = f ? nlohmann::json::parse(f, nullptr, false) : nlohmann::json();
    return j.is_object() ? j : nlohmann::json::object();
}

inline std::string settingsJson() {
    const auto cards = readJson(kCardsSettings), pending = readJson(kPhoneSettings);
    nlohmann::json values = nlohmann::json::object();
    for (const Knob& k : kKnobs) {
        const auto& from = pending.contains(k.key) ? pending : cards;
        if (k.lo < 0) values[k.key] = from.contains(k.key) && from[k.key].is_boolean() ? from[k.key].get<bool>() : k.def != 0;
        else values[k.key] = from.contains(k.key) && from[k.key].is_number_integer() ? from[k.key].get<int>() : k.def;
    }
    return nlohmann::json{{"type", "settings"}, {"values", values}}.dump();
}

inline bool setSetting(const nlohmann::json& m) {
    if (!m.contains("key") || !m["key"].is_string() || !m.contains("value")) return false;
    const std::string key = m["key"].get<std::string>();
    const auto& value = m["value"];
    for (const Knob& k : kKnobs) {
        if (key != k.key) continue;
        auto pending = readJson(kPhoneSettings);
        if (k.lo < 0 && value.is_boolean()) pending[k.key] = value.get<bool>();
        else if (k.lo >= 0 && value.is_number_integer()) pending[k.key] = std::clamp(value.get<int>(), k.lo, k.hi);
        else return false;
        std::ofstream(kPhoneSettings, std::ios::trunc) << pending.dump();
        g_settingsNew.store(true);
        return true;
    }
    return false;
}

// YouTube Music (the music module's service, when it's running): do `act` (toggle, next, prev,
// volume), then say what's playing. The cover is YouTube's picture of the track (the phone loads it).
inline std::string musicJson(const std::string& act, int value) {
    const auto name = smEncodeName(HOMENX_MUSIC_SERVICE);
    u8 registered = 0;
    Service s{};
    if (R_FAILED(tipcDispatchInOut(smGetServiceSessionTipc(), 65100, name, registered)) || !registered
        || R_FAILED(smGetService(&s, HOMENX_MUSIC_SERVICE)))
        return "{\"type\":\"music\",\"on\":false}";
    if (act == "toggle") serviceDispatch(&s, SwitubeIpcCommand_PlayPause);
    else if (act == "next") serviceDispatch(&s, SwitubeIpcCommand_Next);
    else if (act == "prev") serviceDispatch(&s, SwitubeIpcCommand_Previous);
    else if (act == "volume") {
        const u32 v = static_cast<u32>(std::clamp(value, 0, 100)) * 10;
        serviceDispatchIn(&s, SwitubeIpcCommand_SetVolume, v);
    }
    SwitubeIpcStatus st{};
    const bool ok = R_SUCCEEDED(serviceDispatchOut(&s, SwitubeIpcCommand_GetStatus, st));
    const bool track = ok && (st.flags & SwitubeStatusFlag_HasTrack);
    std::string id;
    if (track && st.queue_index < st.queue_count) {
        SwitubeIpcBrowseItem item{};
        const u32 at = st.queue_index;
        if (R_SUCCEEDED(serviceDispatchInOut(&s, SwitubeIpcCommand_GetQueueItem, at, item))) {
            std::string d(item.detail, strnlen(item.detail, sizeof(item.detail)));
            if (const auto colon = d.find(':'); colon != std::string::npos) d = d.substr(colon + 1);
            if (d.size() == 11 && d.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") == std::string::npos)
                id = d;
        }
    }
    serviceClose(&s);
    auto text = [](const char* p, size_t n) { return jsonText(std::string(p, strnlen(p, n))); };
    return std::string("{\"type\":\"music\",\"on\":true,\"playing\":") + (ok && st.playback_state == SwitubePlaybackState_Playing ? "true" : "false")
         + ",\"title\":" + (track ? text(st.title, sizeof(st.title)) : std::string("\"\"")) + ",\"artist\":"
         + (track ? text(st.artist, sizeof(st.artist)) : std::string("\"\"")) + ",\"volume\":"
         + std::to_string(std::min<u32>(st.volume_permille, 1000) / 10) + ",\"id\":\"" + id + "\"}";
}

// Homebrew on the SD card (switch/*.nro and switch/*/*.nro), by their own names.
inline std::string homebrewJson() {
    std::vector<std::pair<std::string, std::string>> list; // name, path
    std::error_code ec;
    auto add = [&](const std::filesystem::path& p) {
        if (list.size() < 300 && p.extension() == ".nro") list.emplace_back(nroName(p.string()), p.string());
    };
    for (const auto& e : std::filesystem::directory_iterator("sdmc:/switch", ec)) {
        if (e.is_regular_file(ec)) add(e.path());
        else if (e.is_directory(ec))
            for (const auto& f : std::filesystem::directory_iterator(e.path(), ec))
                if (f.is_regular_file(ec)) add(f.path());
    }
    std::sort(list.begin(), list.end());
    std::string out = "{\"type\":\"homebrew\",\"list\":[";
    for (size_t i = 0; i < list.size(); ++i)
        out += std::string(i ? "," : "") + "{\"name\":" + jsonText(list[i].first) + ",\"path\":" + jsonText(list[i].second) + "}";
    return out + "]}";
}

inline std::atomic<int> g_power{0}; // the phone asked: 1 sleep, 2 power off, 3 restart

// ---- The screen: the game's own video, as the Switch's recorder makes it (the stream SysDVR reads),
// to the phone while it watches ({"cmd":"screen"} every few seconds; "screen_off" stops it). Its own
// thread waits for each frame (the service holds the call until one comes: nothing comes on HOME);
// the companion thread sends them on as binary messages: a byte (1 a keyframe), then H.264 (Annex B).
inline constexpr size_t kFrameMax = 0x60000;
struct Frame {
    u8* data;
    size_t size;
};
inline std::mutex g_screenMu;
inline std::vector<Frame> g_frames;          // (waiting to be sent, at most a few)
inline std::atomic<bool> g_screenWanted{false}, g_screenRunning{false};
inline std::atomic<u32> g_screenError{0};
inline Thread g_screenThread;
inline bool g_screenThreadMade = false;

// Frames taken from g_frames to send: every one left is freed on the way out, sent or not.
struct FrameBatch {
    std::vector<Frame> list;
    FrameBatch() = default;
    FrameBatch(const FrameBatch&) = delete;
    FrameBatch& operator=(const FrameBatch&) = delete;
    ~FrameBatch() {
        for (Frame& f : list) nlFree(f.data);
    }
};

inline void dropFrames() {
    std::lock_guard<std::mutex> lk(g_screenMu);
    for (Frame& f : g_frames) nlFree(f.data);
    g_frames.clear();
}

// grc:d (the continuous recorder's stream) is opened and begun once for the
// daemon's life: libnx's grcdBegin "must not be called more than once, even from
// a different service session: otherwise the sysmodule will assert". The phone
// stopping and watching again only ends and starts this thread.
// (homenx: libnx has grcdInitialize/grcdBegin/grcdTransfer; there is no
// GrcdService/grcdService* API, so the first version didn't build.)
inline bool g_grcdBegun = false;

inline void screenFunc(void*) {
    u8* buf = static_cast<u8*>(nlMalloc(kFrameMax));
    Result rc = buf ? 0 : MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    if (R_SUCCEEDED(rc) && !g_grcdBegun) {
        rc = grcdInitialize();
        if (R_SUCCEEDED(rc)) {
            rc = grcdBegin();
            if (R_SUCCEEDED(rc)) g_grcdBegun = true;
            else grcdExit(); // (not begun: it can be tried again)
        }
    }
    if (R_FAILED(rc)) g_screenError.store(rc);
    std::vector<u8> sps, pps; // (the last ones: a keyframe without them gets them, so the phone can start there)
    bool waitKey = true;
    while (R_SUCCEEDED(rc) && g_screenWanted.load() && g_run.load()) {
        u32 size = 0, frames = 0;
        u64 at = 0;
        if (R_FAILED(grcdTransfer(GrcStream_Video, buf, kFrameMax, &frames, &size, &at)) || !size || size > kFrameMax) {
            svcSleepThread(50'000'000ULL);
            continue;
        }
        // Its NAL units (00 00 01 starts): keyframe? parameter sets?
        bool key = false, hasSps = false;
        for (size_t i = 0; i + 3 < size; ++i) {
            if (buf[i] || buf[i + 1] || buf[i + 2] != 1) continue;
            const size_t from = i + 3;
            size_t to = from;
            while (to + 2 < size && (buf[to] || buf[to + 1] || buf[to + 2] != 1)) ++to;
            if (to + 2 >= size) to = size;
            while (to > from && !buf[to - 1]) --to; // (a 4-byte start's leading zero)
            const int type = buf[from] & 0x1F;
            if (type == 5) key = true;
            if (type == 7) { sps.assign(buf + from, buf + to); hasSps = true; }
            if (type == 8) pps.assign(buf + from, buf + to);
            i = to > i ? to - 1 : i;
        }
        if (waitKey && !key) continue;
        const bool addSets = key && !hasSps && !sps.empty() && !pps.empty();
        const size_t extra = addSets ? 8 + sps.size() + pps.size() : 0;
        u8* out = static_cast<u8*>(nlMalloc(1 + extra + size));
        if (!out) continue;
        size_t n = 0;
        out[n++] = key ? 1 : 0;
        if (addSets) {
            static constexpr u8 kStart[4] = {0, 0, 0, 1};
            std::memcpy(out + n, kStart, 4), n += 4;
            std::memcpy(out + n, sps.data(), sps.size()), n += sps.size();
            std::memcpy(out + n, kStart, 4), n += 4;
            std::memcpy(out + n, pps.data(), pps.size()), n += pps.size();
        }
        std::memcpy(out + n, buf, size), n += size;
        std::lock_guard<std::mutex> lk(g_screenMu);
        if (g_frames.size() >= 6) { // (the network's behind: start again at the next keyframe)
            for (Frame& f : g_frames) nlFree(f.data);
            g_frames.clear();
            waitKey = true;
            if (!key) {
                nlFree(out);
                continue;
            }
        }
        waitKey = false;
        g_frames.push_back({out, n});
    }
    // (grc:d stays open and begun: see g_grcdBegun)
    nlFree(buf);
    g_screenRunning.store(false);
}

// The phone's still watching: the thread runs (made again once the last one has ended).
inline void wantScreen() {
    g_screenWanted.store(true);
    if (g_screenRunning.load()) return;
    if (g_screenThreadMade) {
        threadWaitForExit(&g_screenThread);
        threadClose(&g_screenThread);
        g_screenThreadMade = false;
    }
    static void* stack = _memalign_r(_REENT, 0x1000, 0x10000);
    g_screenRunning.store(true);
    if (stack && R_SUCCEEDED(threadCreate(&g_screenThread, screenFunc, nullptr, stack, 0x10000, 0x2C, -2))
        && R_SUCCEEDED(threadStart(&g_screenThread)))
        g_screenThreadMade = true;
    else
        g_screenRunning.store(false);
}

// One message from the phone.
inline void answer(LanServer& gw, const std::string& text) {
    const auto m = nlohmann::json::parse(text, nullptr, false);
    if (!m.is_object() || !m.contains("cmd") || !m["cmd"].is_string()) return;
    const std::string cmd = m["cmd"].get<std::string>();
    auto str = [&](const char* k) { return m.contains(k) && m[k].is_string() ? m[k].get<std::string>() : std::string(); };
    if (cmd == "games") {
        gw.sendText(gamesJson());
    } else if (cmd == "launch") {
        const std::string tid = str("tid");
        const u64 id = tid.size() == 16 ? std::strtoull(tid.c_str(), nullptr, 16) : 0;
        if (id) {
            g_launch.store(id);
            gw.sendText("{\"type\":\"toast\",\"text\":\"Starting it on your Switch\"}");
        }
    } else if (cmd == "album") { // the new ones since `after`, or (Load older) the 12 before `before`
        auto key = [&](const char* name) {
            std::string k = str(name);
            return k.size() > 16 || k.find_first_not_of("0123456789") != std::string::npos ? std::string() : k;
        };
        const std::string after = key("after"), before = key("before");
        if (!before.empty()) sendShots(gw, newShots("", 12, nullptr, before), "");
        else sendShots(gw, newShots(after, after.empty() ? 12 : 24, nullptr), after);
    } else if (cmd == "profile") {
        sendProfile(gw);
    } else if (cmd == "friends") {
        std::vector<std::string> have;
        if (m.contains("have") && m["have"].is_array())
            for (const auto& id : m["have"])
                if (id.is_string() && have.size() < kMaxFriends) have.push_back(id.get<std::string>());
        sendFriends(gw, have);
    } else if (cmd == "achievements") {
        gw.sendText(achievementsJson());
    } else if (cmd == "settings") {
        gw.sendText(settingsJson());
    } else if (cmd == "set") {
        if (setSetting(m)) gw.sendText(settingsJson());
    } else if (cmd == "pad") { // the remote: the buttons held, the left stick
        auto num = [&](const char* k) { return m.contains(k) && m[k].is_number() ? m[k].get<double>() : 0.0; };
        remote::pad(static_cast<u64>(std::max(0.0, num("b"))), static_cast<float>(num("x")), static_cast<float>(num("y")),
                    static_cast<float>(num("rx")), static_cast<float>(num("ry")));
    } else if (cmd == "screen") {
        g_screenUntil = armTicksToNs(armGetSystemTick()) / 1'000'000ULL + 12000;
        wantScreen();
    } else if (cmd == "screen_off") {
        g_screenUntil = 0;
    } else if (cmd == "type") {
        remote::type(str("text"));
        gw.sendText("{\"type\":\"toast\",\"text\":\"Typed on your Switch\"}");
    } else if (cmd == "key") {
        if (m.contains("k") && m["k"].is_number_integer()) remote::key(m["k"].get<int>());
    } else if (cmd == "music") {
        gw.sendText(musicJson(str("a"), m.contains("v") && m["v"].is_number() ? m["v"].get<int>() : 0));
    } else if (cmd == "sys") {
        const int b = remote::brightness(m.contains("brightness") && m["brightness"].is_number() ? m["brightness"].get<int>() : -1);
        gw.sendText("{\"type\":\"sys\",\"brightness\":" + std::to_string(b) + "}");
    } else if (cmd == "power") {
        const int p = m.contains("p") && m["p"].is_number_integer() ? m["p"].get<int>() : 0;
        if (p >= 1 && p <= 3) {
            g_power.store(p);
            gw.sendText(std::string("{\"type\":\"toast\",\"text\":\"") + (p == 1 ? "Going to sleep" : p == 2 ? "Turning off" : "Restarting") + "\"}");
        }
    } else if (cmd == "find") {
        gw.sendText("{\"type\":\"toast\",\"text\":\"Buzzing its controllers\"}");
        remote::rumble();
    } else if (cmd == "homebrew") {
        gw.sendText(homebrewJson());
    } else if (cmd == "nro") { // open homebrew: the menu finds it in its list (companion_nro.txt) and opens it
        const std::string path = str("path");
        if (path.rfind("sdmc:/switch/", 0) == 0 && path.size() > 4 && path.size() < 400 && path.find("..") == std::string::npos
            && path.compare(path.size() - 4, 4, ".nro") == 0) {
            std::ofstream("sdmc:/config/CardsNX/companion_nro.txt", std::ios::trunc) << path;
            g_launch.store(1);
            gw.sendText("{\"type\":\"toast\",\"text\":\"Opening it on your Switch\"}");
        }
    }
}

inline void threadFunc(void*) {
    // Every buffer the server holds goes to newlib's heap (the global one is HOME's 2 MB: see
    // presence.hpp's nlMalloc). Set before the server exists, so none is held yet.
    switchu::daemon::lan::setByteHeap(nlMalloc, nlFree);
    LanServer gw;
    switchu::daemon::lan::ServerConfig scfg;
    scfg.port = kPort;
    scfg.root = kPageDir;
    scfg.maxPhones = kMaxPhones;
    scfg.icon = [](uint64_t tid) { return switchu::control_cache::readIcon(tid); };
    scfg.nowMs = msNow;
    scfg.log = [](const char* line) { clog("%s", line); };
    Cfg cfg;
    bool pmUp = false, albumKnown = false;
    u64 cfgAt = 0, startAt = 0, stateAt = 0, sentAt = 0, lastTick = 0, playedMs = 0, albumAt = 0, albumCount = 0;
    u64 seenTid = 0, hbAt = 0;
    long long sinceMs = 0;
    int day = 0;
    std::string name, hbPath, albumNewest, serverKey;
    std::vector<std::string> msgs;
    auto now = msNow;
    g_inbox.clear();
    g_joined.clear();
    g_phoneIds.clear();
    g_lastState.clear();
    while (g_run.load()) {
        try {
            const u64 t = now();
            if (t >= cfgAt) {
                cfg = readCfg();
                // Turned off (or not serving yet): look again each second, so turning it on in
                // CardsNX takes effect at once. While serving, every 10 s is enough.
                cfgAt = t + (cfg.enabled && gw.listening() ? 10000 : 1000);
            }
            if (!cfg.enabled) {
                if (gw.listening()) gw.stop();
                g_inbox.clear();
                g_joined.clear();
                g_phoneIds.clear();
                svcSleepThread(1'000'000'000ULL);
                continue;
            }
            if (!pmUp) pmUp = R_SUCCEEDED(pmdmntInitialize()) && R_SUCCEEDED(pminfoInitialize());
            if (!ensureNet()) {
                svcSleepThread(5'000'000'000ULL);
                continue;
            }
            if (!gw.listening()) {
                if (t < startAt) {
                    svcSleepThread(500'000'000ULL);
                    continue;
                }
                scfg.key = cfg.key;
                if (!gw.start(scfg)) {
                    clog("server start failed (errno %d)", errno);
                    startAt = t + 5000;
                    continue;
                }
                clog("server listening on %u", static_cast<unsigned>(gw.port()));
                serverKey = cfg.key;
            } else if (cfg.key != serverKey) {
                clog("pairing key changed");
                gw.setKey(cfg.key);
                serverKey = cfg.key;
            }
            // The phones: who came in (each gets a hello with the last state), what they asked.
            gw.pump(g_inbox, g_joined);
            if (!gw.listening()) { // (it stopped itself: the network under it broke) start again in 5 s
                startAt = t + 5000;
                continue;
            }
            greetJoined(gw);
            msgs.clear();
            msgs.swap(g_inbox);
            const bool phones = gw.phones() > 0;
            // Played today: counted here while software runs (since the Switch started).
            const u64 tid = pmUp ? runningGame() : 0;
            if (lastTick && tid) playedMs += std::min<u64>(t - lastTick, 5000);
            lastTick = t;
            if (const int d = today(); d && d != day) {
                day = d;
                playedMs = 0;
            }
            if (tid != seenTid) {
                seenTid = tid;
                sinceMs = static_cast<long long>(std::time(nullptr)) * 1000;
                name = tid ? gameName(tid) : std::string();
                hbPath.clear();
                hbAt = 0;
            }
            if (tid && t >= hbAt) { // homebrew: the .nro by its own name
                hbAt = t + 3000;
                std::string nro = homebrewNow(sinceMs / 1000);
                if (isForwarder(tid)) nro.clear();
                if (nro != hbPath) {
                    hbPath = nro;
                    const std::string own = nro.empty() ? std::string() : nroName(nro);
                    name = own.size() >= 2 ? own : gameName(tid);
                }
            }
            if (t >= stateAt) {
                stateAt = t + 2000;
                u32 battery = 0;
                PsmChargerType charger = PsmChargerType_Unconnected;
                psmGetBatteryChargePercentage(&battery);
                psmGetChargerType(&charger);
                std::string playing = "null";
                if (tid)
                    playing = "{\"name\":" + jsonText(name.empty() ? std::string("a game") : name)
                            + (hbPath.empty() ? ",\"tid\":\"" + hex16(tid & ~0xFFFULL) + "\"" : std::string())
                            + ",\"since\":" + std::to_string(sinceMs) + "}";
                const std::string state = "{\"type\":\"state\",\"playing\":" + playing + ",\"battery\":" + std::to_string(battery)
                                        + ",\"charging\":" + (charger != PsmChargerType_Unconnected ? "true" : "false")
                                        + ",\"todayMinutes\":" + std::to_string(playedMs / 60000) + "}";
                // Sent when it changes, and every 25 s anyway. With no phone it's only kept (for
                // the next one's hello).
                if (!phones) {
                    g_lastState = state;
                } else if (state != g_lastState || t - sentAt > 25000) {
                    gw.sendText(state);
                    g_lastState = state;
                    sentAt = t;
                }
            }
            // A new screenshot goes to the phones straight away (one they miss, they ask for later).
            // With no phone, nothing: the count starts again when one comes.
            if (!phones) {
                albumKnown = false;
            } else if (t >= albumAt) {
                albumAt = t + 5000;
                u64 count = 0;
                newShots("", 0, &count);
                if (!albumKnown) {
                    const auto last = newShots("", 1, nullptr);
                    albumNewest = last.empty() ? std::string() : last.back().key;
                    albumKnown = true;
                } else if (count > albumCount) {
                    albumNewest = sendShots(gw, newShots(albumNewest, 6, nullptr), albumNewest);
                }
                albumCount = count;
            }
            for (const std::string& m : msgs) {
                clog("phone asked: %.60s", m.c_str());
                answer(gw, m);
            }
            remote::idle();
            { // alerts (achievements, downloads) to the phones
                std::vector<std::string> alerts;
                {
                    std::lock_guard lock(achievements_watch::g_alertMu);
                    alerts.swap(achievements_watch::g_alerts);
                }
                for (const std::string& a : alerts) gw.sendText("{\"type\":\"alert\",\"text\":" + jsonText(a) + "}");
            }
            if (g_screenWanted.load() && now() > g_screenUntil) g_screenWanted.store(false); // (the phone stopped asking)
            if (const u32 rc = g_screenError.exchange(0)) {
                char text[96];
                std::snprintf(text, sizeof(text), "{\"type\":\"toast\",\"text\":\"The screen couldn't start (0x%X)\"}", rc);
                gw.sendText(text);
            }
            FrameBatch out;
            {
                std::lock_guard<std::mutex> lk(g_screenMu);
                out.list.swap(g_frames);
            }
            for (Frame& f : out.list) {
                if (gw.phones()) gw.sendBinary(f.data, f.size); // (it copies; a phone still taking the last one skips it)
                nlFree(f.data);
                f.data = nullptr; // (sent: not freed again by FrameBatch)
            }
            svcSleepThread(g_screenWanted.load() ? 8'000'000ULL : 50'000'000ULL);
        } catch (const std::exception& e) {
            clog("error, restarting in 5 s: %s", e.what());
            gw.stop();
            g_inbox.clear();
            g_joined.clear();
            g_phoneIds.clear();
            startAt = now() + 5000;
            svcSleepThread(1'000'000'000ULL);
        } catch (...) {
            clog("error, restarting in 5 s (unknown exception)");
            gw.stop();
            g_inbox.clear();
            g_joined.clear();
            g_phoneIds.clear();
            startAt = now() + 5000;
            svcSleepThread(1'000'000'000ULL);
        }
    }
    gw.stop();
    g_inbox.clear();
    g_joined.clear();
    g_phoneIds.clear();
    if (pmUp) {
        pminfoExit();
        pmdmntExit();
    }
}

} // namespace detail

inline u64 takeLaunch() { return detail::g_launch.exchange(0); }
inline bool takeSettingsNews() { return detail::g_settingsNew.exchange(false); }
inline int takePower() { return detail::g_power.exchange(0); }

inline void start() {
    if (detail::g_started) return;
    detail::g_run.store(true);
    static void* stack = _memalign_r(_REENT, 0x1000, 0x40000); // (newlib's heap, as the Discord status's)
    if (stack && R_SUCCEEDED(threadCreate(&detail::g_thread, detail::threadFunc, nullptr, stack, 0x40000, 0x3F, -2))
        && R_SUCCEEDED(threadStart(&detail::g_thread))) {
        detail::g_started = true;
    }
}

inline void stop() {
    if (!detail::g_started) return;
    detail::g_screenWanted.store(false); // (its thread may wait in the recorder: not waited for)
    detail::g_run.store(false);
    threadWaitForExit(&detail::g_thread);
    threadClose(&detail::g_thread);
    detail::g_started = false;
}

} // namespace switchu::daemon::companion
