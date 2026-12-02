#include "switchu/build_number.hpp"
#include "CardsActivity.hpp"
#include "MoveTargets.hpp"
#include "MenuMotion.hpp"
#include "GameCardPresentation.hpp"
#ifdef HOMENX_NATIVE_YOUTUBE
#include "NativeYoutube.hpp"
#endif

#include "social/NotificationLog.hpp"

#include <system_error>
#include <nxui/Application.hpp>
#include <nxui/core/GpuDevice.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/ThreadPool.hpp>
#include <nxui/third_party/stb/stb_image.h>
#include <switchu/find_controllers.hpp>
#include <nxui/widgets/Widget.hpp>
#include <switch.h>
#include "../../updater/src/Catalog.hpp"
#include "homebrew/HomebrewStore.hpp"
#include "widgets/BatteryDrawing.hpp"
#include <nlohmann/json.hpp>
#include <switchu/control_cache.hpp>
#include <switchu/achievement_packs.hpp>
#include <switchu/achievements.hpp>
#include <switchu/software_move.hpp>
#include <switchu/lock_picture.hpp>
#include <switchu/ns_ext.hpp>
#include <SDL2/SDL_mixer.h>

#ifdef SWITCHU_MENU
#include "core/FontChoice.hpp"
#include "news/NewsStore.hpp"
#include "smi_commands.hpp"
#include "themeshop/ThemeHttp.hpp"
#include "third_party/qrcodegen.hpp"
#include <switchu/smi_protocol.hpp>
#include <switchu/time_budget.hpp>
#endif

#include <algorithm>
#include <cctype>
#include <iterator>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <unordered_map>
#include <unordered_set>
#include <set>

namespace cards {
namespace {

// The layout: the reference screenshot (2000x920) on 1280x720. Sizes follow
// its height (x0.78), positions its width (x0.64).
constexpr float kTopY = 47.f, kCircle = 77.f;
// Cards are the shape of a Switch case cover without its red band (352x499),
// so its whole picture fits them exactly.
constexpr float kCardW = 240.f, kCardH = 340.f, kCardGrowW = 10.f, kCardGrowH = 14.f;
// (Not constants: Settings > Look > Style > Material 3 lays the row and the panel out its own way.)
float kCardMidY = 309.f, kCardPitch = 250.f, kCardFirstX = 136.f, kCardRadius = 26.f;
nxui::Rect kPanel{186.f, 503.f, 907.f, 207.f};
float kPanelRadius = 35.f;
void applyLayout(bool m3, bool halo) {
    kCardMidY = m3 ? 340.f : 309.f;
    kCardPitch = m3 ? 262.f : 250.f;
    kCardFirstX = m3 ? 144.f : 136.f;
    kCardRadius = m3 ? 34.f : 26.f;
    kPanel = m3 ? (halo ? nxui::Rect{140.f, 530.f, 1000.f, 170.f} : nxui::Rect{131.f, 530.f, 1122.f, 170.f})
               : nxui::Rect{186.f, 503.f, 907.f, 207.f};
    kPanelRadius = m3 ? 46.f : 35.f;
}
// Material 3's row runs between the rail and the right edge (the cards at its ends narrow).
constexpr float kM3Left = 131.f, kM3Right = 1253.f;
constexpr float kM3CardsRight = 1184.f; // (the cards: four whole ones; the next slides in from here)
// Y's grid: SwitchU's (WiiUMenuApp / IconGrid / GlossyIcon / SelectionCursor
// with the Default Dark theme). Its grid rect {0, 90, 1280, 540} holds 5 x 3
// cells of 150, 20 / 16 apart, centred: the origin is (225, 119).
constexpr float kGridStride = 1280.f; // (the rest of the layout: m_grid*, Settings > Grid view > Layout)
constexpr float kGridIconRadius = 24.f, kGridCursorRadius = 26.f, kGridCursorBorder = 3.f;
constexpr float kGridSlideSec = 0.34f, kGridBumpPx = 26.f;
constexpr float kGridPillY = 630.f, kGridDotsY = 685.f, kGridDotsH = 28.f;
constexpr float kGridArrowInset = 152.f, kGridArrowW = 54.f, kGridArrowH = 72.f;
constexpr float kGridArrowFade = 0.20f, kGridArrowKick = 0.32f;
const nxui::Color kSuTile(0.16f, 0.16f, 0.22f, 0.42f);     // Theme::dark().iconDefault
const nxui::Color kSuBorder(0.55f, 0.55f, 0.60f, 0.28f);   // panelBorder
const nxui::Color kSuHighlight(1.f, 1.f, 1.f, 0.12f);      // panelHighlight
const nxui::Color kSuPanel(0.16f, 0.16f, 0.20f, 0.94f);    // panelBase
const nxui::Color kSuCursor(0.35f, 0.55f, 1.f, 1.f);       // cursorNormal
const nxui::Color kSuDotOff(1.f, 1.f, 1.f, 0.25f);         // pageIndicator
const nxui::Color kSuDotOn(0.15f, 1.f, 0.447f, 1.f);       // pageIndicatorActive
// nxui's easing curves, as SwitchU's AnimatedProperty uses them.
float suOutCubic(float t) { t = std::clamp(t, 0.f, 1.f); return 1.f - (1.f - t) * (1.f - t) * (1.f - t); }
float suInOutCubic(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return t < 0.5f ? 4.f * t * t * t : 1.f - std::pow(-2.f * t + 2.f, 3.f) * 0.5f;
}
float suOutBack(float t) {
    t = std::clamp(t, 0.f, 1.f);
    constexpr float c1 = 1.70158f, c3 = c1 + 1.f;
    return 1.f + c3 * std::pow(t - 1.f, 3.f) + c1 * std::pow(t - 1.f, 2.f);
}
float suOutExpo(float t) { t = std::clamp(t, 0.f, 1.f); return t >= 1.f ? 1.f : 1.f - std::pow(2.f, -10.f * t); }
float suOutElastic(float t) {
    t = std::clamp(t, 0.f, 1.f);
    if (t <= 0.f || t >= 1.f) return t;
    constexpr float c4 = 2.f * 3.14159265f / 3.f;
    return std::pow(2.f, -10.f * t) * std::sin((t * 10.f - 0.75f) * c4) + 1.f;
}
nxui::Rect suLerp(const nxui::Rect& a, const nxui::Rect& b, float t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.width + (b.width - a.width) * t,
            a.height + (b.height - a.height) * t};
}
nxui::Rect suGrow(const nxui::Rect& r, float d) { return {r.x - d, r.y - d, r.width + 2.f * d, r.height + 2.f * d}; }
std::string suGlyph(std::uint32_t cp) { // switch_icons.ttf's button glyphs (L E0E4, R E0E5)
    std::string s;
    s += static_cast<char>(0xE0 | ((cp >> 12) & 0x0F));
    s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    s += static_cast<char>(0x80 | (cp & 0x3F));
    return s;
}
// The top bar: menu, Discord and sort on the left; the pill (you,
// the time, battery, free space, Nextendo) is centered between sort and the bell;
// music, power and settings.
constexpr float kMenuX = 134.f, kDiscordX = 219.f, kSortX = 304.f;
constexpr float kBellX = 908.f, kMusicX = 976.f, kPowerX = 1061.f, kGearX = 1146.f;
constexpr float kPillCenterX = (kSortX + kCircle * 0.5f + kBellX - 26.f) * 0.5f;
// Settings: sections on the left, rows on the right.
const nxui::Rect kSheet{120.f, 52.f, 1040.f, 616.f};
constexpr float kSecX = 142.f, kSecW = 236.f, kSecH = 54.f, kSheetTop = 146.f;
// Each section tab's height: 54, less when there are more than fit in the sheet
// (the last one was cut off at its bottom edge).
float secH(size_t count) {
    return std::min(kSecH, (kSheet.y + kSheet.height - 18.f - kSheetTop) / static_cast<float>(std::max<size_t>(1, count)));
}
constexpr float kRowsX = 400.f, kRowsW = 736.f, kRowH = 72.f, kHeadH = 44.f, kRowsBottom = 612.f;
// News: the list on the left, the article on the right.
constexpr float kNewsListW = 300.f, kNewsRowH = 72.f, kNewsTextX = 482.f, kNewsTextW = 640.f;

const nxui::Color kWhite(1.f, 1.f, 1.f, 1.f);
const nxui::Color kMuted(1.f, 1.f, 1.f, 0.82f);
const nxui::Color kGlassEdge(1.f, 1.f, 1.f, 0.20f);
const nxui::Color kGreen(0.204f, 0.78f, 0.349f, 1.f); // #34C759
const nxui::Color kRed(1.f, 0.231f, 0.188f, 1.f);     // #FF3B30

const char* const kPageNames[] = {"Games", "Homebrew", "Nintendo", "Media"};

// The Media page: the media apps Adam made, found by name; the ones with a
// public release can be downloaded from their card when they're not there.
struct MediaApp {
    const char* name;
    const char* keys[2]; // in the name or path, lower case
    const char* url;     // the .nro on GitHub (nullptr: shown only when it's on the SD card)
    const char* path;    // where it's put
};
const MediaApp kMediaApps[] = {
    {"SwitchTube", {"switchtube", "newpipe"}, nullptr, nullptr},
    {"TikTok", {"tiktok", nullptr}, "https://github.com/ad3333m/tiktok-nx/releases/download/latest/TikTok.nro",
     "sdmc:/switch/TikTok/TikTok.nro"},
    {"AnikkuNX", {"anikku", nullptr}, nullptr, nullptr},
    {"Cinejoy", {"cinejoy", nullptr}, nullptr, nullptr},
};
const char* const kSortNames[] = {"Last Played", "Title (A-Z)", "Most Played", "My Order", "Online Players", "Genre"};
constexpr int kSorts = 6;
// The sort button, Settings > Home > Sort games: A-Z, time played, online
// players, genre, last played, my order.
constexpr int kSortCycle[kSorts] = {1, 2, 4, 5, 0, 3};
struct Accent {
    const char* name;
    nxui::Color color;
};
const Accent kAccents[] = {
    {"White", nxui::Color(1.f, 1.f, 1.f, 1.f)},      {"Blue", nxui::Color(0.36f, 0.68f, 1.f, 1.f)},
    {"Green", nxui::Color(0.30f, 0.86f, 0.47f, 1.f)}, {"Pink", nxui::Color(1.f, 0.46f, 0.72f, 1.f)},
    {"Orange", nxui::Color(1.f, 0.63f, 0.26f, 1.f)},  {"Purple", nxui::Color(0.72f, 0.55f, 1.f, 1.f)},
    {"Gold", nxui::Color(1.f, 0.84f, 0.36f, 1.f)},
    {"Crimson", nxui::Color(1.f, 0.33f, 0.33f, 1.f)},     {"Teal", nxui::Color(0.2f, 0.8f, 0.78f, 1.f)},
    {"Cyan", nxui::Color(0.35f, 0.88f, 1.f, 1.f)},    {"Lime", nxui::Color(0.7f, 0.95f, 0.3f, 1.f)},
    {"Coral", nxui::Color(1.f, 0.55f, 0.45f, 1.f)},   {"Lavender", nxui::Color(0.78f, 0.72f, 1.f, 1.f)},
    {"Mint", nxui::Color(0.55f, 1.f, 0.8f, 1.f)},     {"Neon red", nxui::Color(1.f, 0.24f, 0.33f, 1.f)},
    {"Neon blue", nxui::Color(0.f, 0.75f, 0.9f, 1.f)},
    {"Custom", nxui::Color(1.f, 1.f, 1.f, 1.f)}, // (Settings' red, green and blue: always the last)
};
constexpr int kAccentCount = sizeof(kAccents) / sizeof(kAccents[0]);
const char* const kGlassNames[] = {"Clear", "Frosted", "Dark"};
const char* const kGameCardDisplayNames[] = {"Nothing", "Game in first position", "Title bar", "First position and title"};
const char* const kGameCardIconNames[] = {"Nothing", "Inserted game card only", "Inserted and required game cards"};
const char* const kLaunchNames[] = {"Card jump", "Splash screen", "Card zoom", "Card flip", "Dive in", "Off"};
// Each style's length against the zoom's (callers give the zoom's seconds).
constexpr float kLaunchPace[] = {0.85f, 1.1f, 1.f, 0.95f, 0.8f, 0.15f};

constexpr const char* kBrowseNxUrl = "https://github.com/ad3333m/browsenx/releases/download/latest/BrowseNX.nro";
constexpr const char* kBrowseNxPath = "sdmc:/switch/BrowseNX/BrowseNX.nro";
constexpr const char* kToggle = "sdmc:/switch/NXToggle/NXToggle.nro";

constexpr const char* kBackups = "sdmc:/config/CardsNX/backups"; // Settings > About > Backups
// The backups there are, newest first (their folders are named by date).
std::vector<std::string> listBackups() {
    std::vector<std::string> out;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(kBackups, ec), end; !ec && it != end; it.increment(ec))
        if (it->is_directory(ec) && std::filesystem::exists(it->path() / "settings.json", ec))
            out.push_back(it->path().filename().string());
    std::sort(out.rbegin(), out.rend());
    return out;
}

class Painter final : public nxui::Widget {
public:
    explicit Painter(std::function<void(nxui::Renderer&)> fn) : m_fn(std::move(fn)) { setRect({0.f, 0.f, 1280.f, 720.f}); }

protected:
    void onRender(nxui::Renderer& r) override {
        if (m_fn) m_fn(r);
    }

private:
    std::function<void(nxui::Renderer&)> m_fn;
};

float clamp01(float v) { return std::clamp(v, 0.f, 1.f); }
float easeOut(float t) { t = clamp01(t); return 1.f - (1.f - t) * (1.f - t) * (1.f - t); }
float easeIn(float t) { t = clamp01(t); return t * t * t; }
float easeInOut(float t) {
    t = clamp01(t);
    return t < 0.5f ? 4.f * t * t * t : 1.f - std::pow(-2.f * t + 2.f, 3.f) * 0.5f;
}
float smoothstep(float a, float b, float x) {
    const float t = clamp01((x - a) / (b - a));
    return t * t * (3.f - 2.f * t);
}
float easeOutBack(float t) { // a small overshoot, then settles
    t = clamp01(t);
    const float c1 = 1.4f, c3 = c1 + 1.f;
    return 1.f + c3 * std::pow(t - 1.f, 3.f) + c1 * std::pow(t - 1.f, 2.f);
}
nxui::Rect lerpRect(const nxui::Rect& a, const nxui::Rect& b, float t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.width + (b.width - a.width) * t,
            a.height + (b.height - a.height) * t};
}

// Text sizes, measured once: measuring is shaping the text again, and the
// Games page measured every long name letter by letter every frame (it lagged).
nxui::Vec2 measured(nxui::Font& font, const std::string& s) {
    static std::unordered_map<std::string, nxui::Vec2> cache;
    static int language = -1;
    if (language != languageGeneration()) { // another language: other words
        cache.clear();
        language = languageGeneration();
    }
    std::string key = std::to_string(reinterpret_cast<std::uintptr_t>(&font)) + '|' + s;
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    if (cache.size() > 6000) cache.clear();
    return cache[key] = font.measure(tr(s));
}

// Room for text in steps of 16 px: text that slides or grows (the panel's
// details coming in, a card being chosen) was cut, shaped and drawn again at
// every frame, 10 to 200 ms each (perf.log, build 162). In steps, it's mostly
// the text already made.
float textRoom(float maxW) { return std::floor(maxW / 16.f) * 16.f; }

// As much of `text` as fits in maxW (cut between letters, "..." added), remembered.
std::string fit(nxui::Font& font, const std::string& english, float maxW, float scale = 1.f) {
    maxW = textRoom(maxW);
    static std::unordered_map<std::string, std::string> cache;
    static int language = -1;
    if (language != languageGeneration()) {
        cache.clear();
        language = languageGeneration();
    }
    std::string key = std::to_string(reinterpret_cast<std::uintptr_t>(&font)) + '|' + std::to_string(int(maxW)) + '|'
                    + std::to_string(int(scale * 100.f)) + '|' + english;
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    if (cache.size() > 3000) cache.clear();
    const std::string text = tr(english);
    if (measured(font, text).x * scale <= maxW) return cache[key] = text;
    std::vector<size_t> cuts; // where letters start
    for (size_t i = 1; i < text.size(); ++i)
        if ((static_cast<unsigned char>(text[i]) & 0xC0) != 0x80) cuts.push_back(i);
    size_t lo = 0, hi = cuts.size(); // the longest start that fits
    while (lo < hi) {
        const size_t mid = (lo + hi + 1) / 2;
        if (measured(font, text.substr(0, cuts[mid - 1]) + "...").x * scale <= maxW) lo = mid;
        else hi = mid - 1;
    }
    return cache[key] = (lo == 0 ? std::string() : text.substr(0, cuts[lo - 1])) + "...";
}

// The scale (down to minScale) that fits `text` in maxW: long names shrink a
// little before they're cut.
float fitScale(nxui::Font& font, const std::string& text, float maxW, float minScale = 0.78f) {
    const float w = measured(font, text).x;
    maxW = textRoom(maxW);
    return w <= maxW ? 1.f : std::max(minScale, std::floor(maxW / w * 50.f) / 50.f); // (in steps too)
}

// Text drawn with its middle at y.
void textMid(nxui::Renderer& r, nxui::Font& font, const std::string& english, float x, float y, const nxui::Color& c,
             float scale = 1.f) {
    const std::string s = tr(english);
    r.drawText(s, {x, y - measured(font, s.empty() ? std::string("A") : s).y * scale * 0.5f}, &font, c, scale);
}

// Discord's emoji marks (4-byte letters past U+F0000) aren't letters here.
std::string plain(std::string s) {
    for (size_t i = 0; i < s.size(); ++i)
        if (static_cast<unsigned char>(s[i]) >= 0xF3) s.erase(i--, 4);
    return s;
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string playTime(std::uint64_t seconds) {
    const std::uint64_t m = seconds / 60, h = m / 60;
    if (m == 0) return seconds ? tr("<1m") : trf("{m}m", {"0"});
    if (h == 0) return trf("{m}m", {std::to_string(m)});
    if (h >= 100 || m % 60 == 0) return trf("{h}h", {std::to_string(h)});
    return trf("{h}h {m}m", {std::to_string(h), std::to_string(m % 60)});
}

std::string lastPlayed(std::uint64_t at) {
    if (at == 0) return tr("Never played");
    const std::uint64_t now = static_cast<std::uint64_t>(std::time(nullptr));
    const std::uint64_t s = now > at ? now - at : 0;
    auto ago = [](std::uint64_t n, const char* one, const char* many) { return trf(n == 1 ? one : many, {std::to_string(n)}); };
    if (s < 60) return tr("Last played just now");
    if (s < 3600) return ago(s / 60, "Last played {n} minute ago", "Last played {n} minutes ago");
    if (s < 86400) return ago(s / 3600, "Last played {n} hour ago", "Last played {n} hours ago");
    if (s < 30 * 86400) return ago(s / 86400, "Last played {n} day ago", "Last played {n} days ago");
    TimeCalendarTime t{};
    TimeCalendarAdditionalInfo info{};
    if (R_FAILED(timeToCalendarTimeWithMyRule(at, &t, &info))) return tr("Last played a while ago");
    static const char* const kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                          "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    return trf("Last played {date}",
               {trf("{day} {month} {year}", {std::to_string(t.day), tr(kMonths[(t.month + 11) % 12]), std::to_string(t.year)})});
}

// Halves a picture until it's at most maxW wide (a softer, cheaper texture).
// A picture drawn to fill `dst`, cropped to its shape. trimTop / trimBottom:
// fractions left out first; zoom / panX / panY: a slow drift (the background).
void drawCover(nxui::Renderer& r, const nxui::Texture* tex, const nxui::Rect& dst, float radius, const nxui::Color& tint,
               float trimTop = 0.f, float trimBottom = 0.f, float zoom = 1.f, float panX = 0.f, float panY = 0.f) {
    const float tw = static_cast<float>(tex->width());
    const float top = static_cast<float>(tex->height()) * trimTop;
    const float th = static_cast<float>(tex->height()) * (1.f - trimTop - trimBottom);
    const float scale = std::max(dst.width / tw, dst.height / th) * zoom;
    const float sw = dst.width / scale, sh = dst.height / scale;
    const nxui::Rect src{(tw - sw) * (0.5f + panX), top + (th - sh) * (0.5f + panY), sw, sh};
    if (radius > 0.f) r.drawTextureSubRounded(tex, src, dst, radius, tint);
    else r.drawTextureSub(tex, src, dst, tint);
}

// The companion web app: on or off, and its key (config/CardsNX/companion.json). HOME's daemon
// serves the page on the LAN (port 8765) and checks the key; there is no relay.
constexpr const char* kCompanionFile = "sdmc:/config/CardsNX/companion.json";
std::string companionText() {
    std::ifstream f(kCompanionFile);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
bool companionOn() { return companionText().find("\"enabled\":true") != std::string::npos; }
std::string companionKey() {
    const std::string text = companionText();
    const size_t at = text.find("\"key\":\"");
    return at == std::string::npos || text.size() < at + 7 + 32 ? std::string() : text.substr(at + 7, 32);
}
std::string setCompanion(bool on) { // (a new key the first time) the key
    std::string key = companionKey();
    if (key.size() != 32) {
        unsigned char bytes[16];
        randomGet(bytes, sizeof(bytes));
        key.clear();
        for (unsigned char b : bytes) {
            char hex[3];
            std::snprintf(hex, sizeof(hex), "%02x", b);
            key += hex;
        }
    }
    std::ofstream(kCompanionFile, std::ios::trunc) << "{\"enabled\":" << (on ? "true" : "false") << ",\"key\":\"" << key << "\"}\n";
    return key;
}

// The companion app's changes to the settings: HOME's daemon leaves them in
// config/CardsNX/companion_set.json. Taken into `s` (and saved), then the file goes; true if there were some.
bool takePhoneSettings(Settings& s) {
    constexpr const char* kPhone = "sdmc:/config/CardsNX/companion_set.json";
    const std::string taking = std::string(kPhone) + ".taking"; // (moved first: a change made meanwhile stays for next time)
    if (std::rename(kPhone, taking.c_str()) != 0) return false;
    nlohmann::json j;
    {
        std::ifstream in(taking);
        j = nlohmann::json::parse(in, nullptr, false);
    }
    std::remove(taking.c_str());
    if (!j.is_object()) return false;
    auto num = [&](const char* k, int& v, int lo, int hi) {
        if (j.contains(k) && j[k].is_number_integer()) v = std::clamp(j[k].get<int>(), lo, hi);
    };
    auto flag = [&](const char* k, bool& v) {
        if (j.contains(k) && j[k].is_boolean()) v = j[k].get<bool>();
    };
    num("style", s.style, 0, 3);
    num("layout", s.layout, 0, 1);
    num("accent", s.accent, 0, kAccentCount - 1);
    num("glass", s.glass, 0, 2);
    num("launchStyle", s.launchStyle, 0, 5);
    num("haze", s.haze, 0, 80);
    num("musicVolume", s.musicVolume, 0, 100);
    num("soundVolume", s.soundVolume, 0, 100);
    flag("motion", s.motion);
    flag("bgMotion", s.bgMotion);
    flag("clock24", s.clock24);
    flag("showFree", s.showFree);
    flag("showTemp", s.showTemp);
    flag("music", s.music);
    flag("shuffle", s.shuffle);
    flag("sounds", s.sounds);
    flag("notificationCards", s.notificationCards);
    s.save();
    return true;
}

nxui::Rect scaled(const nxui::Rect& r, float s) {
    const float w = r.width * s, h = r.height * s;
    return {r.x + (r.width - w) * 0.5f, r.y + (r.height - h) * 0.5f, w, h};
}

// Material 3's colours (Settings > Look > Style): hue, saturation, lightness (0..1) and back.
nxui::Color hsl(float h, float s, float l, float a = 1.f) {
    h -= std::floor(h);
    s = clamp01(s);
    l = clamp01(l);
    auto f = [&](float n) {
        const float k = std::fmod(n + h * 12.f, 12.f);
        return l - s * std::min(l, 1.f - l) * std::max(-1.f, std::min({k - 3.f, 9.f - k, 1.f}));
    };
    return nxui::Color(f(0.f), f(8.f), f(4.f), a);
}
void toHsl(const nxui::Color& c, float& h, float& s, float& l) {
    const float hi = std::max({c.r, c.g, c.b}), lo = std::min({c.r, c.g, c.b}), d = hi - lo;
    l = (hi + lo) * 0.5f;
    h = s = 0.f;
    if (d < 1e-4f) return;
    s = d / (1.f - std::abs(2.f * l - 1.f));
    if (hi == c.r) h = std::fmod((c.g - c.b) / d + 6.f, 6.f);
    else if (hi == c.g) h = (c.b - c.r) / d + 2.f;
    else h = (c.r - c.g) / d + 4.f;
    h /= 6.f;
}

// A cover's main colour, Material 3's seed: the hue most of its colourful pixels share (grey,
// black and white ones left out), averaged. a = 0: there's none (a grey cover).
nxui::Color seedOf(const std::uint8_t* rgba, int w, int h) {
    float weight[24] = {}, sum[24][3] = {};
    int seen = 0;
    const int count = w * h, step = std::max(1, count / 2048);
    for (int i = 0; i < count; i += step) {
        const std::uint8_t* p = rgba + static_cast<size_t>(i) * 4;
        const nxui::Color c(p[0] / 255.f, p[1] / 255.f, p[2] / 255.f);
        float hue, sat, light;
        toHsl(c, hue, sat, light);
        ++seen;
        if (sat < 0.25f || light < 0.12f || light > 0.88f) continue;
        const int bin = std::min(23, static_cast<int>(hue * 24.f));
        const float k = sat * (1.f - std::abs(light - 0.5f));
        weight[bin] += k;
        sum[bin][0] += c.r * k;
        sum[bin][1] += c.g * k;
        sum[bin][2] += c.b * k;
    }
    int best = 0;
    float bestAround = 0.f;
    for (int b = 0; b < 24; ++b) {
        const float around = weight[b] + 0.5f * (weight[(b + 23) % 24] + weight[(b + 1) % 24]);
        if (around > bestAround) {
            bestAround = around;
            best = b;
        }
    }
    if (seen == 0 || weight[best] < 0.04f * static_cast<float>(seen)) return nxui::Color(0.f, 0.f, 0.f, 0.f);
    return nxui::Color(sum[best][0] / weight[best], sum[best][1] / weight[best], sum[best][2] / weight[best], 1.f);
}

// Material 3 Expressive's soft shapes: a circle with `lobes` gentle bumps ("sunny", "cookie").
void drawBumpy(nxui::Renderer& r, float cx, float cy, float radius, int lobes, float depth, const nxui::Color& c,
               float turn = 0.f) { // turn: radians, so it can spin slowly
    constexpr int kSteps = 96;
    nxui::Vec2 prev{};
    for (int i = 0; i <= kSteps; ++i) {
        const float t = 6.28318f * static_cast<float>(i) / kSteps;
        const float rr = radius * (1.f - depth + depth * std::cos(static_cast<float>(lobes) * (t - turn)));
        const nxui::Vec2 p{cx + rr * std::sin(t), cy - rr * std::cos(t)};
        if (i) r.drawTriangle({cx, cy}, prev, p, c);
        prev = p;
    }
}

// One button of a Material 3 connected group: fully round at the group's ends, a little inside.
void drawSegment(nxui::Renderer& r, const nxui::Rect& b, const nxui::Color& c, bool first, bool last, float inner) {
    const float outer = b.height * 0.5f;
    if (first == last) {
        r.drawRoundedRect(b, c, first ? outer : inner);
        return;
    }
    const float half = std::round(b.x + b.width * 0.5f) - b.x;
    r.pushClipRect({b.x, b.y, half, b.height});
    r.drawRoundedRect(b, c, first ? outer : inner);
    r.popClipRect();
    r.pushClipRect({b.x + half, b.y, b.width - half, b.height});
    r.drawRoundedRect(b, c, last ? outer : inner);
    r.popClipRect();
}

// The ring around the chosen card: on it, or (Material 3) right outside it.
void cardRing(nxui::Renderer& r, const nxui::Rect& card, const nxui::Color& c, bool m3) {
    if (m3) r.drawRoundedRectOutline({card.x - 4.f, card.y - 4.f, card.width + 8.f, card.height + 8.f}, c, kCardRadius + 4.f, 4.f);
    else r.drawRoundedRectOutline(card, c, kCardRadius, 3.5f);
}

// A glass card's picture in the square where its icon goes: an icon fills it;
// a wide one (an eShop banner) keeps its shape, `most` wide, centred on it.
nxui::Rect faceRect(const nxui::Texture* tex, const nxui::Rect& square, float most) {
    const float aspect = static_cast<float>(tex->width()) / static_cast<float>(std::max(1, tex->height()));
    if (aspect < 1.2f) return square;
    const float h = most / aspect;
    return {square.x + (square.width - most) * 0.5f, square.y + (square.height - h) * 0.5f, most, h};
}

// Settings' sections: each icon on a tile of its own colour.
nxui::Color sectionTint(const char* icon) {
    struct Tint {
        const char* icon;
        float r, g, b;
    };
    static const Tint kTints[] = {
        {"home", 0.20f, 0.56f, 1.00f}, {"gear", 0.69f, 0.32f, 0.87f},  {"moon", 0.35f, 0.34f, 0.84f},
        {"music", 1.00f, 0.27f, 0.36f}, {"wifi", 0.19f, 0.69f, 0.78f}, {"bluetooth", 0.00f, 0.48f, 1.00f},
        {"power", 0.56f, 0.56f, 0.60f}, {"tag", 0.20f, 0.78f, 0.35f},  {"sort", 1.00f, 0.58f, 0.00f},
        {"download", 0.20f, 0.56f, 1.00f}, {"copy", 0.19f, 0.69f, 0.78f},
    };
    for (const Tint& t : kTints)
        if (std::strcmp(t.icon, icon) == 0) return nxui::Color(t.r, t.g, t.b, 1.f);
    return nxui::Color(0.39f, 0.40f, 0.45f, 1.f);
}

// A chevron: ">" (dir 1) or "<" (dir -1).
void chevron(nxui::Renderer& r, float cx, float cy, float size, const nxui::Color& c, float dir = 1.f) {
    const float h = size * 0.25f * dir, v = size * 0.5f;
    r.drawLine({cx - h, cy - v}, {cx + h, cy}, c, 2.5f);
    r.drawLine({cx + h, cy}, {cx - h, cy + v}, c, 2.5f);
}

// Text broken into lines of at most maxW (at spaces, else between letters:
// Japanese and Chinese have none; newlines kept).
std::vector<std::string> wrap(nxui::Font& font, const std::string& english, float maxW) {
    const std::string text = tr(english);
    std::vector<std::string> out;
    size_t start = 0;
    for (;;) {
        const size_t end = text.find('\n', start);
        const std::string para = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
        std::string line;
        for (size_t i = 0; i <= para.size();) {
            size_t sp = para.find(' ', i);
            if (sp == std::string::npos) sp = para.size();
            const std::string word = para.substr(i, sp - i);
            const std::string trial = line.empty() ? word : line + " " + word;
            if (!line.empty() && font.measure(trial).x > maxW) {
                out.push_back(line);
                line = word;
            } else {
                line = trial;
            }
            while (measured(font, line).x > maxW) { // a word longer than a line
                std::vector<size_t> cuts;           // where letters start
                for (size_t k = 1; k < line.size(); ++k)
                    if ((static_cast<unsigned char>(line[k]) & 0xC0) != 0x80) cuts.push_back(k);
                size_t lo = 0, hi = cuts.size(); // the most letters that fit
                while (lo < hi) {
                    const size_t mid = (lo + hi + 1) / 2;
                    if (measured(font, line.substr(0, cuts[mid - 1])).x <= maxW) lo = mid;
                    else hi = mid - 1;
                }
                if (lo == 0) break;
                out.push_back(line.substr(0, cuts[lo - 1]));
                line.erase(0, cuts[lo - 1]);
            }
            i = sp + 1;
        }
        out.push_back(line);
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return out;
}

float ticksMs(std::uint64_t ticks) { return static_cast<float>(armTicksToNs(ticks)) / 1e6f; }

// A background job's thread: off the screen's core and below it (std::async
// threads start on core 0 at the screen's own priority, and took its frames).
void offScreenCore() {
    nxui::moveToWorkerCores();
    svcSetThreadPriority(CUR_THREAD_HANDLE, 0x3B);
}

// "v1.2.3" for a version; "" for one that isn't a number (a release called
// "latest": it read "vlatest").
std::string versionName(const std::string& v) {
    if (std::none_of(v.begin(), v.end(), [](unsigned char c) { return std::isdigit(c); })) return {};
    return v[0] == 'v' || v[0] == 'V' ? v : "v" + v;
}

const MediaApp* mediaAppOf(const std::string& name, const std::string& path) {
    std::string n = name, p = path;
    for (char& c : n) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (char& c : p) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (const MediaApp& m : kMediaApps)
        for (const char* k : m.keys)
            if (k && (n.find(k) != std::string::npos || p.find(k) != std::string::npos)) return &m;
    return nullptr;
}

bool parseUid(const std::string& hex, AccountUidLike& out) {
    if (hex.size() != 32) return false;
    out.uid[0] = std::strtoull(hex.substr(0, 16).c_str(), nullptr, 16);
    out.uid[1] = std::strtoull(hex.substr(16).c_str(), nullptr, 16);
    return out.uid[0] || out.uid[1];
}

// Popup sizes: at most kPopupRows rows show (more scroll with the choice).
constexpr size_t kPopupRows = 9, kMusicPopupRows = 7;
void popupGeometry(size_t rows, nxui::Rect& box, float& rowH, bool music) {
    const float w = music ? 800.f : 600.f;
    rows = std::min(rows, music ? kMusicPopupRows : kPopupRows);
    rowH = std::min(music ? 72.f : 56.f, (650.f - 84.f - 44.f) / static_cast<float>(std::max<size_t>(1, rows)));
    const float h = 84.f + 44.f + rowH * static_cast<float>(rows); // (44: the buttons' hints at its foot)
    box = {(1280.f - w) * 0.5f, (720.f - h) * 0.5f, w, h};
}

// The first row shown: the chosen one kept in the middle when they don't all fit.
size_t popupTop(size_t rows, int chosen, size_t visibleRows) {
    if (rows <= visibleRows) return 0;
    return static_cast<size_t>(std::clamp(chosen - static_cast<int>(visibleRows / 2), 0, static_cast<int>(rows - visibleRows)));
}

// Quick Settings: the panel on the right and where its parts sit in it.
constexpr float kQuickW = 460.f, kQuickH = 700.f, kQuickY = 10.f, kQuickPad = 18.f;
constexpr float kQStatusY = 58.f, kQStatusH = 58.f, kQPlayerY = 126.f, kQPlayerH = 150.f;
constexpr float kQSliderY[3] = {286.f, 342.f, 398.f}, kQSliderH = 50.f;
constexpr float kQToggleY[3] = {456.f, 500.f, 544.f}, kQToggleH = 40.f, kQPowerY = 594.f, kQPowerH = 96.f;
constexpr int kQPlayerButtons = 6, kQPowerButtons = 4;

nxui::Rect quickPanel(float slide) { return {1280.f - 20.f - kQuickW + slide, kQuickY, kQuickW, kQuickH}; }
float quickInnerW() { return kQuickW - kQuickPad * 2.f; }
// The player's buttons: prev, play / pause, next, repeat, shuffle, playlist.
nxui::Vec2 quickPlayerButton(const nxui::Rect& p, int i) {
    const float step = quickInnerW() / kQPlayerButtons;
    return {p.x + kQuickPad + step * (static_cast<float>(i) + 0.5f), p.y + kQPlayerY + 84.f};
}
nxui::Rect quickPowerButton(const nxui::Rect& p, int i) {
    const float w = (quickInnerW() - 8.f * (kQPowerButtons - 1)) / kQPowerButtons;
    return {p.x + kQuickPad + (w + 8.f) * static_cast<float>(i), p.y + kQPowerY, w, kQPowerH};
}
nxui::Rect quickPlaylist(const nxui::Rect& p, size_t tracks) {
    const float h = std::min(540.f, 64.f + 46.f * static_cast<float>(std::max<size_t>(1, tracks)));
    return {p.x - 312.f, p.y + kQPlayerY, 300.f, h};
}
std::string clockText(float seconds) {
    const int s = std::max(0, static_cast<int>(seconds));
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%d:%02d", s / 60, s % 60);
    return buf;
}

#ifdef SWITCHU_MENU
constexpr const char* kNewsReadPath = "sdmc:/config/CardsNX/news_read.txt"; // shared with HomeNX's HOME
#endif

} // namespace

// ---------------------------------------------------------------- rows

CardsActivity::MenuItem CardsActivity::action(std::string label, std::function<void()> run, bool danger) {
    MenuItem m;
    m.kind = MenuItem::Action;
    m.label = std::move(label);
    m.run = std::move(run);
    m.danger = danger;
    return m;
}

CardsActivity::MenuItem CardsActivity::toggle(std::string label, std::function<bool()> get, std::function<void()> flip,
                                              std::string detail) {
    MenuItem m;
    m.kind = MenuItem::Toggle;
    m.label = std::move(label);
    m.detail = std::move(detail);
    m.level = [get]() { return get() ? 1.f : 0.f; };
    m.change = [flip](int) { flip(); };
    return m;
}

CardsActivity::MenuItem CardsActivity::choice(std::string label, std::function<std::string()> value,
                                              std::function<void(int)> change, std::string detail) {
    MenuItem m;
    m.kind = MenuItem::Choice;
    m.label = std::move(label);
    m.detail = std::move(detail);
    m.value = std::move(value);
    m.change = std::move(change);
    return m;
}

CardsActivity::MenuItem CardsActivity::slider(std::string label, std::function<int()> get, std::function<void(int)> set,
                                              std::string detail) {
    MenuItem m;
    m.kind = MenuItem::Slider;
    m.label = std::move(label);
    m.detail = std::move(detail);
    m.level = [get]() { return static_cast<float>(get()) / 100.f; };
    m.value = [get]() { return std::to_string(get()) + "%"; };
    m.change = [get, set](int d) { set(std::clamp(get() + d * 10, 0, 100)); };
    return m;
}

CardsActivity::MenuItem CardsActivity::info(std::string label, std::function<std::string()> value) {
    MenuItem m;
    m.kind = MenuItem::Info;
    m.label = std::move(label);
    m.value = std::move(value);
    return m;
}

// ---------------------------------------------------------------- set up

CardsActivity::CardsActivity(std::uint64_t suspendedId, bool appRunning, bool atBoot, bool fromApplet) {
#ifdef SWITCHU_MENU
    m_startSuspended = suspendedId;
    m_startRunning = appRunning;
    m_atBoot = atBoot;
    m_fromApplet = fromApplet;
#else
    (void)suspendedId;
    (void)appRunning;
    (void)atBoot;
    (void)fromApplet;
#endif
}

bool CardsActivity::onCreate() {
    m_perfCreateTick = armGetSystemTick();
    auto& gpu = app().gpu();
    auto& ren = app().renderer();
    ren.setBoxWireframeEnabled(false);
    // (No setIdleThrottle(false) any more: nxui's render tiers draw every frame
    // while something moves (wantsFullRate), and its decorations stop in deep
    // idle, the screen then only drawn when something changes.)

#ifdef SWITCHU_MENU
    pdmqryInitialize(); // play time (HOME's own menu reads it through am)
    nifmInitialize(NifmServiceType_User);
    m_launcher.init({
        [this]() { m_audio.play("hide_modal"); },
        [this]() { app().requestExit(); },
        [this]() { // before sleep / restart / power off: everything on the SD card
            m_settings.save();
            return R_SUCCEEDED(fsdevCommitDevice("sdmc"));
        },
    });
    m_launcher.setStartupStatus(m_startSuspended, m_startRunning);
#endif

    // More room for pictures than HOME has, when this process has it.
    u64 total = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    nxui::GpuDevice::setImageBudget(std::clamp<u64>(total / 4, 64ull << 20, 160ull << 20));

    startStep("build " HOMENX_BUILD);
    startStep("firmware " + std::to_string(HOSVER_MAJOR(hosversionGet())) + "." + std::to_string(HOSVER_MINOR(hosversionGet()))
              + "." + std::to_string(HOSVER_MICRO(hosversionGet())));
    m_settings.load();
    takePhoneSettings(m_settings); // (changed from the companion app while HOME was closed)
    startStep("settings read; language '" + m_settings.language + "'");
    setLanguage(g_safeStart ? std::string("en") : m_settings.language);
    startStep("language table read");
    m_boxArt = m_settings.boxArt;
    m_titleArt = m_settings.titlePics;
    applyTheme();
    m_clock24 = m_settings.clock24;
    if (m_settings.perfLog) { // a new part of the log (the last one kept as perf.old.log once it's big)
        std::error_code ec;
        if (std::filesystem::file_size("sdmc:/config/CardsNX/perf.log", ec) > (512u << 10) && !ec) {
            std::filesystem::remove("sdmc:/config/CardsNX/perf.old.log", ec);
            std::filesystem::rename("sdmc:/config/CardsNX/perf.log", "sdmc:/config/CardsNX/perf.old.log", ec);
        }
        char head[96];
        std::snprintf(head, sizeof(head), "=== CardsNX %s %s ===", HOMENX_BUILD,
#ifdef SWITCHU_MENU
                      m_atBoot ? "(HOME, console start)" : "(HOME, back from a game or applet)"
#else
                      "(app)"
#endif
        );
        perfLine(head);
        std::snprintf(head, sizeof(head), "memory: %llu MB, %llu MB of it for pictures",
                      static_cast<unsigned long long>(total >> 20),
                      static_cast<unsigned long long>(std::clamp<u64>(total / 4, 64ull << 20, 160ull << 20) >> 20));
        perfLine(head);
#ifdef SWITCHU_MENU
        if (m_startRunning || m_startSuspended) { // (the GPU can be slower with one open behind HOME)
            std::snprintf(head, sizeof(head), "a game is open behind HOME (%016llX)",
                          static_cast<unsigned long long>(m_startSuspended));
            perfLine(head);
        }
#endif
    }
    const std::uint64_t tFonts = armGetSystemTick();

    // Names in other scripts (Japanese, Chinese, Korean) from the console's own fonts.
    if (!g_safeStart && R_SUCCEEDED(plInitialize(PlServiceType_User))) {
        for (PlSharedFontType type : {PlSharedFontType_Standard, PlSharedFontType_ChineseSimplified,
                                      PlSharedFontType_ChineseTraditional, PlSharedFontType_KO,
                                      PlSharedFontType_NintendoExt}) {
            PlFontData font{};
            if (R_SUCCEEDED(plGetSharedFontByType(&font, type))) nxui::Font::addFallback(font.address, font.size);
        }
    }
    const std::string fonts = std::string(kAssets) + "fonts/";
    const std::string f5 = fonts + "Inter-500.ttf", f6 = fonts + "Inter-600.ttf", f7 = fonts + "Inter-700.ttf";
    if (!m_fTitle.load(gpu, ren, f7, 30) || !m_fPlay.load(gpu, ren, f7, 24) || !m_fLabel.load(gpu, ren, f6, 22)
        || !m_fPill.load(gpu, ren, f6, 19) || !m_fBody.load(gpu, ren, f5, 17) || !m_fBadge.load(gpu, ren, f7, 15)
        || !m_fCount.load(gpu, ren, f7, 21)) {
        startStep("a font didn't load");
        return false;
    }
    startStep("fonts loaded");
    const std::uint64_t tIcons = armGetSystemTick();
    // The buttons' icons: read and decoded off the screen's thread (a first-draw read
    // from the SD card stuttered every button, and decoding ten of them in the first
    // frame took 100-200 ms on the way back from a game). Uploaded at their first draw.
    m_iconFilesJob = std::async(std::launch::async, []() {
        offScreenCore();
        std::vector<IconPixels> out;
        for (const char* name : {"dots", "sort", "friends", "bell", "gear", "thermo", "tag", "play", "copy", "home",
                                 "power", "music", "news", "discord", "arrows", "wifi", "airplane",
                                 "sun", "speaker", "prev", "next", "pause", "repeat", "shuffle", "playlist",
                                 "moon", "restart", "hekate", "download", "trash", "pad", "nextendo", "bluetooth", "trophy",
                                 "menu", "cube", "store", "playc", "folder", "photo", "check", "history", "az", "trend",
                                 "order", "sdcard", "gamecard", "gamecard-required", "search", "grid", "star"}) {
            std::ifstream in(std::string(kAssets) + "icons/" + name + ".png", std::ios::binary | std::ios::ate);
            if (!in) continue;
            const auto length = in.tellg();
            if (length <= 0) continue;
            std::vector<std::uint8_t> data(static_cast<std::size_t>(length));
            in.seekg(0);
            in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
            IconPixels icon;
            icon.name = name;
            if (std::uint8_t* px = decodePicture(data.data(), static_cast<int>(data.size()), icon.w, icon.h)) {
                icon.rgba.assign(px, px + static_cast<std::size_t>(icon.w) * icon.h * 4);
                stbi_image_free(px);
                shrink(icon.rgba, icon.w, icon.h, 96);
                out.push_back(std::move(icon));
            }
        }
        threadDone();
        return out;
    });

    // The pages: games (and NRO forwarders: splitMedia); homebrew (.nro apps); Nintendo.
    // Last time's lists show at once. Reading every game and .nro takes
    // seconds, so that happens only at console start, when the console says
    // the games changed, or when the lists are half an hour old (on a thread).
    const std::uint64_t tLists = armGetSystemTick();
    const long long nowSec = static_cast<long long>(std::time(nullptr));
#ifdef SWITCHU_MENU
    const bool atBoot = m_atBoot;
#else
    const bool atBoot = false; // the app: only when they're old
#endif
    const bool stale = atBoot || nowSec - m_settings.listsAt > 30 * 60 || nowSec < m_settings.listsAt;
    bool scanned = false;
    if (loadLists(m_pages[kGames], m_pages[kHomebrew])) {
        loadHomebrewPlaytime(m_pages[kHomebrew]);
        // Old lists: the games are read again (the console's lists, quick: what was played
        // since); the .nro files only when their paths changed, in the first look for new
        // software: reading all of them at start took 22 s and froze HOME. Both once the
        // opening is over (4 s): on the way back from a game every system call in the first
        // seconds shows as a stall when the frame is shown.
        m_changesChecks = 5;
        m_listsStale = stale;
        m_changesIn = 4.f;
    } else { // the very first time: read them now
        startStep("first time: reading the games");
        Lists l = readAllLists(g_safeStart);
        m_pages[kGames] = std::move(l.games);
        m_pages[kHomebrew] = std::move(l.homebrew);
        saveLists(m_pages[kGames], homebrewToSave());
        m_settings.listsAt = nowSec;
        m_settings.titles = l.titles;
        m_settings.nroHash = l.nroHash;
        scanned = true;
    }
    if (g_safeStart) { // (no scan for new software behind it either)
        m_listsStale = false;
        m_changesIn = 1e9f;
    }
    startStep("lists ready: " + std::to_string(m_pages[kGames].size()) + " games, " + std::to_string(m_pages[kHomebrew].size()) + " homebrew");
    dropHidden(m_pages[kGames]);
    dropHidden(m_pages[kHomebrew]);
    splitMedia();
    m_pages[kNintendo] = listSystem();
    applyNames();
    applyOrder(kHomebrew);
    applyOrder(kNintendo);
    rebuildCustomPages();
    if (m_settings.startedFresh)
        say(listBackups().empty()
                ? "Your settings file was damaged, so CardsNX started fresh. The old one is config/CardsNX/settings.json.bad."
                : "Your settings file was damaged, so CardsNX started fresh. Put a backup back in Settings > About > Backups.");
    else
        autoBackup();
    applyGridLayout();
    askGenres(); // the eShop's facts for every game, once each (kept): genres, the details panel

    // You: the one chosen in the pill, else the last account that played, else the first.
    AccountUidLike chosen;
    AccountUid last{};
    if (parseUid(m_settings.user, chosen)) { // still on the console?
        AccountUid uids[8] = {};
        s32 count = 0;
        bool exists = false;
        if (R_SUCCEEDED(accountListAllUsers(uids, 8, &count)))
            for (s32 i = 0; i < count; ++i)
                exists |= uids[i].uid[0] == chosen.uid[0] && uids[i].uid[1] == chosen.uid[1];
        if (!exists) chosen = AccountUidLike{};
    }
    if (!chosen.uid[0] && !chosen.uid[1] && R_SUCCEEDED(accountGetLastOpenedUser(&last)) && accountUidIsValid(&last)) {
        chosen.uid[0] = last.uid[0];
        chosen.uid[1] = last.uid[1];
    }
    if (!chosen.uid[0] && !chosen.uid[1]) {
        AccountUid uids[8] = {};
        s32 count = 0;
        if (R_SUCCEEDED(accountListAllUsers(uids, 8, &count)) && count > 0) {
            chosen.uid[0] = uids[0].uid[0];
            chosen.uid[1] = uids[0].uid[1];
        }
    }
    m_user = chosen;
    startStep("user chosen");
    const std::uint64_t tRest = armGetSystemTick();

    m_unread = notifications::unreadCount();
    m_key = steamGridDbKey();
    loadWallpaper();
    startStep("wallpaper asked for");

    m_painter = std::make_shared<Painter>([this](nxui::Renderer& r) { draw(r); });
    rootBox().addChild(m_painter);

#ifdef SWITCHU_MENU
    if (m_startSuspended || m_startRunning) m_introFor = 0.35f; // back from a game: quicker
#endif

    // Always the first card on the list, in the sort you chose (it was put back to Title here
    // at every start, so Last Played never stuck).
    m_page = firstShownPage(); // the first page in your order (that isn't hidden)
    takeSwitchUOrder();
    sortGames(m_settings.sort, false);
    for (int& s : m_sels) s = 0;
    m_scroll = 0.f;
#ifdef SWITCHU_MENU
    // Back from a game (not at boot): the game you were playing is chosen.
    if (!m_atBoot) {
        // The game open now, else the last thing started from here. An .nro runs in
        // a game's place (its host), so when the last thing was an .nro, it's the .nro.
        const std::uint64_t last = std::strtoull(m_settings.lastGame.c_str(), nullptr, 16);
        const bool lastWasNro = (last >> 56) == 0xFF;
        m_backTo = m_startSuspended && !lastWasNro ? m_startSuspended : last;
        if (m_backTo) selectById(m_backTo);
        // Its play time now (the rest of the lists stay as they were): asked on a thread and
        // put in by takeBackStats, at the latest when the game's still frame lets go. With
        // the game open behind HOME, pdm's answer held the first frame ~95 ms.
        bool isGame = false;
        for (const auto& page : m_pages)
            for (const Game& g : page) isGame |= m_backTo && g.id == m_backTo && g.path.empty() && g.action.empty();
        if (isGame) {
            const std::uint64_t id = m_backTo;
            const AccountUidLike who = m_user;
            try { // (no thread to be had: its play time stays as it was, HOME still starts)
                m_backStatsJob = std::async(std::launch::async, [id, who]() {
                    nxui::moveToWorkerCores(); // (at the screen's priority: it's waited for)
                    BackStats out;
                    out.id = id;
                    const std::uint64_t t0 = armGetSystemTick();
                    out.ok = playStatistics(id, who, out.st);
                    out.ms = ticksMs(armGetSystemTick() - t0);
                    return out;
                });
            } catch (const std::system_error&) {
                m_backStatsJob = {};
            }
        }
    }
#endif
    m_pictureScale = std::max(1.f, app().gpu().scale()); // (before the workers read it)
    // Three picture threads: five at once kept the SD card too busy (HOME froze).
    for (int i = 0; i < 3; ++i)
        m_threads.emplace_back([this, i]() {
            try {
                worker(i);
            } catch (const std::exception& e) { // (uncaught, it would have ended HOME)
                startStep(std::string("picture thread stopped: ") + e.what());
            }
        });
    if (m_settings.perfLog) m_threads.emplace_back([this]() {
        try {
            watchdog();
        } catch (const std::exception&) {
        }
    });
    startStep("threads started");
    wantArt();
    // Every game's very small cover, read and decoded off the screen's thread
    // while HOME starts (a few KB each, all together one card transaction):
    // each card shows its cover at once, the full one fades in over it.
    std::vector<std::uint64_t> thumbIds;
    for (const Game& g : games()) thumbIds.push_back(g.id);
    m_thumbsJob = std::async(std::launch::async, [thumbIds]() {
        offScreenCore();
        std::vector<ThumbPixels> out;
        for (std::uint64_t id : thumbIds) {
            int w = 0, h = 0;
            ArtKind kind = ArtKind::Grid;
            std::vector<std::uint8_t> rgba;
            // (not an eShop banner's: that card is glass, see glassCard)
            if (readShown(thumbPath(id), rgba, w, h, kind) && kind != ArtKind::Banner)
                out.push_back({id, std::move(rgba), w, h, kind});
        }
        threadDone();
        return out;
    });
    m_retryIn = 1.2f; // the shelf is covered by degrees, starting right away
    m_intro = m_settings.motion ? 0.f : 1.f; // the cards rise in (the game's picture lets go first: see onUpdate)
#ifdef SWITCHU_MENU
    if (switchu::lock_screen::startLocked(m_atBoot, m_wakeStart, m_settings.lockScreen)) {
        lock();
        if (m_wakeStart) m_lockIn = 1.f; // the first wake frame must fully cover HOME
    }
    if (m_settings.sheetBack >= 0) { // Nintendo's screen was opened in Settings: back there, not on the cards
        if (m_fromApplet) {
            m_reopenSec = m_settings.sheetBack;
            m_reopenRow = m_settings.sheetBackRow;
            m_intro = 1.f;
        }
        m_settings.sheetBack = -1;
        m_settings.save();
    }
    if (!m_startSuspended && !m_startRunning) { // nothing's open, so no homebrew was left open
        m_settings.hbPath.clear();
        m_settings.hbHost.clear();
    }
    syncHomebrewFlag();
    syncPopupsFlag();
#endif
    const std::uint64_t tEnd = armGetSystemTick();
    char line[200];
    std::snprintf(line, sizeof(line),
                  "start: setup %.0f ms, fonts %.0f, icons %.0f, lists %.0f (%s), the rest %.0f; %.0f ms in all",
                  ticksMs(tFonts - m_perfCreateTick), ticksMs(tIcons - tFonts), ticksMs(tLists - tIcons),
                  ticksMs(tRest - tLists), scanned ? "read now" : stale ? "saved; reading on a thread" : "saved",
                  ticksMs(tEnd - tRest), ticksMs(tEnd - m_perfCreateTick));
    perfLine(line);
    startStep("created");
#ifdef SWITCHU_MENU
    if (m_atBoot) {
        constexpr const char *warningPath = "sdmc:/config/CardsNX/home-memory-warning.txt";
        std::ifstream warning(warningPath);
        std::uint64_t freeBytes = 0, requiredBytes = 0;
        if (warning >> freeBytes >> requiredBytes) {
            m_bootMemoryWarning = true;
            MenuItem headroom = info("Measured HOME memory", [freeBytes, requiredBytes]() {
                return std::to_string(freeBytes >> 20) + " MiB free / " +
                       std::to_string(requiredBytes >> 20) + " MiB required";
            });
            headroom.detail = "HomeNX could not reserve its measured minimum at startup.";
            MenuItem advice = info("What to do", []() {
                return std::string("Disable optional Atmosphere sysmodules at boot, then restart.");
            });
            advice.detail = "HomeNX measures the HOME resource pool; it cannot attribute memory to individual modules.";
            MenuItem proceed = action("Continue to HOME", [this, warningPath]() {
                m_bootMemoryWarning = false;
                std::remove(warningPath);
                closePopup();
            });
            proceed.stay = true;
            openMenu("Low HOME memory", {std::move(headroom), std::move(advice), std::move(proceed)});
        }
    }
#endif
    return true;
}

CardsActivity::Lists CardsActivity::readAllLists(bool gamesOnly, std::uint64_t knownNroHash) {
    const std::uint64_t t0 = armGetSystemTick();
    Lists l;
    l.gamesOnly = gamesOnly;
    std::vector<Game> titles = listGames();
    l.titles = static_cast<int>(titles.size());
    for (Game& g : titles) (g.homebrew ? l.homebrew : l.games).push_back(std::move(g));
    if (gamesOnly) {
        l.ms = ticksMs(armGetSystemTick() - t0);
        return l;
    }
    l.nroHash = homebrewHash();
    if (knownNroHash && l.nroHash == knownNroHash) { // the same .nro files: not opened again
        l.gamesOnly = true;                         // (75 of them took 7.7 s of SD reads, HOME stalling)
        l.ms = ticksMs(armGetSystemTick() - t0);
        return l;
    }
    std::vector<Game> nros = listHomebrew();
    l.homebrew.insert(l.homebrew.begin(), std::make_move_iterator(nros.begin()), std::make_move_iterator(nros.end()));
    for (size_t i = 0; i < l.homebrew.size(); ++i) l.homebrew[i].order = static_cast<int>(i);
    l.ms = ticksMs(armGetSystemTick() - t0);
    return l;
}

void CardsActivity::startListRefresh(bool gamesOnly) {
    if (m_listJob.valid()) return;
    const std::uint64_t known = m_settings.nroHash;
    m_listJob = std::async(std::launch::async, [gamesOnly, known]() {
        offScreenCore(); // this thread only (never the screen's)
        return readAllLists(gamesOnly, known);
    });
}

float CardsActivity::sinceStartMs() const { return ticksMs(armGetSystemTick() - m_perfCreateTick); }

void CardsActivity::perfLine(const std::string& line) {
    if (!m_settings.perfLog) return;
    char head[24];
    std::snprintf(head, sizeof(head), "[%8.1f s] ", sinceStartMs() / 1000.f);
    std::lock_guard<std::mutex> lk(m_mu);
    if (m_perfOut.size() < (128u << 10)) m_perfOut += head + line + "\n";
}

void CardsActivity::onDestroy() {
    if (m_gm) m_gm->cancel = true; // (a game's music being copied: stops after the song it's on)
    if (m_gmThread.joinable()) m_gmThread.join();
    m_gmFiles.reset();
    m_jobsStop = true; // the network jobs stop early: closing must not wait them out
    {
        std::lock_guard<std::mutex> lk(m_mu);
        m_quit = true;
        m_jobs.clear();
        m_idleJobs.clear();
    }
    m_cv.notify_all();
    for (std::thread& t : m_threads)
        if (t.joinable()) t.join();
    if (m_browserJob.valid()) m_browserJob.wait();
    if (m_getJob.valid()) m_getJob.wait();
    if (m_listJob.valid()) m_listJob.wait();
    if (m_gameCardJob.valid()) m_gameCardJob.wait();
    if (m_factsJob.valid()) m_factsJob.wait();
    if (m_sdTestJob.valid()) m_sdTestJob.wait(); // (it stops early: m_jobsStop)
    if (m_changesJob.valid()) m_changesJob.wait();
    if (m_avatarJob.valid()) m_avatarJob.wait();
    if (m_wallJob.valid()) m_wallJob.wait();
    if (m_lockJob.valid()) m_lockJob.wait();
    if (m_storageJob.valid()) m_storageJob.wait();
    if (m_storageReadJob.valid()) m_storageReadJob.wait();
    if (m_statsJob.valid()) m_statsJob.wait();
    if (m_backStatsJob.valid()) m_backStatsJob.wait();
    if (m_achJob.valid()) m_achJob.wait();
    if (m_searchJob.valid()) m_searchJob.wait();
    if (m_galleryJob.valid()) m_galleryJob.wait();
    if (m_updatesJob.valid()) m_updatesJob.wait();
    if (m_nroUpdateJob.valid()) m_nroUpdateJob.wait();
    if (!m_perfOut.empty()) {
        std::error_code ec;
        std::filesystem::create_directories("sdmc:/config/CardsNX", ec);
        std::ofstream("sdmc:/config/CardsNX/perf.log", std::ios::app) << m_perfOut;
    }
    if (m_deleteJob.valid()) m_deleteJob.wait();
    m_saveAllStop = true;
    if (m_saveAllJob.valid()) m_saveAllJob.wait();
    if (m_nxGetJob.valid()) m_nxGetJob.wait();
    if (m_pickJob.valid()) m_pickJob.wait();
    if (m_pickSave.valid()) m_pickSave.wait();
    if (m_netTest) m_netTest->stop = true;
    if (m_netTestJob.valid()) m_netTestJob.wait();
    if (m_findJob.valid()) m_findJob.wait();
    stopAudioScan();
#ifdef SWITCHU_MENU
    if (!m_startedOk) {
        std::error_code ec;
        std::filesystem::remove(kCardsStarting, ec); // (it closed as it should)
    }
    m_switubeCoverCancel = true;
    if (m_switubeCoverJob.valid()) m_switubeCoverJob.wait();
    m_switube.stop();
    stopPairing();
    if (m_friendCodeJob.valid()) m_friendCodeJob.wait();
    if (m_keyCheckJob.valid()) m_keyCheckJob.wait();
    if (m_reportJob.valid()) m_reportJob.wait();
    if (m_newsJob.valid()) m_newsJob.wait();
    if (m_updateJob.valid()) m_updateJob.wait();
    // Discord's threads use the sockets: they stop before the sockets go.
    m_discord.shutdown();
    if (!m_discord.lingering()) themeshop::http::shutdown();
    switchu::menu::smi_cmd::menuClosing();
    nifmExit();
    pdmqryExit();
#endif
    if (m_netUp) stopNetwork();
    m_settings.save();
    flushWrites();
    m_audio.stop();
}

nxui::Widget* CardsActivity::focusRoot() {
#ifdef SWITCHU_MENU
    if (m_textEntry && m_textEntry->isActive()) return m_textEntry.get();
    if (m_discordPanel && m_discordPanel->isActive()) return m_discordPanel.get();
    if (m_social && m_social->isActive()) return m_social.get();
    if (m_padTest && m_padTest->isActive()) return m_padTest.get();
#endif
    return nullptr;
}

void CardsActivity::pictureArrived() {
    m_pictureInAt = m_time;
    app().requestRedraw();
}

// nxui's render tiers: every frame is drawn while one of these moves on its
// own. What follows a press is covered anyway (a few seconds of full rate after
// any input); this is what moves without one: the opening and the return from
// a game, a picture fading in, a notice, the lock screen coming or going...
bool CardsActivity::wantsFullRate() const {
    if (m_leaving || m_returnTex || m_moving || m_dragging || m_musicVolDrag) return true;
    // The channel screen: its zoom and slide, and the disc while it turns (else, a few
    // seconds after the last press, the frames thin out and the disc stutters).
    if (m_chanOpen ? m_chanIn < 1.f || m_chanSwap < 1.f || m_settings.channelDisc : m_chanIn > 0.f) return true;
    if (m_wakeStart && m_wakePresentedFrames < 3) return true; // (LockFramePresented counts real frames)
    for (float v : {m_intro, m_pageIn, m_detailIn, m_sheen, m_menuIn, m_taskIn, m_logIn, m_pressT, m_bgFade,
                    m_sheetIn, m_sheetRowsIn, m_quickIn, m_powerIn, m_dotsIn, m_optIn, m_optLevelIn, m_pickIn, m_musicIn,
                    m_quickListIn})
        if (v < 1.f) return true;
    if (m_optOut > 0.f || m_menuOut > 0.f) return true; // (closing: they fade down to 0)
    const float target = static_cast<float>(m_sels[m_page]);
    if (m_scroll != target) return true;
    if (m_locked && (m_lockIn < 1.f || m_unlockT >= 0.f)) return true;
    if (m_introOpen && m_introIn < 1.f) return true;
    if (m_time - m_pictureInAt < 0.4f) return true; // cards fade in 0.35 s, thumbnails 0.2 s
    if (!m_notice.title.empty()) return true;       // it slides in, counts down and fades
    if (m_messageFor > 0.f) return true;
    if (m_musicOpen && (switubeOn() || spotifyOn() ? m_sp.playing : m_settings.music && !m_audio.paused()))
        return true; // the spectrum and the spinning record follow the music
#ifdef SWITCHU_MENU
    if (m_newsIn < 1.f || m_newsDragging) return true;
    if ((m_textEntry && m_textEntry->isActive()) || (m_discordPanel && m_discordPanel->isActive())
        || (m_social && m_social->isActive()) || (m_padTest && m_padTest->isActive()))
        return true; // HomeNX's screens: their own animations
#endif
    return false;
}

void CardsActivity::refreshStatusNow() {
    m_statusNow = true;
    m_cv.notify_all();
}

void CardsActivity::onIdleDeep(bool deep) {
    m_deepIdleNow = deep; // (the workers skip Nextendo's counts meanwhile)
    if (!deep && m_changesIn > 5.f) m_changesIn = 5.f; // back: look for installs soon
}

// Deep idle (only drawn on request, the decorations still) is not for what
// changes by itself without saying so: a countdown, a scan, a transfer.
bool CardsActivity::supportsDeepIdle() const {
    // (USB file transfer left on with no cable: it only waits for one, and
    // kept HOME out of deep idle for as long as it stayed on. The cable
    // coming is drawn through m_mtpShown.)
    const bool mtpBusy = m_mtp.on() && m_mtp.state() != Mtp::State::Waiting;
    if (m_btScanning || m_storageJob.valid() || m_sdTestJob.valid() || mtpBusy) return false;
#ifdef SWITCHU_MENU
    if (m_update.load() == static_cast<int>(Update::Installing)) return false; // HomeNX's update: its bar
    if (m_pairing) return false;
#endif
    return true;
}

const Game* CardsActivity::current() {
    auto& g = games();
    return g.empty() ? nullptr : &g[(size_t)std::clamp(sel(), 0, static_cast<int>(g.size()) - 1)];
}

void CardsActivity::applyTheme() {
    m_theme = nxui::Theme::dark();
    if (m3()) { // Material 3 / Soft / Snow: solid surfaces, no glass edge, its colours
        m_theme.panelBase = m_m3.surfaceC.withAlpha(1.f);
        m_theme.panelBorder = nxui::Color(0.f, 0.f, 0.f, 0.f);
        m_theme.panelHighlight = nxui::Color(0.f, 0.f, 0.f, 0.f);
        m_theme.iconDefault = m_m3.surfaceHigh;
        m_theme.cursorNormal = m_m3.primary;
        m_theme.cursorGlow = m_m3.primary.withAlpha(0.12f);
        m_theme.textPrimary = m_m3.onSurface;
        m_theme.textSecondary = m_m3.onSurfaceVar;
        m_theme.panelCornerRadius = 28.f;
        m_theme.cellCornerRadius = 16.f;
#ifdef SWITCHU_MENU
        if (m_social) m_social->setFrosted(false);
#endif
        return;
    }
#ifdef SWITCHU_MENU
    if (m_social) m_social->setFrosted(true);
#endif
    m_theme.panelBase = nxui::Color(0.08f, 0.09f, 0.13f, 0.86f);
    m_theme.panelBorder = nxui::Color(1.f, 1.f, 1.f, 0.16f);
    m_theme.panelHighlight = nxui::Color(1.f, 1.f, 1.f, 0.05f);
    m_theme.iconDefault = nxui::Color(1.f, 1.f, 1.f, 0.06f);
    m_theme.cursorNormal = accent(1.f);
    m_theme.cursorGlow = accent(0.12f);
    m_theme.textPrimary = kWhite;
    m_theme.textSecondary = kMuted;
}

nxui::Color CardsActivity::gridCursor(float a) const {
    const int mode = m_settings.gridCursorColour;
    if (mode == 1 || (mode == 0 && m_settings.accent == 0)) return kSuCursor.withAlpha(a);
    return accent(a);
}

// Settings > Grid view > Layout: columns and rows, the tiles sized to fit and
// the whole centred where SwitchU's 5x3 is.
void CardsActivity::applyGridLayout() {
    struct L { int cols, rows; float cell, padX, padY; };
    static const L kLayouts[] = {{5, 3, 150.f, 20.f, 16.f}, {4, 3, 150.f, 24.f, 16.f}, {4, 2, 190.f, 28.f, 24.f}, {6, 4, 112.f, 16.f, 10.f}};
    const L& l = kLayouts[std::clamp(m_settings.gridLayout, 0, 3)];
    // Channels: its own wide tiles, whatever the grid's size says.
    const layout::GridCell c = m_settings.gridStyle == layout::kGridChannels
                                   ? layout::channelCell(m_settings.channelTiles)
                                   : layout::GridCell{l.cols, l.rows, l.cell, l.cell, l.padX, l.padY};
    m_gridCols = c.cols;
    m_gridRows = c.rows;
    m_gridPer = c.cols * c.rows;
    m_gridCellW = c.w;
    m_gridCellH = c.h;
    m_gridPadX = c.padX;
    m_gridPadY = c.padY;
    const float w = static_cast<float>(c.cols) * c.w + static_cast<float>(c.cols - 1) * c.padX;
    const float h = static_cast<float>(c.rows) * c.h + static_cast<float>(c.rows - 1) * c.padY;
    m_gridOriginX = std::floor((1280.f - w) * 0.5f);
    m_gridOriginY = std::floor(119.f + (482.f - h) * 0.5f);
    m_gridShown = m_gridFrom = std::max(0, sel()) / m_gridPer;
    m_gridSlideT = 1.f;
    m_gridDrag = m_gridBump = 0.f;
    m_curInit = false;
    m_pillShown.clear();
}

const nxui::Texture* CardsActivity::customIcon(const std::string& key) {
    if (const auto it = m_customIconTex.find(key); it != m_customIconTex.end()) return it->second.get();
    if (m_customIconNone.count(key)) return nullptr;
    const std::string file = customIconFile(key);
    if (!file.empty()) {
        std::ifstream in(file, std::ios::binary);
        std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(in)), {});
        auto tex = std::make_unique<nxui::Texture>();
        if (!data.empty() && tex->loadFromMemory(app().gpu(), app().renderer(), data.data(), data.size(), 128))
            return (m_customIconTex[key] = std::move(tex)).get();
    }
    m_customIconNone.insert(key);
    return nullptr;
}

nxui::Color CardsActivity::accent(float a) const {
    if (m3() && m_m3Seed.a > 0.f) return m_m3.primary.withAlpha(a); // Material 3: from the chosen cover
    const int i = std::clamp(m_settings.accent, 0, kAccentCount - 1);
    if (i == kAccentCount - 1) // Custom
        return nxui::Color(static_cast<float>(m_settings.accentR) / 100.f, static_cast<float>(m_settings.accentG) / 100.f,
                           static_cast<float>(m_settings.accentB) / 100.f, a);
    return kAccents[i].color.withAlpha(a);
}

// White text on the accent vanished with the light accents (White, the
// default, and Gold): the task window's button was a blank white pill.
nxui::Color CardsActivity::onAccent(float a) const {
    const nxui::Color c = accent();
    const float luma = 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b;
    return luma > 0.75f ? nxui::Color(0.08f, 0.09f, 0.12f, a) : kWhite.withAlpha(a);
}

nxui::Color CardsActivity::glassTint(float a) const {
    switch (m_settings.glass) {
        case 0: return nxui::Color(0.20f, 0.23f, 0.30f, 0.16f * a);
        case 2: return nxui::Color(0.05f, 0.06f, 0.09f, 0.55f * a);
        default: return nxui::Color(0.17f, 0.20f, 0.27f, 0.30f * a);
    }
}

std::uint64_t CardsActivity::runningId() const {
#ifdef SWITCHU_MENU
    // A homebrew app left open (Settings > Home > Keep homebrew open) runs as the
    // game it borrowed: it's the app's card that's open, not that game's.
    const std::uint64_t id = m_launcher.suspendedTitleId();
    if (id && !m_settings.hbPath.empty() && idText(id) == m_settings.hbHost) return nroId(m_settings.hbPath);
    return id;
#else
    return 0;
#endif
}

bool CardsActivity::isRunning(std::uint64_t id) const {
    return id != 0 && id == runningId();
}

void CardsActivity::loadAvatar() {
    AccountUid uid{};
    uid.uid[0] = m_user.uid[0];
    uid.uid[1] = m_user.uid[1];
    if (m_avatarJob.valid()) m_avatarJob.wait(); // (only the last one counts)
    if (m_avatar) app().gpu().waitIdle(); // the old one may still be drawing
    m_avatar.reset();
    // On a thread (the account service and the JPEG stalled a frame 3 s after every game).
    m_avatarJob = std::async(std::launch::async, [uid]() {
        offScreenCore();
        Pixels out;
        AccountProfile profile{};
        if (accountUidIsValid(&uid) && R_SUCCEEDED(accountGetProfile(&profile, uid))) {
            u32 size = 0;
            if (R_SUCCEEDED(accountProfileGetImageSize(&profile, &size)) && size > 0) {
                std::vector<std::uint8_t> jpeg(size);
                u32 got = 0;
                if (R_SUCCEEDED(accountProfileLoadImage(&profile, jpeg.data(), size, &got)) && got > 0)
                    if (std::uint8_t* px = decodePicture(jpeg.data(), static_cast<int>(got), out.w, out.h)) {
                        out.rgba.assign(px, px + static_cast<std::size_t>(out.w) * out.h * 4);
                        stbi_image_free(px);
                        shrink(out.rgba, out.w, out.h, 96);
                    }
            }
            accountProfileClose(&profile);
        }
        threadDone();
        return out;
    });
}

void CardsActivity::setUser(AccountUidLike uid) {
    m_user = uid;
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%016llX%016llX", static_cast<unsigned long long>(uid.uid[0]),
                  static_cast<unsigned long long>(uid.uid[1]));
    m_settings.user = buf;
    m_settings.save();
    loadAvatar();
    // Dates, play times and launches are the profile's: ask them again for every game
    // (known=false below), the old profile's must not stay on the cards or in the sort.
    for (auto& page : m_pages)
        for (Game& g : page)
            if (g.path.empty() && g.action.empty()) g.lastPlayed = g.playSeconds = g.launches = 0;
    m_statsAsked = false;
}

// ---------------------------------------------------------------- the workers

void CardsActivity::worker(int index) {
    // Off the screen's core and below it: decoding a picture used to take the
    // frames' time (the Games page stuttered).
    nxui::moveToWorkerCores();
    svcSetThreadPriority(CUR_THREAD_HANDLE, 0x3B);
    // The network starts here, not on the screen's thread; the others wait for it
    // (a picture fetched before it's up fails and is asked for again).
    if (index == 0) {
        // The last counts and the genres known, from the SD card: on screen at
        // once (HOME starts again at each return from a game; the counts took
        // ~10 s to come back). The fresh counts replace them seconds later.
        {
            std::map<std::uint64_t, int> counts;
            std::vector<NextendoGame> games;
            const bool cached = loadNextendoCache(counts, games, 6 * 3600);
            auto genres = loadGenres();
            auto infos = loadGameInfos();
            for (const auto& [id, i] : infos)
                if (!i.genres.empty()) genres[id] = i.genres.front();
            std::lock_guard<std::mutex> lk(m_mu);
            for (auto& [id, i] : infos) m_infosIn[id] = std::move(i);
            if (cached && !m_playersFresh) {
                m_playersIn = std::move(counts);
                m_nextendoIn = std::move(games);
                m_playersFresh = true;
            }
            if (!genres.empty()) {
                for (auto& [id, g] : genres) m_genresIn.emplace(id, std::move(g));
                m_genresFresh = true;
            }
        }
        const std::uint64_t t0 = armGetSystemTick();
        m_netUp = !g_safeStart && startNetwork();
        m_netReady = true;
        startStep(m_netUp ? "network up" : "network not up");
        char line[64];
        std::snprintf(line, sizeof(line), "network %s in %.0f ms", m_netUp ? "up" : "not up", ticksMs(armGetSystemTick() - t0));
        perfLine(line);
    } else {
        while (!m_netReady && !m_quit) svcSleepThread(5'000'000ULL);
    }
    // (Nextendo's players 2 s in, ahead of the pictures: 8 s, and only once
    // the pictures' queue was empty, made them ~10-20 s late at each start.)
    std::uint64_t countsAt = armTicksToNs(armGetSystemTick()) / 1000000ULL + 2000, statusAt = 0, logAt = 0, freeAt = 0, tempAt = 0;
    std::string lastFree;
    int lastTemp = -1;
    unsigned wakeGen = 0;
    for (;;) {
        bool asleep = false;
        {
            std::lock_guard<std::mutex> lk(m_mu);
            asleep = m_workersAsleep.load();
            if (m_wakeGen != wakeGen) { // just woke up: the clock and battery at once
                wakeGen = m_wakeGen;
                statusAt = 0;
                // Nextendo when it's due, a few seconds in (the network comes back first)
                const std::uint64_t soon = armTicksToNs(armGetSystemTick()) / 1000000ULL + 3000;
                if (countsAt < soon) countsAt = soon;
            }
        }
        // The bar's numbers, once a second: the time, battery, network, the SD
        // card's free space (that one waited on the card on the screen's thread).
        const std::uint64_t now = armTicksToNs(armGetSystemTick()) / 1000000ULL;
        if (index == 1 && now >= logAt) { // the performance log, a few seconds at a time
            logAt = now + 5000;
            std::string out;
            std::vector<std::array<std::string, 3>> notify;
            {
                std::lock_guard<std::mutex> lk(m_mu);
                out.swap(m_perfOut);
                notify.swap(m_notifyOut);
            }
            for (const auto& n : notify) notifications::add(n[0].c_str(), n[1], n[2]);
            if (!out.empty()) {
                std::error_code ec;
                std::filesystem::create_directories("sdmc:/config/CardsNX", ec);
                std::ofstream("sdmc:/config/CardsNX/perf.log", std::ios::app) << out;
            }
        }
        if (index == 1 && m_statusNow.exchange(false)) statusAt = 0; // (the clock was just changed)
        if (index == 1 && !asleep && now >= statusAt) {
            // Every 5 s, and just after the minute changes for the clock: 4-5
            // IPC calls (time, psm twice, nifm) every second kept a core busy for
            // a clock that only shows minutes. The battery's changes also come
            // from the daemon (BatteryStatusChanged) as they happen.
            statusAt = now + 1000; // (when the time can't be read: try again soon)
            Status s;
            TimeCalendarTime t{};
            TimeCalendarAdditionalInfo info{};
            u64 posix = 0;
            if (R_SUCCEEDED(timeGetCurrentTime(TimeType_Default, &posix))
                && R_SUCCEEDED(timeToCalendarTimeWithMyRule(posix, &t, &info))) {
                const std::uint64_t toNextMinute = (60u - std::min<std::uint32_t>(t.second, 59u)) * 1000u + 50u;
                statusAt = now + std::min<std::uint64_t>(5000, toNextMinute);
                char buf[16];
                if (m_clock24) std::snprintf(buf, sizeof(buf), "%02d:%02d", t.hour, t.minute);
                else std::snprintf(buf, sizeof(buf), "%d:%02d %s", (t.hour + 11) % 12 + 1, t.minute, t.hour < 12 ? "AM" : "PM");
                s.clock = buf;
                static const char* const kDays[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
                static const char* const kMonths[] = {"January", "February", "March", "April", "May", "June", "July",
                                                      "August", "September", "October", "November", "December"};
                if (info.wday < 7 && t.month >= 1 && t.month <= 12)
                    s.date = trf("{weekday} {day} {month}", {tr(kDays[info.wday]), std::to_string(t.day), tr(kMonths[t.month - 1])});
            }
            u32 charge = 0;
            if (R_SUCCEEDED(psmGetBatteryChargePercentage(&charge))) s.battery = std::to_string(charge) + "%";
            PsmChargerType charger = PsmChargerType_Unconnected;
            s.charging = R_SUCCEEDED(psmGetChargerType(&charger)) && charger != PsmChargerType_Unconnected;
            NifmInternetConnectionType type{};
            u32 strength = 0;
            NifmInternetConnectionStatus status{};
            s.online = R_SUCCEEDED(nifmGetInternetConnectionStatus(&type, &strength, &status))
                    && status == NifmInternetConnectionStatus_Connected;
            // The free space changes while the console writes (and it writes a
            // lot at start-up: lists, settings, the cover art cache), and a
            // new string meant a fresh measurement and raster on the screen's
            // thread — the bar's draw spikes every second. Asked for at most
            // every minute now; the last answer is shown in between.
            if (now >= freeAt) {
                freeAt = now + 60'000;
                if (FsFileSystem* fs = fsdevGetDeviceFileSystem("sdmc")) {
                    s64 free = 0;
                    if (R_SUCCEEDED(fsFsGetFreeSpace(fs, "/", &free))) {
                        char buf[32];
                        const double gb = static_cast<double>(free) / (1024.0 * 1024.0 * 1024.0); // (as System Settings counts)
                        std::snprintf(buf, sizeof(buf), gb >= 100.0 ? "%.0f GB" : "%.1f GB", gb);
                        s.free = buf;
                        lastFree = buf;
                    }
                }
            } else {
                s.free = lastFree;
            }
            if (now >= tempAt) { // the chip's temperature, every 5 s (the bar's heat warning)
                tempAt = now + 5000;
                lastTemp = chipTemperature();
            }
            s.temperature = lastTemp;
            std::lock_guard<std::mutex> lk(m_mu);
            m_statusIn = std::move(s);
            m_statusFresh = true;
        }

        Job job;
        std::string key;
        bool haveJob = false;
        {
            std::unique_lock<std::mutex> lk(m_mu);
            // Each worker sleeps until its own next task (a job, the wake, quitting
            // or the console's sleep wake it sooner): worker 1 the bar's numbers
            // and the log, worker 0 Nextendo's counts, worker 2 jobs only. They
            // used to tick every 0.5-1 s with nothing to do.
            const auto wakeAt = [&]() -> std::uint64_t {
                const std::uint64_t cap = now + 30'000; // (flags read without a notify: looked at again)
                if (index == 1) return std::min({statusAt, logAt, cap});
                if (index == 0) return countsAt > now ? std::min(countsAt, cap) : cap; // (due but not wanted now)
                return 0;
            };
            // (the idle icons count while awake: the grid's far pages, queued last, #61)
            const auto ready = [this]() { return m_quit || !m_jobs.empty() || !m_idleJobs.empty() || m_workersAsleep.load(); };
            if (asleep) // nothing to show: no timeout, the wake (or a job) tells us (idle icons wait for the wake)
                m_cv.wait(lk, [this]() { return m_quit || !m_jobs.empty() || !m_workersAsleep.load(); });
            else if (index == 2)
                m_cv.wait(lk, ready);
            else {
                const std::uint64_t at = wakeAt();
                const std::uint64_t nowMs = armTicksToNs(armGetSystemTick()) / 1000000ULL;
                const std::uint64_t waitMs = at > nowMs + 20 ? at - nowMs : 20;
                if (index == 1)
                    m_cv.wait_for(lk, std::chrono::milliseconds(waitMs), [&]() { return ready() || m_statusNow.load(); });
                else
                    m_cv.wait_for(lk, std::chrono::milliseconds(waitMs), ready);
            }
            if (m_quit) break;
            asleep = m_workersAsleep.load(); // (the console may have gone to sleep meanwhile)
            std::deque<Job>& from = !m_jobs.empty() || asleep ? m_jobs : m_idleJobs; // (what's near first)
            if (!from.empty()) {
                job = std::move(from.front());
                from.pop_front();
                haveJob = true;
                key = m_key; // (Settings > Pictures can change it: copied under the lock)
            }
        }
        // Nextendo's players every 3 minutes, when they're shown and awake, even
        // with pictures queued (the job taken is done right after; workers 1
        // and 2 go on with the rest). (Not in deep idle, 30 s without a press:
        // nobody is looking, and it was ~10 HTTPS requests every 3 minutes for
        // as long as HOME stayed up. Fetched within 30 s of the next press once due.)
        if (index == 0 && m_netUp && !asleep && m_wantPlayers.load() && !m_deepIdleNow.load() && now >= countsAt) {
            countsAt = now + 180000; // (a connection each time: every 3 minutes is plenty)
            std::map<std::uint64_t, int> counts;
            std::vector<NextendoGame> games;
            if (nextendoOnline(counts, games)) {
                saveNextendoCache(counts, games);
                std::lock_guard<std::mutex> lk(m_mu);
                m_playersIn = std::move(counts);
                m_nextendoIn = std::move(games);
                m_playersFresh = true;
                m_playersLive = true;
            } else {
                countsAt = now + 30000; // (no answer: again soon, not in 3 minutes)
            }
        }
        if (!haveJob) { // pictures first
            // Genres for the Genre sort, a few at a time between pictures (nlib.cc,
            // once per game: kept on the SD card).
            if (index == 0 && m_netUp && !asleep && !m_deepIdleNow.load()) {
                std::vector<std::uint64_t> ask;
                {
                    std::lock_guard<std::mutex> lk(m_mu);
                    while (!m_genreWant.empty() && ask.size() < 4) {
                        ask.push_back(m_genreWant.back());
                        m_genreWant.pop_back();
                    }
                }
                if (!ask.empty()) {
                    // The eShop's facts (genre, publisher, release, description...),
                    // asked once a game and kept: one known (or known not listed)
                    // is never asked again.
                    static std::map<std::uint64_t, GameInfo> known = loadGameInfos(); // (this worker's, to save)
                    static std::map<std::uint64_t, std::string> knownGenres = loadGenres();
                    std::map<std::uint64_t, GameInfo> got;
                    bool fetched = false;
                    for (std::uint64_t id : ask) {
                        if (const auto it = known.find(id); it != known.end()) {
                            got[id] = it->second;
                            continue;
                        }
                        GameInfo info;
                        if (fetchGameInfo(id, info)) {
                            got[id] = info;
                            known[id] = std::move(info);
                            fetched = true;
                        }
                    }
                    if (fetched) {
                        for (const auto& [id, i] : got) knownGenres[id] = i.genres.empty() ? std::string() : i.genres.front();
                        saveGameInfos(known);
                        saveGenres(knownGenres); // (kept too: a backup has it)
                    }
                    if (!got.empty()) {
                        std::lock_guard<std::mutex> lk(m_mu);
                        for (auto& [id, i] : got) {
                            m_genresIn[id] = i.genres.empty() ? std::string() : i.genres.front();
                            m_infosIn[id] = std::move(i);
                        }
                        m_genresFresh = true;
                    }
                    continue; // (more right away, if there are)
                }
            }
            continue;
        }
        // Bound transient compressed/decoded/scaling memory independently of
        // the completed-result queue. Never held by the rendering thread.
        // Held for the SD copy and the decode/scale/save only, not while a
        // picture is fetched (GameTDB, SteamGridDB: up to 30 s each): the three
        // workers queued behind one slow download, cached cards included.
        static std::mutex artworkDecodeMutex;
        std::unique_lock<std::mutex> decodeLock(artworkDecodeMutex, std::defer_lock);
        Done done;
        done.id = job.game.id;
        done.what = job.what;
        done.gen = job.gen;
        done.spare = job.spare;
        try {
        takeArtworkReadStats();
        const std::uint64_t jobStart = armGetSystemTick();
        const Game look = forLookup(job.game); // (renamed: its pictures are found by its real name)
        std::vector<std::uint8_t> data;
        // Covers, backgrounds and icons as shown last time (by size, box art, SteamGridDB or not).
        // (backgrounds and tiles: the screen's size in the name, "v2": kept by height too since)
        const int shownW = job.what == kCard ? static_cast<int>(300.f * m_pictureScale)
                         : job.what == kIcon ? static_cast<int>(160.f * m_pictureScale)
                         : job.what == kTile ? static_cast<int>((m_settings.channelTiles == 1 ? 352.f : 268.f) * m_pictureScale)
                                             : static_cast<int>(1280.f * m_pictureScale);
        // An NRO forwarder (an installed 05... title, no .nro path) looks up title pictures as
        // games do; ".if": its plain icon was kept for good under ".it" before (#13).
        const bool forwarder = job.game.homebrew && job.game.path.empty() && job.game.action.empty();
        const std::string shown =
            (job.what == kCard || job.what == kBackground || job.what == kIcon || job.what == kTile) && job.game.action.empty()
                ? shownPath(job.game.id, std::string(job.what == kCard ? (m_boxArt.load() ? "c1" : "c0")
                                             : job.what == kIcon ? (m_titleArt ? (forwarder ? "if" : "it") : "ip")
                                             : job.what == kTile ? "t2" : "b2")
                                             + (key.empty() ? "" : "k") + "." + std::to_string(shownW))
                : std::string();
        // A cover's very small copy: on the SD card (read for every card at once when HOME
        // starts) and kept under the cover (one let go shows that until it's back, not a blank).
        auto makeSmall = [&]() {
            done.small = done.rgba;
            done.sw = done.w;
            done.sh = done.h;
            shrink(done.small, done.sw, done.sh, 96); // (64 was a blur on a 240-wide card while scrolling)
        };
        const bool cached = !shown.empty() && (decodeLock.lock(), readShown(shown, done.rgba, done.w, done.h, done.kind));
        if (!cached && decodeLock.owns_lock()) decodeLock.unlock(); // (the fetches below run without it)
        if (cached) {
            // (ready as it is; a cover kept before the small copies existed gets its own now)
            if (job.what == kCard) {
                makeSmall();
                std::error_code ec;
                if (!std::filesystem::exists(thumbPath(job.game.id), ec))
                    writeShown(thumbPath(job.game.id), done.small, done.sw, done.sh, done.kind);
            }
        } else if (job.what == kBackground || job.what == kLaunch || job.what == kTile) {
            data = backgroundArt(look, key, done.kind);
        } else if (job.what == kCard) {
            data = cardArt(look, key, m_boxArt.load(), done.kind);
        } else if (job.what == kStock) {
            // The console's own icon (HomeNX keeps it from the title's control
            // data); a Nintendo page entry's picture; a .nro's own icon.
            done.kind = ArtKind::Icon;
            if (const std::string mine = customIconFile(customIconKey(job.game)); !mine.empty()) { // + > Icon picture
                std::ifstream in(mine, std::ios::binary);
                data.assign(std::istreambuf_iterator<char>(in), {});
            }
            if (!data.empty()) {
            } else if (!job.game.action.empty()) {
                std::ifstream in(systemIconPath(job.game.action), std::ios::binary);
                data.assign(std::istreambuf_iterator<char>(in), {});
            } else {
                data = gameIcon(look);
            }
        } else if (!job.game.action.empty()) {
            std::ifstream in(systemIconPath(job.game.action), std::ios::binary);
            data.assign(std::istreambuf_iterator<char>(in), {});
        } else {
            done.kind = ArtKind::Title;
            bool busy = false;
            // (A .nro: only one chosen by hand, + > Title picture: its name finds other games' online.
            // A forwarder has its game's name: searched like one, but only a game named as it is.)
            if (m_titleArt)
                data = job.game.homebrew && !forwarder ? chosenTitleArt(job.game) : titleArt(look, key, &busy, forwarder);
            done.again = busy; // another search is running: its plain icon now, the title picture later
            if (data.empty()) {
                done.kind = ArtKind::Icon;
                data = gameIcon(look);
            }
        }
        const auto readFinished = armGetSystemTick();
        if (!data.empty()) {
            if (!decodeLock.owns_lock()) decodeLock.lock();
            int w = 0, h = 0;
            stbi_uc* px = decodePicture(data.data(), static_cast<int>(data.size()), w, h);
            if (px) {
                done.rgba.assign(px, px + static_cast<size_t>(w) * h * 4);
                stbi_image_free(px);
                // Backgrounds sharp: just big enough to cover the screen at its real pixels (coverW;
                // before, a fixed width: ultra-wide heroes came out too short and were stretched,
                // and earlier still halving a 1280 banner to 640 was the blur); an icon a wash of
                // its colours; cards as drawn.
                const int maxW = job.what == kLaunch ? coverW(w, h, false)
                               : job.what == kIcon || job.what == kStock ? static_cast<int>(160.f * m_pictureScale)
                               : job.what == kCard ? static_cast<int>(300.f * m_pictureScale) // drawn ~250 wide
                               : done.kind == ArtKind::Icon ? 32
                               : job.what == kTile ? coverW(w, h, true) // Channels' tile
                                                   : coverW(w, h, false);
                if (job.what == kBackground || job.what == kLaunch || job.what == kTile) scaleDown(done.rgba, w, h, maxW);
                else if (job.what == kCard && done.kind == ArtKind::Icon) // an app's icon, on glass ~150 wide: a
                    scaleDown(done.rgba, w, h, static_cast<int>(160.f * m_pictureScale)); // 256 one took 4x the memory
                else shrink(done.rgba, w, h, maxW);
                done.w = w;
                done.h = h;
                // Kept as shown, when it's the picture for good (not one standing in while the
                // internet is down: an eShop banner for a cover, a box for a background). An
                // icon: its title picture, or the plain icon when there won't be one (title
                // pictures off, an app) -- a plain icon kept while the search was busy or
                // offline stayed for good, and the title pictures never came (build 174).
                // An app's own icon as its card or background (Library: no other is looked for,
                // unless one is chosen, which forgets these) is for good too: it was read and
                // decoded from the .nro each time it scrolled in (from upstream aa7ec35).
                const bool appIcon = job.game.homebrew && done.kind == ArtKind::Icon
                                  && (job.what == kBackground || (job.what == kCard && !job.game.fullCard));
                const bool forGood = appIcon
                                  || (job.what == kCard ? done.kind == ArtKind::Grid || done.kind == ArtKind::Box
                                                              || (done.kind == ArtKind::Banner && !m_boxArt.load())
                                      : job.what == kIcon ? !done.again && (done.kind == ArtKind::Title || !m_titleArt
                                                                            || (job.game.homebrew && !forwarder))
                                                          : done.kind == ArtKind::Banner);
                if (!shown.empty() && forGood) {
                    writeShown(shown, done.rgba, w, h, done.kind);
                    if (job.what == kCard) {
                        makeSmall();
                        writeShown(thumbPath(job.game.id), done.small, done.sw, done.sh, done.kind);
                    }
                }
            }
        }
        const auto reads = takeArtworkReadStats();
        char readDiagnostic[180];
        std::snprintf(readDiagnostic, sizeof(readDiagnostic),
                      "[ART] title=%016llX read=%.2fms bytes=%llu MiB_s=%.2f failures=%u slow=%d",
                      static_cast<unsigned long long>(done.id), reads.milliseconds,
                      static_cast<unsigned long long>(reads.bytes),
                      reads.milliseconds > 0 ? reads.bytes / (1048.576 * reads.milliseconds) : 0.,
                      reads.failures, reads.milliseconds > 100.);
        perfLine(readDiagnostic);
        char artDiagnostic[220];
        std::snprintf(artDiagnostic, sizeof(artDiagnostic),
                      "[ART] title=%016llX kind=%d source=%.2fms bytes=%zu decode_scale_save=%.2fms result=%zu",
                      static_cast<unsigned long long>(done.id), done.what, ticksMs(readFinished - jobStart),
                      data.size(), ticksMs(armGetSystemTick() - readFinished), done.rgba.capacity());
        if ((job.what == kCard || job.what == kIcon) && !done.rgba.empty() && done.w > 0 && done.h > 0)
            done.seed = seedOf(done.rgba.data(), done.w, done.h);
        perfLine(artDiagnostic);
        if (decodeLock.owns_lock()) decodeLock.unlock();
        const float took = ticksMs(armGetSystemTick() - jobStart);
        if (took > 800.f) { // a picture that took long (the internet, mostly)
            char line[160];
            std::snprintf(line, sizeof(line), "%s for %.60s took %.0f ms%s",
                          job.what == kBackground ? "background" : job.what == kIcon ? "icon" : job.what == kTile ? "tile" : "card", job.game.name.c_str(),
                          took, done.rgba.empty() ? " (nothing came)" : "");
            perfLine(line);
        }
        } catch (const std::exception&) {
            done.rgba = {};
            done.small = {};
            perfLine("[ART] load failed (allocation or I/O exception); retry deferred");
        }
        if (decodeLock.owns_lock()) decodeLock.unlock();
        std::unique_lock<std::mutex> lk(m_mu);
        m_cv.wait(lk, [this]() {
            std::size_t bytes = 0;
            for (const auto& d : m_done) bytes += d.rgba.capacity() + d.small.capacity();
            return m_quit || (m_done.size() < 10 && bytes < (12u << 20));
        });
        if (m_quit) break;
        m_done.push_back(std::move(done));
    }
    threadDone();
}

// Admission uses the device's charged bytes, including retired images awaiting
// safe reclamation. This deliberately also reserves room for non-art textures.
// The grid's icons (160-ish, a few MB for a whole library) are let go last: they
// went with their entry's background before, and the grid sat on spinners while
// every new background pushed another page of icons out (74 a session).
// spare: a picture read ahead goes only into free memory, never pushing one out, and
// leaves a quarter free (else every picture wanted next waited on evictions, 0.1 s each).
CardsActivity::Admit CardsActivity::reserveArtwork(std::uint64_t bytes, bool stock, bool spare) {
    auto used = [&]() { return app().gpu().imageMemoryUsed(); };
    if (spare) return used() + bytes <= kArtworkBudget / 4 * 3 ? Admit::kYes : Admit::kNever;
    if (bytes <= kArtworkBudget && used() <= kArtworkBudget - bytes) return Admit::kYes;
    if (bytes > kArtworkBudget) return Admit::kNever;
    // One let go a moment ago: its memory frees after the frames in flight
    // (Renderer::retireImageMemory). Letting more go meanwhile emptied far too much.
    if (m_time < m_evictWait) return Admit::kLater;
    const Game* chosen = current();
    auto victimFor = [&](bool stockToo) {
        auto victim = m_art.end();
        for (auto it = m_art.begin(); it != m_art.end(); ++it) {
            const auto id = it->first;
            const Art& a = it->second;
            if ((chosen && chosen->id == id) || (m_locked && id == m_lockGameId) || id == m_bgId || id == m_bgPrevId
                || id == m_bgShowId || id == m_bgFromId) continue; // (the backgrounds on screen)
            if (!(a.card || a.bg || a.icon || (stockToo && (a.stock || a.tile)))) continue; // (Channels' tiles kept as icons are)
            if (victim == m_art.end() || a.lastAccess < victim->second.lastAccess) victim = it;
        }
        return victim;
    };
    auto victim = victimFor(false);
    const bool stockGoes = victim == m_art.end();
    if (stockGoes && !stock) victim = victimFor(true); // (a grid icon never pushes out another)
    if (victim == m_art.end()) return Admit::kNever;
    auto& a = victim->second;
    a.card.reset(); a.bg.reset(); a.icon.reset();
    a.cardAsked = a.bgAsked = a.iconAsked = false;
    if (stockGoes) {
        a.stock.reset();
        a.stockAsked = false;
        a.tile.reset();
        a.tileAsked = false;
    }
    m_evictWait = m_time + 0.1f; // (4 frames and a little)
    perfLine(stockGoes ? "[ART] evicted LRU grid icon; GPU bytes remain charged until retirement"
                       : "[ART] evicted LRU entry; GPU bytes remain charged until retirement");
    return Admit::kLater;
}

void CardsActivity::wantArt() {
    auto& page = games();
    std::vector<Job> jobs;
    // Everything wanted, in this order, also what an earlier call queued: that
    // stays where it was, behind what's asked now. Back from a game sorted next
    // to the first card, the start's first call (the first card chosen) had
    // queued it, and its picture came after both neighbours' full-screen ones
    // (509-578 ms instead of ~150). (#81; the grid's far icons, `used` false,
    // go to the idle queue instead, #61.)
    std::vector<std::pair<std::uint64_t, int>> order;
    auto add = [&](int i, int what, bool used = true) {
        if (i < 0 || i >= static_cast<int>(page.size())) return;
        Art& a = m_art[page[(size_t)i].id];
        if (used) a.lastAccess = ++m_artAccess; // (not a prefetch: the far pages looked the most recent)
        bool& asked = *a.askedFor(what); // (what: never kLaunch here)
        if (asked) {
            if (used) order.emplace_back(page[(size_t)i].id, what);
            return;
        }
        if (m_time < a.retryAt) return;
        if ((what == kBackground || what == kTile) && page[(size_t)i].action == "get") return; // a download glyph isn't a background
        asked = true;
        if (used) order.emplace_back(page[(size_t)i].id, what);
        jobs.push_back({page[(size_t)i], what, m_artGen});
    };
    const int s = sel();
    // Read ahead (Job::spare): the page's others past `from` steps, nearest first, to the
    // idle queue; they only go into free picture memory (none asked while it's full).
    auto readAhead = [&](int what, int from) {
        if (m_time < m_spareFullUntil) return;
        const size_t before = jobs.size();
        for (int d = from + 1; d < static_cast<int>(page.size()); ++d) {
            add(s + d, what, false);
            add(s - d, what, false);
        }
        if (jobs.size() == before) return;
        std::lock_guard<std::mutex> lk(m_mu);
        for (size_t j = before; j < jobs.size(); ++j) {
            jobs[j].spare = true;
            m_idleJobs.push_back(std::move(jobs[j]));
        }
        jobs.resize(before);
    };
    add(s, kCard);
    add(s, kBackground);
    add(s, kIcon); // (a title picture can mean a search online: after the pictures you see)
    // Covers come in by degrees after HOME is up (m_artRadius widens on the
    // retry timer below): reading and decoding the whole shelf at once made
    // the first seconds wait on the SD card, worst on the way back from a
    // game. Browsing (select / go to page) widens it at once.
    const int near = std::min(6, m_artRadius);
    for (int d = 1; d <= near; ++d) {
        add(s + d, kCard);
        add(s - d, kCard);
        if (d == 1) {
            add(s + 1, kBackground);
            add(s - 1, kBackground);
        }
    }
    if (m_artRadius >= 12)
        for (int d = 7; d <= 12; ++d) { // further ahead, both ways (scrolling fast)
            add(s + d, kCard);
            if (d <= 9) add(s - d, kCard);
        }
    for (int d = 1; d <= std::min(2, m_artRadius); ++d) {
        add(s + d, kIcon);
        add(s - d, kIcon);
    }
    if (m_settings.xmbView) // the cross view's list: the console's icons, the rows on screen
        for (int d = -2; d <= 6; ++d) add(s + d, kStock);
    if (gridOn()) {
        // The grid shows the console's own icons: the whole page, then the
        // pages either side; and the backgrounds of the tiles around the cursor.
        const int pg = s / m_gridPer;
        for (int i = pg * m_gridPer; i < (pg + 1) * m_gridPer; ++i) add(i, kStock);
        if (channelsOn() && m_settings.channelArt == 0) // Channels' wide pictures, the page's, small
            for (int i = pg * m_gridPer; i < (pg + 1) * m_gridPer; ++i) add(i, kTile);
        for (int d : {1, -1, m_gridCols, -m_gridCols}) add(s + d, kBackground);
        // Then every other page's, nearest pages first, when nothing else is
        // wanted (they're kept: SwitchU's grid shows its icons at once). Up to
        // a third of the picture memory (~100 icons); past that, the pages
        // either side only.
        std::uint64_t stockBytes = 0;
        for (const auto& [id, art] : m_art)
            if (art.stock) stockBytes += 4ull * art.stock->width() * art.stock->height();
        const int pages = (static_cast<int>(page.size()) + m_gridPer - 1) / m_gridPer;
        const int far = stockBytes < kArtworkBudget / 3 ? pages : 1;
        const size_t before = jobs.size();
        for (int d = 1; d <= far; ++d)
            for (int p : {pg + d, pg - d})
                for (int i = p * m_gridPer; i < (p + 1) * m_gridPer; ++i) add(i, kStock, false);
        if (channelsOn() && m_settings.channelArt == 0) // (and the pages either side's channel pictures)
            for (int p : {pg + 1, pg - 1})
                for (int i = p * m_gridPer; i < (p + 1) * m_gridPer; ++i) add(i, kTile, false);
        if (jobs.size() > before) {
            std::lock_guard<std::mutex> lk(m_mu);
            for (size_t j = before; j < jobs.size(); ++j) m_idleJobs.push_back(std::move(jobs[j]));
            jobs.resize(before);
        }
        if (channelsOn() && m_settings.channelArt == 0) // every page's channel pictures, as there's room
            readAhead(kTile, 2 * m_gridPer);
    } else {
        // Backgrounds a little further ahead: the next ones swap in at once.
        for (int d = 2; d <= 3; ++d) {
            add(s + d, kBackground);
            add(s - d, kBackground);
        }
        // The rest of the page's covers, read ahead while nothing else is wanted and
        // as long as there's room: scrolling far then finds them here instead of
        // their small copies and a wait (they go first when room is needed).
        if (!m_settings.xmbView) readAhead(kCard, 12);
    }
    // Cancel queued requests outside the new working set. In-flight work owns
    // its data and completes safely; asked flags deduplicate it.
    {
        std::lock_guard<std::mutex> lk(m_mu);
        for (auto it = m_jobs.begin(); it != m_jobs.end();) {
            auto found = std::find_if(page.begin(), page.end(), [&](const Game& g) { return g.id == it->game.id; });
            const int distance = found == page.end() ? 10000 : std::abs(static_cast<int>(found - page.begin()) - s);
            const int radius = it->what == kCard ? 12 : it->what == kStock || it->what == kTile ? 2 * m_gridPer
                             : it->what == kBackground ? (gridOn() ? m_gridCols : 3) : 2;
            if (it->what != kLaunch && !(m_locked && it->game.id == m_lockGameId) && distance > radius) {
                if (bool* asked = m_art[it->game.id].askedFor(it->what)) *asked = false;
                it = m_jobs.erase(it);
            } else ++it;
        }
    }
    {
        std::lock_guard<std::mutex> lk(m_mu); // what's near the selection now goes first
        std::vector<Job> first;
        size_t fresh = 0;
        for (const auto& [id, what] : order) {
            if (fresh < jobs.size() && jobs[fresh].game.id == id && jobs[fresh].what == what) {
                first.push_back(std::move(jobs[fresh++]));
                continue;
            }
            const auto queued = std::find_if(m_jobs.begin(), m_jobs.end(),
                                             [&](const Job& j) { return j.game.id == id && j.what == what; });
            if (queued == m_jobs.end()) continue; // being made now, or here already
            first.push_back(std::move(*queued));
            m_jobs.erase(queued);
        }
        if (first.empty()) {
            m_cv.notify_all(); // (the idle queue's)
            return;
        }
        auto at = m_jobs.begin(); // (behind a launch's picture: that one's waited for)
        while (at != m_jobs.end() && at->what == kLaunch) ++at;
        m_jobs.insert(at, std::make_move_iterator(first.begin()), std::make_move_iterator(first.end()));
        while (m_jobs.size() > 64) { // (the grid asks a page of icons at once)
            const auto& job = m_jobs.back();
            if (bool* asked = m_art[job.game.id].askedFor(job.what)) *asked = false;
            m_jobs.pop_back();
        }
    }
    m_cv.notify_all();
}

void CardsActivity::takeArt() {
    std::vector<Done> done;
    bool roomFreed = false;
    bool resortLater = false; // (new counts or genres for the sort chosen: after the lock)
    bool alertsLater = false;  // (live counts: any of his games just came online? notifyCard locks m_mu)
    bool genresLater = false;  // (new genres: the genre pages again)
    {
        std::lock_guard<std::mutex> lk(m_mu);
        const size_t n = std::min<size_t>(8, m_done.size()); // up to 8 a frame, 4 ms at most (below); 3 kept a page of grid icons waiting
        for (size_t i = 0; i < n; ++i) done.push_back(std::move(m_done[i]));
        m_done.erase(m_done.begin(), m_done.begin() + static_cast<std::ptrdiff_t>(n));
        roomFreed = n > 0;
        if (m_playersFresh) {
            m_players = std::move(m_playersIn);
            m_nextendoGames = std::move(m_nextendoIn);
            m_playersFresh = false;
            app().requestRedraw();
            // One count per game. Adding every title id counted Scarlet and
            // Violet (one lobby) as two games.
            m_playersTotal = 0;
            if (!m_nextendoGames.empty()) {
                for (const NextendoGame& g : m_nextendoGames) m_playersTotal += std::max(0, g.players);
            } else {
                for (const auto& p : m_players) m_playersTotal += p.second;
            }
            if (m_settings.sort == 4) resortLater = true;
            alertsLater = m_playersLive;
            m_playersLive = false;
        }
        if (m_genresFresh || !m_infosIn.empty()) {
            for (auto& [id, i] : m_infosIn) m_infos[id] = std::move(i);
            m_infosIn.clear();
            for (auto& [id, g] : m_genresIn) m_genres[id] = std::move(g);
            m_genresIn.clear();
            m_genresFresh = false;
            if (m_settings.sort == 5) resortLater = true;
            genresLater = m_settings.genrePages;
        }
        if (m_statusFresh) {
            m_statusFresh = false;
            // Changed (a new minute, the battery, the network...): drawn now,
            // even when nothing else moves (deep idle draws only on request).
            const auto changed = [](const std::string& in, const std::string& was) { return !in.empty() && in != was; };
            if (changed(m_statusIn.clock, m_clock) || changed(m_statusIn.battery, m_battery)
                || changed(m_statusIn.date, m_date) || changed(m_statusIn.free, m_free)
                || m_charging != m_statusIn.charging || m_online != m_statusIn.online
                || (m_statusIn.temperature >= 0 && m_statusIn.temperature != m_temp))
                app().requestRedraw();
            if (!m_statusIn.clock.empty()) m_clock = m_statusIn.clock;
            if (!m_statusIn.battery.empty()) m_battery = m_statusIn.battery;
            m_charging = m_statusIn.charging;
            if (!m_statusIn.date.empty()) m_date = m_statusIn.date;
            if (!m_statusIn.free.empty()) m_free = m_statusIn.free;
            m_online = m_statusIn.online;
            if (m_statusIn.temperature >= 0) m_temp = m_statusIn.temperature;
        }
    }
    // Only a worker waiting for room in m_done needs waking here. Notifying on
    // every loop turn woke the three workers ~180 times a second, deep idle
    // included, for them to find nothing to do.
    if (roomFreed) m_cv.notify_all();
    // Sorted by online players or genre: again with the new numbers (the game
    // chosen stays chosen). Not while a game is being moved.
    if (resortLater && !m_moving && (m_settings.sort == 4 || m_settings.sort == 5)) sortGames(m_settings.sort);
    if (alertsLater) checkNextendoAlerts();
    if (genresLater && !m_moving) syncGenrePages();
    const Game* cur = current();
    const std::uint64_t selected = cur ? cur->id : 0;
    const std::uint64_t until = armGetSystemTick() + armNsToTicks(4'000'000ULL);
    // The storm's uploads go out as one GPU submission, not one per picture:
    // five little copies between the frames' own work was queue traffic the
    // first seconds after a game paid for.
    const bool batch = !done.empty();
    if (batch) app().gpu().beginTextureUploadBatch();
    for (Done& d : done) {
        if (armGetSystemTick() > until) { // the rest next frame
            std::lock_guard<std::mutex> lk(m_mu);
            m_done.insert(m_done.begin(), std::make_move_iterator(&d), std::make_move_iterator(done.data() + done.size()));
            break;
        }
        if (d.gen != m_artGen) continue; // made for a Pictures setting since changed
        auto it = m_art.find(d.id);
        if (it == m_art.end()) continue;
        // A cover asked for twice (the queue was cleared while one was being made,
        // then asked again): the first stays. The second replaced it and faded it
        // in again -- a cover that blinked out and back ("covers disappear").
        if (d.what == kCard && it->second.card && it->second.card->valid()) continue;
        if (d.what == kTile && it->second.tile && it->second.tile->valid()) continue; // (the same: a tile never blinks)
        bool* asked = it->second.askedFor(d.what);
        // (A grid icon is kept wherever it is: the grid's pages show at once.)
        if (!d.spare && d.what != kLaunch && d.what != kStock && d.id != selected && !(m_locked && d.id == m_lockGameId)) {
            const auto& page = games();
            const auto found = std::find_if(page.begin(), page.end(), [&](const Game& g) { return g.id == d.id; });
            const int distance = found == page.end() ? 10000 : std::abs(static_cast<int>(found - page.begin()) - sel());
            if (distance > (d.what == kCard ? 12 : d.what == kStock || d.what == kTile ? 2 * m_gridPer
                            : d.what == kBackground ? (gridOn() ? m_gridCols : 3) : 2)) {
                if (asked) *asked = false;
                continue;
            }
        }
        if (d.rgba.empty()) { // nothing came (the network not up yet?): asked again in a while
            if (asked) *asked = false;
            it->second.retryAt = m_time + (m_time < 10.f ? 2.f : 15.f);
            continue;
        }
        if (d.what == kBackground && it->second.bg) continue;
        if (d.what == kStock && it->second.stock && it->second.stock->valid()) continue;
#ifdef NXUI_BACKEND_DEKO3D
        dk::ImageLayout artLayout;
        dk::ImageLayoutMaker{app().gpu().device()}.setFlags(0)
            .setFormat(DkImageFormat_RGBA8_Unorm).setDimensions(d.w, d.h).initialize(artLayout);
        const std::uint64_t needed = (static_cast<std::uint64_t>(artLayout.getSize()) + 4095) & ~4095ull;
#else
        const std::uint64_t needed = static_cast<std::uint64_t>(d.w) * d.h * 4;
#endif
        const Admit admit = reserveArtwork(needed, d.what == kStock, d.spare);
        if (admit != Admit::kYes && d.spare) { // read ahead, and no room: it waits until it's near
            if (asked) *asked = false;
            m_spareFullUntil = m_time + 20.f;
            continue;
        }
        if (admit == Admit::kLater) { // room in a few frames: it and the rest wait for it (they were dropped,
            std::lock_guard<std::mutex> lk(m_mu); // and asked for again only on the 5 s retry)
            m_done.insert(m_done.begin(), std::make_move_iterator(&d), std::make_move_iterator(done.data() + done.size()));
            break;
        }
        if (admit == Admit::kNever) {
            if (asked) *asked = false;
            it->second.retryAt = m_time + 0.5f;
            m_retryIn = std::min(m_retryIn, 0.6f);
            continue;
        }
        const auto uploadStart = armGetSystemTick();
        auto tex = std::make_unique<nxui::Texture>();
        if (!tex->loadFromPixels(app().gpu(), app().renderer(), d.rgba.data(), d.w, d.h)) {
            // No room in the picture memory: far ones go now and this one is asked
            // for again in a moment (it stayed blank until something moved).
            if (asked) *asked = false;
            it->second.retryAt = m_time + 0.5f;
            m_evictNow = true;
            m_retryIn = std::min(m_retryIn, 0.6f);
            continue;
        }
        pictureArrived(); // (cards and thumbnails fade in on m_time; the rest just shows)
        if (d.what == kLaunch) {
            if (m_leaving && d.id == m_leaveId) {
                m_launchTex = std::move(tex);
                m_launchTexId = d.id;
                m_launchTexIn = m_time;
            }
        } else if (d.what == kStock) {
            it->second.stock = std::move(tex);
        } else if (d.what == kTile) {
            it->second.tile = std::move(tex);
            it->second.tileKind = d.kind;
            it->second.tileIn = m_time;
        } else if (d.what == kIcon) {
            it->second.icon = std::move(tex);
            it->second.iconKind = d.kind;
            if (d.seed.a > 0.f && it->second.seed.a <= 0.f) it->second.seed = d.seed; // (a cover's comes first)
            it->second.iconAgain = d.again;
            if (d.again) { // asked again in a while, for its title picture
                // (another picture thread's search: those take seconds, and every
                // ask meanwhile read, decoded and uploaded the plain icon again)
                it->second.iconAsked = false;
                it->second.retryAt = m_time + 10.f;
            }
        } else if (d.what == kBackground) {
            it->second.bg = std::move(tex);
            it->second.bgKind = d.kind;
            it->second.bgIn = m_time; // it sharpens in over the stand-in
            if (d.id == selected && m_bgId != d.id) {
                m_bgPrevId = m_bgId;
                m_bgId = d.id;
                m_bgFade = 0.f;
            }
        } else {
            it->second.card = std::move(tex);
            it->second.kind = d.kind;
            if (d.seed.a > 0.f) it->second.seed = d.seed;
            it->second.cardIn = m_time;
            // Its very small copy stays under it (drawCards): a cover let go shows
            // that until it's back, never a blank card.
            if (!d.small.empty() && (d.kind == ArtKind::Grid || d.kind == ArtKind::Box) && !m_thumbs.count(d.id)) {
                auto small = std::make_unique<nxui::Texture>();
                if (reserveArtwork(65536) == Admit::kYes && small->loadFromPixels(app().gpu(), app().renderer(), d.small.data(), d.sw, d.sh))
                    m_thumbs[d.id] = {std::move(small), m_time, d.kind, seedOf(d.small.data(), d.sw, d.sh)};
            }
            if (!m_perfFirstCard && d.id == selected) {
                m_perfFirstCard = true;
                char line[64];
                std::snprintf(line, sizeof(line), "the chosen card's picture showed at %.0f ms", sinceStartMs());
                perfLine(line);
            }
        }
        char diagnostic[180];
        std::snprintf(diagnostic, sizeof(diagnostic), "[ART] title=%016llX upload=%.2fms cache_used=%llu budget=%llu",
                      static_cast<unsigned long long>(d.id), ticksMs(armGetSystemTick() - uploadStart),
                      static_cast<unsigned long long>(app().gpu().imageMemoryUsed()),
                      static_cast<unsigned long long>(kArtworkBudget));
        perfLine(diagnostic);
        if (d.id == selected && it->second.selectedTick) {
            char visible[100];
            std::snprintf(visible, sizeof(visible), "[ART] title=%016llX kind=%d visible_after=%.2fms",
                          static_cast<unsigned long long>(d.id), d.what,
                          ticksMs(armGetSystemTick() - it->second.selectedTick));
            perfLine(visible);
        }
        ++m_perfUploads;
        m_artArrivedAt = m_time; // (it fades in behind the glass: the blurred copy follows)
    }
    if (batch) app().gpu().endTextureUploadBatch();

    // Budget admission performs LRU retirement; no periodic distance-based
    // purge competes with it. Deferred resources stay charged by GpuDevice.

}

void CardsActivity::forgetAllArt(bool files) {
    {
        std::lock_guard<std::mutex> lk(m_mu);
        m_jobs.clear();
        m_idleJobs.clear();
        m_done.clear();
    }
    m_cv.notify_all(); // (a worker waiting for room in m_done has it now)
    app().gpu().waitIdle(); // they may still be drawing
    if (files)
        for (auto& page : m_pages)
            for (const Game& g : page) forgetArt(g.id);
    m_art.clear();
    m_thumbs.clear(); // (the small copies of the old pictures)
    ++m_artGen;
    m_bgId = m_bgPrevId = 0;
    wantArt();
}

// ---------------------------------------------------------------- the lists

void CardsActivity::selectById(std::uint64_t id) {
    // Back from something started on your own page: there. Else the page you're on (a card
    // can be on your own page too), else wherever it is.
    std::vector<int> pages;
    const int mine = m_settings.lastPage;
    if (id == m_backTo && mine >= kPageCount && mine < pageCount() && !pageHidden(mine)) pages.push_back(mine);
    pages.push_back(m_page);
    for (int p = 0; p < pageCount(); ++p) pages.push_back(p);
    for (int p : pages)
        for (size_t i = 0; i < pageGames(p).size(); ++i)
            if (pageGames(p)[i].id == id) {
                m_page = p;
                m_sels[p] = static_cast<int>(i);
                m_scroll = static_cast<float>(i);
                return;
            }
}

// The game you came back from: its play statistics (asked in onCreate) on its card,
// and in its new place when the games are sorted by them, still chosen.
void CardsActivity::takeBackStats() {
    const BackStats r = m_backStatsJob.get();
    char line[96];
    std::snprintf(line, sizeof(line), "the game's statistics read in %.0f ms (off the screen's thread)", r.ms);
    perfLine(line);
    if (!r.ok) return;
    for (auto& page : m_pages)
        for (Game& g : page)
            if (g.id == r.id && g.path.empty() && g.action.empty()) {
                g.lastPlayed = r.st.last;
                // (play time and launches come from the event log, read by the stats
                // job a few seconds on, off the screen's thread: the statistics call's differ)
                if (!r.st.perUser) {
                    g.playSeconds = r.st.seconds;
                    g.launches = r.st.launches;
                }
            }
    // Sorted again only when it moved (as sortGames orders them). The pictures stay as
    // asked: requeueArt let go of what was being read and asked for it again, and the
    // game's card and background were read twice (the workers had them already).
    // wantArt moves what's queued to its new place and drops what's now far.
    const auto first = [this](const Game& a, const Game& b) {
        if (m_settings.sort == 2) return a.playSeconds != b.playSeconds ? a.playSeconds > b.playSeconds : a.order < b.order;
        return a.lastPlayed != b.lastPlayed ? a.lastPlayed > b.lastPlayed : a.order < b.order;
    };
    const auto& list = m_pages[kGames];
    const bool moved = std::adjacent_find(list.begin(), list.end(),
                                          [&](const Game& a, const Game& b) { return first(b, a); }) != list.end();
    if (moved && m_backTo == r.id && (m_settings.sort == 0 || m_settings.sort == 2)) {
        sortGames(m_settings.sort, false, false);
        selectById(m_backTo);
        wantArt();
    }
}

void CardsActivity::select(int index) {
    m_backTo = 0; // you've moved on
    m_artRadius = 12; // browsing: the covers are wanted at once now
    auto& page = games();
    if (page.empty()) return;
    index = std::clamp(index, 0, static_cast<int>(page.size()) - 1);
    if (index == sel()) return;
    sel() = index;
    m_audio.play("navigation");
    m_detailIn = m_settings.motion ? 0.f : 1.f;
    m_sheen = m_settings.motion ? 0.f : 1.f;
    const std::uint64_t id = page[(size_t)index].id;
    // Insert before obtaining the entry: insertion can rehash the map and
    // invalidate an iterator saved by find(), including the old end().
    auto& art = m_art[id];
    art.lastAccess = ++m_artAccess;
    art.selectedTick = armGetSystemTick();
    char cacheLine[100];
    std::snprintf(cacheLine, sizeof(cacheLine), "[ART] title=%016llX cache=%s",
                  static_cast<unsigned long long>(id), art.bg ? "HIT" : "MISS");
    perfLine(cacheLine);
    // The background follows at once: its own picture if it's here, else the
    // card's art stands in until it comes (drawBackground), instead of the
    // last game's staying up for the seconds a 1280-wide picture can take.
    if (m_bgId != id) {
        m_bgPrevId = m_bgId;
        m_bgId = id;
        m_bgFade = 0.f;
    }
    wantArt();
}

int CardsActivity::pagePos(int page) const {
    for (int i = 0; i < pageCount(); ++i)
        if (m_settings.pageOrder[(size_t)i] == page) return i;
    return 0;
}

void CardsActivity::dropHidden(std::vector<Game>& list) const {
    if (m_settings.hiddenCards.empty()) return;
    list.erase(std::remove_if(list.begin(), list.end(),
                              [this](const Game& g) { return m_settings.hiddenCards.count(idText(g.id)) > 0; }),
               list.end());
}

void CardsActivity::hideCard(const Game& source) {
    const Game g = source;
    LibraryEdit edit(*this);
    const std::uint64_t id = g.id;
    m_settings.hiddenCards[idText(id)] = g.name;
    for (int p = 0; p < pageCount(); ++p) {
        auto& page = m_pages[p];
        page.erase(std::remove_if(page.begin(), page.end(), [id](const Game& x) { return x.id == id; }), page.end());
        m_sels[p] = std::clamp(m_sels[p], 0, std::max(0, static_cast<int>(page.size()) - 1));
    }
    m_scroll = static_cast<float>(sel());
    saveLists(m_pages[kGames], homebrewToSave());
    m_settings.save();
    m_audio.play("toggle_off");
    say(trf("{game} is hidden: Settings > Home brings it back.", {g.name}));
    wantArt();
}

// Settings > Home > Hidden cards: A brings one back.
void CardsActivity::openHiddenCards() {
    std::vector<MenuItem> items;
    for (const auto& card : m_settings.hiddenCards) {
        const std::string key = card.first, name = card.second;
        items.push_back(action(name, [this, key, name]() {
            m_settings.hiddenCards.erase(key);
            m_settings.save();
            startListRefresh(false);
            say(trf("{game} comes back in a moment.", {name}));
        }));
    }
    if (items.empty()) items.push_back(info("Nothing hidden", nullptr));
    items.push_back(action("Done", [] {}));
    openMenu("Hidden cards", std::move(items));
}

bool CardsActivity::pageHidden(int page) const {
    const auto& hidden = m_settings.hiddenPages;
    return std::find(hidden.begin(), hidden.end(), page) != hidden.end();
}

int CardsActivity::firstShownPage() const {
    for (int page : m_settings.pageOrder)
        if (!pageHidden(page)) return page;
    return m_settings.pageOrder[0]; // (one always shows)
}

void CardsActivity::switchPage(int dir) {
    int pos = pagePos(m_page);
    for (int i = 0; i < pageCount(); ++i) { // the next page shown: hidden ones are skipped
        pos = (pos + (dir > 0 ? 1 : -1) + pageCount()) % pageCount();
        if (!pageHidden(m_settings.pageOrder[(size_t)pos])) break;
    }
    goToPage(m_settings.pageOrder[(size_t)pos], dir > 0 ? 1 : -1);
}

void CardsActivity::goToPage(int page, int dir) {
    if (page == m_page) return;
    if (dir == 0) dir = pagePos(page) > pagePos(m_page) ? 1 : -1;
    m_backTo = 0;
    m_artRadius = 12; // browsing: the covers are wanted at once now
    // The Homebrew page: .nro apps added a while ago show (read on a thread).
    if (page == kHomebrew && static_cast<long long>(std::time(nullptr)) - m_settings.listsAt > 120) startListRefresh();
    if (m_moving) finishMove(true);
    if (page >= kPageCount) rebuildCustomPages(); // (play times and the like, as they are now)
    m_page = page;
    m_pageDir = dir > 0 ? 1 : -1;
    m_pageIn = m_settings.motion ? 0.f : 1.f;
    m_detailIn = m_pageIn;
    m_scroll = static_cast<float>(sel());
    m_zone = Zone::Cards;
    m_audio.play("tab_transition");
    m_bgPrevId = m_bgId; // the new page's art fades in over the old
    m_bgFade = 0.f;
    const Game* cur = current();
    m_bgId = cur ? cur->id : 0;
    // The grid starts on the new list's page, its cursor appearing there.
    m_gridShown = m_gridFrom = std::max(0, sel()) / m_gridPer;
    m_gridSlideT = 1.f;
    m_gridFocus = m_gridUnfocus = -1;
    m_curInit = false;
    m_pillShown.clear();
    m_dotsPage = -1;
    requeueArt(); // what's near has changed
}

void CardsActivity::requeueArt() {
    {
        std::lock_guard<std::mutex> lk(m_mu);
        m_jobs.clear();
        m_idleJobs.clear();
    }
    // Everything asked for and not here yet may have been in the queue: asked
    // again where it's wanted now. (Icons were left out after a new order: a
    // title picture asked for then never came.)
    for (auto& [id, art] : m_art) {
        if (!art.card) art.cardAsked = false;
        if (!art.bg) art.bgAsked = false;
        if (!art.icon) art.iconAsked = false;
        if (!art.stock) art.stockAsked = false;
        if (!art.tile) art.tileAsked = false;
    }
    wantArt();
}

void CardsActivity::sortGames(int sort, bool keepChoice, bool requeue) {
    LibraryEdit edit(*this);
    auto& page = m_pages[kGames];
    const std::uint64_t keep = page.empty() ? 0 : page[(size_t)std::clamp(m_sels[kGames], 0, (int)page.size() - 1)].id;
    m_settings.sort = std::clamp(sort, 0, kSorts - 1);
    if (m_settings.sort == 5) askGenres();
    if (m_settings.sort == 3) {
        applyOrder(kGames);
    } else {
        std::stable_sort(page.begin(), page.end(), [&](const Game& a, const Game& b) {
            switch (m_settings.sort) {
                case 1: return lower(a.name) < lower(b.name);
                case 4: { // the most players first; then (none online) A-Z
                    const int na = onlineOf(a), nb = onlineOf(b);
                    return na != nb ? na > nb : lower(a.name) < lower(b.name);
                }
                case 5: { // by genre, A-Z inside each; no genre known last
                    const auto ga = m_genres.find(a.id), gb = m_genres.find(b.id);
                    const std::string sa = ga == m_genres.end() ? std::string() : lower(ga->second);
                    const std::string sb = gb == m_genres.end() ? std::string() : lower(gb->second);
                    if (sa.empty() != sb.empty()) return !sa.empty();
                    return sa != sb ? sa < sb : lower(a.name) < lower(b.name);
                }
                case 2: return a.playSeconds != b.playSeconds ? a.playSeconds > b.playSeconds : a.order < b.order;
                default: return a.lastPlayed != b.lastPlayed ? a.lastPlayed > b.lastPlayed : a.order < b.order;
            }
        });
    }
    // Favourites first, whatever the sort (in its order among themselves).
    std::stable_partition(page.begin(), page.end(), [this](const Game& g) { return isFavourite(g.id); });
    m_sels[kGames] = 0;
    for (size_t i = 0; keepChoice && i < page.size(); ++i)
        if (page[i].id == keep) m_sels[kGames] = static_cast<int>(i);
    if (m_page == kGames) m_scroll = static_cast<float>(m_sels[kGames]);
    if (requeue) requeueArt();
}

int CardsActivity::onlineOf(const Game& game) const {
    int n = 0;
    const auto it = m_players.find(game.id);
    if (it != m_players.end()) n = std::max(0, it->second);
    for (const NextendoGame& g : m_nextendoGames) // (one lobby for several titles: Scarlet and Violet)
        if (std::find(g.titles.begin(), g.titles.end(), game.id) != g.titles.end()) n = std::max(n, g.players);
    return n;
}

bool CardsActivity::isFavourite(std::uint64_t id) {
    if (!id) return false;
    if (m_favDirty) {
        m_favIds.clear();
        for (const std::string& hex : m_settings.favourites) m_favIds.insert(std::strtoull(hex.c_str(), nullptr, 16));
        m_favDirty = false;
    }
    return m_favIds.count(id) > 0;
}

void CardsActivity::toggleFavourite(const Game& game) {
    if (!game.id) return;
    auto& list = m_settings.favourites;
    const std::string hex = idText(game.id);
    const bool was = isFavourite(game.id);
    if (was) list.erase(std::remove(list.begin(), list.end(), hex), list.end());
    else list.push_back(hex);
    m_favDirty = true;
    m_settings.save();
    m_audio.play(was ? "toggle_off" : "toggle_on");
    sortGames(m_settings.sort); // (to the front, or back to its place)
    say(trf(was ? "{game} isn't a favourite now." : "{game} is a favourite: first on the Games page.", {game.name}));
}

void CardsActivity::jumpTo(int page, int index) {
    closeMenu();
    m_zone = Zone::Cards;
    m_crossSystem = false;
    if (page != m_page) {
        m_sels[page] = index; // goToPage reads the selection after the page changes
        goToPage(page, 0);
    } else {
        select(index);
    }
}

// Search: every word typed somewhere in the name (any case). One game: there
// at once; more: a list of them to pick from.
void CardsActivity::searchGames() {
    askText("Search games", "Any part of a game's name", "", 64, [this](const std::string& text) {
        std::vector<std::string> words;
        {
            std::string w;
            for (char c : lower(text) + " ") {
                if (c == ' ') {
                    if (!w.empty()) words.push_back(w);
                    w.clear();
                } else {
                    w += c;
                }
            }
        }
        if (words.empty()) return;
        struct Hit { int page, index; std::string name; };
        std::vector<Hit> hits;
        std::unordered_set<std::uint64_t> seen; // (a game on a custom page too: once, its own page first)
        auto look = [&](int p) {
            const auto& list = pageGames(p);
            for (size_t i = 0; i < list.size(); ++i) {
                const Game& g = list[i];
                const std::string name = lower(g.name);
                bool all = true;
                for (const std::string& w : words) all = all && name.find(w) != std::string::npos;
                if (!all || (g.id && !seen.insert(g.id).second)) continue;
                hits.push_back({p, static_cast<int>(i), g.name});
            }
        };
        for (int p = 0; p < pageCount(); ++p)
            if (!pageHidden(p)) look(p);
        if (hits.empty()) {
            say(trf("No game called \"{words}\".", {text}));
            return;
        }
        if (hits.size() == 1) {
            jumpTo(hits[0].page, hits[0].index);
            m_audio.play("tab_transition");
            return;
        }
        std::vector<MenuItem> items;
        for (const Hit& h : hits) {
            MenuItem item = action(h.name, [this, h]() { jumpTo(h.page, h.index); });
            item.value = [this, p = h.page]() { return pageName(p); };
            items.push_back(std::move(item));
        }
        openMenu(trf("{n} games", {std::to_string(hits.size())}), std::move(items));
    });
}

// Nextendo: people came online in one of his games (none to some, between
// two live counts). Each game at most once in 30 minutes; several at once,
// one notice. The first count after a start is only the baseline.
void CardsActivity::checkNextendoAlerts() {
    std::map<std::uint64_t, int> now;
    std::map<std::uint64_t, std::string> names;
    for (int p = 0; p < pageCount(); ++p)
        for (const Game& g : pageGames(p)) {
            if (!g.id || g.homebrew || !g.action.empty() || now.count(g.id)) continue;
            now[g.id] = onlineOf(g);
            names[g.id] = g.name;
        }
    const bool had = m_alertBaseline;
    std::swap(m_alertPrev, now); // (now: the last ones)
    m_alertBaseline = true;
    if (!had || !m_settings.nextendoAlerts) return;
    std::vector<std::pair<std::string, int>> came;
    for (const auto& [id, n] : m_alertPrev) {
        const auto before = now.find(id);
        if (n <= 0 || (before != now.end() && before->second > 0)) continue;
        const auto told = m_alertAt.find(id);
        if (told != m_alertAt.end() && m_time - told->second < 1800.f) continue;
        m_alertAt[id] = m_time;
        came.emplace_back(names[id], n);
    }
    if (came.empty()) return;
    if (came.size() == 1)
        notifyCard(came[0].first, trf(came[0].second == 1 ? "{n} player online now" : "{n} players online now",
                                      {std::to_string(came[0].second)}), "nextendo");
    else
        notifyCard(trf("{n} of your games have players", {std::to_string(came.size())}),
                   came[0].first + ", " + came[1].first + (came.size() > 2 ? ", ..." : ""), "nextendo");
}

void CardsActivity::askGenres() {
    std::vector<std::uint64_t> want;
    for (int p = 0; p < kPageCount; ++p)
        for (const Game& g : m_pages[p])
            if (!g.homebrew && g.id && g.action.empty() && !m_infos.count(g.id) && m_genreAsked.insert(g.id).second) // (homebrew: not on the eShop)
                want.push_back(g.id);
    std::lock_guard<std::mutex> lk(m_mu);
    for (std::uint64_t id : want)
        if (!m_genresIn.count(id) && std::find(m_genreWant.begin(), m_genreWant.end(), id) == m_genreWant.end())
            m_genreWant.push_back(id);
    m_cv.notify_all();
}

// My order (Plus > Rearrange): the saved ids first, in their order; the rest after
// (games by title, the rest as they were).
void CardsActivity::applyOrder(int page) {
    LibraryEdit edit(*this);
    const auto& saved = m_settings.order[page];
    auto& list = m_pages[page];
    std::unordered_map<std::string, int> at;
    for (size_t i = 0; i < saved.size(); ++i) at.emplace(saved[i], static_cast<int>(i));
    auto rank = [&](const Game& g) {
        auto it = at.find(idText(g.id));
        return it == at.end() ? 1 << 30 : it->second;
    };
    std::stable_sort(list.begin(), list.end(), [&](const Game& a, const Game& b) {
        const int ra = rank(a), rb = rank(b);
        if (ra != rb) return ra < rb;
        return page == kGames ? lower(a.name) < lower(b.name) : a.order < b.order;
    });
}

// Coming from SwitchU: its own order (layout.json's slots, its empty ones left
// out) becomes My order on the Games page, once (forwarders are with the games
// here as there). Anything SwitchU didn't have goes after, by title.
void CardsActivity::takeSwitchUOrder() {
    if (m_settings.switchuOrder) return;
    m_settings.switchuOrder = true; // (once, whatever it finds)
    // Only for someone with no order of their own here yet: taken over a My
    // order already arranged in CardsNX, an update threw that order away.
    if (!m_settings.order[kGames].empty()) {
        m_settings.save();
        return;
    }
    std::ifstream f("sdmc:/config/CardsNX/layout.json");
    nlohmann::json j;
    try {
        if (f) f >> j;
    } catch (...) {
        j = nullptr;
    }
    std::vector<std::string> order;
    if (j.is_object() && j.contains("slots") && j["slots"].is_array())
        for (const auto& v : j["slots"]) {
            std::uint64_t id = 0;
            if (v.is_string()) id = std::strtoull(v.get<std::string>().c_str(), nullptr, 16);
            else if (v.is_number_unsigned()) id = v.get<std::uint64_t>();
            if (id) order.push_back(idText(id));
        }
    if (order.empty()) {
        m_settings.save();
        return;
    }
    m_settings.order[kGames] = std::move(order);
    m_settings.sort = 3;
    m_settings.save();
    char line[96];
    std::snprintf(line, sizeof(line), "SwitchU's order taken as My order (%zu titles)", m_settings.order[kGames].size());
    perfLine(line);
    say("Your games are in SwitchU's order.");
}

void CardsActivity::saveOrder(int page) {
    LibraryEdit edit(*this);
    auto& saved = page >= kPageCount ? m_settings.customPages[page - kPageCount].titles : m_settings.order[page];
    saved.clear();
    for (const Game& g : m_pages[page]) saved.push_back(idText(g.id));
    m_settings.save();
}

// A game was installed, updated or removed, or a game card went in or out:
// the installed titles are read again on a thread once the changes stop (an
// update sends them all the time it installs; every one used to read every
// .nro on the SD card again, and HOME lagged until it was done).
void CardsActivity::reloadGames() {
    m_gamesChangedIn = 3.f;
}

void CardsActivity::invalidateGameCard(std::uint32_t error) {
    clearGameCardPresentation();
    ++m_gameCardGeneration;
    m_gameCard = GameCardState{};
    m_gameCardMountError = error;
    if (error) {
        m_gameCard.status = GameCardStatus::Error;
        m_gameCard.error = error;
    }
    m_gameCardIn = 0.f;
    m_gameCardCheckingFor = 0.f;
}

void CardsActivity::clearGameCardPresentation() {
    if (!m_gameCardPinned) return;
    const int previous = sel();
    for (int page = 0; page < pageCount(); ++page) {
        const auto& view = m_gameCardPages[page];
        const int index = std::clamp(m_sels[page], 0, std::max(0, static_cast<int>(view.size()) - 1));
        const std::uint64_t id = view.empty() ? 0 : view[static_cast<size_t>(index)].id;
        const auto& source = m_pages[page];
        m_gameCardDetachedSel[page] = std::none_of(source.begin(), source.end(), [id](const Game& game) {
            return game.id == id;
        }) ? id : 0;
        m_sels[page] = gameCardSelection(source, id, index);
    }
    m_gameCardPinned = false;
    m_scroll += static_cast<float>(sel() - previous);
}

void CardsActivity::refreshGameCardPresentation() {
    if (m_gameCardEditDepth || m_moving || m_leaving) return;
    clearGameCardPresentation();
    // What's shown is m_pages with two changes: the inserted cartridge first
    // (Settings > Game card), and the games moved onto a custom page left off
    // their own page. m_pages keeps every game, so nothing is lost: a page
    // deleted or hidden, or a game taken off it, and it's back as it was.
    const bool pin = m_settings.pinGameCard() && m_gameCard.status == GameCardStatus::Ready;
    const auto moved = movedToCustomPages();
    if (!pin && moved.empty()) {
        for (auto& id : m_gameCardDetachedSel) id = 0;
        return;
    }
    std::vector<Game> inserted = pin ? m_gameCard.games : std::vector<Game>{};
    dropHidden(inserted);
    for (Game& title : inserted) {
        const auto currentFlags = title.flags;
        for (int page = 0; page < pageCount(); ++page)
            for (const Game& game : m_pages[page])
                if (game.id == title.id) title = game;
        title.flags = currentFlags;
    }
    const int previous = sel();
    for (int page = 0; page < pageCount(); ++page) {
        const auto& source = m_pages[page];
        const int index = std::clamp(m_sels[page], 0, std::max(0, static_cast<int>(source.size()) - 1));
        const std::uint64_t id = m_gameCardDetachedSel[page] ? m_gameCardDetachedSel[page]
                                : source.empty() ? 0 : source[static_cast<size_t>(index)].id;
        if (page < kPageCount && !moved.empty()) {
            std::vector<Game> kept;
            kept.reserve(source.size());
            for (const Game& game : source)
                if (!moved.count(game.id)) kept.push_back(game);
            m_gameCardPages[page] = presentGameCards(kept, inserted);
        } else {
            m_gameCardPages[page] = presentGameCards(source, inserted);
        }
        m_sels[page] = gameCardSelection(m_gameCardPages[page], id, index);
        m_gameCardDetachedSel[page] = 0;
    }
    m_gameCardPinned = true;
    m_scroll += static_cast<float>(sel() - previous);
    requeueArt();
}

// Every title moved onto a custom page that shows (a hidden page gives its games back).
std::unordered_set<std::uint64_t> CardsActivity::movedToCustomPages() const {
    std::unordered_set<std::uint64_t> out;
    for (int page = kPageCount; page < pageCount(); ++page) {
        if (pageHidden(page)) continue;
        for (const auto& id : m_settings.customPages[static_cast<size_t>(page - kPageCount)].moved) {
            const std::uint64_t n = std::strtoull(id.c_str(), nullptr, 16);
            if (n) out.insert(n);
        }
    }
    return out;
}

void CardsActivity::updateGameCard(float dt) {
    if (m_leaving) return;
    if (m_gameCard.status == GameCardStatus::Checking) m_gameCardCheckingFor += dt;
    if (m_gameCardJob.valid() && m_gameCardJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        GameCardState next = m_gameCardJob.get();
        if (m_gameCardJobGeneration == m_gameCardGeneration) {
            LibraryEdit edit(*this);
            if (next.status == GameCardStatus::Ready) {
                m_gameCardMountError = 0;
                m_gameCardCheckingFor = 0.f;
                if (next.game.name.empty()) next.game.name = m_gameCard.game.name;
                if (!next.icon.empty()) {
                    auto texture = std::make_unique<nxui::Texture>();
                    if (texture->loadFromMemory(app().gpu(), app().renderer(), next.icon.data(), next.icon.size(), 64))
                        m_gameCardIcon = std::move(texture);
                    else m_gameCardIcon.reset();
                } else if (next.game.id != m_gameCard.game.id) m_gameCardIcon.reset();
                for (auto& page : m_pages)
                    for (Game& game : page) {
                        game.flags &= ~switchu::ns::AppViewFlag_IsGameCardInserted;
                        for (const Game& title : next.games)
                            if (game.id == title.id) game.flags = title.flags;
                    }
            } else {
                m_gameCardIcon.reset();
                if (next.status == GameCardStatus::Absent) {
                    m_gameCardMountError = 0;
                    m_gameCardCheckingFor = 0.f;
                    for (auto& page : m_pages)
                        for (Game& game : page) game.flags &= ~switchu::ns::AppViewFlag_IsGameCardInserted;
                } else if (next.status == GameCardStatus::Checking && m_gameCardMountError) {
                    next.status = GameCardStatus::Error;
                    next.error = m_gameCardMountError;
                } else if (next.status == GameCardStatus::Checking && m_gameCardCheckingFor >= 10.f) {
                    next.status = GameCardStatus::Error;
                }
            }
            const bool changed = next.status != m_gameCard.status || next.error != m_gameCard.error ||
                next.games.size() != m_gameCard.games.size() ||
                !std::equal(next.games.begin(), next.games.end(), m_gameCard.games.begin(),
                            [](const Game& first, const Game& second) { return first.id == second.id; });
            next.icon.clear();
            m_gameCard = std::move(next);
            if (changed) {
                char line[160];
                std::snprintf(line, sizeof(line), "game card: status=%d title=%016llX result=0x%X",
                              static_cast<int>(m_gameCard.status), static_cast<unsigned long long>(m_gameCard.game.id),
                              m_gameCard.error);
                perfLine(line);
                for (const Game& title : m_gameCard.games) {
                    std::snprintf(line, sizeof(line), "game card title: %016llX",
                                  static_cast<unsigned long long>(title.id));
                    perfLine(line);
                }
            }
        }
    }
    if ((m_gameCardIn -= dt) <= 0.f && !m_gameCardJob.valid()) {
        m_gameCardIn = m_gameCard.status == GameCardStatus::Checking ? 0.5f : 2.f;
        const std::uint64_t known = m_gameCard.status == GameCardStatus::Ready && m_gameCardIcon
                                      ? m_gameCard.game.id : 0;
        const auto knownGames = m_gameCard.status == GameCardStatus::Ready ? m_gameCard.games : std::vector<Game>{};
        m_gameCardJobGeneration = m_gameCardGeneration;
        m_gameCardJob = std::async(std::launch::async, [known, knownGames]() {
            offScreenCore();
            return readGameCard(known, knownGames);
        });
    }
}

// The real lists, read on a thread, replace last time's. Where you are stays:
// the first card stays first, a card further along stays chosen.
void CardsActivity::takeLists(Lists lists) {
    app().requestRedraw(); // new or removed cards: drawn now, even in deep idle
    LibraryEdit edit(*this);
    dropHidden(lists.games);
    dropHidden(lists.homebrew);
    // What was there: what's new is said and chosen (Settings > Look for new software, or found by itself).
    std::vector<std::uint64_t> before = m_scanBefore;
    if (!m_scanAsked)
        for (int p : {static_cast<int>(kGames), static_cast<int>(kHomebrew), static_cast<int>(kMedia)})
            for (const Game& g : m_pages[p]) before.push_back(g.id);
    char line[120];
    std::snprintf(line, sizeof(line), "%s read again in %.0f ms (%zu games, %zu homebrew)",
                  lists.gamesOnly ? "installed titles" : "lists", lists.ms, lists.games.size(), lists.homebrew.size());
    perfLine(line);
    if (!lists.gamesOnly) {
        m_settings.listsAt = static_cast<long long>(std::time(nullptr));
        m_settings.save();
    }
    auto chosen = [this](int p) -> std::uint64_t {
        const auto& page = m_pages[p];
        return m_sels[p] >= 0 && m_sels[p] < static_cast<int>(page.size()) ? page[(size_t)m_sels[p]].id : 0;
    };
    const std::uint64_t keep[2] = {chosen(kGames), chosen(kHomebrew)};
    if (lists.titles != m_settings.titles) m_settings.picturesAt = 0; // new software: its pictures next
    m_settings.titles = lists.titles;
    if (!lists.gamesOnly) m_settings.nroHash = lists.nroHash;
    m_settings.save();
    if (lists.gamesOnly) { // the .nro apps as they were (wherever they are), then the new NRO forwarders
        std::vector<Game> all;
        for (Game& g : homebrewToSave())
            if (!g.path.empty()) all.push_back(std::move(g));
        for (const Game& g : m_pages[kGames])
            if (!g.path.empty()) all.push_back(g); // moved onto Games: placed there again
        std::sort(all.begin(), all.end(), [](const Game& a, const Game& b) { return a.order < b.order; });
        all.insert(all.end(), std::make_move_iterator(lists.homebrew.begin()), std::make_move_iterator(lists.homebrew.end()));
        for (size_t i = 0; i < all.size(); ++i) all[i].order = static_cast<int>(i);
        lists.homebrew = std::move(all);
    }
    // Play times and last played stay as they were (the stats job reads them, not the lists).
    std::unordered_map<std::uint64_t, const Game*> had;
    for (const auto& page : m_pages)
        for (const Game& g : page) had[g.id] = &g;
    for (auto* list : {&lists.games, &lists.homebrew})
        for (Game& g : *list)
            if (const auto it = had.find(g.id); it != had.end() && !g.lastPlayed && !g.playSeconds) {
                g.lastPlayed = it->second->lastPlayed;
                g.playSeconds = it->second->playSeconds;
                g.launches = it->second->launches;
            }
    m_pages[kGames] = std::move(lists.games);
    m_pages[kHomebrew] = std::move(lists.homebrew);
    splitMedia();
    applyNames();
    applyOrder(kHomebrew);
    sortGames(m_settings.sort, false);
    for (int p = kGames; p <= kHomebrew; ++p) {
        m_sels[p] = 0;
        for (size_t i = 0; keep[p] && i < m_pages[p].size(); ++i)
            if (m_pages[p][i].id == keep[p]) m_sels[p] = static_cast<int>(i);
    }
    rebuildCustomPages();
    m_scroll = static_cast<float>(sel());
    if (m_backTo) selectById(m_backTo);
    saveLists(m_pages[kGames], homebrewToSave());
    wantArt();
    std::string found; // what's new, and on which page
    int count = 0;
    for (int p : {static_cast<int>(kGames), static_cast<int>(kHomebrew), static_cast<int>(kMedia)})
        for (size_t i = 0; i < m_pages[p].size(); ++i) {
            const Game& g = m_pages[p][i];
            if (!g.action.empty() || std::find(before.begin(), before.end(), g.id) != before.end()) continue;
            if (++count <= 3) found += (found.empty() ? "" : ", ") + g.name + " (" + pageName(p) + ")";
            if (m_scanAsked && count == 1 && p == m_page && !before.empty()) m_sels[p] = static_cast<int>(i);
        }
    if (m_scanAsked || (count > 0 && !before.empty()))
        say(count == 0 ? "Nothing new: everything installed is on HOME."
                       : count > 3 ? trf("Found {list} and {n} more", {found, std::to_string(count - 3)})
                                   : trf("Found {list}", {found}));
    m_scanAsked = false;
}

void CardsActivity::splitMedia() {
    LibraryEdit edit(*this);
    auto& games = m_pages[kGames];
    auto& homebrew = m_pages[kHomebrew];
    std::vector<Game> media;
    auto listed = [](const std::vector<std::string>& list, const Game& g) {
        const std::string key = g.path.empty() ? idText(g.id) : g.path;
        return std::find(list.begin(), list.end(), key) != list.end();
    };
    // Moved by hand between Games and Homebrew first (+ > Move to ...); Media takes from Homebrew.
    for (auto it = games.begin(); it != games.end();) {
        if (listed(m_settings.gamesOut, *it)) {
            homebrew.push_back(std::move(*it));
            it = games.erase(it);
        } else {
            ++it;
        }
    }
    // Installed NRO forwarders are with the games, as on the console's own HOME
    // and SwitchU's (+ > Move to Homebrew / Media keeps one off, by gamesOut).
    for (auto it = homebrew.begin(); it != homebrew.end();) {
        const bool forwarder = it->homebrew && it->path.empty() && it->action.empty();
        if (m_settings.forwardersOnGames && forwarder && !listed(m_settings.gamesOut, *it) && !listed(m_settings.mediaIn, *it)) {
            games.push_back(std::move(*it));
            it = homebrew.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = homebrew.begin(); it != homebrew.end();) {
        if (listed(m_settings.gamesIn, *it)) {
            games.push_back(std::move(*it));
            it = homebrew.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = homebrew.begin(); it != homebrew.end();) {
        const bool own = !it->path.empty() && mediaAppOf(it->name, it->path); // Adam's media apps, by name
        if ((own && !listed(m_settings.mediaOut, *it)) || listed(m_settings.mediaIn, *it)) {
            media.push_back(std::move(*it));
            it = homebrew.erase(it);
        } else {
            ++it;
        }
    }
    for (const MediaApp& m : kMediaApps) { // not on the SD card, but on GitHub: a card to get it
        if (!m.url) continue;
        bool have = false; // (on either page: one moved to Homebrew is had too)
        for (const Game& g : media) have |= mediaAppOf(g.name, g.path) == &m;
        for (const Game& g : homebrew) have |= !g.path.empty() && mediaAppOf(g.name, g.path) == &m;
        if (have) continue;
        Game g;
        g.name = m.name;
        g.author = "Get it from GitHub";
        g.path = m.path;
        g.action = "get";
        g.homebrew = true;
        g.id = 0xFD00000000000000ULL | (std::hash<std::string>{}(g.path) & 0x00FFFFFFFFFFFFFFULL);
        media.push_back(std::move(g));
    }
    for (size_t i = 0; i < media.size(); ++i) media[i].order = static_cast<int>(i);
    m_pages[kMedia] = std::move(media);
    applyOrder(kMedia);
    m_sels[kMedia] = std::clamp(m_sels[kMedia], 0, std::max(0, static_cast<int>(m_pages[kMedia].size()) - 1));
}

// + > Move to Games / Homebrew / Media: anything onto any of the three (a port
// with the games, a game with the media apps). Kept by .nro path or title ID.
void CardsActivity::moveToPage(const Game& source, int to) {
    const Game g = source;
    LibraryEdit edit(*this);
    const std::string key = g.path.empty() ? idText(g.id) : g.path;
    for (auto* list : {&m_settings.mediaIn, &m_settings.mediaOut, &m_settings.gamesIn, &m_settings.gamesOut})
        list->erase(std::remove(list->begin(), list->end(), key), list->end());
    const bool ownMedia = !g.path.empty() && mediaAppOf(g.name, g.path); // goes to Media by itself
    const bool forwarder = m_settings.forwardersOnGames && g.homebrew && g.path.empty() && g.action.empty(); // with the games by itself
    if (to == kGames && g.homebrew && !forwarder) m_settings.gamesIn.push_back(key);
    if (to != kGames && (!g.homebrew || forwarder)) m_settings.gamesOut.push_back(key);
    if (to == kMedia && !ownMedia) m_settings.mediaIn.push_back(key);
    if (to == kHomebrew && ownMedia) m_settings.mediaOut.push_back(key);
    // Every game and app back where it was read, then placed again.
    std::vector<Game> games, homebrew;
    for (int p : {static_cast<int>(kGames), static_cast<int>(kHomebrew), static_cast<int>(kMedia)})
        for (Game& x : m_pages[p])
            if (x.action.empty()) (x.homebrew ? homebrew : games).push_back(std::move(x));
    std::sort(homebrew.begin(), homebrew.end(), [](const Game& a, const Game& b) { return a.order < b.order; });
    const int from = m_page;
    m_pages[kGames] = std::move(games);
    m_pages[kHomebrew] = std::move(homebrew);
    splitMedia();
    applyOrder(kHomebrew);
    sortGames(m_settings.sort, false);
    rebuildCustomPages();
    m_sels[from] = std::clamp(m_sels[from], 0, std::max(0, static_cast<int>(m_pages[from].size()) - 1));
    m_scroll = static_cast<float>(sel());
    saveOrder(to); // (saves the settings too)
    saveLists(m_pages[kGames], homebrewToSave());
    m_audio.play("toggle_on");
    say(trf("{game} is on the {page} page now.", {g.name, pageName(to)}));
    wantArt();
}

std::vector<Game> CardsActivity::homebrewToSave() const {
    std::vector<Game> all = m_pages[kHomebrew];
    for (const Game& g : m_pages[kMedia])
        if (g.action.empty()) all.push_back(g);
    return all;
}

void CardsActivity::getMedia(const Game& g) {
    const MediaApp* m = mediaAppOf(g.name, g.path);
    if (!m || !m->url) return;
    if (m_getJob.valid()) {
        say(trf("Still getting {app}...", {m_getName}));
        return;
    }
    if (!m_netUp) {
        say(trf("Connect to the internet to get {app}.", {g.name}));
        return;
    }
    say(trf("Getting {app} from GitHub...", {g.name}));
    m_getPath = g.path;
    m_getName = g.name;
    const std::string url = m->url, path = g.path;
    m_getJob = std::async(std::launch::async, [url, path]() {
        offScreenCore();
        const bool ok = download(url, path);
        threadDone();
        return ok;
    });
}

void CardsActivity::openSheetOrder() {
    buildSettings(); // the tabs in their order now
    m_sheetNames.clear();
    for (const Section& sec : m_sheet) m_sheetNames.push_back(sec.name);
    const int n = static_cast<int>(m_sheetNames.size());
    auto label = [this](int pos) { return std::to_string(pos + 1) + ".  " + m_sheetNames[(size_t)pos]; };
    std::vector<MenuItem> items;
    for (int pos = 0; pos < n; ++pos)
        items.push_back(choice(label(pos), []() { return std::string("Move"); }, [this, pos, n, label](int d) {
            const int to = pos + d;
            if (to < 0 || to >= n) return;
            std::swap(m_sheetNames[(size_t)pos], m_sheetNames[(size_t)to]);
            m_settings.sheetOrder = m_sheetNames;
            m_settings.save();
            for (int i = 0; i < n && i < static_cast<int>(m_menu.size()); ++i) m_menu[(size_t)i].label = label(i);
            m_menuSel = to; // the tab you're moving stays chosen
        }));
    items.push_back(action("Done", [this]() { openSettings(); }));
    openMenu("Settings tab order  (< > moves a tab)", std::move(items));
}

void CardsActivity::openPageOrder(int select) {
    std::vector<MenuItem> items;
    auto label = [this](int pos) {
        return std::to_string(pos + 1) + ".  " + pageName(m_settings.pageOrder[(size_t)pos]);
    };
    for (int pos = 0; pos < pageCount(); ++pos)
        items.push_back(choice(label(pos), []() { return std::string("Move"); }, [this, pos, label](int d) {
            const int to = pos + d;
            if (to < 0 || to >= pageCount()) return;
            std::swap(m_settings.pageOrder[(size_t)pos], m_settings.pageOrder[(size_t)to]);
            m_settings.save();
            for (int i = 0; i < pageCount() && i < static_cast<int>(m_menu.size()); ++i) m_menu[(size_t)i].label = label(i);
            m_menuSel = to; // the page you're moving stays chosen
        }));
    items.push_back(action("Done", [] {}));
    openMenu("Page order  (< > moves a page)", std::move(items));
    m_menuSel = std::clamp(select, 0, pageCount());
}

// Settings > Home > Pages to show: hide a page (ZL / ZR skip it; one always shows).
void CardsActivity::openPageShow() {
    std::vector<MenuItem> items;
    for (int page : m_settings.pageOrder)
        items.push_back(toggle(pageName(page), [this, page]() { return !pageHidden(page); }, [this, page]() {
            auto& hidden = m_settings.hiddenPages;
            const auto at = std::find(hidden.begin(), hidden.end(), page);
            if (at != hidden.end()) {
                hidden.erase(at);
            } else if (static_cast<int>(hidden.size()) + 1 < pageCount()) {
                hidden.push_back(page);
            } else {
                say("One page always shows.");
                return;
            }
            m_settings.save();
            if (pageHidden(m_page)) goToPage(firstShownPage(), 0);
            refreshGameCardPresentation(); // (a hidden custom page gives its moved games back)
            requeueArt();
        }));
    items.push_back(action("Done", [] {}));
    openMenu("Pages to show", std::move(items));
}

bool CardsActivity::glassCard(const Game& g) {
    if ((g.homebrew && !g.fullCard) || !g.action.empty()) return true;
    auto it = m_art.find(g.id);
    // An icon, or an eShop banner (wide: filling the tall card zoomed it until
    // only its middle showed, "the covers are too large"): whole, on glass.
    return it != m_art.end() && it->second.card
        && (it->second.kind == ArtKind::Icon || it->second.kind == ArtKind::Banner);
}

// ---------------------------------------------------------------- starting things

void CardsActivity::leave(int index, float seconds, std::function<void()> then) {
    if (m_storageJob.valid()) { say("Wait for the software transfer to finish."); return; }
    if (m_leaving) return;
#ifdef SWITCHU_MENU
    if (m_update == static_cast<int>(Update::Installing)) {
        say("Wait for the update to finish first.");
        return;
    }
#endif
    m_leaving = true;
    m_left = false;
    // Settings > Sound > Music in games off: YouTube Music stops as a game (or app) starts.
#ifdef SWITCHU_MENU
    if (!m_settings.musicInGames && m_yt.playing) m_switube.command(Switube::Cmd::Pause);
#endif
    m_leaveT = m_settings.motion ? 0.f : 0.98f;
    m_leaveFor = seconds * kLaunchPace[launchStyle()];
    m_leaveIndex = -1;
    m_leaveId = 0;
    float t = 0.f;
    if (index >= 0 && index < static_cast<int>(games().size()) && cardRect(index, m_leaveFrom, t)) {
        m_leaveIndex = index;
        m_leaveId = games()[(size_t)index].id;
        const int style = launchStyle();
        if (!glassCard(games()[(size_t)index]) && (style == kSplash || style == kZoom || style == kFlip)) {
            // its art at full size for the end, first in line
            {
                std::lock_guard<std::mutex> lk(m_mu);
                m_jobs.push_front({games()[(size_t)index], kLaunch, m_artGen});
            }
            m_cv.notify_one();
        }
    }
    m_leaveThen = std::move(then);
    closeTask();
    closeMenu();
    m_notifOpen = false;
    m_sheetOpen = false;
    m_quickOpen = false;
    m_powerOpen = false;
    m_dotsOpen = false;
    closeOptions();
    m_pickOpen = false;
    m_musicOpen = false;
    m_switubeBrowseOpen = false;
    m_moving = false;
#ifdef SWITCHU_MENU
    m_newsOpen = false;
#endif
    m_audio.play(m_leaveIndex >= 0 ? "launch_game" : "activation"); // Settings' Nintendo screens aren't a game
    m_audio.fadeOut(static_cast<int>(seconds * 1000.f));
}

void CardsActivity::comeBack() {
    m_launchAs = AccountUidLike{};
    m_leaving = false;
    m_left = false;
    m_leaveT = 0.f;
    m_leaveThen = nullptr;
    m_intro = std::min(m_intro, 0.6f); // the cards rise back in
    m_audio.setMusic(homeMusic(), m_settings.musicVolume);
}

void CardsActivity::play() {
    if (m_storageJob.valid()) { say("Wait for the software transfer to finish."); return; }
    const Game* g = current();
    if (!g || m_leaving) return;
    if (!g->action.empty()) {
        openNintendo(*g);
        return;
    }
    if (!g->path.empty()) {
        openNro(g->path);
        return;
    }
    launchGame(*g);
}

void CardsActivity::launchGame(const Game& g) {
    using namespace switchu::ns;
    const std::uint64_t id = g.id;
    m_settings.lastGame = idText(id); // back from it, it's chosen
    m_settings.lastPage = m_page >= kPageCount ? m_page : -1;
    if (!isRunning(id) && g.flags && !(g.flags & AppViewFlag_CanLaunch)) {
        if ((g.flags & AppViewFlag_IsGameCard) && !(g.flags & AppViewFlag_IsGameCardInserted))
            say(trf("Put the game card in to play {game}.", {g.name}));
        else if (g.flags & AppViewFlag_NeedsUpdate) say(trf("{game} needs an update first.", {g.name}));
        else if (g.flags & AppViewFlag_NeedsVerify) say(trf("{game}'s data needs checking (System Settings > Data).", {g.name}));
        else if (g.flags & AppViewFlag_IsDownloading) say(trf("{game} is still downloading.", {g.name}));
        else say(trf("{game} can't start right now.", {g.name}));
        return;
    }
    // Which card it is on this page (the zoom starts from it).
    int index = -1;
    for (size_t i = 0; i < games().size(); ++i)
        if (games()[i].id == id) index = static_cast<int>(i);
#ifdef SWITCHU_MENU
    // Settings > Home > Ask who's playing: the users first, as Nintendo's HOME does.
    if (m_settings.askUser && !isRunning(id) && !runningId() && !m_launchAs.uid[0] && !m_launchAs.uid[1]) {
        const std::vector<User> users = listUsers();
        if (users.size() > 1) {
            app().gpu().waitIdle(); // the last popup's pictures may still be drawing
            m_userPictures.clear();
            std::vector<MenuItem> items;
            for (const User& u : users) {
                auto tex = std::make_unique<nxui::Texture>();
                const nxui::Texture* pic = nullptr;
                if (!u.picture.empty() && tex->loadFromMemory(app().gpu(), app().renderer(), u.picture.data(), u.picture.size(), 96)) {
                    pic = tex.get();
                    m_userPictures.push_back(std::move(tex));
                }
                const AccountUidLike uid = u.uid;
                MenuItem row = action(u.name, [this, g, uid]() {
                    m_launchAs = uid;
                    launchGame(g);
                });
                row.picture = pic;
                items.push_back(std::move(row));
            }
            items.push_back(action("Cancel", [] {}));
            openMenu(trf("Who's playing {game}?", {g.name}), std::move(items));
            return;
        }
    }
    if (isRunning(id)) { // back to it
        resumeOpen(index);
        return;
    }
    if (const std::uint64_t open = runningId()) { // another one is open: it closes first
        askCloseFirst(open, g.name, id);
        return;
    }
    m_settings.hbPath.clear(); // (a game, not homebrew, is what's open next)
    m_settings.hbHost.clear();
    welcomeBack(g);
    leave(index, 1.3f, [this, id]() {
        m_discord.beginShutdown(); // its threads stop while the screen goes black
        if (!m_launcher.requestLaunch(id, launchUid())) {
            comeBack();
            say("The game didn't start. Try again.");
            return;
        }
        m_launcher.closeForLaunch();
    });
#else
    leave(index, 1.3f, [this, id]() {
        if (launch(id, m_user)) {
            app().requestExit(); // the game starts once this has closed
            return;
        }
        comeBack();
        say("Couldn't start it: update HomeNX, then try again.");
    });
#endif
}

#ifdef SWITCHU_MENU
// Back to the game or app HOME left open.
void CardsActivity::resumeOpen(int index) {
    leave(index, 0.85f, [this]() {
        m_discord.beginShutdown();
        if (!m_launcher.resumeApplication()) {
            comeBack();
            say("Could not resume the suspended application.");
        }
    });
}

// Another game or app is open: it closes first (starting one ends the other), then `next` starts.
void CardsActivity::askCloseFirst(std::uint64_t open, const std::string& title, std::uint64_t next, std::string appletPath) {
    std::string name = tr("the game that's open");
    for (const auto& page : m_pages)
        for (const Game& o : page)
            if (o.id == open) name = o.name;
    std::vector<MenuItem> choices = {
        action(trf("Close it and start {game}", {title}), [this, next, name, appletPath]() {
            m_pendingNroPath = appletPath;
            m_pendingLaunch = next;
            m_launcher.terminateApplication();
            say(trf("Closing {game}...", {name}));
        }, true),
    };
    if (!appletPath.empty()) choices.push_back(action("Keep game open and use applet mode",
        [this, appletPath] { openNro(appletPath, true); }));
    choices.push_back(action("Cancel", [] {}));
    openMenu(trf("Close {game}?", {name}), std::move(choices));
}

// The daemon closes homebrew on HOME only while this file is there (Settings >
// Home > Keep homebrew open is off).
void CardsActivity::syncPopupsFlag() { // (the daemon's, during a game)
    constexpr const char* kFlag = "sdmc:/config/CardsNX/no_popups";
    std::error_code ec;
    if (m_settings.notificationCards) std::filesystem::remove(kFlag, ec);
    else std::ofstream(kFlag) << "1";
}

void CardsActivity::syncHomebrewFlag() {
    constexpr const char* kFlag = "sdmc:/config/CardsNX/homebrew_close_on_home";
    std::error_code ec;
    if (m_settings.keepHomebrew) std::filesystem::remove(kFlag, ec);
    else std::ofstream(kFlag) << "1";
}
#endif

void CardsActivity::openNro(const std::string& path, bool applet) {
    int index = -1;
    for (size_t i = 0; i < games().size(); ++i)
        if (games()[i].path == path) index = static_cast<int>(i);
    if (index >= 0) m_settings.lastGame = idText(games()[(size_t)index].id);
    m_settings.lastPage = m_page >= kPageCount ? m_page : -1;
#ifdef SWITCHU_MENU
    if (const std::uint64_t open = applet ? 0 : runningId(); open) {
        if (open == nroId(path)) { // left open (Settings > Home > Keep homebrew open): back to it
            resumeOpen(index);
            return;
        }
        // Another is open: it closes first (starting this one would end it unasked).
        askCloseFirst(open, index >= 0 ? games()[(size_t)index].name : std::filesystem::path(path).stem().string(),
                      nroId(path), path);
        return;
    }
    const std::uint64_t host = applet ? 0 : hostTitleId();
    if (!applet) m_settings.hbPath = path; // what's open in that game now (runningId)
    if (!applet) m_settings.hbHost = idText(host);
    if (applet) {
        if (FILE* log = std::fopen("sdmc:/config/CardsNX/homebrew-applet.log", "w")) {
            std::fprintf(log, "Applet requested for %s\n", path.c_str());
            std::fclose(log);
        }
    }
    leave(index, 0.85f, [this, path, host, applet]() {
        m_discord.beginShutdown();
        // (The homebrew menu itself: the Loader puts the user's own back and starts that.)
        if (!m_launcher.launchNro(path == "sdmc:/hbmenu.nro" ? std::string("hbmenu") : path, host, launchUid(), applet ? AppletLauncher::NroMode::Applet : AppletLauncher::NroMode::Default)) {
            comeBack();
            const std::string why = AppletLauncher::loaderError();
            say(why.empty() ? std::string("That app didn't start.") : why);
        }
    });
#else
    if (!envHasNextLoad()) {
        say("Open CardsNX from HOME to start apps.");
        return;
    }
    leave(index, 0.85f, [this, path]() { // it replaces this app, as hbmenu starts it
        envSetNextLoad(path.c_str(), ("\"" + path + "\"").c_str());
        app().requestExit();
    });
#endif
}

std::string CardsActivity::findNro(const char* nameHas) {
    for (int p : {static_cast<int>(kHomebrew), static_cast<int>(kMedia)})
        for (const Game& g : m_pages[p])
        if (!g.path.empty()
            && (lower(g.name).find(nameHas) != std::string::npos || lower(g.path).find(nameHas) != std::string::npos))
            return g.path;
    return {};
}

// The Browser card opens BrowseNX; the first time, it comes from GitHub.
void CardsActivity::openBrowser() {
    const std::string path = findNro("browsenx");
    if (!path.empty()) {
        openNro(path);
        return;
    }
    std::error_code ec;
    if (std::filesystem::exists(kBrowseNxPath, ec)) {
        openNro(kBrowseNxPath);
        return;
    }
    if (m_browserJob.valid()) {
        say("Still downloading BrowseNX...");
        return;
    }
    if (!m_netUp) {
        say("Connect to the internet to get BrowseNX.");
        return;
    }
    say("Getting BrowseNX from GitHub...");
    m_browserJob = std::async(std::launch::async, []() {
        offScreenCore();
        const bool ok = download(kBrowseNxUrl, kBrowseNxPath);
        threadDone();
        return ok;
    });
}

#ifdef SWITCHU_MENU
// HomeNX's keyboard, kept above every screen that asks for it.
void CardsActivity::ensureTextEntry() {
    ensureHxFonts();
    applyTheme(); // (the style's colours, as they are now)
    if (!m_textEntry) {
        m_textEntry = std::make_shared<TextEntryScreen>();
        m_textEntry->setFont(&m_hxFont);
        m_textEntry->setSmallFont(&m_hxSmall);
        m_textEntry->setTheme(&m_theme);
        m_textEntry->onKeySfx([this]() { m_audio.play("activation"); });
        m_textEntry->onNavigateSfx([this]() { m_audio.play("navigation"); });
        m_textEntry->onCloseSfx([this]() { m_audio.play("hide_modal"); });
    } else {
        rootBox().removeChild(m_textEntry.get());
    }
    rootBox().addChild(m_textEntry);
}

void CardsActivity::enterText(const std::string& title, const std::string& guide, const std::string& initial,
                              int maxLength, std::function<void(const std::string&)> done, nxui::Widget* back,
                              bool sensitive, std::function<void()> cancelled) {
    ensureTextEntry();
    if (m_textEntry->isEditing()) return; // (one fading out is replaced)
    m_textEntry->onAccept([this, done, back](const std::string& text) {
        if (done) done(text);
        if (back) focusManager().setFocus(back);
    });
    m_textEntry->onCancel([this, back, cancelled]() {
        if (back) focusManager().setFocus(back);
        if (cancelled) cancelled();
    });
    m_audio.play("show_modal");
    m_textEntry->show({tr(title), tr(guide), initial, std::max(1, maxLength), false, sensitive});
    focusManager().setFocus(m_textEntry.get());
}

// Friends, your profile and Mii Maker: HomeNX's own screen, not Nintendo's.
void CardsActivity::openSocial() {
    ensureHxFonts();
    if (!m_social) {
        m_social = std::make_shared<SocialScreen>();
        // In CardsNX's look: its typeface (Inter), frosted glass, CardsNX's theme.
        const std::string fonts = std::string(kAssets) + "fonts/";
        const bool inter = m_socFont.load(app().gpu(), app().renderer(), fonts + "Inter-600.ttf", 24)
                        && m_socSmall.load(app().gpu(), app().renderer(), fonts + "Inter-500.ttf", 18);
        m_social->setFonts(inter ? &m_socFont : &m_hxFont, inter ? &m_socSmall : &m_hxSmall);
        m_social->setFrosted(true);
        m_social->setGpu(&app().gpu(), &app().renderer());
        m_social->setTheme(&m_theme);
        m_social->setIconDir("sdmc:/switch/CardsNX/icons");
        m_social->setDiscord(&m_discord);
        SocialScreen::Callbacks cb;
        cb.onClosed = [this]() { m_audio.play("hide_modal"); };
        cb.onEnterText = [this](const std::string& title, const std::string& guide, const std::string& initial,
                                int maxLength, std::function<void(const std::string&)> done) {
            enterText(title, guide, initial, maxLength, std::move(done), m_social.get());
        };
        cb.onDiscord = [this]() {
            if (m_social) m_social->hide();
            openDiscord();
        };
        cb.onMiiEditor = [this]() {
            if (m_social) m_social->hide();
            leave(-1, 0.75f, [this]() {
                m_discord.beginShutdown();
                m_launcher.launchMiiEditor();
            });
        };
        cb.onNavigate = [this]() { m_audio.play("navigation"); };
        cb.onActivate = [this]() { m_audio.play("activation"); };
        m_social->setCallbacks(std::move(cb));
        rootBox().addChild(m_social);
    }
    if (m_social->isActive()) return;
    std::vector<std::pair<std::uint64_t, std::string>> titles;
    for (const Game& g : m_pages[kGames]) titles.emplace_back(g.id, g.name);
    m_social->setTitles(std::move(titles));
    // You, with your picture.
    AccountUid uid{};
    uid.uid[0] = m_user.uid[0];
    uid.uid[1] = m_user.uid[1];
    std::string name;
    std::shared_ptr<nxui::Texture> face;
    for (const User& u : listUsers())
        if (u.uid.uid[0] == m_user.uid[0] && u.uid.uid[1] == m_user.uid[1]) {
            name = u.name;
            auto tex = std::make_shared<nxui::Texture>();
            if (!u.picture.empty() && tex->loadFromMemory(app().gpu(), app().renderer(), u.picture.data(), u.picture.size(), 128))
                face = tex;
        }
    applyTheme(); // (the style's colours, as they are now)
    m_audio.play("show_modal");
    m_social->show(uid, name, face);
    focusManager().setFocus(m_social.get());
}

void CardsActivity::ensureHxFonts() {
    if (m_hxFonts) return;
    m_hxFonts = true;
    auto& gpu = app().gpu();
    auto& ren = app().renderer();
    const std::string dejavu = "sdmc:/switch/CardsNX/fonts/DejaVuSans.ttf";
    const std::string chosen = fontchoice::chosen("discord"); // HomeNX Settings > Fonts
    const std::string path = chosen.empty() ? dejavu : "sdmc:/switch/CardsNX/fonts/" + chosen;
    if (!m_hxFont.load(gpu, ren, path, 24) || !m_hxSmall.load(gpu, ren, path, 18)) {
        m_hxFont.load(gpu, ren, dejavu, 24);
        m_hxSmall.load(gpu, ren, dejavu, 18);
    }
}
#endif

void CardsActivity::openDiscord() {
#ifdef SWITCHU_MENU
    ensureHxFonts();
    if (!m_discordPanel) {
        m_discordPanel = std::make_shared<DiscordPanel>();
        m_discordPanel->setFont(&m_hxFont);
        m_discordPanel->setSmallFont(&m_hxSmall);
        m_discordPanel->setGpu(&app().gpu(), &app().renderer());
        m_discordPanel->setLogoPath("sdmc:/switch/CardsNX/icons/discord.png");
        m_discordPanel->setService(&m_discord);
        DiscordPanel::Callbacks cb;
        cb.onClosed = [this]() { m_audio.play("hide_modal"); };
        cb.onReply = [this](Snowflake channelId, const std::string& name) {
            enterText(trf("Message {name}", {name}), std::string(), std::string(), 2000, [this, channelId](const std::string& text) {
                if (!text.empty()) m_discord.send(channelId, text);
            }, m_discordPanel.get());
        };
        cb.onUserTokenLogin = [this]() { m_discordTokenEntryPending = true; }; // (after the panel's input returns)
        cb.onNavigate = [this]() { m_audio.play("navigation"); };
        cb.onActivate = [this]() { m_audio.play("activation"); };
        m_discordPanel->setCallbacks(std::move(cb));
        rootBox().addChild(m_discordPanel);
    }
    if (m_discordPanel->isActive()) return;
    m_audio.play("show_modal");
    m_discordPanel->show();
    focusManager().setFocus(m_discordPanel.get());
#else
    std::string path = findNro("switchcord");
    if (path.empty()) path = findNro("discord");
    if (!path.empty()) {
        openNro(path);
        return;
    }
    say("Get SwitchCord for Discord here, or make CardsNX your HOME in NXToggle.");
#endif
}

void CardsActivity::openNintendo(const Game& g) {
    const std::string& a = g.action;
    if (a == "get") { // a Media app that isn't on the SD card yet
        getMedia(g);
        return;
    }
    if (a == "settings") {
        openSettings();
        return;
    }
    if (a == "browser") {
        openBrowser();
        return;
    }
    if (a == "album") { // (Nintendo's Album runs homebrew under Atmosphère: the pictures, here)
        openGallery();
        return;
    }
#ifdef SWITCHU_MENU
    if (a == "news") {
        openNews();
        return;
    }
    if (a == "friends") { // HomeNX's own Friends, inside CardsNX (the Mii Maker: Nintendo's, the whole editor)
        openSocial();
        return;
    }
    int index = -1; // its card on this page, if it's here (the panel button can open it from anywhere)
    for (size_t i = 0; i < games().size(); ++i)
        if (games()[i].id == g.id) index = static_cast<int>(i);
    // The daemon opens it and starts HOME again afterwards.
    leave(index, 0.75f, [this, a]() {
        m_discord.beginShutdown();
        const AccountUid uid = launchUid();
        if (a == "eshop") m_launcher.launchEshop(uid);
        else if (a == "album") m_launcher.launchAlbum();
        else if (a == "controllers") m_launcher.launchControllerPairing();
        else if (a == "mii") m_launcher.launchMiiEditor();
        else if (a == "friends") {
            if (R_SUCCEEDED(switchu::menu::smi_cmd::launchFriendsScreen(uid, FriendsLaArgType_ShowFriendList)))
                app().requestExit();
        }
        // Each asks HOME to close once the daemon has it; a refusal comes back
        // as OperationFailed (pumpDaemon), which brings the screen back.
    });
#else
    m_audio.play("activation");
    m_audio.pause();
    std::string error;
    const bool ok = openSystem(a, m_user, error);
    m_audio.resume();
    if (!ok) say(error);
#endif
}

// ---------------------------------------------------------------- homebrew updates

namespace {
constexpr const char* kUpdatesPath = "sdmc:/config/CardsNX/updates.json";

// HomeNX's own apps come with HomeNX's updates.
bool homenxOwn(const std::string& path) {
    for (const char* own : {"/switch/NXToggle/", "/switch/Homebrew-Manager/", "/switch/CardsNX/", "/switch/CardsNX/",
                            "/switch/HomeNX", "sdmc:/hbmenu.nro"})
        if (path.find(own) != std::string::npos) return true;
    return false;
}
} // namespace

const CardsActivity::NroUpdate* CardsActivity::nroUpdate(const Game& g) const {
    if (g.path.empty()) return nullptr;
    auto it = m_updates.find(g.path);
    if (it == m_updates.end() || !updater::isNewer(it->second.latest, g.version)) return nullptr;
    return &it->second;
}

// What's newer: from the saved list when it's fresh (a few hours), else asked
// again on a thread (a request per app to GitHub, which allows 60 an hour).
void CardsActivity::checkHomebrewUpdates(bool force) {
    if (m_updatesJob.valid()) return;
    const long long now = static_cast<long long>(std::time(nullptr));
    std::vector<updater::App> apps;
    for (Page p : {kHomebrew, kMedia})
        for (const Game& g : m_pages[p])
        if (!g.path.empty() && g.action.empty() && !homenxOwn(g.path)) {
            updater::App a;
            a.path = g.path;
            a.name = g.name;
            a.author = g.author;
            a.version = g.version;
            apps.push_back(std::move(a));
        }
    const bool online = m_netUp;
    m_updatesSaved = false;
    m_updatesJob = std::async(std::launch::async, [this, apps, now, force, online]() mutable {
        offScreenCore();
        std::map<std::string, NroUpdate> found;
        // What CardsNX updated, to which version: a store can number a release
        // higher than the .nro inside it says, and that app was offered again
        // at every check after its update ("updating homebrew doesn't work").
        nlohmann::json installed = nlohmann::json::object();
        // The saved list (read here: the SD card can keep the screen waiting).
        long long at = 0;
        try {
            std::ifstream in(kUpdatesPath);
            if (in) {
                const auto j = nlohmann::json::parse(in);
                if (j.contains("installed") && j["installed"].is_object()) installed = j["installed"];
                at = j.value("checkedAt", 0LL);
                const auto saved = j.value("apps", nlohmann::json::object());
                for (auto it = saved.begin(); it != saved.end(); ++it) {
                    NroUpdate u;
                    u.latest = it.value().value("latest", std::string());
                    u.source = it.value().value("source", std::string());
                    u.url = it.value().value("url", std::string());
                    u.zipEntry = it.value().value("zipEntry", std::string());
                    u.zip = it.value().value("zip", false);
                    found[it.key()] = u;
                }
            }
        } catch (...) {
        }
        if (!force && ((now - at < 6 * 3600 && now >= at) || !online)) { // fresh enough (or no internet)
            m_updatesSaved = true;
            return found;
        }
        found.clear();
        if (!online) return found;
        std::atomic<int> done{0};
        updater::findUpdates(apps, done, &m_jobsStop);
        nlohmann::json saved = {{"checkedAt", now}, {"apps", nlohmann::json::object()}, {"installed", installed}};
        for (const updater::App& a : apps) {
            if (a.downloadUrl.empty() || !updater::isNewer(a.latest, a.version)) continue;
            const auto had = installed.find(a.path);
            if (had != installed.end() && had->is_string() && had->get<std::string>() == a.latest) continue;
            NroUpdate u{a.latest, a.source, a.downloadUrl, a.zipEntry, a.zip};
            found[a.path] = u;
            saved["apps"][a.path] = {{"latest", u.latest}, {"source", u.source}, {"url", u.url},
                                     {"zipEntry", u.zipEntry}, {"zip", u.zip}};
        }
        writeLater(kUpdatesPath, saved.dump());
        threadDone();
        return found;
    });
}

// One .nro to its newest version (the Homebrew Manager's way: the old one is
// kept aside until the new one is in place).
void CardsActivity::updateNro(const std::string& path) {
    auto it = m_updates.find(path);
    if (it == m_updates.end()) return;
    if (m_nroUpdateJob.valid()) { // one at a time: it's next
        if (std::find(m_nroQueue.begin(), m_nroQueue.end(), path) == m_nroQueue.end()) m_nroQueue.push_back(path);
        return;
    }
    updater::App a;
    a.path = path;
    a.latest = it->second.latest;
    a.source = it->second.source;
    a.downloadUrl = it->second.url;
    a.zipEntry = it->second.zipEntry;
    a.zip = it->second.zip;
    m_nroUpdating = path;
    m_nroProgress = 0.f;
    m_nroUpdateJob = std::async(std::launch::async, [this, a]() {
        offScreenCore();
        std::string error;
        const bool ok = updater::installUpdate(a, m_nroProgress, error, &m_jobsStop);
        threadDone();
        return ok ? std::string() : (error.empty() ? tr("it didn't download") : error);
    });
}

void CardsActivity::openHomebrewUpdates() {
    std::vector<MenuItem> items;
    std::vector<std::string> paths;
    for (Page p : {kHomebrew, kMedia})
        for (const Game& g : m_pages[p])
        if (const NroUpdate* u = nroUpdate(g)) {
            const std::string path = g.path;
            paths.push_back(path);
            MenuItem row = action(g.name, [this, path]() { updateNro(path); });
            const std::string latest = versionName(u->latest);
            row.value = [latest]() { return latest.empty() ? std::string("Latest version") : latest; };
            items.push_back(std::move(row));
        }
    if (paths.empty()) {
        items.push_back(info("Everything is up to date", [] { return std::string(); }));
    } else {
        items.insert(items.begin(), action(trf("Update all ({n})", {std::to_string(paths.size())}), [this, paths]() {
            for (const std::string& p : paths) updateNro(p);
        }));
    }
    items.push_back(action("Check again", [this]() {
        checkHomebrewUpdates(true);
        say(m_netUp ? "Checking for homebrew updates..." : "Connect to the internet to check.");
    }));
    items.push_back(action("Done", [] {}));
    openMenu("Homebrew updates", std::move(items));
}

// ---------------------------------------------------------------- HOME (the daemon)

#ifdef SWITCHU_MENU
// A game whose code the daemon swaps for hbloader while homebrew runs, so
// homebrew gets application mode (installed, startable, not a game card, not
// the one open). 0: over the Album instead.
std::uint64_t CardsActivity::hostTitleId() const {
    using namespace switchu::ns;
    // An official game (0100...) first; a patched app (0500...) only when there's none.
    // (Build 165 borrowed an NRO forwarder moved onto Games: no homebrew opened.)
    for (const bool official : {true, false})
        for (const Game& g : m_pages[kGames])
            if (g.id && !isRunning(g.id) && g.path.empty() && !g.homebrew // apps moved onto Games aren't games to borrow
                && (!official || (g.id >> 56) == 0x01)
                && (g.flags == 0 || ((g.flags & AppViewFlag_CanLaunch) && !(g.flags & AppViewFlag_IsGameCard))))
                return g.id;
    return 0;
}

AccountUid CardsActivity::launchUid() const {
    const AccountUidLike& who = m_launchAs.uid[0] || m_launchAs.uid[1] ? m_launchAs : m_user; // asked just now, else the pill's
    AccountUid uid{};
    uid.uid[0] = who.uid[0];
    uid.uid[1] = who.uid[1];
    return uid;
}

void CardsActivity::pumpDaemon() {
    // (Popping is an IPC call to am, and it ran every loop turn, ~60 a second
    // in deep idle too, nearly always for nothing: the queue's event first.)
    if (!nxui::Application::inDataMayBeWaiting()) return;
    AppletStorage st;
    while (R_SUCCEEDED(appletPopInteractiveInData(&st))) {
        switchu::smi::DaemonNotification n{};
        s64 size = 0;
        appletStorageGetSize(&st, &size);
        if (size >= static_cast<s64>(sizeof(n))) appletStorageRead(&st, 0, &n, sizeof(n));
        appletStorageClose(&st);
        if (n.magic != switchu::smi::kNotifyMagic) continue;
        app().requestRedraw(); // the battery, a title's state... shown even in deep idle
        using M = switchu::smi::MenuMessage;
        switch (n.msg) {
            case M::HomeRequest:
                if (!m_asleep) handleHome();
                break;
            case M::ApplicationExited: {
                m_launcher.setAppRunning(false);
                m_launcher.setAppHasForeground(false);
                m_launcher.setSuspendedTitleId(0);
                m_settings.hbPath.clear(); // (no homebrew is left open)
                m_settings.hbHost.clear();
                const std::uint64_t next = m_pendingLaunch;
                m_pendingLaunch = 0;
                if (!m_pendingNroPath.empty()) {
                    auto path = std::move(m_pendingNroPath);
                    m_pendingNroPath.clear();
                    openNro(path);
                    return;
                }
                if (next)
                    for (const auto& page : m_pages)
                        for (const Game& g : page)
                            if (g.id == next && g.action.empty()) {
                                const Game copy = g;
                                if (copy.path.empty()) launchGame(copy);
                                else openNro(copy.path);
                                return;
                            }
                break;
            }
            case M::ApplicationSuspended:
                m_mtpWaitingTick = 0; // (nor the game's time in front)
                m_launcher.setAppRunning(true);
                m_launcher.setAppHasForeground(false);
                m_launcher.setSuspendedTitleId(n.app_id);
                break;
            case M::AppRecordsChanged:
                m_gameCardIn = 0.f;
                reloadGames();
                break;
            case M::GameCardMountFailure:
                invalidateGameCard(n.payload);
                break;
            case M::AppViewFlagsUpdate:
                for (auto& page : m_pages)
                    for (Game& g : page)
                        if (g.id == n.app_id) g.flags = n.payload;
                if ((n.payload & switchu::ns::AppViewFlag_IsGameCardInserted) || m_gameCard.contains(n.app_id))
                    invalidateGameCard();
                break;
            case M::CompanionLaunch: { // the companion app: play it, as if chosen here (not past the lock screen)
                std::string nro; // (app_id 1: the homebrew in companion_nro.txt)
                if (n.app_id == 1)
                    if (FILE* f = std::fopen("sdmc:/config/CardsNX/companion_nro.txt", "r")) {
                        char line[512] = {};
                        if (std::fgets(line, sizeof(line), f)) nro = line;
                        std::fclose(f);
                    }
                auto bare = [](const std::string& p) { return p.rfind("sdmc:", 0) == 0 ? p.substr(5) : p; };
                if (!m_locked && !m_asleep)
                    for (const auto& page : m_pages)
                        for (const Game& g : page)
                            if ((nro.empty() ? g.id == n.app_id : !g.path.empty() && bare(g.path) == bare(nro)) && g.action.empty()) {
                                const Game copy = g;
                                if (copy.path.empty()) launchGame(copy);
                                else openNro(copy.path);
                                return;
                            }
                break;
            }
            case M::CompanionSettings: // the companion app changed some settings: in use now
                if (takePhoneSettings(m_settings)) {
                    applyLayout(m3(), halo());
                    applyTheme();
                    m_clock24 = m_settings.clock24;
                    m_audio.setMusic(homeMusic(), m_settings.musicVolume);
                    m_audio.setShuffle(m_settings.shuffle);
                    m_audio.setSounds(m_settings.sounds, m_settings.soundVolume);
                }
                break;
            case M::BatteryStatusChanged:
                m_battery = std::to_string(switchu::smi::batteryPayloadPercentage(n.payload)) + "%";
                m_charging = switchu::smi::batteryPayloadCharging(n.payload);
                break;
            case M::SleepSequence: // stop drawing (a loop that keeps drawing never lets it sleep)
                m_asleep = true;
                // Sleeping stops onUpdate, so suspend polling here rather
                // than relying on the next updateSwitube call.
                m_switube.setWatching(false);
                m_spWatch = false;
                {
                    std::lock_guard<std::mutex> lk(m_mu);
                    m_workersAsleep = true;
                }
                m_cv.notify_all();
                m_audio.pause();
                m_discord.sleep(); // (its socket woke the console all night; back at WakeUp)
                // Spotify goes under paused: a sleep cuts its connection, and one
                // that slept playing came back broken (cristowo's SwitchU).
                if (spotifyOn() && (m_switify.nowPlaying().playing || m_switify.nowPlaying().reloading)) {
                    m_swPausedForSleep = true;
                    m_switify.send(switchu::switify::IpcCommand::Pause);
                }
                if (m_settings.lockScreen) { // drawn into the last frames, so waking shows it at once
                    lock();
                    m_lockIn = 1.f;
                }
                app().setSleeping(true);
                break;
            case M::WakeUp:
                m_asleep = false;
                m_mtpWaitingTick = 0; // (the sleep doesn't count towards turning USB file transfer off)
                {
                    std::lock_guard<std::mutex> lk(m_mu);
                    m_workersAsleep = false;
                    ++m_wakeGen;
                }
                m_cv.notify_all();
                invalidateGameCard();
                app().setSleeping(false);
                app().requestRedraw(); // (a still screen isn't redrawn by itself: a fresh frame at once)
                m_discord.wake();
                if (m_swPausedForSleep) { // the same song, where it was, once Spotify is back
                    m_swPausedForSleep = false;
                    m_switify.send(switchu::switify::IpcCommand::ReloadCurrent);
                }
                if (m_settings.lockScreen && m_locked) {
                    // Slept while locked: the lock screen is quiet (it paused
                    // the music before the sleep; the resume below would play
                    // it over the lock). With the setting on, it keeps playing.
                    if (m_settings.lockMusic) m_audio.resume();
                    else if (m_switubePausePendingForLock || m_switubePausedForLock) {
                        m_switube.start();
                        m_switube.setWatching(true);
                        m_spWatch = true;
                    }
                    break;
                }
                if (m_settings.lockScreen && !m_locked) {
                    lock(); // it pauses the music itself, unless the setting says otherwise
                    break;
                }
                m_audio.resume();
                break;
            case M::OperationFailed: {
                char buf[80];
                std::snprintf(buf, sizeof(buf), "0x%X", n.payload);
                if (m_leaving) comeBack();
                if (m_settings.sheetBack >= 0) { // (it didn't open: nothing to come back from)
                    m_settings.sheetBack = -1;
                    m_settings.save();
                }
                say(trf("That didn't work ({code}).", {buf}));
                break;
            }
            default:
                break;
        }
    }
}
#endif

// Everything open closes; true if something was.
bool CardsActivity::closeEverything(bool preserveMusicConnection) {
    bool any = !m_menu.empty() || m_notifOpen || m_sheetOpen || m_moving || m_quickOpen || m_powerOpen || m_dotsOpen
            || m_optOpen || m_pickOpen || m_musicOpen || m_spQrOpen || m_chanOpen || m_switubeBrowseOpen || m_qrOpen
            || m_task != Task::None || m_trophyOpen || m_profileOpen || m_pageGridOpen;
    closeTask();
    closeChannel(true);
    m_chanIn = 0.f; // (all at once, as the rest)
    m_trophyOpen = m_profileOpen = m_pageGridOpen = false;
    m_qrOpen = false;
    if (m_spQrOpen) {
        m_spQrOpen = false;
#ifdef SWITCHU_MENU
        m_spotify.cancelLogin();
#endif
    }
    if (!preserveMusicConnection && (m_switubeBrowseOpen || m_musicOpen)) {
        // Cancel browse/network work before returning focus to the game. Playback itself
        // belongs to the resident media service and is deliberately left running.
#ifdef SWITCHU_MENU
        m_switube.setWatching(false);
        m_spWatch = false;
#endif
    }
    closeTask();
    m_powerOpen = false;
    m_dotsOpen = false;
    m_optOpen = false;
    m_optOut = 0.f; // (all at once: nothing fades over the lock or the game)
    m_pickOpen = false;
    m_musicOpen = false;
    m_switubeBrowseOpen = false;
    if (m_moving) finishMove(false);
    m_menu.clear();
    m_menuOut = 0.f;
    m_menuGhost.clear();
    m_menuKeepDim = false;
    m_notifOpen = false;
    m_sheetOpen = false;
    m_quickOpen = false;
#ifdef SWITCHU_MENU
    if (m_textEntry && m_textEntry->isActive()) {
        m_textEntry->hide(false);
        any = true;
    }
    if (m_discordPanel && m_discordPanel->isOpen()) {
        m_discordPanel->hide();
        any = true;
    }
    if (m_social && m_social->isOpen()) {
        m_social->hide();
        any = true;
    }
    if (m_padTest && m_padTest->isActive()) {
        m_padTest->hide();
        any = true;
    }
    if (m_newsOpen) {
        m_newsOpen = false;
        any = true;
    }
#endif
    return any;
}

// X: close the open game or app (a homebrew app runs as the game it borrowed,
// which may be on no page), after asking. Nothing else: X has no menu.
void CardsActivity::askClose() {
#ifdef SWITCHU_MENU
    const std::uint64_t open = runningId();
    if (!open) {
        say("Nothing is open.");
        return;
    }
    std::string name = tr("the open software");
    for (const auto& page : m_pages)
        for (const Game& g : page)
            if (g.id == open) name = g.name;
    openMenu(trf("Close {game}?", {name}), {
        action("Close it", [this, name]() {
            m_launcher.terminateApplication();
            say(trf("Closing {game}...", {name}));
        }, true),
        action("Cancel", [] {}),
    });
#endif
}

// The panel's right button when it's a card (+ > Put on the panel button).
const Game* CardsActivity::panelCard() const {
    for (const auto& page : m_pages)
        for (const Game& g : page)
            if (idText(g.id) == m_settings.panelApp) return &g;
    return nullptr;
}

// A card from anywhere (the panel button): as A on it would.
void CardsActivity::openCard(const Game& g) {
    if (!g.action.empty()) openNintendo(g);
    else if (!g.path.empty()) openNro(g.path);
    else launchGame(g);
}

void CardsActivity::wantPanelIcon(const Game& g) {
    Art& a = m_art[g.id];
    if (a.iconAsked || m_time < a.retryAt) return;
    a.iconAsked = true;
    {
        std::lock_guard<std::mutex> lk(m_mu);
        m_jobs.push_back({g, kIcon, m_artGen});
    }
    m_cv.notify_one();
}

// + > Rename: shown under that name everywhere (its real one still finds its pictures).
void CardsActivity::applyNames() {
    LibraryEdit edit(*this);
    for (auto& page : m_pages)
        for (Game& g : page) {
            if (!g.original.empty()) {
                g.name = g.original;
                g.original.clear();
            }
            const std::string key = g.path.empty() ? idText(g.id) : g.path;
            g.fullCard = g.homebrew && std::find(m_settings.fullCards.begin(), m_settings.fullCards.end(), key)
                                           != m_settings.fullCards.end();
            const auto it = m_settings.names.find(key);
            if (it != m_settings.names.end() && !it->second.empty() && it->second != g.name) {
                g.original = g.name;
                g.name = it->second;
            }
        }
}

void CardsActivity::renameCard(const Game& g) {
    const std::string real = g.original.empty() ? g.name : g.original;
    askText(trf("Rename {game}", {real}), "Leave it empty for its own name", g.name, 64, [this, g, real](const std::string& text) {
        std::string t = text;
        while (!t.empty() && std::isspace(static_cast<unsigned char>(t.back()))) t.pop_back();
        while (!t.empty() && std::isspace(static_cast<unsigned char>(t.front()))) t.erase(t.begin());
        const std::string key = g.path.empty() ? idText(g.id) : g.path;
        if (t.empty() || t == real) m_settings.names.erase(key);
        else m_settings.names[key] = t;
        m_settings.save();
        applyNames();
        sortGames(m_settings.sort, false);
        selectById(g.id);
        saveLists(m_pages[kGames], homebrewToSave());
        m_audio.play("toggle_on");
        say(t.empty() || t == real ? trf("{game} has its own name again.", {real}) : trf("{game} is \"{name}\" now.", {real, t}));
    });
}

// Settings > Look > Background: one picture behind everything, read on a thread.
void CardsActivity::loadWallpaper() {
    const std::string path = m_settings.wallpaper;
    if (path.empty()) {
        if (m_wallTex) app().gpu().waitIdle(); // it may still be drawing
        m_wallTex.reset();
        return;
    }
    if (m_wallJob.valid()) m_wallJob.wait();
    m_wallJob = std::async(std::launch::async, [path]() {
        offScreenCore();
        return readPicture(path, 1280);
    });
}

// A picture of the user's, decoded and at most maxW wide. (Never copied at full size first: a
// 4K picture or a phone's photo is a lot of memory once already.)
CardsActivity::Pixels CardsActivity::pictureFrom(const std::vector<std::uint8_t>& data, int maxW) {
    Pixels px;
    int w = 0, h = 0;
    const std::unique_ptr<stbi_uc, void (*)(void*)> p(
        data.empty() ? nullptr : decodePicture(data.data(), static_cast<int>(data.size()), w, h, true), stbi_image_free);
    if (!p) return px;
    if (w > maxW) px.rgba = scaledDown(p.get(), w, h, maxW);
    else px.rgba.assign(p.get(), p.get() + static_cast<size_t>(w) * h * 4);
    px.w = w;
    px.h = h;
    return px;
}

// One from the SD card. (Out of memory: no picture, not a crash when its thread is asked.)
CardsActivity::Pixels CardsActivity::readPicture(const std::string& path, int maxW) {
    try {
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        const std::streamoff size = in ? static_cast<std::streamoff>(in.tellg()) : 0;
        if (size <= 0 || size > (64 << 20)) return {};
        std::vector<std::uint8_t> data(static_cast<size_t>(size));
        in.seekg(0);
        if (!in.read(reinterpret_cast<char*>(data.data()), size)) return {};
        return pictureFrom(data, maxW);
    } catch (const std::bad_alloc&) {
        return {};
    }
}

// A thing in the Album. Small ones come from Nintendo's thumbnails (far quicker, and all a video has
// without a player); the whole picture from its file, or the Album service for console memory's.
CardsActivity::Pixels CardsActivity::albumPixels(const AlbumShot& shot, int maxW) {
    Pixels px;
    const bool small = maxW <= 320;
    try {
        if (shot.inService && (small || shot.video || shot.path.empty()))
            px = pictureFrom(albumBytes(shot, small || shot.video), maxW);
    } catch (const std::bad_alloc&) {
    }
    if (px.rgba.empty() && !shot.video && !shot.path.empty()) px = readPicture(shot.path, maxW);
    return px;
}

void CardsActivity::loadLockPicture() {
    const std::string path = m_lockPicture;
    if (path == m_lockTexFor) return; // asked for already
    m_lockTexFor = path;
    if (path.empty()) {
        if (m_lockTex) app().gpu().waitIdle(); // it may still be drawing
        m_lockTex.reset();
        return;
    }
    if (m_lockJob.valid()) m_lockJob.wait();
    m_lockJob = std::async(std::launch::async, [path]() {
        offScreenCore();
        return readPicture(path, 1280);
    });
}

namespace {
constexpr int kGalleryPage = 12; // the grids: pictures a page

// The user's own pictures, by name.
std::vector<std::string> ownPictures() {
    std::vector<std::string> own;
    std::error_code ec;
    std::filesystem::create_directories("sdmc:/config/CardsNX/backgrounds", ec);
    for (const char* dir : {"sdmc:/config/CardsNX/backgrounds", "sdmc:/switch/CardsNX/lockscreen"})
        for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
            const std::string ext = lower(e.path().extension().string());
            if (e.is_regular_file(ec) && (ext == ".jpg" || ext == ".jpeg" || ext == ".png")) own.push_back(e.path().string());
        }
    std::sort(own.begin(), own.end());
    return own;
}
} // namespace

void CardsActivity::openWallpapers(bool lockScreen) { openGallery(lockScreen ? 2 : 1); }

// A page of a grid: the pictures from `from`, shrunk. One that can't be read keeps its tile (it can still be deleted).
std::vector<TitleChoice> CardsActivity::galleryPage(const std::vector<AlbumShot>& all, size_t from, const std::string& current) {
    std::vector<TitleChoice> out;
    for (size_t i = from; i < all.size() && i < from + kGalleryPage; ++i) {
        const AlbumShot& shot = all[i];
        TitleChoice c;
        c.own = shot.key.empty(); // ("no picture": the grid's first)
        c.file = shot.path;
        c.label = shot.label;
        c.video = shot.video;
        c.before = !c.own && !current.empty() && shot.path == current;
        if (!c.own) {
            Pixels px = albumPixels(shot, 320);
            c.rgba = std::move(px.rgba);
            c.w = px.w;
            c.h = px.h;
        }
        out.push_back(std::move(c));
    }
    return out;
}

// L / R (or past the grid's first or last row) for another page. False: there's no other.
bool CardsActivity::showGalleryPage(int page) {
    const int n = m_galleryAll ? static_cast<int>(m_galleryAll->size()) : 0;
    page = std::clamp(page, 0, std::max(0, (n - 1) / kGalleryPage));
    if (page == m_galleryPage || m_pickJob.valid()) return false;
    if (m_galleryPage >= 0) m_audio.play("tab_transition"); // (below 0: the same page again, after a delete)
    m_galleryPage = page;
    auto all = m_galleryAll;
    m_pickJob = std::async(std::launch::async, [all, page, current = m_galleryCurrent]() {
        offScreenCore();
        auto out = galleryPage(*all, static_cast<size_t>(page) * kGalleryPage, current);
        threadDone();
        return out;
    });
    return true;
}

// Every picture and video, in pages. To use as a picture: the user's own first, then the Album's with a file.
void CardsActivity::openGallery(int mode) {
    m_pickWall = mode;
    if (mode == 4) m_lockPlaylist = switchu::lockpicture::playlist();
    m_pickCover = false;
    m_pickIconMode = false;
    m_pickQuery.clear();
    m_pickChoices.clear();
    m_pickTex.clear();
    m_pickSel = mode < 3 ? 1 : 0; // (the first found: "no picture" is first)
    m_galleryView = m_galleryAsk = m_galleryStale = false;
    m_galleryTex.reset();
    m_galleryCurrent = mode == 1 ? m_settings.wallpaper : mode == 2 ? switchu::lockpicture::get() : std::string();
    auto all = std::make_shared<std::vector<AlbumShot>>();
    m_galleryAll = all;
    m_galleryPage = 0;
    const std::uint64_t app = mode == 3 ? m_galleryApp : 0;
    m_galleryApp = 0;
    startPickJob([all, mode, app, current = m_galleryCurrent]() {
        offScreenCore();
        *all = listAlbum();
        if (app) {
            std::vector<AlbumShot> mine;
            for (const AlbumShot& s : *all)
                if (s.app == app) mine.push_back(s);
            if (!mine.empty()) *all = std::move(mine); // (none of it: everything, not an empty Album)
        }
        if (mode != 3) {
            std::vector<AlbumShot> pictures;
            if (mode != 4) pictures.emplace_back(); // (no key: no picture of its own)
            for (const std::string& path : ownPictures()) {
                AlbumShot& own = pictures.emplace_back();
                own.key = own.label = std::filesystem::path(path).stem().string();
                own.path = path;
            }
            for (AlbumShot& shot : *all)
                if (!shot.video && !shot.path.empty()) pictures.push_back(std::move(shot));
            *all = std::move(pictures);
        }
        auto out = galleryPage(*all, 0, current);
        threadDone();
        return out;
    });
    if (!m_pickOpen) {
        m_pickIn = m_settings.motion ? 0.f : 1.f;
        m_audio.play("show_modal");
        m_pickBack = takeBackArm(); // (B: back where it was opened from)
    }
    m_pickOpen = true;
}

void CardsActivity::saveShuffle() {
    switchu::lockpicture::savePlaylist(m_lockPlaylist);
    m_lockRotate = !m_lockPlaylist.empty();
    switchu::lockpicture::setRotation(m_lockRotate);
}

void CardsActivity::deleteGalleryShot() {
    if (!m_galleryAll || m_galleryAt < 0 || m_galleryAt >= static_cast<int>(m_galleryAll->size())) return;
    if (!deleteAlbumShot((*m_galleryAll)[(size_t)m_galleryAt])) {
        say("That didn't delete.");
        return;
    }
    auto rest = std::make_shared<std::vector<AlbumShot>>(*m_galleryAll); // (a page being read has the old list)
    rest->erase(rest->begin() + m_galleryAt);
    m_galleryAll = rest;
    m_galleryStale = true;
    m_audio.play("toggle_off");
    if (m_galleryView) {
        if (rest->empty()) closeGalleryView();
        else {
            m_galleryAt = std::min(m_galleryAt, static_cast<int>(rest->size()) - 1);
            loadGalleryPicture();
        }
    }
}

void CardsActivity::drawGalleryAsk(nxui::Renderer& r) {
    if (!m_galleryAsk || !m_pickOpen) return;
    const nxui::Rect box{390.f, 270.f, 500.f, 180.f};
    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, 0.5f));
    frost(r, box, 28.f, nxui::Color(0.08f, 0.09f, 0.13f, 0.92f));
    r.drawRoundedRectOutline(box, nxui::Color(1.f, 1.f, 1.f, 0.16f), 28.f, 1.5f);
    const std::string question = "Delete this for good?", hint = "A Delete    B Keep";
    textMid(r, m_fTitle, question, 640.f - measured(m_fTitle, question).x * 0.5f, 335.f, kWhite);
    textMid(r, m_fBody, hint, 640.f - measured(m_fBody, hint).x * 0.5f, 395.f, kMuted);
}

void CardsActivity::startVideo() {
    if (!m_galleryAll || m_galleryAt < 0 || m_galleryAt >= static_cast<int>(m_galleryAll->size())) return;
    const AlbumShot& shot = (*m_galleryAll)[(size_t)m_galleryAt];
    if (shot.path.empty()) { // in the console's memory: copied out to the SD card first (a moment), then it plays
        if (m_videoCopyJob.valid()) return;
        stopVideo();
        m_videoCopyAt = m_galleryAt;
        m_videoCopyJob = std::async(std::launch::async, [shot]() {
            offScreenCore();
            return albumVideoFile(shot);
        });
        say("Getting the video from the console's memory...");
        return;
    }
    playVideoFile(shot.path);
}

void CardsActivity::playVideoFile(const std::string& path) {
    stopVideo();
#ifdef SWITCHU_MENU
    if (m_yt.playing) { // YouTube Music stops for the video (HOME's music already gives way to its sound)
        m_switube.command(Switube::Cmd::Pause);
        m_videoPausedMusic = true;
    }
#endif
    m_video = std::make_unique<VideoPlayer>();
    if (!m_video->open(path)) {
        m_video.reset();
        say("That video didn't play.");
        return;
    }
    m_audio.play("activation");
}

void CardsActivity::stopVideo() {
    m_video.reset(); // (its thread stops; HOME's music is back)
#ifdef SWITCHU_MENU
    if (m_videoPausedMusic) { // and YouTube Music, where it was
        m_videoPausedMusic = false;
        m_switube.command(Switube::Cmd::Resume);
    }
#endif
    for (auto& tex : m_videoTex) tex.reset();
    m_videoTexAt = -1;
    m_videoPx.clear();
    m_videoPx.shrink_to_fit();
}

void CardsActivity::loadGalleryPicture() {
    stopVideo();
    if (!m_galleryAll || m_galleryAt < 0 || m_galleryAt >= static_cast<int>(m_galleryAll->size())) return;
    if (m_galleryJob.valid()) m_galleryJob.wait();
    const AlbumShot shot = (*m_galleryAll)[(size_t)m_galleryAt];
    m_galleryTex.reset(); // (the last one's gone: its small one shows until this one's here)
    m_galleryJob = std::async(std::launch::async, [shot]() {
        offScreenCore();
        return albumPixels(shot, 1920); // (the whole picture: a screenshot is 1280 wide, your own can be more)
    });
}

void CardsActivity::chooseWallpaper(const std::string& path, bool lockScreen) {
    m_audio.play("toggle_on");
    if (!lockScreen) {
        m_settings.wallpaper = path;
        m_settings.save();
        loadWallpaper();
        return;
    }
    switchu::lockpicture::set(path);
    m_lockPicture = path;
    loadLockPicture();
    if (path.empty()) return;
    if (!m_settings.lockScreen) { // a picture needs the lock screen
        m_settings.lockScreen = true;
        m_settings.save();
    }
    bool preview = true; // how it looks: any button goes back
#ifdef SWITCHU_MENU
    preview = !switchu::lockpw::isSet(); // (not through the password)
#endif
    if (preview) lock(false);
}

// The lock screen (Settings > Lock screen): the time and date over its picture (or HOME frosted).
void CardsActivity::lock(bool shuffle) {
    // Drop banners queued just before sleep as well as new rail/wake events.
    m_notices.erase(std::remove_if(m_notices.begin(), m_notices.end(), [](const Notice& notice) {
        return notice.glyph == "pad";
    }), m_notices.end());
    if (m_notice.glyph == "pad") m_notice = {};
    m_controllerCheckIn = 0.f;
    if (!m_lockFonts) {
        m_lockFonts = true;
        const std::string fonts = std::string(kAssets) + "fonts/";
        m_fLock.load(app().gpu(), app().renderer(), fonts + "Inter-600.ttf", 104);
        m_fLockDate.load(app().gpu(), app().renderer(), fonts + "Inter-500.ttf", 28);
    }
    closeEverything(true); // keep music IPC alive until a requested pause is sent
    if (shuffle && !m_locked) switchu::lockpicture::next(armGetSystemTick()); // (not for a preview)
    m_lockGameId = 0;
    m_lockGameName.clear();
    const auto running = runningId();
    if (running && (m_settings.lockGameBanner || m_settings.lockGameTitle)) {
        const auto last = std::strtoull(m_settings.lastGame.c_str(), nullptr, 16);
        for (int p = 0; p < kPageCount; ++p) for (const Game& g : m_pages[p]) {
            if ((g.id == running || (!g.path.empty() && g.id == last)) && g.action.empty()) {
                m_lockGameId = g.id;
                m_lockGameName = g.name;
                auto& art = m_art[g.id];
                if (m_settings.lockGameTitle) wantPanelIcon(g); // its title picture
                if (m_settings.lockGameBanner && !art.bg && !art.bgAsked) {
                    art.bgAsked = true;
                    std::lock_guard<std::mutex> guard(m_mu);
                    m_jobs.push_back({g, kBackground, m_artGen});
                    m_cv.notify_all();
                }
            }
        }
    }
    m_locked = true;
    m_lockIn = m_settings.motion ? 0.f : 1.f;
    m_unlockT = -1.f;
    m_lockIdle = 0.f;
    // The lock screen is quiet unless Settings > Lock screen says otherwise.
    // What was playing comes back when the lock opens (beginUnlock).
    m_musicPausedForLock = !m_settings.lockMusic;
    if (m_musicPausedForLock) m_audio.pause();
#ifdef SWITCHU_MENU
    m_switubePausedForLock = false;
    // The media service may already be playing a stream started from another
    // HomeNX surface (or Tesla). Watch passively; this does not launch it.
    m_switubePausePendingForLock = !m_settings.lockMusic;
    if (m_switubePausePendingForLock) {
        m_switube.start();
        m_switube.setWatching(true);
        m_spWatch = true;
    }
#endif
    m_lockPicture = switchu::lockpicture::get(); // (HomeNX's look may have chosen it)
    loadLockPicture();
#ifdef SWITCHU_MENU
    m_pwSet = switchu::lockpw::isSet();
    m_pwSetup = false;
    m_pw.startUnlock();
#endif
}

// The unlock animation starts: what the lock held comes back (the music, if
// the lock screen paused it).
void CardsActivity::beginUnlock() {
    m_unlockT = 0.f;
    if (m_musicPausedForLock) {
        m_musicPausedForLock = false;
        m_audio.resume();
    }
    if (m_switubePausedForLock) switubeDo(Switube::Cmd::Resume);
    m_switubePausedForLock = false;
    m_switubePausePendingForLock = false;
}

#ifdef SWITCHU_MENU
// Settings > Lock screen > Password: made on the lock screen, then once more.
void CardsActivity::startPasswordSetup() {
    lock(false);
    m_pwSetup = true;
    m_pw.startMaking();
}
#endif

bool CardsActivity::updateLock(float dt) {
    if (!m_locked) return false;
    m_lockIn = std::min(1.f, m_lockIn + dt / 0.6f);
    if (m_unlockT >= 0.f) {
        m_unlockT += m_settings.motion ? dt / 0.45f : 1.f;
        if (m_unlockT >= 1.f) {
            m_locked = false;
            m_unlockT = -1.f;
        }
        return true;
    }
    auto& in = app().input();
    using B = nxui::Button;
    // Locked and ignored: standby after 15 s. Waking comes back to this same
    // lock screen (and the password, if there is one, is asked again).
    bool lockActivity = false;
    for (B b : {B::A, B::B, B::X, B::Y, B::L, B::R, B::ZL, B::ZR, B::Plus, B::Minus,
                B::DUp, B::DDown, B::DLeft, B::DRight, B::LStickU, B::LStickD, B::LStickL,
                B::LStickR, B::RStickU, B::RStickD, B::RStickL, B::RStickR})
        lockActivity |= in.isDown(b);
    lockActivity |= in.touchUp() || in.touchDown();
    if (lockActivity) m_lockIdle = 0.f; else m_lockIdle += dt;
    if (m_lockIdle > 15.f && m_lockIn >= 1.f) {
        m_lockIdle = -1e9f; // once; waking lands here again
#ifdef SWITCHU_MENU
        m_launcher.enterSleep();
#endif
        return true;
    }
#ifdef SWITCHU_MENU
    m_pw.update(dt);
    if (m_pwSet || m_pwSetup) { // the password: D-pad presses (either stick too: mergeRightStick)
        using E = switchu::lockpw::Entry;
        int key = -1;
        if (in.isDown(B::DUp) || in.isDown(B::LStickU)) key = 0;
        else if (in.isDown(B::DDown) || in.isDown(B::LStickD)) key = 1;
        else if (in.isDown(B::DLeft) || in.isDown(B::LStickL)) key = 2;
        else if (in.isDown(B::DRight) || in.isDown(B::LStickR)) key = 3;
        E::Result res = E::None;
        if (key >= 0 && m_lockIn > 0.25f) {
            res = m_pw.press(switchu::lockpw::directionOf(key));
            m_audio.play("navigation");
        } else if (in.isDown(B::A) && m_pwSetup) {
            res = m_pw.confirm();
            if (res == E::None) m_audio.play("activation");
        } else if (in.isDown(B::B)) {
            if (m_pwSetup && m_pw.presses.empty()) { // with nothing pressed: stop making one
                m_pwSetup = false;
                beginUnlock();
                m_audio.play("hide_modal");
                return true;
            }
            m_pw.presses.clear();
            m_audio.play("hide_modal");
        }
        if (res == E::Unlocked) {
            beginUnlock();
            m_audio.play("activation");
        } else if (res == E::Made) {
            m_pwSetup = false;
            m_pwSet = true;
            beginUnlock();
            if (!m_settings.lockScreen) { // a password needs the lock screen
                m_settings.lockScreen = true;
                m_settings.save();
            }
            m_audio.play("activation");
            say("Password set: the lock screen asks for it.");
        } else if (res == E::Wrong || res == E::Mismatch || res == E::TooShort) {
            m_audio.play("toggle_off");
        }
        return true;
    }
#endif
    bool pressed = in.touchUp();
    for (B b : {B::A, B::B, B::X, B::Y, B::L, B::R, B::ZL, B::ZR, B::Plus, B::Minus, B::DUp, B::DDown, B::DLeft, B::DRight})
        pressed |= in.isDown(b);
    if (pressed && m_lockIn > 0.25f) {
        beginUnlock();
        m_audio.play("activation");
    }
    return true;
}

void CardsActivity::drawLock(nxui::Renderer& r) {
    if (!m_locked) return;
    const float in = easeOut(m_lockIn);
    const float out = m_unlockT < 0.f ? 0.f : easeInOut(std::min(1.f, m_unlockT));
    const float a = in * (1.f - out), lift = -110.f * out;
    const nxui::Rect screen{0.f, 0.f, 1280.f, 720.f};
    const auto playing = m_art.find(m_lockGameId);
    if (m_lockGameId && m_settings.lockGameBanner && playing != m_art.end()
        && playing->second.bg && playing->second.bg->valid()) {
        // Exactly the hero texture used behind this game's selected HOME card.
        drawCover(r, playing->second.bg.get(), screen, 0.f, kWhite.withAlpha(a));
        r.drawGradientRect(screen, nxui::Color(0.f, 0.f, 0.f, 0.18f * a), nxui::Color(0.f, 0.f, 0.f, 0.45f * a));
    } else if (m_lockTex && m_lockTex->valid()) { // custom wallpaper when no game's hero is ready
        drawCover(r, m_lockTex.get(), screen, 0.f, kWhite.withAlpha(a));
        r.drawGradientRect(screen, nxui::Color(0.f, 0.f, 0.f, 0.18f * a), nxui::Color(0.f, 0.f, 0.f, 0.45f * a));
    } else {
        frost(r, screen, 0.f, nxui::Color(0.03f, 0.04f, 0.07f, 0.5f * a));
        r.drawGradientRect(screen, nxui::Color(0.f, 0.f, 0.f, 0.10f * a), nxui::Color(0.f, 0.f, 0.f, 0.55f * a));
    }
    const float rise = 18.f * (1.f - in);
    textMid(r, m_fLock, m_clock, 640.f - measured(m_fLock, m_clock).x * 0.5f, 268.f + rise + lift, kWhite.withAlpha(a));
    textMid(r, m_fLockDate, m_date, 640.f - measured(m_fLockDate, m_date).x * 0.5f, 350.f + rise + lift, kMuted.withAlpha(a));
    if (m_lockGameId && m_settings.lockGameTitle) {
        // Over the clock: its title picture, or (none) its icon.
        const nxui::Texture* pic = playing != m_art.end() && playing->second.icon && playing->second.icon->valid()
                                       ? playing->second.icon.get()
                                       : nullptr;
        const bool logo = pic && playing->second.iconKind == ArtKind::Title;
        if (pic) {
            const float tw = static_cast<float>(pic->width()), th = static_cast<float>(pic->height());
            const float s = std::min((logo ? 300.f : 96.f) / tw, (logo ? 120.f : 96.f) / th);
            const nxui::Rect box{640.f - tw * s * 0.5f, 200.f - th * s + rise + lift, tw * s, th * s};
            if (logo) r.drawTexture(pic, box, kWhite.withAlpha(a));
            else r.drawTextureRounded(pic, box, 18.f, kWhite.withAlpha(a));
        }
        if (!logo) { // A restrained centered caption beneath the date, clear of the clock.
            const std::string title = fit(m_fLabel, m_lockGameName, 700.f);
            const float titleWidth = measured(m_fLabel, title).x;
            const float titleY = 400.f + rise + lift;
            r.drawRoundedRect({640.f - titleWidth * 0.5f - 22.f, titleY - 23.f,
                               titleWidth + 44.f, 46.f}, nxui::Color(0.f, 0.f, 0.f, 0.24f * a), 23.f);
            textMid(r, m_fLabel, title, 640.f - titleWidth * 0.5f, titleY,
                    kWhite.withAlpha(0.94f * a));
        }
    }
    // Battery silhouette and exact charge, including low/charging states.
    const int charge = m_battery.empty() ? -1 : std::atoi(m_battery.c_str());
    const float bx = 1280.f - 48.f - measured(m_fPill, m_battery).x;
    // Lay out right-to-left from the measured percentage, leaving room for
    // the battery terminal and a separate charging bolt at every charge level.
    const float batteryX = bx - 12.f - 47.f;
    switchu::battery_drawing::drawBattery(r, {batteryX, 32.f + lift, 42.f, 22.f}, charge, m_charging, a);
    textMid(r, m_fPill, m_battery, bx, 44.f + lift, kWhite.withAlpha(0.9f * a));
    if (m_charging)
        switchu::battery_drawing::drawLightningBolt(r, {batteryX - 30.f, 33.f + lift, 22.f, 22.f}, kGreen.withAlpha(a),
                                                    nxui::Color(0.f, 0.f, 0.f, 0.f), 0.f);
#ifdef SWITCHU_MENU
    if (m_pwSet || m_pwSetup) { // the password's dots (arrows while making it)
        const std::string prompt = m_pw.prompt();
        textMid(r, m_fLabel, prompt, 640.f - measured(m_fLabel, prompt).x * 0.5f, 440.f + lift,
                (m_pw.wrong > 0.f ? kRed : kWhite).withAlpha(a));
        switchu::lockpw::drawDots(r, m_pw, 500.f + lift, a, m_decoTime);
        const std::string hint = m_pwSetup ? "A Done    B Clear (again to stop)" : "B Clear";
        textMid(r, m_fBody, hint, 640.f - measured(m_fBody, hint).x * 0.5f, 560.f + lift, kMuted.withAlpha(a));
        return;
    }
#endif
    // The music's bars while it plays (Settings > Lock screen > Music on the lock
    // screen): up quickly, down slowly, with a faint reflection.
    {
        float target[Audio::kBands];
        m_audio.spectrum(target);
        const bool playing = m_settings.lockMusic && m_settings.music && !m_audio.paused(); // (none: none at all)
        float most = 0.f;
        for (int i = 0; i < Audio::kBands; ++i) {
            float& v = m_viz[(size_t)i];
            const float t = playing ? target[i] : 0.f;
            v = t > v ? v + (t - v) * 0.6f : std::max(t, v - (1.f / 60.f) * 1.4f);
            most = std::max(most, v);
        }
        if (most > 0.01f) {
            const float w = 620.f, bw = w / static_cast<float>(Audio::kBands), base = 520.f + lift;
            for (int i = 0; i < Audio::kBands; ++i) {
                const float v = m_viz[(size_t)i], h = 3.f + 64.f * v;
                const float x = 640.f - w * 0.5f + bw * static_cast<float>(i) + bw * 0.2f;
                r.drawRoundedRect({x, base - h, bw * 0.6f, h}, kWhite.withAlpha((0.35f + 0.5f * v) * a), bw * 0.3f);
                r.drawRoundedRect({x, base + 4.f, bw * 0.6f, h * 0.35f}, kWhite.withAlpha(0.12f * a), bw * 0.3f);
            }
        }
    }
    // The way in, breathing.
    const float pulse = 0.55f + 0.45f * (0.5f + 0.5f * std::sin(m_decoTime * 2.4f));
    const std::string hint = "Press any button";
    r.drawRoundedRect({640.f - 56.f, 612.f + lift, 112.f, 5.f}, nxui::Color(1.f, 1.f, 1.f, 0.55f * a * pulse), 2.5f);
    textMid(r, m_fLabel, hint, 640.f - measured(m_fLabel, hint).x * 0.5f, 648.f + lift, kWhite.withAlpha(0.85f * a * pulse));
}

// The first time (and Settings > About > Show the intro again): welcome; each page shown for real
// behind a caption (CardsNX goes to it); the buttons; the three styles, live, to pick one; a few
// settings; done. A goes on, B goes back a step, - skips the rest.
namespace {
enum IntroKind { kIntroWelcome, kIntroPage, kIntroButtons, kIntroStyle, kIntroSetup, kIntroDone };
struct PageAbout {
    const char* text;
    const char* glyph;
};
const PageAbout kPageAbout[] = {
    {"Every game you have, as a card. Left and right choose, A plays, + has its options.", "pad"},
    {"Your apps from the SD card. When there's a newer version, its card says so and + updates it.", "cube"},
    {"The console's own screens: the eShop, the Album, controllers, Mii and more.", "store"},
    {"Video and music apps in one place. The ones you don't have yet can be downloaded from here.", "playc"},
};
struct IntroKey {
    const char* key;
    const char* does;
};
const IntroKey kIntroKeys[] = {
    {"A", "Play the chosen game"},
    {"+", "Its options: pictures, name, page, delete"},
    {"ZL ZR", "Go through the pages"},
    // (homenx's buttons: - is Quick Settings, L / R a screenful, Y the layout;
    // Discord and the notifications are the bar's buttons.)
    {"-", "Quick Settings: music, Wi-Fi, brightness"},
    {"L R", "A screenful of cards at a time"},
    {"Y", "Change the layout (hold: move the card)"},
    {"X", "Close the software that's open"},
    {"HOME", "Back here from a game"},
};
const char* const kStyleNames[] = {"Default", "Material 3", "Soft", "Snow"};
constexpr int kStyles = 4;
} // namespace

std::vector<CardsActivity::IntroStep> CardsActivity::introSteps() const {
    std::vector<IntroStep> steps{{kIntroWelcome, 0}};
    for (int p = 0; p < pageCount(); ++p) {
        const int page = m_settings.pageOrder[(size_t)p];
        if (page < kPageCount && !pageHidden(page)) steps.push_back({kIntroPage, page});
    }
    for (int k : {kIntroButtons, kIntroStyle, kIntroSetup, kIntroDone}) steps.push_back({k, 0});
    return steps;
}

void CardsActivity::enterIntroStep() {
    m_introStepIn = m_settings.motion ? 0.f : 1.f;
    const std::vector<IntroStep> steps = introSteps();
    const IntroStep step = steps[(size_t)std::clamp(m_introPage, 0, static_cast<int>(steps.size()) - 1)];
    if (step.kind == kIntroPage) goToPage(step.page, 0);
    if (step.kind == kIntroSetup && m_introRows.empty()) { // Settings' own rows (switches and choices only)
        buildSettings();
        for (const char* label : {"Music", "Launch animation", "Animations", "Ask who's playing", "Lock screen"}) {
            bool found = false;
            for (const Section& s : m_sheet)
                for (const MenuItem& row : s.rows)
                    if (!found && row.label == label && (row.kind == MenuItem::Toggle || row.kind == MenuItem::Choice)) {
                        m_introRows.push_back(row);
                        found = true;
                    }
        }
        m_introRows.push_back(choice("Clock", [this]() { return std::string(m_settings.clock24 ? "24-hour" : "12-hour"); },
            [this](int) {
                m_settings.clock24 = !m_settings.clock24;
                m_clock24 = m_settings.clock24;
                m_settings.save();
            }));
        m_introRowSel = 0;
    }
}

void CardsActivity::updateIntro(float dt) {
    m_introIn = std::min(1.f, m_introIn + dt / 0.35f);
    m_introStepIn = std::min(1.f, m_introStepIn + dt / 0.6f);
    auto& in = app().input();
    using B = nxui::Button;
    const std::vector<IntroStep> steps = introSteps();
    const int last = static_cast<int>(steps.size()) - 1;
    m_introPage = std::clamp(m_introPage, 0, last);
    const IntroStep step = steps[(size_t)m_introPage];
    const bool up = in.isDown(B::DUp) || in.isDown(B::LStickU), down = in.isDown(B::DDown) || in.isDown(B::LStickD);
    const bool left = in.isDown(B::DLeft) || in.isDown(B::LStickL), right = in.isDown(B::DRight) || in.isDown(B::LStickR);
    bool next = in.isDown(B::A), back = in.isDown(B::B);
    const int rows = static_cast<int>(m_introRows.size());
    auto useRow = [&](MenuItem& row, int d) { // a switch flips, a choice moves on
        if (!row.change) return;
        row.change(d);
        m_audio.play(row.kind == MenuItem::Toggle ? "toggle_on" : "navigation");
    };
    if (in.touchUp()) { // the style tiles and the setup rows; anywhere else goes on
        const float x = in.touchX(), y = in.touchY();
        int hit = -1;
        for (size_t i = 0; i < m_introHits.size(); ++i)
            if (m_introHits[i].contains(x, y)) hit = static_cast<int>(i);
        if (step.kind == kIntroStyle && hit >= 0 && hit < kStyles) {
            m_settings.style = hit;
            applyLayout(m3(), halo());
            m_settings.save();
            m_audio.play("navigation");
        } else if (step.kind == kIntroSetup && hit >= 0 && hit < rows) {
            m_introRowSel = hit;
            useRow(m_introRows[(size_t)hit], 1);
        } else {
            next = true;
        }
    }
    if (in.isDown(B::Minus) || (next && m_introPage == last)) { // done (or skipped)
        m_introOpen = false;
        m_settings.introDone = true;
        m_settings.save();
        m_introRows.clear();
        m_audio.play("hide_modal");
        goToPage(kGames, 0);
        return;
    }
    if (step.kind == kIntroStyle) { // left and right try each style on, live
        const int d = left ? -1 : right ? 1 : 0;
        if (d && m_settings.style + d >= 0 && m_settings.style + d < kStyles) {
            m_settings.style += d;
            applyLayout(m3(), halo());
            m_settings.save();
            m_audio.play("navigation");
        }
    } else if (step.kind == kIntroSetup) { // up and down through the rows (and Continue), A or < > change one
        if (up && m_introRowSel > 0) {
            --m_introRowSel;
            m_audio.play("navigation");
        }
        if (down && m_introRowSel < rows) {
            ++m_introRowSel;
            m_audio.play("navigation");
        }
        if (m_introRowSel < rows) {
            MenuItem& row = m_introRows[(size_t)m_introRowSel];
            if (left || right) useRow(row, left ? -1 : 1);
            if (next) useRow(row, 1);
            next = false;
        }
    } else {
        next = next || right;
        back = back || left;
    }
    if (back && m_introPage > 0) {
        --m_introPage;
        enterIntroStep();
        m_audio.play("navigation");
    } else if (next) {
        ++m_introPage;
        enterIntroStep();
        m_audio.play("navigation");
    }
}

// A style, small: the screen as it looks in it, with your own covers and the game's colours.
void CardsActivity::drawStylePreview(nxui::Renderer& r, const nxui::Rect& tile, int style, float a) {
    const float k = tile.width / 1280.f;
    auto R = [&](float x, float y, float w, float h) { return nxui::Rect{tile.x + x * k, tile.y + y * k, w * k, h * k}; };
    float h, s, l;
    toHsl(m_m3Seed.a > 0.f ? m_m3Seed : accent(), h, s, l);
    if (style == 3) s = 0.f; // (Snow: no colour)
    const float p = s < 0.08f ? s : std::clamp(s * 1.25f, 0.45f, 0.9f), n = std::min(1.f, s / 0.6f);
    std::vector<const nxui::Texture*> covers;
    for (const Game& g : m_pages[kGames]) {
        auto it = m_art.find(g.id);
        if (it != m_art.end() && it->second.card && it->second.card->valid()) covers.push_back(it->second.card.get());
        if (covers.size() == 4) break;
    }
    auto cover = [&](const nxui::Rect& at, float radius, int i) {
        if (i < static_cast<int>(covers.size())) drawCover(r, covers[(size_t)i], at, radius, kWhite.withAlpha(a));
        else r.drawRoundedRect(at, hsl(h + 0.08f * static_cast<float>(i), 0.35f * n, 0.45f, a), radius);
    };
    r.pushClipRect(tile);
    if (style == 0) { // the glass look
        r.drawGradientRect(tile, nxui::Color(0.36f, 0.41f, 0.55f, a), nxui::Color(0.22f, 0.25f, 0.34f, a));
        for (float x : {134.f, 219.f, 304.f}) r.drawRoundedRect(R(x - 38.f, 9.f, 77.f, 77.f), nxui::Color(1.f, 1.f, 1.f, 0.22f * a), 38.f * k);
        r.drawRoundedRect(R(560.f, 21.f, 312.f, 52.f), nxui::Color(1.f, 1.f, 1.f, 0.22f * a), 26.f * k);
        for (int i = 0; i < 5; ++i) cover(R(136.f + 250.f * static_cast<float>(i) - (i ? 0.f : 5.f), i ? 139.f : 125.f, i ? 240.f : 250.f, i ? 340.f : 354.f), 26.f * k, i);
        r.drawRoundedRectOutline(R(131.f, 125.f, 250.f, 354.f), accent(a), 26.f * k, 2.f);
        r.drawRoundedRect(R(186.f, 503.f, 907.f, 207.f), nxui::Color(1.f, 1.f, 1.f, 0.16f * a), 35.f * k);
        r.drawRoundedRect(R(208.f, 611.f, 262.f, 77.f), kWhite.withAlpha(a), 38.f * k);
    } else { // Material 3, Soft: the rail, the title, the chips, the round panel
        const bool sft = style == 2;
        const nxui::Color face = sft ? hsl(h, 0.10f * n, 0.165f) : hsl(h, 0.21f * n, 0.075f);
        const nxui::Color raised = sft ? face : hsl(h, 0.19f * n, 0.135f);
        const nxui::Color primary = hsl(h, p, sft ? 0.70f : 0.84f), primaryC = hsl(h, p * (sft ? 1.f : 0.8f), sft ? 0.55f : 0.52f);
        const nxui::Color dark = hsl(h, 0.14f * n, 0.085f), light = hsl(h, 0.08f * n, 0.245f);
        auto surface = [&](const nxui::Rect& b, float radius) {
            if (sft) {
                r.drawRoundedRect({b.x + 3.f, b.y + 3.f, b.width, b.height}, dark.withAlpha(0.8f * a), radius);
                r.drawRoundedRect({b.x - 2.f, b.y - 2.f, b.width, b.height}, light.withAlpha(0.6f * a), radius);
            }
            r.drawRoundedRect(b, raised.withAlpha(a), radius);
        };
        r.drawRect(tile, face.withAlpha(a));
        surface(R(16.f, 16.f, 84.f, 688.f), 42.f * k);
        r.drawRoundedRect(R(30.f, 168.f, 56.f, 32.f), (sft ? dark : primaryC).withAlpha(a), 16.f * k);
        r.drawRoundedRect(R(131.f, 26.f, 230.f, 34.f), hsl(h, 0.26f * n, 0.92f, 0.9f * a), 8.f * k); // (the title)
        surface(R(860.f, 22.f, 393.f, 52.f), 26.f * k);
        r.drawRoundedRect(R(131.f, 98.f, 130.f, 36.f), (sft ? dark : primary).withAlpha(a), 18.f * k);
        surface(R(273.f, 98.f, 150.f, 36.f), 18.f * k);
        for (int i = 0; i < 4; ++i) cover(R(144.f + 262.f * static_cast<float>(i) - (i ? 0.f : 5.f), i ? 170.f : 156.f, i ? 240.f : 250.f, i ? 340.f : 354.f), 34.f * k, i);
        r.drawRoundedRectOutline(R(135.f, 152.f, 258.f, 362.f), primary.withAlpha(a), 38.f * k, 2.f);
        surface(R(131.f, 530.f, 1122.f, 170.f), 46.f * k);
        r.drawRoundedRect(R(880.f, 577.f, 188.f, 76.f), primaryC.withAlpha(a), 38.f * k);
        for (int i = 0; i < 2; ++i) surface(R(1080.f + 88.f * static_cast<float>(i), 577.f, 76.f, 76.f), 22.f * k);
    }
    r.popClipRect();
}

void CardsActivity::drawIntro(nxui::Renderer& r) {
    m_introHits.clear();
    if (!m_introOpen) return;
    if (!m_headFont) {
        m_headFont = true;
        m_fHead.load(app().gpu(), app().renderer(), std::string(kAssets) + "fonts/Inter-700.ttf", 40);
    }
    const std::vector<IntroStep> steps = introSteps();
    const int at = std::clamp(m_introPage, 0, static_cast<int>(steps.size()) - 1);
    const IntroStep step = steps[(size_t)at];
    const float a = easeOut(m_introIn), e = easeOut(m_introStepIn);
    const bool md = m3();
    const nxui::Color ink = md ? m_m3.onSurface : kWhite, quiet = md ? m_m3.onSurfaceVar : kMuted;
    const nxui::Color hue = md ? m_m3.primary : accent();
    const float spin = m_settings.motion ? m_decoTime * 0.3f : 0.f, rise = 34.f * (1.f - e), ea = e * a;
    const float ring = 0.8f + 0.2f * std::sin(m_decoTime * 5.f);
    auto centred = [&](nxui::Font& f, const std::string& t, float cy, const nxui::Color& c, float scale = 1.f) {
        const std::string shown = tr(t);
        textMid(r, f, shown, 640.f - measured(f, shown).x * scale * 0.5f, cy, c, scale);
    };
    auto badge = [&](float cx, float cy, float rad, const char* glyph, float alpha) { // an icon in its own shape
        if (md) {
            drawBumpy(r, cx, cy, rad, 8, 0.09f, m_m3.primaryC.withAlpha(alpha), spin);
            icon(r, glyph, cx, cy, rad * 1.05f, m_m3.onPrimaryC.withAlpha(alpha));
        } else {
            r.drawCircle({cx, cy}, rad, accent(0.9f * alpha), 48);
            icon(r, glyph, cx, cy, rad * 1.05f, kWhite.withAlpha(alpha));
        }
    };
    const bool tour = step.kind == kIntroPage;
    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, (tour ? 0.2f : 0.8f) * a));

    switch (step.kind) {
        case kIntroWelcome: { // three of your covers fan up into place, then the words
            std::vector<const nxui::Texture*> covers;
            for (const Game& g : m_pages[kGames]) {
                auto it = m_art.find(g.id);
                if (it != m_art.end() && it->second.card && it->second.card->valid()) covers.push_back(it->second.card.get());
                if (covers.size() == 3) break;
            }
            for (int k : {0, 2, 1}) { // (the middle one last, on top)
                const float t = easeOutBack(clamp01(m_introStepIn * 1.8f - 0.25f * static_cast<float>(k == 1 ? 2 : k)));
                const float sc = k == 1 ? 1.f : 0.84f, dx = static_cast<float>(k - 1) * 150.f * t;
                nxui::Rect card{640.f - 105.f * sc + dx, 120.f + (k == 1 ? 0.f : 30.f) + 220.f * (1.f - t), 210.f * sc, 297.f * sc};
                const float ca = a * clamp01(t * 1.5f);
                r.drawRoundedRect({card.x + 6.f, card.y + 14.f, card.width, card.height}, nxui::Color(0.f, 0.f, 0.f, 0.35f * ca), 26.f);
                if (k < static_cast<int>(covers.size())) drawCover(r, covers[(size_t)k], card, 26.f, kWhite.withAlpha(ca));
                else r.drawRoundedRect(card, hue.withAlpha((0.5f + 0.25f * static_cast<float>(k)) * ca), 26.f);
                if (k == 1) r.drawRoundedRectOutline({card.x - 4.f, card.y - 4.f, card.width + 8.f, card.height + 8.f}, hue.withAlpha(ca), 30.f, 4.f);
            }
            const float te = easeOut(m_introStepIn * 1.6f - 0.6f);
            centred(m_fHead, "Welcome to CardsNX", 486.f + 30.f * (1.f - te), ink.withAlpha(te * a), 1.1f);
            centred(m_fBody, "Your games and apps, as cards. Here's a quick look around.", 540.f + 30.f * (1.f - te), quiet.withAlpha(te * a));
            break;
        }
        case kIntroPage: { // the page itself shows behind; a caption over the bottom
            nxui::Rect focus;
            float chosen = 0.f;
            if (!games().empty() && cardRect(sel(), focus, chosen)) {
                const float pad = 14.f;
                const nxui::Rect hole{focus.x - pad, focus.y - pad, focus.width + 2.f * pad, focus.height + 2.f * pad};
                const nxui::Color shade(0.f, 0.f, 0.f, 0.6f * ea);
                r.drawRect({0.f, 0.f, 1280.f, hole.y}, shade);
                r.drawRect({0.f, hole.y + hole.height, 1280.f, 720.f - hole.y - hole.height}, shade);
                r.drawRect({0.f, hole.y, hole.x, hole.height}, shade);
                r.drawRect({hole.x + hole.width, hole.y, 1280.f - hole.x - hole.width, hole.height}, shade);
                const float pulse = 0.7f + 0.3f * std::sin(m_decoTime * 4.f);
                r.drawRoundedRectOutline(hole, hue.withAlpha(pulse * ea), 14.f, 4.f);
            }
            const PageAbout& about = kPageAbout[std::clamp(step.page, 0, kPageCount - 1)];
            const nxui::Rect cap{200.f, 532.f + rise, 880.f, 150.f};
            frost(r, cap, 40.f, nxui::Color(0.08f, 0.09f, 0.13f, 0.92f * ea));
            badge(cap.x + 72.f, cap.y + cap.height * 0.5f, 40.f, about.glyph, ea);
            const float tx = cap.x + 136.f, room = cap.width - 160.f;
            textMid(r, m_fHead, pageName(step.page), tx, cap.y + 42.f, ink.withAlpha(ea), 0.8f);
            float y = cap.y + 84.f;
            for (const std::string& line : wrap(m_fBody, about.text, room)) {
                textMid(r, m_fBody, line, tx, y, quiet.withAlpha(ea));
                y += 28.f;
            }
            break;
        }
        case kIntroButtons: { // what each button does, two columns
            centred(m_fHead, "Your buttons", 120.f + rise, ink.withAlpha(ea));
            const int n = static_cast<int>(sizeof(kIntroKeys) / sizeof(kIntroKeys[0]));
            for (int i = 0; i < n; ++i) {
                const float de = easeOut(m_introStepIn * 1.6f - 0.06f * static_cast<float>(i));
                const float x = i % 2 ? 680.f : 180.f, y = 200.f + 84.f * static_cast<float>(i / 2) + 24.f * (1.f - de);
                const nxui::Rect row{x, y, 420.f, 68.f};
                frost(r, row, 34.f, nxui::Color(0.12f, 0.13f, 0.18f, 0.9f * de * a));
                const std::string key = kIntroKeys[i].key;
                const float kw = std::max(48.f, measured(m_fPill, key).x + 26.f);
                const nxui::Rect pill{row.x + 12.f, row.y + 14.f, kw, 40.f};
                r.drawRoundedRect(pill, hue.withAlpha(de * a), 20.f);
                textMid(r, m_fPill, key, pill.x + (kw - measured(m_fPill, key).x) * 0.5f, pill.y + 20.f,
                        (md ? m_m3.onPrimary : nxui::Color(0.05f, 0.06f, 0.1f, 1.f)).withAlpha(de * a));
                textMid(r, m_fBody, fit(m_fBody, kIntroKeys[i].does, row.width - kw - 44.f), pill.x + kw + 16.f, row.y + 34.f,
                        ink.withAlpha(de * a));
            }
            break;
        }
        case kIntroStyle: { // the three styles side by side, the chosen one lifted; it's applied as you choose
            centred(m_fHead, "Pick a style", 110.f + rise, ink.withAlpha(ea));
            centred(m_fBody, "It changes as you choose. Settings > Look > Style changes it later.", 156.f + rise, quiet.withAlpha(ea));
            for (int i = 0; i < kStyles; ++i) {
                const bool on = m_settings.style == i;
                const float de = easeOut(m_introStepIn * 1.6f - 0.12f * static_cast<float>(i));
                nxui::Rect tile{90.f + 280.f * static_cast<float>(i), 250.f + 40.f * (1.f - de), 260.f, 146.f};
                if (on) tile = scaled(tile, 1.06f);
                m_introHits.push_back(tile);
                r.drawRoundedRect({tile.x + 6.f, tile.y + 14.f, tile.width, tile.height}, nxui::Color(0.f, 0.f, 0.f, 0.4f * de * a), 22.f);
                drawStylePreview(r, tile, i, de * a);
                if (on) r.drawRoundedRectOutline({tile.x - 5.f, tile.y - 5.f, tile.width + 10.f, tile.height + 10.f},
                                                 hue.withAlpha(ring * de * a), 8.f, 5.f);
                const std::string name = kStyleNames[i];
                textMid(r, m_fLabel, name, tile.x + (tile.width - measured(m_fLabel, name).x) * 0.5f, tile.y + tile.height + 36.f,
                        (on ? hue : quiet).withAlpha(de * a));
            }
            centred(m_fBody, "< > to choose, A when you like it", 560.f + rise, quiet.withAlpha(ea));
            break;
        }
        case kIntroSetup: { // a few settings, as Settings has them, then Continue
            centred(m_fHead, "Set it up", 110.f + rise, ink.withAlpha(ea));
            const int rows = static_cast<int>(m_introRows.size());
            const float top = 170.f + rise;
            const nxui::Rect group{330.f, top - 8.f, 620.f, 64.f * static_cast<float>(rows) + 8.f};
            frost(r, group, 28.f, nxui::Color(0.12f, 0.13f, 0.18f, 0.9f * ea));
            for (int i = 0; i < rows; ++i) {
                const nxui::Rect row{340.f, top + 64.f * static_cast<float>(i), 600.f, 56.f};
                m_introHits.push_back(row);
                drawRow(r, m_introRows[(size_t)i], row, i == m_introRowSel, ea, true);
            }
            const nxui::Rect go{540.f, top + 64.f * static_cast<float>(rows) + 30.f, 200.f, 56.f};
            m_introHits.push_back(go);
            if (md) softSurface(r, go, 28.f, m_m3.primaryC, ea);
            else r.drawRoundedRect(go, accent(ea), 28.f);
            if (m_introRowSel == rows) r.drawRoundedRectOutline({go.x - 4.f, go.y - 4.f, go.width + 8.f, go.height + 8.f}, hue.withAlpha(ring * ea), 32.f, 3.f);
            const std::string cont = "Continue";
            textMid(r, m_fPill, cont, go.x + (go.width - measured(m_fPill, cont).x) * 0.5f, go.y + 28.f,
                    (md ? m_m3.onPrimaryC : kWhite).withAlpha(ea));
            break;
        }
        default: { // done: little cards burst out, the words
            for (int i = 0; i < 16; ++i) {
                const float ang = 6.28318f * static_cast<float>(i) / 16.f + 0.3f, d = 60.f + 300.f * e;
                const float sz = 26.f - 8.f * e;
                const nxui::Rect bit{640.f + std::cos(ang) * d - sz * 0.5f, 300.f + std::sin(ang) * d * 0.7f - sz * 0.7f, sz, sz * 1.4f};
                r.drawRoundedRect(bit, (i % 2 ? hue : quiet).withAlpha((1.f - e * 0.85f) * a), 6.f);
            }
            badge(640.f, 300.f, 56.f * easeOutBack(m_introStepIn), "play", a);
            centred(m_fHead, "You're all set", 430.f + rise, ink.withAlpha(ea), 1.1f);
            centred(m_fBody, "Press A to start. Settings > About shows this again.", 484.f + rise, quiet.withAlpha(ea));
            break;
        }
    }

    // Where you are (the step a long dot), and the buttons.
    const int count = static_cast<int>(steps.size());
    for (int i = 0; i < count; ++i) {
        const float x = 640.f + (static_cast<float>(i) - static_cast<float>(count - 1) * 0.5f) * 20.f;
        if (i == at) r.drawRoundedRect({x - 11.f, 700.f, 22.f, 8.f}, hue.withAlpha(a), 4.f);
        else r.drawCircle({x, 704.f}, 4.f, quiet.withAlpha(0.45f * a), 12);
    }
    // The buttons: top right, on a backing of their own so they're easy to see.
    auto buttons = [&](std::initializer_list<std::pair<const char*, const char*>> hints) {
        float w = 0.f;
        for (const auto& hint : hints)
            w += measured(m_fBody, hint.second).x * 0.9f + std::max(28.f, measured(m_fBadge, hint.first).x + 16.f) + 30.f;
        const nxui::Rect back{1250.f - w + 4.f, 18.f, w + 10.f, 48.f};
        if (md) {
            softSurface(r, back, 24.f, m_m3.surfaceC, 0.95f * a);
        } else {
            frost(r, back, 24.f, nxui::Color(0.08f, 0.09f, 0.13f, 0.85f * a));
            r.drawRoundedRectOutline(back, nxui::Color(1.f, 1.f, 1.f, 0.16f * a), 24.f, 1.5f);
        }
        drawHints(r, 1246.f, 42.f, hints, a);
    };
    if (at == count - 1) buttons({{"A", "Done"}, {"B", "Back"}});
    else if (at == 0) buttons({{"A", "Next"}, {"-", "Skip"}});
    else buttons({{"A", "Next"}, {"B", "Back"}, {"-", "Skip"}});
}

// HOME pressed while HOME shows: things close; else back to the open game;
// else the first card.
void CardsActivity::handleHome() {
    if (m_locked) { // HOME opens the lock screen too (not past a password)
#ifdef SWITCHU_MENU
        if (m_pwSetup) { // stops making one
            m_pwSetup = false;
            beginUnlock();
            return;
        }
        if (m_pwSet) return;
#endif
        if (m_unlockT < 0.f) beginUnlock();
        return;
    }
    if (m_leaving) return;
    if (closeEverything()) {
        m_audio.play("hide_modal");
        return;
    }
#ifdef SWITCHU_MENU
    if (const std::uint64_t open = runningId()) {
        // The application accessor belongs to the host even when a homebrew card
        // has a different ID or the host is absent from this page.
        const auto& page = games();
        auto card = std::find_if(page.begin(), page.end(), [open](const Game& g) { return g.id == open; });
        resumeOpen(card == page.end() ? -1 : static_cast<int>(card - page.begin()));
        return;
    }
#endif
    goToPage(m_settings.pageOrder[0]);
    m_zone = Zone::Cards;
    select(0);
}

// ---------------------------------------------------------------- popups

void CardsActivity::openMenu(std::string title, std::vector<MenuItem> items) {
    if (m_optOpen || m_optOut > 0.f) m_menuKeepDim = true; // from the + sheet: one dim layer throughout
    m_menuOut = 0.f; // (a list closing under it goes at once: no ghost under the new one)
    m_menuGhost.clear();
    // B: back to what ran this (m_backArm). A list that opens itself again (a
    // row that changes it) keeps its place and its own way back.
    const bool again = m_backArm && m_backArmList && title == m_backArmTitle;
    const int sel = m_backArmSel;
    std::function<void()> parent = std::move(m_backArmParent);
    if (m_backArm && m_backArmList && !again) m_backClaimed = true;
    std::function<void()> back = takeBackArm();
    m_switubeTrackBack = {};
    m_menuTitle = std::move(title);
    m_menu = std::move(items);
    m_menuBack = again ? std::move(parent) : std::move(back);
    m_menuSel = again ? std::clamp(sel, 0, std::max(0, static_cast<int>(m_menu.size()) - 1)) : 0;
    m_menuIn = (m_settings.motion && !again) ? 0.f : 1.f;
    if (!again) m_audio.play("show_modal");
}

void CardsActivity::armBackToList(const MenuItem& row) {
    m_backClaimed = false;
    m_backArmSaves = m_settings.saves;
    // A row that goes somewhere itself on purpose (Back, Cancel): what it opens
    // isn't a step forward, so this list isn't its way back.
    if (row.label == "Back" || row.label == "Cancel") return;
    m_backArmList = true;
    m_backArmTitle = m_menuTitle;
    m_backArmSel = m_menuSel;
    m_backArmParent = m_menuBack;
    m_backArm = [this, title = m_menuTitle, items = m_menu, sel = m_menuSel, back = m_menuBack]() {
        openMenu(title, items);
        m_menuSel = std::clamp(sel, 0, std::max(0, static_cast<int>(m_menu.size()) - 1));
        m_menuBack = back;
    };
}

void CardsActivity::endBackArm() {
    // The run changed something (a page or a playlist deleted, ...) and then
    // opened a list: the copy of the list it was run from may be about what's
    // gone, so B there closes instead of going back to it.
    if (m_backClaimed && m_settings.saves != m_backArmSaves) m_menuBack = nullptr;
    m_backClaimed = false;
    takeBackArm();
}

void CardsActivity::armBackToOptions() {
    m_backArmList = false;
    m_backArmParent = nullptr;
    m_backArm = [this, g = m_optGame, level = m_optLevel, sel = m_optSel]() { reopenOptions(g, level, sel); };
}

// Back to the + sheet (B on what one of its buttons opened): that level, that button.
void CardsActivity::reopenOptions(const Game& g, plus::Level level, int sel) {
    const Game* now = current();
    if (m_storageJob.valid() || !now || now->id != g.id || now->path != g.path) return; // (it moved or went: closed)
    m_optGame = *now;
    m_optLevel = level;
    m_optOpen = false; // (showOptionLevel: a sheet opening, not a level change)
    showOptionLevel(level);
    m_optSel = std::clamp(sel, 0, std::max(0, static_cast<int>(m_optItems.size()) - 1));
    m_optOpen = true;
    m_optOut = 0.f;
    m_optIn = m_settings.motion ? 0.f : 1.f;
    m_optLevelIn = 1.f;
    m_audio.play("show_modal");
}

void CardsActivity::closeMenu() {
    if (!m_menu.empty() && m_settings.motion) { // what it showed fades out, taking no input
        m_menuGhost = std::move(m_menu);
        m_menuGhostTitle = m_menuTitle;
        m_menuOut = 1.f;
    }
    m_menu.clear();
}

void CardsActivity::closeOptions() {
    if (m_optOpen) m_optOut = m_settings.motion ? 1.f : 0.f; // it fades, taking no input
    m_optOpen = false;
}

// Plus (and the panel's "..."): what can be done with the chosen card.
void CardsActivity::openOptions() {
    if (m_storageJob.valid()) { say("Wait for the software transfer to finish."); return; }
    const Game* gp = current();
    if (!gp) return;
    m_optGame = *gp;
    m_optLevel = plus::Level::Top; // (a new sheet starts at the top, on its first entry)
    showOptionLevel(plus::Level::Top);
    m_optOpen = true;
    m_optOut = 0.f;
    m_optIn = m_settings.motion ? 0.f : 1.f;
    m_optLevelIn = 1.f; // (the opening is m_optIn's stagger)
    m_audio.play("show_modal");
}

plus::Card CardsActivity::plusCard(const Game& g) const {
    plus::Card c;
    c.get = g.action == "get";
    c.installed = g.action.empty();
    c.game = g.action.empty() && g.path.empty() && !g.homebrew;
    c.homebrew = g.homebrew;
    c.hasId = g.id != 0;
    c.hasUpdate = nroUpdate(g) != nullptr;
#ifdef SWITCHU_MENU
    c.canClose = isRunning(g.id);
    c.canPanel = g.action != "get" && m_settings.panelApp != idText(g.id);
#else
    c.canClose = c.canPanel = false;
#endif
    c.hasPath = g.homebrew && !g.path.empty() && g.action.empty();
    c.showDetails = !m_settings.xmbView || !m_settings.crossPlusDetails;
    c.deletable = (!g.path.empty() && g.action.empty() && g.path != "sdmc:/hbmenu.nro") // a .nro
               || (g.path.empty() && g.action.empty());                                 // on the console
    return c;
}

void CardsActivity::showOptionLevel(plus::Level level) {
    const Game g = m_optGame;
    std::vector<MenuItem> items;
    int chosen = 0;
    if (level == plus::Level::MoveTo) {
        items = moveLevelItems(g);
    } else {
        const std::vector<plus::Entry> list = plus::entries(level, plusCard(g));
        for (size_t i = 0; i < list.size(); ++i) {
            items.push_back(plusItem(list[i], g));
            // Back at the top: on the group that was open.
            if (level == plus::Level::Top && m_optLevel != plus::Level::Top && plus::opens(list[i]) == m_optLevel)
                chosen = static_cast<int>(i);
        }
    }
    m_optItems = std::move(items);
    m_optLevel = level;
    m_optSel = chosen;
    // Opening the sheet: m_optIn alone staggers the buttons. A level change in
    // the open sheet: only the buttons re-stagger (the frame stays as it is).
    m_optLevelIn = (m_optOpen && m_settings.motion) ? 0.f : 1.f;
}

// Move to…: every page the card can go to (moves::destinations: the page order,
// hidden ones too), a copy onto a custom page, off this custom page, a new page.
std::vector<CardsActivity::MenuItem> CardsActivity::moveLevelItems(const Game& g) {
    std::vector<MenuItem> items;
    const int from = m_page;
    const bool library = libraryMovable(g);
    for (const moves::Target& t : moves::destinations(m_settings, from, library)) {
        const int to = t.page;
        const std::string name = pageName(to); // (a custom page's index can change under it: then it's gone)
        items.push_back(action(name, [this, g, from, to, name]() { moveCardTo(g, from, pageName(to) == name ? to : -1); }));
        items.back().glyph = to == kGames ? "play" : to == kHomebrew ? "dots" : to == kMedia ? "music" : "copy";
        if (t.hidden) items.back().value = []() { return std::string("Hidden page"); }; // (the sheet shows a value, not a detail)
    }
    bool anyCustom = false;
    for (const CustomPage& page : m_settings.customPages) anyCustom = anyCustom || !page.genre;
    if (anyCustom) {
        items.push_back(action("Add a copy to a page…", [this, g]() { addToCustomPage(g); }));
        items.back().glyph = "copy";
    }
    if (m_page >= kPageCount && m_page < pageCount()) {
        const int page = m_page;
        const auto& here = m_settings.customPages[page - kPageCount].moved;
        const bool movedHere = std::find(here.begin(), here.end(), idText(g.id)) != here.end();
        items.push_back(action(movedHere ? "Put back on its page" : "Remove from this page", [this, g, page, movedHere]() {
            LibraryEdit edit(*this);
            auto& custom = m_settings.customPages[page - kPageCount];
            for (auto* ids : {&custom.titles, &custom.moved})
                ids->erase(std::remove(ids->begin(), ids->end(), idText(g.id)), ids->end());
            m_settings.save();
            rebuildCustomPages();
            requeueArt();
            if (movedHere) say(trf("{game} is back on its own page.", {g.name}));
        }));
        items.back().glyph = "trash";
    }
    items.push_back(action("New page…", [this]() { openCustomPages(); }));
    items.back().glyph = "tag";
    return items;
}

// A Games / Homebrew / Media card (m_pages keeps it there even when it's moved
// onto a custom page: that's only left off when shown). Not a Nintendo-page one.
bool CardsActivity::libraryMovable(const Game& g) const {
    for (int page : {static_cast<int>(kGames), static_cast<int>(kHomebrew), static_cast<int>(kMedia)})
        for (const Game& x : m_pages[page])
            if (x.id == g.id && x.path == g.path) return true;
    return false;
}

// Move to… > a page: the custom pages' side (moves::applyCustomMove), then a
// library page's placement (moveToPage), or the custom page shown again.
void CardsActivity::moveCardTo(const Game& g, int from, int to) {
    static_assert(moves::kNintendoPage == kNintendo);
    if (!moves::isDestination(m_settings, from, libraryMovable(g), to)) {
        say(trf("Couldn't move {game}: that page isn't there any more.", {g.name}));
        return;
    }
    const Game game = g; // (m_pages changes under a reference)
    LibraryEdit edit(*this); // (its end shows the pages again: a moved card off, or back on, its own page)
    auto& hidden = m_settings.hiddenPages;
    hidden.erase(std::remove(hidden.begin(), hidden.end(), to), hidden.end());
    moves::applyCustomMove(m_settings.customPages, idText(game.id), from, to);
    if (to < kPageCount) {
        moveToPage(game, to); // (saves, rebuilds the custom pages, says where it is)
        return;
    }
    m_settings.save();
    rebuildCustomPages();
    requeueArt();
    m_audio.play("toggle_on");
    say(trf("{game} moved to {page}", {game.name, pageName(to)}));
}

// One entry of the + sheet (plus::entries says which, and when).
CardsActivity::MenuItem CardsActivity::plusItem(plus::Entry e, const Game& g) {
    using E = plus::Entry;
    MenuItem item;
    switch (e) {
    case E::Play: {
        const bool game = g.action.empty() && g.path.empty() && !g.homebrew;
        const bool running = isRunning(g.id);
        item = action(running ? "Resume" : g.action == "get" ? "Get" : game ? "Play" : "Open", [this]() { play(); });
        item.glyph = g.action == "get" ? "download" : "play";
        break;
    }
    case E::Update: { // a newer version
        const NroUpdate* u = nroUpdate(g);
        if (!u) break;
        const std::string path = g.path;
        const std::string to = versionName(u->latest);
        item = action(to.empty() ? tr("Update to the latest version") : trf("Update to {version}", {to}), [this, path]() { updateNro(path); });
        item.glyph = "download";
        const std::string source = u->source;
        item.value = [source]() { return source; };
        break;
    }
    case E::CloseSoftware:
#ifdef SWITCHU_MENU
        item = action("Close software", [this]() {
            m_launcher.terminateApplication();
            say("Closing it...");
        }, true);
        item.glyph = "power";
#endif
        break;
    case E::Favourite:
        item = action(isFavourite(g.id) ? "Unfavourite" : "Favourite", [this, g]() { toggleFavourite(g); });
        item.glyph = "star";
        break;
    case E::Rearrange:
        item = action("Rearrange", [this]() { startMove(); });
        item.glyph = "sort";
        break;
    case E::MoveTo:
    case E::Appearance:
    case E::Info:
    case E::More: { // a group: it opens in the same sheet
        const plus::Level level = *plus::opens(e);
        item = action(e == E::MoveTo ? "Move to…" : e == E::Appearance ? "Appearance…" : e == E::Info ? "Info…" : "More…",
                      [this, level]() { showOptionLevel(level); });
        item.glyph = e == E::MoveTo ? "arrows" : e == E::Appearance ? "sun" : "dots";
        item.stay = true;
        break;
    }
    case E::Delete:
        if (!g.path.empty() && g.action.empty() && g.path != "sdmc:/hbmenu.nro") { // a .nro: off the SD card (not the homebrew menu: the Album needs it)
            const std::string path = g.path, name = g.name;
            const std::uint64_t id = g.id;
            const int pg = m_page;
            item = action("Delete", [this, path, name, id, pg]() {
                openMenu(trf("Delete {game}?", {name}), {
                    action("Delete it from the SD card", [this, path, name, id, pg]() {
                        std::error_code ec;
                        if (!std::filesystem::remove(path, ec) || ec) {
                            say(trf("Couldn't delete {game}.", {name}));
                            return;
                        }
                        LibraryEdit edit(*this);
                        for (int p = 0; p < pageCount(); ++p) {
                            auto& page = m_pages[p];
                            page.erase(std::remove_if(page.begin(), page.end(), [id](const Game& x) { return x.id == id; }), page.end());
                            m_sels[p] = std::clamp(m_sels[p], 0, std::max(0, static_cast<int>(page.size()) - 1));
                        }
                        if (m_page == pg) m_scroll = static_cast<float>(sel());
                        saveOrder(pg);
                        saveLists(m_pages[kGames], homebrewToSave());
                        m_audio.play("toggle_off");
                        say(trf("{game} was deleted.", {name}));
                        wantArt();
                    }, true),
                    action("Cancel", [] {}),
                });
            }, true);
            item.glyph = "trash";
        } else if (g.path.empty() && g.action.empty()) { // a game or an NRO forwarder: uninstalled from the console
            const std::uint64_t id = g.id;
            const std::string name = g.name;
            item = action("Delete", [this, id, name]() {
                if (isRunning(id)) {
                    say(trf("Close {game} first.", {name}));
                    return;
                }
                openMenu(trf("Delete {game}?", {name}), {
                    action("Delete it from the console", [this, id, name]() {
                        if (m_deleteJob.valid()) {
                            say(trf("Still deleting {game}...", {m_deleteName}));
                            return;
                        }
                        m_deleteId = id;
                        m_deleteName = name;
                        say(trf("Deleting {game}...", {name}));
                        m_deleteJob = std::async(std::launch::async, [id]() {
                            offScreenCore();
                            return static_cast<std::uint32_t>(nsDeleteApplicationCompletely(id));
                        });
                    }, true),
                    action("Cancel", [] {}),
                });
            }, true);
            item.glyph = "trash";
        }
        break;
    case E::Rename:
        item = action("Rename", [this, g]() { renameCard(g); });
        item.glyph = "tag";
        break;
    case E::CardPicture:
        item = action("Card picture", [this, g]() { openTitlePicker(g, true); });
        item.glyph = "copy";
        break;
    case E::BackgroundPicture:
        item = action("Background picture", [this, g]() { openTitlePicker(g, false, {}, true); });
        item.glyph = "sun";
        break;
    case E::TitlePicture: // a game's, and homebrew's too (a port, an app, one moved to Games): chosen by hand for homebrew
        item = action("Title picture", [this, g]() { openTitlePicker(g); });
        item.glyph = "tag";
        break;
    case E::IconPicture:
        item = action("Icon picture", [this, g]() { openIconPicker(g, customIconKey(g), false); });
        item.glyph = "copy";
        item.detail = "The square icon in the grid and the cross view";
        break;
    case E::FullCard: { // a port looks like a game: a cover, as a game's card
        const std::uint64_t id = g.id;
        const std::string key = g.path.empty() ? idText(g.id) : g.path;
        item = action(g.fullCard ? "Show as an icon" : "Show as a full card", [this, key, id]() {
            auto& list = m_settings.fullCards;
            const auto at = std::find(list.begin(), list.end(), key);
            if (at != list.end()) list.erase(at);
            else list.push_back(key);
            m_settings.save();
            applyNames();
            forgetShown(id);
            auto it = m_art.find(id);
            if (it != m_art.end()) { // its card again, the other way
                it->second.cardAsked = false;
                app().gpu().waitIdle(); // it may still be drawing
                it->second.card.reset();
            }
            m_thumbs.erase(id);
            wantArt();
        });
        item.glyph = "copy";
        break;
    }
    case E::DownloadPictures: {
        const std::uint64_t id = g.id;
        item = action("Download new pictures", [this, id]() {
            forgetArt(id);
            auto it = m_art.find(id);
            if (it != m_art.end()) {
                it->second.cardAsked = it->second.bgAsked = it->second.tileAsked = false;
                app().gpu().waitIdle(); // they may still be drawing
                it->second.card.reset();
                it->second.bg.reset();
                it->second.tile.reset();
            }
            m_thumbs.erase(id); // (the old one's small copy)
            wantArt();
        });
        item.glyph = "restart";
        break;
    }
    case E::Details:
        item = action("Details", [this]() { openCrossInfo(); });
        item.glyph = "dots";
        break;
    case E::AboutGame:
        item = action("About this game", [this, g]() { openGameInfo(g); });
        item.glyph = "dots";
        break;
    case E::Note:
        item = action("Note", [this, g]() { editNote(g); });
        item.glyph = "tag";
        break;
    case E::CopyMusic:
        item = action("Copy its music", [this, g]() { copyGameMusic(g); });
        item.glyph = "music";
        item.detail = "Choose its songs, hear them, rename them, then copy them to the SD card's music folder";
        item.value = [this, g]() -> std::string {
            if (!m_gm || m_gmGame != g.name) return {};
            return std::to_string(m_gm->done.load()) + " / " + std::to_string(m_gm->found.load());
        };
        break;
    case E::SearchGames:
        item = action("Search games", [this]() { searchGames(); });
        item.glyph = "search";
        break;
    case E::PanelButton:
#ifdef SWITCHU_MENU
        item = action("Put on the panel button", [this, g]() {
            m_settings.panelApp = idText(g.id);
            m_settings.save();
            m_audio.play("toggle_on");
            say(trf("{app} is on the panel's right button now (where News was).", {g.name}));
        });
        item.glyph = "copy";
#endif
        break;
    case E::Hide:
        item = action("Hide this card", [this, g]() { hideCard(g); }); // (it stays installed)
        item.glyph = "moon";
        break;
    case E::OpenApplet: // (CardsNX: a .nro as a library applet, not over a game)
        item = action("Open in applet mode", [this, path = g.path] { openNro(path, true); });
        item.glyph = "play";
        break;
    case E::Achievements: // (CardsNX: medals, level, This game / All games)
        item = action("Achievements", [this]() { openTrophies(); });
        item.glyph = "trophy";
        break;
    }
    return item;
}

namespace {
const nxui::Rect kOptCard{176.f, 84.f, 928.f, 552.f};
constexpr float kOptRowsY = 150.f; // below the title and its line, within the card
// Plus's buttons: the first (Play) across the top, the rest two to a row;
// in a group (wide false) all of them two to a row.
nxui::Rect optionRow(size_t n, size_t i, float dy, bool wide = true) {
    const float x = kOptCard.x + 32.f + 260.f + 36.f - 10.f, w = kOptCard.x + kOptCard.width - 26.f - x;
    const float top = kOptCard.y + kOptRowsY + dy;
    if (wide && i == 0) return {x, top, w, 56.f};
    const float head = wide ? 66.f : 0.f; // (below Play)
    const size_t k = wide ? i - 1 : i, cells = wide ? n - 1 : n;
    const size_t rows = std::max<size_t>(1, (cells + 1) / 2);
    const float pitch = std::min(60.f, (kOptCard.height - kOptRowsY - 40.f - head) / static_cast<float>(rows));
    const float cw = (w - 10.f) * 0.5f;
    return {x + (cw + 10.f) * static_cast<float>(k % 2), top + head + pitch * static_cast<float>(k / 2), cw, pitch - 8.f};
}
// The sheet's "B Back", bottom right: textW is its width; the rect it's tapped in
// (the text starts kOptBackPad in, its middle is the rect's middle).
constexpr float kOptBackPad = 16.f, kOptBackH = 48.f;
nxui::Rect optionBackRect(float textW, float dy) {
    const float x = kOptCard.x + kOptCard.width - 30.f - textW, mid = kOptCard.y + kOptCard.height - 26.f + dy;
    return {x - kOptBackPad, mid - kOptBackH * 0.5f, textW + 2.f * kOptBackPad, kOptBackH};
}
} // namespace

namespace {
const nxui::Rect kPickCard{120.f, 40.f, 1040.f, 640.f};
constexpr int kPickCols = 6, kPickRows = 4;
// kind 0 title pictures; 1 covers (tall: 8 a row, 2 rows); 2 backgrounds (wide: 4 a row, 3 rows).
int pickCols(int kind) { return kind == 1 ? 8 : kind == 2 ? 4 : kPickCols; }
nxui::Rect pickTile(int i, float dy, int kind) {
    const int cols = pickCols(kind);
    const float gap = 12.f, x0 = kPickCard.x + 30.f, y0 = kPickCard.y + 100.f + dy;
    const float w = (kPickCard.width - 60.f - gap * (cols - 1)) / cols;
    const float h = kind == 1 ? 236.f : kind == 2 ? w * 9.f / 16.f + 34.f : 112.f;
    return {x0 + (w + gap) * static_cast<float>(i % cols), y0 + (h + gap) * static_cast<float>(i / cols), w, h};
}
} // namespace

namespace {
// "Earned", how far along ("3.2 / 10 h", "4 / 10"), or "Locked" (one that happens in a game).
std::string achievementStatus(const switchu::achievements::Milestone& m, const switchu::achievements::Facts& f, bool done) {
    namespace ach = switchu::achievements;
    if (done) return tr("Earned");
    std::uint32_t have = 0;
    switch (m.kind) {
        case ach::Kind::Hours: {
            char buf[48];
            std::snprintf(buf, sizeof(buf), "%.1f / %u h", static_cast<double>(f.seconds) / 3600.0, m.goal);
            return buf;
        }
        case ach::Kind::Games: have = f.games; break;
        case ach::Kind::Installed: have = f.installed; break;
        case ach::Kind::Earned: have = f.earned; break;
        case ach::Kind::Moment: return tr("Locked");
    }
    return std::to_string(std::min(have, m.goal)) + " / " + std::to_string(m.goal);
}

bool hasPerfect(const switchu::achievements::Milestone& m, const switchu::packs::Pack& pack) {
    return pack.valid() || std::strcmp(m.id, "perfect") != 0; // (only a game with its own has a Perfect)
}
} // namespace

// stats: the games' (not media apps': their time isn't play); installed: how many games there are.
CardsActivity::Achieved CardsActivity::collectAchievements(const std::vector<PlayStat>& stats,
                                                           const std::map<std::uint64_t, std::string>& names, bool every,
                                                           long long seenAt, std::uint32_t installed) {
    namespace ach = switchu::achievements;
    Achieved out;
    ach::Earned e = ach::load();
    const bool first = !e.existed; // what was earned before HomeNX counted: kept without a word
    const long long now = static_cast<long long>(std::time(nullptr));
    bool changed = false;
    const bool milestones = true; // (Settings' switch for them went with the old rows)
    if (every) { // every game's stats: each one's milestones, and the totals the overlay shows
        std::uint64_t total = 0;
        std::uint32_t played = 0;
        for (const PlayStat& s : stats) {
            total += s.seconds;
            played += s.launches > 0 ? 1 : 0;
            const ach::Facts p{s.seconds};
            if (milestones) for (const ach::Milestone& m : ach::kPerGame)
                changed |= ach::progress(m, p) >= 1.f && e.when.emplace(ach::key(s.id, m.id), now).second;
        }
        changed |= e.totalSeconds != total || e.gamesPlayed != played;
        e.totalSeconds = total;
        e.gamesPlayed = played;
        const ach::Facts all{total, played, installed, ach::earnedFromPacks(e)};
        if (milestones) for (const ach::Milestone& m : ach::kOverall)
            changed |= ach::progress(m, all) >= 1.f && e.when.emplace(ach::overallKey(m.id), now).second;
    }
    if (changed || first) ach::save(e);
    if (first || seenAt == 0) { // the first time: nothing said, from now on
        out.newest = now;
        return out;
    }
    // New since HOME last looked: earned here just now, or by the daemon during a game.
    for (const auto& [k, when] : e.when) {
        out.newest = std::max(out.newest, static_cast<long long>(when));
        if (when <= seenAt) continue;
        const size_t space = k.find(' ');
        if (space == std::string::npos) continue;
        const std::string who = k.substr(0, space), id = k.substr(space + 1);
        const bool overall = who == "all";
        auto said = [&](const ach::Milestone& m) {
            if (id != m.id) return;
            std::string game;
            if (!overall) {
                const auto it = names.find(std::strtoull(who.c_str(), nullptr, 16));
                if (it != names.end()) game = " (" + it->second + ")";
            }
            out.said.push_back(tr(m.name) + game);
            out.unlocks.push_back({tr(m.name), game.size() > 3 ? game.substr(2, game.size() - 3) : std::string(),
                                   static_cast<int>(m.tier), ach::tierPoints(m.tier)});
        };
        if (milestones && overall) for (const ach::Milestone& m : ach::kOverall) said(m);
        else if (milestones) for (const ach::Milestone& m : ach::kPerGame) said(m);
        if (!overall && id.rfind("p.", 0) == 0) { // the game's own (its pack)
            const std::uint64_t title = std::strtoull(who.c_str(), nullptr, 16);
            const auto it = names.find(title);
            for (const switchu::packs::Achievement& p : switchu::packs::load(title).list)
                if ("p." + p.id == id) {
                    out.said.push_back(p.name + (it != names.end() ? " (" + it->second + ")" : std::string()));
                    out.unlocks.push_back({p.name, it != names.end() ? it->second : std::string(), 1,
                                           ach::tierPoints(ach::Tier::Silver)});
                }
        }
    }
    return out;
}

// ---------------------------------------------------------------- Profile and search

namespace {
const nxui::Rect kProfileBox{150.f, 24.f, 980.f, 672.f};
nxui::Rect profileButtonRect(int i, int count) { // the buttons along the bottom, centred
    const float w = 230.f, gap = 16.f, total = w * static_cast<float>(count) + gap * static_cast<float>(count - 1);
    return {kProfileBox.x + (kProfileBox.width - total) * 0.5f + (w + gap) * static_cast<float>(i), kProfileBox.y + 598.f, w, 50.f};
}
nxui::Rect profileAccountRect(int i, int count) { // the console's accounts, in a row
    const float gap = 12.f, room = kProfileBox.width - 100.f;
    const float w = std::min(214.f, (room - gap * static_cast<float>(std::max(0, count - 1))) / static_cast<float>(std::max(1, count)));
    return {kProfileBox.x + 50.f + (w + gap) * static_cast<float>(i), kProfileBox.y + 494.f, w, 84.f};
}
} // namespace

// Your picture at the top: you, your level and best medals (the shelf), your play, the console's
// accounts with their friend codes (A on one plays as it), and what to do from here.
void CardsActivity::openProfile() {
    namespace ach = switchu::achievements;
    m_profileName.clear();
    app().gpu().waitIdle(); // (the accounts' pictures from last time may still be drawing)
    m_profileUsers.clear();
    std::vector<AccountUidLike> uids;
    for (User& u : listUsers()) {
        ProfileUser p;
        p.uid = u.uid;
        p.name = u.name;
        auto tex = std::make_unique<nxui::Texture>();
        if (!u.picture.empty() && tex->loadFromMemory(app().gpu(), app().renderer(), u.picture.data(), u.picture.size(), 96))
            p.pic = std::move(tex);
        if (u.uid.uid[0] == m_user.uid[0] && u.uid.uid[1] == m_user.uid[1]) m_profileName = u.name;
        uids.push_back(u.uid);
        m_profileUsers.push_back(std::move(p));
    }
#ifdef SWITCHU_MENU
    if (!m_profileCodesJob.valid()) // every account's friend code, read on a thread
        m_profileCodesJob = std::async(std::launch::async, [uids]() {
            offScreenCore();
            std::vector<std::string> codes;
            for (const AccountUidLike& id : uids) {
                AccountUid uid{};
                uid.uid[0] = id.uid[0];
                uid.uid[1] = id.uid[1];
                codes.push_back(loadFriendCode(uid));
            }
            threadDone();
            return codes;
        });
#endif
    m_profileSeconds = m_profileTopSeconds = 0;
    m_profilePlayed = 0;
    m_profileTop.clear();
    for (const Game& g : m_pages[kGames]) {
        if (!g.path.empty() || !g.action.empty() || g.homebrew) continue;
        m_profileSeconds += g.playSeconds;
        if (g.playSeconds > 0) ++m_profilePlayed;
        if (g.playSeconds > m_profileTopSeconds) {
            m_profileTopSeconds = g.playSeconds;
            m_profileTop = g.name;
        }
    }
    // Medals as the Achievements screen counts them; the shelf: the best ones, newest first.
    const ach::Earned earned = ach::load();
    m_profilePoints = 0;
    for (int& n : m_profileMedals) n = 0;
    m_shelf.clear();
    for (const auto& [k, when] : earned.when) {
        const size_t space = k.find(' ');
        if (space == std::string::npos) continue;
        const std::string id = k.substr(space + 1);
        const ach::Milestone* m = ach::milestone(id.c_str());
        if (!m && id.rfind("p.", 0) != 0) continue;
        const int tier = m ? static_cast<int>(m->tier) : 1;
        m_profilePoints += ach::tierPoints(static_cast<ach::Tier>(tier));
        ++m_profileMedals[std::clamp(tier, 0, 2)];
        if (m) m_shelf.push_back({tr(m->name), tier, static_cast<long long>(when)});
    }
    std::sort(m_shelf.begin(), m_shelf.end(), [](const ShelfMedal& a, const ShelfMedal& b) {
        return a.tier != b.tier ? a.tier > b.tier : a.when > b.when;
    });
    if (m_shelf.size() > 6) m_shelf.resize(6);
    m_profileRow = 0;
    m_profileUser = 0;
    for (size_t i = 0; i < m_profileUsers.size(); ++i)
        if (m_profileUsers[i].uid.uid[0] == m_user.uid[0] && m_profileUsers[i].uid.uid[1] == m_user.uid[1]) m_profileUser = static_cast<int>(i);
    m_profileSel = 0;
    if (!m_profileOpen) {
        m_profileIn = m_settings.motion ? 0.f : 1.f;
        m_audio.play("show_modal");
    }
    m_profileOpen = true;
}

int CardsActivity::profileButtons() const {
#ifdef SWITCHU_MENU
    return 3; // Achievements, Add a friend, Manage users
#else
    return 2;
#endif
}

void CardsActivity::profileButton(int i) {
#ifndef SWITCHU_MENU
    if (i >= 1) ++i; // (no Add a friend)
#endif
    m_profileOpen = false;
    m_audio.play("activation");
    if (i == 0) {
        openTrophies();
    } else if (i == 1) {
#ifdef SWITCHU_MENU
        openSocial();
        if (m_social) m_social->showAddFriend();
#endif
    } else {
        openUsers(); // (adding and removing users)
    }
}

// An account: games start as it from now on.
void CardsActivity::profileAccount(int i) {
    if (i < 0 || i >= static_cast<int>(m_profileUsers.size())) return;
    const ProfileUser& p = m_profileUsers[(size_t)i];
    if (p.uid.uid[0] == m_user.uid[0] && p.uid.uid[1] == m_user.uid[1]) return;
    setUser(p.uid);
    m_audio.play("toggle_on");
    say(trf("Games start as {user} now.", {p.name}));
    m_profileName = p.name;
}

void CardsActivity::updateProfile() {
    auto& in = app().input();
    using B = nxui::Button;
    m_profileIn = std::min(1.f, m_profileIn + 0.08f);
    if (in.isDown(B::B) || in.isDown(B::Plus)) {
        m_profileOpen = false;
        m_audio.play("hide_modal");
        return;
    }
    const bool accounts = !m_profileUsers.empty();
    if ((in.isDown(B::DUp) || in.isDown(B::LStickU)) && m_profileRow == 1 && accounts) {
        m_profileRow = 0;
        m_audio.play("navigation");
    }
    if ((in.isDown(B::DDown) || in.isDown(B::LStickD)) && m_profileRow == 0) {
        m_profileRow = 1;
        m_audio.play("navigation");
    }
    if (!accounts) m_profileRow = 1;
    int& at = m_profileRow == 0 ? m_profileUser : m_profileSel;
    const int n = m_profileRow == 0 ? static_cast<int>(m_profileUsers.size()) : profileButtons();
    if ((in.isDown(B::DLeft) || in.isDown(B::LStickL)) && at > 0) {
        --at;
        m_audio.play("navigation");
    }
    if ((in.isDown(B::DRight) || in.isDown(B::LStickR)) && at < n - 1) {
        ++at;
        m_audio.play("navigation");
    }
    if (in.isDown(B::A)) {
        if (m_profileRow == 0) profileAccount(m_profileUser);
        else profileButton(m_profileSel);
    }
}

void CardsActivity::drawProfile(nxui::Renderer& r) {
    if (!m_profileOpen) return;
#ifdef SWITCHU_MENU
    if (m_profileCodesJob.valid() && m_profileCodesJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const std::vector<std::string> codes = m_profileCodesJob.get();
        for (size_t i = 0; i < codes.size() && i < m_profileUsers.size(); ++i) m_profileUsers[i].code = codes[i];
        m_profileCodesRead = true;
    }
#endif
    const float a = easeOut(m_profileIn);
    const bool md = m3();
    const nxui::Color ink = md ? m_m3.onSurface : kWhite, quiet = md ? m_m3.onSurfaceVar : kMuted;
    const nxui::Color hue = md ? m_m3.primary : accent();
    const nxui::Color tile = md ? m_m3.surfaceHigh : nxui::Color(1.f, 1.f, 1.f, 0.07f);
    const float ring = 0.8f + 0.2f * std::sin(m_decoTime * 5.f), spin = m_settings.motion ? m_decoTime * 0.25f : 0.f;
    auto medalColour = [](int tier) {
        return tier == 2 ? nxui::Color(1.f, 0.80f, 0.27f, 1.f) : tier == 1 ? nxui::Color(0.78f, 0.81f, 0.86f, 1.f)
                                                                        : nxui::Color(0.84f, 0.54f, 0.30f, 1.f);
    };
    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, 0.5f * a));
    const nxui::Rect box = scaled(kProfileBox, 0.95f + 0.05f * a);
    const float dy = box.y - kProfileBox.y;
    frost(r, box, md ? 44.f : 34.f, nxui::Color(0.08f, 0.09f, 0.13f, 0.92f * a));
    if (!md) r.drawRoundedRectOutline(box, nxui::Color(1.f, 1.f, 1.f, 0.16f * a), 34.f, 1.5f);
    const float x0 = kProfileBox.x + 50.f, y0 = kProfileBox.y + dy;

    // You: your picture in a turning frame, your name, friend code and level.
    const float ax = x0 + 76.f, ay = y0 + 108.f;
    if (md) drawBumpy(r, ax, ay, 84.f, 10, 0.06f, m_m3.primary.withAlpha(a), spin);
    else r.drawCircle({ax, ay}, 82.f, accent(0.9f * a), 64);
    if (m_avatar && m_avatar->valid()) r.drawTextureRounded(m_avatar.get(), {ax - 72.f, ay - 72.f, 144.f, 144.f}, 72.f, kWhite.withAlpha(a));
    else r.drawCircle({ax, ay}, 72.f, tile.withAlpha(tile.a * a), 64);
    r.drawCircle({ax + 53.f, ay + 53.f}, 14.f, (md ? m_m3.surfaceC : nxui::Color(0.08f, 0.09f, 0.13f, 1.f)).withAlpha(a), 24);
    r.drawCircle({ax + 53.f, ay + 53.f}, 10.f, (m_online ? kGreen : nxui::Color(0.6f, 0.62f, 0.66f, 1.f)).withAlpha(a), 24);
    const float tx = ax + 114.f;
    nxui::Font& big = md && m_headFont ? m_fHead : m_fTitle;
    const std::string name = m_profileName.empty() ? tr("You") : m_profileName;
    textMid(r, big, fit(big, name, 500.f), tx, ay - 44.f, ink.withAlpha(a));
    std::string myCode;
    for (const ProfileUser& p : m_profileUsers)
        if (p.uid.uid[0] == m_user.uid[0] && p.uid.uid[1] == m_user.uid[1]) myCode = p.code;
#ifdef SWITCHU_MENU
    if (myCode.empty() && !m_profileCodesRead) myCode = tr("Reading...");
#endif
    if (!myCode.empty()) textMid(r, m_fBody, myCode, tx, ay - 6.f, quiet.withAlpha(a));
    const int level = 1 + m_profilePoints / 100;
    const std::string lv = trf("Level {n}", {std::to_string(level)}) + "  ·  " + trf("{n} points", {std::to_string(m_profilePoints)});
    const nxui::Rect chip{tx, ay + 22.f, measured(m_fPill, lv).x + 36.f, 40.f};
    if (md) softSurface(r, chip, 20.f, m_m3.primaryC, a);
    else r.drawRoundedRect(chip, accent(0.85f * a), 20.f);
    textMid(r, m_fPill, lv, chip.x + 18.f, chip.y + 20.f, (md ? m_m3.onPrimaryC : kWhite).withAlpha(a));
    for (int t = 2, at = 0; t >= 0; --t, ++at) { // your medals: gold, silver, bronze
        const float mx = kProfileBox.x + kProfileBox.width - 70.f - 84.f * static_cast<float>(at);
        r.drawCircle({mx, ay - 20.f}, 24.f, medalColour(t).withAlpha(a), 40);
        icon(r, "trophy", mx, ay - 20.f, 24.f, nxui::Color(0.1f, 0.08f, 0.05f, 0.85f * a));
        const std::string n = std::to_string(m_profileMedals[t]);
        textMid(r, m_fPill, n, mx - measured(m_fPill, n).x * 0.5f, ay + 22.f, ink.withAlpha(a));
    }

    // The shelf: your best medals.
    float y = y0 + 232.f;
    textMid(r, m_fBody, "Shelf", x0, y, hue.withAlpha(a), 0.95f);
    const float sw = (kProfileBox.width - 100.f - 5.f * 12.f) / 6.f;
    if (m_shelf.empty()) textMid(r, m_fBody, "Earn achievements to fill your shelf", x0, y + 54.f, quiet.withAlpha(a));
    for (size_t i = 0; i < m_shelf.size(); ++i) {
        const float in = m_settings.motion ? easeOutBack(m_profileIn * 1.6f - 0.08f * static_cast<float>(i)) : 1.f;
        const nxui::Rect t{x0 + (sw + 12.f) * static_cast<float>(i), y + 20.f + 16.f * (1.f - in), sw, 100.f};
        r.drawRoundedRect(t, tile.withAlpha(tile.a * a), 20.f);
        const ShelfMedal& s = m_shelf[i];
        r.drawCircle({t.x + t.width * 0.5f, t.y + 36.f}, 22.f, medalColour(s.tier).withAlpha(a), 40);
        icon(r, "trophy", t.x + t.width * 0.5f, t.y + 36.f, 22.f, nxui::Color(0.1f, 0.08f, 0.05f, 0.85f * a));
        const std::string label = fit(m_fBody, s.name, sw - 14.f, 0.85f);
        textMid(r, m_fBody, label, t.x + (t.width - measured(m_fBody, label).x * 0.85f) * 0.5f, t.y + 78.f, ink.withAlpha(a), 0.85f);
    }

    // Your play.
    y = y0 + 372.f;
    const float stw = (kProfileBox.width - 100.f - 2.f * 12.f) / 3.f;
    const std::string facts[3][2] = {
        {"Played", playTime(m_profileSeconds)},
        {"Games", std::to_string(m_profilePlayed)},
        {"Most played", m_profileTop.empty() ? std::string("-") : m_profileTop + "  " + playTime(m_profileTopSeconds)},
    };
    for (int i = 0; i < 3; ++i) {
        const nxui::Rect t{x0 + (stw + 12.f) * static_cast<float>(i), y, stw, 76.f};
        r.drawRoundedRect(t, tile.withAlpha(tile.a * a), 20.f);
        textMid(r, m_fBody, facts[i][0], t.x + 18.f, t.y + 22.f, quiet.withAlpha(a), 0.9f);
        textMid(r, m_fLabel, fit(m_fLabel, facts[i][1], t.width - 36.f), t.x + 18.f, t.y + 52.f, ink.withAlpha(a));
    }

    // The console's accounts: picture, name, friend code; the one playing filled.
    textMid(r, m_fBody, "Accounts", x0, y0 + 474.f, hue.withAlpha(a), 0.95f);
    const int users = static_cast<int>(m_profileUsers.size());
    for (int i = 0; i < users; ++i) {
        const ProfileUser& p = m_profileUsers[(size_t)i];
        nxui::Rect t = profileAccountRect(i, users);
        t.y += dy;
        const bool playing = p.uid.uid[0] == m_user.uid[0] && p.uid.uid[1] == m_user.uid[1];
        if (playing) {
            if (md) softSurface(r, t, 22.f, m_m3.primaryC, a);
            else r.drawRoundedRect(t, accent(0.5f * a), 22.f);
        } else {
            r.drawRoundedRect(t, tile.withAlpha(tile.a * a), 22.f);
        }
        if (m_profileRow == 0 && i == m_profileUser)
            r.drawRoundedRectOutline({t.x - 3.f, t.y - 3.f, t.width + 6.f, t.height + 6.f}, hue.withAlpha(ring * a), 25.f, 3.f);
        const float px = t.x + 34.f, py = t.y + t.height * 0.5f;
        if (p.pic && p.pic->valid()) r.drawTextureRounded(p.pic.get(), {px - 23.f, py - 23.f, 46.f, 46.f}, 23.f, kWhite.withAlpha(a));
        else r.drawCircle({px, py}, 23.f, (md ? m_m3.secondaryC : nxui::Color(1.f, 1.f, 1.f, 0.15f)).withAlpha(a), 40);
        const nxui::Color pink = playing && md ? m_m3.onPrimaryC : ink, pquiet = playing && md ? m_m3.onPrimaryC : quiet;
        const float room = t.width - 76.f;
        textMid(r, m_fPill, fit(m_fPill, p.name, room, 0.95f), px + 32.f, py - 12.f, pink.withAlpha(a), 0.95f);
        std::string code = p.code;
#ifdef SWITCHU_MENU
        if (code.empty()) code = m_profileCodesRead ? tr("No friend code") : tr("Reading...");
#endif
        if (!code.empty()) { // the whole code, a little smaller when the card is narrow (not cut off)
            const float cs = std::clamp(room / std::max(1.f, measured(m_fBody, code).x), 0.55f, 0.8f);
            textMid(r, m_fBody, fit(m_fBody, code, room, cs), px + 32.f, py + 14.f, pquiet.withAlpha(0.9f * a), cs);
        }
    }

    // What to do from here.
#ifdef SWITCHU_MENU
    static const char* const kButtons[] = {"Achievements", "Add a friend", "Manage users"};
    static const char* const kGlyphs[] = {"trophy", "friends", "gear"};
#else
    static const char* const kButtons[] = {"Achievements", "Manage users"};
    static const char* const kGlyphs[] = {"trophy", "gear"};
#endif
    for (int i = 0; i < profileButtons(); ++i) {
        nxui::Rect b = profileButtonRect(i, profileButtons());
        b.y += dy;
        const bool on = m_profileRow == 1 && i == m_profileSel;
        if (md) softSurface(r, b, 25.f, on ? m_m3.primaryC : m_m3.secondaryC, a);
        else r.drawRoundedRect(b, on ? accent(0.85f * a) : nxui::Color(1.f, 1.f, 1.f, 0.10f * a), 25.f);
        if (on) r.drawRoundedRectOutline({b.x - 3.f, b.y - 3.f, b.width + 6.f, b.height + 6.f}, hue.withAlpha(ring * a), 28.f, 3.f);
        const nxui::Color ink2 = md ? (on ? m_m3.onPrimaryC : m_m3.onSecondaryC) : kWhite;
        const std::string label = kButtons[i];
        const float lw = 30.f + measured(m_fPill, label).x;
        icon(r, kGlyphs[i], b.x + (b.width - lw) * 0.5f + 12.f, b.y + 25.f, 22.f, ink2.withAlpha(a));
        textMid(r, m_fPill, label, b.x + (b.width - lw) * 0.5f + 30.f, b.y + 25.f, ink2.withAlpha(a));
    }
}

// Y: a game, an app or homebrew, by name, on any page; A on one goes to its card.
void CardsActivity::openSearch() {
    askText("Search", "A game, an app or homebrew", "", 40, [this](const std::string& text) {
        const std::string q = lower(text);
        if (q.empty()) return;
        std::vector<MenuItem> items;
        std::set<std::uint64_t> seen;
        for (int p = 0; p < pageCount() && items.size() < 40; ++p) {
            const int page = m_settings.pageOrder[(size_t)p];
            if (pageHidden(page)) continue;
            for (const Game& g : m_pages[page]) {
                if (lower(g.name).find(q) == std::string::npos || !seen.insert(g.id).second) continue;
                MenuItem row = action(g.name, [this, id = g.id]() {
                    selectById(id);
                    m_zone = Zone::Cards;
                    m_audio.play("activation");
                });
                const std::string where = pageName(page);
                row.value = [where]() { return where; };
                items.push_back(std::move(row));
                if (items.size() >= 40) break;
            }
        }
        if (items.empty()) items.push_back(info("Nothing found", nullptr));
        openMenu(trf("Search: {text}", {text}), std::move(items));
    });
}

// ---------------------------------------------------------------- Achievements (medals, points, your level)

namespace {
// Bronze, silver and gold.
nxui::Color tierColour(int tier) {
    return tier >= 2 ? nxui::Color(1.f, 0.80f, 0.27f, 1.f) : tier == 1 ? nxui::Color(0.78f, 0.81f, 0.86f, 1.f)
                     : nxui::Color(0.84f, 0.54f, 0.30f, 1.f);
}
constexpr int kPointsPerLevel = 100;
const nxui::Rect kTrophyBox{120.f, 52.f, 1040.f, 616.f};
constexpr float kTrophyTop = 212.f, kTrophyBottom = 612.f, kTrophyRowH = 72.f, kTrophyHeadH = 44.f;
} // namespace

// The Achievements screen: your level and medals, then every achievement across your games and the
// chosen game's own, each with its medal and how far along it is.
void CardsActivity::openTrophies() {
    namespace ach = switchu::achievements;
    const ach::Earned earned = ach::load();
    for (auto& tab : m_trophyTabs) tab.clear();
    m_trophyPoints = 0;
    for (int& n : m_trophyMedals) n = 0;
    for (const auto& [k, when] : earned.when) { // everything earned: its medal and points
        const size_t space = k.find(' ');
        if (space == std::string::npos) continue;
        const std::string id = k.substr(space + 1);
        int tier = 1; // (a game's own: silver)
        if (const ach::Milestone* m = ach::milestone(id.c_str())) tier = static_cast<int>(m->tier);
        else if (id.rfind("p.", 0) != 0) continue;
        m_trophyPoints += ach::tierPoints(static_cast<ach::Tier>(tier));
        ++m_trophyMedals[std::clamp(tier, 0, 2)];
    }
    std::uint32_t installed = 0;
    for (const Game& g : m_pages[kGames]) installed += g.path.empty() && g.action.empty() && !g.homebrew ? 1 : 0;
    auto row = [&](std::vector<TrophyRow>& tab, const ach::Milestone& m, const ach::Facts& f, bool done) {
        TrophyRow t;
        t.name = tr(m.name);
        t.about = tr(m.about);
        t.tier = static_cast<int>(m.tier);
        t.done = done;
        t.progress = done ? 1.f : ach::progress(m, f);
        t.status = achievementStatus(m, f, done);
        tab.push_back(std::move(t));
    };
    // This game: its own (its pack) and its milestones. All games: the ones across every game.
    m_trophyGame.clear();
    const Game* g = current();
    if (g && g->path.empty() && g->action.empty() && !g->homebrew) {
        m_trophyGame = g->name;
        const switchu::packs::Pack pack = switchu::packs::load(g->id);
        for (const switchu::packs::Achievement& p : pack.list) {
            TrophyRow t;
            t.name = p.name;
            t.about = p.about;
            t.tier = 1;
            t.done = earned.when.count(ach::key(g->id, ("p." + p.id).c_str())) != 0;
            t.progress = t.done ? 1.f : 0.f;
            t.status = tr(t.done ? "Earned" : "Locked");
            m_trophyTabs[0].push_back(std::move(t));
        }
        const ach::Facts play{g->playSeconds};
        for (const ach::Milestone& m : ach::kPerGame)
            if (hasPerfect(m, pack)) row(m_trophyTabs[0], m, play, earned.when.count(ach::key(g->id, m.id)) || ach::progress(m, play) >= 1.f);
    }
    const ach::Facts all{earned.totalSeconds, earned.gamesPlayed, installed, ach::earnedFromPacks(earned)};
    for (const ach::Milestone& m : ach::kOverall)
        row(m_trophyTabs[1], m, all, earned.when.count(ach::overallKey(m.id)) || ach::progress(m, all) >= 1.f);
    m_trophyTabs[2].clear();
    m_trophyGamesBuilt = false;
    m_trophyTab = m_trophyGame.empty() ? 1 : 0;
    m_trophySel = 0;
    m_trophyScroll = 0.f;
    m_trophyOpen = true;
    m_trophyIn = m_settings.motion ? 0.f : 1.f;
    m_audio.play("show_modal");
}

// Achievements > Each game: every installed game with achievements, how many of them are earned (a
// bar each, and the points they brought), the most complete first.
void CardsActivity::buildTrophyGames() {
    namespace ach = switchu::achievements;
    m_trophyGamesBuilt = true;
    std::vector<TrophyRow>& tab = m_trophyTabs[2];
    tab.clear();
    const ach::Earned earned = ach::load();
    for (const Game& g : m_pages[kGames]) {
        if (!g.path.empty() || !g.action.empty() || g.homebrew) continue;
        const switchu::packs::Pack pack = switchu::packs::load(g.id);
        int done = 0, total = 0, points = 0;
        for (const switchu::packs::Achievement& p : pack.list) {
            ++total;
            if (earned.when.count(ach::key(g.id, ("p." + p.id).c_str()))) {
                ++done;
                points += ach::tierPoints(static_cast<ach::Tier>(1)); // (a game's own: silver)
            }
        }
        const ach::Facts play{g.playSeconds};
        for (const ach::Milestone& m : ach::kPerGame) {
            if (!hasPerfect(m, pack)) continue;
            ++total;
            if (earned.when.count(ach::key(g.id, m.id)) || ach::progress(m, play) >= 1.f) {
                ++done;
                points += ach::tierPoints(m.tier);
            }
        }
        if (!total) continue;
        TrophyRow t;
        t.game = true;
        t.name = g.name;
        t.about = trf("{n} of {total} earned", {std::to_string(done), std::to_string(total)});
        t.done = done == total;
        t.tier = t.done ? 2 : done ? 1 : 0;
        t.progress = static_cast<float>(done) / static_cast<float>(total);
        t.status = std::to_string(static_cast<int>(std::lround(t.progress * 100.f))) + "%";
        t.points = points;
        tab.push_back(std::move(t));
    }
    std::stable_sort(tab.begin(), tab.end(), [](const TrophyRow& a, const TrophyRow& b) {
        return a.progress != b.progress ? a.progress > b.progress : a.name < b.name;
    });
}

void CardsActivity::updateTrophies() {
    auto& in = app().input();
    using B = nxui::Button;
    m_trophyIn = std::min(1.f, m_trophyIn + 0.08f);
    if (in.isDown(B::B) || in.isDown(B::Plus)) {
        m_trophyOpen = false;
        m_audio.play("hide_modal");
        return;
    }
    // L / R: this game (when there's one), all games, each game.
    if (in.isDown(B::L) || in.isDown(B::R) || in.isDown(B::ZL) || in.isDown(B::ZR)) {
        const int first = m_trophyGame.empty() ? 1 : 0;
        int t = m_trophyTab + (in.isDown(B::R) || in.isDown(B::ZR) ? 1 : -1);
        if (t > 2) t = first;
        if (t < first) t = 2;
        m_trophyTab = t;
        if (t == 2 && !m_trophyGamesBuilt) buildTrophyGames();
        m_trophySel = 0;
        m_trophyScroll = 0.f;
        m_audio.play("tab_transition");
    }
    // The grid: two across.
    const int n = static_cast<int>(m_trophyTabs[m_trophyTab].size());
    int next = m_trophySel;
    if (in.isDown(B::DLeft) || in.isDown(B::LStickL)) next -= 1;
    if (in.isDown(B::DRight) || in.isDown(B::LStickR)) next += 1;
    if (in.isDown(B::DUp) || in.isDown(B::LStickU)) next -= 2;
    if (in.isDown(B::DDown) || in.isDown(B::LStickD)) next += 2;
    next = std::clamp(next, 0, std::max(0, n - 1));
    if (next != m_trophySel) {
        m_trophySel = next;
        m_audio.play("navigation");
    }
}

void CardsActivity::drawTrophies(nxui::Renderer& r) {
    if (!m_trophyOpen) return;
    const float a = easeOut(m_trophyIn);
    const bool md = m3();
    const nxui::Color ink = md ? m_m3.onSurface : kWhite, quiet = md ? m_m3.onSurfaceVar : kMuted;
    const nxui::Color hue = md ? m_m3.primary : accent();
    const nxui::Color tile = md ? m_m3.surfaceHigh : nxui::Color(1.f, 1.f, 1.f, 0.07f);
    const nxui::Color track = md ? m_m3.secondaryC : nxui::Color(1.f, 1.f, 1.f, 0.14f);
    const float ring = 0.8f + 0.2f * std::sin(m_decoTime * 5.f), spin = m_settings.motion ? m_decoTime * 0.3f : 0.f;
    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, 0.5f * a));
    const nxui::Rect box = scaled(kTrophyBox, 0.95f + 0.05f * a);
    const float dy = box.y - kTrophyBox.y;
    frost(r, box, md ? 44.f : 34.f, nxui::Color(0.08f, 0.09f, 0.13f, 0.92f * a));
    if (!md) r.drawRoundedRectOutline(box, nxui::Color(1.f, 1.f, 1.f, 0.16f * a), 34.f, 1.5f);
    const float x0 = kTrophyBox.x + 44.f, y0 = kTrophyBox.y + dy;

    // Your level: a medal with a ring that fills towards the next one.
    const int level = 1 + m_trophyPoints / kPointsPerLevel, into = m_trophyPoints % kPointsPerLevel;
    const float fill = static_cast<float>(into) / kPointsPerLevel * clamp01(m_trophyIn * 1.4f);
    const float cx = x0 + 60.f, cy = y0 + 84.f;
    r.drawRoundedRectOutline({cx - 60.f, cy - 60.f, 120.f, 120.f}, track.withAlpha(track.a * a), 60.f, 7.f);
    constexpr int kSteps = 72;
    for (int i = 0; i < kSteps && static_cast<float>(i) / kSteps < fill; ++i) { // the ring, from the top round
        const float t0 = 6.28318f * static_cast<float>(i) / kSteps, t1 = 6.28318f * static_cast<float>(i + 1) / kSteps;
        auto at = [&](float t, float rad) { return nxui::Vec2{cx + rad * std::sin(t), cy - rad * std::cos(t)}; };
        r.drawTriangle(at(t0, 53.f), at(t0, 60.f), at(t1, 60.f), hue.withAlpha(a));
        r.drawTriangle(at(t0, 53.f), at(t1, 60.f), at(t1, 53.f), hue.withAlpha(a));
    }
    if (md) drawBumpy(r, cx, cy, 44.f, 9, 0.07f, m_m3.primaryC.withAlpha(a), spin);
    else r.drawCircle({cx, cy}, 44.f, accent(0.9f * a), 56);
    const std::string lv = std::to_string(level);
    nxui::Font& big = md && m_headFont ? m_fHead : m_fTitle;
    textMid(r, big, lv, cx - measured(big, lv).x * 0.5f, cy, (md ? m_m3.onPrimaryC : kWhite).withAlpha(a));
    const float tx = cx + 92.f;
    textMid(r, m_fTitle, trf("Level {n}", {std::to_string(level)}), tx, cy - 24.f, ink.withAlpha(a));
    textMid(r, m_fBody, trf("{n} points", {std::to_string(m_trophyPoints)}) + "    "
                            + trf("{n} to level {level}", {std::to_string(kPointsPerLevel - into), std::to_string(level + 1)}),
            tx, cy + 12.f, quiet.withAlpha(a));
    for (int t = 2, at = 0; t >= 0; --t, ++at) { // gold, silver, bronze
        const float mx = kTrophyBox.x + kTrophyBox.width - 76.f - 104.f * static_cast<float>(at);
        const nxui::Rect pill{mx - 44.f, cy - 26.f, 88.f, 52.f};
        r.drawRoundedRect(pill, tile.withAlpha(tile.a * a), 26.f);
        r.drawCircle({pill.x + 26.f, cy}, 18.f, tierColour(t).withAlpha(a), 32);
        icon(r, "trophy", pill.x + 26.f, cy, 20.f, nxui::Color(0.1f, 0.08f, 0.05f, 0.85f * a));
        textMid(r, m_fPill, std::to_string(m_trophyMedals[t]), pill.x + 52.f, cy, ink.withAlpha(a));
    }

    // The tabs: this game, all games.
    const float tabY = y0 + 164.f;
    float tabX = x0;
    for (int i = m_trophyGame.empty() ? 1 : 0; i < 3; ++i) {
        const std::string label = i == 0 ? fit(m_fPill, m_trophyGame, 260.f) : tr(i == 1 ? "All games" : "Each game");
        const nxui::Rect chip{tabX, tabY, measured(m_fPill, label).x + 40.f, 40.f};
        const bool on = i == m_trophyTab;
        if (on) {
            if (md) softSurface(r, chip, 20.f, m_m3.primaryC, a);
            else r.drawRoundedRect(chip, accent(0.85f * a), 20.f);
        } else {
            r.drawRoundedRect(chip, tile.withAlpha(tile.a * a), 20.f);
        }
        textMid(r, m_fPill, label, chip.x + 20.f, chip.y + 20.f, (on ? (md ? m_m3.onPrimaryC : kWhite) : quiet).withAlpha(a));
        tabX += chip.width + 10.f;
    }
    textMid(r, m_fBody, "L R", tabX + 6.f, tabY + 20.f, quiet.withAlpha(0.7f * a), 0.85f);
    if (m_trophyTab < 2 && !m_trophyTabs[m_trophyTab].empty()) { // this tab (+ > Achievements: the game's): how much is done
        const auto& tabList = m_trophyTabs[m_trophyTab];
        const int got = static_cast<int>(std::count_if(tabList.begin(), tabList.end(), [](const TrophyRow& t) { return t.done; }));
        const int pct = static_cast<int>(std::lround(100.f * static_cast<float>(got) / static_cast<float>(tabList.size())));
        const std::string sum = std::to_string(pct) + "%  ·  " + trf("{n} of {total} earned", {std::to_string(got), std::to_string(tabList.size())});
        const float right = kTrophyBox.x + kTrophyBox.width - 44.f, sw = measured(m_fBody, sum).x * 0.85f;
        const nxui::Rect sb{right - 170.f, tabY + 28.f, 170.f, 8.f};
        if (sb.x - 10.f > tabX + 40.f) {
            textMid(r, m_fBody, sum, right - sw, tabY + 10.f, quiet.withAlpha(a), 0.85f);
            r.drawRoundedRect(sb, track.withAlpha(track.a * a), 4.f);
            if (got) r.drawRoundedRect({sb.x, sb.y, std::max(8.f, sb.width * got / static_cast<float>(tabList.size())), sb.height},
                                       hue.withAlpha(a), 4.f);
        }
    }

    // The grid: two across, scrolled to keep the chosen one in view.
    const std::vector<TrophyRow>& list = m_trophyTabs[m_trophyTab];
    const float gx = x0, gy = y0 + 222.f, gw = (kTrophyBox.width - 88.f - 16.f) * 0.5f, gh = 100.f, gap = 14.f;
    const float visible = kTrophyBox.y + kTrophyBox.height - 66.f + dy - gy;
    const float chosenTop = static_cast<float>(m_trophySel / 2) * (gh + gap);
    const float rows = static_cast<float>((list.size() + 1) / 2);
    const float want = std::clamp(chosenTop - visible * 0.5f + gh * 0.5f, 0.f, std::max(0.f, rows * (gh + gap) - gap - visible));
    m_trophyScroll += (want - m_trophyScroll) * (m_settings.motion ? 0.25f : 1.f);
    if (list.empty()) textMid(r, m_fBody, "Nothing to earn here yet", gx, gy + 30.f, quiet.withAlpha(a));
    r.pushClipRect({gx - 8.f, gy - 8.f, kTrophyBox.width - 72.f, visible + 16.f});
    for (size_t i = 0; i < list.size(); ++i) {
        const TrophyRow& t = list[i];
        const float in = m_settings.motion ? easeOut(m_trophyIn * 1.8f - 0.04f * static_cast<float>(i)) : 1.f;
        const nxui::Rect cell{gx + static_cast<float>(i % 2) * (gw + 16.f), gy + static_cast<float>(i / 2) * (gh + gap) - m_trophyScroll
                                                                                  + 20.f * (1.f - in), gw, gh};
        if (cell.y + cell.height < gy - 10.f || cell.y > gy + visible + 10.f) continue;
        const float ca = a * in;
        const nxui::Color medal = tierColour(t.tier);
        // Earned: tinted in its medal's colour.
        const nxui::Color earnedTint = md ? nxui::Color(tile.r + (medal.r - tile.r) * 0.16f, tile.g + (medal.g - tile.g) * 0.16f,
                                                        tile.b + (medal.b - tile.b) * 0.16f, 1.f)
                                          : medal.withAlpha(0.2f);
        r.drawRoundedRect(cell, (t.done ? earnedTint : tile).withAlpha((t.done ? earnedTint.a : tile.a) * ca), 22.f);
        if (static_cast<int>(i) == m_trophySel) // a line right round it
            r.drawRoundedRectOutline({cell.x - 3.f, cell.y - 3.f, cell.width + 6.f, cell.height + 6.f}, hue.withAlpha(ring * ca), 25.f, 3.f);
        const float mx = cell.x + 44.f, my = cell.y + 42.f;
        if (t.done) {
            r.drawCircle({mx, my}, 26.f, medal.withAlpha(ca), 40);
            icon(r, "trophy", mx, my, 26.f, nxui::Color(0.1f, 0.08f, 0.05f, 0.9f * ca));
        } else {
            r.drawRoundedRectOutline({mx - 26.f, my - 26.f, 52.f, 52.f}, medal.withAlpha(0.55f * ca), 26.f, 2.5f);
            icon(r, "trophy", mx, my, 24.f, quiet.withAlpha(0.6f * ca));
        }
        const int worth = t.points > 0 || t.game ? t.points : switchu::achievements::tierPoints(static_cast<switchu::achievements::Tier>(t.tier));
        const std::string pts = "+" + std::to_string(worth);
        const float pw = measured(m_fPill, pts).x, room = cell.width - 96.f - pw - 20.f;
        textMid(r, m_fPill, pts, cell.x + cell.width - 18.f - pw, cell.y + 26.f, (t.done ? medal : quiet).withAlpha(ca));
        textMid(r, m_fPill, fit(m_fPill, t.name, room), cell.x + 84.f, cell.y + 26.f, ink.withAlpha(ca));
        textMid(r, m_fBody, fit(m_fBody, t.about, cell.width - 102.f, 0.85f), cell.x + 84.f, cell.y + 52.f, quiet.withAlpha(ca), 0.85f);
        // Along the bottom: how far along (full once earned), what that is on the right.
        const nxui::Rect bar{cell.x + 84.f, cell.y + 76.f, cell.width - 84.f - 120.f, 8.f};
        r.drawRoundedRect(bar, track.withAlpha(track.a * ca), 4.f);
        if (t.progress > 0.f)
            r.drawRoundedRect({bar.x, bar.y, std::max(8.f, bar.width * t.progress), bar.height}, (t.done ? medal : hue).withAlpha(ca), 4.f);
        const std::string word = fit(m_fBody, t.status, 104.f, 0.85f);
        textMid(r, m_fBody, word, cell.x + cell.width - 18.f - measured(m_fBody, word).x * 0.85f, bar.y + 4.f, quiet.withAlpha(ca), 0.85f);
    }
    r.popClipRect();
    drawHints(r, kTrophyBox.x + kTrophyBox.width - 30.f, kTrophyBox.y + kTrophyBox.height - 28.f + dy,
              {{"L R", "Tabs"}, {"B", "Back"}}, a);
}

// An achievement just earned: its medal card drops in at the top with a shine and a sound, one
// at a time, then goes back up.
void CardsActivity::drawTrophyToast(nxui::Renderer& r) {
    if (m_trophyToasts.empty() || m_locked || m_leaving) return;
    if (m_trophyToastAt < 0.f) {
        m_trophyToastAt = m_time;
        m_audio.play("activation");
    }
    const float age = m_time - m_trophyToastAt;
    if (age > 4.4f) {
        m_trophyToasts.pop_front();
        m_trophyToastAt = -1.f;
        return;
    }
    const TrophyToast& t = m_trophyToasts.front();
    const bool md = m3();
    const float in = m_settings.motion ? easeOutBack(age / 0.5f) : 1.f, out = m_settings.motion ? easeIn((age - 3.9f) / 0.5f) : 0.f;
    const nxui::Rect card{640.f - 270.f, -100.f + 124.f * in - 130.f * out, 540.f, 92.f};
    const nxui::Color gold = tierColour(t.tier);
    r.drawRoundedRect({card.x + 4.f, card.y + 10.f, card.width, card.height}, nxui::Color(0.f, 0.f, 0.f, 0.35f), 46.f);
    if (md) softSurface(r, card, 46.f, m_m3.surfaceHigh, 1.f);
    else {
        frost(r, card, 46.f, nxui::Color(0.08f, 0.09f, 0.13f, 0.94f));
        r.drawRoundedRectOutline(card, gold.withAlpha(0.6f), 46.f, 2.f);
    }
    // The medal, a shine sweeping across it.
    const float mx = card.x + 50.f, my = card.y + card.height * 0.5f;
    r.drawCircle({mx, my}, 30.f, gold, 48);
    icon(r, "trophy", mx, my, 30.f, nxui::Color(0.1f, 0.08f, 0.05f, 0.9f));
    const float sweep = clamp01((age - 0.4f) / 0.7f);
    if (sweep > 0.f && sweep < 1.f) {
        r.pushClipRect({mx - 30.f, my - 30.f, 60.f, 60.f});
        const float x = mx - 60.f + 120.f * easeInOut(sweep);
        const nxui::Color shine(1.f, 1.f, 1.f, 0.55f * std::sin(sweep * 3.14159f));
        r.drawTriangle({x, my - 30.f}, {x + 14.f, my - 30.f}, {x - 16.f, my + 30.f}, shine);
        r.drawTriangle({x + 14.f, my - 30.f}, {x - 2.f, my + 30.f}, {x - 16.f, my + 30.f}, shine);
        r.popClipRect();
    }
    const nxui::Color ink = md ? m_m3.onSurface : kWhite, quiet = md ? m_m3.onSurfaceVar : kMuted;
    const std::string pts = "+" + std::to_string(t.points);
    const float pw = measured(m_fPill, pts).x, room = card.width - 100.f - pw - 40.f;
    textMid(r, m_fBody, "Achievement unlocked", mx + 46.f, my - 22.f, gold, 0.9f);
    textMid(r, m_fLabel, fit(m_fLabel, t.name, room), mx + 46.f, my + 2.f, ink);
    if (!t.game.empty()) textMid(r, m_fBody, fit(m_fBody, t.game, room, 0.85f), mx + 46.f, my + 28.f, quiet, 0.85f);
    textMid(r, m_fPill, pts, card.x + card.width - 30.f - pw, my, gold);
}

// + > Achievements: the game's own, its milestones and how far along each is, then the ones across every game.
void CardsActivity::openAchievements(const Game& g) {
    namespace ach = switchu::achievements;
    const ach::Earned earned = ach::load();
    std::vector<MenuItem> items;
    // Its own first (its pack: docs/achievement-packs.md), then the milestones every game has.
    const switchu::packs::Pack pack = switchu::packs::load(g.id);
    for (const switchu::packs::Achievement& p : pack.list) {
        const bool done = earned.when.count(ach::key(g.id, ("p." + p.id).c_str())) != 0;
        items.push_back(info(p.name, [done]() { return tr(done ? "Earned" : "Locked"); }));
        items.back().detail = p.about;
    }
    const ach::Facts play{g.playSeconds};
    if (ach::milestonesEnabled()) for (const ach::Milestone& m : ach::kPerGame) {
        if (!hasPerfect(m, pack)) continue;
        const bool done = earned.when.count(ach::key(g.id, m.id)) || ach::progress(m, play) >= 1.f;
        items.push_back(info(m.name, [&m, play, done]() { return achievementStatus(m, play, done); }));
        items.back().detail = m.about;
    }
    for (MenuItem& row : overallAchievementRows()) items.push_back(std::move(row));
    if (items.empty()) items.push_back(info("No game-specific achievements are available for this game yet", nullptr));
    openMenu(trf("Achievements: {game}", {g.name}), std::move(items));
}

// The ones across every game, and how far along each is.
std::vector<CardsActivity::MenuItem> CardsActivity::overallAchievementRows() {
    namespace ach = switchu::achievements;
    const ach::Earned earned = ach::load();
    std::uint32_t installed = 0;
    for (const Game& g : m_pages[kGames]) installed += g.path.empty() && g.action.empty() && !g.homebrew ? 1 : 0;
    const ach::Facts all{earned.totalSeconds, earned.gamesPlayed, installed, ach::earnedFromPacks(earned)};
    std::vector<MenuItem> items;
    if (ach::milestonesEnabled()) for (const ach::Milestone& m : ach::kOverall) {
        const bool done = earned.when.count(ach::overallKey(m.id)) || ach::progress(m, all) >= 1.f;
        items.push_back(info(m.name, [&m, all, done]() { return achievementStatus(m, all, done); }));
        items.back().detail = m.about;
    }
    return items;
}

// Achievements > Welcome back: a game started again after 6 months away (said back on HOME).
void CardsActivity::welcomeBack(const Game& g) {
    namespace ach = switchu::achievements;
    if (!ach::milestonesEnabled()) return;
    const long long now = static_cast<long long>(std::time(nullptr));
    if (g.homebrew || !g.lastPlayed || now - static_cast<long long>(g.lastPlayed) < 183LL * 86400) return;
    if (ach::loadSkipped().count(g.id)) return; // (a media app)
    ach::Earned e = ach::load();
    if (e.when.emplace(ach::key(g.id, "back"), now).second) ach::save(e);
}

// The picker's search, or the one before still finishing (closed during a search
// and opened again): after it. Waiting for it here froze the screen for the rest
// of that search (seconds, up to the internet's time-outs).
void CardsActivity::startPickJob(std::function<std::vector<TitleChoice>()> work) {
    if (m_pickJob.valid() && m_pickJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        m_pickNext = std::move(work); // (drawPicker starts it; its pictures aren't this picker's)
        return;
    }
    m_pickNext = nullptr;
    try { // (no thread to be had, low on memory: nothing found, not a crash)
        m_pickJob = std::async(std::launch::async, std::move(work));
    } catch (const std::system_error&) {
        m_pickJob = {};
    }
}

void CardsActivity::openTitlePicker(const Game& g, bool cover, const std::string& query, bool hero) {
    m_pickIconMode = false;
    m_pickCover = cover && !hero;
    m_pickHero = hero;
    m_pickWall = 0;
    m_pickGame = g;
    m_pickQuery = query;
    m_pickChoices.clear();
    m_pickTex.clear();
    m_pickSel = 0;
    const std::string key = m_key;
    startPickJob([g, key, cover, query, hero]() {
        offScreenCore();
        const Game look = forLookup(g);
        std::vector<TitleChoice> choices = hero    ? heroChoices(look, key, 11, query)
                                         : cover   ? coverChoices(look, key, 15, query)
                                                   : titleChoices(look, key, 22, query);
        TitleChoice own; // its own icon first
        own.own = true;
        const std::vector<std::uint8_t> icon = gameIcon(g);
        int w = 0, h = 0, ch = 0;
        if (stbi_uc* px = icon.empty() ? nullptr : decodePicture(icon.data(), static_cast<int>(icon.size()), w, h)) {
            own.rgba.assign(px, px + static_cast<size_t>(w) * h * 4);
            stbi_image_free(px);
            shrink(own.rgba, w, h, 160);
            own.w = w;
            own.h = h;
        }
        choices.insert(choices.begin(), std::move(own));
        if (query.empty()) { // yours next (not in a search)
            std::vector<TitleChoice> mine = myPictures(8);
            choices.insert(choices.begin() + 1, std::make_move_iterator(mine.begin()), std::make_move_iterator(mine.end()));
        }
        const size_t most = hero ? 12 : cover ? 16 : static_cast<size_t>(kPickCols * kPickRows);
        if (choices.size() > most) choices.resize(most);
        threadDone();
        return choices;
    });
    if (!m_pickOpen) {
        m_pickIn = m_settings.motion ? 0.f : 1.f;
        m_audio.play("show_modal");
        m_pickBack = takeBackArm(); // (B: back where it was opened from)
    }
    m_pickOpen = true;
}

// Y in a picker: search SteamGridDB for any name (a game it lists differently, a
// look from another game).
void CardsActivity::searchPicker() {
    if (m_key.empty()) {
        say("Searching needs a SteamGridDB key: Settings > Look.");
        return;
    }
    const std::string initial = m_pickQuery.empty() ? m_pickGame.name : m_pickQuery[0] == '#' ? m_pickLabel : m_pickQuery;
    askText("Search SteamGridDB", "Any part of a game's name", initial, 64, [this](const std::string& text) {
        if (text.empty() || m_searchJob.valid()) return;
        m_searchFor = text;
        const std::string key = m_key;
        m_searchJob = std::async(std::launch::async, [text, key]() {
            offScreenCore();
            auto found = steamGridDbFind(text, key, 12);
            threadDone();
            return found;
        });
        say(trf("Searching SteamGridDB for \"{words}\"...", {text}));
    });
}

// The keyboard: HomeNX's as HOME, else the system's.
void CardsActivity::askText(const std::string& title, const std::string& guide, const std::string& initial, int maxLength,
                            std::function<void(const std::string&)> done) {
    std::function<void()> back = takeBackArm(); // (cancelled: back where it was asked from)
#ifdef SWITCHU_MENU
    enterText(title, guide, initial, maxLength, std::move(done), nullptr, false, std::move(back));
#else
    SwkbdConfig kbd;
    if (R_FAILED(swkbdCreate(&kbd, 0))) return;
    swkbdConfigMakePresetDefault(&kbd);
    swkbdConfigSetHeaderText(&kbd, tr(title).c_str());
    swkbdConfigSetGuideText(&kbd, tr(guide).c_str());
    swkbdConfigSetInitialText(&kbd, initial.c_str());
    swkbdConfigSetStringLenMax(&kbd, static_cast<u32>(maxLength));
    char out[512] = {};
    const Result rc = swkbdShow(&kbd, out, sizeof(out));
    swkbdClose(&kbd);
    if (R_SUCCEEDED(rc)) {
        if (done) done(out);
    } else if (back) {
        back();
    }
#endif
}

void CardsActivity::pickChoice(int index) {
    if (index < 0 || index >= static_cast<int>(m_pickChoices.size()) || m_pickSave.valid()) return;
    if (m_pickWall == 3) { // the Album: that one, full screen
        m_galleryAt = m_galleryPage * kGalleryPage + index;
        m_galleryView = true;
        const nxui::Rect tile = pickTile(index, 0.f, pickKind());
        m_galleryFrom = {tile.x, tile.y, tile.width, tile.width * 9.f / 16.f}; // (its picture's part of the square)
        m_galleryOpenAt = m_time;
        loadGalleryPicture();
        m_audio.play("activation");
        return;
    }
    if (m_pickWall == 4) { // one to shuffle, or not any more
        const std::string& file = m_pickChoices[(size_t)index].file;
        auto& list = m_lockPlaylist;
        const auto at = std::find(list.begin(), list.end(), file);
        if (at != list.end()) {
            list.erase(at);
            m_audio.play("toggle_off");
        } else if (list.size() >= 256) {
            say("Choose up to 256 wallpapers.");
            return;
        } else {
            list.push_back(file);
            m_audio.play("toggle_on");
        }
        saveShuffle();
        return;
    }
    if (m_pickWall) { // a background, or the lock screen's picture
        const TitleChoice& c = m_pickChoices[(size_t)index];
        const std::string path = c.own ? std::string() : c.file;
        const bool lockScreen = m_pickWall == 2;
        m_pickOpen = false;
        m_pickWall = 0;
        chooseWallpaper(path, lockScreen);
        return;
    }
    TitleChoice c = m_pickChoices[(size_t)index];
    c.rgba.clear();
    const Game g = m_pickGame;
    if (m_pickIconMode) { // + > Icon picture (or a category's): kept in config/CardsNX/icons
        const std::string key = m_pickIconKey;
        m_pickSaveId = g.id;
        m_pickSaveIcon = true;
        m_pickSaveIconKey = key;
        m_pickSaveCover = m_pickSaveHero = false;
        m_pickSaveTooBig = false;
        bool* tooBig = &m_pickSaveTooBig;
        m_pickSave = std::async(std::launch::async, [c, key, tooBig]() {
            offScreenCore();
            const bool ok = chooseIconArt(key, c.own ? nullptr : &c, tooBig);
            threadDone();
            return ok;
        });
        m_pickOpen = false;
        m_audio.play("activation");
        return;
    }
    m_pickSaveIcon = false;
    const bool cover = m_pickCover, hero = m_pickHero;
    if (cover && g.homebrew && g.fullCard == c.own) { // an app's cover is drawn as a game's card
        const std::string key = g.path.empty() ? idText(g.id) : g.path;
        auto& list = m_settings.fullCards;
        if (c.own) list.erase(std::remove(list.begin(), list.end(), key), list.end());
        else list.push_back(key);
        m_settings.save();
        applyNames();
    }
    m_pickSaveId = g.id;
    m_pickSaveCover = cover;
    m_pickSaveHero = hero;
    m_pickSaveTooBig = false;
    bool* tooBig = &m_pickSaveTooBig; // (read once the save is done)
    m_pickSave = std::async(std::launch::async, [g, c, cover, hero, tooBig]() {
        offScreenCore();
        const TitleChoice* pick = c.own ? nullptr : &c;
        const bool ok = hero ? chooseHeroArt(g, pick, tooBig) : cover ? chooseCoverArt(g, pick, tooBig) : chooseTitleArt(g, pick);
        threadDone();
        return ok;
    });
    m_pickOpen = false;
    m_audio.play("activation");
    if (!cover && !hero && !m_settings.titlePics) say("Saved. It shows when Settings > Look > Title pictures is on.");
}

void CardsActivity::updatePicker() {
    auto& in = app().input();
    using B = nxui::Button;
    if (m_galleryAsk) { // "Delete this?"
        if (in.isDown(B::A)) {
            m_galleryAsk = false;
            deleteGalleryShot();
        } else if (in.isDown(B::B) || in.isDown(B::Minus)) {
            m_galleryAsk = false;
            m_audio.play("hide_modal");
        }
        return;
    }
    if (m_galleryStale && !m_pickJob.valid()) { // one was deleted: its page again
        m_galleryStale = false;
        const int page = m_galleryPage;
        m_galleryPage = -1;
        showGalleryPage(page);
    }
    if (m_galleryView) { // one full screen: left / right, use it, or delete it
        const int n = m_galleryAll ? static_cast<int>(m_galleryAll->size()) : 0;
        if (m_video) { // a video playing: A pauses, left / right skip 10 s, B stops (and its end)
            if (in.isDown(B::A)) m_video->togglePause();
            if (in.isDown(B::DLeft) || in.isDown(B::LStickL)) m_video->skip(-10.f);
            if (in.isDown(B::DRight) || in.isDown(B::LStickR)) m_video->skip(10.f);
            if (in.isDown(B::B) || m_video->ended()) {
                const bool failed = m_video->failed();
                stopVideo();
                m_audio.play("hide_modal");
                if (failed) say("That video didn't play.");
            }
            return;
        }
        if (n > 0 && in.isDown(B::A) && (*m_galleryAll)[(size_t)m_galleryAt].video) {
            startVideo();
            return;
        }
        int at = m_galleryAt;
        if (in.isDown(B::DLeft) || in.isDown(B::LStickL) || in.isDown(B::L)) at -= 1;
        if (in.isDown(B::DRight) || in.isDown(B::LStickR) || in.isDown(B::R)) at += 1;
        at = std::clamp(at, 0, std::max(0, n - 1));
        if (at != m_galleryAt) {
            m_galleryAt = at;
            loadGalleryPicture();
            m_audio.play("navigation");
        }
        if (n > 0 && in.isDown(B::Minus)) {
            m_galleryAsk = true;
            m_audio.play("show_modal");
        } else if (n > 0 && (in.isDown(B::Y) || in.isDown(B::X)) && !(*m_galleryAll)[(size_t)m_galleryAt].video) {
            const std::string path = albumPictureFile((*m_galleryAll)[(size_t)m_galleryAt]);
            if (path.empty()) {
                say("That picture couldn't be copied.");
                return;
            }
            const bool lockScreen = in.isDown(B::X);
            closeGalleryView();
            m_pickOpen = false;
            m_pickWall = 0;
            chooseWallpaper(path, lockScreen);
            if (!lockScreen) say("That's the background now.");
        } else if (in.isDown(B::B) || in.isDown(B::A)) {
            closeGalleryView();
            m_audio.play("hide_modal");
        }
        return;
    }
    if (in.isDown(B::B) || in.isDown(B::Plus)) {
        m_pickOpen = false;
        m_audio.play("hide_modal");
        auto back = std::exchange(m_pickBack, nullptr); // B: back where it was opened from (+: closed)
        if (back && in.isDown(B::B)) back();
        return;
    }
    if (in.isDown(B::Y) && !m_pickJob.valid() && !m_pickWall) {
        searchPicker();
        return;
    }
    if (in.isDown(B::X) && m_pickWall == 2 && !m_pickJob.valid()) { // several, to shuffle
        openGallery(4);
        m_audio.play("activation");
        return;
    }
    if (in.isDown(B::Y) && m_pickWall == 4 && !m_pickJob.valid() && m_galleryAll) { // all of them, or none
        auto& list = m_lockPlaylist;
        const bool none = list.size() >= std::min<size_t>(256, m_galleryAll->size());
        list.clear();
        if (!none)
            for (const AlbumShot& shot : *m_galleryAll) {
                if (list.size() >= 256) break;
                list.push_back(shot.path);
            }
        saveShuffle();
        m_audio.play(none ? "toggle_off" : "toggle_on");
        return;
    }
    if (in.isDown(B::Minus) && m_pickWall == 3 && !m_pickJob.valid() && m_pickSel < static_cast<int>(m_pickChoices.size())) {
        m_galleryAt = m_galleryPage * kGalleryPage + m_pickSel;
        m_galleryAsk = true;
        m_audio.play("show_modal");
        return;
    }
    if (in.isDown(B::X) && m_pickWall == 1 && m_pickChoices.size() > 1) { // Shuffle
        pickChoice(1 + static_cast<int>(armGetSystemTick() % (m_pickChoices.size() - 1))); // (not "none")
        return;
    }
    const int n = static_cast<int>(m_pickChoices.size());
    if (n == 0) return;
    int s = m_pickSel;
    const int cols = pickCols(pickKind());
    if (m_pickWall) { // the grids' pages (L / R, or past the first or last row)
        const bool down = in.isDown(B::DDown) || in.isDown(B::LStickD), up = in.isDown(B::DUp) || in.isDown(B::LStickU);
        if (in.isDown(B::R) || in.isDown(B::ZR) || (down && s + cols >= n)) {
            if (showGalleryPage(m_galleryPage + 1) && down) m_pickSel = s % cols; // the top row
            return;
        }
        if (in.isDown(B::L) || in.isDown(B::ZL) || (up && s - cols < 0)) {
            if (showGalleryPage(m_galleryPage - 1) && up) m_pickSel = s % cols + kGalleryPage - cols; // the bottom row
            return;
        }
    }
    if (in.isDown(B::DLeft) || in.isDown(B::LStickL)) s -= 1;
    if (in.isDown(B::DRight) || in.isDown(B::LStickR)) s += 1;
    if (in.isDown(B::DUp) || in.isDown(B::LStickU)) s -= cols;
    if (in.isDown(B::DDown) || in.isDown(B::LStickD)) s += cols;
    s = std::clamp(s, 0, n - 1);
    if (s != m_pickSel) {
        m_pickSel = s;
        m_audio.play("navigation");
    }
    if (in.isDown(B::A)) pickChoice(m_pickSel);
}

bool CardsActivity::pickerTouch() {
    auto& in = app().input();
    if (!in.touchUp()) return in.isTouching();
    if (m_galleryAsk) return true;
    if (m_galleryView) { // a tap: back to the grid
        closeGalleryView();
        m_audio.play("hide_modal");
        return true;
    }
    const float x = in.touchX(), y = in.touchY();
    for (int i = 0; i < static_cast<int>(m_pickChoices.size()); ++i)
        if (pickTile(i, 0.f, pickKind()).contains(x, y)) {
            m_pickSel = i;
            pickChoice(i);
            return true;
        }
    if (!kPickCard.contains(x, y)) {
        m_pickOpen = false;
        m_audio.play("hide_modal");
    }
    return true;
}

// Back from one picture: it shrinks into its square in the grid as the black fades.
void CardsActivity::drawGalleryZoom(nxui::Renderer& r) {
    const float t = (m_time - m_galleryCloseAt) / 0.3f;
    if (m_galleryView || !m_pickOpen || t >= 1.f || !m_settings.motion) return;
    const nxui::Texture* tex = m_galleryTex && m_galleryTex->valid() ? m_galleryTex.get() : nullptr;
    if (!tex) return;
    nxui::Rect to = m_galleryFrom;
    const int local = m_galleryAt - m_galleryPage * kGalleryPage; // (where the one shown last is)
    if (local >= 0 && local < static_cast<int>(m_pickChoices.size())) {
        const nxui::Rect tile = pickTile(local, 0.f, pickKind());
        to = {tile.x, tile.y, tile.width, tile.width * 9.f / 16.f};
    }
    const float e = easeOut(t);
    const float tw = static_cast<float>(tex->width()), th = static_cast<float>(tex->height());
    const float s = std::min(1280.f / tw, 720.f / th);
    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, 1.f - e));
    r.drawTexture(tex, lerpRect({(1280.f - tw * s) * 0.5f, (720.f - th * s) * 0.5f, tw * s, th * s}, to, e), kWhite);
}

void CardsActivity::drawPicker(nxui::Renderer& r) {
    if (!m_pickOpen) return;
    // The pictures arrived: shown from now on (their pixels aren't needed after).
    if (m_pickJob.valid() && m_pickJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready && m_pickNext) {
        m_pickJob = {}; // the last picker's, dropped unread (an error it ended with isn't this one's)
        startPickJob(std::move(m_pickNext));
    }
    if (m_pickJob.valid() && m_pickJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        // (A search that ended with an error, out of memory say, shows nothing
        // found: its exception reaching the screen's thread closed HOME.)
        try {
            m_pickChoices = m_pickJob.get();
        } catch (...) {
            m_pickChoices.clear();
        }
        m_pickTex.clear();
        for (TitleChoice& c : m_pickChoices) {
            auto tex = std::make_unique<nxui::Texture>();
            if (c.rgba.empty() || !tex->loadFromPixels(app().gpu(), app().renderer(), c.rgba.data(), c.w, c.h)) tex.reset();
            m_pickTex.push_back(std::move(tex));
            c.rgba.clear();
            c.rgba.shrink_to_fit();
        }
        // The first found (its own icon is first); in the grids with pages, where it was.
        m_pickSel = m_pickWall ? std::clamp(m_pickSel, 0, std::max(0, static_cast<int>(m_pickChoices.size()) - 1))
                               : m_pickChoices.size() > 1 ? 1 : 0;
    }
    if (m_galleryJob.valid() && m_galleryJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        Pixels px = m_galleryJob.get();
        auto tex = std::make_unique<nxui::Texture>();
        if (!px.rgba.empty() && tex->loadFromPixels(app().gpu(), app().renderer(), px.rgba.data(), px.w, px.h)) {
            m_galleryTex = std::move(tex);
            m_galleryTexAt = m_time;
        } else {
            m_galleryTex.reset();
        }
    }
    if (m_galleryView) { // one, the whole screen: it grows out of its square in the grid
        const float open = m_settings.motion ? easeOut((m_time - m_galleryOpenAt) / 0.35f) : 1.f;
        r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, open));
        auto placed = [&](const nxui::Texture* t) {
            const float tw = static_cast<float>(t->width()), th = static_cast<float>(t->height());
            const float s = std::min(1280.f / tw, 720.f / th);
            return lerpRect(m_galleryFrom, {(1280.f - tw * s) * 0.5f, (720.f - th * s) * 0.5f, tw * s, th * s}, open);
        };
        const nxui::Texture* full = m_galleryTex && m_galleryTex->valid() ? m_galleryTex.get() : nullptr;
        const float fullIn = full ? (m_settings.motion ? easeOut((m_time - m_galleryTexAt) / 0.25f) : 1.f) : 0.f;
        const int local = m_galleryAt - m_galleryPage * kGalleryPage; // (its small one, from the grid, until then)
        const nxui::Texture* small = local >= 0 && local < static_cast<int>(m_pickTex.size()) && m_pickTex[(size_t)local]
                                         && m_pickTex[(size_t)local]->valid() ? m_pickTex[(size_t)local].get() : nullptr;
        if (small && fullIn < 1.f) r.drawTexture(small, placed(small), kWhite);
        if (full) r.drawTexture(full, placed(full), kWhite.withAlpha(fullIn));
        if (m_video) { // a video playing: its newest frame over its picture (into the next of three textures)
            int vw = 0, vh = 0;
            if (m_video->takeFrame(m_videoPx, vw, vh) && vw > 0 && vh > 0) {
                m_videoTexAt = (m_videoTexAt + 1) % 3;
                auto& tex = m_videoTex[m_videoTexAt];
                bool ok = false;
                if (tex && tex->valid() && tex->width() == vw && tex->height() == vh) {
                    ok = app().gpu().uploadTexture(tex->image(), m_videoPx.data(), static_cast<uint32_t>(m_videoPx.size()),
                                                   static_cast<uint32_t>(vw), static_cast<uint32_t>(vh));
                } else {
                    tex = std::make_unique<nxui::Texture>();
                    ok = tex->loadFromPixels(app().gpu(), app().renderer(), m_videoPx.data(), vw, vh);
                }
                if (!ok) tex.reset();
            }
            const nxui::Texture* vt = m_videoTexAt >= 0 && m_videoTex[m_videoTexAt] && m_videoTex[m_videoTexAt]->valid()
                                          ? m_videoTex[m_videoTexAt].get() : nullptr;
            if (vt) r.drawTexture(vt, placed(vt), kWhite);
        }
        r.drawGradientRect({0.f, 620.f, 1280.f, 100.f}, nxui::Color(0.f, 0.f, 0.f, 0.f), nxui::Color(0.f, 0.f, 0.f, 0.7f * open));
        const int n = m_galleryAll ? static_cast<int>(m_galleryAll->size()) : 0;
        const std::string where = trf("{n} of {total}", {std::to_string(m_galleryAt + 1), std::to_string(n)});
        const bool video = n > 0 && (*m_galleryAll)[(size_t)std::clamp(m_galleryAt, 0, n - 1)].video;
        const std::string hint = video ? (m_video ? "A Pause    < > 10 s    B Stop" : "A Play    Left / Right more    - Delete    B Back")
                                       : "Left / Right more    Y Background    X Lock screen    - Delete    B Back";
        if (video && m_video) { // playing: how far, as a bar and the time
            const float dur = std::max(0.1f, m_video->duration()), at = std::clamp(m_video->position(), 0.f, dur);
            const nxui::Rect bar{40.f, 646.f, 1200.f, 6.f};
            r.drawRoundedRect(bar, nxui::Color(1.f, 1.f, 1.f, 0.25f), 3.f);
            r.drawRoundedRect({bar.x, bar.y, std::max(6.f, bar.width * at / dur), bar.height}, accent(), 3.f);
            auto clockText = [](float s) {
                char b[16];
                std::snprintf(b, sizeof(b), "%d:%02d", static_cast<int>(s) / 60, static_cast<int>(s) % 60);
                return std::string(b);
            };
            const std::string t = clockText(at) + " / " + clockText(dur);
            textMid(r, m_fBody, t, 1240.f - measured(m_fBody, t).x, 624.f, kWhite);
            if (m_video->paused()) {
                r.drawRoundedRect({640.f - 44.f, 360.f - 44.f, 88.f, 88.f}, nxui::Color(0.f, 0.f, 0.f, 0.55f), 44.f);
                icon(r, "pause", 640.f, 360.f, 40.f, kWhite);
            }
        } else if (video) { // its picture, and A to play it
            r.drawRoundedRect({640.f - 44.f, 360.f - 44.f, 88.f, 88.f}, nxui::Color(0.f, 0.f, 0.f, 0.55f), 44.f);
            icon(r, "play", 640.f, 360.f, 44.f, kWhite);
        }
        textMid(r, m_fBody, where, 40.f, 684.f, kMuted.withAlpha(kMuted.a * open));
        textMid(r, m_fBody, hint, 1240.f - measured(m_fBody, hint).x, 684.f, kWhite.withAlpha(0.9f * open));
        return;
    }
    const float a = easeOut(m_pickIn);
    const float ring = 0.8f + 0.2f * std::sin(m_decoTime * 5.f);
    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, 0.5f * a));
    const nxui::Rect card = scaled(kPickCard, 0.95f + 0.05f * easeOutBack(m_pickIn));
    frost(r, card, 34.f, nxui::Color(0.08f, 0.09f, 0.13f, 0.88f * a));
    r.drawRoundedRectOutline(card, nxui::Color(1.f, 1.f, 1.f, 0.16f * a), 34.f, 1.5f);
    const float dy = card.y - kPickCard.y;
    icon(r, "tag", kPickCard.x + 46.f, kPickCard.y + 46.f + dy, 26.f, kWhite.withAlpha(a));
    const std::string title = m_pickWall == 4 ? "Pictures to shuffle" : m_pickWall == 3 ? "Album" : m_pickWall == 2 ? "Lock screen picture" : m_pickWall == 1 ? "Background"
                            : m_pickHero     ? "Background picture"
                            : m_pickCover    ? "Card picture" : m_pickIconMode ? "Icon picture" : "Title picture";
    textMid(r, m_fTitle, title, kPickCard.x + 72.f, kPickCard.y + 46.f + dy, kWhite.withAlpha(a));
    const float nameX = kPickCard.x + 92.f + measured(m_fTitle, title).x;
    const std::string hint = m_pickWall == 4 ? "A Select    Y All    L R More    B Done"
                           : m_pickWall == 3 ? "A View    - Delete    L R More    B Back"
                           : m_pickWall == 2 ? "A Use it    X Choose several    L R More    B Back"
                           : m_pickWall      ? "A Use it    X Shuffle    L R More    B Back"
                                             : "A Use it    Y Search    B Back";
    const float hintW = measured(m_fBody, hint).x;
    const int shots = m_galleryAll ? static_cast<int>(m_galleryAll->size()) : 0;
    const std::string page = std::to_string(m_galleryPage + 1), pages = std::to_string(std::max(1, (shots + kGalleryPage - 1) / kGalleryPage));
    const std::string what = m_pickWall == 4 ? trf("{n} selected, page {p} of {pages}", {std::to_string(m_lockPlaylist.size()), page, pages})
                           : m_pickWall == 3 ? trf("{count} pictures and videos, page {n} of {pages}", {std::to_string(shots), page, pages})
                           : m_pickWall ? trf("config/CardsNX/backgrounds and your screenshots, page {n} of {pages}", {page, pages})
                           : m_pickQuery.empty() ? m_pickGame.name
                           : m_pickQuery[0] == '#' ? m_pickLabel : trf("Results for \"{words}\"", {m_pickQuery});
    textMid(r, m_fBody, fit(m_fBody, what, kPickCard.x + kPickCard.width - 60.f - hintW - nameX), nameX,
            kPickCard.y + 48.f + dy, kMuted.withAlpha(a));
    textMid(r, m_fBody, hint, kPickCard.x + kPickCard.width - 36.f - hintW, kPickCard.y + 48.f + dy, kMuted.withAlpha(0.8f * a));
    if (m_pickJob.valid()) {
        const std::string looking = m_pickWall ? "Opening your pictures..." : "Looking on SteamGridDB...";
        textMid(r, m_fLabel, looking, 640.f - measured(m_fLabel, looking).x * 0.5f, kPickCard.y + 320.f + dy, kMuted.withAlpha(a));
        return;
    }
    for (int i = 0; i < static_cast<int>(m_pickChoices.size()); ++i) {
        const TitleChoice& c = m_pickChoices[(size_t)i];
        const float ta = a * easeOut((m_pickIn - 0.02f * static_cast<float>(i)) / 0.7f);
        nxui::Rect tile = pickTile(i, dy, pickKind());
        const bool chosen = i == m_pickSel;
        const bool ticked = m_pickWall == 4 && std::find(m_lockPlaylist.begin(), m_lockPlaylist.end(), c.file) != m_lockPlaylist.end();
        if (ticked) r.drawRoundedRect({tile.x - 4.f, tile.y - 4.f, tile.width + 8.f, tile.height + 8.f}, accent(0.8f * ta), 21.f);
        if (chosen) tile = scaled(tile, 1.04f);
        r.drawRoundedRect(tile, nxui::Color(1.f, 1.f, 1.f, (chosen ? 0.15f : 0.06f) * ta), 18.f);
        r.drawRoundedRectOutline(tile, chosen ? accent(ring * ta) : nxui::Color(1.f, 1.f, 1.f, 0.10f * ta), 18.f,
                                 chosen ? 2.5f : 1.f);
        // The picture at its own shape, above its label (if it has one).
        const char* label = c.own ? (m_pickWall == 2 ? "Frosted HOME" : m_pickWall == 1 ? "Each game's art"
                                     : m_pickCover || m_pickHero ? "Automatic" : "Its own icon")
                          : c.before ? (m_pickWall ? "In use" : "The one before")
                          : !c.label.empty() ? c.label.c_str() : nullptr;
        const nxui::Rect box{tile.x + 10.f, tile.y + 8.f, tile.width - 20.f, tile.height - (label ? 34.f : 16.f)};
        if (const nxui::Texture* t = (size_t)i < m_pickTex.size() ? m_pickTex[(size_t)i].get() : nullptr) {
            const float s = std::min(box.width / static_cast<float>(t->width()), box.height / static_cast<float>(t->height()));
            const float w = static_cast<float>(t->width()) * s, h = static_cast<float>(t->height()) * s;
            const nxui::Rect pic{box.x + (box.width - w) * 0.5f, box.y + (box.height - h) * 0.5f, w, h};
            if (m_pickWall || (m_pickHero && !c.own)) drawCover(r, t, box, 10.f, kWhite.withAlpha(ta)); // fills its tile
            else if (c.own) r.drawTextureRounded(t, pic, 12.f, kWhite.withAlpha(ta));
            else r.drawTexture(t, pic, kWhite.withAlpha(ta));
        } else if (c.own && m_pickWall) {
            icon(r, m_pickWall == 2 ? "moon" : "home", box.x + box.width * 0.5f, box.y + box.height * 0.5f, 44.f,
                 kWhite.withAlpha(0.8f * ta));
        }
        if (c.video) { // marked as a video
            r.drawRoundedRect({box.x + box.width * 0.5f - 24.f, box.y + box.height * 0.5f - 24.f, 48.f, 48.f},
                              nxui::Color(0.f, 0.f, 0.f, 0.55f * ta), 24.f);
            icon(r, "play", box.x + box.width * 0.5f, box.y + box.height * 0.5f, 24.f, kWhite.withAlpha(ta));
        }
        if (ticked) { // chosen for the shuffle
            r.drawRoundedRect({tile.x + tile.width - 44.f, tile.y + 10.f, 34.f, 34.f}, accent(ta), 17.f);
            icon(r, "shuffle", tile.x + tile.width - 27.f, tile.y + 27.f, 20.f, onAccent(ta));
        }
        if (label)
            textMid(r, m_fBody, label, tile.x + (tile.width - measured(m_fBody, label).x * 0.8f) * 0.5f,
                    tile.y + tile.height - 15.f, kMuted.withAlpha(ta), 0.8f);
    }
    if (m_pickChoices.size() <= (m_pickWall >= 3 ? 0u : 1u)) {
        const std::string none = m_pickWall == 3 ? "No pictures or videos yet: press the Capture button."
                                 : m_pickWall ? "Put pictures in sdmc:/config/CardsNX/backgrounds, or take a screenshot."
                                 : m_key.empty() ? "Pictures to choose come from SteamGridDB: add a key in Settings > Look."
                                 : m_pickQuery.empty() ? "SteamGridDB has no pictures for this game. Y to search another name."
                                                       : "Nothing found. Y to search again.";
        textMid(r, m_fBody, none, 640.f - measured(m_fBody, none).x * 0.5f, kPickCard.y + 330.f + dy, kMuted.withAlpha(a));
    }
}

void CardsActivity::updateOptions() {
    auto& in = app().input();
    using B = nxui::Button;
    const int n = static_cast<int>(m_optItems.size());
    const bool up = in.isDown(B::DUp) || in.isDown(B::LStickU), down = in.isDown(B::DDown) || in.isDown(B::LStickD);
    const bool left = in.isDown(B::DLeft) || in.isDown(B::LStickL), right = in.isDown(B::DRight) || in.isDown(B::LStickR);
    const bool wide = m_optLevel == plus::Level::Top; // (a group has no Play row)
    const int first = wide ? 1 : 0;
    int s = m_optSel; // Play on top, then the grid two to a row
    if (wide && s == 0) {
        if (down && n > 1) s = 1;
    } else {
        const int k = s - first;
        if (left && k % 2 == 1) s -= 1;
        else if (right && k % 2 == 0 && s + 1 < n) s += 1;
        else if (up) s = k >= 2 ? s - 2 : wide ? 0 : s;
        else if (down && s + 2 < n) s += 2;
        else if (down && k % 2 == 1 && s + 1 < n) s += 1; // the last row has one: down to it
    }
    if (s != m_optSel) {
        m_optSel = s;
        m_audio.play("navigation");
    }
    if (in.isDown(B::B) && !wide) { // back to the top, on the group that was open
        showOptionLevel(plus::Level::Top);
        m_audio.play("navigation");
        return;
    }
    if (in.isDown(B::B) || in.isDown(B::Plus) || in.isDown(B::X)) {
        closeOptions();
        m_audio.play("hide_modal");
        return;
    }
    if (in.isDown(B::A) && m_optSel >= 0 && m_optSel < n) {
        const MenuItem& item = m_optItems[(size_t)m_optSel];
        auto run = item.run;
        const bool stay = item.stay;
        if (!stay) armBackToOptions(); // (what it opens: B comes back here)
        if (!stay) closeOptions(); // (a group opens in the sheet)
        m_audio.play("activation");
        if (run) run();
        takeBackArm();
    }
}

bool CardsActivity::optionsTouch() {
    auto& in = app().input();
    if (!in.touchUp()) return in.isTouching();
    const float x = in.touchX(), y = in.touchY();
    const bool wide = m_optLevel == plus::Level::Top;
    for (size_t i = 0; i < m_optItems.size(); ++i)
        if (optionRow(m_optItems.size(), i, 0.f, wide).contains(x, y)) {
            m_optSel = static_cast<int>(i);
            auto run = m_optItems[i].run;
            const bool stay = m_optItems[i].stay;
            if (!stay) armBackToOptions();
            if (!stay) closeOptions(); // (a group opens in the sheet)
            if (run) run();
            takeBackArm();
            return true;
        }
    if (!wide && optionBackRect(measured(m_fBody, tr("B Back")).x, 0.f).contains(x, y)) { // "B Back": to the top
        showOptionLevel(plus::Level::Top);
        m_audio.play("navigation");
        return true;
    }
    if (!kOptCard.contains(x, y)) {
        closeOptions();
        m_audio.play("hide_modal");
    }
    return true;
}

void CardsActivity::drawOptions(nxui::Renderer& r) {
    if (!m_optOpen && m_optOut <= 0.f) return;
    const float a = m_optOpen ? easeOut(m_optIn) : easeOut(m_optOut); // (closing: it fades, input gone)
    const float ring = 0.8f + 0.2f * std::sin(m_decoTime * 5.f);
    if (m_optOpen || !m_menuKeepDim) // (closing into a list it opened: the list's backdrop is the one dim layer)
        r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, 0.5f * a));
    const nxui::Rect card = scaled(kOptCard, 0.95f + 0.05f * easeOutBack(m_optIn));
    frost(r, card, 34.f, nxui::Color(0.08f, 0.09f, 0.13f, 0.86f * a));
    r.drawRoundedRectOutline(card, nxui::Color(1.f, 1.f, 1.f, 0.16f * a), 34.f, 1.5f);
    r.drawGradientRect({card.x + 2.f, card.y + 2.f, card.width - 4.f, 90.f}, nxui::Color(1.f, 1.f, 1.f, 0.05f * a),
                       nxui::Color(1.f, 1.f, 1.f, 0.f));
    const float dy = card.y - kOptCard.y;
    const Game& g = m_optGame;

    // Its art, as on its card (an app: its icon on glass).
    const nxui::Rect art{kOptCard.x + 32.f, kOptCard.y + 50.f + dy, 260.f, 368.f};
    r.drawRoundedRect({art.x - 3.f, art.y + 8.f, art.width + 6.f, art.height + 6.f}, nxui::Color(0.f, 0.f, 0.f, 0.3f * a), 27.f);
    auto it = m_art.find(g.id);
    const nxui::Texture* tex = it != m_art.end() && it->second.card && it->second.card->valid() ? it->second.card.get() : nullptr;
    if (glassCard(g)) {
        frost(r, art, 24.f, glassTint(1.3f * a));
        r.drawRoundedRectOutline(art, nxui::Color(1.f, 1.f, 1.f, 0.18f * a), 24.f, 1.5f);
        if (tex) {
            const float side = 170.f;
            const nxui::Rect ic{art.x + (art.width - side) * 0.5f, art.y + (art.height - side) * 0.42f, side, side};
            if (!g.action.empty()) r.drawTexture(tex, ic, kWhite.withAlpha(a));
            else {
                const nxui::Rect face = faceRect(tex, ic, art.width - 32.f);
                r.drawTextureRounded(tex, face, face.height < side ? 18.f : 36.f, kWhite.withAlpha(a));
            }
        }
    } else if (tex) {
        drawCover(r, tex, art, 24.f, kWhite.withAlpha(a), it->second.kind == ArtKind::Box ? 0.125f : 0.f, 0.f);
    } else {
        r.drawRoundedRect(art, nxui::Color(0.28f, 0.31f, 0.40f, 0.9f * a), 24.f);
    }

    // Its name and a line about it.
    const float tx = art.x + art.width + 36.f, maxW = kOptCard.x + kOptCard.width - 36.f - tx;
    const float ts = fitScale(m_fTitle, g.name, maxW, 0.75f);
    r.drawText(fit(m_fTitle, g.name, maxW, ts), {tx, kOptCard.y + 50.f + dy}, &m_fTitle, kWhite.withAlpha(a), ts);
    std::string about;
    if (m_optLevel != plus::Level::Top) // in a group: its name
        about = m_optLevel == plus::Level::MoveTo     ? tr("Move to")
              : m_optLevel == plus::Level::Appearance ? tr("Appearance")
              : m_optLevel == plus::Level::Info       ? tr("Info") : tr("More");
    else if (!g.action.empty()) about = g.author;
    else if (g.homebrew && !g.path.empty()) about = g.author.empty() ? tr("Homebrew") : trf("Homebrew by {author}", {g.author});
    else about = trf("{time} played", {playTime(g.playSeconds)}) + "    " + lastPlayed(g.lastPlayed);
    if (m_optLevel == plus::Level::Top && !g.version.empty())
        about += "    " + (versionName(g.version).empty() ? g.version : versionName(g.version));
    r.drawText(fit(m_fBody, about, maxW), {tx, kOptCard.y + 94.f + dy}, &m_fBody, kMuted.withAlpha(a));

    const std::string back = "B Back";
    const nxui::Rect backAt = optionBackRect(measured(m_fBody, tr(back)).x, dy);
    textMid(r, m_fBody, back, backAt.x + kOptBackPad, backAt.y + backAt.height * 0.5f, kMuted.withAlpha(0.7f * a));
    // The buttons: an icon on a disc, its name; the first one (Play) white.
    const bool wide = m_optLevel == plus::Level::Top;
    const float optT = std::min(m_optIn, m_optLevelIn);
    for (size_t i = 0; i < m_optItems.size(); ++i) {
        const MenuItem& item = m_optItems[i];
        const float ta = a * easeOut(cards::motion::stagger(optT, static_cast<int>(i), static_cast<int>(m_optItems.size())));
        nxui::Rect row = optionRow(m_optItems.size(), i, dy, wide);
        row.x += 16.f * (1.f - ta);
        const bool chosen = static_cast<int>(i) == m_optSel, primary = wide && i == 0;
        if (!item.glyph) { // Cancel: just the word
            const std::string w = item.label;
            textMid(r, m_fPill, w, row.x + (row.width - measured(m_fPill, w).x) * 0.5f, row.y + row.height * 0.5f,
                    (chosen ? kWhite : kMuted).withAlpha(ta));
            if (chosen) r.drawRoundedRectOutline(row, accent(ring * ta), row.height * 0.5f, 2.f);
            continue;
        }
        r.drawRoundedRect(row, primary ? kWhite.withAlpha((chosen ? 1.f : 0.88f) * ta)
                                       : nxui::Color(1.f, 1.f, 1.f, (chosen ? 0.16f : 0.07f) * ta), row.height * 0.5f);
        if (chosen) r.drawRoundedRectOutline({row.x - 3.f, row.y - 3.f, row.width + 6.f, row.height + 6.f}, accent(ring * ta),
                                             row.height * 0.5f + 3.f, 2.5f);
        const float cy = row.y + row.height * 0.5f, d = row.height - 12.f;
        const nxui::Color disc = primary ? nxui::Color(0.f, 0.f, 0.f, 0.85f * ta)
                               : item.danger ? kRed.withAlpha(0.9f * ta) : accent(0.35f * ta);
        r.drawCircle({row.x + 10.f + d * 0.5f, cy}, d * 0.5f, disc, 32);
        icon(r, item.glyph, row.x + 10.f + d * 0.5f, cy, d * 0.55f, kWhite.withAlpha(ta));
        const nxui::Color ink = primary ? nxui::Color(0.f, 0.f, 0.f, ta) : item.danger ? nxui::Color(1.f, 0.5f, 0.47f, ta)
                                                                                      : kWhite.withAlpha(ta);
        const float room = row.width - 34.f - d - (item.value ? row.width * 0.3f : 0.f);
        const float ls = fitScale(m_fPill, item.label, room, 0.82f);
        textMid(r, m_fPill, fit(m_fPill, item.label, room, ls), row.x + 22.f + d, cy, ink, ls);
        if (item.value) {
            const std::string v = fit(m_fBody, item.value(), row.width * 0.45f);
            textMid(r, m_fBody, v, row.x + row.width - 18.f - measured(m_fBody, v).x, cy,
                    primary ? nxui::Color(0.f, 0.f, 0.f, 0.6f * ta) : kMuted.withAlpha(ta));
        }
    }
}

void CardsActivity::startMove() {
    const Game* selected = current();
    const std::uint64_t id = selected ? selected->id : 0;
    clearGameCardPresentation();
    if (!current() || current()->id != id) {
        refreshGameCardPresentation();
        return;
    }
    // (the presentation is off while moving: the games moved onto a custom
    // page are set aside, so they don't come back for the move)
    m_moveSetAside.clear();
    if (m_page < kPageCount) {
        const auto moved = movedToCustomPages();
        if (!moved.empty() && !moved.count(id)) {
            auto& list = m_pages[m_page];
            m_moveSetAside = list;
            list.erase(std::remove_if(list.begin(), list.end(), [&](const Game& g) { return moved.count(g.id) > 0; }),
                       list.end());
            const int was = sel();
            sel() = gameCardSelection(list, id, sel());
            m_scroll += static_cast<float>(sel() - was); // (the row doesn't jump)
            if (list.size() == m_moveSetAside.size()) m_moveSetAside.clear(); // (none were here)
        }
    }
    auto putBack = [this, id]() {
        if (m_moveSetAside.empty()) return;
        m_pages[m_page] = std::move(m_moveSetAside);
        m_moveSetAside.clear();
        const int was = sel();
        sel() = gameCardSelection(m_pages[m_page], id, sel());
        m_scroll += static_cast<float>(sel() - was);
    };
    if (games().size() < 2) {
        putBack();
        refreshGameCardPresentation();
        say("There's nothing to move it past.");
        return;
    }
    m_moving = true;
    m_moveBefore = games();
    m_moveBeforeSel = sel();
    m_moveId = games()[(size_t)sel()].id;
    m_moveTime = 0.f;
    m_moveTouch = false;
    m_moveEdgeDir = 0;
    m_moveEdgeHold = 0.f;
    m_zone = Zone::Cards;
    m_pillShown.clear(); // ("Move: " and its name)
    m_audio.play("activation");
}

void CardsActivity::finishMove(bool keep) {
    if (!m_moving) return;
    m_moving = false;
    m_moveTouch = false;
    m_pillShown.clear();
    if (!keep) { // all back where it was, gliding there
        arrange(std::move(m_moveBefore));
        m_moveBefore.clear();
        sel() = m_moveBeforeSel;
        if (!m_moveSetAside.empty()) { // (the list as it was, the set-aside ones too)
            m_pages[m_page] = std::move(m_moveSetAside);
            m_moveSetAside.clear();
            const int was = sel();
            sel() = gameCardSelection(m_pages[m_page], m_moveId, sel());
            m_scroll += static_cast<float>(sel() - was);
        }
        if (gridOn()) gridSlideTo(sel() / m_gridPer);
        m_bgId = m_bgPrevId = m_moveId;
        m_audio.play("hide_modal");
        refreshGameCardPresentation();
        return;
    }
    m_moveBefore.clear();
    if (!m_moveSetAside.empty()) { // the set-aside ones after the rest (where they come back)
        auto& list = m_pages[m_page];
        for (Game& g : m_moveSetAside)
            if (std::none_of(list.begin(), list.end(), [&](const Game& x) { return x.id == g.id; }))
                list.push_back(std::move(g));
        m_moveSetAside.clear();
        sel() = gameCardSelection(list, m_moveId, sel()); // (appended after: the index is the same)
    }
    saveOrder(m_page);
    if (m_page == kGames) m_settings.sort = 3; // the order shown is yours now
    m_settings.save();
    m_audio.play("toggle_on");
    refreshGameCardPresentation();
}

void CardsActivity::openGameCardDisplay() {
    std::vector<MenuItem> items;
    for (int mode = 0; mode < 4; ++mode) {
        MenuItem item = action(kGameCardDisplayNames[mode], [this, mode]() {
            LibraryEdit edit(*this);
            m_settings.gameCardDisplay = mode;
            m_settings.save();
        });
        item.value = [this, mode]() { return m_settings.gameCardDisplay == mode ? tr("Selected") : std::string{}; };
        items.push_back(std::move(item));
    }
    openMenu("Game card inserted", std::move(items));
    m_menuSel = std::clamp(m_settings.gameCardDisplay, 0, 3);
}

void CardsActivity::openGameCardIcons() {
    std::vector<MenuItem> items;
    for (int mode = 0; mode < 3; ++mode) {
        MenuItem item = action(kGameCardIconNames[mode], [this, mode]() {
            m_settings.gameCardIcons = mode;
            m_settings.save();
        });
        item.value = [this, mode]() { return m_settings.gameCardIcons == mode ? tr("Selected") : std::string{}; };
        items.push_back(std::move(item));
    }
    openMenu("Game card icons", std::move(items));
    m_menuSel = std::clamp(m_settings.gameCardIcons, 0, 2);
}

nxui::Vec2 CardsActivity::slotPos(int index) const {
    if (gridOn()) {
        const nxui::Rect r = gridTileRect(index);
        return {r.x, r.y};
    }
    const float rel = static_cast<float>(index) - m_scroll;
    if (wheelOn()) {
        const layout::WheelSlot w = wheelAt(rel);
        return {w.x, w.y};
    }
    return {kCardFirstX + rel * kCardPitch, 0.f};
}

// The page in a new order: every card that changes place glides from where it
// is drawn now (part way along an earlier glide, too) to its new place, the
// farther the longer (SwitchU's ghost: 0.2 s, up to 2.2x for a long way).
void CardsActivity::arrange(std::vector<Game> next) {
    auto& page = games();
    std::unordered_map<std::uint64_t, nxui::Vec2> was;
    for (size_t i = 0; i < page.size(); ++i) {
        nxui::Vec2 p = slotPos(static_cast<int>(i));
        auto g = m_glides.find(page[i].id);
        if (g != m_glides.end()) {
            const float left = 1.f - suOutCubic(g->second.t / g->second.dur);
            p.x += g->second.dx * left;
            p.y += g->second.dy * left;
        }
        was[page[i].id] = p;
    }
    page = std::move(next);
    for (size_t i = 0; i < page.size(); ++i) {
        auto w = was.find(page[i].id);
        if (w == was.end()) continue;
        const nxui::Vec2 now = slotPos(static_cast<int>(i));
        const float dx = w->second.x - now.x, dy = w->second.y - now.y;
        if (std::abs(dx) < 0.5f && std::abs(dy) < 0.5f) {
            m_glides.erase(page[i].id);
            continue;
        }
        const float dist = std::sqrt(dx * dx + dy * dy);
        m_glides[page[i].id] = {dx, dy, 0.f, 0.2f * (1.f + std::clamp(dist / 320.f, 0.f, 2.4f) * 0.5f)};
    }
}

// The held card to this place: the grid swaps it with the one there (as
// SwitchU's grid drops it), the row puts it in between (as its single row).
void CardsActivity::moveTo(int index) {
    if (!m_moving) return;
    const int n = static_cast<int>(m_moveBefore.size());
    if (n != static_cast<int>(games().size())) { // (the lists changed under it)
        finishMove(false);
        return;
    }
    index = std::clamp(index, 0, n - 1);
    std::vector<Game> next = m_moveBefore;
    const int from = m_moveBeforeSel;
    if (gridOn()) {
        std::swap(next[(size_t)from], next[(size_t)index]);
    } else {
        Game held = std::move(next[(size_t)from]);
        next.erase(next.begin() + from);
        next.insert(next.begin() + index, std::move(held));
    }
    arrange(std::move(next));
    sel() = index;
    m_bgId = m_bgPrevId = m_moveId; // (its background stays)
}

void CardsActivity::updateMove(float dt) {
    for (auto it = m_glides.begin(); it != m_glides.end();) {
        it->second.t += dt;
        if (it->second.t >= it->second.dur) it = m_glides.erase(it);
        else ++it;
    }
    // The jiggle comes and goes over 0.18 s (outCubic, close enough as an ease).
    const float want = m_moving ? 1.f : 0.f;
    if (m_moveJiggle != want) {
        m_moveJiggle += (want > m_moveJiggle ? 1.f : -1.f) * dt / 0.18f;
        m_moveJiggle = clamp01(m_moveJiggle);
    }
    if (m_moving || m_moveJiggle > 0.f) m_moveTime += dt;
    if (!m_moving) return;
    // The cursor moved (D-pad, L / R, a page turned): the held card goes there.
    const auto& page = games();
    if (sel() >= 0 && sel() < static_cast<int>(page.size()) && page[(size_t)sel()].id != m_moveId) moveTo(sel());
}

std::vector<CardsActivity::MenuItem> CardsActivity::powerItems() {
    std::vector<MenuItem> items;
#ifdef SWITCHU_MENU
    items.push_back(action("Sleep", [this]() { m_launcher.enterSleep(); }));
    items.push_back(action("Restart", [this]() { leave(-1, 0.4f, [this]() { m_launcher.reboot(); }); }));
    items.push_back(action("Shut down", [this]() { leave(-1, 0.4f, [this]() { m_launcher.shutdown(); }); }));
    items.push_back(action("Reboot to Hekate", [this]() {
        // Atmosphere sends hbl's reboots to its payload (not HOME's): CardsNX
        // (the .nro) does it, asked by a file, before it shows anything.
        std::error_code ec;
        const char* cards = "sdmc:/switch/CardsNX/CardsNX.nro";
        if (std::filesystem::exists(cards, ec) && AppletLauncher::canRebootToPayload()
            && !AppletLauncher::hekatePayload().empty()) {
            std::ofstream("sdmc:/config/CardsNX/cardsnx_reboot_hekate") << "1";
            leave(-1, 0.4f, [this, cards]() {
                if (!m_launcher.launchNro(cards, hostTitleId(), launchUid())) {
                    std::remove("sdmc:/config/CardsNX/cardsnx_reboot_hekate");
                    comeBack();
                    say("Hekate didn't start.");
                }
            });
            return;
        }
        if (!AppletLauncher::canRebootToPayload()) { // newer models: the power chip's clock, then a restart
            leave(-1, 0.45f, [this]() {
                if (!m_launcher.rebootToHekate()) {
                    comeBack();
                    say("The power chip didn't take the request for Hekate's menu.");
                }
            });
            return;
        }
        if (!m_launcher.rebootToHekate())
            say(AppletLauncher::hekatePayload().empty() ? "Hekate isn't on the SD card (bootloader/update.bin)."
                                                        : "Atmosphere didn't take the Hekate payload.");
    }));
#else
    auto doPower = [this](Power p) {
        return [this, p]() {
            m_settings.save();
            m_audio.fadeOut(200);
            std::string error;
            if (!power(p, error)) say(error);
            else if (p != Power::Sleep) app().requestExit();
        };
    };
    items.push_back(action("Sleep", doPower(Power::Sleep)));
    items.push_back(action("Restart", doPower(Power::Restart)));
    items.push_back(action("Shut down", doPower(Power::Shutdown)));
    items.push_back(action("Reboot to Hekate", doPower(Power::Hekate)));
#endif
    return items;
}

// ---------------------------------------------------------------- the three dots

namespace {
constexpr float kDotsX = 96.f, kDotsY = 92.f, kDotsW = 470.f, kDotsPad = 18.f;
constexpr float kDotsPagesH = 52.f, kDotsTileW = 102.f, kDotsTileH = 104.f, kDotsGap = 10.f;
constexpr int kDotsCols = 4;
nxui::Rect dotsPanel(size_t tiles) {
    const int rows = static_cast<int>((tiles + kDotsCols - 1) / kDotsCols);
    return {kDotsX, kDotsY, kDotsW, kDotsPad + 30.f + kDotsPagesH + 14.f + rows * (kDotsTileH + kDotsGap) - kDotsGap + kDotsPad};
}
nxui::Rect dotsPage(const nxui::Rect& p, int pos) {
    const float w = (p.width - kDotsPad * 2.f - 8.f * 3.f) / 4.f;
    return {p.x + kDotsPad + (w + 8.f) * static_cast<float>(pos), p.y + kDotsPad + 30.f, w, kDotsPagesH};
}
nxui::Rect dotsTile(const nxui::Rect& p, int i) {
    const float x0 = p.x + (p.width - (kDotsTileW * kDotsCols + kDotsGap * (kDotsCols - 1))) * 0.5f;
    return {x0 + (kDotsTileW + kDotsGap) * static_cast<float>(i % kDotsCols),
            p.y + kDotsPad + 30.f + kDotsPagesH + 14.f + (kDotsTileH + kDotsGap) * static_cast<float>(i / kDotsCols), kDotsTileW,
            kDotsTileH};
}
} // namespace

void CardsActivity::openDots() {
    m_dotsTiles.clear();
#ifdef SWITCHU_MENU
    m_dotsTiles.push_back({"News", "news", nxui::Color(0.95f, 0.25f, 0.25f, 1.f), [this]() { openNews(); }});
#endif
    m_dotsTiles.push_back({"Discord", "discord", nxui::Color(0.35f, 0.40f, 0.95f, 1.f), [this]() { openDiscord(); }});
    m_dotsTiles.push_back({"Users", "friends", nxui::Color(1.f, 0.6f, 0.2f, 1.f), [this]() { openUsers(); }});
    m_dotsTiles.push_back({"Pages", "copy", nxui::Color(0.36f, 0.68f, 1.f, 1.f), [this]() { openPagePicker(); }});
    m_dotsTiles.push_back({"Search", "search", nxui::Color(0.3f, 0.75f, 0.85f, 1.f), [this]() { searchGames(); }});
    m_dotsTiles.push_back({"Surprise me", "shuffle", nxui::Color(1.f, 0.55f, 0.35f, 1.f), [this]() { surpriseMe(); }});
    m_dotsTiles.push_back({"Music", "music", nxui::Color(0.95f, 0.35f, 0.6f, 1.f), [this]() { openMusic(); }});
    m_dotsTiles.push_back({"Quick", "sun", nxui::Color(1.f, 0.78f, 0.25f, 1.f), [this]() { openQuick(); }});
    m_dotsTiles.push_back({"Updates", "sort", nxui::Color(0.25f, 0.8f, 0.5f, 1.f), [this]() { openHomebrewUpdates(); }});
    m_dotsTiles.push_back({"Achievements", "trophy", nxui::Color(1.f, 0.78f, 0.27f, 1.f), [this]() { openTrophies(); }});
    m_dotsTiles.push_back({"Search", "search", nxui::Color(0.45f, 0.7f, 1.f, 1.f), [this]() { openSearch(); }});
    m_dotsTiles.push_back({"Settings", "gear", nxui::Color(0.55f, 0.6f, 0.68f, 1.f), [this]() { openSettings(); }});
    m_dotsTiles.push_back({"Power", "power", nxui::Color(1.f, 0.36f, 0.36f, 1.f), [this]() { openPower(); }});
#ifndef SWITCHU_MENU
    m_dotsTiles.push_back({"Close", "home", nxui::Color(0.5f, 0.55f, 0.62f, 1.f), [this]() {
        m_settings.save();
        app().requestExit();
    }});
#endif
    m_dotsOpen = true;
    m_dotsRow = 1;
    m_dotsCol = 0;
    m_dotsIn = m_settings.motion ? 0.f : 1.f;
    m_audio.play("show_modal");
}

void CardsActivity::updateDots() {
    auto& in = app().input();
    using B = nxui::Button;
    const int tiles = static_cast<int>(m_dotsTiles.size());
    const int rows = 1 + (tiles + kDotsCols - 1) / kDotsCols; // the pages, then the tiles
    auto colsIn = [&](int row) { return row == 0 ? std::min(4, pageCount()) : std::min(kDotsCols, tiles - (row - 1) * kDotsCols); };
    const bool up = in.isDown(B::DUp) || in.isDown(B::LStickU), down = in.isDown(B::DDown) || in.isDown(B::LStickD);
    const bool left = in.isDown(B::DLeft) || in.isDown(B::LStickL), right = in.isDown(B::DRight) || in.isDown(B::LStickR);
    if (in.isDown(B::B) || in.isDown(B::Plus)) {
        m_dotsOpen = false;
        m_audio.play("hide_modal");
        return;
    }
    if (up && m_dotsRow > 0) { --m_dotsRow; m_audio.play("navigation"); }
    if (down && m_dotsRow < rows - 1) { ++m_dotsRow; m_audio.play("navigation"); }
    m_dotsCol = std::clamp(m_dotsCol, 0, colsIn(m_dotsRow) - 1);
    if (left && m_dotsCol > 0) { --m_dotsCol; m_audio.play("navigation"); }
    if (right && m_dotsCol < colsIn(m_dotsRow) - 1) { ++m_dotsCol; m_audio.play("navigation"); }
    if (!in.isDown(B::A)) return;
    m_dotsOpen = false;
    if (m_dotsRow == 0) {
        goToPage(m_settings.pageOrder[(size_t)m_dotsCol]);
        return;
    }
    const int i = (m_dotsRow - 1) * kDotsCols + m_dotsCol;
    if (i >= 0 && i < tiles && m_dotsTiles[(size_t)i].run) {
        auto run = m_dotsTiles[(size_t)i].run;
        m_audio.play("activation");
        run();
    }
}

bool CardsActivity::dotsTouch() {
    auto& in = app().input();
    if (!in.touchUp()) return in.isTouching();
    const float x = in.touchX(), y = in.touchY();
    const nxui::Rect p = dotsPanel(m_dotsTiles.size());
    m_dotsOpen = false;
    if (!p.contains(x, y)) {
        m_audio.play("hide_modal");
        return true;
    }
    for (int pos = 0; pos < std::min(4, pageCount()); ++pos)
        if (dotsPage(p, pos).contains(x, y)) {
            goToPage(m_settings.pageOrder[(size_t)pos]);
            return true;
        }
    for (size_t i = 0; i < m_dotsTiles.size(); ++i)
        if (dotsTile(p, static_cast<int>(i)).contains(x, y) && m_dotsTiles[i].run) {
            auto run = m_dotsTiles[i].run;
            m_audio.play("activation");
            run();
            return true;
        }
    m_dotsOpen = true; // between the tiles: it stays open
    return true;
}

void CardsActivity::drawDots(nxui::Renderer& r) {
    if (!m_dotsOpen) return;
    const float a = easeOut(m_dotsIn);
    const float ring = 0.8f + 0.2f * std::sin(m_decoTime * 5.f);
    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, 0.32f * a));
    const nxui::Rect full = dotsPanel(m_dotsTiles.size());
    // It drops from the dots button: grows from its top-left corner.
    const float s = 0.92f + 0.08f * easeOutBack(m_dotsIn);
    const nxui::Rect p{full.x, full.y - 10.f * (1.f - a), full.width * s, full.height * s};
    frost(r, p, 28.f, nxui::Color(0.08f, 0.09f, 0.13f, 0.86f * a));
    r.drawRoundedRectOutline(p, nxui::Color(1.f, 1.f, 1.f, 0.16f * a), 28.f, 1.5f);
    r.drawGradientRect({p.x + 2.f, p.y + 2.f, p.width - 4.f, 70.f}, nxui::Color(1.f, 1.f, 1.f, 0.05f * a),
                       nxui::Color(1.f, 1.f, 1.f, 0.f));
    if (!m3()) r.drawTriangle({kMenuX - 10.f, kDotsY + 1.f}, {kMenuX + 10.f, kDotsY + 1.f}, {kMenuX, kDotsY - 9.f},
                   nxui::Color(0.08f, 0.09f, 0.13f, 0.86f * a)); // pointing at the button
    if (s < 0.999f) r.pushClipRect(p);
    textMid(r, m_fPill, "Pages", full.x + kDotsPad + 4.f, full.y + kDotsPad + 12.f - 10.f * (1.f - a), kMuted.withAlpha(a), 0.9f);
    // The pages, in your order: the one you're on filled.
    for (int pos = 0; pos < std::min(4, pageCount()); ++pos) {
        nxui::Rect b = dotsPage(full, pos);
        b.y -= 10.f * (1.f - a);
        const int page = m_settings.pageOrder[(size_t)pos];
        const bool here = page == m_page, focused = m_dotsRow == 0 && m_dotsCol == pos;
        r.drawRoundedRect(b, here ? kWhite.withAlpha(0.92f * a) : nxui::Color(1.f, 1.f, 1.f, 0.08f * a), b.height * 0.5f);
        if (focused) r.drawRoundedRectOutline({b.x - 4.f, b.y - 4.f, b.width + 8.f, b.height + 8.f}, accent(ring * a),
                                              b.height * 0.5f + 4.f, 2.5f);
        const std::string n = pageName(page);
        const float ns = fitScale(m_fPill, n, b.width - 14.f, 0.75f);
        const std::string label = fit(m_fPill, n, b.width - 14.f, ns);
        textMid(r, m_fPill, label, b.x + (b.width - measured(m_fPill, label).x * ns) * 0.5f, b.y + b.height * 0.5f,
                here ? nxui::Color(0.f, 0.f, 0.f, a) : kWhite.withAlpha(a), ns);
    }
    // The tiles: an icon on a disc of its colour, its name below; they drop in one by one.
    for (size_t i = 0; i < m_dotsTiles.size(); ++i) {
        const DotsTile& t = m_dotsTiles[i];
        const float ta = a * easeOut((m_dotsIn - 0.04f * static_cast<float>(i)) / 0.7f);
        nxui::Rect b = dotsTile(full, static_cast<int>(i));
        b.y -= 14.f * (1.f - ta);
        const bool focused = m_dotsRow == 1 + static_cast<int>(i) / kDotsCols && m_dotsCol == static_cast<int>(i) % kDotsCols;
        if (focused) b = scaled(b, 1.05f);
        r.drawRoundedRect(b, nxui::Color(1.f, 1.f, 1.f, (focused ? 0.14f : 0.06f) * ta), 20.f);
        r.drawRoundedRectOutline(b, focused ? accent(ring * ta) : nxui::Color(1.f, 1.f, 1.f, 0.10f * ta), 20.f, focused ? 2.5f : 1.f);
        const nxui::Vec2 c{b.x + b.width * 0.5f, b.y + 40.f};
        r.drawCircle(c, 25.f, t.tone.withAlpha(0.9f * ta), 36);
        icon(r, t.glyph, c.x, c.y, 26.f, kWhite.withAlpha(ta));
        const std::string n = t.name;
        textMid(r, m_fBody, n, b.x + (b.width - measured(m_fBody, n).x * 0.9f) * 0.5f, b.y + 84.f, kWhite.withAlpha(ta), 0.9f);
    }
    if (s < 0.999f) r.popClipRect();
}

void CardsActivity::openPower() {
    if (m_storageJob.valid()) { say("Wait for the software transfer to finish."); return; }
    m_powerItems = powerItems();
    m_powerSel = 0;
    m_powerOpen = true;
    m_powerIn = m_settings.motion ? 0.f : 1.f;
    for (float& l : m_powerLift) l = 0.f;
    m_audio.play("show_modal");
}

namespace {
const nxui::Rect kPowerCard{208.f, 200.f, 864.f, 320.f};
constexpr float kPowerTileW = 192.f, kPowerTileH = 212.f, kPowerTileGap = 16.f;
nxui::Rect powerTile(int i) {
    const float x0 = kPowerCard.x + (kPowerCard.width - (kPowerTileW * 4.f + kPowerTileGap * 3.f)) * 0.5f;
    return {x0 + (kPowerTileW + kPowerTileGap) * static_cast<float>(i), kPowerCard.y + 82.f, kPowerTileW, kPowerTileH};
}
struct PowerLook {
    const char* name;
    const char* about;
    const char* glyph;
    nxui::Color tone;
};
const PowerLook kPowerLooks[4] = {
    {"Sleep", "Pick up later", "moon", nxui::Color(0.38f, 0.56f, 1.f, 1.f)},
    {"Restart", "Off and on again", "restart", nxui::Color(0.25f, 0.82f, 0.68f, 1.f)},
    {"Power Off", "Turn the console off", "power", nxui::Color(1.f, 0.36f, 0.36f, 1.f)},
    {"Hekate", "Hekate's menu", "hekate", nxui::Color(0.70f, 0.50f, 1.f, 1.f)},
};
} // namespace

void CardsActivity::updatePower() {
    auto& in = app().input();
    using B = nxui::Button;
    const int n = std::min<int>(4, static_cast<int>(m_powerItems.size()));
    const bool left = in.isDown(B::DLeft) || in.isDown(B::LStickL), right = in.isDown(B::DRight) || in.isDown(B::LStickR);
    if (left && m_powerSel > 0) { --m_powerSel; m_audio.play("navigation"); }
    if (right && m_powerSel < n - 1) { ++m_powerSel; m_audio.play("navigation"); }
    if (in.isDown(B::B) || in.isDown(B::Plus)) {
        m_powerOpen = false;
        m_audio.play("hide_modal");
        return;
    }
    if (in.isDown(B::A) && m_powerSel < n) {
        auto run = m_powerItems[(size_t)m_powerSel].run;
        m_powerOpen = false;
        m_audio.play("activation");
        if (run) run();
    }
}

bool CardsActivity::powerTouch() {
    auto& in = app().input();
    if (!in.touchUp()) return in.isTouching();
    const float x = in.touchX(), y = in.touchY();
    for (int i = 0; i < std::min<int>(4, static_cast<int>(m_powerItems.size())); ++i)
        if (powerTile(i).contains(x, y)) {
            m_powerSel = i;
            auto run = m_powerItems[(size_t)i].run;
            m_powerOpen = false;
            m_audio.play("activation");
            if (run) run();
            return true;
        }
    if (!kPowerCard.contains(x, y)) {
        m_powerOpen = false;
        m_audio.play("hide_modal");
    }
    return true;
}

void CardsActivity::drawPower(nxui::Renderer& r) {
    if (!m_powerOpen) return;
    if (m3()) return drawPowerM3(r);
    const float a = easeOut(m_powerIn);
    const float ring = 0.8f + 0.2f * std::sin(m_decoTime * 5.f);
    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, 0.5f * a));
    const nxui::Rect card = scaled(kPowerCard, 0.94f + 0.06f * easeOutBack(m_powerIn));
    frost(r, card, 34.f, nxui::Color(0.08f, 0.09f, 0.13f, 0.86f * a));
    r.drawRoundedRectOutline(card, nxui::Color(1.f, 1.f, 1.f, 0.16f * a), 34.f, 1.5f);
    r.drawGradientRect({card.x + 2.f, card.y + 2.f, card.width - 4.f, 90.f}, nxui::Color(1.f, 1.f, 1.f, 0.06f * a),
                       nxui::Color(1.f, 1.f, 1.f, 0.f));
    const float dy = card.y - kPowerCard.y;
    icon(r, "power", kPowerCard.x + 46.f, kPowerCard.y + 44.f + dy, 30.f, kWhite.withAlpha(a));
    textMid(r, m_fTitle, "Power", kPowerCard.x + 72.f, kPowerCard.y + 44.f + dy, kWhite.withAlpha(a));
    const std::string hint = "A Choose    B Back";
    textMid(r, m_fBody, hint, kPowerCard.x + kPowerCard.width - 36.f - measured(m_fBody, hint).x, kPowerCard.y + 44.f + dy,
            kMuted.withAlpha(0.8f * a));
    const int n = std::min<int>(4, static_cast<int>(m_powerItems.size()));
    for (int i = 0; i < n; ++i) {
        // The chosen one rises a little and glows in its colour.
        float& lift = m_powerLift[i];
        const float want = i == m_powerSel ? 1.f : 0.f;
        lift += (want - lift) * (m_settings.motion ? 0.25f : 1.f);
        const PowerLook& look = kPowerLooks[i];
        nxui::Rect tile = scaled(powerTile(i), 1.f + 0.05f * lift);
        tile.y += dy - 8.f * lift + 30.f * (1.f - easeOut((m_powerIn - 0.06f * i) / 0.8f)); // they rise in, one by one
        const float ta = a * easeOut((m_powerIn - 0.06f * i) / 0.8f);
        r.drawRoundedRect({tile.x - 2.f, tile.y + 8.f + 6.f * lift, tile.width + 4.f, tile.height + 4.f},
                          nxui::Color(0.f, 0.f, 0.f, (0.18f + 0.12f * lift) * ta), 28.f);
        frost(r, tile, 26.f, nxui::Color(0.12f, 0.14f, 0.19f, (0.6f + 0.15f * lift) * ta));
        r.drawGradientRect({tile.x + 2.f, tile.y + 2.f, tile.width - 4.f, tile.height * 0.55f},
                           look.tone.withAlpha(0.20f * lift * ta), look.tone.withAlpha(0.f));
        r.drawRoundedRectOutline(tile, lift > 0.5f ? accent(ring * ta) : nxui::Color(1.f, 1.f, 1.f, 0.12f * ta), 26.f,
                                 lift > 0.5f ? 3.f : 1.2f);
        // Its icon on a disc of its colour.
        const nxui::Vec2 c{tile.x + tile.width * 0.5f, tile.y + 78.f};
        r.drawCircle(c, 44.f + 4.f * lift, look.tone.withAlpha((0.22f + 0.15f * lift) * ta), 40);
        r.drawCircle(c, 34.f, look.tone.withAlpha(0.9f * ta), 40);
        icon(r, look.glyph, c.x, c.y, 34.f, kWhite.withAlpha(ta));
        const std::string name = look.name;
        textMid(r, m_fLabel, name, tile.x + (tile.width - measured(m_fLabel, name).x) * 0.5f, tile.y + 150.f, kWhite.withAlpha(ta));
        const std::string about = fit(m_fBody, look.about, tile.width - 20.f, 0.85f);
        textMid(r, m_fBody, about, tile.x + (tile.width - measured(m_fBody, about).x * 0.85f) * 0.5f, tile.y + 180.f,
                kMuted.withAlpha(0.85f * ta), 0.85f);
    }
}

// R: Quick Settings, as HomeNX's (the status, the music player, volumes and
// brightness, Airplane mode and Wi-Fi, power) in CardsNX's glass.
void CardsActivity::openQuick() {
    readFactsLater();
    m_quickRefreshIn = 3.f;
    m_quickPower = powerItems();
    m_quickRow = kQPlayer;
    m_quickCol = 1; // play / pause
    m_quickPlaylist = false;
    m_quickOpen = true;
    m_quickIn = m_settings.motion ? 0.f : 1.f;
    m_audio.play("show_modal");
}

void CardsActivity::quickActivate(int row, int col) {
    takeFacts(true); // (the switches flip what the console has, not what was shown)
    if (row == kQPlayer && spotifyOn()) { // previous, play / pause, next, repeat, shuffle; the list: the Music screen
        static constexpr Spotify::Cmd kCmds[5] = {Spotify::Cmd::Previous, Spotify::Cmd::PlayPause, Spotify::Cmd::Next,
                                                  Spotify::Cmd::Repeat, Spotify::Cmd::Shuffle};
        if (col >= 5) {
            m_quickOpen = false;
            openMusic();
            return;
        }
        spotifyDo(kCmds[std::max(0, col)]);
        m_audio.play("activation");
        return;
    }
    if (row == kQPlayer && switubeOn()) { // previous, play / pause, next, repeat, shuffle; the list: the Music screen
        static constexpr Switube::Cmd kCmds[5] = {Switube::Cmd::Previous, Switube::Cmd::PlayPause, Switube::Cmd::Next,
                                                  Switube::Cmd::Repeat, Switube::Cmd::Shuffle};
        if (col >= 5) {
            m_quickOpen = false;
            openSwitubeBrowse(false, true);
            return;
        }
        switubeDo(kCmds[std::max(0, col)]);
        m_audio.play("activation");
        return;
    }
    if (row == kQPlayer) {
        switch (col) {
            case 0: m_audio.skip(-1); m_settings.music = true; break;
            case 1:
                if (!m_settings.music) {
                    m_settings.music = true;
                    m_audio.setMusic(true, m_settings.musicVolume);
                } else {
                    m_audio.togglePause();
                }
                break;
            case 2: m_audio.skip(1); m_settings.music = true; break;
            case 3:
                m_settings.repeat = !m_settings.repeat;
                m_audio.setRepeat(m_settings.repeat);
                break;
            case 4:
                m_settings.shuffle = !m_settings.shuffle;
                m_audio.setShuffle(m_settings.shuffle);
                break;
            default:
                m_quickPlaylist = true;
                m_quickListIn = m_settings.motion ? 0.f : 1.f;
                m_quickListSel = std::max(0L, m_audio.playing());
                break;
        }
        m_settings.save();
        m_audio.play("activation");
    } else if (row == kQAirplane) {
        if (setAirplaneMode(!m_quick.airplane)) m_quick.airplane = !m_quick.airplane;
        else say("Airplane mode didn't change.");
        m_audio.play(m_quick.airplane ? "toggle_on" : "toggle_off");
    } else if (row == kQWifi) {
        const bool on = !(m_quick.wifi && !m_quick.airplane);
        if (setWifi(on)) {
            m_quick.wifi = on;
            if (on) m_quick.airplane = false;
        } else {
            say("Wi-Fi didn't change.");
        }
        m_audio.play(on ? "toggle_on" : "toggle_off");
    } else if (row == kQBluetooth) {
        flipBluetooth();
    } else if (row == kQPower && col >= 0 && col < static_cast<int>(m_quickPower.size())) {
        auto run = m_quickPower[(size_t)col].run;
        m_quickOpen = false;
        if (run) run();
    }
}

void CardsActivity::quickChange(int row, int delta) {
    takeFacts(true);
    if (row == kQMusic) {
        if (switubeOn() || spotifyOn()) { // (the service's own volume)
            const int volume = std::clamp(std::max(0, m_sp.volume) + delta * 10, 0, 100);
            m_sp.volume = volume;
            if (spotifyOn()) spotifyDo(Spotify::Cmd::Volume, volume);
            else switubeDo(Switube::Cmd::Volume, volume);
            m_audio.play("navigation");
            return;
        }
        m_settings.musicVolume = std::clamp(m_settings.musicVolume + delta * 10, 0, 100);
        m_audio.setMusic(homeMusic(), m_settings.musicVolume);
    } else if (row == kQSounds) {
        m_settings.soundVolume = std::clamp(m_settings.soundVolume + delta * 10, 0, 100);
        m_audio.setSounds(m_settings.sounds, m_settings.soundVolume);
    } else if (row == kQBrightness && m_quick.brightness >= 0.f) {
        m_quick.brightness = std::clamp(m_quick.brightness + static_cast<float>(delta) * 0.1f, 0.05f, 1.f);
        setBrightness(m_quick.brightness);
    } else {
        return;
    }
    m_settings.save();
    m_audio.play("navigation");
}

void CardsActivity::updateQuick() {
    auto& in = app().input();
    using B = nxui::Button;
    const bool up = in.isDown(B::DUp) || in.isDown(B::LStickU), down = in.isDown(B::DDown) || in.isDown(B::LStickD);
    const bool left = in.isDown(B::DLeft) || in.isDown(B::LStickL), right = in.isDown(B::DRight) || in.isDown(B::LStickR);
    if ((m_quickRefreshIn -= 1.f / 60.f) <= 0.f) { // the battery and the chip's temperature
        m_quickRefreshIn = 3.f;
        u32 charge = 0;
        if (R_SUCCEEDED(psmGetBatteryChargePercentage(&charge))) m_quick.battery = static_cast<int>(charge);
        PsmChargerType charger = PsmChargerType_Unconnected;
        if (R_SUCCEEDED(psmGetChargerType(&charger))) m_quick.charging = charger != PsmChargerType_Unconnected;
    }
    if (m_quickPlaylist) { // the playlist: choose a song
        const int n = static_cast<int>(m_audio.titles().size());
        if (up && m_quickListSel > 0) { --m_quickListSel; m_audio.play("navigation"); }
        if (down && m_quickListSel < n - 1) { ++m_quickListSel; m_audio.play("navigation"); }
        if (in.isDown(B::A) && n > 0) {
            m_settings.music = true;
            m_settings.save();
            m_audio.playTrack(static_cast<size_t>(m_quickListSel));
            m_audio.play("activation");
        }
        if (in.isDown(B::B) || left) {
            m_quickPlaylist = false;
            m_audio.play("hide_modal");
        }
        return;
    }
    if (in.isDown(B::B) || in.isDown(B::R) || in.isDown(B::Minus) || in.isDown(B::Plus)) {
        m_quickOpen = false;
        m_audio.play("hide_modal");
        return;
    }
    if (up && m_quickRow > 0) { --m_quickRow; m_audio.play("navigation"); }
    if (down && m_quickRow < kQRows - 1) { ++m_quickRow; m_audio.play("navigation"); }
    const int cols = m_quickRow == kQPlayer ? kQPlayerButtons : m_quickRow == kQPower ? kQPowerButtons : 1;
    m_quickCol = std::clamp(m_quickCol, 0, cols - 1);
    if (left || right) {
        if (cols > 1) {
            const int next = std::clamp(m_quickCol + (left ? -1 : 1), 0, cols - 1);
            if (next != m_quickCol) m_audio.play("navigation");
            m_quickCol = next;
        } else {
            quickChange(m_quickRow, left ? -1 : 1);
        }
    }
    if (in.isDown(B::A)) quickActivate(m_quickRow, m_quickCol);
}

// Touch: a button, a switch, a slider (where the finger is), a song; beside it closes.
bool CardsActivity::quickTouch() {
    auto& in = app().input();
    if (!in.touchUp()) return in.isTouching();
    const float x = in.touchX(), y = in.touchY();
    const nxui::Rect p = quickPanel(0.f);
    if (m_quickPlaylist) {
        const nxui::Rect list = quickPlaylist(p, m_audio.titles().size());
        if (list.contains(x, y)) {
            const int row = static_cast<int>((y - list.y - 56.f) / 46.f);
            if (y >= list.y + 56.f && row >= 0 && row < static_cast<int>(m_audio.titles().size())) {
                m_quickListSel = row;
                m_settings.music = true;
                m_settings.save();
                m_audio.playTrack(static_cast<size_t>(row));
            }
            return true;
        }
        m_quickPlaylist = false;
        if (!p.contains(x, y)) return true;
    }
    if (!p.contains(x, y)) {
        m_quickOpen = false;
        m_audio.play("hide_modal");
        return true;
    }
    for (int i = 0; i < kQPlayerButtons; ++i) {
        const nxui::Vec2 c = quickPlayerButton(p, i);
        if ((x - c.x) * (x - c.x) + (y - c.y) * (y - c.y) <= 28.f * 28.f) {
            m_quickRow = kQPlayer;
            m_quickCol = i;
            quickActivate(kQPlayer, i);
            return true;
        }
    }
    for (int i = 0; i < 3; ++i) {
        const nxui::Rect row{p.x + kQuickPad, p.y + kQSliderY[i], quickInnerW(), kQSliderH};
        if (!row.contains(x, y)) continue;
        m_quickRow = kQMusic + i;
        const float barX = row.x + 52.f, barW = row.width - 72.f;
        const int want = static_cast<int>(std::lround(clamp01((x - barX) / barW) * 10.f)) * 10;
        const int now = i == 0 ? (switubeOn() || spotifyOn() ? std::max(0, m_sp.volume) : m_settings.musicVolume) : i == 1 ? m_settings.soundVolume
                                                                 : static_cast<int>(std::lround(m_quick.brightness * 100.f));
        if (want != now) quickChange(kQMusic + i, (want - now) / 10);
        return true;
    }
    for (int i = 0; i < 3; ++i)
        if (nxui::Rect{p.x + kQuickPad, p.y + kQToggleY[i], quickInnerW(), kQToggleH}.contains(x, y)) {
            m_quickRow = kQAirplane + i;
            quickActivate(kQAirplane + i, 0);
            return true;
        }
    for (int i = 0; i < kQPowerButtons; ++i)
        if (quickPowerButton(p, i).contains(x, y)) {
            m_quickRow = kQPower;
            m_quickCol = i;
            quickActivate(kQPower, i);
            return true;
        }
    return true;
}

void CardsActivity::openMusic() {
    m_musicOpen = true;
    m_musicIn = m_settings.motion ? 0.f : 1.f;
    m_musicZone = 0;
    m_musicCol = 2; // play / pause
    m_musicRow = switubeOn() ? std::max(0, m_sp.queueIndex) : std::max(0L, m_audio.playing());
#ifdef SWITCHU_MENU
    if (spotifyOn()) { // the list: your library (once it's up; asked again each time, it's quick)
        m_musicRow = 0;
        if (m_switify.nowPlaying().controllable() && m_switify.browsePage().depth == 0)
            m_switify.browse(switchu::switify::IpcCommand::BrowseLibrary);
    }
#endif
    m_audio.play("show_modal");
}

namespace {
const nxui::Rect kMusicCard{110.f, 46.f, 1060.f, 628.f};
constexpr float kMusicInfoX = 470.f, kMusicInfoW = 340.f, kMusicListX = 852.f, kMusicListW = 290.f;
constexpr float kMusicRowH = 46.f, kMusicListTop = 132.f, kMusicListBottom = 452.f;
constexpr float kQueueHeading = 134.f, kQueueTop = 184.f;
constexpr float kQueueRowH = 52.f;
nxui::Vec2 musicButton(int col, float dy) { // shuffle, previous, play / pause, next, repeat
    return {kMusicInfoX + 34.f + 68.f * static_cast<float>(col), 330.f + dy};
}
nxui::Rect musicVolume(float dy) { return {kMusicInfoX + 44.f, 402.f + dy, kMusicInfoW - 110.f, 8.f}; }
} // namespace

void CardsActivity::musicControl(int col) {
    if (spotifyOn()) {
        static constexpr Spotify::Cmd kCmds[5] = {Spotify::Cmd::Shuffle, Spotify::Cmd::Previous, Spotify::Cmd::PlayPause,
                                                  Spotify::Cmd::Next, Spotify::Cmd::Repeat};
        spotifyDo(kCmds[std::clamp(col, 0, 4)]);
        m_audio.play("activation");
        return;
    }
    if (switubeOn()) {
        static constexpr Switube::Cmd kCmds[5] = {Switube::Cmd::Shuffle, Switube::Cmd::Previous, Switube::Cmd::PlayPause,
                                                  Switube::Cmd::Next, Switube::Cmd::Repeat};
        switubeDo(kCmds[std::clamp(col, 0, 4)]);
        m_audio.play("activation");
        return;
    }
    switch (col) {
        case 0:
            m_settings.shuffle = !m_settings.shuffle;
            m_audio.setShuffle(m_settings.shuffle);
            break;
        case 1:
        case 3:
            m_settings.music = true;
            m_audio.skip(col == 1 ? -1 : 1);
            break;
        case 2:
            if (!m_settings.music) { // off: on, and a song starts
                m_settings.music = true;
                m_audio.setMusic(true, m_settings.musicVolume);
            } else {
                m_audio.togglePause();
            }
            break;
        default:
            m_settings.repeat = !m_settings.repeat;
            m_audio.setRepeat(m_settings.repeat);
            break;
    }
    m_settings.save();
    m_audio.play("activation");
}

void CardsActivity::updateMusic() {
    auto& in = app().input();
    using B = nxui::Button;
    const bool left = in.isDown(B::DLeft) || in.isDown(B::LStickL), right = in.isDown(B::DRight) || in.isDown(B::LStickR);
    const bool up = in.isDown(B::DUp) || in.isDown(B::LStickU), down = in.isDown(B::DDown) || in.isDown(B::LStickD);
    if (in.isDown(B::B) && m_musicZone == 2 && spotifyOn() && spotifyBack()) { // (up a level first)
        m_audio.play("navigation");
        return;
    }
    if (in.isDown(B::B) || in.isDown(B::Plus)) {
        m_musicOpen = false;
        m_audio.play("hide_modal");
        return;
    }
    if (switubeOn() && in.isDown(B::X)) { openSwitubeBrowse(); return; }
    if (switubeOn() && in.isDown(B::Y) && !m_sp.queue.empty()) {
        switubeDo(Switube::Cmd::RemoveQueued, std::clamp(m_musicRow, 0, static_cast<int>(m_sp.queue.size()) - 1));
        m_audio.play("activation");
        return;
    }
    if (switubeOn() && in.isDown(B::R)) {
        switubeDo(Switube::Cmd::AutoAdvance);
        m_audio.play("toggle_on");
        return;
    }
    const bool online = switubeOn();
    const int songs = online ? static_cast<int>(m_sp.queue.size())
                    : spotifyOn() ? spotifyRows() : static_cast<int>(m_audio.titles().size());
    m_musicRow = std::clamp(m_musicRow, 0, std::max(0, songs - 1));
    const int zone = m_musicZone;
    if (zone == 0) {
        if (left && m_musicCol > 0) --m_musicCol;
        else if (right && m_musicCol < 4) ++m_musicCol;
        else if (right && songs > 0) m_musicZone = 2;
        else if (down) m_musicZone = 1;
        if (in.isDown(B::A)) musicControl(m_musicCol);
    } else if (zone == 1) {
        if (up) m_musicZone = 0;
        if ((left || right) && spotifyOn()) {
            spotifyDo(Spotify::Cmd::Volume, std::clamp(std::max(0, m_sp.volume) + (right ? 5 : -5), 0, 100));
        } else if ((left || right) && switubeOn()) {
            switubeDo(Switube::Cmd::Volume, std::clamp(std::max(0, m_sp.volume) + (right ? 5 : -5), 0, 100));
        } else if (left || right) {
            m_settings.musicVolume = std::clamp(m_settings.musicVolume + (right ? 5 : -5), 0, 100);
            m_audio.setMusic(homeMusic(), m_settings.musicVolume);
            m_settings.save();
        }
    } else {
        if (up || down) m_musicListManualScroll = false;
        if (up && m_musicRow > 0) --m_musicRow;
        else if (down && m_musicRow < songs - 1) ++m_musicRow;
        else if (left) m_musicZone = 0;
        if (in.isDown(B::A) && m_musicRow < songs) {
            if (online) switubeDo(Switube::Cmd::PlayQueued, m_musicRow);
            else if (spotifyOn()) spotifyRow(m_musicRow);
            else {
                m_settings.music = true;
                m_audio.playTrack(static_cast<size_t>(m_musicRow));
                m_settings.save();
            }
            m_audio.play("activation");
        }
    }
    if (left || right || up || down) m_audio.play("navigation");
}

bool CardsActivity::musicTouch() {
    auto& in = app().input();
    const float x = in.touchX(), y = in.touchY();
    const bool online = switubeOn();
    const float listTop = online ? kQueueTop : kMusicListTop;
    const float rowHeight = online ? kQueueRowH : kMusicRowH;
    const int songs = online ? static_cast<int>(m_sp.queue.size())
                    : spotifyOn() ? spotifyRows() : static_cast<int>(m_audio.titles().size());
    const nxui::Rect seekBar{kMusicInfoX, 252.f, kMusicInfoW, 18.f};
    if (in.touchDown()) {
        m_musicTouchStartY = y;
        m_musicTouchLastY = y;
        m_musicListDrag = false;
        if (online && m_sp.canSeek && m_sp.durationMs > 0 && seekBar.contains(x, y)) {
            m_musicSeekDrag = true;
            m_musicSeekTargetMs = m_sp.progressMs;
        }
    }
    if (m_musicSeekDrag && in.isTouching()) {
        const float fraction = clamp01((x - seekBar.x) / seekBar.width);
        m_musicSeekTargetMs = static_cast<int>(fraction * m_sp.durationMs);
        return true;
    }
    if (online && in.isTouching() && x >= kMusicListX && x <= kMusicListX + kMusicListW && y >= listTop && y <= kMusicListBottom) {
        if (!in.touchDown()) {
            m_musicListDrag |= std::abs(y - m_musicTouchStartY) > 8.f;
            if (m_musicListDrag) m_musicListManualScroll = true;
            const float maxScroll = std::max(0.f, songs * rowHeight - (kMusicListBottom - listTop));
            m_musicListScroll = std::clamp(m_musicListScroll - in.touchDeltaY(), 0.f, maxScroll);
        }
        m_musicTouchLastY = y;
        if (!in.touchUp()) return true;
    }
    const nxui::Rect vol = musicVolume(0.f);
    // The volume follows a finger along it.
    if (in.isTouching() && (m_musicVolDrag || (x >= vol.x - 10.f && x <= vol.x + vol.width + 10.f && std::abs(y - vol.y - 4.f) < 22.f))) {
        m_musicVolDrag = true;
        m_musicZone = 1;
        const int v = static_cast<int>(std::lround(clamp01((x - vol.x) / vol.width) * 100.f));
        if (switubeOn() || spotifyOn()) {
            m_sp.volume = v; // sent when the finger lifts
        } else if (v != m_settings.musicVolume) {
            m_settings.musicVolume = v;
            m_audio.setMusic(homeMusic(), v);
        }
        return true;
    }
    if (!in.touchUp()) return in.isTouching();
    if (m_musicSeekDrag) {
        m_musicSeekDrag = false;
        if (m_musicSeekTargetMs >= 0) switubeDo(Switube::Cmd::Seek, m_musicSeekTargetMs);
        m_musicSeekTargetMs = -1;
        return true;
    }
    if (m_musicVolDrag) {
        m_musicVolDrag = false;
        if (spotifyOn()) spotifyDo(Spotify::Cmd::Volume, std::max(0, m_sp.volume));
        else if (switubeOn()) switubeDo(Switube::Cmd::Volume, std::max(0, m_sp.volume));
        else m_settings.save();
        return true;
    }
    for (int i = 0; i < 5; ++i) {
        const nxui::Vec2 c = musicButton(i, 0.f);
        if (std::hypot(x - c.x, y - c.y) < (i == 2 ? 36.f : 28.f)) {
            m_musicZone = 0;
            m_musicCol = i;
            musicControl(i);
            return true;
        }
    }
    if (x >= kMusicListX && x <= kMusicListX + kMusicListW) {
        if (online && y >= kQueueHeading - 16.f && y < listTop) {
            const bool playlists = x >= kMusicListX + 120.f && x < kMusicListX + 220.f;
            openSwitubeBrowse(!playlists, playlists);
            return true;
        }
        if (y >= listTop && y <= kMusicListBottom) {
            if (m_musicListDrag || std::abs(y - m_musicTouchStartY) > 10.f) {
                m_musicListDrag = false;
                return true;
            }
            const int row = static_cast<int>((y - listTop + m_musicListScroll) / rowHeight);
            if (row >= 0 && row < songs) {
                m_musicZone = 2;
                m_musicRow = row;
                if (online && x >= kMusicListX + kMusicListW - 42.f) switubeDo(Switube::Cmd::RemoveQueued, row);
                else if (online) switubeDo(Switube::Cmd::PlayQueued, row);
                else if (spotifyOn()) spotifyRow(row);
                else {
                    m_settings.music = true;
                    m_audio.playTrack(static_cast<size_t>(row));
                    m_settings.save();
                }
                m_audio.play("activation");
            }
            return true;
        }
    }
    if (!kMusicCard.contains(x, y)) {
        m_musicOpen = false;
        m_audio.play("hide_modal");
    }
    return true;
}

#ifdef SWITCHU_MENU
// The game's last picture straight away (not a black screen while HOME starts); it then
// shrinks into its card while the cards come in, the way Nintendo's HOME does it.
bool CardsActivity::presentInitialFrame(nxui::Renderer& ren) {
    if (m_wakeStart) {
        ren.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.03f, 0.04f, 0.07f, 1.f));
        return true;
    }
    if (!m_startSuspended || m_fromApplet) return false;
    std::vector<std::uint8_t> px(1280u * 720u * 4u);
    bool ok = false;
    if (R_FAILED(appletGetLastApplicationCaptureImageEx(px.data(), px.size(), &ok)) || !ok) return false;
    for (size_t i = 3; i < px.size(); i += 4) px[i] = 0xFF; // games leave alpha undefined
    auto tex = std::make_unique<nxui::Texture>();
    if (!tex->loadFromPixels(app().gpu(), ren, px.data(), 1280, 720)) return false;
    m_returnTex = std::move(tex);
    ren.drawTexture(m_returnTex.get(), {0.f, 0.f, 1280.f, 720.f});
    return true;
}
#endif

void CardsActivity::drawReturn(nxui::Renderer& r) {
    if (!m_returnTex) return;
    const float t = std::min(1.f, m_returnT / 0.32f), e = easeInOut(t);
    nxui::Rect card{640.f - kCardW * 0.5f, kCardMidY - kCardH * 0.5f, kCardW, kCardH};
    float chosen = 0.f;
    if (!games().empty()) cardRect(sel(), card, chosen);
    const nxui::Rect at{card.x * e, card.y * e, 1280.f + (card.width - 1280.f) * e, 720.f + (card.height - 720.f) * e};
    drawCover(r, m_returnTex.get(), at, kCardRadius * e, kWhite.withAlpha(1.f - easeIn(t)));
}

// Settings > Sound > Music player: HOME music, or Spotify through Switify
// (the Spotify Connect remote taken out on 2026-10-31 stays out).
bool CardsActivity::spotifyOn() const {
#ifdef SWITCHU_MENU
    return m_settings.spotify;
#else
    return false;
#endif
}

bool CardsActivity::spotifySignedIn() const {
#ifdef SWITCHU_MENU
    return m_switify.nowPlaying().state == switchu::switify::ServiceState::Ready;
#else
    return false;
#endif
}

namespace {
#ifdef SWITCHU_MENU
// What Switify is doing, for the player while it can't play.
std::string switifyState(switchu::switify::ServiceState state) {
    using S = switchu::switify::ServiceState;
    switch (state) {
        case S::NotInstalled: return "Switify isn't installed";
        case S::NotRunning: return "Switify is stopped: Play starts it";
        case S::Starting: return "Starting Switify...";
        case S::WaitingForCredentials: return "Sign in once in the Switify app";
        case S::Connecting: return "Connecting to Spotify...";
        case S::Ready: return "Spotify";
    }
    return "Spotify";
}
#endif
} // namespace

void CardsActivity::spotifyDo(Spotify::Cmd c, int value) {
#ifdef SWITCHU_MENU
    namespace sw = switchu::switify;
    const sw::NowPlaying now = m_switify.nowPlaying();
    switch (now.state) {
        case sw::ServiceState::NotInstalled:
            say("Switify isn't installed: its service goes in atmosphere/contents/4200000000535754.");
            return;
        case sw::ServiceState::WaitingForCredentials:
            say("Open the Switify app once (on the Homebrew page) and sign in to Spotify.");
            return;
        case sw::ServiceState::NotRunning: // started by the press (it stays off until something asks)
            m_switify.launchService();
            m_swPlayWhenReady = c == Spotify::Cmd::PlayPause;
            m_swStartedAt = m_time;
            say("Starting Switify...");
            return;
        case sw::ServiceState::Starting:
        case sw::ServiceState::Connecting:
            say("Switify is still starting.");
            return;
        case sw::ServiceState::Ready:
            break;
    }
    switch (c) { // (what it'll be, shown at once; the next status says for sure)
        case Spotify::Cmd::PlayPause:
            m_switify.send(sw::IpcCommand::PlayPause);
            m_sp.playing = !m_sp.playing;
            break;
        case Spotify::Cmd::Next: m_switify.send(sw::IpcCommand::Next); break;
        case Spotify::Cmd::Previous: m_switify.send(sw::IpcCommand::Previous); break;
        case Spotify::Cmd::Shuffle:
            m_switify.send(sw::IpcCommand::SetShuffle, now.shuffle ? 0u : 1u);
            m_sp.shuffle = !now.shuffle;
            break;
        case Spotify::Cmd::Repeat: // off, the playlist, the song (SwitchU's order; Switify counts its own)
            m_sp.repeat = (now.repeat + 1) % 3;
            m_switify.send(sw::IpcCommand::SetRepeatMode, sw::switifyRepeatFromMenu(m_sp.repeat));
            break;
        case Spotify::Cmd::Volume:
            m_sp.volume = std::clamp(value, 0, 100);
            m_switify.send(sw::IpcCommand::SetVolume, static_cast<std::uint32_t>(m_sp.volume) * 10u); // (thousandths)
            break;
    }
#else
    (void)c;
    (void)value;
#endif
}

float CardsActivity::spotifyPos() const {
    float s = static_cast<float>(m_sp.progressMs) / 1000.f;
    if (m_sp.playing && m_sp.at) s += static_cast<float>(armTicksToNs(armGetSystemTick() - m_sp.at)) / 1e9f;
    return m_sp.durationMs > 0 ? std::min(s, static_cast<float>(m_sp.durationMs) / 1000.f) : s;
}

void CardsActivity::updateSpotify() {
#ifdef SWITCHU_MENU
    namespace sw = switchu::switify;
    if (!spotifyOn()) return;
    m_switify.start(); // (its own thread: every call to the service, the SD card and the covers are there)
    m_switify.setDemand(m_musicOpen || m_quickOpen ? sw::Client::Demand::Active : sw::Client::Demand::Background);
    const sw::NowPlaying now = m_switify.nowPlaying();
    MusicNow sp;
    sp.active = now.hasTrack;
    sp.playing = now.playing;
    sp.shuffle = now.shuffle;
    sp.repeat = now.repeat;
    sp.durationMs = static_cast<int>(now.durationMs);
    sp.volume = now.controllable() ? static_cast<int>(now.volumePermille / 10) : -1;
    sp.track = now.title;
    sp.artist = now.album.empty() || now.artist.empty() ? now.artist : now.artist + " - " + now.album;
    sp.device = now.reloading ? std::string("Reconnecting...") : switifyState(now.state);
    // The position moves on from when it was said (polled 4 times a second at
    // most): a new one only when it changed, else the clock would jump back.
    if (now.positionMs != m_swPos || now.playing != m_sp.playing || !m_sp.at) {
        m_swPos = now.positionMs;
        sp.progressMs = static_cast<int>(now.positionMs);
        sp.at = armGetSystemTick();
    } else {
        sp.progressMs = m_sp.progressMs;
        sp.at = m_sp.at;
    }
    if (m_musicVolDrag) sp.volume = m_sp.volume;
    // Started by Play: it plays what it had once it's up (or says why not).
    if (m_swPlayWhenReady && now.state == sw::ServiceState::Ready) {
        m_swPlayWhenReady = false;
        if (now.hasTrack && !now.playing) m_switify.send(sw::IpcCommand::Play);
        else if (!now.hasTrack) say("Switify is ready: pick a playlist in the music player.");
    } else if (m_swPlayWhenReady && m_time - m_swStartedAt > 30.f) {
        m_swPlayWhenReady = false;
    }
    // Its cover (decoded on the client's thread).
    const auto cover = m_switify.cover();
    const std::string key = cover && !cover->rgba.empty() ? cover->key : std::string();
    if (key != m_swCover) {
        m_swCover = key;
        if (cover && !key.empty()) m_spCover.loadFromPixels(app().gpu(), app().renderer(), cover->rgba.data(), cover->width, cover->height);
    }
    sp.coverUrl = m_swCover;
    m_sp = std::move(sp);
#endif
}

// The Music screen's list with Spotify: the page Switify is on (your library
// first: its playlists, then a playlist's songs).
int CardsActivity::spotifyRows() const {
#ifdef SWITCHU_MENU
    const auto page = m_switify.browsePage();
    return page.state == switchu::switify::kBrowseReady ? static_cast<int>(page.items.size()) : 0;
#else
    return 0;
#endif
}

void CardsActivity::spotifyRow(int row) {
#ifdef SWITCHU_MENU
    namespace sw = switchu::switify;
    const auto page = m_switify.browsePage();
    if (page.state != sw::kBrowseReady || row < 0 || row >= static_cast<int>(page.items.size())) return;
    const bool track = page.items[(size_t)row].track;
    m_switify.browse(track ? sw::IpcCommand::BrowsePlay : sw::IpcCommand::BrowseOpen, page.generation, static_cast<std::uint32_t>(row));
    if (!track) m_musicRow = 0;
    m_sp.playing = track ? true : m_sp.playing;
#else
    (void)row;
#endif
}

bool CardsActivity::spotifyBack() {
#ifdef SWITCHU_MENU
    namespace sw = switchu::switify;
    const auto page = m_switify.browsePage();
    if (page.depth == 0 || page.state == sw::kBrowseLoading) return false;
    m_switify.browse(sw::IpcCommand::BrowseBack, page.generation);
    m_musicRow = 0;
    return true;
#else
    return false;
#endif
}

void CardsActivity::signInSpotify() {
#ifdef SWITCHU_MENU
    m_spotify.start();
    std::string error;
    const std::string link = m_spotify.beginLogin(readConsoleSettings().ip, error);
    if (link.empty()) {
        say(error);
        return;
    }
    const qrcodegen::QrCode qr = qrcodegen::QrCode::encodeText(link.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
    m_spQrText = link;
    m_spQrSize = qr.getSize();
    m_spQr.assign(static_cast<size_t>(m_spQrSize * m_spQrSize), 0);
    for (int y = 0; y < m_spQrSize; ++y)
        for (int x = 0; x < m_spQrSize; ++x) m_spQr[static_cast<size_t>(y * m_spQrSize + x)] = qr.getModule(x, y) ? 1 : 0;
    m_spQrOpen = true;
    m_audio.play("show_modal");
#endif
}

void CardsActivity::closeSpotifyQr() {
    if (!m_spQrOpen) return;
    m_spQrOpen = false;
#ifdef SWITCHU_MENU
    m_spotify.cancelLogin();
#endif
    m_audio.play("hide_modal");
}

void CardsActivity::updateSpotifyQr() {
#ifdef SWITCHU_MENU
    const Spotify::Login state = m_spotify.login();
    if (state == Spotify::Login::Done) {
        m_spQrOpen = false;
        m_settings.spotify = true; // signed in: the music player shows it
        m_audio.setMusic(homeMusic(), m_settings.musicVolume);
        m_settings.save();
        m_audio.play("activation");
        say("Signed in: Spotify is in the music player now");
        return;
    }
    auto& in = app().input();
    using B = nxui::Button;
    if (in.isDown(B::B) || in.isDown(B::Plus) || (state == Spotify::Login::Failed && in.isDown(B::A))) closeSpotifyQr();
#endif
}

void CardsActivity::drawSpotifyQr(nxui::Renderer& r) {
#ifdef SWITCHU_MENU
    if (!m_spQrOpen) return;
    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, 0.55f));
    const nxui::Rect card{330.f, 110.f, 620.f, 490.f};
    frost(r, card, 34.f, nxui::Color(0.08f, 0.09f, 0.13f, 0.92f));
    r.drawRoundedRectOutline(card, nxui::Color(1.f, 1.f, 1.f, 0.16f), 34.f, 1.5f);
    icon(r, "music", card.x + 46.f, card.y + 46.f, 28.f, kWhite);
    textMid(r, m_fTitle, "Sign in to Spotify", card.x + 72.f, card.y + 46.f, kWhite);
    const std::string hint = "B Close";
    textMid(r, m_fBody, hint, card.x + card.width - 36.f - measured(m_fBody, hint).x, card.y + 46.f, kMuted.withAlpha(0.8f));
    // The code: dark squares on white, each row's runs as one rect.
    const nxui::Rect qa{640.f - 140.f, card.y + 96.f, 280.f, 280.f};
    r.drawRoundedRect(qa, kWhite, 16.f);
    if (m_spQrSize > 0) {
        const float cell = std::floor(qa.width / (static_cast<float>(m_spQrSize) + 6.f));
        const float ox = qa.x + std::floor((qa.width - cell * m_spQrSize) * 0.5f);
        const float oy = qa.y + std::floor((qa.height - cell * m_spQrSize) * 0.5f);
        for (int y = 0; y < m_spQrSize; ++y) {
            int run = -1;
            for (int x = 0; x <= m_spQrSize; ++x) {
                const bool on = x < m_spQrSize && m_spQr[static_cast<size_t>(y * m_spQrSize + x)];
                if (on && run < 0) run = x;
                if (!on && run >= 0) {
                    r.drawRect({ox + run * cell, oy + y * cell, (x - run) * cell, cell}, nxui::Color(0.f, 0.f, 0.f, 1.f));
                    run = -1;
                }
            }
        }
    }
    const Spotify::Login state = m_spotify.login();
    std::string line = "Scan it with your phone, on the same Wi-Fi as this Switch";
    nxui::Color tone = kMuted;
    if (state == Spotify::Login::Exchanging) {
        line = "Signing in...";
        tone = kWhite;
    } else if (state == Spotify::Login::Failed) {
        line = m_spotify.loginError();
        tone = kRed;
    }
    line = fit(m_fBody, line, card.width - 60.f);
    textMid(r, m_fBody, line, 640.f - measured(m_fBody, line).x * 0.5f, qa.y + qa.height + 34.f, tone);
    textMid(r, m_fBody, m_spQrText, 640.f - measured(m_fBody, m_spQrText).x * 0.425f, qa.y + qa.height + 70.f,
            kMuted.withAlpha(0.7f), 0.85f);
#else
    (void)r;
#endif
}


bool CardsActivity::switubeOn() const {
#ifdef SWITCHU_MENU
    return m_settings.switube;
#else
    return false;
#endif
}

void CardsActivity::switubeDo(Switube::Cmd c, int value) {
#ifdef SWITCHU_MENU
    m_switube.command(c, value);
#else
    (void)c; (void)value;
#endif
}

float CardsActivity::switubePos() const {
    float s = static_cast<float>(m_yt.progressMs) / 1000.f;
    if (!m_yt.online && m_yt.playing && m_yt.at) s += static_cast<float>(armTicksToNs(armGetSystemTick() - m_yt.at)) / 1e9f;
    return m_yt.durationMs > 0 ? std::min(s, static_cast<float>(m_yt.durationMs) / 1000.f) : s;
}

void CardsActivity::updateSwitube() {
#ifdef SWITCHU_MENU
    if (m_switubeBrowseOpen && m_menu.empty() && !(m_textEntry && m_textEntry->isActive())) {
        m_switubeBrowseOpen = false;
        m_switubeTrackBack = {};
    }
    const bool lockPlaybackWatch = m_switubePausePendingForLock || m_switubePausedForLock;
    const bool watch = (switubeOn() || m_settings.music || lockPlaybackWatch) && !m_leaving && !m_asleep;
    if (watch != m_spWatch) {
        m_spWatch = watch;
        if (watch) m_switube.start();
        m_switube.setWatching(watch);
    }
    if (!m_spWatch) {
        updateSwitubeCovers();
        return;
    }
    const int dragged = m_sp.volume; // (a finger on the volume: what the player shows)
    const bool wasPlaying = m_yt.playing;
    if (m_switube.copyIfChanged(m_yt)) {
        // A remote stream temporarily dropping out during an app handoff must
        // not restart the local HOME playlist underneath it. Pause local audio
        // when the media service takes ownership; users can resume HOME music
        // explicitly from its player controls.
        if (!m_settings.switube && m_yt.playing && !wasPlaying)
            m_audio.setMusic(false, m_settings.musicVolume);
        app().requestRedraw();
    }
    if (m_locked && m_switubePausePendingForLock && !m_settings.lockMusic &&
        m_yt.connected && m_yt.playing) {
        switubeDo(Switube::Cmd::Pause);
        m_switubePausePendingForLock = false;
        m_switubePausedForLock = true;
    }
    if (m_musicVolDrag && !spotifyOn()) m_yt.volume = dragged;
    // The player shows it unless Spotify is the source (homenx: both sources).
    if (!spotifyOn()) {
        static_cast<Switube::Now&>(m_sp) = m_yt;
        m_sp.device.clear();
        m_sp.coverUrl.clear();
    }
    updateSwitubeCovers();
    const std::string error = m_switube.takeError();
    if (!error.empty()) say(error);
    Switube::Page page;
    if (m_switube.takePage(page) && m_switubeBrowseOpen && !m_menu.empty()) showSwitubePage(page);
#endif
}

#ifdef SWITCHU_MENU
void CardsActivity::updateSwitubeCovers() {
#ifdef HOMENX_NATIVE_YOUTUBE
    const bool browseVisible = m_switubeBrowseOpen && !m_menu.empty();
    const bool visible = (browseVisible || m_musicOpen) && !m_leaving && !m_asleep;
    if (!visible) m_switubeCoverCancel = true;

    if (m_switubeCoverJob.valid()) {
        if (m_switubeCoverJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        auto bytes = m_switubeCoverJob.get();
        if (!m_switubeCoverCancel && visible) {
            if (m_switubeCovers.size() >= 64) {
                app().gpu().waitIdle();
                m_switubeCovers.clear();
            }
            auto& cover = m_switubeCovers[m_switubeCoverUrl];
            if (!bytes.empty()) {
                auto loaded = std::make_unique<nxui::Texture>();
                if (loaded->loadFromMemory(app().gpu(), app().renderer(), bytes.data(), bytes.size(), 96))
                    cover = std::move(loaded);
            }
            app().requestRedraw();
        }
    }
    if (!visible) return;

    auto request = [&](const std::string& url) {
        if (url.empty() || m_switubeCovers.contains(url)) return false;
        m_switubeCoverUrl = url;
        m_switubeCoverCancel = false;
        try {
            m_switubeCoverJob = std::async(std::launch::async, [this, url] {
                offScreenCore();
                try {
                    return NativeYoutube::fetchCover(url, m_switubeCoverCancel);
                } catch (const std::exception&) {
                    return std::vector<std::uint8_t>{};
                }
            });
        } catch (const std::system_error&) {
            m_switubeCovers.try_emplace(url);
        }
        return true;
    };
    if (m_musicOpen && request(m_yt.cover)) return;
    if (!browseVisible) return;
    const auto top = popupTop(m_menu.size(), m_menuSel, kMusicPopupRows);
    const auto end = std::min(top + kMusicPopupRows, m_menu.size());
    for (auto i = top; i < end; ++i)
        if (request(m_menu[i].coverUrl)) return;
#endif
}
#endif

void CardsActivity::openSwitubeBrowse(bool online, bool playlists) {
#ifdef SWITCHU_MENU
    m_musicOpen = false;
    m_quickOpen = false;
    m_switubeBrowseOpen = true;
    m_switube.start();
    m_switube.setWatching(true);
    m_spWatch = true;
    Switube::Page page;
    page.loading = true;
    page.title = online ? "YouTube Music" : "Downloads";
    page.online = online;
    showSwitubePage(page);
    m_switube.browse(playlists ? Switube::Browse::Playlists : online ? Switube::Browse::OnlineHome : Switube::Browse::Home);
#else
    (void)online;
#endif
}

// The companion app's pairing: a QR code of this Switch's LAN address (http://<ip>:8765) with its
// key after the #, so the page request doesn't carry it (the page sends it to the Switch over plain http).
void CardsActivity::openCompanionQr() {
#ifdef SWITCHU_MENU
    const std::string key = setCompanion(true);
    const std::string ip = readConsoleSettings().ip;
    m_qr.clear();
    m_qrSize = 0;
    if (ip.empty()) {
        m_qrText = "Connect to Wi-Fi first"; // no address, no code
    } else {
        const std::string link = "http://" + ip + ":8765/#k=" + key;
        const qrcodegen::QrCode qr = qrcodegen::QrCode::encodeText(link.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
        m_qrText = ip + ":8765";
        m_qrSize = qr.getSize();
        m_qr.assign(static_cast<size_t>(m_qrSize * m_qrSize), 0);
        for (int y = 0; y < m_qrSize; ++y)
            for (int x = 0; x < m_qrSize; ++x) m_qr[static_cast<size_t>(y * m_qrSize + x)] = qr.getModule(x, y) ? 1 : 0;
    }
    m_sheetOpen = false;
    m_qrOpen = true;
    m_audio.play("show_modal");
#endif
}

void CardsActivity::closeCompanionQr() {
    if (!m_qrOpen) return;
    m_qrOpen = false;
    m_audio.play("hide_modal");
}

void CardsActivity::updateCompanionQr() { // any of A, B, + closes it
    auto& in = app().input();
    using B = nxui::Button;
    if (in.isDown(B::B) || in.isDown(B::A) || in.isDown(B::Plus)) closeCompanionQr();
}

void CardsActivity::drawCompanionQr(nxui::Renderer& r) {
    if (!m_qrOpen) return;
    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, 0.55f));
    const nxui::Rect card{330.f, 110.f, 620.f, 490.f};
    frost(r, card, 34.f, nxui::Color(0.08f, 0.09f, 0.13f, 0.92f));
    r.drawRoundedRectOutline(card, nxui::Color(1.f, 1.f, 1.f, 0.16f), 34.f, 1.5f);
    icon(r, "friends", card.x + 46.f, card.y + 46.f, 28.f, kWhite);
    textMid(r, m_fTitle, "Companion app", card.x + 72.f, card.y + 46.f, kWhite);
    const std::string hint = "B Close";
    textMid(r, m_fBody, hint, card.x + card.width - 36.f - measured(m_fBody, hint).x, card.y + 46.f, kMuted.withAlpha(0.8f));
    // The code: dark squares on white, each row's runs as one rect.
    const nxui::Rect qa{640.f - 140.f, card.y + 96.f, 280.f, 280.f};
    if (m_qrSize > 0) { // no code (no address yet): no empty white square either
        r.drawRoundedRect(qa, kWhite, 16.f);
        const float cell = std::floor(qa.width / (static_cast<float>(m_qrSize) + 6.f));
        const float ox = qa.x + std::floor((qa.width - cell * m_qrSize) * 0.5f);
        const float oy = qa.y + std::floor((qa.height - cell * m_qrSize) * 0.5f);
        for (int y = 0; y < m_qrSize; ++y) {
            int run = -1;
            for (int x = 0; x <= m_qrSize; ++x) {
                const bool on = x < m_qrSize && m_qr[static_cast<size_t>(y * m_qrSize + x)];
                if (on && run < 0) run = x;
                if (!on && run >= 0) {
                    r.drawRect({ox + run * cell, oy + y * cell, (x - run) * cell, cell}, nxui::Color(0.f, 0.f, 0.f, 1.f));
                    run = -1;
                }
            }
        }
    }
    const std::string line = fit(m_fBody, m_qrSize > 0 ? "Scan it with your phone's camera, on the same Wi-Fi" : "The code needs this Switch's address", card.width - 60.f);
    textMid(r, m_fBody, line, 640.f - measured(m_fBody, line).x * 0.5f, qa.y + qa.height + 34.f, kMuted);
    textMid(r, m_fBody, m_qrText, 640.f - measured(m_fBody, m_qrText).x * 0.425f, qa.y + qa.height + 70.f, kMuted.withAlpha(0.7f), 0.85f);
}

void CardsActivity::showSwitubePage(const Switube::Page& page) {
#ifdef SWITCHU_MENU
    std::vector<MenuItem> items;
    auto browse = [this](Switube::Browse cmd, std::uint64_t gen = 0, unsigned index = 0, std::string query = {}) {
        m_switube.browse(cmd, gen, index, std::move(query));
        Switube::Page loading;
        loading.loading = true;
        loading.online = cmd == Switube::Browse::OnlineHome || cmd == Switube::Browse::OnlineSearch ||
                         cmd == Switube::Browse::OnlinePlay || cmd == Switube::Browse::OnlineDownload ||
                         cmd == Switube::Browse::OnlineQueue;
        loading.title = loading.online ? "YouTube Music" : "Downloads";
        showSwitubePage(loading);
    };
    auto add = [&](std::string label, std::function<void()> run) {
        auto item = action(std::move(label), std::move(run));
        item.stay = true;
        items.push_back(std::move(item));
    };
    m_switubeTrackBack = {};
    if (page.online || page.background) {
        add("Search YouTube Music", [this, browse] {
            askText("Search YouTube Music", "Song or artist", m_switubeQuery, 127,
                [this, browse](const std::string& query) {
                    if (query.find_first_not_of(" \t") == std::string::npos) return;
                    m_switubeQuery = query;
                    browse(Switube::Browse::OnlineSearch, 0, 0, query);
                });
        });
    }
    add("Now playing", [this] {
        m_menu.clear();
        m_switubeBrowseOpen = false;
        m_musicOpen = true;
        m_musicIn = 0.f;
    });
    add("Playlists", [browse] { browse(Switube::Browse::Playlists); });
    if (page.background && page.title == "Playlists")
        add("Save current queue as playlist", [this, browse] {
            askText("Save playlist", "Playlist name", "", 60, [browse](const std::string& name) {
                if (!name.empty()) browse(Switube::Browse::SavePlaylist, 0, 0, name);
            });
        });
    if (!page.online) add("YouTube Music", [browse] { browse(Switube::Browse::OnlineHome); });
    if (page.online || page.background) add("Downloads", [browse] { browse(Switube::Browse::Home); });
    int firstResult = static_cast<int>(items.size());
    if (page.loading) {
        add("Loading...", [] {});
    } else {
        if (!page.message.empty()) add(page.message, [] {});
        auto browseText = [](const auto& field) {
            return std::string(std::begin(field), std::find(std::begin(field), std::end(field), '\0'));
        };
        firstResult = static_cast<int>(items.size());
        if (page.online && !page.onlineTracks.empty()) {
            auto results = std::make_shared<const Switube::Page>(page);
            for (std::size_t index = 0; index < page.onlineTracks.size(); ++index) {
                const auto& track = page.onlineTracks[index];
                add(track.title, [this, browse, gen = results->generation, index] {
                    m_switubeResultGeneration = gen;
                    m_switubeResultIndex = index;
                    browse(Switube::Browse::OnlinePlay, gen, index);
                });
                items.back().value = [] { return std::string("•••"); };
                items.back().songOptions = [this, browse, results, index] {
                    const auto& track = results->onlineTracks[index];
                    m_switubeResultGeneration = results->generation;
                    m_switubeResultIndex = index;
                    const int previousSelection = m_menuSel;
                    auto back = [this, results, previousSelection] {
                        showSwitubePage(*results);
                        m_menuSel = std::clamp(previousSelection, 0, static_cast<int>(m_menu.size()) - 1);
                    };
                    auto info = action(track.title, {});
                    info.kind = MenuItem::Info;
                    info.detail = track.artist;
                    info.coverUrl = track.cover;
                    info.mediaTrack = true;
                    auto play = action("Play", [browse, gen = results->generation, index] {
                        browse(Switube::Browse::OnlinePlay, gen, index);
                    });
                    auto download = action("Download", [browse, gen = results->generation, index] {
                        browse(Switube::Browse::OnlineDownload, gen, index);
                    });
                    auto queue = action("Add to queue", [browse, gen = results->generation, index] {
                        browse(Switube::Browse::OnlineQueue, gen, index);
                    });
                    auto backButton = action("Back to results", back);
                    play.stay = queue.stay = download.stay = backButton.stay = true;
                    openMenu("Track", {std::move(info), std::move(play), std::move(queue), std::move(download), std::move(backButton)});
                    m_menuSel = 1;
                    m_switubeTrackBack = std::move(back);
                };
                items.back().detail = track.artist;
                items.back().coverUrl = track.cover;
                items.back().mediaTrack = true;
            }
        }
        for (const auto& entry : page.items) {
            const std::string name = browseText(entry.name);
            if (entry.kind == SwitubeBrowseItemKind_Section) {
                auto item = action(name, {});
                item.kind = MenuItem::Info;
                item.detail = browseText(entry.subtitle);
                items.push_back(std::move(item));
                continue;
            }
            add(name, [this, browse, gen = page.generation, entry] {
                if (entry.kind == SwitubeBrowseItemKind_Track) {
                    m_switube.browse(Switube::Browse::Play, gen, entry.index);
                    m_menu.clear();
                    m_switubeBrowseOpen = false;
                    m_musicOpen = true;
                    m_musicIn = 0.f;
                } else browse(Switube::Browse::Open, gen, entry.index);
            });
            items.back().detail = browseText(entry.subtitle);
            items.back().mediaTrack = entry.kind == SwitubeBrowseItemKind_Track;
        }
    }
    if (page.online) add("Play SD video", [this] {
        constexpr const char* player = "sdmc:/switch/homenx-video/homenx-video.nro";
        std::error_code ec;
        if (!std::filesystem::exists(player, ec)) {
            say("HomeNX Video is missing from this installation.");
            return;
        }
        if (m_yt.playing) m_switube.command(Switube::Cmd::PlayPause);
        m_menu.clear();
        m_switubeBrowseOpen = false;
        openNro(player);
    });
    // Refresh without replaying the popup sound or resetting selection on every
    // asynchronous page update. The worker publishes complete snapshots only.
    int selection = 0;
    if (!page.onlineTracks.empty()) {
        selection = firstResult;
        if (page.generation == m_switubeResultGeneration && m_switubeResultIndex < page.onlineTracks.size())
            selection += static_cast<int>(m_switubeResultIndex);
    } else if (!page.items.empty()) {
        selection = firstResult;
    }
    m_menuTitle = page.title.empty() ? "Downloads" : page.title;
    m_menu = std::move(items);
    m_menuSel = std::clamp(selection, 0, static_cast<int>(m_menu.size()) - 1);
    m_menuIn = 1.f;
    app().requestRedraw();
#else
    (void)page;
#endif
}

void CardsActivity::drawMusic(nxui::Renderer& r) {
    if (!m_musicOpen) return;
    const float a = easeOut(m_musicIn);
    const float ring = 0.8f + 0.2f * std::sin(m_decoTime * 5.f);
    // The source: YouTube Music (Switube), Spotify (Switify), or HOME's own songs.
    const bool yt = switubeOn(); // Background audio uses its status for the visualizer.
    const bool spot = spotifyOn(); // Spotify plays somewhere else: its song, and a made-up beat
    const bool remote = yt || spot;
    const bool playing = remote ? m_sp.playing : m_settings.music && !m_audio.paused();
    // The bars: what's heard now, up quickly and down slowly.
    float target[Audio::kBands];
    m_audio.spectrum(target);
    if (remote)
        for (int i = 0; i < Audio::kBands; ++i)
            target[i] = 0.16f + 0.18f * (0.5f + 0.5f * std::sin(m_decoTime * 2.6f + i * 0.45f))
                                      * (0.6f + 0.4f * std::sin(m_decoTime * 1.3f + i * 0.17f));
    const float dt = 1.f / 60.f;
    for (int i = 0; i < Audio::kBands; ++i) {
        float& v = m_viz[(size_t)i];
        const float t = playing ? target[i] : 0.f;
        v = t > v ? v + (t - v) * 0.6f : std::max(t, v - dt * 1.4f);
    }
    float bass = 0.f;
    for (int i = 0; i < 8; ++i) bass += m_viz[(size_t)i] / 8.f;
    m_musicBass += (bass - m_musicBass) * 0.25f;
    // The look: Material 3, Soft and Snow take their colours here too (as the other screens do).
    const bool md = m3();
    const nxui::Color ink = md ? m_m3.onSurface : kWhite, quiet = md ? m_m3.onSurfaceVar : kMuted;
    const nxui::Color tile = md ? m_m3.surfaceHigh : nxui::Color(1.f, 1.f, 1.f, 0.08f);
    const nxui::Color track = md ? m_m3.secondaryC : nxui::Color(1.f, 1.f, 1.f, 0.16f);
    auto hue = [&](float al) { return md ? m_m3.primary.withAlpha(al) : accent(al); };


    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, 0.5f * a));
    const nxui::Rect card = scaled(kMusicCard, 0.95f + 0.05f * easeOutBack(m_musicIn));
    frost(r, card, md ? 44.f : 34.f, nxui::Color(0.08f, 0.09f, 0.13f, 0.86f * a));
    if (!md) {
        r.drawRoundedRectOutline(card, track.withAlpha(track.a * a), 34.f, 1.5f);
        r.drawGradientRect({card.x + 2.f, card.y + 2.f, card.width - 4.f, 90.f}, nxui::Color(1.f, 1.f, 1.f, 0.05f * a),
                           nxui::Color(1.f, 1.f, 1.f, 0.f));
    }
    const float dy = card.y - kMusicCard.y;
    icon(r, "music", kMusicCard.x + 46.f, kMusicCard.y + 46.f + dy, 28.f, ink.withAlpha(a));
    textMid(r, m_fTitle, "Music", kMusicCard.x + 72.f, kMusicCard.y + 46.f + dy, ink.withAlpha(a));
    const std::string hint = "A Choose    B Back";
    textMid(r, m_fBody, hint, kMusicCard.x + kMusicCard.width - 36.f - measured(m_fBody, hint).x, kMusicCard.y + 46.f + dy,
            quiet.withAlpha(0.8f * a));

    // The record: it turns while the music plays, its glow beats with the bass.
    const nxui::Vec2 c{kMusicCard.x + 190.f, 262.f + dy};
    const float R = 122.f;
    r.drawCircle(c, R + 10.f + 26.f * m_musicBass, hue(0.10f * a + 0.22f * m_musicBass * a), 64);
    r.drawCircle(c, R + 4.f, nxui::Color(1.f, 1.f, 1.f, 0.10f * a), 64);
    r.drawCircle(c, R, nxui::Color(0.03f, 0.03f, 0.05f, 0.96f * a), 64);
    for (float g = R - 8.f; g > 56.f; g -= 9.f) // its grooves
        r.drawRoundedRectOutline({c.x - g, c.y - g, g * 2.f, g * 2.f}, nxui::Color(1.f, 1.f, 1.f, 0.05f * a), g, 1.f);
    for (int k = 0; k < 2; ++k) { // light on it, turning
        const float th = m_musicSpin + 3.14159265f * static_cast<float>(k);
        const nxui::Vec2 p1{c.x + std::cos(th - 0.28f) * (R - 6.f), c.y + std::sin(th - 0.28f) * (R - 6.f)};
        const nxui::Vec2 p2{c.x + std::cos(th + 0.28f) * (R - 6.f), c.y + std::sin(th + 0.28f) * (R - 6.f)};
        r.drawTriangle(c, p1, p2, nxui::Color(1.f, 1.f, 1.f, 0.07f * a));
    }
    // Its label fills the middle, up to the first groove (59): the cover, or the colour with the note.
    constexpr float kLabel = 56.f;
    r.drawCircle(c, kLabel, hue(a), 48);
    r.drawCircle(c, kLabel, nxui::Color(1.f, 1.f, 1.f, 0.12f * a), 48);
    r.drawCircle(c, kLabel - 6.f, hue(a), 48);
    const nxui::Texture* recordCover = nullptr;
#ifdef SWITCHU_MENU
    if (yt && m_sp.active) {
        if (const auto cover = m_switubeCovers.find(m_sp.cover); cover != m_switubeCovers.end())
            recordCover = cover->second.get();
    }
#endif
    if (spot && m_spCover.valid() && !m_sp.coverUrl.empty()) recordCover = &m_spCover; // Spotify's cover, on the label
    if (recordCover) {
        r.drawTextureDisc(recordCover, c, kLabel - 1.f, m_musicSpin, kWhite.withAlpha(a));
    } else {
        const nxui::Vec2 dot{c.x + std::cos(m_musicSpin) * 40.f, c.y + std::sin(m_musicSpin) * 40.f};
        r.drawCircle(dot, 5.f, nxui::Color(1.f, 1.f, 1.f, 0.6f * a), 16);
        icon(r, "music", c.x, c.y, 46.f, md ? m_m3.onPrimary.withAlpha(a) : kWhite.withAlpha(a));
    }
    r.drawCircle(c, 4.f, nxui::Color(0.03f, 0.03f, 0.05f, a), 16);

    // The song.
    const long now = m_audio.playing();
    const auto& titles = m_audio.titles();
    std::string song = m_settings.music && !m_audio.trackName().empty() ? m_audio.trackName() : std::string("Not playing");
    if (yt) song = !m_sp.track.empty() ? m_sp.track : m_sp.connected ? "Nothing playing" : "Connecting to HomeNX Media...";
    if (spot) song = !m_sp.track.empty() ? m_sp.track : spotifySignedIn() ? std::string("Nothing playing") : m_sp.device;
    const float ts = fitScale(m_fTitle, song, kMusicInfoW, 0.7f);
    r.drawText(fit(m_fTitle, song, kMusicInfoW, ts), {kMusicInfoX, 150.f + dy}, &m_fTitle, ink.withAlpha(a), ts);
    std::string sub = tr("HOME music");
    if (now >= 0 && !titles.empty())
        sub += "    " + trf("Song {n} of {total}", {std::to_string(now + 1), std::to_string(titles.size())});
    if (!m_settings.music) sub = "Music is off: play to start it";
    if (yt) sub = m_sp.active ? m_sp.artist : std::string("Browse music (X)");
    if (spot) sub = m_sp.active ? m_sp.artist : spotifySignedIn() ? std::string("Pick a playlist on the right") : std::string("Spotify, played by Switify");
    r.drawText(fit(m_fBody, sub, kMusicInfoW), {kMusicInfoX, 194.f + dy}, &m_fBody, quiet.withAlpha(a));
    const float length = remote ? m_sp.durationMs / 1000.f : m_audio.duration();
    const float songAt = yt ? switubePos() : spot ? spotifyPos() : m_settings.music ? m_audio.position() : 0.f;
    const float done = length > 0.f && (remote || m_settings.music) ? clamp01(songAt / length) : 0.f;
    const nxui::Rect bar{kMusicInfoX, 252.f + dy, kMusicInfoW, 6.f};
    r.drawRoundedRect(bar, track.withAlpha(track.a * a), 3.f);
    const float shownDone = yt && m_musicSeekDrag && m_musicSeekTargetMs >= 0 && m_sp.durationMs > 0
        ? clamp01(static_cast<float>(m_musicSeekTargetMs) / m_sp.durationMs) : done;
    r.drawRoundedRect({bar.x, bar.y, bar.width * shownDone, bar.height}, hue(a), 3.f);
    r.drawCircle({bar.x + bar.width * shownDone, bar.y + 3.f}, 7.f, ink.withAlpha(a), 20);
    textMid(r, m_fBody, clockText(songAt), kMusicInfoX, 278.f + dy, quiet.withAlpha(a), 0.85f);
    const std::string total = length > 0.f ? clockText(length) : std::string("-:--");
    textMid(r, m_fBody, total, kMusicInfoX + kMusicInfoW - measured(m_fBody, total).x * 0.85f, 278.f + dy, quiet.withAlpha(a), 0.85f);

    // Its buttons.
    const char* glyphs[5] = {"shuffle", "prev", playing ? "pause" : "play", "next", "repeat"};
    for (int i = 0; i < 5; ++i) {
        const nxui::Vec2 b = musicButton(i, dy);
        const bool on = remote ? (i == 0 && m_sp.shuffle) || (i == 4 && m_sp.repeat != 0)
                             : (i == 0 && m_settings.shuffle) || (i == 4 && m_settings.repeat);
        const float d = i == 2 ? 66.f : 48.f;
        r.drawCircle(b, d * 0.5f, i == 2 ? (md ? m_m3.primary.withAlpha(a) : kWhite.withAlpha(0.94f * a)) : on ? hue(0.4f * a) : tile.withAlpha(tile.a * a), 40);
        if (m_musicZone == 0 && m_musicCol == i) { // (Material 3: the ring right on its edge)
            const float o = md ? 3.f : 5.f;
            r.drawRoundedRectOutline({b.x - d * 0.5f - o, b.y - d * 0.5f - o, d + 2.f * o, d + 2.f * o}, hue(ring * a), d * 0.5f + o, md ? 3.f : 2.5f);
        }
        icon(r, glyphs[i], b.x, b.y, i == 2 ? 30.f : 22.f, i == 2 ? (md ? m_m3.onPrimary.withAlpha(a) : nxui::Color(0.f, 0.f, 0.f, a)) : ink.withAlpha(a));
    }
    // The volume.
    const nxui::Rect vol = musicVolume(dy);
    icon(r, "speaker", kMusicInfoX + 14.f, vol.y + 4.f, 22.f, ink.withAlpha(0.85f * a));
    r.drawRoundedRect(vol, track.withAlpha(track.a * a), 4.f);
    const int volume = remote ? std::max(0, m_sp.volume) : m_settings.musicVolume;
    const float v = static_cast<float>(volume) / 100.f;
    r.drawRoundedRect({vol.x, vol.y, vol.width * v, vol.height}, md ? hue(a) : kWhite.withAlpha(0.9f * a), 4.f);
    r.drawCircle({vol.x + vol.width * v, vol.y + 4.f}, m_musicZone == 1 ? 11.f : 9.f, ink.withAlpha(a), 24);
    if (m_musicZone == 1)
        r.drawRoundedRectOutline({vol.x - 10.f, vol.y - 14.f, vol.width + 20.f, 36.f}, hue(ring * a), 18.f, 2.f);
    const std::string pct = remote && m_sp.volume < 0 ? std::string("-") : std::to_string(volume) + "%";
    textMid(r, m_fBody, pct, vol.x + vol.width + 18.f, vol.y + 4.f, quiet.withAlpha(a), 0.9f);

    // Track list beside the player controls.
    const float listTop = yt ? kQueueTop : kMusicListTop;
    const float rowHeight = yt ? kQueueRowH : kMusicRowH;
    const float headingY = yt ? kQueueHeading : 106.f;
    r.drawRect({kMusicListX - 22.f, headingY + 6.f + dy, 1.f, kMusicListBottom - headingY},
               md ? m_m3.outline.withAlpha(0.4f * a) : nxui::Color(1.f, 1.f, 1.f, 0.10f * a));
    icon(r, "playlist", kMusicListX + 10.f, headingY + dy, 20.f, quiet.withAlpha(a));
    // The rows: HOME's songs, Switube's queue, or the Spotify page Switify is on (your library, a playlist).
    std::vector<std::pair<std::string, std::string>> rows; // name, what it is
    std::string listTitle = yt ? "YouTube Music" : "Playlist", listNote;
    if (yt)
        for (const auto& q : m_sp.queue) rows.push_back({q.title, q.artist});
    else if (!spot)
        for (const std::string& t : titles) rows.push_back({t, std::string()});
#ifdef SWITCHU_MENU
    if (spot) {
        namespace sw = switchu::switify;
        const sw::BrowsePage pg = m_switify.browsePage();
        listTitle = !pg.title.empty() ? pg.title : std::string("Your library");
        if (!spotifySignedIn()) listNote = m_sp.device;
        else if (pg.state == sw::kBrowseLoading) listNote = "Loading...";
        else if (pg.state == sw::kBrowseError) listNote = !pg.message.empty() ? pg.message : std::string("Spotify didn't answer");
        else if (pg.state == sw::kBrowseIdle) listNote = "A on Play, or reopen this, to load your library";
        if (pg.state == sw::kBrowseReady)
            for (const auto& item : pg.items) rows.push_back({item.name, item.subtitle});
        if (pg.state == sw::kBrowseReady && rows.empty()) listNote = !pg.message.empty() ? pg.message : std::string("Nothing here");
    }
#endif
    textMid(r, m_fPill, fit(m_fPill, listTitle, kMusicListW - 40.f, 0.9f), kMusicListX + 30.f, headingY + dy, ink.withAlpha(a), 0.9f);
    const int songs = static_cast<int>(rows.size());
    if (!listNote.empty())
        textMid(r, m_fBody, fit(m_fBody, listNote, kMusicListW - 10.f, 0.9f), kMusicListX + 10.f, 152.f + dy, ink.withAlpha(0.85f * a), 0.9f);
    if (yt) {
        textMid(r, m_fBody, "Queue", kMusicListX, headingY + 28.f + dy, quiet.withAlpha(a), 0.9f);
        textMid(r, m_fBody, "Playlists", kMusicListX + 164.f, headingY + 28.f + dy, hue(a), 0.82f);
        const std::string browse = "X Browse";
        textMid(r, m_fBody, browse, kMusicListX + kMusicListW - measured(m_fBody, browse).x * 0.85f,
                headingY + 28.f + dy, hue(a), 0.85f);
        if (songs == 0)
            textMid(r, m_fBody, "Queue is empty", kMusicListX + 8.f, listTop + 20.f + dy, quiet.withAlpha(a), 0.9f);
        const std::string queueHint = "Y Remove   R Auto-next: " + std::string(m_sp.autoAdvance ? "On" : "Off");
        textMid(r, m_fBody, queueHint, kMusicListX + kMusicListW * 0.5f, kMusicListBottom - 10.f + dy,
                quiet.withAlpha(0.78f * a), 0.72f);
    }
    const float listHeight = kMusicListBottom - listTop;
    const float want = std::clamp(m_musicRow * rowHeight - listHeight * 0.5f + rowHeight * 0.5f, 0.f,
                                  std::max(0.f, songs * rowHeight - listHeight));
    m_musicListScroll = std::clamp(m_musicListScroll, 0.f, std::max(0.f, songs * rowHeight - listHeight));
    if (!m_musicListManualScroll) m_musicListScroll += (want - m_musicListScroll) * 0.25f;
    r.pushClipRect({kMusicListX - 6.f, listTop + dy, kMusicListW + 12.f, listHeight});
    for (int i = 0; i < songs; ++i) {
        const nxui::Rect row{kMusicListX, listTop + dy + i * rowHeight - m_musicListScroll, kMusicListW, rowHeight - 6.f};
        if (row.y + row.height < listTop + dy || row.y > kMusicListBottom + dy) continue;
        const bool current = yt ? m_sp.active && i == m_sp.queueIndex
                           : spot ? !m_sp.track.empty() && rows[(size_t)i].first == m_sp.track : i == now && m_settings.music;
        const bool chosen = m_musicZone == 2 && m_musicRow == i;
        if (current || chosen) r.drawRoundedRect(row, md ? m_m3.secondaryC.withAlpha((chosen ? 1.f : 0.55f) * a) : nxui::Color(1.f, 1.f, 1.f, (chosen ? 0.12f : 0.06f) * a), 14.f);
        if (chosen) r.drawRoundedRectOutline(row, hue(ring * a), 14.f, 2.f);
        const float cy = row.y + row.height * 0.5f;
        const auto& [title, what] = rows[(size_t)i];
        const bool hasArtist = !what.empty();
        textMid(r, m_fBody, std::to_string(i + 1), row.x + 10.f, cy, quiet.withAlpha(0.7f * a), 0.8f);
        textMid(r, m_fPill, fit(m_fPill, title, row.width - (yt ? 94.f : 80.f), 0.9f), row.x + 36.f, cy - (hasArtist ? 9.f : 0.f),
                current ? hue(a) : ink.withAlpha(a), 0.9f);
        if (hasArtist)
            textMid(r, m_fBody, fit(m_fBody, what, row.width - 80.f, 0.78f),
                    row.x + 36.f, cy + 11.f, quiet.withAlpha(a), 0.78f);
        if (current) // little bars that move with it
            for (int k = 0; k < 3; ++k) {
                const float h = 6.f + 14.f * (playing ? m_viz[(size_t)(4 + k * 9)] : 0.15f);
                r.drawRoundedRect({row.x + row.width - 34.f + k * 8.f, cy + 9.f - h, 5.f, h}, hue(a), 2.f);
            }
        if (yt && !m_sp.queue.empty())
            textMid(r, m_fBody, "×", row.x + row.width - 18.f, cy, chosen ? ink.withAlpha(a) : quiet.withAlpha(0.8f * a), 1.2f);
    }
    r.popClipRect();

    // The music's bars, along the bottom (and their reflection).
    const float baseY = kMusicCard.y + kMusicCard.height - 44.f + dy, left = kMusicCard.x + 40.f;
    const float step = (kMusicCard.width - 80.f) / Audio::kBands, bw = step - 6.f;
    for (int i = 0; i < Audio::kBands; ++i) {
        const float lv = m_viz[(size_t)i];
        const float h = 4.f + 118.f * lv;
        const nxui::Rect b{left + i * step + 3.f, baseY - h, bw, h};
        const nxui::Color col = nxui::Color::lerp(hue(1.f), ink, lv * 0.45f);
        r.drawRoundedRect(b, col.withAlpha((0.55f + 0.45f * lv) * a), std::min(bw * 0.5f, 5.f));
        r.drawRoundedRect({b.x, baseY + 6.f, bw, h * 0.28f}, col.withAlpha(0.14f * a), std::min(bw * 0.5f, 4.f));
    }
}

// The pill's picture: who games start as; add or remove users.
void CardsActivity::openUsers() {
    std::vector<User> users = listUsers();
    app().gpu().waitIdle(); // the last popup's pictures may still be drawing
    m_userPictures.clear();
    std::vector<MenuItem> items;
    for (const User& u : users) {
        auto tex = std::make_unique<nxui::Texture>();
        const nxui::Texture* pic = nullptr;
        if (!u.picture.empty() && tex->loadFromMemory(app().gpu(), app().renderer(), u.picture.data(), u.picture.size(), 96)) {
            pic = tex.get();
            m_userPictures.push_back(std::move(tex));
        }
        const AccountUidLike uid = u.uid;
        const std::string name = u.name;
        MenuItem row = action(name, [this, uid, name]() {
            setUser(uid);
            m_audio.play("toggle_on");
            say(trf("Games start as {user} now.", {name}));
        });
        row.picture = pic;
        row.value = [this, uid]() {
            return uid.uid[0] == m_user.uid[0] && uid.uid[1] == m_user.uid[1] ? std::string("Playing") : std::string();
        };
        items.push_back(std::move(row));
    }
#ifdef SWITCHU_MENU
    items.push_back(friendCodeRow());
    items.push_back(action("Friend list", [this]() { openSocial(); }));
    items.back().detail = "Who's online, what they're playing, their profiles";
    items.push_back(action("Add a friend", [this]() {
        openSocial();
        if (m_social) m_social->showAddFriend();
    }));
#endif
    items.push_back(action("Add a user", [this]() {
#ifdef SWITCHU_MENU
        leave(-1, 0.4f, [this]() { m_launcher.launchUserCreator(); });
#else
        m_audio.pause();
        const Result rc = pselShowUserCreator();
        m_audio.resume();
        if (R_FAILED(rc)) say("Adding users works when CardsNX runs over a game.");
        else openUsers();
#endif
    }));
    if (!users.empty()) {
        items.push_back(action("Remove a user", [this, users]() {
            std::vector<MenuItem> who;
            for (const User& u : users) {
                const AccountUidLike uid = u.uid;
                const std::string name = u.name;
                who.push_back(action(name, [this, uid, name]() {
                    openMenu(trf("Remove {user}?", {name}), {
                        info("Back up their saves first", [] { return std::string(); }),
                        action(trf("Remove {user} from this console", {name}), [this, uid, name]() {
                            std::string error;
                            if (!deleteUser(uid, error)) {
                                say(error);
                                return;
                            }
                            m_audio.play("toggle_off");
                            say(trf("{user} was removed.", {name}));
                            if (uid.uid[0] == m_user.uid[0] && uid.uid[1] == m_user.uid[1]) {
                                const std::vector<User> left = listUsers();
                                setUser(left.empty() ? AccountUidLike{} : left.front().uid);
                            }
                        }, true),
                        action("Cancel", [] {}),
                    });
                }, true));
            }
            who.push_back(action("Cancel", [] {}));
            openMenu("Remove which user?", std::move(who));
        }, true));
    }
    items.push_back(action("Cancel", [] {}));
    openMenu("Who's playing?", std::move(items));
}

void CardsActivity::openNotifications() {
    m_notifRows.clear();
    for (const auto& it : notifications::recent(6))
        m_notifRows.push_back({(it.kind.rfind("discord", 0) == 0 ? "Discord - " : "") + plain(it.title), plain(it.text)});
    notifications::markSeen();
    m_unread = 0;
    m_notifOpen = true;
    m_menuIn = m_settings.motion ? 0.f : 1.f;
    m_audio.play("show_modal");
}

void CardsActivity::say(const std::string& message) {
    m_message = plain(tr(message)); // (split into two lines as it's shown)
    m_messageFor = 4.5f;
    app().requestRedraw();
}

void CardsActivity::press(int zone, int index) {
    m_pressZone = zone;
    m_pressIndex = index;
    m_pressT = 0.f;
}

// ---------------------------------------------------------------- settings

#ifdef SWITCHU_MENU
// One of Nintendo's screens from Settings: HOME starts again behind it, so this is
// where it comes back to.
void CardsActivity::rememberSheet() {
    m_settings.sheetBack = m_sheetSec;
    m_settings.sheetBackRow = m_sheetRow;
    m_settings.save();
}
#endif

namespace {
// Controllers using Bluetooth now (a pair of Joy-Con is two).
int wirelessPads() {
    int n = 0;
    for (int id = HidNpadIdType_No1; id <= HidNpadIdType_No8; ++id) {
        const u32 styles = hidGetNpadStyleSet(static_cast<HidNpadIdType>(id));
        if (styles) n += (styles & HidNpadStyleTag_NpadJoyDual) ? 2 : 1;
    }
    return n;
}
} // namespace

void CardsActivity::buildSettings() {
    auto save = [this]() { m_settings.save(); };
    for (std::string& tab : m_settings.sheetOrder)
        if (tab == "Controllers") tab = "Bluetooth"; // (renamed: it keeps its place)
    m_sheet.clear();

    Section home{"Home", "home", {}};
    MenuItem order = action("Page order", [this]() {
        m_sheetOpen = false;
        openPageOrder(0);
    });
    order.value = [this]() {
        std::string s;
        for (int p : m_settings.pageOrder) s += (s.empty() ? "" : ", ") + pageName(p);
        return s;
    };
    order.detail = "CardsNX opens on the first; ZL / ZR go in this order";
    home.rows.push_back(std::move(order));
    MenuItem shown = action("Pages to show", [this]() {
        m_sheetOpen = false;
        openPageShow();
    });
    shown.value = [this]() {
        std::string s;
        for (int p : m_settings.pageOrder)
            if (!pageHidden(p)) s += (s.empty() ? "" : ", ") + pageName(p);
        return s;
    };
    shown.detail = "Hide a page you don't use: ZL / ZR skip it";
    home.rows.push_back(std::move(shown));
    home.rows.push_back(action("Custom pages", [this]() { m_sheetOpen = false; openCustomPages(); }));
    home.rows.push_back(toggle("Genre pages", [this]() { return m_settings.genrePages; },
        [this, save]() {
            m_settings.genrePages = !m_settings.genrePages;
            save();
            if (m_settings.genrePages) {
                askGenres(); // (the pages come as the genres do)
                say("Genre pages are on: they appear as each game's genre is found.");
            }
            syncGenrePages();
        }, "A page for each genre of your games (Action, RPG...), kept up to date, next to your own pages"));
    home.rows.push_back(choice("Sort games", [this]() { return std::string(kSortNames[m_settings.sort]); },
        [this, save](int d) {
            int at = 0;
            for (int i = 0; i < kSorts; ++i)
                if (kSortCycle[i] == m_settings.sort) at = i;
            sortGames(kSortCycle[(at + d + kSorts) % kSorts]);
            save();
        }, "My Order is how you arranged them (Plus > Rearrange)"));
    home.rows.push_back(toggle("NRO forwarders with the games", [this]() { return m_settings.forwardersOnGames; },
        [this, save]() {
            m_settings.forwardersOnGames = !m_settings.forwardersOnGames;
            save();
            startListRefresh(true); // (read again, then put where they go)
        }, "Installed forwarders on the Games page, as the console's own HOME and SwitchU show them"));
#ifdef SWITCHU_MENU
    home.rows.push_back(toggle("Ask who's playing", [this]() { return m_settings.askUser; },
        [this, save]() { m_settings.askUser = !m_settings.askUser; save(); },
        "Starting a game shows the users first, as Nintendo's HOME does"));
    home.rows.push_back(toggle("Keep homebrew open", [this]() { return m_settings.keepHomebrew; },
        [this, save]() {
            m_settings.keepHomebrew = !m_settings.keepHomebrew;
            save();
            syncHomebrewFlag();
        },
        "HOME leaves an app open to resume, as it does a game (off: HOME closes it)"));
    MenuItem panel = choice("Panel button", [this]() {
        if (m_settings.panelApp == "news") return std::string("News");
        if (m_settings.panelApp.empty()) return std::string("Nothing");
        const Game* card = panelCard();
        return card ? card->name : std::string("An app that's gone");
    }, [this, save](int) {
        m_settings.panelApp = m_settings.panelApp == "news" ? "" : "news";
        m_bottomSel = std::min(m_bottomSel, m_settings.panelApp.empty() ? 2 : 3);
        save();
    });
    panel.detail = "The panel's right button. Any app: + on its card > More… > Put on the panel button";
    home.rows.push_back(std::move(panel));
#endif
    MenuItem scan = action("Look for new software", [this]() {
        if (m_listJob.valid()) {
            say("Already looking...");
            return;
        }
        m_scanBefore.clear();
        for (const auto& page : m_pages)
            for (const Game& g : page) m_scanBefore.push_back(g.id);
        m_scanAsked = true;
        startListRefresh(false);
        say("Looking for new games and apps...");
    });
    scan.detail = "Anything installed, or put on the SD card, that HOME doesn't show yet";
    home.rows.push_back(std::move(scan));
    MenuItem hiddenCards = action("Hidden cards", [this]() { openHiddenCards(); });
    hiddenCards.value = [this]() { return m_settings.hiddenCards.empty() ? std::string() : std::to_string(m_settings.hiddenCards.size()); };
    hiddenCards.detail = "Cards hidden with +: nothing was deleted";
    home.rows.push_back(std::move(hiddenCards));
    home.rows.push_back(action("Reset my order", [this]() {
        for (auto& o : m_settings.order) o.clear();
        m_settings.save();
        auto& homebrew = m_pages[kHomebrew];
        std::stable_sort(homebrew.begin(), homebrew.end(), [](const Game& a, const Game& b) { return a.order < b.order; });
        m_pages[kNintendo] = listSystem();
        sortGames(1, false);
        m_audio.play("toggle_off");
        say("Every page is back in its usual order.");
    }));
    m_sheet.push_back(std::move(home));

    Section look{"Look", "gear", {}};
    look.rows.push_back(choice("Home layout", [this]() { return std::string(layout::name(layout::current(m_settings))); },
        [this](int d) { setLayout(layout::next(layout::current(m_settings), d)); },
        "Cards, Wheel, Grid, Channels or the cross view. Y on HOME changes it too"));
    look.rows.push_back(choice("Style", [this]() { return std::string(kStyleNames[std::clamp(m_settings.style, 0, kStyles - 1)]); },
        [this, save](int d) {
            m_settings.style = (m_settings.style + d + kStyles) % kStyles;
            applyLayout(m3(), halo());
            save();
        }, "Material 3: a rail, big round shapes and the colours of the chosen game"));
    look.rows.push_back(choice("Layout", [this]() { return std::string(halo() ? "Halo" : "Default"); },
        [this, save](int) {
            m_settings.layout = halo() ? 0 : 1;
            applyLayout(m3(), halo());
            save();
        }, "Halo: the chosen game in the middle, the others either side"));
    if (!m3()) look.rows.push_back(choice("Highlight colour", // (Material 3 and Soft: the game's colour)
        [this]() { return std::string(kAccents[std::clamp(m_settings.accent, 0, kAccentCount - 1)].name); },
        [this, save](int d) {
            m_settings.accent = (m_settings.accent + d + kAccentCount) % kAccentCount;
            applyTheme(); // HomeNX's screens in CardsNX too
            save();
        },
        "The ring around what's chosen"));
    // Custom: any colour, from three sliders (moving one picks Custom).
    auto channel = [this, save](const char* name, int Settings::*field) {
        return slider(name, [this, field]() { return m_settings.*field; }, [this, save, field](int v) {
            m_settings.*field = v;
            m_settings.accent = kAccentCount - 1;
            applyTheme();
            save();
        }, "Highlight colour: Custom");
    };
    look.rows.push_back(channel("Custom colour: red", &Settings::accentR));
    look.rows.push_back(channel("Custom colour: green", &Settings::accentG));
    look.rows.push_back(channel("Custom colour: blue", &Settings::accentB));
    look.rows.push_back(choice("Launch animation",
        [this]() { return std::string(kLaunchNames[std::clamp(m_settings.launchStyle, 0, kLaunchStyles - 1)]); },
        [this, save](int d) {
            m_settings.launchStyle = (m_settings.launchStyle + d + kLaunchStyles) % kLaunchStyles;
            save();
        }, "When a game starts"));
    if (!m3()) look.rows.push_back(choice("Glass", [this]() { return std::string(kGlassNames[std::clamp(m_settings.glass, 0, 2)]); },
        [this, save](int d) { m_settings.glass = (m_settings.glass + d + 3) % 3; save(); }, "Buttons, the bar and the panel"));
    look.rows.push_back(toggle("Animations", [this]() { return m_settings.motion; },
        [this, save]() { m_settings.motion = !m_settings.motion; save(); }));
    MenuItem cartridge = action("Game card inserted", [this]() { openGameCardDisplay(); });
    cartridge.value = [this]() { return std::string(kGameCardDisplayNames[std::clamp(m_settings.gameCardDisplay, 0, 3)]); };
    look.rows.push_back(std::move(cartridge));
    MenuItem cartridgeIcons = action("Game card icons", [this]() { openGameCardIcons(); });
    cartridgeIcons.value = [this]() { return std::string(kGameCardIconNames[std::clamp(m_settings.gameCardIcons, 0, 2)]); };
    look.rows.push_back(std::move(cartridgeIcons));
    MenuItem wall = action("Background", [this]() { openWallpapers(); });
    wall.value = [this]() {
        return m_settings.wallpaper.empty() ? std::string("Each game's art") : std::filesystem::path(m_settings.wallpaper).filename().string();
    };
    wall.detail = "One picture behind everything: yours (sdmc:/config/CardsNX/backgrounds) or a screenshot";
    look.rows.push_back(std::move(wall));
    look.rows.push_back(slider("Background softness", [this]() { return m_settings.haze * 100 / 80; },
        [this, save](int v) { m_settings.haze = v * 80 / 100; save(); }, "A haze over the game's art"));
    look.rows.push_back(toggle("Moving background", [this]() { return m_settings.bgMotion; },
        [this, save]() { m_settings.bgMotion = !m_settings.bgMotion; save(); }, "The art drifts slowly"));
    // The bar's extras in one place (four rows of Look before).
    MenuItem bar = action("Status bar", [this, save]() {
        std::vector<MenuItem> items;
        items.push_back(choice("Clock", [this]() { return std::string(m_settings.clock24 ? "24-hour" : "12-hour"); },
            [this, save](int) {
                m_settings.clock24 = !m_settings.clock24;
                m_clock24 = m_settings.clock24;
                refreshStatusNow();
                save();
            }));
        items.push_back(toggle("Free space in the bar", [this]() { return m_settings.showFree; },
            [this, save]() { m_settings.showFree = !m_settings.showFree; save(); }));
        items.push_back(toggle("Temperature in the bar", [this]() { return m_settings.showTemp; },
            [this, save]() { m_settings.showTemp = !m_settings.showTemp; save(); },
            "Red, and a warning, when the Switch gets hot"));
        items.push_back(toggle("Nextendo players", [this]() { return m_settings.players; },
            [this, save]() { m_settings.players = !m_settings.players; save(); }, "Green dots on games played online now"));
        openMenu("Status bar", std::move(items));
    });
    bar.detail = "The clock, free space, temperature and Nextendo players";
    look.rows.push_back(std::move(bar));
#ifdef SWITCHU_MENU
    { // Read when HOME starts (HomeNX's main.cpp): 1920x1080 when docked.
        std::string want;
        std::getline(std::ifstream("sdmc:/config/CardsNX/resolution.txt"), want);
        m_tv1080 = want.rfind("1080", 0) == 0;
    }
    look.rows.push_back(choice("TV resolution", [this]() { return std::string(m_tv1080 ? "1080p" : "720p"); },
        [this](int) {
            m_tv1080 = !m_tv1080;
            std::error_code ec;
            if (m_tv1080) std::ofstream("sdmc:/config/CardsNX/resolution.txt") << "1080";
            else std::filesystem::remove("sdmc:/config/CardsNX/resolution.txt", ec);
            say(m_tv1080 ? "1080p on the TV from the next time HOME opens (handheld stays 720p)."
                         : "720p from the next time HOME opens.");
        }, "Sharper on a TV; 720p is lighter for the console"));
#endif
    m_sheet.push_back(std::move(look));

    // The cross view: its own tab (as the Wii U look has), how it looks and works.
    Section crossTab{"Cross view", "sort", {}};
    crossTab.rows.push_back(toggle("Cross view", [this]() { return m_settings.xmbView; },
        [this]() {
            if (!m_settings.xmbView && m_settings.gridView) toggleGrid();
            setCrossView(!m_settings.xmbView);
        }, "Your pages along the top and their games in a list (Y goes cards, grid, cross)"));
    crossTab.rows.push_back(choice("Style", [this]() {
        return std::string(m_settings.crossStyle == 1 ? "Row (PS4-like)" : "Cross (PSP / PS3-like)");
    }, [this, save](int d) {
        m_settings.crossStyle = (m_settings.crossStyle + d + 2) % 2;
        m_crossListIn = m_settings.motion ? 0.f : 1.f;
        m_rowScroll = static_cast<float>(std::max(0, sel()));
        save();
    }, "Cross: pages along the top, games in a list down. Row: pages as tabs, games in one row of tiles"));
    auto cycle = [this, save](int& field, int count) {
        return [this, save, &field, count](int d) {
            field = (field + d + count) % count;
            save();
        };
    };
    crossTab.rows.push_back(choice("Icon size", [this]() {
        static const char* const names[] = {"Small", "Medium", "Large"};
        return std::string(names[std::clamp(m_settings.crossSize, 0, 2)]);
    }, cycle(m_settings.crossSize, 3), "The games' icons in the list"));
    crossTab.rows.push_back(choice("Under the game", [this]() {
        static const char* const names[] = {"Play time and last played", "Play time", "Last played", "Nothing"};
        return std::string(names[std::clamp(m_settings.crossInfo, 0, 3)]);
    }, cycle(m_settings.crossInfo, 4), "What the chosen game shows under its name"));
    crossTab.rows.push_back(choice("Background", [this]() {
        static const char* const names[] = {"Game's art", "Dimmed", "Dark"};
        return std::string(names[std::clamp(m_settings.crossBg, 0, 2)]);
    }, cycle(m_settings.crossBg, 3), "Behind the list"));
    crossTab.rows.push_back(choice("List position", [this]() {
        return std::string(m_settings.crossPos == 1 ? "Middle" : "Left");
    }, cycle(m_settings.crossPos, 2), "Where the list and the chosen category sit"));
    crossTab.rows.push_back(toggle("Category names", [this]() { return m_settings.crossNames; },
        [this, save]() { m_settings.crossNames = !m_settings.crossNames; save(); }, "Off: only their icons"));
    crossTab.rows.push_back(toggle("System category", [this]() { return m_settings.crossSystemCat; },
        [this, save]() {
            m_settings.crossSystemCat = !m_settings.crossSystemCat;
            if (!m_settings.crossSystemCat) m_crossSystem = false;
            save();
        }, "Settings, Search, Sort, Surprise me and Power as the last category"));
    crossTab.rows.push_back(toggle("+ opens the details", [this]() { return m_settings.crossPlusDetails; },
        [this, save]() { m_settings.crossPlusDetails = !m_settings.crossPlusDetails; save(); },
        "On: + slides out the game's details (art, play time, note, achievements). Off: + opens its options"));
    crossTab.rows.push_back(action("Category icons", [this]() { m_sheetOpen = false; openCategoryIcons(); }));
    crossTab.rows.back().detail = "Your own picture for each category (from config/CardsNX/my-pictures). A game's: + > Appearance… > Icon picture";
    m_sheet.push_back(std::move(crossTab));

    // The grid (SwitchU's Wii U grid of icons): its own tab too.
    Section gridTab{"Grid view", "copy", {}};
    gridTab.rows.push_back(toggle("Grid view", [this]() { return layout::current(m_settings) == layout::Layout::Grid; },
        [this]() {
            const bool on = layout::current(m_settings) == layout::Layout::Grid;
            setLayout(on ? layout::Layout::Cards : layout::Layout::Grid);
        }, "SwitchU's Wii U grid of icons instead of the cards (Y; hold Y to move a game)"));
    gridTab.rows.push_back(choice("Layout", [this]() {
        static const char* const names[] = {"5 x 3 (SwitchU)", "4 x 3", "4 x 2, big icons", "6 x 4, small icons"};
        return std::string(names[std::clamp(m_settings.gridLayout, 0, 3)]);
    }, [this, save](int d) {
        m_settings.gridLayout = (m_settings.gridLayout + d + 4) % 4;
        applyGridLayout();
        wantArt();
        save();
    }, "Columns and rows of icons on each page"));
    gridTab.rows.push_back(toggle("Game name", [this]() { return m_settings.gridPill; },
        [this, save]() { m_settings.gridPill = !m_settings.gridPill; save(); }, "The chosen game's name under the grid"));
    gridTab.rows.push_back(toggle("Page dots", [this]() { return m_settings.gridDots; },
        [this, save]() { m_settings.gridDots = !m_settings.gridDots; save(); }, "Which page of icons you're on"));
    gridTab.rows.push_back(toggle("Favourite stars", [this]() { return m_settings.gridStars; },
        [this, save]() { m_settings.gridStars = !m_settings.gridStars; save(); }, "A star on your favourites' icons"));
    gridTab.rows.push_back(info("Icons", []() { return tr("+ > Appearance… > Icon picture"); }));
    m_sheet.push_back(std::move(gridTab));

    // Wheel and Channels: a tab each, as the grid and the cross view have.
    Section wheelTab{"Wheel", "playlist", {}};
    wheelTab.rows.push_back(toggle("Wheel", [this]() { return layout::current(m_settings) == layout::Layout::Wheel; },
        [this]() {
            const bool on = layout::current(m_settings) == layout::Layout::Wheel;
            setLayout(on ? layout::Layout::Cards : layout::Layout::Wheel);
        }, "Your games in a list down the side, the chosen one's cover large beside it"));
    wheelTab.rows.push_back(choice("Side", [this]() { return std::string(m_settings.wheelLeft ? "Left" : "Right"); },
        [this, save](int) {
            m_settings.wheelLeft = !m_settings.wheelLeft;
            m_pageDir = 0;
            m_pageIn = m_settings.motion ? 0.f : 1.f; // (it fades in on its new side)
            save();
        }, "Which side the list goes; the cover takes the other"));
    wheelTab.rows.push_back(choice("Row size", [this]() {
        static const char* const names[] = {"Small", "Medium", "Large"};
        return std::string(names[std::clamp(m_settings.wheelSize, 0, 2)]);
    }, [this, save](int d) {
        m_settings.wheelSize = (m_settings.wheelSize + d + 3) % 3;
        m_pageDir = 0;
        m_pageIn = m_settings.motion ? 0.f : 1.f;
        save();
    }, "Smaller rows show more games at once"));
    m_sheet.push_back(std::move(wheelTab));

    Section channelTab{"Channels", "news", {}};
    channelTab.rows.push_back(toggle("Channels", [this]() { return layout::current(m_settings) == layout::Layout::Channels; },
        [this]() {
            const bool on = layout::current(m_settings) == layout::Layout::Channels;
            setLayout(on ? layout::Layout::Cards : layout::Layout::Channels);
        }, "Wide rounded tiles, a page of them at a time"));
    channelTab.rows.push_back(choice("Tiles", [this]() {
        return std::string(m_settings.channelTiles == 1 ? "3 x 2, bigger" : "4 x 3");
    }, [this, save](int) {
        m_settings.channelTiles = 1 - m_settings.channelTiles;
        if (channelsOn()) applyGridLayout();
        wantArt();
        save();
    }, "How many channels on each page"));
    channelTab.rows.push_back(choice("Tile picture", [this]() {
        return std::string(m_settings.channelArt == 1 ? "Icon" : "Background");
    }, [this, save](int) {
        m_settings.channelArt = 1 - m_settings.channelArt;
        wantArt();
        save();
    }, "Background: each game's own wide picture (its icon until it's found). Icon: the console's icon"));
    channelTab.rows.push_back(toggle("Channel screen", [this]() { return m_settings.channelScreen; },
        [this, save]() { m_settings.channelScreen = !m_settings.channelScreen; save(); },
        "On: A opens the channel (its picture large, Play and Back; L / R the next one). Off: A starts it"));
    channelTab.rows.push_back(toggle("Spinning disc", [this]() { return m_settings.channelDisc; },
        [this, save]() { m_settings.channelDisc = !m_settings.channelDisc; save(); }, "On the channel screen, for games"));
    channelTab.rows.push_back(toggle("Every channel's name", [this]() { return m_settings.channelNames; },
        [this, save]() { m_settings.channelNames = !m_settings.channelNames; save(); }, "Off: only the chosen one's"));
    m_sheet.push_back(std::move(channelTab));

    // The lock screen: its own tab (HomeNX's lock screen shares the password and the picture).
    Section lockTab{"Lock screen", "moon", {}};
    lockTab.rows.push_back(toggle("Lock screen", [this]() { return m_settings.lockScreen; },
        [this, save]() { m_settings.lockScreen = !m_settings.lockScreen; save(); },
        "The time and date when the console starts or wakes"));
    lockTab.rows.push_back(toggle("Music on the lock screen", [this]() { return m_settings.lockMusic; },
        [this, save]() {
            m_settings.lockMusic = !m_settings.lockMusic;
            save();
            if (m_locked) { // right now: what the setting says, not what it said
                if (m_settings.lockMusic) {
                    m_musicPausedForLock = false;
                    m_audio.resume();
                    if (m_switubePausedForLock) switubeDo(Switube::Cmd::Resume);
                    m_switubePausedForLock = false;
                    m_switubePausePendingForLock = false;
                } else {
                    m_audio.pause();
                    m_musicPausedForLock = true;
#ifdef SWITCHU_MENU
                    m_switubePausePendingForLock = true;
                    m_switube.start();
                    m_switube.setWatching(true);
                    m_spWatch = true;
#endif
                }
            }
        },
        "Keep the menu's music playing while the lock screen shows (off: it pauses)"));
    // Locked and ignored for a while: the console goes to standby on its own
    // (updateLock), waking back here.
#ifdef SWITCHU_MENU
    m_pwSet = switchu::lockpw::isSet();
    MenuItem password = action("Password", [this]() { startPasswordSetup(); });
    password.value = [this]() { return std::string(m_pwSet ? "On (A makes a new one)" : "Off"); };
    password.detail = "4 to 8 D-pad presses before HOME opens. You make it on the lock screen";
    lockTab.rows.push_back(std::move(password));
    MenuItem passwordOff = action("Turn off the password", [this]() {
        if (!m_pwSet) {
            say("There's no password.");
            return;
        }
        switchu::lockpw::save(std::string());
        m_pwSet = false;
        m_audio.play("toggle_off");
        say("The lock screen has no password now.");
    });
    passwordOff.detail = "Forgot it? Delete config/HomeNX/lock_password on a computer";
    lockTab.rows.push_back(std::move(passwordOff));
#endif
    m_lockPicture = switchu::lockpicture::get();
    MenuItem lockPicture = action("Picture", [this]() { openWallpapers(true); });
    lockPicture.value = [this]() {
        if (m_lockPicture.empty()) return std::string("Frosted HOME");
        if (m_lockPicture.find("/Nintendo/Album/") != std::string::npos) return std::string("Screenshot");
        return std::filesystem::path(m_lockPicture).stem().string();
    };
    lockPicture.detail = "One of yours or a screenshot, sharp behind the clock";
    lockTab.rows.push_back(std::move(lockPicture));
    MenuItem pool = action("Choose wallpapers to shuffle", [this]() { openGallery(4); });
    m_lockPlaylist = switchu::lockpicture::playlist();
    m_lockRotate = switchu::lockpicture::rotationEnabled();
    pool.value = [this]() { return trf("{n} selected", {std::to_string(m_lockPlaylist.size())}); };
    pool.detail = "Choose any number of your pictures and screenshots";
    lockTab.rows.push_back(std::move(pool));
    lockTab.rows.push_back(toggle("New wallpaper each time you lock", [this]() { return m_lockRotate; },
        [this]() {
            m_lockRotate = !m_lockRotate;
            switchu::lockpicture::setRotation(m_lockRotate);
        },
        "Rotates your selected pictures, avoiding the previous one"));
    lockTab.rows.push_back(toggle("Show the playing game", [this]() { return m_settings.lockGameTitle; },
        [this, save]() { m_settings.lockGameTitle = !m_settings.lockGameTitle; save(); },
        "Its title picture and name, on the lock screen"));
    lockTab.rows.push_back(toggle("Playing game background", [this]() { return m_settings.lockGameBanner; },
        [this, save]() { m_settings.lockGameBanner = !m_settings.lockGameBanner; save(); },
        "Behind the clock: the open game's HOME background"));
    m_sheet.push_back(std::move(lockTab));

    Section sound{"Sound", "music", {}};
#ifdef SWITCHU_MENU
    // The music player's source: HOME's songs, Spotify (Switify, homenx) or YouTube Music (Switube, CardsNX).
    sound.rows.push_back(choice("Music player", [this]() {
            return std::string(m_settings.switube ? "YouTube Music" : m_settings.spotify ? "Spotify (Switify)" : "HOME music");
        },
        [this, save](int d) {
            const int now = m_settings.switube ? 2 : m_settings.spotify ? 1 : 0;
            const int next = (now + (d < 0 ? 2 : 1)) % 3;
            if (now == 1 && next != 1 && m_switify.nowPlaying().playing)
                m_switify.send(switchu::switify::IpcCommand::Pause); // one at a time
            if (now == 2 && next != 2 && m_yt.playing) m_switube.command(Switube::Cmd::Pause);
            m_settings.spotify = next == 1;
            m_settings.switube = next == 2;
            m_sp = {}; // (the other source's song isn't shown)
            m_audio.setMusic(homeMusic(), m_settings.musicVolume);
            save();
        }, "Spotify: played by the console through Switify (Premium; sign in once in the Switify app). "
           "YouTube Music: downloads can keep playing while you play a game"));
    sound.rows.push_back(action("Browse YouTube Music", [this, save]() {
        if (m_settings.spotify && m_switify.nowPlaying().playing) m_switify.send(switchu::switify::IpcCommand::Pause);
        m_settings.spotify = false;
        m_settings.switube = true;
        m_audio.setMusic(homeMusic(), m_settings.musicVolume);
        save();
        m_sheetOpen = false;
        openSwitubeBrowse(true);
    }));
    sound.rows.push_back(action("Downloads", [this, save]() {
        if (m_settings.spotify && m_switify.nowPlaying().playing) m_switify.send(switchu::switify::IpcCommand::Pause);
        m_settings.spotify = false;
        m_settings.switube = true;
        m_audio.setMusic(homeMusic(), m_settings.musicVolume);
        save();
        m_sheetOpen = false;
        openSwitubeBrowse(false);
    }));
#endif
    sound.rows.push_back(toggle("Music", [this]() { return m_settings.music; }, [this, save]() {
        m_settings.music = !m_settings.music;
        m_audio.setMusic(homeMusic(), m_settings.musicVolume);
        save();
    }, "HomeNX's HOME music"));
    sound.rows.push_back(action("Your music", [this]() { m_sheetOpen = false; openMusicManager(); }));
    sound.rows.back().value = [this]() {
        return trf("{n} songs", {std::to_string(m_audio.allTracks().size() - std::min(m_audio.allTracks().size(), m_settings.musicOff.size()))});
    };
    sound.rows.back().detail = "Put MP3, OGG or WAV files in the music folder on the SD card (folders inside are fine)";
    sound.rows.push_back(choice("Playlist", [this]() {
        return m_settings.playlist.empty() ? tr("All songs") : m_settings.playlist;
    }, [this, save](int d) {
        std::vector<std::string> names{""};
        for (const auto& [name, songs] : m_settings.playlists) names.push_back(name);
        auto it = std::find(names.begin(), names.end(), m_settings.playlist);
        const int at = it == names.end() ? 0 : static_cast<int>(it - names.begin());
        m_settings.playlist = names[(size_t)((at + d + static_cast<int>(names.size())) % static_cast<int>(names.size()))];
        applyMusicList();
        save();
    }, "What HOME plays: all your songs, or one of your playlists"));
    sound.rows.push_back(action("Playlists", [this]() { m_sheetOpen = false; openPlaylists(); }));
    sound.rows.back().detail = "Make lists of songs (a game's music, your favourites) and pick one to play";
    sound.rows.push_back(action("Look for new music", [this]() {
        m_audio.rescan();
        say("Looking in the music folder for new songs...");
    }));
    sound.rows.back().detail = "After copying songs to the SD card: no restart needed";
    sound.rows.push_back(slider("Music volume", [this]() { return m_settings.musicVolume; }, [this, save](int v) {
        m_settings.musicVolume = v;
        m_audio.setMusic(homeMusic(), v);
        save();
    }));
    sound.rows.push_back(toggle("Shuffle", [this]() { return m_settings.shuffle; }, [this, save]() {
        m_settings.shuffle = !m_settings.shuffle;
        m_audio.setShuffle(m_settings.shuffle);
        save();
    }));
    sound.rows.push_back(toggle("Repeat song", [this]() { return m_settings.repeat; }, [this, save]() {
        m_settings.repeat = !m_settings.repeat;
        m_audio.setRepeat(m_settings.repeat);
        save();
    }, "Play the same song again"));
#ifdef SWITCHU_MENU
    sound.rows.push_back(toggle("Music in games", [this]() { return m_settings.musicInGames; }, [this, save]() {
        m_settings.musicInGames = !m_settings.musicInGames;
        save();
    }, "YouTube Music keeps playing when a game starts"));
#endif
    sound.rows.push_back(toggle("Sounds", [this]() { return m_settings.sounds; }, [this, save]() {
        m_settings.sounds = !m_settings.sounds;
        m_audio.setSounds(m_settings.sounds, m_settings.soundVolume);
        save();
    }, "Moving, choosing and opening things"));
    sound.rows.push_back(slider("Sound volume", [this]() { return m_settings.soundVolume; }, [this, save](int v) {
        m_settings.soundVolume = v;
        m_audio.setSounds(m_settings.sounds, v);
        save();
    }));
    m_sheet.push_back(std::move(sound));

    Section notices{"Notifications", "news", {}};
    notices.rows.push_back(toggle("Notification cards", [this]() { return m_settings.notificationCards; },
        [this, save]() {
            m_settings.notificationCards = !m_settings.notificationCards;
            save();
#ifdef SWITCHU_MENU
            syncPopupsFlag();
#endif
        }, "Battery and controllers"));
    // (Achievements are off for now, 2026-11-14: their rows come back with them.)
    m_sheet.push_back(std::move(notices));
    Section storage{"Storage", "copy", {}};
    storage.rows.push_back(info("Console memory", [this]() { return m_storageSummary[0]; }));
    storage.rows.push_back(info("microSD card", [this]() { return m_storageSummary[1]; }));
    storage.rows.push_back(action("Move software between console and microSD", [this]() { openStorage(); }));
    storage.rows.back().detail = "Move installed game data; save data stays on the console";
    storage.rows.push_back(action("Delete save data", [this]() { openSaveData(); }));
    storage.rows.back().detail = "A game's saved progress, for good. Back it up first (JKSV)";
    m_sheet.push_back(std::move(storage));
    // The console's own settings.
    Section net{"Internet", "wifi", {}};
    net.rows.push_back(toggle("Wi-Fi", [this]() { return m_quick.wifi; }, [this]() {
        if (setWifi(!m_quick.wifi)) m_quick.wifi = !m_quick.wifi;
    }));
#ifdef SWITCHU_MENU
    MenuItem network = action("Network", [this]() {
        rememberSheet();
        m_sheetOpen = false;
        leave(-1, 0.75f, [this]() {
            m_discord.beginShutdown();
            m_launcher.launchNetConnect();
        });
    });
    network.detail = "Choose another in Nintendo's Internet settings";
#else
    MenuItem network = info("Network", nullptr);
#endif
    network.value = [this]() { return m_console.network.empty() ? std::string("Not connected") : m_console.network; };
    net.rows.push_back(std::move(network));
    net.rows.push_back(info("IP address", [this]() { return m_console.ip.empty() ? std::string("None") : m_console.ip; }));
    MenuItem netTest = action("Connection test", [this]() { startConnectionTest(); });
    netTest.value = [this]() { return netTestText(0); };
    netTest.detail = "Ping, download and upload speed";
    net.rows.push_back(std::move(netTest));
    static const char* const kNetRows[] = {"", "Ping", "Download", "Upload", "Signal", "Connection to the internet", "NAT type"};
    for (int row : {5, 4, 1, 2, 3, 6})
        net.rows.push_back(info(kNetRows[row], [this, row]() { return netTestText(row); }));
#ifdef SWITCHU_MENU
    net.rows.push_back(friendCodeRow());
    net.rows.push_back(action("Add a friend", [this]() {
        m_sheetOpen = false;
        openSocial();
        if (m_social) m_social->showAddFriend();
    }));
    // Discord: the game you're playing on your profile (HOME's daemon shows it during games). Hidden
    // while the daemon's side is off (it crashed HOME, 2026-11-28).
    net.rows.push_back(toggle("Show what I'm playing on Discord", []() {
            std::ifstream f("sdmc:/config/CardsNX/presence.json");
            std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            return text.find("\"enabled\":true") != std::string::npos;
        }, [this]() {
            std::ifstream f("sdmc:/config/CardsNX/presence.json");
            std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            f.close();
            const bool on = text.find("\"enabled\":true") == std::string::npos;
            std::ofstream("sdmc:/config/CardsNX/presence.json", std::ios::trunc) << (on ? "{\"enabled\":true}\n" : "{\"enabled\":false}\n");
            if (on) say("Your Discord profile shows the game you're playing (with your HomeNX Discord account).");
        }, "The game, its icon and how long, while you play. Discord's rules don't allow it: your account, your risk"));
    // The companion web app: this Switch on your phone, served on the LAN by HOME's daemon.
    net.rows.push_back(toggle("Companion app", []() { return companionOn(); }, [this]() {
        const bool on = !companionOn();
        setCompanion(on);
        if (on) openCompanionQr();
    }, "Your Switch on your phone, on the same Wi-Fi: what's playing, the battery and your games"));
    net.rows.push_back(action("Pair a phone", [this]() {
        setCompanion(true);
        openCompanionQr();
    }));
#endif
    m_sheet.push_back(std::move(net));

    Section pads{"Bluetooth", "bluetooth", {}};
    pads.rows.push_back(toggle("Bluetooth", [this]() { return m_quick.bluetooth; }, [this]() { flipBluetooth(); },
                               "Controllers, headphones and speakers"));
    refreshAudioName();
    MenuItem audio = action("Headphones and speakers", [this]() { openAudioDevices(); });
    audio.value = [this]() { return m_btAudioName; };
    audio.detail = "One at a time; up to two controllers while one is connected";
    pads.rows.push_back(std::move(audio));
    MenuItem audioPair = action("Pair headphones or a speaker", [this]() { startAudioScan(); });
    audioPair.value = [this]() {
        return m_btScanLeft > 0.f ? trf("Looking... {n} s", {std::to_string(static_cast<int>(m_btScanLeft + 0.99f))}) : std::string();
    };
    audioPair.detail = "Put them in pairing mode first";
    pads.rows.push_back(std::move(audioPair));
#ifdef SWITCHU_MENU
    MenuItem pair = action("Pair a controller", [this]() {
        startPairing();
        if (m_pairing) openTask(Task::Pairing);
    });
    pair.value = [this]() {
        return m_pairing ? trf("Looking... {n} s", {std::to_string(static_cast<int>(m_pairingLeft + 0.99f))}) : std::string();
    };
    pair.detail = "Then hold the SYNC button on the controller";
    pads.rows.push_back(std::move(pair));
#endif
    MenuItem find = action("Find controllers", [this]() { findControllersNow(); });
    find.detail = "Every controller rumbles three times";
    find.value = []() { return trf("{n} connected", {std::to_string(wirelessPads())}); };
    pads.rows.push_back(std::move(find));
#ifdef SWITCHU_MENU
    MenuItem padTest = action("Test buttons and sticks", [this]() { openPadTest(); });
    padTest.detail = "Sticks, buttons and the touch screen";
    pads.rows.push_back(std::move(padTest));
    auto nintendo = [this](void (AppletLauncher::*open)()) -> std::function<void()> {
        return [this, open]() {
            rememberSheet();
            m_sheetOpen = false;
            leave(-1, 0.75f, [this, open]() {
                m_discord.beginShutdown();
                (m_launcher.*open)();
            });
        };
    };
    MenuItem grip = action("Change grip/order", nintendo(&AppletLauncher::launchControllerPairing));
    MenuItem remap = action("Button mapping", nintendo(&AppletLauncher::launchControllerRemapping));
#else
    auto nintendo = [this](const char* what) -> std::function<void()> {
        return [this, what]() {
            m_audio.pause();
            std::string error;
            if (!openSystem(what, m_user, error)) say(error);
            m_audio.resume();
        };
    };
    MenuItem grip = action("Pair, grip and order", nintendo("controllers"));
    MenuItem remap = action("Button mapping", nintendo("remap"));
#endif
    grip.detail = remap.detail = "Nintendo's screen";
    pads.rows.push_back(std::move(grip));
    pads.rows.push_back(std::move(remap));
    pads.rows.push_back(slider("Vibration", [this]() { return static_cast<int>(m_console.vibration * 100.f + 0.5f); },
        [this](int v) {
            m_console.vibration = static_cast<float>(v) / 100.f;
            writeConsoleSettings(m_console);
        }));
    pads.rows.push_back(toggle("Pro Controller over USB", [this]() { return m_console.proWired; }, [this]() {
        m_console.proWired = !m_console.proWired;
        writeConsoleSettings(m_console);
    }, "Wired when it's plugged in"));
    m_sheet.push_back(std::move(pads));

    Section console{"Console", "power", {}};
    MenuItem mtp = action("Connect to a computer", [this]() {
        if (!m_mtp.on()) flipMtp();
        openTask(Task::Mtp);
    });
    mtp.value = [this]() {
        switch (m_mtp.state()) {
            case Mtp::State::Waiting: return tr("On: plug in a USB cable");
            case Mtp::State::Connected: return tr("Connected");
            case Mtp::State::Failed: return tr("Didn't start");
            default: return std::string();
        }
    };
    mtp.detail = "USB file transfer (MTP): plug the Switch in, then copy files";
    console.rows.push_back(std::move(mtp));
    MenuItem sdTest = action("Test the SD card", [this]() {
        if (m_sdTestResult.empty()) startSdTest();
        openTask(Task::SdTest);
    });
    sdTest.value = [this]() {
        if (m_sdTestJob.valid()) return trf("Testing {n}%", {std::to_string(m_sdTestPct.load())});
        return m_sdTestResult;
    };
    sdTest.detail = "How fast it writes and reads: a slow card makes HOME lag";
    console.rows.push_back(std::move(sdTest));
    console.rows.push_back(choice("Language", [this]() {
        for (const auto& [tag, name] : languages())
            if (tag == m_settings.language) return name;
        return tr("Same as the console");
    }, [this](int d) {
        const auto all = languages();
        const int n = static_cast<int>(all.size()) + 1; // the console's, then each
        int at = 0;
        for (int i = 0; i + 1 < n; ++i)
            if (all[i].first == m_settings.language) at = i + 1;
        at = (at + d + n) % n;
        m_settings.language = at == 0 ? std::string() : all[at - 1].first;
        setLanguage(m_settings.language);
        m_settings.save();
    }, "CardsNX's words. Same as the console: the one in System Settings"));
#ifdef SWITCHU_MENU
    // Changed by the daemon, as HomeNX's Settings does it: HOME's own changes didn't stick.
    m_autoClock = autoClock();
    console.rows.push_back(toggle("Set the time automatically", [this]() { return m_autoClock; }, [this]() {
        if (R_SUCCEEDED(switchu::menu::smi_cmd::setInternetTimeSync(!m_autoClock))) {
            m_autoClock = !m_autoClock;
            refreshStatusNow();
        } else say("That didn't change.");
    }, "From the internet. Changing the time below turns this off"));
    auto shiftClock = [this](long long by) {
        if (m_autoClock) { // changing it by hand is turning that off
            if (R_FAILED(switchu::menu::smi_cmd::setInternetTimeSync(false))) {
                say("The clock didn't change.");
                return;
            }
            m_autoClock = false;
        }
        u64 clock = 0; // (time() still counts from the old clock, if it's just been set)
        if (R_FAILED(timeGetCurrentTime(TimeType_UserSystemClock, &clock))) clock = static_cast<u64>(std::time(nullptr));
        TimeCalendarTime t{};
        TimeCalendarAdditionalInfo info{};
        if (R_SUCCEEDED(timeToCalendarTimeWithMyRule(static_cast<u64>(static_cast<long long>(clock) + by), &t, &info))) {
            const switchu::smi::ManualDateTimeArgs when{t.year, t.month, t.day, t.hour, t.minute};
            if (R_SUCCEEDED(switchu::menu::smi_cmd::setManualDateTime(when))) {
                __libnx_init_time(); // HOME's clock and these rows count from this: they show the new time now
                refreshStatusNow();
                return;
            }
        }
        say("The clock didn't change.");
    };
    auto now = []() {
        TimeCalendarTime t{};
        TimeCalendarAdditionalInfo info{};
        timeToCalendarTimeWithMyRule(static_cast<u64>(std::time(nullptr)), &t, &info);
        return t;
    };
    static const char* const kMonthNames[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    console.rows.push_back(choice("Date", [now]() {
        const TimeCalendarTime t = now();
        return std::to_string(t.day) + " " + kMonthNames[(t.month + 11) % 12] + " " + std::to_string(t.year);
    }, [shiftClock](int d) { shiftClock(d * 86400LL); }));
    console.rows.push_back(choice("Hour", [now]() {
        const TimeCalendarTime t = now();
        return (t.hour < 10 ? "0" : "") + std::to_string(t.hour);
    }, [shiftClock](int d) { shiftClock(d * 3600LL); }));
    console.rows.push_back(choice("Minute", [now]() {
        const TimeCalendarTime t = now();
        return (t.minute < 10 ? "0" : "") + std::to_string(t.minute);
    }, [shiftClock](int d) { shiftClock(d * 60LL); }));
#endif
    m_darkTheme = darkTheme();
    console.rows.push_back(choice("Theme", [this]() { return std::string(m_darkTheme ? "Basic Black" : "Basic White"); },
        [this](int) {
            if (setDarkTheme(!m_darkTheme)) m_darkTheme = !m_darkTheme;
            else say("That didn't change.");
        }, "Nintendo's screens: the keyboard, the eShop, the Album and the rest"));
    static const char* const kTvResolutions[] = {"Automatic", "1080p", "720p", "480p"};
    m_tvResolution = tvResolution();
    console.rows.push_back(choice("Console's TV output", [this]() { return std::string(kTvResolutions[m_tvResolution]); },
        [this](int d) {
            const int next = (m_tvResolution + d + 4) % 4;
            if (setTvResolution(next)) m_tvResolution = next;
            else say("That didn't change.");
        }, "For games too (HOME's own: Look > TV resolution). Takes effect after a restart"));
    static const char* const kHandheldSleep[] = {"1 minute", "3 minutes", "5 minutes", "10 minutes", "30 minutes", "Never"};
    static const char* const kTvSleep[] = {"1 hour", "2 hours", "3 hours", "6 hours", "12 hours", "Never"};
    console.rows.push_back(choice("Sleep in handheld", [this]() { return std::string(kHandheldSleep[m_console.handheldSleep]); },
        [this](int d) {
            m_console.handheldSleep = (m_console.handheldSleep + d + 6) % 6;
            writeConsoleSettings(m_console);
        }, "After this long with nothing pressed"));
    console.rows.push_back(choice("Sleep on the TV", [this]() { return std::string(kTvSleep[m_console.tvSleep]); },
        [this](int d) {
            m_console.tvSleep = (m_console.tvSleep + d + 6) % 6;
            writeConsoleSettings(m_console);
        }));
    console.rows.push_back(toggle("Auto-brightness", [this]() { return m_console.autoBrightness; }, [this]() {
        m_console.autoBrightness = !m_console.autoBrightness;
        writeConsoleSettings(m_console);
    }, "In handheld it follows the room's light"));
    m_sheet.push_back(std::move(console));

    Section pictures{"Pictures", "tag", {}};
    pictures.rows.push_back(choice("Card pictures",
        [this]() { return std::string(m_settings.boxArt ? "Box covers" : "eShop banners"); },
        [this, save](int) {
            m_settings.boxArt = !m_settings.boxArt;
            m_boxArt = m_settings.boxArt;
            save();
            forgetAllArt();
        }));
    pictures.rows.push_back(toggle("Title pictures", [this]() { return m_settings.titlePics; }, [this, save]() {
        m_settings.titlePics = !m_settings.titlePics;
        m_titleArt = m_settings.titlePics;
        save();
        for (auto& [id, a] : m_art) { // the icons again, the other kind
            a.icon.reset();
            a.iconAsked = false;
        }
        wantArt();
    }, "The game's own picture, no background (SteamGridDB)"));
    MenuItem keep = action("Save every picture now", [this]() { saveAllPictures(); });
    keep.value = [this]() {
        if (m_saveAllJob.valid() && m_saveAllJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return trf("Saving {n} of {total}", {std::to_string(m_saveAllDone.load()), std::to_string(m_saveAllTotal.load())});
        return m_saveAllTotal > 0 ? std::string("All saved") : std::string();
    };
    keep.detail = "Every game's, on the SD card for good: one taken down later stays";
    pictures.rows.push_back(std::move(keep));
    MenuItem again = action("Download all pictures again", [this]() {
        forgetAllArt();
        say("Pictures will download again.");
    });
    again.detail = "One that's gone online since keeps the old picture";
    pictures.rows.push_back(std::move(again));
    MenuItem sgdb = action("SteamGridDB key", [this]() {
        askText("SteamGridDB API key", "steamgriddb.com > Preferences > API", m_key, 64, [this](const std::string& text) {
            std::string k;
            for (char c : text)
                if (!std::isspace(static_cast<unsigned char>(c))) k += c;
            {
                std::lock_guard<std::mutex> lk(m_mu); // the workers copy it with each picture
                m_key = k;
            }
            setSteamGridDbKey(k);
            if (k.empty()) {
                say("SteamGridDB key removed.");
                return;
            }
            say("Checking the key with SteamGridDB...");
            if (!m_keyCheckJob.valid())
                m_keyCheckJob = std::async(std::launch::async, [k]() {
                    offScreenCore();
                    const long status = steamGridDbCheck(k);
                    threadDone();
                    return status;
                });
        });
    });
    sgdb.value = [this]() { return m_key.empty() ? std::string("None") : std::string("Set"); };
    sgdb.detail = "Free at steamgriddb.com (Preferences > API): better covers and backgrounds, and the pickers";
    pictures.rows.push_back(std::move(sgdb));
    m_sheet.push_back(std::move(pictures));

    Section updates{"Updates", "sort", {}};
#ifdef SWITCHU_MENU
    m_updateInstalled = switchu::manager::ReleaseUpdater::installedVersion(); // (a file: not every frame)
    updates.rows.push_back(info("Installed", [this]() { return m_updateInstalled; }));
#else
    updates.rows.push_back(info("CardsNX", []() { return std::string(HOMENX_BUILD); }));
#endif
    MenuItem upd = action("HomeNX updates", [this]() {
#ifdef SWITCHU_MENU
        if (static_cast<Update>(m_update.load()) == Update::Idle) runUpdate();
        openTask(Task::Update);
#else
        runUpdate();
#endif
    });
    upd.value = [this]() { return updateRowLabel(); };
    upd.detail = "Downloads the newest HomeNX and CardsNX";
    updates.rows.push_back(std::move(upd));
    MenuItem log = action("Update log", [this]() { openUpdateLog(); });
    log.detail = "What changed in each update";
    updates.rows.push_back(std::move(log));
    MenuItem hb = action("Homebrew updates", [this]() {
        m_sheetOpen = false;
        openHomebrewUpdates();
    });
    hb.value = [this]() {
        if (m_updatesJob.valid()) return std::string("Checking...");
        int n = 0;
        for (Page p : {kHomebrew, kMedia}) for (const Game& g : m_pages[p]) n += nroUpdate(g) ? 1 : 0;
        return n ? trf("{n} to update", {std::to_string(n)}) : std::string("Up to date");
    };
    hb.detail = "Newer versions of your .nro apps";
    updates.rows.push_back(std::move(hb));
    updates.rows.push_back(action("Home style (NXToggle)", [this]() {
        std::error_code ec;
        if (!std::filesystem::exists(kToggle, ec)) {
            say("NXToggle isn't there yet: restart the console once.");
            return;
        }
        openNro(kToggle);
    }));
    m_sheet.push_back(std::move(updates));

    Section about{"About", "dots", {}};
    about.rows.push_back(info("CardsNX", []() { return std::string(HOMENX_BUILD); }));
    about.rows.push_back(info("System version", [this]() { return m_console.firmware.empty() ? std::string("-") : m_console.firmware; }));
    about.rows.push_back(info("Atmosphere", [this]() { return m_console.atmosphere.empty() ? std::string("-") : m_console.atmosphere; }));
    about.rows.push_back(info("Games", [this]() { return std::to_string(m_pages[kGames].size()); }));
    about.rows.push_back(info("Homebrew", [this]() { return std::to_string(m_pages[kHomebrew].size()); }));
    about.rows.push_back(info("Free on the SD card", [this]() { return m_free; }));
    about.rows.push_back(info("Terms, privacy, licenses", []() { return std::string("homenx.pages.dev/legal"); }));
    MenuItem report = action("Make a bug report", [this]() { openBugReport(); });
    report.detail = "The logs go to the HomeNX Discord's #log-reports, with your note";
    about.rows.push_back(std::move(report));
    about.rows.push_back(action("Show the intro again", [this]() {
        m_sheetOpen = false;
        m_introOpen = true;
        m_introPage = 0;
        m_introIn = m_settings.motion ? 0.f : 1.f;
        m_introRows.clear();
        enterIntroStep();
        m_audio.play("show_modal");
    }));
    MenuItem tabs = action("Settings tab order", [this]() {
        m_sheetOpen = false;
        openSheetOrder();
    });
    tabs.detail = "The tabs on the left of Settings, in the order you like";
    about.rows.push_back(std::move(tabs));
    about.rows.push_back(action("Backups", [this]() { m_sheetOpen = false; openBackups(); }));
    about.rows.back().detail = "Your settings, pages, order and favourites: kept weekly (5 kept), or now; put one back";
    about.rows.push_back(toggle("Performance log", [this]() { return m_settings.perfLog; }, [this]() {
        m_settings.perfLog = !m_settings.perfLog;
        m_settings.save();
    }, "config/CardsNX/perf.log: slow frames and start-up times"));
#ifndef SWITCHU_MENU
    about.rows.push_back(action("Close CardsNX", [this]() {
        m_settings.save();
        app().requestExit();
    }));
#endif
    m_sheet.push_back(std::move(about));
    // Fewer tabs: these go at the end of another's rows.
    auto heading = [](const char* name) {
        MenuItem row;
        row.kind = MenuItem::Header;
        row.label = name;
        return row;
    };
    auto fold = [this, &heading](const char* from, const char* into) {
        const auto named = [this](const char* name) {
            return std::find_if(m_sheet.begin(), m_sheet.end(), [name](const Section& s) { return s.name == name; });
        };
        const auto source = named(from);
        const auto target = named(into);
        if (source == m_sheet.end() || target == m_sheet.end()) return;
        target->rows.push_back(heading(from));
        for (MenuItem& row : source->rows) target->rows.push_back(std::move(row));
        m_sheet.erase(source);
    };
    fold("Notifications", "Home");
    fold("Pictures", "Look");
    fold("About", "Updates");
    // Groups inside the tabs, so a long list reads easily: the rows that start each one
    // (two for a group whose first row only HOME or only the homebrew version has).
    static const std::pair<const char*, const char*> kGroups[] = {
        {"Page order", "Pages"}, {"Ask who's playing", "Software"}, {"Look for new software", "Software"},
        {"Highlight colour", "Style"}, {"Game card inserted", "Game cards"}, {"Background", "Wallpaper"}, {"Clock", "Top bar"}, {"TV resolution", "TV"},
        {"Password", "Security"}, {"Picture", "Wallpaper"}, {"Show the playing game", "Playing game"},
        {"Music", "Background music"}, {"Sounds", "Menu sounds"},
        {"Wi-Fi", "Connection"}, {"Friend code", "Friends"},
        {"Headphones and speakers", "Audio devices"}, {"Pair a controller", "Controllers"}, {"Find controllers", "Controllers"},
        {"Connect to a computer", "Tools"}, {"Language", "Language and time"}, {"Theme", "Screen and sleep"},
    };
    for (Section& section : m_sheet) {
        std::string last;
        for (size_t i = 0; i < section.rows.size(); ++i) {
            if (section.rows[i].kind == MenuItem::Header) {
                last = section.rows[i].label;
                continue;
            }
            const auto group = std::find_if(std::begin(kGroups), std::end(kGroups),
                                            [&](const auto& g) { return section.rows[i].label == g.first; });
            if (group == std::end(kGroups) || last == group->second) continue;
            last = group->second;
            section.rows.insert(section.rows.begin() + static_cast<std::ptrdiff_t>(i), heading(group->second));
            ++i;
        }
    }
    // His order (Settings > Home > Settings tab order); tabs new since go after.
    const auto& wanted = m_settings.sheetOrder;
    auto rank = [&wanted](const Section& sec) {
        const auto it = std::find(wanted.begin(), wanted.end(), sec.name);
        return it == wanted.end() ? 1000 : static_cast<int>(it - wanted.begin());
    };
    std::stable_sort(m_sheet.begin(), m_sheet.end(), [&rank](const Section& x, const Section& y) { return rank(x) < rank(y); });
}

void CardsActivity::saveAllPictures(bool quiet) {
    if (m_saveAllJob.valid() && m_saveAllJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        if (!quiet && m_saveAllQuiet) m_saveAllStop = true; // the one on its own makes way: press again in a moment
        if (!quiet) say("Still saving the last pictures: try again in a moment.");
        return;
    }
    if (!m_netReady) {
        if (!quiet) say("The network isn't up yet.");
        return;
    }
    m_saveAllQuiet = quiet;
    m_saveAllGot = 0;
    std::vector<Game> games; // every installed game, wherever it was moved
    for (int p : {static_cast<int>(kGames), static_cast<int>(kHomebrew), static_cast<int>(kMedia)})
        for (const Game& g : m_pages[p])
            if (g.path.empty() && g.action.empty() && !g.homebrew) games.push_back(g);
    m_saveAllTotal = static_cast<int>(games.size());
    m_saveAllDone = 0;
    m_saveAllStop = false;
    const std::string key = m_key;
    const bool boxArt = m_boxArt, title = m_titleArt;
    m_saveAllJob = std::async(std::launch::async, [this, games, key, boxArt, title, quiet]() {
        offScreenCore();
        // A copy of each you can open on a computer: pictures/<game>/cover, background, title.
        auto folderOf = [](std::string name) {
            for (char& ch : name)
                if (std::strchr("\\/:*?\"<>|", ch) || static_cast<unsigned char>(ch) < 32) ch = '-';
            while (!name.empty() && (name.back() == '.' || name.back() == ' ')) name.pop_back();
            if (name.size() > 60) name.resize(60);
            return std::string("sdmc:/config/CardsNX/pictures/") + (name.empty() ? "Game" : name);
        };
        auto keep = [](const std::string& dir, const char* what, const std::vector<std::uint8_t>& data) {
            if (data.size() < 64) return;
            const bool png = data[1] == 'P' && data[2] == 'N' && data[3] == 'G';
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            std::ofstream(dir + "/" + what + (png ? ".png" : ".jpg"), std::ios::binary)
                .write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        };
        for (const Game& g : games) {
            if (m_saveAllStop) break;
            const Game look = forLookup(g);
            if (quiet && artCached(look, title)) { // there already: nothing to read or fetch
                ++m_saveAllDone;
                continue;
            }
            ArtKind kind = ArtKind::Icon, bgKind = ArtKind::Icon;
            const std::vector<std::uint8_t> card = cardArt(look, key, boxArt, kind);
            const std::vector<std::uint8_t> bg = backgroundArt(look, key, bgKind);
            const std::vector<std::uint8_t> pic = title ? titleArt(look, key) : std::vector<std::uint8_t>();
            if (kind != ArtKind::Icon) ++m_saveAllGot;
            if (!quiet) {
                const std::string dir = folderOf(g.name);
                if (kind != ArtKind::Icon) keep(dir, "cover", card);
                if (bgKind != ArtKind::Icon) keep(dir, "background", bg);
                keep(dir, "title", pic);
            }
            ++m_saveAllDone;
        }
        threadDone();
    });
    if (quiet) return;
    m_audio.play("activation");
    say("Saving every game's pictures on the SD card...");
}

void CardsActivity::openNextendo(int mode) {
    if (mode >= 0 && mode == m_nextendoMode) {
        say(mode == 1 ? "Nextendo Mode is on already." : "Nintendo Mode is on already.");
        return;
    }
    constexpr const char* kNextendoNro = "sdmc:/switch/nextendo.nro"; // where Prelude's releases go
    std::string path = findNro("prelude");
    if (path.empty()) path = findNro("nextendo");
    std::error_code ec;
    if (path.empty() && std::filesystem::exists(kNextendoNro, ec)) path = kNextendoNro;
    if (path.empty()) { // not there: its newest release, then it opens
        if (m_nxGetJob.valid()) {
            say("Still getting Nextendo's app...");
            return;
        }
        if (!m_netUp) {
            say("Connect to the internet to get Nextendo's app.");
            return;
        }
        m_nxGetMode = mode;
        m_nxGetJob = std::async(std::launch::async, [kNextendoNro]() {
            offScreenCore();
            const bool ok = download("https://github.com/NextendoNetwork/Prelude-Nextendo/releases/latest/download/nextendo.nro",
                                     kNextendoNro);
            threadDone();
            return ok;
        });
        say("Getting Nextendo's app (Prelude, 25 MB)...");
        return;
    }
    if (mode >= 0) say(trf("In Prelude, choose {mode}: it switches and restarts the console.", {mode == 1 ? "NEXTENDO" : "NINTENDO"}));
    m_sheetOpen = false;
#ifdef SWITCHU_MENU
    const std::uint64_t host = hostTitleId();
    if (!host) {
        say("Prelude runs as an application, in an installed game it borrows: install one first.");
        return;
    }
    leave(-1, 0.85f, [this, path, host]() {
        m_discord.beginShutdown();
        if (!m_launcher.launchNro(path, host, launchUid(), /*applicationOnly=*/true)) {
            comeBack();
            say("Prelude didn't start: it only runs as an application.");
        }
    });
#else
    openNro(path);
#endif
}

void CardsActivity::startConnectionTest() {
    if (m_netTestJob.valid() && m_netTestJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    if (!m_netReady) {
        say("The network isn't up yet.");
        return;
    }
    m_netTest = std::make_shared<NetTest>();
    m_netTestJob = std::async(std::launch::async, [t = m_netTest]() {
        offScreenCore();
        testConnection(*t);
    });
    m_audio.play("activation");
}

std::string CardsActivity::netTestText(int row) {
    if (!m_netTest) return row == 0 ? "Test" : "-";
    const NetTest& t = *m_netTest;
    const int stage = t.stage;
    auto mbps = [](int kbps) {
        char buf[24];
        std::snprintf(buf, sizeof(buf), "%.1f Mbps", static_cast<float>(kbps) / 1000.f);
        return std::string(buf);
    };
    switch (row) {
    case 0: {
        static const char* const kStages[] = {"Looking...", "Reaching the Internet...", "Downloading...", "Uploading..."};
        return stage < 4 ? kStages[stage] : t.internet ? "Test again" : "No Internet: test again";
    }
    case 1: return t.pingMs >= 0 ? std::to_string(t.pingMs.load()) + " ms" : stage <= 1 ? "..." : "-";
    case 2: return t.downKbps > 0 ? mbps(t.downKbps) : stage == 2 ? "..." : stage > 2 && t.internet ? "Couldn't test" : "-";
    case 3: return t.upKbps > 0 ? mbps(t.upKbps) : stage == 3 ? "..." : stage > 3 && t.internet ? "Couldn't test" : "-";
    case 5: return t.internet ? "Success" : stage >= 2 ? "Failed" : "...";
    case 6: {
        switch (t.nat.load()) {
            case 'A': return "A: open, the best";
            case 'B': return "B: good for online play";
            case 'D': return "D: strict, some games can't connect";
            case 'F': return "F: no UDP, online play won't work";
            default: return stage >= 2 ? "-" : "...";
        }
    }
    default: {
        static const char* const kBars[] = {"Weak", "Fair", "Good", "Strong"};
        return t.signal >= 0 ? kBars[std::min(t.signal.load(), 3)] : stage == 0 ? "..." : "-";
    }
    }
}

void CardsActivity::openUpdateLog() {
    m_log.clear();
    std::ifstream in(std::string(kAssets) + "updates.txt");
    std::string line;
    const float textW = kPickCard.width - 190.f;
    float height = 0.f;
    while (std::getline(in, line)) {
        const size_t tab = line.find('\t');
        if (tab == std::string::npos) continue;
        LogEntry e{line.substr(0, tab), wrap(m_fBody, line.substr(tab + 1), textW)}; // (wrapped once, here)
        height += 30.f * static_cast<float>(e.lines.size()) + 16.f;
        m_log.push_back(std::move(e));
    }
    if (m_log.empty()) {
        say("This build has no update log.");
        return;
    }
    m_logEnd = std::max(0.f, height - (kPickCard.height - 120.f));
    m_logScroll = 0.f;
    m_logIn = m_settings.motion ? 0.f : 1.f;
    m_logOpen = true;
    m_audio.play("show_modal");
}

void CardsActivity::updateLog() {
    auto& in = app().input();
    using B = nxui::Button;
    if (in.isDown(B::B) || in.isDown(B::A) || in.isDown(B::Plus) || (in.touchUp() && !kPickCard.contains(in.touchX(), in.touchY()))) {
        m_logOpen = false;
        m_audio.play("hide_modal");
        return;
    }
    if (in.isDown(B::DDown) || in.isDown(B::LStickD) || in.isDown(B::RStickD)) m_logScroll += 120.f;
    if (in.isDown(B::DUp) || in.isDown(B::LStickU) || in.isDown(B::RStickU)) m_logScroll -= 120.f;
    if (in.isTouching() && !in.touchDown()) m_logScroll -= in.touchDeltaY() * 0.12f; // (a drag)
    m_logScroll = std::clamp(m_logScroll, 0.f, m_logEnd);
}

void CardsActivity::drawLog(nxui::Renderer& r) {
    if (!m_logOpen) return;
    const float a = easeOut(m_logIn);
    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, 0.5f * a));
    const nxui::Rect card = scaled(kPickCard, 0.95f + 0.05f * easeOutBack(m_logIn));
    frost(r, card, 34.f, nxui::Color(0.08f, 0.09f, 0.13f, 0.88f * a));
    r.drawRoundedRectOutline(card, nxui::Color(1.f, 1.f, 1.f, 0.16f * a), 34.f, 1.5f);
    icon(r, "sort", card.x + 46.f, card.y + 46.f, 26.f, kWhite.withAlpha(a));
    textMid(r, m_fTitle, "Update log", card.x + 72.f, card.y + 46.f, kWhite.withAlpha(a));
    const std::string hint = "Up / Down Scroll    B Back";
    textMid(r, m_fBody, hint, card.x + card.width - 36.f - measured(m_fBody, hint).x, card.y + 48.f, kMuted.withAlpha(0.8f * a));
    const float top = card.y + 92.f, bottom = card.y + card.height - 22.f;
    r.pushClipRect({card.x, top, card.width, bottom - top});
    float y = top - m_logScroll;
    for (const LogEntry& e : m_log) {
        const float h = 30.f * static_cast<float>(e.lines.size()) + 16.f;
        if (y + h > top && y < bottom) {
            textMid(r, m_fBody, e.date, card.x + 40.f, y + 15.f, kMuted.withAlpha(a));
            for (size_t i = 0; i < e.lines.size(); ++i)
                textMid(r, m_fBody, e.lines[i], card.x + 160.f, y + 15.f + 30.f * static_cast<float>(i), kWhite.withAlpha(a));
        }
        y += h;
    }
    r.popClipRect();
}

void CardsActivity::flipBluetooth() {
    const bool on = !m_quick.bluetooth;
    // Docked, the controllers talk over Bluetooth: off would leave nothing to turn it on with.
    if (!on && appletGetOperationMode() != AppletOperationMode_Handheld) {
        say("Bluetooth stays on while docked: the controllers use it.");
        return;
    }
    if (setBluetooth(on)) m_quick.bluetooth = on;
    else say("Bluetooth didn't change.");
    readAirplaneMode(m_quick.airplane); // the radio call can move it
    m_audio.play(on ? "toggle_on" : "toggle_off");
}

namespace {
using BtAddr = std::array<std::uint8_t, 6>;
BtdrvAddress btAddress(const BtAddr& a) {
    BtdrvAddress out{};
    std::memcpy(out.address, a.data(), a.size());
    return out;
}
BtAddr btAddr(const BtdrvAddress& a) {
    BtAddr out{};
    std::memcpy(out.data(), a.address, out.size());
    return out;
}
std::string btName(const BtmAudioDevice& d) {
    const std::string name(d.name, std::find(d.name, d.name + sizeof(d.name), '\0'));
    return name.empty() ? tr("A Bluetooth device") : name;
}
} // namespace

bool CardsActivity::bluetoothAudio() {
    if (!hosversionAtLeast(13, 0, 0)) {
        say("Bluetooth audio needs system version 13.0.0 or newer.");
        return false;
    }
    if (R_FAILED(btmsysInitialize())) {
        say("Bluetooth audio isn't available here.");
        return false;
    }
    return true;
}

namespace {
constexpr const char* kBtScanTitle = "Looking for headphones and speakers";
}

void CardsActivity::startAudioScan() {
    if (m_btScanning) return;
    if (!m_quick.bluetooth) flipBluetooth(); // (it can't look with Bluetooth off)
    if (!bluetoothAudio()) return;
    if (R_FAILED(btmsysStartAudioDeviceDiscovery())) {
        btmsysExit();
        say("Bluetooth audio isn't available here.");
        return;
    }
    m_btScanning = true; // (btm:sys stays open while it looks)
    m_btScanLeft = 60.f;
    m_btScanPoll = 1.f;
    m_btFound.clear();
    showAudioScan();
}

void CardsActivity::stopAudioScan() {
    if (!m_btScanning) return;
    m_btScanning = false;
    m_btScanLeft = 0.f;
    btmsysStopAudioDeviceDiscovery();
    btmsysExit();
}

// The list while it looks: each one appears as it's found, ready to choose.
void CardsActivity::showAudioScan() {
    std::vector<MenuItem> items;
    for (const auto& found : m_btFound) {
        const BtAddr address = found.first;
        const std::string name = found.second;
        items.push_back(action(name, [this, address, name]() { connectAudio(address, name); }));
    }
    if (items.empty()) items.push_back(info("Put yours in pairing mode", nullptr));
    items.push_back(action("Stop looking", [this]() { stopAudioScan(); }));
    if (!m_menu.empty() && m_menuTitle == kBtScanTitle) { // the same popup, one row longer
        m_menu = std::move(items);
        m_menuSel = std::min(m_menuSel, static_cast<int>(m_menu.size()) - 1);
    } else {
        openMenu(kBtScanTitle, std::move(items));
    }
}

void CardsActivity::updateBluetoothAudio(float dt) {
    if (m_btScanning) {
        m_btScanLeft -= dt;
        if (m_menu.empty() || m_menuTitle != kBtScanTitle) {
            stopAudioScan(); // its list was closed
        } else if ((m_btScanPoll -= dt) <= 0.f) {
            m_btScanPoll = 1.f;
            BtmAudioDevice found[8] = {};
            s32 n = 0;
            if (R_FAILED(btmsysGetDiscoveredAudioDevice(found, 8, &n))) n = 0;
            std::vector<std::pair<BtAddr, std::string>> now;
            for (s32 i = 0; i < n && i < 8; ++i) now.emplace_back(btAddr(found[i].addr), btName(found[i]));
            if (now != m_btFound) {
                m_btFound = std::move(now);
                showAudioScan();
            }
            if (m_btScanLeft <= 0.f) {
                stopAudioScan();
                if (m_btFound.empty()) {
                    closeMenu();
                    say("Nothing found. Put it in pairing mode, then try again.");
                }
            }
        }
    }
    if (m_btConnectIn > 0.f) { // connected yet? (some take a while: it says as soon as it knows)
        m_btConnectIn -= dt;
        if ((m_btConnectPoll -= dt) <= 0.f || m_btConnectIn <= 0.f) {
            m_btConnectPoll = 1.f;
            bool on = false;
            if (R_SUCCEEDED(btmsysInitialize())) {
                BtmAudioDevice now[2] = {};
                s32 n = 0;
                if (R_SUCCEEDED(btmsysGetConnectedAudioDevices(now, 2, &n)))
                    for (s32 i = 0; i < n && i < 2; ++i) on |= btAddr(now[i].addr) == m_btConnectAddr;
                btmsysExit();
            }
            if (on) {
                m_btConnectIn = 0.f;
                refreshAudioName();
                m_audio.play("toggle_on");
                say(trf("{device} is connected.", {m_btConnectName}));
            } else if (m_btConnectIn <= 0.f) {
                m_btConnectIn = 0.f;
                perfLine("bluetooth audio: " + m_btConnectName + " not connected after 20 s");
                say(trf("{device} didn't connect. Put it in pairing mode and try again.", {m_btConnectName}));
            }
        }
    }
}

void CardsActivity::refreshAudioName() {
    m_btAudioName.clear();
    if (!hosversionAtLeast(13, 0, 0) || R_FAILED(btmsysInitialize())) return;
    BtmAudioDevice on[2] = {};
    s32 n = 0;
    if (R_SUCCEEDED(btmsysGetConnectedAudioDevices(on, 2, &n)) && n > 0) m_btAudioName = btName(on[0]);
    btmsysExit();
}

void CardsActivity::connectAudio(const std::array<std::uint8_t, 6>& address, const std::string& name) {
    stopAudioScan(); // (it can't look and connect at once)
    if (wirelessPads() > 2) {
        say("Bluetooth audio works with up to two controllers: turn the others off first.");
        return;
    }
    if (!bluetoothAudio()) return;
    const Result rc = btmsysConnectAudioDevice(btAddress(address));
    btmsysExit();
    char code[16];
    std::snprintf(code, sizeof(code), "0x%X", rc);
    perfLine("bluetooth audio: connect " + name + " rc=" + code);
    if (R_FAILED(rc)) { // (the code, so a report says why the service refused)
        say(trf("{device} didn't connect. Put it in pairing mode and try again.", {name}) + " (" + code + ")");
        return;
    }
    m_btConnectName = name;
    m_btConnectAddr = address;
    m_btConnectIn = 20.f;
    m_btConnectPoll = 1.f;
    say(trf("Connecting to {device}...", {name}));
}

void CardsActivity::openAudioDevices() {
    if (!bluetoothAudio()) return;
    BtmAudioDevice paired[10] = {}, on[2] = {};
    s32 n = 0, connected = 0;
    if (R_FAILED(btmsysGetPairedAudioDevices(paired, 10, &n))) n = 0;
    if (R_FAILED(btmsysGetConnectedAudioDevices(on, 2, &connected))) connected = 0;
    btmsysExit();
    std::vector<MenuItem> items;
    for (s32 i = 0; i < n && i < 10; ++i) {
        const BtAddr address = btAddr(paired[i].addr);
        const std::string name = btName(paired[i]);
        bool isOn = false;
        for (s32 k = 0; k < connected && k < 2; ++k) isOn |= btAddr(on[k].addr) == address;
        MenuItem row = action(name, [this, address, name, isOn]() {
            std::vector<MenuItem> what;
            if (isOn) {
                what.push_back(action("Disconnect", [this, address, name]() {
                    if (!bluetoothAudio()) return;
                    const bool ok = R_SUCCEEDED(btmsysDisconnectAudioDevice(btAddress(address)));
                    btmsysExit();
                    if (ok) m_btAudioName.clear();
                    say(ok ? trf("{device} is disconnected.", {name}) : tr("That didn't change."));
                }));
            } else {
                what.push_back(action("Connect", [this, address, name]() { connectAudio(address, name); }));
            }
            what.push_back(action("Remove", [this, address, name]() {
                if (!bluetoothAudio()) return;
                const bool ok = R_SUCCEEDED(btmsysRemoveAudioDevicePairing(btAddress(address)));
                btmsysExit();
                say(ok ? trf("{device} was removed.", {name}) : tr("That didn't change."));
                refreshAudioName();
            }, true));
            what.push_back(action("Cancel", [] {}));
            openMenu(name, std::move(what));
        });
        row.value = [isOn]() { return isOn ? tr("Connected") : std::string(); };
        items.push_back(std::move(row));
    }
    if (n <= 0) items.push_back(info("None paired yet", nullptr));
    items.push_back(action("Pair headphones or a speaker", [this]() { startAudioScan(); }));
    openMenu("Headphones and speakers", std::move(items));
}

void CardsActivity::findControllersNow() {
    if (m_findJob.valid() && m_findJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    m_findJob = std::async(std::launch::async, []() {
        offScreenCore();
        switchu::findControllers();
    });
    say("Every controller rumbles now.");
}

#ifdef SWITCHU_MENU
void CardsActivity::openPadTest() {
    ensureHxFonts();
    if (!m_padTest) {
        m_padTest = std::make_shared<ControllerTestScreen>();
        m_padTest->setFont(&m_hxFont);
        m_padTest->setSmallFont(&m_hxSmall);
        m_padTest->setTheme(&m_theme);
        m_padTest->setInput(&app().input());
        m_padTest->onCloseSfx([this]() { m_audio.play("hide_modal"); });
        rootBox().addChild(m_padTest);
    }
    if (m_padTest->isActive()) return;
    m_audio.play("show_modal");
    m_padTest->show();
    focusManager().setFocus(m_padTest.get());
}

// As HomeNX pairs: the console looks for a controller holding SYNC for 30 s.
void CardsActivity::startPairing() {
    if (m_pairing) {
        stopPairing();
        say("Stopped looking for controllers.");
        return;
    }
    if (!m_quick.bluetooth) flipBluetooth(); // (it can't look with Bluetooth off)
    u8 paired = 0;
    Result rc = btmsysInitialize();
    if (R_SUCCEEDED(rc)) {
        btmsysGetPairedGamepadCount(&paired);
        rc = btmsysStartGamepadPairing();
        if (R_FAILED(rc)) btmsysExit();
    }
    if (R_FAILED(rc)) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "0x%X", rc);
        say(trf("Pairing couldn't start ({code}).", {buf}));
        return;
    }
    m_pairing = true;
    m_pairedBefore = paired;
    m_padsBefore = wirelessPads();
    m_pairingLeft = 60.f;
    m_pairingPoll = 0.5f;
}

void CardsActivity::stopPairing() {
    if (m_task == Task::Pairing) m_task = Task::None;
    if (!m_pairing) return;
    m_pairing = false;
    btmsysCancelGamepadPairing();
    btmsysExit();
}

void CardsActivity::updatePairing(float dt) {
    if (!m_pairing) return;
    m_pairingLeft -= dt;
    if ((m_pairingPoll -= dt) > 0.f && m_pairingLeft > 0.f) return;
    m_pairingPoll = 0.5f;
    u8 paired = 0;
    // (one paired before only connects again: the count of paired ones doesn't change)
    const bool more = R_SUCCEEDED(btmsysGetPairedGamepadCount(&paired)) && paired > m_pairedBefore;
    if (more || wirelessPads() > m_padsBefore) {
        stopPairing();
        m_audio.play("toggle_on");
        say("The controller is paired.");
    } else if (m_pairingLeft <= 0.f) {
        stopPairing();
        say("No controller paired: try again and hold SYNC a little longer.");
    } else { // (the console gives up by itself after a while: keep looking)
        bool looking = true;
        if (R_SUCCEEDED(btmsysIsGamepadPairingStarted(&looking)) && !looking) btmsysStartGamepadPairing();
    }
}
#endif

void CardsActivity::readFactsLater() {
    if (m_factsJob.valid()) return;
    m_factsJob = std::async(std::launch::async, [this]() {
        offScreenCore();
        const std::uint64_t t0 = armGetSystemTick();
        Facts f;
        f.console = readConsoleSettings();
        f.nextendo = nextendoMode();
        f.quick = readQuickStatus();
        const float ms = ticksMs(armGetSystemTick() - t0);
        if (ms > 100.f) {
            char line[80];
            std::snprintf(line, sizeof(line), "Settings' view of the console read in %.0f ms", ms);
            perfLine(line);
        }
        threadDone();
        return f;
    });
}

void CardsActivity::startSdTest() {
    if (m_sdTestJob.valid()) return;
    m_sdTestPct = 0;
    m_sdTestResult.clear();
    m_sdTestJob = std::async(std::launch::async, [this]() {
        offScreenCore();
        std::string result = sdCardTest(m_sdTestPct, m_jobsStop);
        threadDone();
        return result;
    });
}

void CardsActivity::takeFacts(bool wait) {
    if (!m_factsJob.valid()) return;
    if (!wait && m_factsJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    Facts f = m_factsJob.get();
    m_console = std::move(f.console);
    m_nextendoMode = f.nextendo;
    m_quick = f.quick;
}

void CardsActivity::openSettings(int section) {
    readStorage();
    readFactsLater(); // (the rows show what was read last until it's in)
    buildSettings();
    m_sheetOpen = true;
    m_sheetSec = std::clamp(section, 0, static_cast<int>(m_sheet.size()) - 1);
    m_sheetRow = 0;
    m_sheetOnRows = false;
    m_sheetScroll = 0.f;
    m_sheetIn = m_settings.motion ? 0.f : 1.f;
    m_sheetRowsIn = 1.f;
    m_audio.play("show_modal");
}

void CardsActivity::drawMessage(nxui::Renderer& r) {
    if (m_messageFor > 0.f && !m_message.empty()) {
        const float a = std::min(1.f, m_messageFor * 3.f) * easeOut((4.5f - m_messageFor) * 5.f);
        // Two lines when it's long: words up to the width, then the rest.
        std::string first = m_message, second;
        if (measured(m_fBody, m_message).x > 820.f) {
            size_t cut = m_message.size();
            while (cut != std::string::npos && cut > 0 && measured(m_fBody, m_message.substr(0, cut)).x > 820.f)
                cut = m_message.rfind(' ', cut - 1);
            if (cut != std::string::npos && cut > 0) {
                first = m_message.substr(0, cut);
                second = fit(m_fBody, m_message.substr(cut + 1), 820.f);
            } else {
                first = fit(m_fBody, m_message, 820.f);
            }
        }
        const float w = std::max(measured(m_fBody, first).x, measured(m_fBody, second).x) + 44.f;
        const float h = second.empty() ? 42.f : 68.f;
        const nxui::Rect pill{640.f - w * 0.5f, 450.f + 10.f * (1.f - a) - (h - 42.f) * 0.5f - (m_moving ? 52.f : 0.f), w, h};
        if (m3()) { // Material 3: a snackbar, the surface's colours the other way round
            r.drawRoundedRect(pill, m_m3.onSurface.withAlpha(a), 10.f);
        } else {
            frost(r, pill, 21.f, nxui::Color(0.06f, 0.07f, 0.10f, 0.75f * a));
            r.drawRoundedRectOutline(pill, nxui::Color(1.f, 1.f, 1.f, 0.15f * a), 21.f, 1.5f);
        }
        const nxui::Color ink = (m3() ? m_m3.surface : kWhite).withAlpha(a);
        textMid(r, m_fBody, first, pill.x + 22.f, pill.y + (second.empty() ? 21.f : 22.f), ink);
        if (!second.empty()) textMid(r, m_fBody, second, pill.x + 22.f, pill.y + 46.f, ink);
    }
}

// ---------------------------------------------------------------- jobs, over Settings

namespace {
const nxui::Rect kTaskBox{240.f, 110.f, 800.f, 500.f};
nxui::Rect taskButtonRect(const nxui::Rect& box) { return {box.x + 34.f, box.y + box.height - 78.f, 300.f, 52.f}; }
} // namespace

void CardsActivity::openTask(Task t) {
    m_task = t;
    m_taskIn = m_settings.motion ? 0.f : 1.f;
    m_audio.play("show_modal");
}

void CardsActivity::closeTask() {
#ifdef SWITCHU_MENU
    if (m_task == Task::Pairing) stopPairing();
#endif
    m_task = Task::None;
}

void CardsActivity::flipMtp() {
    if (m_mtp.on()) {
        m_mtp.stop();
        m_changesChecks = 5; // (.nro files may have come: the next look reads their paths)
        m_changesIn = 1.f;
    } else {
        m_mtp.start();
    }
}

// Left on with no computer, USB file transfer polls USB for good: it turns
// itself off after 10 minutes of waiting (never while a computer is there).
void CardsActivity::updateMtp() {
    if (!m_mtp.on() || m_mtp.state() != Mtp::State::Waiting) {
        m_mtpWaitingTick = 0;
        return;
    }
    const std::uint64_t now = armGetSystemTick();
    // Only HOME's awake time counts: no frame for 5 s (asleep, a game or an
    // applet in front) starts the 10 minutes again.
    const bool gap = armTicksToNs(now - m_mtpSeenTick) > 5'000'000'000ULL;
    m_mtpSeenTick = now;
    if (!m_mtpWaitingTick || gap) {
        m_mtpWaitingTick = now;
    } else if (armTicksToNs(now - m_mtpWaitingTick) >= 600'000'000'000ULL) {
        m_mtpWaitingTick = 0;
        flipMtp();
        say("USB file transfer is off: no computer for 10 minutes.");
    }
}

CardsActivity::TaskView CardsActivity::taskView() {
    TaskView v;
    switch (m_task) {
        case Task::Mtp:
            v.title = "Connect to a computer";
            v.icon = "copy";
            switch (m_mtp.state()) {
                case Mtp::State::Waiting:
                    v.status = "Plug in a USB cable";
                    v.detail = "The SD card shows up on the computer as Nintendo Switch.";
                    v.button = "Turn off";
                    break;
                case Mtp::State::Connected:
                    v.status = "Connected";
                    v.detail = "Copy files on the computer. New .nro files show up here when you turn this off.";
                    v.button = "Turn off";
                    break;
                case Mtp::State::Failed:
                    v.status = "Didn't start";
                    v.detail = "Take the cable out, then try again.";
                    v.button = "Try again";
                    break;
                default:
                    v.status = "USB file transfer is off";
                    v.detail = "Turn it on, then plug the Switch into a computer.";
                    v.button = "Turn on";
                    break;
            }
            break;
        case Task::SdTest:
            v.title = "Test the SD card";
            if (m_sdTestJob.valid()) {
                v.status = trf("Testing {n}%", {std::to_string(m_sdTestPct.load())});
                v.detail = "About half a minute. It writes 64 MB, reads them back, then makes 200 small files. Nothing stays on the card.";
                v.progress = static_cast<float>(m_sdTestPct.load()) / 100.f;
            } else {
                v.status = m_sdTestResult;
                v.detail = "A slow card makes HOME lag and pictures load late.";
                v.button = "Test again";
            }
            break;
#ifdef SWITCHU_MENU
        case Task::Update: {
            v.title = "HomeNX updates";
            v.icon = "download";
            std::string version, error;
            std::uint64_t size = 0;
            {
                std::lock_guard<std::mutex> lk(m_mu);
                version = m_release.version;
                size = m_release.downloadSize;
                error = m_updateError;
            }
            const std::string installed = trf("Installed: {version}", {m_updateInstalled});
            switch (static_cast<Update>(m_update.load())) {
                case Update::Checking:
                    v.status = "Checking...";
                    v.detail = installed;
                    break;
                case Update::UpToDate:
                    v.status = "Up to date";
                    v.detail = installed;
                    v.button = "Check again";
                    break;
                case Update::Available:
                    v.status = trf("{version} is ready", {version});
                    v.detail = installed;
                    if (size) v.detail += "   " + trf("Download: {n} MB", {std::to_string(size >> 20)});
                    v.button = "Install";
                    break;
                case Update::Installing: {
                    const bool downloading = m_updateStage.load() == static_cast<int>(switchu::manager::UpdateWorkerStage::Downloading);
                    v.status = updateRowLabel();
                    v.detail = "You can go back: it keeps going. The console restarts only when you say so.";
                    v.progress = downloading ? m_updateDownload.load() : m_updateInstall.load();
                    break;
                }
                case Update::Installed:
                    v.status = "Restart to finish";
                    v.detail = "The new files go in when the console restarts.";
                    v.button = "Restart";
                    break;
                case Update::Failed:
                    v.status = "Didn't work: try again";
                    v.detail = error;
                    v.button = "Try again";
                    break;
                default:
                    v.status = "Check now";
                    v.detail = installed;
                    v.button = "Check now";
                    break;
            }
            break;
        }
        case Task::Pairing:
            v.title = "Pair a controller";
            v.icon = "bluetooth";
            v.status = "Hold the SYNC button on the controller until its lights move.";
            v.detail = trf("Looking... {n} s", {std::to_string(static_cast<int>(m_pairingLeft + 0.99f))});
            v.progress = m_pairingLeft / 60.f;
            break;
#endif
        default:
            break;
    }
    return v;
}

void CardsActivity::taskButton() {
    if (taskView().button.empty()) return;
    m_audio.play("activation");
    switch (m_task) {
        case Task::Update: runUpdate(); break;
        case Task::Mtp: flipMtp(); break;
        case Task::SdTest: startSdTest(); break;
        default: break;
    }
}

void CardsActivity::updateTask() {
    auto& in = app().input();
    using B = nxui::Button;
    const bool tap = in.touchUp();
    const float x = in.touchX(), y = in.touchY();
    if (in.isDown(B::B) || (tap && !kTaskBox.contains(x, y))) {
        closeTask();
        m_audio.play("hide_modal");
        return;
    }
    if (in.isDown(B::A) || (tap && taskButtonRect(kTaskBox).contains(x, y))) taskButton();
}

void CardsActivity::drawTask(nxui::Renderer& r) {
    if (m_task == Task::None) return;
    const TaskView v = taskView();
    const float a = easeOut(m_taskIn);
    const bool md = m3();
    const nxui::Color ink = md ? m_m3.onSurface : kWhite, quiet = md ? m_m3.onSurfaceVar : kMuted;
    const nxui::Color hue = md ? m_m3.primary : accent();
    const float motion = m_settings.motion ? 1.f : 0.f;
    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, 0.5f * a));
    const nxui::Rect box = scaled(kTaskBox, 0.94f + 0.06f * a);
    r.drawRoundedRect({box.x - 4.f, box.y + 12.f, box.width + 8.f, box.height + 4.f}, nxui::Color(0.f, 0.f, 0.f, 0.3f * a),
                      32.f); // its shadow
    frost(r, box, md ? 40.f : 28.f, nxui::Color(0.10f, 0.11f, 0.15f, 0.9f * a));
    if (!md) {
        r.drawRoundedRectOutline(box, nxui::Color(1.f, 1.f, 1.f, 0.14f * a), 28.f, 1.5f);
        r.drawGradientRect({box.x + 2.f, box.y + 2.f, box.width - 4.f, 80.f}, nxui::Color(1.f, 1.f, 1.f, 0.06f * a),
                           nxui::Color(1.f, 1.f, 1.f, 0.f)); // a sheen
    }
    const float left = box.x + 34.f, textW = box.width - 68.f;
    // What it is: its icon in a slowly turning shape, ripples going out from it while it works.
    const float cx = left + 34.f, cy = box.y + 66.f, spin = motion * m_decoTime * 0.3f;
    r.pushClipRect(box);
    for (int i = 0; i < 2 && motion > 0.f; ++i) {
        const float t = std::fmod(m_decoTime * 0.45f + 0.5f * static_cast<float>(i), 1.f);
        const float rad = 34.f + 46.f * easeOut(t);
        r.drawRoundedRectOutline({cx - rad, cy - rad, rad * 2.f, rad * 2.f}, hue.withAlpha(0.35f * (1.f - t) * a), rad, 2.f);
    }
    r.popClipRect();
    if (md) {
        drawBumpy(r, cx, cy, 34.f, 8, 0.09f, m_m3.primaryC.withAlpha(a), spin);
        icon(r, v.icon, cx, cy, 34.f, m_m3.onPrimaryC.withAlpha(a));
    } else {
        r.drawCircle({cx, cy}, 34.f, sectionTint(v.icon).withAlpha(a), 48);
        icon(r, v.icon, cx, cy, 34.f, kWhite.withAlpha(a));
    }
    if (md && m_headFont) textMid(r, m_fHead, fit(m_fHead, v.title, textW - 90.f, 0.8f), cx + 56.f, cy, ink.withAlpha(a), 0.8f);
    else textMid(r, m_fTitle, v.title, cx + 56.f, cy, ink.withAlpha(a));
    // Where it's got to, the line, then the details.
    float y = box.y + 150.f;
    for (const std::string& line : wrap(m_fLabel, v.status, textW)) {
        textMid(r, m_fLabel, line, left, y, ink.withAlpha(a));
        y += 38.f;
    }
    if (v.progress >= 0.f) {
        // The done part a wave (moving while it works), the rest a flat track, a dot at the end.
        const float p = std::clamp(v.progress, 0.f, 1.f), x0 = left + 4.f, x1 = left + textW - 4.f, ly = y + 6.f;
        const float split = x0 + (x1 - x0) * p, phase = motion * m_decoTime * 5.f;
        const nxui::Color track = md ? m_m3.secondaryC : nxui::Color(1.f, 1.f, 1.f, 0.14f);
        if (x1 - split > 14.f) r.drawRoundedRect({split + 10.f, ly - 3.f, x1 - split - 10.f, 6.f}, track.withAlpha(track.a * a), 3.f);
        r.drawCircle({x1, ly}, 3.f, hue.withAlpha(a), 12);
        nxui::Vec2 prev{x0, ly + 5.f * std::sin(phase)};
        r.drawCircle(prev, 3.f, hue.withAlpha(a), 12);
        for (float x = x0 + 4.f; x <= split; x += 4.f) {
            const nxui::Vec2 at{x, ly + 5.f * std::sin((x - x0) / 10.f - phase)};
            r.drawLine(prev, at, hue.withAlpha(a), 6.f);
            r.drawCircle(at, 3.f, hue.withAlpha(a), 10); // (round joins)
            prev = at;
        }
        y += 48.f;
    }
    const float detailEnd = box.y + box.height - 96.f;
    for (const std::string& line : wrap(m_fBody, v.detail, textW)) {
        if (y > detailEnd) break;
        textMid(r, m_fBody, line, left, y, quiet.withAlpha(a));
        y += 30.f;
    }
    if (!v.button.empty()) {
        const nxui::Rect b = taskButtonRect(box);
        if (md) softSurface(r, b, b.height * 0.5f, m_m3.primaryC, a);
        else r.drawRoundedRect(b, accent(a), 18.f);
        textMid(r, m_fPill, v.button, b.x + (b.width - measured(m_fPill, v.button).x) * 0.5f, b.y + b.height * 0.5f,
                md ? m_m3.onPrimaryC.withAlpha(a) : onAccent(a));
    }
    const char* back = m_task == Task::Pairing ? "Stop" : "Back";
    const float hintX = box.x + box.width - 30.f, hintY = box.y + box.height - 52.f;
    if (v.button.empty()) drawHints(r, hintX, hintY, {{"B", back}}, a);
    else drawHints(r, hintX, hintY, {{"A", "Choose"}, {"B", back}}, a);
}

std::string CardsActivity::updateRowLabel() {
#ifdef SWITCHU_MENU
    switch (static_cast<Update>(m_update.load())) {
        case Update::Checking: return "Checking...";
        case Update::UpToDate: return "Up to date";
        case Update::Available: {
            std::lock_guard<std::mutex> lk(m_mu);
            return trf("Install {version}", {m_release.version});
        }
        case Update::Installing: {
            const bool downloading = m_updateStage.load() == static_cast<int>(switchu::manager::UpdateWorkerStage::Downloading);
            const int pct = static_cast<int>((downloading ? m_updateDownload.load() : m_updateInstall.load()) * 100.f);
            return trf(downloading ? "Downloading {n}%" : "Installing {n}%", {std::to_string(std::clamp(pct, 0, 100))});
        }
        case Update::Installed: return "Restart to finish";
        case Update::Failed: return "Didn't work: try again";
        default: return "Check now";
    }
#else
    return "Opens NXToggle";
#endif
}

// Settings > Updates: check, then install right here (HomeNX's own updater;
// files that are open now are swapped in when the console restarts).
void CardsActivity::runUpdate() {
#ifdef SWITCHU_MENU
    using switchu::manager::ReleaseUpdater;
    const Update state = static_cast<Update>(m_update.load());
    if (state == Update::Checking || state == Update::Installing) return;
    if (state == Update::Installed) {
        leave(-1, 0.4f, [this]() { m_launcher.reboot(); });
        return;
    }
    if (m_updateJob.valid()) m_updateJob.get();
    if (state == Update::Available) {
        m_update = static_cast<int>(Update::Installing);
        m_updateDownload = 0.f;
        m_updateInstall = 0.f;
        m_updateJob = std::async(std::launch::async, [this]() {
            offScreenCore();
            switchu::manager::ReleaseInfo release;
            {
                std::lock_guard<std::mutex> lk(m_mu);
                release = m_release;
            }
            const auto result = ReleaseUpdater::install(release, false, m_updateDownload, m_updateInstall, m_updateStage);
            std::lock_guard<std::mutex> lk(m_mu);
            m_updateError = result.error;
            m_update = static_cast<int>(result.success ? Update::Installed : Update::Failed);
        });
        return;
    }
    m_update = static_cast<int>(Update::Checking);
    m_updateJob = std::async(std::launch::async, [this]() {
        offScreenCore();
        try {
            const auto release = ReleaseUpdater::checkLatest();
            std::lock_guard<std::mutex> lk(m_mu);
            m_release = release;
            m_update = static_cast<int>(release.updateAvailable ? Update::Available : Update::UpToDate);
        } catch (const std::exception& e) {
            std::lock_guard<std::mutex> lk(m_mu);
            m_updateError = e.what();
            m_update = static_cast<int>(Update::Failed);
        }
    });
#else
    // The .nro: NXToggle checks and installs (the autostart file asks it to).
    std::error_code ec;
    if (!std::filesystem::exists(kToggle, ec)) {
        say("NXToggle isn't on the SD card yet.");
        return;
    }
    std::filesystem::create_directories("sdmc:/config/CardsNX/update", ec);
    std::ofstream("sdmc:/config/CardsNX/update/autostart") << "1";
    openNro(kToggle);
#endif
}

// ---------------------------------------------------------------- News (HOME)

#ifdef SWITCHU_MENU
void CardsActivity::openNews() {
    if (m_newsOpen || m_newsJob.valid()) return; // open, or on its way
    if (!m_newsItems.empty() && m_time - m_newsLoadedAt < 120.f) { // read a moment ago
        m_newsOpen = true;
        m_newsIn = m_settings.motion ? 0.f : 1.f;
        m_audio.play("show_modal");
        showNewsItem(std::clamp(m_newsSel, 0, static_cast<int>(m_newsItems.size()) - 1));
        return;
    }
    m_newsWanted = true;
    say("Opening News...");
    // Reading ~40 articles takes a second or two: not on the screen's thread.
    m_newsJob = std::async(std::launch::async, [this]() {
        offScreenCore();
        requestNewsUpdate(120);
        Result rc = 0;
        NewsLoadStats stats;
        std::vector<NewsArticle> raw = loadNewsArticles(rc, 40, &stats);
        std::set<std::string> read;
        {
            std::ifstream in(kNewsReadPath);
            for (std::string line; std::getline(in, line);)
                if (!line.empty()) read.insert(line);
        }
        std::vector<NewsItem> items;
        for (auto& a : raw) {
            NewsItem n;
            n.id = a.id;
            n.title = a.subject.empty() ? a.topic : a.subject;
            n.topic = a.topic;
            n.body = a.body;
            n.footer = a.footer;
            if (a.publishedAt > 0) {
                const time_t t = static_cast<time_t>(a.publishedAt);
                char when[48];
                std::strftime(when, sizeof(when), "%d %B %Y", std::localtime(&t));
                n.topic += (n.topic.empty() ? "" : "   ") + std::string(when);
            }
            n.unread = !a.read && !read.count(a.id);
            if (!a.image.empty()) n.picture = std::make_shared<std::vector<std::uint8_t>>(std::move(a.image));
            items.push_back(std::move(n));
        }
        char code[16];
        std::snprintf(code, sizeof(code), "0x%X", rc);
        const std::string empty = R_FAILED(rc) ? trf("The console's news couldn't be read ({code}).", {code})
                                               : std::string("There's no news saved on this console yet.");
        std::lock_guard<std::mutex> lk(m_mu);
        m_newsReady = std::move(items);
        m_newsEmpty = empty;
    });
}

// An article on the right: its text wrapped once, marked read, its picture loaded.
void CardsActivity::showNewsItem(int index) {
    if (index < 0 || index >= static_cast<int>(m_newsItems.size())) return;
    m_newsSel = index;
    m_newsScroll = 0.f;
    NewsItem& n = m_newsItems[(size_t)index];
    if (n.lines.empty()) {
        n.titleLines = wrap(m_fLabel, n.title, kNewsTextW);
        n.lines = wrap(m_fBody, n.footer.empty() ? n.body : n.body + "\n\n" + n.footer, kNewsTextW);
    }
    if (n.unread && !n.id.empty()) {
        n.unread = false;
        std::error_code ec;
        std::filesystem::create_directories("sdmc:/config/CardsNX", ec);
        std::ofstream(kNewsReadPath, std::ios::app) << n.id << '\n';
    }
    if (n.picture && !m_newsPictures.count(index)) {
        if (m_newsPictures.size() >= 4) { // a few stay; the farthest goes
            auto far = m_newsPictures.begin();
            for (auto it = m_newsPictures.begin(); it != m_newsPictures.end(); ++it)
                if (std::abs(it->first - index) > std::abs(far->first - index)) far = it;
            m_newsPictures.erase(far);
        }
        auto tex = std::make_unique<nxui::Texture>();
        if (tex->loadFromMemory(app().gpu(), app().renderer(), n.picture->data(), n.picture->size(), 720))
            m_newsPictures[index] = std::move(tex);
    }
}

bool CardsActivity::updateNews(float dt) {
    auto& in = app().input();
    using B = nxui::Button;
    const int n = static_cast<int>(m_newsItems.size());
    // Touch: a row chooses it, dragging the article scrolls it, beside the sheet closes.
    const float x = in.touchX(), y = in.touchY();
    if (in.touchDown()) {
        m_newsDragging = false;
        m_newsTouchY = y;
        m_newsTouchScroll = m_newsScroll;
    }
    if (in.isTouching() && x > kNewsTextX - 20.f && kSheet.contains(x, y)) {
        if (std::abs(y - m_newsTouchY) > 10.f) m_newsDragging = true;
        if (m_newsDragging) m_newsScroll = std::max(0.f, m_newsTouchScroll - (y - m_newsTouchY));
    }
    if (in.touchUp()) {
        if (!kSheet.contains(x, y)) {
            m_newsOpen = false;
            m_audio.play("hide_modal");
            return true;
        }
        if (!m_newsDragging && x < kNewsTextX - 20.f) {
            const int row = static_cast<int>((y - kSheetTop + m_newsListScroll) / kNewsRowH);
            if (y >= kSheetTop && row >= 0 && row < n && row != m_newsSel) {
                m_audio.play("navigation");
                showNewsItem(row);
            }
        }
        m_newsDragging = false;
    }
    if (in.isDown(B::B) || in.isDown(B::Minus)) {
        m_newsOpen = false;
        m_audio.play("hide_modal");
        return true;
    }
    if ((in.isDown(B::DUp) || in.isDown(B::LStickU)) && m_newsSel > 0) {
        m_audio.play("navigation");
        showNewsItem(m_newsSel - 1);
    }
    if ((in.isDown(B::DDown) || in.isDown(B::LStickD)) && m_newsSel < n - 1) {
        m_audio.play("navigation");
        showNewsItem(m_newsSel + 1);
    }
    // The article scrolls with ZL / ZR, L / R or the right stick.
    float speed = 0.f;
    if (in.isHeld(B::ZR) || in.isHeld(B::R) || in.isHeld(B::RStickD)) speed += 700.f;
    if (in.isHeld(B::ZL) || in.isHeld(B::L) || in.isHeld(B::RStickU)) speed -= 700.f;
    m_newsScroll = std::max(0.f, m_newsScroll + speed * dt);
    return true;
}

void CardsActivity::drawNews(nxui::Renderer& r) {
    if (!m_newsOpen) return;
    const float a = easeOut(m_newsIn);
    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, 0.45f * a));
    const nxui::Rect sheet = scaled(kSheet, 0.95f + 0.05f * a);
    frost(r, sheet, 34.f, nxui::Color(0.08f, 0.09f, 0.13f, 0.88f * a));
    r.drawRoundedRectOutline(sheet, nxui::Color(1.f, 1.f, 1.f, 0.16f * a), 34.f, 1.5f);
    r.drawGradientRect({sheet.x + 2.f, sheet.y + 2.f, sheet.width - 4.f, 80.f}, nxui::Color(1.f, 1.f, 1.f, 0.05f * a),
                       nxui::Color(1.f, 1.f, 1.f, 0.f));
    const float dy = sheet.y - kSheet.y;
    icon(r, "news", kSecX + 20.f, kSheet.y + 46.f + dy, 30.f, kWhite.withAlpha(a));
    textMid(r, m_fTitle, "News", kSecX + 46.f, kSheet.y + 46.f + dy, kWhite.withAlpha(a));
    const std::string hint = "Up/Down Choose    ZL/ZR Scroll    B Back";
    textMid(r, m_fBody, hint, kSheet.x + kSheet.width - 30.f - measured(m_fBody, hint).x, kSheet.y + 46.f + dy,
            kMuted.withAlpha(0.8f * a));
    if (m_newsItems.empty()) {
        textMid(r, m_fPill, fit(m_fPill, m_newsEmpty, kSheet.width - 80.f), kSecX, 340.f + dy, kMuted.withAlpha(a));
        return;
    }
    const float ring = 0.8f + 0.2f * std::sin(m_decoTime * 5.f);
    const float visible = kRowsBottom - kSheetTop;

    // The list, kept around the chosen one.
    const float want = std::clamp(kNewsRowH * static_cast<float>(m_newsSel) - visible * 0.5f + kNewsRowH * 0.5f, 0.f,
                                  std::max(0.f, kNewsRowH * static_cast<float>(m_newsItems.size()) - visible));
    m_newsListScroll += (want - m_newsListScroll) * (m_settings.motion ? 0.25f : 1.f);
    r.pushClipRect({kSecX - 8.f, kSheetTop + dy - 4.f, kNewsListW + 16.f, visible + 8.f});
    for (size_t i = 0; i < m_newsItems.size(); ++i) {
        const nxui::Rect row{kSecX, kSheetTop + kNewsRowH * static_cast<float>(i) - m_newsListScroll + dy, kNewsListW,
                             kNewsRowH - 8.f};
        if (row.y > kRowsBottom + dy || row.y + row.height < kSheetTop + dy) continue;
        const NewsItem& n = m_newsItems[i];
        const bool on = static_cast<int>(i) == m_newsSel;
        r.drawRoundedRect(row, nxui::Color(1.f, 1.f, 1.f, (on ? 0.14f : 0.04f) * a), 16.f);
        if (on) r.drawRoundedRectOutline(row, accent(ring * a), 16.f, 2.f);
        if (n.unread) r.drawCircle({row.x + 14.f, row.y + 22.f}, 5.f, kGreen.withAlpha(a), 16);
        r.drawText(fit(m_fPill, n.title, row.width - 40.f), {row.x + 26.f, row.y + 9.f}, &m_fPill, kWhite.withAlpha(a));
        r.drawText(fit(m_fBody, n.topic, (row.width - 40.f) / 0.85f, 0.85f), {row.x + 26.f, row.y + 37.f}, &m_fBody,
                   kMuted.withAlpha(0.85f * a), 0.85f);
    }
    r.popClipRect();
    r.drawRect({kNewsTextX - 20.f, kSheetTop + dy, 1.5f, visible}, nxui::Color(1.f, 1.f, 1.f, 0.10f * a));

    // The article: its picture, title, where and when, then the text.
    const NewsItem& n = m_newsItems[(size_t)m_newsSel];
    const float top = kSheetTop + dy;
    r.pushClipRect({kNewsTextX - 6.f, top - 4.f, kNewsTextW + 12.f, visible + 8.f});
    float y = top - m_newsScroll;
    auto pic = m_newsPictures.find(m_newsSel);
    if (pic != m_newsPictures.end() && pic->second && pic->second->valid()) {
        const nxui::Rect frame{kNewsTextX, y, kNewsTextW, kNewsTextW * 9.f / 16.f};
        drawCover(r, pic->second.get(), frame, 18.f, kWhite.withAlpha(a));
        y += frame.height + 18.f;
    }
    for (const std::string& line : n.titleLines) {
        r.drawText(line, {kNewsTextX, y}, &m_fLabel, kWhite.withAlpha(a));
        y += 30.f;
    }
    y += 4.f;
    r.drawText(n.topic, {kNewsTextX, y}, &m_fBody, kMuted.withAlpha(0.85f * a), 0.9f);
    y += 34.f;
    for (const std::string& line : n.lines) {
        if (y > top - 30.f && y < top + visible) r.drawText(line, {kNewsTextX, y}, &m_fBody, kWhite.withAlpha(0.92f * a));
        y += 26.f;
    }
    r.popClipRect();
    // How far it scrolls, and a bar for it.
    const float content = y + m_newsScroll - top;
    const float most = std::max(0.f, content - visible + 24.f);
    if (m_newsScroll > most) m_newsScroll = most;
    if (most > 0.f) {
        const float barH = std::max(40.f, visible * visible / content);
        const float barY = top + (visible - barH) * (m_newsScroll / most);
        r.drawRoundedRect({kNewsTextX + kNewsTextW + 10.f, top, 4.f, visible}, nxui::Color(1.f, 1.f, 1.f, 0.08f * a), 2.f);
        r.drawRoundedRect({kNewsTextX + kNewsTextW + 10.f, barY, 4.f, barH}, kWhite.withAlpha(0.5f * a), 2.f);
    }
}
#endif

// ---------------------------------------------------------------- top bar and panel

void CardsActivity::openPlayerList() {
    if (m_playersTotal < 0) {
        say("Counting Nextendo players...");
        return;
    }
    struct Row {
        std::string name;
        int players = 0;
        std::vector<std::uint64_t> titles;
    };
    std::vector<Row> rows;
    rows.reserve(m_nextendoGames.size());
    int unnamed = 0; // counted in the total, but with no name to show: one row at the end
    std::vector<std::uint64_t> unnamedTitles;
    for (const NextendoGame& g : m_nextendoGames) {
        if (g.titles.empty()) continue;
        std::string name = g.name;
        if (name.empty()) {
            for (int p = 0; p < pageCount() && name.empty(); ++p)
                for (const Game& game : pageGames(p))
                    if (!game.name.empty()
                        && std::find(g.titles.begin(), g.titles.end(), game.id) != g.titles.end())
                        name = game.name;
        }
        int n = std::max(0, g.players);
        for (std::uint64_t id : g.titles) {
            const auto it = m_players.find(id);
            if (it != m_players.end()) n = std::max(n, it->second);
        }
        if (m_settings.playersMine) { // only games on the console
            bool mine = false;
            for (int p = 0; p < pageCount() && !mine; ++p)
                for (const Game& game : pageGames(p))
                    if (std::find(g.titles.begin(), g.titles.end(), game.id) != g.titles.end()) {
                        mine = true;
                        if (name.empty()) name = game.name;
                        break;
                    }
            if (!mine || n <= 0) continue;
        }
        if (name.empty()) { // (the total counts it: so does the list)
            unnamed += n;
            unnamedTitles.insert(unnamedTitles.end(), g.titles.begin(), g.titles.end());
            continue;
        }
        rows.push_back(Row{std::move(name), n, g.titles});
    }
    std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
        if (a.players != b.players) return a.players > b.players;
        return a.name < b.name;
    });
    if (unnamed > 0) rows.push_back(Row{tr("Other games"), unnamed, std::move(unnamedTitles)});
    std::vector<MenuItem> items;
    items.reserve(rows.size() + 2);
    // First: all of Nextendo's games, or only the ones on this console being played.
    // (An action, not a toggle: the list is made again under it, and a toggle's
    // row is still read after it flips.)
    MenuItem only = action("Only my games", [this]() {
        m_settings.playersMine = !m_settings.playersMine;
        m_settings.save();
        openPlayerList(); // (again, the other list)
    });
    only.stay = true;
    only.value = [this]() { return tr(m_settings.playersMine ? "On" : "Off"); };
    items.push_back(std::move(only));
    MenuItem alerts = toggle("Tell me when people come online", [this]() { return m_settings.nextendoAlerts; }, [this]() {
        m_settings.nextendoAlerts = !m_settings.nextendoAlerts;
        m_settings.save();
    });
    items.push_back(std::move(alerts));
    for (const Row& row : rows) {
        const auto titles = row.titles;
        MenuItem item = action(row.name, [this, titles]() {
            int page = -1, index = -1;
            auto consider = [&](int p) {
                const auto& list = pageGames(p);
                for (size_t i = 0; i < list.size(); ++i)
                    for (std::uint64_t id : titles)
                        if (list[i].id == id) {
                            page = p;
                            index = static_cast<int>(i);
                            return true;
                        }
                return false;
            };
            if (!consider(m_page)) {
                for (int p = 0; p < pageCount(); ++p)
                    if (!pageHidden(p) && consider(p)) break;
                if (page < 0)
                    for (int p = 0; p < pageCount(); ++p)
                        if (consider(p)) break;
            }
            if (page < 0) {
                say("This game isn't on the console.");
                return;
            }
            closeMenu();
            if (page != m_page) {
                m_sels[page] = index; // goToPage reads the selection after the page changes
                goToPage(page, 0);
            } else {
                select(index);
            }
        });
        item.stay = true; // a game that isn't installed leaves the list up
        item.value = [n = row.players]() { return std::to_string(n); };
        items.push_back(std::move(item));
    }
    if (rows.empty() && !m_settings.playersMine) {
        say("Nextendo's game list didn't come through.");
        return;
    }
    if (rows.empty()) items.push_back(info("Nobody's playing your games right now.", []() { return std::string(); }));
    openMenu(trf("Nextendo · {n} online", {std::to_string(m_playersTotal)}), std::move(items));
}

void CardsActivity::activateTop(int index) {
    press(0, index);
    switch (index) {
        case kTopMenu: openDots(); break;
        case kTopDiscord: openDiscord(); break;
        case kTopSort:
            if (m_page == kGames) {
                int at = 0;
                for (int i = 0; i < kSorts; ++i)
                    if (kSortCycle[i] == m_settings.sort) at = i;
                sortGames(kSortCycle[(at + 1) % kSorts]);
                m_settings.save();
                m_audio.play("toggle_on");
                say(trf("Sorted by {s}", {tr(kSortNames[m_settings.sort])})); // (which one it is now)
            } else {
                switchPage(1);
            }
            break;
        case kTopUser: openProfile(); break; // (CardsNX's profile: every account, Manage)
        case kTopPlayers: openPlayerList(); break;
        case kTopBell: openNotifications(); break;
        case kTopMusic: openMusic(); break;
        case kTopPower: openPower(); break;
        case kTopGear: openSettings(); break;
        default: break;
    }
}

void CardsActivity::activateBottom(int index) {
    press(2, index);
    switch (index) {
        case 0: play(); break;
        case 1: openOptions(); break;
        case 2: // the grid view
            m_pageGridOpen = true;
            m_pageGridIn = 0.f;
            m_pageGridScroll = std::max(0.f, static_cast<float>(sel() / 7) * (((1152.f - 120.f) / 7.f) * 1.4f + 46.f) - 150.f);
            m_audio.play("show_modal");
            break;
        case 3:
#ifdef SWITCHU_MENU
            if (m_settings.panelApp == "news") {
                openNews();
            } else if (const Game* card = panelCard()) {
                const Game copy = *card;
                openCard(copy);
            } else if (!m_settings.panelApp.empty()) {
                say("That app isn't here any more: + on a card to choose another.");
            }
#else
            m_settings.save();
            app().requestExit();
#endif
            break;
        case 4: // Material 3's Album button: this game's pictures and videos
            if (const Game* g = current()) {
                m_galleryApp = g->id;
                openGallery(3);
            }
            break;
        default: break;
    }
}

// Text is cached per font as pictures (144 or 4 MB at most). A full cache
// stops making new ones and text went missing for a frame (a flicker), so the
// least used go just before it fills. Not sooner: trimmed past 120, a screen
// with more text than that lost some every frame and drew it again (140-280 ms
// frames in build 132's log). Freed textures wait out the frames in flight
// themselves (nxui), so nothing waits for the GPU.
void CardsActivity::keepTextCachesSmall() {
    // Housekeeping only, and rarely: trims used to run whenever a font passed
    // 136 strings or 3.75 MB and cut deep (to 108 / 3 MB), so the trimmed
    // strings were shaped and uploaded again the next frames and the caches
    // swung between full and trimmed — the "text cache trims" that showed up
    // in perf.log as 10-200 ms frames. Trim shallowly (just below what asked
    // for it), at most every couple of seconds, and count the bytes the way
    // the fonts do (their limits scale up at 1080p; the old check didn't, so
    // on a TV it trimmed every frame and freed nothing).
    static std::uint64_t s_lastTrim = 0;
    const std::uint64_t now = armGetSystemTick();
    const bool cooling = s_lastTrim != 0
        && armTicksToNs(now - s_lastTrim) < 2'000'000'000ULL;
    auto keep = [&](nxui::Font& f) {
        const float scale2 = f.pixelScale() * f.pixelScale();
        const std::size_t triggerBytes = static_cast<std::size_t>(
            static_cast<float>((3u << 20) + (768u << 10)) * scale2);
        const bool over = f.cacheEntryCount() > 136 || f.cacheBytes() > triggerBytes;
        if (!f.maintenanceRequested() && (!over || cooling)) return;
        s_lastTrim = now;
        f.trimCache(124, 3u << 20); // (trimCache scales its byte limit too)
    };
    for (nxui::Font* f : {&m_fTitle, &m_fPlay, &m_fLabel, &m_fPill, &m_fBody, &m_fBadge, &m_fCount}) keep(*f);
    if (m_headFont) { // Material 3's big title: a game's name each, so a short memory (1 MB)
        const float scale2 = m_fHead.pixelScale() * m_fHead.pixelScale();
        if (m_fHead.cacheEntryCount() > 40 || m_fHead.cacheBytes() > static_cast<std::size_t>((1u << 20) * scale2))
            m_fHead.trimCache(28, 3u << 18);
    }
#ifdef SWITCHU_MENU
    // Discord, Social and the keyboard draw with HomeNX's font: nothing trimmed
    // its cache, and once full no new channel names or messages showed.
    if (m_hxFonts) {
        keep(m_hxFont);
        keep(m_hxSmall);
    }
    if (m_social) {
        keep(m_socFont);
        keep(m_socSmall);
    }
#endif
}

// ---------------------------------------------------------------- input: popups and settings

void CardsActivity::closePopup() {
#ifdef SWITCHU_MENU
    if (m_bootMemoryWarning) return;
#endif
    if (auto back = std::exchange(m_switubeTrackBack, {})) back();
    else closeMenu(); // (homenx: what it showed fades out)
}

bool CardsActivity::updatePopup() {
    if (m_menu.empty()) return false;
    if (m_menuSel >= 0 && m_menuSel < static_cast<int>(m_menu.size()) &&
        m_menu[m_menuSel].songOptions && app().input().isDown(nxui::Button::X)) {
        auto open = m_menu[m_menuSel].songOptions;
        open();
        return true;
    }
    listInput(m_menu, m_menuSel, [this]() {
        closePopup(); // (a list it opens clears the ghost)
        m_menuBack = nullptr;
    }, [this]() {
        if (m_switubeTrackBack) { // (YouTube Music's lists: back to the one before)
            m_menuBack = nullptr;
            closePopup();
            return;
        }
        auto back = std::move(m_menuBack); // (B: the list before, when there is one)
        m_menuBack = nullptr;
        closePopup();
        if (back) back();
    });
    return true;
}

void CardsActivity::listInput(std::vector<MenuItem>& items, int& sel, const std::function<void()>& close,
                             const std::function<void()>& back) {
    auto& in = app().input();
    using B = nxui::Button;
    const int n = static_cast<int>(items.size());
    if (n == 0) return;
    sel = std::clamp(sel, 0, n - 1);
    if ((in.isDown(B::DUp) || in.isDown(B::LStickU)) && sel > 0) {
        --sel;
        m_audio.play("navigation");
    }
    if ((in.isDown(B::DDown) || in.isDown(B::LStickD)) && sel < n - 1) {
        ++sel;
        m_audio.play("navigation");
    }
    MenuItem& item = items[(size_t)sel];
    const bool left = in.isDown(B::DLeft) || in.isDown(B::LStickL);
    const bool right = in.isDown(B::DRight) || in.isDown(B::LStickR);
    if ((left || right) && (item.kind == MenuItem::Choice || item.kind == MenuItem::Slider) && item.change) {
        item.change(left ? -1 : 1);
        m_audio.play("navigation");
    }
    if (in.isDown(B::B)) {
        m_audio.play("hide_modal");
        if (back) back();
        else close();
        return;
    }
    const bool popup = &items == &m_menu; // (B from what its rows open: this list again)
    if (in.isDown(B::X) && item.onX) {
        auto run = item.onX; // (it may open the list again)
        if (popup) armBackToList(item);
        run();
        endBackArm();
        return;
    }
    if (in.isDown(B::Y) && item.onY) {
        auto run = item.onY;
        if (popup) armBackToList(item);
        run();
        endBackArm();
        return;
    }
    if (in.isDown(B::A)) {
        if (item.kind == MenuItem::Toggle || item.kind == MenuItem::Choice || item.kind == MenuItem::Slider) {
            if (item.change) item.change(1);
            m_audio.play(item.kind == MenuItem::Toggle && item.level && item.level() < 0.5f ? "toggle_off" : "toggle_on");
        } else if (item.kind == MenuItem::Action && item.run) {
            auto run = item.run; // close() may take the list (and the row) away
            if (popup) armBackToList(item);
            if (!item.stay) close();
            else m_audio.play("activation");
            run();
            endBackArm();
        }
    }
}

float CardsActivity::sheetRowY(const std::vector<MenuItem>& rows, size_t index) {
    float y = 0.f;
    for (size_t i = 0; i < index && i < rows.size(); ++i) y += rows[i].kind == MenuItem::Header ? kHeadH : kRowH;
    return y;
}

bool CardsActivity::updateSheet(float dt) {
    auto& in = app().input();
    using B = nxui::Button;
    if (m_sheet.empty()) return false;
    const int sections = static_cast<int>(m_sheet.size());
    auto rows = [this]() -> std::vector<MenuItem>& { return m_sheet[(size_t)m_sheetSec].rows; };
    while (m_sheetRow + 1 < static_cast<int>(rows().size()) && rows()[(size_t)m_sheetRow].kind == MenuItem::Header)
        ++m_sheetRow; // (a heading can't be chosen: the row under it)
    auto goSection = [&](int s) {
        s = (s + sections) % sections;
        if (s == m_sheetSec) return;
        m_sheetSec = s;
        m_sheetRow = 0;
        m_sheetScroll = 0.f;
        m_sheetRowsIn = m_settings.motion ? 0.f : 1.f;
        m_audio.play("tab_transition");
    };
    bool up = in.isDown(B::DUp) || in.isDown(B::LStickU);
    bool down = in.isDown(B::DDown) || in.isDown(B::LStickD);
    const bool left = in.isDown(B::DLeft) || in.isDown(B::LStickL);
    const bool right = in.isDown(B::DRight) || in.isDown(B::LStickR);
    // Held: after a moment it keeps going, as the cards do.
    const bool upHeld = in.isHeld(B::DUp) || in.isHeld(B::LStickU), downHeld = in.isHeld(B::DDown) || in.isHeld(B::LStickD);
    if (up || down) {
        m_sheetRepeat = 0.38f;
    } else if (upHeld != downHeld && (m_sheetRepeat -= dt) <= 0.f) {
        m_sheetRepeat = 0.07f;
        up = upHeld;
        down = downHeld;
    }
    if (up || down || left || right) m_sheetFree = false; // (the chosen row leads the list again)
    if (in.isDown(B::L) || in.isDown(B::ZL)) goSection(m_sheetSec - 1);
    if (in.isDown(B::R) || in.isDown(B::ZR)) goSection(m_sheetSec + 1);
    if (in.isDown(B::B)) {
        if (m_sheetOnRows) {
            m_sheetOnRows = false;
            m_audio.play("navigation");
        } else {
            m_sheetOpen = false;
            m_audio.play("hide_modal");
        }
        return true;
    }
    if (!m_sheetOnRows) {
        if (up) goSection(m_sheetSec - 1);
        if (down) goSection(m_sheetSec + 1);
        if ((right || in.isDown(B::A)) && !rows().empty()) {
            m_sheetOnRows = true;
            m_audio.play("navigation");
        }
        return true;
    }
    const int n = static_cast<int>(rows().size());
    auto stepRow = [&](int by) { // (past the headings)
        int to = m_sheetRow + by;
        while (to >= 0 && to < n && rows()[(size_t)to].kind == MenuItem::Header) to += by;
        if (to < 0 || to >= n) return;
        m_sheetRow = to;
        m_audio.play("navigation");
    };
    if (up) stepRow(-1);
    if (down) stepRow(1);
    if (left || right || in.isDown(B::A)) takeFacts(true); // (a row changes what the console has: that first)
    MenuItem& item = rows()[(size_t)std::clamp(m_sheetRow, 0, n - 1)];
    const bool steps = item.kind == MenuItem::Choice || item.kind == MenuItem::Slider;
    if (left) {
        if (steps && item.change) {
            item.change(-1);
            m_audio.play("navigation");
        } else {
            m_sheetOnRows = false;
            m_audio.play("navigation");
        }
    }
    if (right && steps && item.change) {
        item.change(1);
        m_audio.play("navigation");
    }
    if (in.isDown(B::A)) {
        if (item.kind == MenuItem::Action && item.run) {
            m_audio.play("activation");
            auto run = item.run;
            run();
        } else if (item.change && item.kind != MenuItem::Info) {
            item.change(1);
            m_audio.play(item.kind == MenuItem::Toggle && item.level && item.level() < 0.5f ? "toggle_off" : "toggle_on");
        }
    }
    return true;
}

// ---------------------------------------------------------------- touch

bool CardsActivity::handleTouch() {
    auto& in = app().input();
    if (m_pickOpen) return pickerTouch(); // (over Settings too)
    if (m_profileOpen) { // the profile: its buttons; a tap beside it closes it
        if (in.touchUp()) {
            const float x = in.touchX(), y = in.touchY();
            int hit = -1, account = -1;
            for (int i = 0; i < profileButtons(); ++i)
                if (profileButtonRect(i, profileButtons()).contains(x, y)) hit = i;
            for (int i = 0; i < static_cast<int>(m_profileUsers.size()); ++i)
                if (profileAccountRect(i, static_cast<int>(m_profileUsers.size())).contains(x, y)) account = i;
            if (account >= 0) {
                m_profileRow = 0;
                m_profileUser = account;
                profileAccount(account);
            } else if (hit >= 0) {
                m_profileRow = 1;
                m_profileSel = hit;
                profileButton(hit);
            } else if (!kProfileBox.contains(x, y)) {
                m_profileOpen = false;
                m_audio.play("hide_modal");
            }
        }
        return in.isTouching() || in.touchUp();
    }
    if (m_trophyOpen) { // Achievements: a tap beside it closes it
        if (in.touchUp() && !kTrophyBox.contains(in.touchX(), in.touchY())) {
            m_trophyOpen = false;
            m_audio.play("hide_modal");
        }
        return in.isTouching() || in.touchUp();
    }
    if (m_spQrOpen) { // a tap closes the Spotify sign-in
        if (!in.touchUp()) return in.isTouching();
        closeSpotifyQr();
        return true;
    }
    if (m_qrOpen) { // a tap closes the companion app's code
        if (!in.touchUp()) return in.isTouching();
        closeCompanionQr();
        return true;
    }
    const float x = in.touchX(), y = in.touchY();
    auto inCircle = [&](float cx, float cy, float r) { return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r; };
    // Where a row was tapped: a toggle flips, a choice steps (left half back,
    // right half on), a slider goes to the finger, an action runs.
    auto tapRow = [&](MenuItem& item, const nxui::Rect& row, float sliderX, float sliderW) {
        takeFacts(true); // (see updateSheet)
        switch (item.kind) {
            case MenuItem::Toggle:
                if (item.change) item.change(1);
                m_audio.play("toggle_on");
                return false;
            case MenuItem::Choice:
                if (item.change) item.change(x < row.x + row.width * 0.5f ? -1 : 1);
                m_audio.play("navigation");
                return false;
            case MenuItem::Slider:
                if (item.change && item.level) {
                    const int want = static_cast<int>(std::lround(clamp01((x - sliderX) / sliderW) * 10.f)) * 10;
                    const int now = static_cast<int>(std::lround(item.level() * 100.f));
                    if (want != now) item.change((want - now) / 10);
                }
                m_audio.play("navigation");
                return false;
            case MenuItem::Action:
                return true;
            default:
                return false;
        }
    };

    if (m_notifOpen) {
        if (in.touchUp()) {
            m_notifOpen = false;
            m_audio.play("hide_modal");
        }
        return in.isTouching() || in.touchUp();
    }
    if (m_sheetOpen) {
        if (in.touchDown()) {
            m_sheetDragY = y;
            m_sheetDragFrom = m_sheetScroll;
            m_sheetDragging = false;
        }
        if (in.isTouching() && x >= kRowsX - 10.f && kSheet.contains(x, y)) { // dragging the rows: they follow
            if (!m_sheetDragging && std::abs(y - m_sheetDragY) > 12.f) m_sheetDragging = true;
            if (m_sheetDragging) {
                auto& rows = m_sheet[(size_t)m_sheetSec].rows;
                const float most = std::max(0.f, sheetRowY(rows, rows.size()) - (kRowsBottom - kSheetTop));
                m_sheetScroll = std::clamp(m_sheetDragFrom - (y - m_sheetDragY), 0.f, most);
                m_sheetFree = true;
            }
            return true;
        }
        if (!in.touchUp()) return in.isTouching();
        if (m_sheetDragging) { // (let go after a drag: nothing chosen)
            m_sheetDragging = false;
            return true;
        }
        if (!kSheet.contains(x, y)) {
            m_sheetOpen = false;
            m_audio.play("hide_modal");
            return true;
        }
        if (x < kRowsX - 10.f) { // a section
            const int s = static_cast<int>((y - kSheetTop) / secH(m_sheet.size()));
            if (y >= kSheetTop && s >= 0 && s < static_cast<int>(m_sheet.size()) && s != m_sheetSec) {
                m_sheetSec = s;
                m_sheetRow = 0;
                m_sheetScroll = 0.f;
                m_sheetRowsIn = m_settings.motion ? 0.f : 1.f;
                m_audio.play("tab_transition");
            }
            m_sheetOnRows = false;
            return true;
        }
        auto& rows = m_sheet[(size_t)m_sheetSec].rows;
        int r = 0;
        while (r < static_cast<int>(rows.size()) && y - kSheetTop + m_sheetScroll >= sheetRowY(rows, (size_t)r + 1)) ++r;
        if (y < kSheetTop || y > kRowsBottom || r >= static_cast<int>(rows.size()) || rows[(size_t)r].kind == MenuItem::Header) return true;
        m_sheetOnRows = true;
        m_sheetRow = r;
        const nxui::Rect row{kRowsX, kSheetTop + sheetRowY(rows, (size_t)r) - m_sheetScroll, kRowsW, kRowH - 8.f};
        if (tapRow(rows[(size_t)r], row, row.x + row.width - 18.f - 220.f, 220.f) && rows[(size_t)r].run) {
            m_audio.play("activation");
            auto run = rows[(size_t)r].run;
            run();
        }
        return true;
    }
    if (m_quickOpen) return quickTouch();
    if (m_powerOpen) return powerTouch();
    if (m_dotsOpen) return dotsTouch();
    if (m_musicOpen) return musicTouch();
    if (m_pickOpen) return pickerTouch();
    if (m_optOpen) return optionsTouch();
    if (!m_menu.empty()) {
        if (!in.touchUp()) return in.isTouching();
        nxui::Rect box;
        float rowH = 56.f;
        popupGeometry(m_menu.size(), box, rowH, m_switubeBrowseOpen);
        if (m_switubeBrowseOpen && box.contains(in.touchStartX(), in.touchStartY()) &&
            std::abs(in.touchDeltaY()) > rowH * 0.55f) {
            const int rows = static_cast<int>(std::round(in.touchDeltaY() / rowH));
            m_menuSel = std::clamp(m_menuSel - rows, 0, static_cast<int>(m_menu.size()) - 1);
            return true;
        }
        if (!box.contains(x, y)) {
            closePopup();
            m_audio.play("hide_modal");
            return true;
        }
        const auto visibleRows = m_switubeBrowseOpen ? kMusicPopupRows : kPopupRows;
        const int top = static_cast<int>(popupTop(m_menu.size(), m_menuSel, visibleRows));
        const int shownRow = static_cast<int>((y - box.y - 66.f) / rowH), row = top + shownRow;
        if (y < box.y + 66.f || shownRow >= static_cast<int>(visibleRows) || row < 0 || row >= static_cast<int>(m_menu.size()))
            return true;
        m_menuSel = row;
        MenuItem& item = m_menu[(size_t)row];
        const nxui::Rect r{box.x + 14.f, box.y + 66.f + rowH * static_cast<float>(shownRow), box.width - 28.f, rowH - 6.f};
        if (item.songOptions && x >= r.x + r.width - 80.f) {
            auto open = item.songOptions;
            open();
            return true;
        }
        if (tapRow(item, r, r.x + r.width - 18.f - 150.f, 150.f) && item.run) {
            auto run = item.run;
            armBackToList(item);
            if (!item.stay) {
                closeMenu();
                m_menuBack = nullptr;
            }
            run();
            endBackArm();
        }
        return true;
    }
    if (m_moving && !m_moveTouch) { // a tap puts it down
        if (in.touchUp()) finishMove(true);
        return in.isTouching() || in.touchUp();
    }
    // Dragging a picked-up card (WiiUMenuApp's touch edit drag): the grid's tile
    // stays under the finger and the cell under it is where it goes; held 0.45 s
    // at the grid's side, the page turns (and keeps turning). The row: it goes
    // a card along per card's width dragged. Let go: it's put down.
    if (m_moving) {
        if (in.touchUp() || !in.isTouching()) {
            finishMove(true);
            return true;
        }
        m_moveTouchX = x;
        m_moveTouchY = y;
        const int n = static_cast<int>(games().size());
        if (gridOn()) {
            const float pitchX = m_gridCellW + m_gridPadX, pitchY = m_gridCellH + m_gridPadY;
            const int col = std::clamp(static_cast<int>(std::floor((x - m_gridOriginX + m_gridPadX * 0.5f) / pitchX)), 0, m_gridCols - 1);
            const int row = std::clamp(static_cast<int>(std::floor((y - m_gridOriginY + m_gridPadY * 0.5f) / pitchY)), 0, m_gridRows - 1);
            const int to = std::min(n - 1, m_gridShown * m_gridPer + row * m_gridCols + col);
            if (m_gridSlideT >= 1.f && to != sel()) select(to);
            constexpr float kEdgeZone = 48.f, kEdgeHoldDelay = 0.45f;
            const float right = m_gridOriginX + m_gridCols * m_gridCellW + (m_gridCols - 1) * m_gridPadX;
            const int dir = x < m_gridOriginX + kEdgeZone ? -1 : x > right - kEdgeZone ? 1 : 0;
            if (dir != m_moveEdgeDir) { // (m_moveEdgeHold: when it came to this edge)
                m_moveEdgeDir = dir;
                m_moveEdgeHold = m_time;
            } else if (dir && m_time - m_moveEdgeHold >= kEdgeHoldDelay) {
                m_moveEdgeHold = m_time;
                gridPage(dir, false);
            }
        } else {
            const float d = wheelOn() ? y - in.touchStartY() : x - in.touchStartX();
            const int to = std::clamp(m_moveTouchFrom + static_cast<int>(std::lround(d / rowPitch())), 0, n - 1);
            if (to != sel()) select(to);
        }
        updateMove(0.f);
        return true;
    }

    if (m_crossInfo) { // the details panel: a button runs; outside it, it closes
        if (!in.touchUp()) return in.isTouching();
        constexpr float kPanelX = 1280.f - 560.f;
        if (x < kPanelX) {
            m_crossInfo = false;
            m_audio.play("hide_modal");
            return true;
        }
        const auto actions = crossInfoActions();
        const float bx = kPanelX + 32.f, bw = (560.f - 64.f) / static_cast<float>(std::max<size_t>(1, actions.size()));
        if (y >= 720.f - 92.f && y < 720.f - 28.f) {
            const int i = static_cast<int>((x - bx) / bw);
            if (i >= 0 && i < static_cast<int>(actions.size())) {
                m_crossInfoSel = i;
                m_audio.play("activation");
                auto run = actions[(size_t)i].run;
                run();
            }
        }
        return true;
    }
    if (m_chanOpen) return channelTouch(x, y);
    if (m_settings.xmbView && y >= 95.f) return crossTouch(x, y); // (the bar: as always, below)
    if (in.touchDown()) {
        m_touchOnCards = m3() ? !m_railWant && y > 140.f && y < 526.f && x > 112.f
                              : y > 100.f && y < (gridOn() || noPanel() ? 690.f : 490.f);
        m_touchScroll = m_scroll;
        m_dragging = false;
        m_gridDrag = 0.f;
        if (gridOn()) { // the pages stop under the finger, where they are
            const float at = m_gridSlideT < 1.f ? gridPageDx(m_gridShown) : m_gridSettle;
            m_gridSlideT = 1.f;
            m_gridBump = 0.f;
            m_gridBumpT = -1.f;
            m_gridGrab = m_gridDrag = at;
            m_gridSettle = m_gridSettleV = 0.f;
        }
        m_flingV = 0.f; // (a finger stops a glide)
        m_touchTrail.clear();
        m_holdIndex = -1;
        for (int i = 0; m_touchOnCards && i < static_cast<int>(games().size()); ++i) {
            nxui::Rect card;
            float t = 0.f;
            if (cardRect(i, card, t) && card.contains(x, y)) m_holdIndex = i;
        }
    }
    // The finger's trail, for its speed when it lets go (the last ~100 ms).
    if (in.isTouching() || in.touchUp()) {
        m_touchTrail.push_back({m_time, wheelOn() ? y : x}); // (the wheel is dragged up and down)
        while (m_touchTrail.size() > 2 && m_time - m_touchTrail.front().first > 0.1f) m_touchTrail.pop_front();
    }
    // A card held still 0.55 s is picked up (SwitchU's long press), and moves with the finger.
    if (m_holdIndex >= 0 && in.isTouching()) {
        if (m_dragging || std::abs(in.touchDeltaX()) > 18.f || std::abs(in.touchDeltaY()) > 18.f) {
            m_holdIndex = -1;
        } else if (in.touchDuration() >= 0.55f && m_holdIndex < static_cast<int>(games().size())) {
            const int i = m_holdIndex;
            m_holdIndex = -1;
            m_zone = Zone::Cards;
            if (i != sel()) select(i);
            startMove();
            if (m_moving) {
                m_moveTouch = true;
                m_moveTouchFrom = sel();
                m_moveTouchX = x;
                m_moveTouchY = y;
            }
            return true;
        }
    }
    // The grid: a sideways swipe drags the page; let go past a third of a tile
    // and the next page slides in (the same cell on it), else it springs back.
    if (gridOn() && m_touchOnCards && (in.isTouching() || in.touchUp())) {
        const float dx = x - in.touchStartX();
        if (in.isTouching()) {
            if (!m_dragging && std::abs(dx) > 14.f) m_dragging = true;
            if (m_dragging) {
                // It follows the finger; past the first or last page, stiffly.
                const int pages = (static_cast<int>(games().size()) + m_gridPer - 1) / m_gridPer;
                float off = m_gridGrab + dx;
                if ((off > 0.f && m_gridShown == 0) || (off < 0.f && m_gridShown >= pages - 1)) off *= 0.35f;
                m_gridDrag = off;
            }
            return true;
        }
        if (m_dragging) {
            m_dragging = false;
            const float offset = m_gridDrag;
            m_gridDrag = 0.f;
            gridTouchRelease(offset, touchSpeed());
            return true;
        }
        // A tap: the pages ease on from where they were caught.
        m_gridSettle = m_gridDrag;
        m_gridDrag = 0.f;
    }
    // Dragging the row: it follows the finger, the card under the middle is chosen.
    if (!gridOn() && in.isTouching() && m_touchOnCards) {
        const float dx = wheelOn() ? y - in.touchStartY() : x - in.touchStartX();
        if (!m_dragging && std::abs(dx) > 14.f) m_dragging = true;
        if (m_dragging && !games().empty()) {
            const float last = static_cast<float>(games().size() - 1);
            m_scroll = std::clamp(m_touchScroll - dx / rowPitch(), -0.35f, last + 0.35f);
            const int near = std::clamp(static_cast<int>(std::lround(m_scroll)), 0, static_cast<int>(last));
            if (near != sel()) select(near);
        }
        return true;
    }
    if (!in.touchUp()) return false;
    if (m_dragging) { // let go: it glides on with the finger's speed, else settles on the nearest card
        m_dragging = false;
        if (!gridOn()) {
            const float v = -touchSpeed() / rowPitch(); // (cards a second; the row moves against the finger)
            m_flingV = std::abs(v) > 2.f ? std::clamp(v, -40.f, 40.f) : 0.f;
        }
        return true;
    }

    // A tap.
    if (m_touchOnCards) {
        for (int i = 0; i < static_cast<int>(games().size()); ++i) {
            nxui::Rect card;
            float t = 0.f;
            if (!cardRect(i, card, t) || !card.contains(x, y)) continue;
            m_zone = Zone::Cards;
            if (i == sel() && channelScreenOn()) {
                openChannel();
            } else if (i == sel()) {
                press(1, i);
                play();
            } else {
                select(i);
            }
            return true;
        }
        return true;
    }
    if (m3()) { // Material 3: what was drawn where (drawRailM3, drawTopBarM3, drawPanelM3)
        const std::vector<RailEntry> rail = railEntries(m_railWant);
        for (const auto& [at, box] : m_railHit)
            if (box.contains(x, y) && at >= 0 && at < static_cast<int>(rail.size())) {
                m_zone = Zone::Top;
                m_onRail = true;
                m_railSel = at;
                activateRail(rail[(size_t)at]);
                return true;
            }
        if (m_railWant) { // opened out: a tap beside it closes it
            setRail(false);
            return true;
        }
        for (int i = 0; i < 4; ++i) {
            if (!m_chipHit[i].contains(x, y)) continue;
            m_zone = Zone::Top;
            m_onRail = false;
            m_topSel = kTopSort;
            if (m_page == kGames) {
                sortGames(kSortCycle[i]);
                m_settings.save();
                m_audio.play("toggle_on");
            } else {
                switchPage(1);
            }
            return true;
        }
        for (int i = 0; i < kTopCount; ++i)
            if (m_topHit[i].contains(x, y)) {
                m_zone = Zone::Top;
                m_onRail = false;
                m_topSel = i;
                activateTop(i);
                return true;
            }
        for (int i = 0; i < 5; ++i)
            if (m_bottomHit[i].contains(x, y)) {
                m_zone = Zone::Bottom;
                m_bottomSel = i;
                activateBottom(i);
                return true;
            }
        return true;
    }
    if (y < 95.f) { // the top bar
        int hit = -1;
        if (inCircle(kMenuX, kTopY, 40.f)) hit = kTopMenu;
        else if (inCircle(kDiscordX, kTopY, 40.f)) hit = kTopDiscord;
        else if (inCircle(kSortX, kTopY, 40.f)) hit = kTopSort;
        else if (m_userHit.contains(x, y)) hit = kTopUser;
        else if (m_settings.players && m_playersHit.contains(x, y)) hit = kTopPlayers;
        else if (inCircle(kBellX, kTopY, 32.f)) hit = kTopBell;
        else if (inCircle(kMusicX, kTopY, 40.f)) hit = kTopMusic;
        else if (inCircle(kPowerX, kTopY, 40.f)) hit = kTopPower;
        else if (inCircle(kGearX, kTopY, 40.f)) hit = kTopGear;
        if (hit >= 0) {
            m_zone = Zone::Top;
            m_topSel = hit;
            activateTop(hit);
        }
        return true;
    }
    if (kPanel.contains(x, y) && !noPanel()) { // the panel's buttons (the wheel has none)
        const float by = kPanel.y + 108.f, cy = by + 38.5f, right = kPanel.x + kPanel.width - 22.f;
        int hit = -1;
        if (nxui::Rect{kPanel.x + 22.f, by, 262.f, 77.f}.contains(x, y)) hit = 0;
        else if (inCircle(kPanel.x + 22.f + 262.f + 8.f + 38.5f, cy, 40.f)) hit = 1;
        else if (inCircle(right - 77.f - 8.f - 38.5f, cy, 40.f)) hit = 2;
        else if (inCircle(right - 38.5f, cy, 40.f)) hit = 3;
        if (hit >= 0) {
            m_zone = Zone::Bottom;
            m_bottomSel = hit;
            activateBottom(hit);
        }
        return true;
    }
    return true;
}

// ---------------------------------------------------------------- frame

void CardsActivity::watchdog() {
    nxui::moveToWorkerCores(); // above the workers: it mostly sleeps
    svcSetThreadPriority(CUR_THREAD_HANDLE, 0x2C);
    std::uint32_t serial = nxui::g_phaseSerial.load();
    std::uint64_t since = armGetSystemTick(), woke = since;
    const char* stuckIn = nullptr;
    while (!m_quit) {
        if (m_workersAsleep.load()) { // the console sleeps: nothing to watch, look twice a second
            svcSleepThread(500'000'000ULL);
            woke = since = armGetSystemTick();
            serial = nxui::g_phaseSerial.load();
            stuckIn = nullptr;
            continue;
        }
        svcSleepThread(50'000'000ULL);
        const std::uint64_t now = armGetSystemTick();
        const float away = ticksMs(now - woke) - 50.f;
        woke = now;
        char line[160];
        if (away > 1000.f) { // nothing in this process ran (the console slept, or HOME was paused)
            std::snprintf(line, sizeof(line), "watchdog: all of HOME was stopped for %.0f ms (the system, not CardsNX)", away);
            perfLine(line);
            serial = nxui::g_phaseSerial.load();
            since = now;
            stuckIn = nullptr;
            continue;
        }
        const std::uint32_t s = nxui::g_phaseSerial.load();
        if (s != serial) {
            if (stuckIn) {
                std::snprintf(line, sizeof(line), "watchdog: the screen's thread waited %.0f ms in \"%s\"",
                              ticksMs(now - since), stuckIn);
                perfLine(line);
            }
            serial = s;
            since = now;
            stuckIn = nullptr;
        } else if (!stuckIn && ticksMs(now - since) > 250.f) {
            stuckIn = nxui::g_phase.load();
        }
    }
}

void CardsActivity::perfMark(const char* step) {
    // The watchdog is told the step starting now (the one after this).
    static const char* const kSteps[] = {"start-up", "text caches", "pictures", "music", "scrolling", "lists",
                                         "updates and deleting", "downloads", "discord", "news", "buttons and screens"};
    for (size_t i = 0; i + 1 < sizeof(kSteps) / sizeof(kSteps[0]); ++i)
        if (std::strcmp(kSteps[i], step) == 0) {
            nxui::setPhase(kSteps[i + 1]);
            break;
        }
    const std::uint64_t now = armGetSystemTick();
    const float ms = ticksMs(now - m_perfMarkTick);
    if (ms > m_perfMarkMs) {
        m_perfMarkMs = ms;
        m_perfMarkName = step;
    }
    m_perfMarkTick = now;
}

void CardsActivity::onUpdate(float dt) {
    checkGameMusicJob();
    // Either stick moves through the games and every CardsNX menu (HomeNX's screens
    // in CardsNX already read their buttons before this).
    app().input().mergeRightStick();
    static const bool firstUpdate = (startStep("first update"), true);
    (void)firstUpdate;
    updateSpotify();
    updateSwitube();
#ifdef SWITCHU_MENU
    switchu::timebudget::poll(); // the clock, once the time service has a session to spare
    if (!m_startedOk && m_time > 3.f) {
        m_startedOk = true;
        std::error_code ec;
        std::filesystem::remove(kCardsStarting, ec);
        startLogEnd();
        if (g_safeStart && !std::filesystem::exists(kCardsSafe, ec)) { // (said once a boot)
            std::ofstream(kCardsSafe) << '1';
            notifyCard("CardsNX started in safe mode", "It crashed while starting. Music and online pictures are off until the console restarts.", "news");
        }
    }
    if (m_reopenSec >= 0) { // back from Nintendo's screen: Settings as it was, at once
        const int sec = m_reopenSec;
        m_reopenSec = -1;
        openSettings(sec);
        m_sheetRow = std::clamp(m_reopenRow, 0, std::max(0, static_cast<int>(m_sheet[(size_t)m_sheetSec].rows.size()) - 1));
        m_sheetOnRows = true;
        m_sheetIn = 1.f;
    }
    if (m_friendCodeJob.valid() && m_friendCodeJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        m_friendCode = m_friendCodeJob.get();
#endif
    if (m_videoCopyJob.valid() && m_videoCopyJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const std::string file = m_videoCopyJob.get();
        if (file.empty()) say("That video couldn't be read from the console's memory.");
        else if (m_galleryView && m_galleryAt == m_videoCopyAt && !m_video) playVideoFile(file); // (still looking at it)
    }
    if (m_reportJob.valid() && m_reportJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const long status = m_reportJob.get();
        say(status == 200   ? "Sent. Thank you! The HomeNX team sees it in #log-reports."
            : status == 429 ? "One report a minute: try again in a moment."
                            : "It couldn't be sent. It's on the SD card: HomeNX-bug-report.zip");
    }
    if (m_keyCheckJob.valid() && m_keyCheckJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const long status = m_keyCheckJob.get();
        if (status == 200) {
            say("The key works: pictures from SteamGridDB load now.");
            forgetAllArt(false); // (the cards shown now came without it)
        } else if (status == 401 || status == 403) {
            say("SteamGridDB refused this key. Copy it again from steamgriddb.com > Preferences > API.");
        } else {
            say("SteamGridDB didn't answer. Check the internet connection and try again.");
        }
    }
    // The game you came back from in its place before anything shows where it is: at once
    // without the game's still frame, else when it lets go (waited for if it's not in yet).
    if (m_backStatsJob.valid() && (!m_returnTex || m_time > 0.25f
                                   || m_backStatsJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready))
        takeBackStats();
    if (m_returnTex) { // the game's last picture: shown while HOME starts (the loading
                       // lag stays behind a still frame of the game), then it shrinks
                       // into its card while the cards rise in, as one movement.
        if (m_time > 0.25f) { // HOME is up: let go and play the return
            m_returnT += std::min(dt, 1.f / 30.f); // (a lagged frame doesn't skip the movement)
            if (m_returnT > 0.32f) {
                app().gpu().waitIdle(); // it may still be drawing
                m_returnTex.reset();
            }
        }
    }
    // Frame times for the log: the time since the last frame, and what the last one did.
    const std::uint64_t frameTick = armGetSystemTick();
    if (m_asleep) {
        // Asleep: no frame is drawn, so none is counted (every sleeping tick was
        // a "slow frame" line). The first frame after the wake counts from the
        // last sleeping tick, the one that read the wake.
    } else if (m_perfLastTick) {
        const float interval = ticksMs(frameTick - m_perfLastTick);
        ++m_perfFrames;
        m_perfWindow += interval;
        m_perfWorst = std::max(m_perfWorst, interval);
        // Calm/deep idle paces one turn in three to ~33 ms on purpose: only a
        // turn well past that is slow then (else 20 log lines a second).
        const bool paced = app().pacedTurns();
        const float slowAt = paced ? 40.f : 24.f;
        if (interval > (paced ? 40.f : 20.f)) ++m_perfSlow;
        if (interval > (paced ? 40.f : 34.f)) ++m_perfVerySlow;
        const auto waits = app().gpu().takeWaitStats();
        const auto frees = app().renderer().takeFreeStats();
        // A GPU that can't keep 60 frames a second (waiting over 22 ms a frame on it,
        // for a second or so): the glass goes plain and the background stays still for
        // this session. At 34 ms, consoles stuck at exactly 30 fps (33 ms) never got it.
        m_gpuWaitAvg += (std::min(waits.frameMs, 120.f) - m_gpuWaitAvg) * 0.05f;
        if (!m_gpuSlow && m_gpuWaitAvg > 22.f && m_time > 3.f && !m_leaving) {
            m_gpuSlow = true;
            char line[120];
            std::snprintf(line, sizeof(line), "the GPU is slow here (%.0f ms a frame): the glass is plain until HOME starts again",
                          m_gpuWaitAvg);
            perfLine(line);
        }
        if (interval > slowAt && m_settings.perfLog) {
            char line[460];
            std::snprintf(line, sizeof(line),
                          "slow frame %.1f ms: daemon %.1f, pictures %.1f (%d uploaded), discord %.1f, the rest of update %.1f "
                          "(most: %s %.1f), drawing %.1f (most: %s %.1f), outside update/draw %.1f (unattributed; measured GPU waits: frame %.1f, uploads %.1f; "
                          "%d freed in %.1f)",
                          interval, m_perfPumpMs, m_perfArtMs, m_perfUploads, m_perfDiscordMs,
                          std::max(0.f, m_perfUpdateMs - m_perfPumpMs - m_perfArtMs - m_perfDiscordMs), m_perfMarkName,
                          m_perfMarkMs, m_perfDrawMs, m_drawMarkName, m_drawMarkMs,
                          std::max(0.f, interval - m_perfUpdateMs - m_perfDrawMs), waits.frameMs, waits.uploadMs, frees.count,
                          frees.ms);
            perfLine(line);
        }
        if (m_perfWindow >= 10000.f) {
            // "fps" is the loop's turns (input and update, ~60 a second); "shown"
            // the frames really drawn (nxui's render tiers: fewer when still).
            const std::uint64_t shown = app().presentedFrames();
            char line[200];
            std::snprintf(line, sizeof(line),
                          "10 s: %.1f fps, %.1f shown/s%s, worst frame %.1f ms, %d over 20 ms, %d over 34 ms (chip %d C, GPU %d MHz)",
                          m_perfFrames * 1000.f / m_perfWindow, (shown - m_perfShownAt) * 1000.f / m_perfWindow,
                          app().deepIdle() ? " (deep idle)" : "", m_perfWorst, m_perfSlow, m_perfVerySlow,
                          chipTemperature(), gpuMhz());
            perfLine(line);
            m_perfShownAt = shown;
            m_perfFrames = m_perfSlow = m_perfVerySlow = 0;
            m_perfWindow = m_perfWorst = 0.f;
        }
    } else {
        char line[64];
        std::snprintf(line, sizeof(line), "first frame at %.0f ms", ticksMs(frameTick - m_perfCreateTick));
        perfLine(line);
    }
    m_perfLastTick = frameTick;
    m_perfMarkTick = frameTick;
    m_perfMarkMs = 0.f;
    m_perfMarkName = "";
    m_perfPumpMs = m_perfArtMs = m_perfDiscordMs = 0.f;
    m_perfUploads = 0;
    struct UpdateTimer {
        CardsActivity* self;
        std::uint64_t start;
        ~UpdateTimer() {
            self->perfMark("buttons and screens");
            self->m_perfUpdateMs = ticksMs(armGetSystemTick() - start);
        }
    } updateTimer{this, frameTick};

    // A slow frame no longer jumps everything ahead (it looked like stutter):
    // things move a little slower for a moment instead.
    dt = std::min(dt, 1.f / 30.f);
    m_wantPlayers.store(m_settings.players, std::memory_order_relaxed); // (read by worker 0)
#ifdef SWITCHU_MENU
    std::uint64_t t = armGetSystemTick();
    pumpDaemon();
    if (m_mtp.state() != m_mtpShown) { // (plugged in, unplugged: shown even in deep idle)
        m_mtpShown = m_mtp.state();
        app().requestRedraw();
    }
    m_perfPumpMs = ticksMs(armGetSystemTick() - t);
    if (m_asleep) return;
    if (m_discordTokenEntryPending) { // Discord > Sign in with a user session token
        m_discordTokenEntryPending = false;
        enterText("Discord user session token", "Enter your token below. It stays visible while typing.", std::string(), 512,
                  [this](const std::string& token) { m_discord.signInWithUserToken(token); }, m_discordPanel.get(), true);
    }
#endif
    // What the first frame doesn't need starts later, so HOME coming back from a
    // game doesn't hitch on it: the audio session (opening it and reading the
    // song were a stall on frames 2-3) at 1.5 s, the avatar at 3 s, and the
    // icons decoded on a thread meanwhile.
    if (m_startStage < 3) {
        if (m_startStage < 2 && m_time > 1.5f) {
            m_startStage = 2;
            if (!g_safeStart) {
                startStep("audio starting");
                m_audio.start();
                m_audio.setSounds(m_settings.sounds, m_settings.soundVolume);
                m_audio.setShuffle(m_settings.shuffle);
                m_audio.setRepeat(m_settings.repeat);
                applyMusicList();
                m_audio.setMusic(homeMusic(), m_settings.musicVolume);
                startStep("audio asked for");
            }
        } else if (m_startStage == 2 && m_time > 3.f) {
            m_startStage = 3;
            if (!g_safeStart) loadAvatar();
        }
    }
    if (m_avatarJob.valid() && m_avatarJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const Pixels px = m_avatarJob.get();
        auto tex = std::make_unique<nxui::Texture>();
        if (!px.rgba.empty() && tex->loadFromPixels(app().gpu(), app().renderer(), px.rgba.data(), px.w, px.h)) {
            m_avatar = std::move(tex);
            pictureArrived();
        }
    }
    // The icons' files arrived: into the RAM cache (each is decoded the first
    // time it's drawn, from memory).
    if (m_iconFilesJob.valid()
        && m_iconFilesJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        for (IconPixels& f : m_iconFilesJob.get()) {
            const std::string name = f.name;
            m_iconFiles[name] = std::move(f);
        }
        m_iconFilesJob = {};
    }
    // The small covers arrived: uploaded a few a frame (the upload is a copy
    // and a queue kick; the reading and decoding already happened off-thread).
    if (m_thumbsJob.valid()
        && m_thumbsJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        m_thumbUploads = m_thumbsJob.get();
        m_thumbsJob = {};
    }
    if (!m_thumbUploads.empty()) {
        app().gpu().beginTextureUploadBatch();
        for (int i = 0; i < 3 && !m_thumbUploads.empty(); ++i) {
            ThumbPixels& p = m_thumbUploads.front();
            if (!p.rgba.empty()) {
                auto tex = std::make_unique<nxui::Texture>();
                nxui::GpuDevice::EssentialScope essential;
                if (tex->loadFromPixels(app().gpu(), app().renderer(), p.rgba.data(), p.w, p.h)) {
                    m_thumbs[p.id] = {std::move(tex), m_time, p.kind, seedOf(p.rgba.data(), p.w, p.h)};
                    pictureArrived();
                }
            }
            m_thumbUploads.erase(m_thumbUploads.begin());
        }
        app().gpu().endTextureUploadBatch();
    }
    m_time += dt;
    if (!app().deepIdle()) m_decoTime += dt;
    updateNotices(dt);
    updateStorage();
    perfMark("start-up");
    keepTextCachesSmall();
    perfMark("text caches");
    const std::uint64_t tArt = armGetSystemTick();
    takeArt();
    // The chosen game's panel picture: asked again until it's here (scrolling fast cancels requests),
    // and its title picture again when its plain icon came only because another search was running.
    if (const Game* g = current()) {
        Art& a = m_art[g->id];
        if (!a.iconAsked && m_time >= a.retryAt && (!a.icon || (a.iconAgain && m_titleArt))) wantPanelIcon(*g);
    }
    m_perfArtMs = ticksMs(armGetSystemTick() - tArt);
    // Heat: at 60 C the bar's temperature turns red, and it's said once (again
    // after it has cooled below 55).
    if (m_temp >= 60 && !m_hotSaid) {
        m_hotSaid = true;
        say(trf("The Switch is hot ({degrees}°C): give it some air.", {std::to_string(m_temp)}));
        perfLine("hot: " + std::to_string(m_temp) + " C");
    } else if (m_temp >= 0 && m_temp < 55) {
        m_hotSaid = false;
    }
    perfMark("pictures");
    m_audio.update();
    if (std::string note = m_audio.takeNote(); !note.empty()) perfLine(note); // the device paused or woke
    perfMark("music");
    const bool motion = m_settings.motion;
    // A lagged frame doesn't skip through the animations: they take real time
    // (a 300 ms frame used to jump a 0.3 s movement to its end).
    auto step = [&](float& v, float seconds) { v = motion ? std::min(1.f, v + std::min(dt, 1.f / 30.f) / seconds) : 1.f; };
    // The cards wait for the game's picture to let go: the opening is one
    // movement (the frame shrinks into its card while the cards rise), not a
    // rise hidden behind a still frame.
    if (!m_returnTex || m_returnT > 0.f) step(m_intro, m_introFor);
    step(m_pageIn, 0.38f);
    step(m_detailIn, 0.25f);
    step(m_sheen, 0.8f);
    step(m_menuIn, cards::motion::kPopupOpen);
    step(m_taskIn, cards::motion::kPopupOpen);
    step(m_logIn, cards::motion::kPopupOpen);
    step(m_pressT, 0.22f);
    step(m_bgFade, 0.15f); // (was 0.45: the swap should feel instant)
    step(m_sheetIn, cards::motion::kSheetOpen);
    step(m_sheetRowsIn, 0.22f);
    step(m_quickIn, cards::motion::kSheetOpen);
    step(m_powerIn, cards::motion::kSheetOpen);
    step(m_dotsIn, cards::motion::kSheetOpen);
    step(m_optIn, cards::motion::kSheetOpen);
    step(m_optLevelIn, cards::motion::kLevelChange);
    step(m_pickIn, cards::motion::kSheetOpen);
    step(m_musicIn, cards::motion::kSheetOpen);
    if (m_musicOpen && (switubeOn() || spotifyOn() ? m_sp.playing : m_settings.music && !m_audio.paused())) {
        m_musicSpin = std::fmod(m_musicSpin + dt * 1.1f, 6.2831853f); // (the record turns)
        app().requestRedraw();
    }
    step(m_quickListIn, cards::motion::kPopupOpen);
#ifdef SWITCHU_MENU
    step(m_newsIn, cards::motion::kSheetOpen);
#endif
    // Closing: 1 -> 0 (motion off: gone at once).
    auto fade = [&](float& v, float seconds) { v = motion ? std::max(0.f, v - std::min(dt, 1.f / 30.f) / seconds) : 0.f; };
    fade(m_optOut, cards::motion::kClose);
    fade(m_menuOut, cards::motion::kClose);
    if (m_menu.empty() && m_menuOut <= 0.f) { // the list has finished closing
        m_menuGhost.clear();
        m_menuKeepDim = false;
    }
    const float target = static_cast<float>(sel());
    if (m_flingV != 0.f && !m_dragging && !gridOn() && !games().empty()) {
        // A flick: the row glides on, slowing (friction), the card under the
        // middle chosen as it passes; slow enough, it settles on the nearest.
        const float last = static_cast<float>(games().size() - 1);
        m_scroll += m_flingV * dt;
        m_flingV *= std::exp(-dt * 3.2f);
        if (m_scroll < 0.f || m_scroll > last) { // the end: it stops there
            m_scroll = std::clamp(m_scroll, 0.f, last);
            m_flingV = 0.f;
        }
        const int near = std::clamp(static_cast<int>(std::lround(m_scroll)), 0, static_cast<int>(last));
        if (near != sel()) select(near);
        if (std::abs(m_flingV) < 1.6f) m_flingV = 0.f; // (the easing below takes it onto the card)
    } else if (!m_dragging) {
        m_flingV = 0.f;
        m_scroll = motion ? m_scroll + (target - m_scroll) * (1.f - std::exp(-dt * 13.f)) : target;
        if (std::abs(m_scroll - target) < 0.001f) m_scroll = target;
    }
    updateGrid(dt);
    updateMove(dt);
    if (m_messageFor > 0.f) m_messageFor -= dt;

    // Pictures that didn't come are asked for again now and then — and the
    // shelf is covered by degrees right after HOME is up (1 → 3 → 6 → all
    // cards from the selection, a beat apart). The tiers wait for the opening
    // as well: nothing heavy runs behind the game's still frame.
    if ((!m_returnTex || m_returnT > 0.f) && (m_retryIn -= dt) <= 0.f) {
        if (m_artRadius < 12) {
            m_artRadius = m_artRadius < 3 ? 3 : m_artRadius < 6 ? 6 : 12;
            m_retryIn = 1.2f;
        } else {
            m_retryIn = 5.f;
        }
        wantArt();
    }
    // The real lists arrived (not while a card is being moved or launched).
    perfMark("scrolling");
    updateGameCard(dt);
    if (m_gamesChangedIn > 0.f && (m_gamesChangedIn -= dt) <= 0.f) {
        if (m_listJob.valid()) m_gamesChangedIn = 1.f; // after the one that's reading
        else startListRefresh(true);
    }
    if (m_listJob.valid() && !m_moving && !m_leaving
        && m_listJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        takeLists(m_listJob.get());
    if (m_wallJob.valid() && m_wallJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        Pixels px = m_wallJob.get();
        if (m_wallTex) app().gpu().waitIdle(); // the old one may still be drawing
        m_wallTex.reset();
        if (!px.rgba.empty()) {
            auto tex = std::make_unique<nxui::Texture>();
            if (tex->loadFromPixels(app().gpu(), app().renderer(), px.rgba.data(), px.w, px.h)) m_wallTex = std::move(tex);
        }
        pictureArrived(); // (or gone: drawn either way)
        if (!m_wallTex && !m_settings.wallpaper.empty()) say("That picture couldn't be read.");
    }
    if (m_lockJob.valid() && m_lockJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        Pixels px = m_lockJob.get();
        if (m_lockTex) app().gpu().waitIdle(); // the old one may still be drawing
        m_lockTex.reset();
        if (!px.rgba.empty() && !m_lockPicture.empty()) {
            auto tex = std::make_unique<nxui::Texture>();
            if (tex->loadFromPixels(app().gpu(), app().renderer(), px.rgba.data(), px.w, px.h)) m_lockTex = std::move(tex);
        }
        pictureArrived();
        if (!m_lockTex && !m_lockPicture.empty()) say("The lock screen picture couldn't be read.");
    }
    // Installed or downloaded meanwhile (an eShop download, an installer)? The background
    // service says so, but not always: the count of installed titles every 30 s while
    // nothing's being pressed. The .nro files only in the first look, after USB file
    // transfer and on the Homebrew page: walking switch/ every minute stalled the screen
    // for 250 ms each time (perf.log, build 173), system calls being what holds it up.
    if (m_listsStale && (m_changesIn -= dt) <= 0.f) {
        m_listsStale = false;
        m_changesIn = 6.f;
        startListRefresh(true);
    } else if (!m_listsStale && (m_changesIn -= dt) <= 0.f) {
        // (Every 5 minutes in deep idle: nobody is looking; the first press
        // brings the next check within 5 s, see onIdleDeep.)
        m_changesIn = app().deepIdle() ? 300.f : 30.f;
        if (!m_changesJob.valid() && !m_listJob.valid() && !m_leaving && m_time - m_lastActivity > 3.f) {
            const bool nros = m_changesChecks == 5;
            m_changesChecks = 0;
            const std::uint64_t knownNros = m_settings.nroHash;
            m_changesJob = std::async(std::launch::async, [nros, knownNros]() {
                offScreenCore();
                Changes c;
                c.titles = installedTitleCount();
                c.nroHash = nros ? homebrewHash() : knownNros;
                return c;
            });
        }
    }
    updateBluetoothAudio(dt);
    updateMtp();
    if (m_changesJob.valid() && m_changesJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const Changes c = m_changesJob.get();
        const bool nros = c.nroHash != m_settings.nroHash, titles = c.titles != m_settings.titles;
        if (nros || titles) {
            perfLine(nros ? "new or removed .nro apps: reading the lists again" : "installed titles changed: reading them again");
            startListRefresh(!nros);
        }
    }
    perfMark("lists");

    // Homebrew updates: the saved list at once; asked again a little after start.
    if (!m_updatesChecked && m_netReady && m_time > 20.f) {
        m_updatesChecked = true;
        checkHomebrewUpdates(false);
    }
    if (m_updatesJob.valid() && m_updatesJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        m_updates = m_updatesJob.get();
        int n = 0;
        for (Page p : {kHomebrew, kMedia}) for (const Game& g : m_pages[p]) n += nroUpdate(g) ? 1 : 0;
        if (n > 0 && !m_updatesSaved) // (known since last time: not said again)
            say(trf(n == 1 ? "{n} homebrew app has an update (+ on it, or Settings)." : "{n} homebrew apps have an update (+ on it, or Settings).",
                {std::to_string(n)}));
    }
    if (m_nroUpdateJob.valid()) {
        std::string name = m_nroUpdating;
        for (Page p : {kHomebrew, kMedia})
            for (const Game& g : m_pages[p])
                if (g.path == m_nroUpdating) name = g.name;
        if (m_nroUpdateJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            const std::string error = m_nroUpdateJob.get();
            if (error.empty()) {
                const std::string latestRaw = m_updates.count(m_nroUpdating) ? m_updates[m_nroUpdating].latest : std::string();
                const std::string latest = versionName(latestRaw);
                for (Page p : {kHomebrew, kMedia})
                    for (Game& g : m_pages[p])
                    if (g.path == m_nroUpdating) {
                        HomebrewApp app; // its own version now (a release called "latest" says nothing)
                        if (readHomebrew(g.path, app, false) && !app.version.empty()) g.version = app.version;
                        else if (!latest.empty()) g.version = latest;
                        m_thumbs.erase(g.id);
                        auto art = m_art.find(g.id); // its new icon
                        if (art != m_art.end()) {
                            art->second.card.reset();
                            art->second.icon.reset();
                            art->second.cardAsked = art->second.iconAsked = false;
                        }
                    }
                m_updates.erase(m_nroUpdating);
                try { // off the saved list too, or it was offered again at the next start
                    std::ifstream in(kUpdatesPath);
                    auto j = nlohmann::json::parse(in);
                    if (j.contains("apps") && j["apps"].is_object()) j["apps"].erase(m_nroUpdating);
                    if (!latestRaw.empty()) { // (see checkHomebrewUpdates)
                        if (!j.contains("installed") || !j["installed"].is_object()) j["installed"] = nlohmann::json::object();
                        j["installed"][m_nroUpdating] = latestRaw;
                    }
                    writeLater(kUpdatesPath, j.dump());
                } catch (...) {
                }
                saveLists(m_pages[kGames], homebrewToSave());
                m_audio.play("toggle_on");
                say(latest.empty() ? trf("{app} is updated to the latest version.", {name}) : trf("{app} is updated to {version}.", {name, latest}));
                wantArt();
            } else {
                say(trf("Couldn't update {app}: {error}", {name, error}));
                perfLine("homebrew update failed: " + m_nroUpdating + ": " + error);
            }
            m_nroUpdating.clear();
            if (!m_nroQueue.empty()) {
                const std::string next = m_nroQueue.front();
                m_nroQueue.erase(m_nroQueue.begin());
                updateNro(next);
            }
        } else {
            m_message = trf("Updating {app}  {n}%", {name, std::to_string(static_cast<int>(m_nroProgress.load() * 100.f))});
            m_messageFor = std::max(m_messageFor, 1.f);
        }
    }

    takeFacts(false); // Settings' view of the console arrived
    if (m_sdTestJob.valid() && m_sdTestJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        m_sdTestResult = m_sdTestJob.get();
        if (!m_sdTestResult.empty()) {
            if (m_task != Task::SdTest) say(m_sdTestResult); // (its panel shows it)
            perfLine("SD card test: " + m_sdTestResult);
        }
    }
    // Settings > Pictures > Save every picture now: done (you may have left Settings).
    if (m_saveAllJob.valid() && m_saveAllJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        m_saveAllJob.get();
        if (m_saveAllQuiet && m_saveAllStop) m_autoSaveAsked = false; // stopped by a press: again at the next quiet
        if (m_saveAllQuiet && !m_saveAllStop) {
            m_settings.picturesAt = static_cast<long long>(std::time(nullptr));
            m_settings.save();
        } else if (!m_saveAllStop) {
            const int got = m_saveAllGot.load(), all = m_saveAllTotal.load();
            say(trf(got < all ? "Saved {n} of {total} games' pictures: config/CardsNX/pictures (the rest have none online)"
                         : "Saved {n} of {total} games' pictures: config/CardsNX/pictures",
                {std::to_string(got), std::to_string(all)}));
        }
    }
    // SteamGridDB's games for the picker's Search: pick one, its pictures show.
    if (m_searchJob.valid() && m_searchJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const auto found = m_searchJob.get();
        if (found.empty()) {
            say(trf("Nothing on SteamGridDB for \"{words}\". Try fewer words.", {m_searchFor}));
        } else {
            std::vector<MenuItem> items;
            for (const auto& [id, name] : found) {
                const std::string query = "#" + std::to_string(id), label = name;
                items.push_back(action(name, [this, query, label]() {
                    m_pickLabel = label;
                    if (m_pickIconMode) openIconPicker(m_pickGame, m_pickIconKey, false, query);
                    else openTitlePicker(m_pickGame, m_pickCover, query, m_pickHero);
                }));
            }
            m_pickOpen = false; // (the list in its place; picking reopens it)
            openMenu(trf("Which game? \"{words}\"", {m_searchFor}), std::move(items));
        }
    }
    // Play times and last played, as the console has them now. Well after
    // HOME has settled: the queries for every game are one IPC each, and the
    // first seconds after a game are busy enough already.
    if (!m_statsAsked && !m_statsJob.valid() && m_time > 6.f && !m_leaving) { // (not while the last ask is still out)
        m_statsAsked = true;
        // At the console's start every game's; back from a game, that one's (the
        // rest are as saved: pdm takes one slow call per game).
        const std::uint64_t lastGame = std::strtoull(m_settings.lastGame.c_str(), nullptr, 16);
        bool known = false;
        for (const Game& g : m_pages[kGames]) known |= g.lastPlayed != 0;
#ifdef SWITCHU_MENU
        const bool every = m_atBoot || !known;
#else
        const bool every = true;
#endif
        m_statsEvery = every;
        std::vector<std::uint64_t> ids;
        for (int p : {static_cast<int>(kGames), static_cast<int>(kHomebrew), static_cast<int>(kMedia)})
            for (const Game& g : m_pages[p])
                if (g.path.empty() && g.action.empty() && (every || g.id == lastGame)) ids.push_back(g.id);
        const AccountUidLike who = m_user;
        m_statsUser = who;
        std::atomic<bool>* const stop = &m_jobsStop; // (the destructor waits for this job)
        std::atomic<bool>* const failed = &m_totalsFailed;
        m_statsJob = std::async(std::launch::async, [ids, who, stop, failed]() {
            offScreenCore();
            std::vector<PlayStat> out;
            // The console-wide last-played times count every profile's play: only the
            // fallback when the profile's own statistics can't be had.
            std::map<std::uint64_t, std::uint64_t> last;
            bool lastAsked = false;
            // Play time and launches as NX Activity Log counts them, from the play-event log
            // (one pass for all the games; the statistics call's play time differs).
            // Only once the profile's own statistics worked (the first game's), and not again
            // this boot after a pass that failed or hit its caps (it took up to 20 s).
            std::map<std::uint64_t, PlayTotal> totals;
            bool haveTotals = false, totalsAsked = failed->load();
            // What HOME's daemon counted: for software the console's log leaves out (NRO forwarders).
            const auto logged = loggedTitlePlay();
            auto fromLog = [&logged](PlayStat& s) {
                const auto t = logged.find(s.id);
                if (t == logged.end()) return false;
                s.seconds = t->second.seconds;
                s.launches = t->second.launches;
                s.last = t->second.last;
                return true;
            };
            for (const std::uint64_t id : ids) {
                PlayStatistics st;
                if (!playStatistics(id, who, st)) {
                    PlayStat s;
                    s.id = id;
                    if (fromLog(s)) out.push_back(s);
                    continue;
                }
                if (!st.perUser && !lastAsked) {
                    last = lastPlayTimes(ids);
                    lastAsked = true;
                }
                PlayStat s;
                s.id = id;
                const auto it = last.find(id);
                s.last = !st.perUser && it != last.end() ? it->second : st.last;
                s.seconds = st.seconds;
                s.launches = st.launches;
                if (st.perUser && !totalsAsked) {
                    totalsAsked = true;
                    haveTotals = playTotals(who, totals, stop);
                    if (!haveTotals) failed->store(true);
                }
                if (haveTotals && st.perUser) {
                    const auto t = totals.find(id);
                    s.seconds = t != totals.end() ? t->second.seconds : 0;
                    s.launches = t != totals.end() ? t->second.launches : 0;
                }
                if (!s.seconds && !s.last) fromLog(s); // (nothing in the console's log)
                out.push_back(s);
            }
            threadDone();
            return out;
        });
    }
    if (m_statsJob.valid() && m_statsJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        LibraryEdit edit(*this);
        const std::vector<PlayStat> stats = m_statsJob.get();
        // Asked for a profile that's been left since: not its values (they'd make the next
        // ask think the dates are known, and ask only one game). Ask again for this one.
        if (m_statsUser.uid[0] != m_user.uid[0] || m_statsUser.uid[1] != m_user.uid[1]) {
            m_statsAsked = false;
        } else {
            const std::uint64_t chosen = !games().empty() && sel() < static_cast<int>(games().size()) ? games()[(size_t)sel()].id : 0;
            for (auto& page : m_pages)
                for (Game& g : page)
                    for (const PlayStat& s : stats)
                        if (s.id == g.id && g.path.empty()) {
                            g.lastPlayed = s.last;
                            g.playSeconds = s.seconds;
                            g.launches = s.launches;
                        }
            if (m_settings.sort == 0 || m_settings.sort == 2) { // sorted by them: in the new order, the same one chosen
                sortGames(m_settings.sort, false);
                if (chosen) selectById(chosen);
            }
            // Achievements: what these stats reach, and what the daemon kept during a game. Only
            // games count: a media app's time (YouTube...) isn't play, for the daemon either.
            std::map<std::uint64_t, std::string> names;
            for (const auto& page : m_pages)
                for (const Game& g : page)
                    if (g.path.empty() && g.action.empty()) names[g.id] = g.name;
            std::set<std::uint64_t> gameIds, media;
            for (const Game& g : m_pages[kGames])
                if (g.path.empty() && g.action.empty() && !g.homebrew) gameIds.insert(g.id);
            for (const Game& g : m_pages[kMedia])
                if (g.path.empty() && g.action.empty()) media.insert(g.id);
            std::vector<PlayStat> played;
            for (const PlayStat& s : stats)
                if (gameIds.count(s.id)) played.push_back(s);
            const auto installed = static_cast<std::uint32_t>(gameIds.size());
            const bool every = m_statsEvery;
            const long long seenAt = m_settings.achSeenAt;
            m_achJob = std::async(std::launch::async, [played, names, every, seenAt, installed, media]() {
                offScreenCore();
                switchu::achievements::saveSkipped(media);
                Achieved got = collectAchievements(played, names, every, seenAt, installed);
                threadDone();
                return got;
            });
        }
    }
    if (m_achJob.valid() && m_achJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const Achieved got = m_achJob.get();
        if (got.newest > m_settings.achSeenAt) {
            m_settings.achSeenAt = got.newest;
            m_settings.save();
        }
        // Each one its own medal card (drawTrophyToast; many at once: one card for them all); the bell keeps them.
        if (got.unlocks.size() > 3) {
            int tier = 0, points = 0;
            for (const Achieved::Unlock& u : got.unlocks) {
                tier = std::max(tier, u.tier);
                points += u.points;
            }
            m_trophyToasts.push_back({trf("{count} achievements unlocked", {std::to_string(got.unlocks.size())}),
                                      tr("+ > Achievements shows them"), tier, points});
        } else {
            for (const Achieved::Unlock& u : got.unlocks) m_trophyToasts.push_back({u.name, u.game, u.tier, u.points});
        }
        if (!got.unlocks.empty()) {
            std::lock_guard<std::mutex> guard(m_mu);
            for (const Achieved::Unlock& u : got.unlocks)
                m_notifyOut.push_back({"achievement", tr("Achievement unlocked"), u.game.empty() ? u.name : u.name + " (" + u.game + ")"});
            m_unread += static_cast<int>(got.unlocks.size());
        }
    }
    // Pictures for every game, on their own, so scrolling never waits on the internet: only
    // after 45 s with nothing pressed, stopped by the next press (it carries on at the next
    // quiet), at most every 6 hours (or when new software came). It used to start 12 s in and
    // kept the SD card busy while you scrolled: HOME froze.
    if (app().input().hasUserActivity()) {
        m_lastActivity = m_time;
        if (m_saveAllQuiet && m_saveAllJob.valid()) m_saveAllStop = true;
    }
    if (!m_autoSaveAsked && m_netReady && !m_leaving && m_time - m_lastActivity > 45.f && !m_saveAllJob.valid()) {
        m_autoSaveAsked = true;
        const long long now = static_cast<long long>(std::time(nullptr));
        if (now - m_settings.picturesAt > 6 * 3600 || now < m_settings.picturesAt) saveAllPictures(true);
    }

    // A game or NRO forwarder was uninstalled (or wasn't).
    if (m_deleteJob.valid() && m_deleteJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const std::uint32_t rc = m_deleteJob.get();
        if (R_SUCCEEDED(rc)) {
            LibraryEdit edit(*this);
            switchu::control_cache::remove(m_deleteId);
            const std::uint64_t id = m_deleteId;
            for (int p : {static_cast<int>(kGames), static_cast<int>(kHomebrew), static_cast<int>(kMedia)}) {
                auto& page = m_pages[p];
                page.erase(std::remove_if(page.begin(), page.end(), [id](const Game& x) { return x.id == id; }), page.end());
                m_sels[p] = std::clamp(m_sels[p], 0, std::max(0, static_cast<int>(page.size()) - 1));
            }
            m_scroll = static_cast<float>(sel());
            if (m_settings.titles > 0) --m_settings.titles; // not "something new" next time
            rebuildCustomPages();
            saveOrder(m_page);
            saveLists(m_pages[kGames], homebrewToSave());
            m_audio.play("toggle_off");
            say(trf("{game} was deleted.", {m_deleteName}));
            wantArt();
        } else {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "0x%X", rc);
            say(trf("Couldn't delete {game} ({code}).", {m_deleteName, buf}));
        }
    }

    perfMark("updates and deleting");
    // Nextendo's app arrived: it opens.
    if (m_nxGetJob.valid() && m_nxGetJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        if (m_nxGetJob.get()) openNextendo(m_nxGetMode);
        else say("Nextendo's app didn't download. Check the internet connection.");
    }
    // A title picture was chosen (+ > Title picture): it shows now.
    if (m_pickSave.valid() && m_pickSave.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        if (m_pickSave.get()) {
            auto it = m_art.find(m_pickSaveId);
            if (m_pickSaveIcon) { // a new icon: the game's (the grid's, the cross view's), or a category's
                m_customIconTex.erase(m_pickSaveIconKey);
                m_customIconNone.erase(m_pickSaveIconKey);
                if (it != m_art.end() && m_pickSaveId) {
                    app().gpu().waitIdle(); // (it may still be drawing)
                    it->second.stock.reset();
                    it->second.stockAsked = false;
                }
                m_pickSaveIcon = false;
            } else if (it != m_art.end() && m_pickSaveHero) { // the new background
                app().gpu().waitIdle(); // (it may still be drawing)
                it->second.bg.reset();
                it->second.bgAsked = false;
                it->second.tile.reset(); // (Channels' small copy of it)
                it->second.tileAsked = false;
            } else if (it != m_art.end() && m_pickSaveCover) { // the card's new picture
                it->second.card.reset();
                it->second.cardAsked = false;
                m_thumbs.erase(m_pickSaveId);
            } else if (it != m_art.end()) {
                it->second.icon.reset();
                it->second.iconAsked = false;
            }
            wantArt();
            m_audio.play("toggle_on");
        } else {
            say(m_pickSaveTooBig ? "That picture couldn't be read." : "That picture didn't download. Check the internet connection.");
        }
    }
    // A Media app arrived (or didn't): its card becomes the app's.
    if (m_getJob.valid() && m_getJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        if (m_getJob.get()) {
            for (Game& g : m_pages[kMedia])
                if (g.path == m_getPath && g.action == "get") {
                    HomebrewApp app;
                    if (readHomebrew(g.path, app, false)) {
                        if (!app.name.empty()) g.name = app.name;
                        g.author = app.author;
                        g.version = app.version;
                    } else {
                        g.author.clear();
                    }
                    g.action.clear();
                    g.id = 0xFF00000000000000ULL | (std::hash<std::string>{}(g.path) & 0x00FFFFFFFFFFFFFFULL);
                }
            saveLists(m_pages[kGames], homebrewToSave());
            m_audio.play("toggle_on");
            say(trf("{app} is ready: A to open it.", {m_getName}));
            wantArt();
        } else {
            say(trf("{app} didn't download. Check the internet connection.", {m_getName}));
        }
    }

    // BrowseNX arrived (or didn't).
    if (m_browserJob.valid() && m_browserJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        if (m_browserJob.get()) {
            Game g;
            g.path = kBrowseNxPath;
            g.name = "BrowseNX";
            g.author = "ad3333m";
            g.homebrew = true;
            g.id = 0xFF00000000000000ULL | (std::hash<std::string>{}(g.path) & 0x00FFFFFFFFFFFFFFULL);
            g.order = static_cast<int>(m_pages[kHomebrew].size());
            m_pages[kHomebrew].push_back(g);
            openNro(kBrowseNxPath);
        } else {
            say("BrowseNX didn't download. Check the internet connection.");
        }
    }

    perfMark("downloads");
#ifdef SWITCHU_MENU
    // Discord: a saved account connects a few seconds in (its messages show
    // here and in the bell); the panel opens with L.
    if (!m_discordStarted && !m_leaving && (m_discordStartIn -= dt) <= 0.f) {
        m_discordStarted = true;
        if (!g_safeStart && !m_discord.started() && m_discord.hasSavedAccount()) m_discord.activate();
    }
    const std::uint64_t tDiscord = armGetSystemTick();
    m_discord.update();
    m_perfDiscordMs = ticksMs(armGetSystemTick() - tDiscord);
    DiscordService::Alert alert;
    if (m_discord.takeAlert(alert)) {
        { // saved on the SD card by worker 1, not here (a busy card froze the screen)
            std::lock_guard<std::mutex> lk(m_mu);
            m_notifyOut.push_back({"discord/" + std::to_string(alert.channelId) + "/" + std::to_string(alert.guildId),
                                   alert.title, alert.text});
        }
        ++m_unread;
        if (!(m_discordPanel && m_discordPanel->isActive())) notifyCard(alert.title, alert.text, "discord");
    }
    perfMark("discord");
    // News is ready.
    if (m_newsJob.valid() && m_newsJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        m_newsJob.get();
        app().gpu().waitIdle(); // the last articles' pictures go
        m_newsPictures.clear();
        {
            std::lock_guard<std::mutex> lk(m_mu);
            m_newsItems = std::move(m_newsReady);
        }
        m_newsLoadedAt = m_time;
        if (m_newsWanted && !m_leaving) {
            m_newsWanted = false;
            m_newsOpen = true;
            m_newsIn = m_settings.motion ? 0.f : 1.f;
            m_newsSel = 0;
            m_newsListScroll = 0.f;
            m_messageFor = 0.f;
            m_audio.play("show_modal");
            showNewsItem(0);
        }
    }
    // Updates: say when it's done.
    {
        static int lastUpdate = -1;
        const int now = m_update.load();
        if (now != lastUpdate) {
            if (lastUpdate >= 0) {
                if (now == static_cast<int>(Update::Installed)) say("HomeNX is updated. Restart to finish.");
                else if (now == static_cast<int>(Update::UpToDate)) say("HomeNX is up to date.");
                else if (now == static_cast<int>(Update::Available)) say("An update is ready: choose Install.");
                else if (now == static_cast<int>(Update::Failed)) {
                    std::lock_guard<std::mutex> lk(m_mu);
                    say(trf("The update didn't work: {error}", {m_updateError}));
                }
            }
            lastUpdate = now;
        }
    }
    perfMark("news");
    updatePairing(dt);
    perfMark("pairing");
    // HomeNX's screens have the buttons while they're open.
    if (m_textEntry && m_textEntry->isActive()) { // the keyboard: buttons and touch
        m_textEntry->handleTouch(app().input());
        return;
    }
    if (m_discordPanel && m_discordPanel->isActive()) {
        m_discordPanel->handleTouch(app().input());
        return;
    }
    if (m_social && m_social->isActive()) {
        m_social->handleTouch(app().input());
        return;
    }
    if (m_padTest && m_padTest->isActive()) {
        m_padTest->handleTouch(app().input());
        return;
    }
#endif

    // The launch: the card grows, then black, then it starts.
#ifdef SWITCHU_MENU
    if (m_newsOpen && !m_leaving) {
        updateNews(dt);
        return;
    }
#endif
    if (m_leaving) {
        m_leaveT = std::min(1.f, m_leaveT + dt / std::max(0.05f, m_leaveFor));
        if (m_leaveT >= 1.f && !m_left) {
            m_left = true;
            m_leftAt = m_time;
            m_settings.save();
            auto then = std::move(m_leaveThen);
            m_leaveThen = nullptr;
            if (then) then();
        } else if (m_left && m_time - m_leftAt > 12.f) {
            // Nothing took over (a restart that didn't happen): HOME again, not a black screen.
            comeBack();
            say("That didn't go through. Try again.");
        }
        return;
    }

    perfMark("HomeNX's screens, leaving");
    if (updateLock(dt)) return;
    perfMark("lock screen");
    if (!g_safeStart && !m_settings.introDone && !m_introOpen && m_time > 0.8f && !m_leaving) { // the first time
        m_introOpen = true;
        m_introPage = 0;
        m_introIn = m_settings.motion ? 0.f : 1.f;
        m_introRows.clear();
        enterIntroStep();
        m_audio.play("show_modal");
    }
    if (m_introOpen) {
        updateIntro(dt);
        return;
    }

    auto& in = app().input();
    using B = nxui::Button;
    const bool aDown = in.isDown(B::A), bDown = in.isDown(B::B);
    const bool upDown = in.isDown(B::DUp) || in.isDown(B::LStickU) || in.isDown(B::RStickU);
    const bool downDown = in.isDown(B::DDown) || in.isDown(B::LStickD) || in.isDown(B::RStickD);
    const bool leftDown = in.isDown(B::DLeft) || in.isDown(B::LStickL) || in.isDown(B::RStickL);
    const bool rightDown = in.isDown(B::DRight) || in.isDown(B::LStickR) || in.isDown(B::RStickR);

    if (m_logOpen) {
        updateLog();
        return;
    }
    if (m_task != Task::None) {
        updateTask();
        return;
    }
    if (handleTouch()) return;

    if (m_pickOpen) { // (over Settings too)
        updatePicker();
        return;
    }
    if (m_sheetOpen && !m_menu.empty()) { // a popup over Settings
        updatePopup();
        return;
    }
    if (m_notifOpen) {
        if (bDown || aDown || in.isDown(B::Minus)) {
            m_notifOpen = false;
            m_audio.play("hide_modal");
        }
        if (in.isDown(B::X)) {
            notifications::clear();
            m_notifRows.clear();
            m_audio.play("toggle_off");
        }
        return;
    }
    if (m_spQrOpen) { // over Settings
        updateSpotifyQr();
        return;
    }
    if (m_qrOpen) { // the companion app's code (over Settings)
        updateCompanionQr();
        return;
    }
    if (m_sheetOpen) {
        updateSheet(dt);
        return;
    }
    if (m_quickOpen) {
        updateQuick();
        return;
    }
    if (m_profileOpen) {
        updateProfile();
        return;
    }
    if (m_trophyOpen) {
        updateTrophies();
        return;
    }
    if (m_pageGridOpen) {
        updatePageGrid();
        return;
    }
    if (m_powerOpen) {
        updatePower();
        return;
    }
    if (m_dotsOpen) {
        updateDots();
        return;
    }
    if (m_musicOpen) {
        updateMusic();
        return;
    }
    if (m_optOpen) {
        updateOptions();
        return;
    }
    if (!m_menu.empty()) {
        updatePopup();
        return;
    }
    if (m_crossInfo) { // the details panel, in any view
        updateCrossInfo();
        return;
    }
    if (m_chanOpen) {
        updateChannel();
        return;
    }
    if (m_settings.xmbView && !m_moving && m_zone != Zone::Top && updateCross(dt)) return;

    // Left / right: repeating while held.
    const bool left = in.isHeld(B::DLeft) || in.isHeld(B::LStickL) || in.isHeld(B::RStickL);
    const bool right = in.isHeld(B::DRight) || in.isHeld(B::LStickR) || in.isHeld(B::RStickR);
    int move = 0;
    if (leftDown) {
        move = -1;
        m_repeat = 0.32f;
    } else if (rightDown) {
        move = 1;
        m_repeat = 0.32f;
    } else if (left || right) {
        if ((m_repeat -= dt) <= 0.f) {
            move = left ? -1 : 1;
            m_repeat = m_moving ? 0.14f : 0.075f;
        }
    }
    // The wheel: up / down go along it too, repeating while held.
    int wheelMove = 0;
    if (wheelOn() && (m_zone == Zone::Cards || m_moving)) {
        const bool up = in.isHeld(B::DUp) || in.isHeld(B::LStickU) || in.isHeld(B::RStickU);
        const bool down = in.isHeld(B::DDown) || in.isHeld(B::LStickD) || in.isHeld(B::RStickD);
        if (upDown || downDown) {
            wheelMove = upDown ? -1 : 1;
            m_wheelRepeat = 0.32f;
        } else if (up || down) {
            if ((m_wheelRepeat -= dt) <= 0.f) {
                wheelMove = up ? -1 : 1;
                m_wheelRepeat = m_moving ? 0.14f : 0.075f;
            }
        }
    }

    // Moving: the D-pad, the stick and L / R move the cursor as always (the
    // grid's pages turn at its edges) and the held card follows it
    // (updateMove); A or Plus put it down, B puts it all back.
    if (m_moving) {
        m_zone = Zone::Cards;
        if (aDown || in.isDown(B::Plus)) {
            finishMove(true);
            return;
        }
        if (bDown) {
            finishMove(false);
            return;
        }
        if (gridOn()) {
            if (move) gridMove(move, 0);
            if (upDown) gridMove(0, -1); // (not up to the bar: it stays on the grid)
            if (downDown) gridMove(0, 1);
        } else if (move || wheelMove) {
            select(sel() + (move ? move : wheelMove));
        }
        if (in.isDown(B::L) || in.isDown(B::R)) {
            const int dir = in.isDown(B::L) ? -1 : 1;
            if (gridOn()) {
                gridPage(dir, false);
            } else {
                const int jump = wheelOn() ? layout::wheel::kJump : kCardsPerScreen;
                const int to = std::clamp(sel() + dir * jump, 0, static_cast<int>(games().size()) - 1);
                if (to != sel()) select(to);
            }
        }
        updateMove(0.f); // (there at once: drawn this frame)
        return;
    }

    // The grid: the D-pad / stick moves over its tiles as SwitchU's does (the
    // row's ends turn the page); down goes no further than the last row (it
    // has no panel), up from the top row reaches the bar.
    bool gridUp = upDown, gridDown = downDown;
    // The wheel: up / down choose along it; up on the first game reaches the bar
    // (a fresh press: holding up stops there), and there's no panel below.
    if (wheelOn() && m_zone == Zone::Cards) {
        if (wheelMove < 0 && sel() <= 0) {
            gridUp = upDown;
        } else {
            gridUp = false;
            if (wheelMove) select(sel() + wheelMove);
        }
        gridDown = false;
    }
    if (gridOn() && m_zone == Zone::Cards) {
        if (move && gridMove(move, 0)) move = 0;
        if (gridUp && gridMove(0, -1)) gridUp = false;
        if (gridDown) {
            gridMove(0, 1);
            gridDown = false;
        }
    }

    if (m3()) { // (CardsNX: Material 3 / Soft / Snow, with the Cards layout)
        navigateM3(move, leftDown || rightDown, upDown, downDown, aDown, bDown);
    } else {
        if (move) {
            if (m_zone == Zone::Cards) {
                select(sel() + move);
            } else if (m_zone == Zone::Top) {
                int next = m_topSel;
                do next += move;
                while (next == kTopPlayers && !m_settings.players);
                next = std::clamp(next, 0, kTopCount - 1);
                if (next == kTopPlayers && !m_settings.players) next = m_topSel;
                if (next != m_topSel) m_audio.play("navigation");
                m_topSel = next;
            } else {
#ifdef SWITCHU_MENU
                const int last = m_settings.panelApp.empty() ? 2 : 3; // Settings > Home > Panel button: Nothing
#else
                const int last = 3;
#endif
                const int next = std::clamp(m_bottomSel + move, 0, last);
                if (next != m_bottomSel) m_audio.play("navigation");
                m_bottomSel = next;
            }
        }
        if (gridUp && m_zone != Zone::Top) {
            m_zone = m_zone == Zone::Bottom ? Zone::Cards : Zone::Top;
            m_audio.play("navigation");
        }
        if (gridDown && m_zone != Zone::Bottom && !((gridOn() || noPanel()) && m_zone == Zone::Cards)) {
            m_zone = m_zone == Zone::Top ? Zone::Cards : Zone::Bottom;
            if ((gridOn() || noPanel()) && m_zone == Zone::Bottom) m_zone = Zone::Cards; // no panel in the grid or the wheel
            m_audio.play("navigation");
        }
        if (aDown) {
            if (m_zone == Zone::Cards && channelScreenOn()) {
                openChannel();
            } else if (m_zone == Zone::Cards) {
                press(1, sel());
                play();
            } else if (m_zone == Zone::Top) {
                activateTop(m_topSel);
            } else {
                activateBottom(m_bottomSel);
            }
        }
        if (bDown && m_zone != Zone::Cards) m_zone = Zone::Cards;
    }
    if (in.isDown(B::Plus)) openOptions();
    if (in.isDown(B::X)) askClose();
    // L / R: a full page (the grid's next page, or a screenful of cards).
    // Quick Settings moved to Minus; Discord and the notifications are the
    // bar's buttons.
    if (in.isDown(B::Minus)) openQuick();
    if (in.isDown(B::L) || in.isDown(B::R)) {
        const int dir = in.isDown(B::L) ? -1 : 1;
        if (gridOn()) {
            gridPage(dir, false);
        } else if (!games().empty()) {
            const int n = static_cast<int>(games().size());
            const int to = std::clamp(sel() + dir * (wheelOn() ? layout::wheel::kJump : kCardsPerScreen), 0, n - 1);
            if (to != sel()) {
                m_zone = Zone::Cards;
                select(to);
                m_audio.play("tab_transition");
            }
        }
    }
    if (in.isDown(B::ZL)) switchPage(-1);
    if (in.isDown(B::ZR)) switchPage(1);
    if (in.isDown(B::RStick)) searchGames(); // (the right stick pressed in)
    // Y: a tap switches the grid; held half a second, the chosen game is picked
    // up to move (SwitchU's Y). (The tap acts on letting go, so the hold can be told apart.)
    if (in.isDown(B::Y)) {
        m_yAt = m_time;
        m_yArmed = true;
    }
    if (m_yArmed && in.isHeld(B::Y) && m_time - m_yAt >= 0.5f) {
        m_yArmed = false;
        if (m_zone == Zone::Cards && !games().empty()) startMove();
    }
    if (m_yArmed && in.isUp(B::Y)) {
        m_yArmed = false;
        cycleView();
    }
}

void CardsActivity::gpuFrameBegin() {
#ifdef NXUI_BACKEND_DEKO3D
    if (!m_settings.perfLog) return;
    if (!m_gpuTimes) {
        m_gpuTimes = dk::MemBlockMaker{app().gpu().device(), 0x1000}
                         .setFlags(DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached)
                         .create();
        if (!m_gpuTimes) return;
        std::memset(m_gpuTimes.getCpuAddr(), 0, 0x1000);
        m_gpuWindowAt = m_time + 10.f;
    }
    ++m_gpuFrame;
    auto* base = static_cast<volatile std::uint64_t*>(m_gpuTimes.getCpuAddr());
    if (m_gpuFrame > static_cast<std::uint64_t>(kGpuRing)) { // frame N-3: done
        const int old = static_cast<int>((m_gpuFrame - 3) % kGpuRing);
        const volatile std::uint64_t* p = base + old * kGpuMarks * 2;
        std::uint64_t first = p[1], prev = p[1];
        float total = 0.f, worst = 0.f;
        const char* worstName = "";
        bool ok = first != 0;
        std::vector<std::pair<const char*, float>> steps;
        for (int i = 1; ok && i < kGpuMarks && m_gpuNames[old][i]; ++i) {
            const std::uint64_t ts = p[i * 2 + 1];
            if (!ts || ts < prev) { ok = false; break; }
            const float ms = static_cast<float>(dkTimestampToNs(ts - prev)) / 1e6f;
            steps.push_back({m_gpuNames[old][i], ms});
            if (ms > worst) { worst = ms; worstName = m_gpuNames[old][i]; }
            prev = ts;
        }
        if (ok && !steps.empty()) {
            total = static_cast<float>(dkTimestampToNs(prev - first)) / 1e6f;
            for (const auto& [name, ms] : steps) {
                auto& st = m_gpuSteps[name];
                st.first += ms;
                st.second = std::max(st.second, ms);
            }
            ++m_gpuFrames;
            m_gpuTotalSum += total;
            m_gpuTotalMax = std::max(m_gpuTotalMax, total);
            m_gpuBlurs += m_gpuBlur[old];
            m_gpuMenus += m_gpuMenu[old];
            if (total > 14.f) { // (the frame's drawing alone near the 16.7 ms budget)
                ++m_gpuOver;
                ++m_gpuOverBy[worstName];
                m_gpuOverMenu += m_gpuMenu[old];
                m_gpuOverBlur += m_gpuBlur[old];
            }
        }
    }
    if (m_time >= m_gpuWindowAt && m_gpuFrames > 0) {
        m_gpuWindowAt = m_time + 10.f;
        std::string line;
        char buf[160];
        std::snprintf(buf, sizeof(buf), "GPU 10 s: drawing %.1f ms avg, %.1f max; %d of %d frames over 14 ms (%d with a menu, %d blurred; menus open %d, blurred %d); steps avg/max:",
                      m_gpuTotalSum / m_gpuFrames, m_gpuTotalMax, m_gpuOver, m_gpuFrames, m_gpuOverMenu, m_gpuOverBlur,
                      m_gpuMenus, m_gpuBlurs);
        line = buf;
        for (const auto& [name, st] : m_gpuSteps) {
            std::snprintf(buf, sizeof(buf), " %s %.2f/%.1f;", name.c_str(), st.first / m_gpuFrames, st.second);
            line += buf;
        }
        if (!m_gpuOverBy.empty()) {
            line += " over 14 ms, most in:";
            for (const auto& [name, n] : m_gpuOverBy) line += " " + name + " " + std::to_string(n) + ";";
        }
        perfLine(line);
        m_gpuSteps.clear();
        m_gpuOverBy.clear();
        m_gpuFrames = m_gpuOver = m_gpuOverMenu = m_gpuOverBlur = m_gpuBlurs = m_gpuMenus = 0;
        m_gpuTotalSum = m_gpuTotalMax = 0.f;
    }
    const int slot = static_cast<int>(m_gpuFrame % kGpuRing);
    for (int i = 0; i < kGpuMarks * 2; ++i) base[slot * kGpuMarks * 2 + i] = 0;
    for (auto& n : m_gpuNames[slot]) n = nullptr;
    m_gpuMenu[slot] = focusRoot() != nullptr || m_optOpen || !m_menu.empty() || m_quickOpen || m_sheetOpen
                   || m_powerOpen || m_dotsOpen || m_musicOpen || m_notifOpen;
    m_gpuBlur[slot] = false;
    m_gpuMark = 0;
    gpuMark("start");
#endif
}

void CardsActivity::gpuMark(const char* ended) {
#ifdef NXUI_BACKEND_DEKO3D
    if (!m_gpuTimes || !m_settings.perfLog || m_gpuMark >= kGpuMarks) return;
    app().renderer().flush();
    const int slot = static_cast<int>(m_gpuFrame % kGpuRing);
    m_gpuNames[slot][m_gpuMark] = ended;
    app().gpu().cmdBuf().reportCounter(DkCounter_Timestamp,
                                       m_gpuTimes.getGpuAddr() + static_cast<DkGpuAddr>((slot * kGpuMarks + m_gpuMark) * 16));
    ++m_gpuMark;
#else
    (void)ended;
#endif
}

void CardsActivity::drawStep(const char* next) {
    gpuMark(nxui::g_phase.load()); // (the step that just ended, on the GPU)
    const std::uint64_t now = armGetSystemTick();
    const float ms = ticksMs(now - m_drawMarkTick);
    if (ms > m_drawMarkMs && m_drawMarkTick) {
        m_drawMarkMs = ms;
        m_drawMarkName = nxui::g_phase.load(); // the step that just ended
    }
    m_drawMarkTick = now;
    nxui::setPhase(next);
}

void CardsActivity::draw(nxui::Renderer& r) {
    struct DrawTimer {
        CardsActivity* self;
        std::uint64_t start;
        ~DrawTimer() { self->m_perfDrawMs = ticksMs(armGetSystemTick() - start); }
    } drawTimer{this, armGetSystemTick()};
    m_drawMarkTick = armGetSystemTick();
    m_drawMarkMs = 0.f;
    m_drawMarkName = "";
    gpuFrameBegin();
    nxui::setPhase("draw: start");
    applyLayout(m3(), halo());
    if (m3() || m_introOpen) updateM3(); // (the intro shows the styles in the game's colours)
    drawStep("draw: the background");
    drawBackground(r);
    drawStep("draw: the cards");
    m_glassTookCopy = false;
    if (!m_settings.xmbView) drawCards(r);
    drawStep("draw: the glass");
    // One blurred copy of the frame for every glass shape on top of it, made
    // again when what's behind changed: at once while things move, every 6th
    // frame while only the background drifts, else kept (HomeNX's screens blur
    // into the same copy: it's made each frame while one is open).
    // While HOME is still settling in — the way back from a game, exactly when
    // every cover uploads and the pop-up animates — the glass is drawn plain:
    // re-rendering the blurred copy every frame on top of all that is what
    // made the first seconds GPU-bound (the menu's own slow-GPU fallback used
    // to catch it a moment later and stay plain for the whole session). Here
    // the fancy glass only comes back once HOME is running steady.
    m_frosted = !g_safeStart && r.gpu().offscreenReady() && !m_gpuSlow && m_time > 1.5f;
    static const bool firstDraw = (startStep("first frame being drawn"), true);
    (void)firstDraw;
    if (m_frosted) {
        static const bool firstGlass = (startStep("first frosted frame"), true);
        (void)firstGlass;
        // Anything behind the glass that moves: the copy is made again every frame
        // (2.5 ms of GPU at most, measured; the frame's drawing peaked at 12.3 of
        // 16.7). The drifting background was copied every 6th frame, so the glass
        // showed it in steps; the grid's slides, gliding tiles and pictures
        // fading in weren't counted at all.
        const bool drifting = m_settings.motion && m_settings.bgMotion && !m_gpuSlow; // (drawBackground's)
        const bool moving = drifting || std::abs(m_scroll - static_cast<float>(sel())) > 0.002f || m_dragging
                         || m_pageIn < 1.f || m_bgFade < 1.f || m_intro < 1.f || m_leaving || m_moving
                         || focusRoot() != nullptr || m_gridSlideT < 1.f || m_gridDrag != 0.f || m_gridSettle != 0.f || m_gridBumpT >= 0.f
                         || !m_glides.empty() || m_moveJiggle > 0.f || std::abs(m_gridIn - (gridOn() ? 1.f : 0.f)) > 0.f
                         || m_time - m_artArrivedAt < 0.4f
                         || m_glassTookCopy; // (see below)
        // The grid's tiles (liquid glass) take the frame into the same copy as they're
        // drawn, before this: kept as it was, every glass shape over HOME (the top
        // bar's buttons, the menus, the panels) showed that sharp, half-drawn copy
        // (the background and only some tiles) for 59 frames in 60, then the right
        // one for a frame: the flicker behind menus and in the bar's buttons.
        if (moving || ++m_blurAge >= 60) {
            r.captureToOffscreen(false);
            r.applyBlur(2.5f, 2);
            m_blurAge = 0;
            m_gpuBlur[m_gpuFrame % kGpuRing] = true;
        }
    } else {
        m_blurAge = 1000; // made at once when it's back
    }
    drawStep("draw: the cards' extras");
    if (m_settings.xmbView) drawCross(r); // (after the blurred copy: its glass shows the art behind)
    else drawCardExtras(r);
    if (m_chanIn <= 0.f && !m_chanOpen) drawCrossInfo(r); // the details panel (+ > Details; + in the cross view), in any view
    drawStep("draw: the bar and the panel");
    // Launching: the bar and the panel go first.
    const int leaveStyle = launchStyle();
    const float ui = m_leaving && leaveStyle != kNoAnimation && leaveStyle != kFade ? 1.f - easeOut(m_leaveT / 0.3f) : 1.f;
    { // The details panel open: the bar slides up off the screen (and back down as it closes).
        const float t = std::clamp(m_crossInfoIn, 0.f, 1.f), lift = t * t * (3.f - 2.f * t);
        m_barLift = 140.f * lift;
    }
    drawTopBar(r, easeOut(m_intro * 2.2f) * ui * (m_barLift >= 139.f ? 0.f : 1.f));
    drawGameCard(r, easeOut(m_intro * 2.2f) * ui);
    drawStep("draw: the panel");
    if (!m_settings.xmbView && !noPanel()) drawPanel(r, easeOut((m_intro - 0.25f) * 2.f) * ui * (1.f - easeOut(m_gridIn)));
    if (m3()) drawRailM3(r, easeOut(m_intro * 2.2f) * ui);
    drawStep("draw: the messages");
    if (m_moving && !gridOn()) { // what Move does (the grid says it in its pill, as SwitchU)
        const std::string hint = "Move it with  < >      A  Done      B  Put it back";
        const float w = measured(m_fBody, hint).x + 44.f;
        const nxui::Rect pill{640.f - w * 0.5f, 452.f, w, 40.f};
        frost(r, pill, 20.f, nxui::Color(0.06f, 0.07f, 0.10f, 0.7f));
        r.drawRoundedRectOutline(pill, accent(0.6f), 20.f, 1.5f);
        textMid(r, m_fBody, hint, pill.x + 22.f, pill.y + 20.f, kWhite);
    }
    if (m_chanOpen || m_chanIn > 0.f) { // a channel open: over the bar and the rest (the details, + > Details: over it)
        drawChannel(r);
        drawCrossInfo(r);
    }
    drawStep("draw: the menus");
    drawSheet(r);
    // The + sheet closing into a list it opened fades under that list.
    const bool optUnder = !m_optOpen && m_menuKeepDim;
    if (optUnder) drawOptions(r);
    drawPopup(r); // (over Settings)
    drawTask(r);
    drawQuick(r);
    drawDots(r);
    if (!optUnder) drawOptions(r);
    drawPicker(r);
    drawGalleryZoom(r);
    drawGalleryAsk(r);
    drawLog(r);
    drawMusic(r);
    drawPower(r);
    drawTrophies(r);
    drawPageGrid(r); // (CardsNX's grid view, the panel's grid button)
    drawProfile(r);
    drawSpotifyQr(r);
    drawCompanionQr(r);
#ifdef SWITCHU_MENU
    drawNews(r);
#endif
    drawMessage(r); // (over the menus: under Settings' sheet it could hardly be read)
    drawIntro(r);
    m_keepGlass = true; // (the launch, the way back and the lock screen keep their own look)
    drawLaunch(r);
    drawReturn(r);
    drawLock(r);
    m_keepGlass = false;
    drawNotificationCard(r);
    drawTrophyToast(r);
    drawStep("after drawing"); // (ends the last step's time)
}

// ---------------------------------------------------------------- drawing

void CardsActivity::drawGameCard(nxui::Renderer& r, float alpha) {
    if (!m_settings.showGameCardTitle()) return;
    std::string label;
    nxui::Color tone = kMuted;
    switch (m_gameCard.status) {
        case GameCardStatus::Ready: {
            std::string names;
            for (const Game& title : m_gameCard.games) {
                if (!names.empty()) names += " + ";
                names += title.name;
            }
            label = trf("Game card inserted: {game}", {names});
            tone = kWhite;
            break;
        }
        case GameCardStatus::Absent: label = "No game card inserted"; break;
        case GameCardStatus::Checking: label = "Checking game card..."; break;
        case GameCardStatus::Error:
            label = "Game card read error";
            if (m_gameCard.error) {
                char code[24];
                std::snprintf(code, sizeof(code), " (0x%X)", m_gameCard.error);
                label = tr(label) + code;
            }
            tone = kRed;
            break;
    }
    if (m3()) {
        const float w = std::min(520.f, measured(m_fBody, label).x + 60.f);
        const nxui::Rect chip{kM3Right - w, 98.f, w, 36.f};
        r.drawRoundedRect(chip, m_m3.surfaceC.withAlpha(0.9f * alpha), 18.f);
        if (m_gameCard.status == GameCardStatus::Ready && m_gameCardIcon)
            r.drawTextureRounded(m_gameCardIcon.get(), {chip.x + 10.f, chip.y + 6.f, 24.f, 24.f}, 6.f, kWhite.withAlpha(alpha));
        else icon(r, "gamecard", chip.x + 22.f, chip.y + 18.f, 22.f, (tone.a < 0.9f ? m_m3.onSurfaceVar : tone).withAlpha(alpha));
        const float scale = std::min(1.f, (w - 56.f) / std::max(1.f, measured(m_fBody, label).x));
        textMid(r, m_fBody, label, chip.x + 42.f, chip.y + 18.f, m_m3.onSurface.withAlpha(alpha), scale);
        return;
    }
    const nxui::Rect strip{186.f, 88.f, 907.f, 28.f};
    frost(r, strip, 8.f, glassTint(alpha));
    r.drawGradientRect({strip.x + 2.f, strip.y + 2.f, strip.width - 4.f, 10.f},
        nxui::Color(1.f, 1.f, 1.f, 0.07f * alpha), nxui::Color(1.f, 1.f, 1.f, 0.f));
    r.drawRoundedRectOutline(strip, kGlassEdge.withAlpha(kGlassEdge.a * alpha), 8.f, 1.5f);
    if (m_gameCard.status == GameCardStatus::Ready && m_gameCardIcon)
        r.drawTextureRounded(m_gameCardIcon.get(), {strip.x + 6.f, strip.y + 2.f, 24.f, 24.f}, 4.f, kWhite.withAlpha(alpha));
    else icon(r, "gamecard", strip.x + 18.f, strip.y + 14.f, 24.f, tone.withAlpha(alpha));
    const float scale = std::min(1.f, (strip.width - 50.f) / std::max(1.f, measured(m_fBody, label).x));
    textMid(r, m_fBody, label, strip.x + 38.f, strip.y + 14.f, tone.withAlpha(alpha), scale);
}

void CardsActivity::icon(nxui::Renderer& r, const char* name, float cx, float cy, float size, const nxui::Color& tint) {
    auto it = m_icons.find(name);
    if (it == m_icons.end()) { // the first time it's drawn: its pixels are ready (see m_iconFiles)
        const auto data = m_iconFiles.find(name);
        if (data == m_iconFiles.end() && m_iconFilesJob.valid()) return; // (still being read: a moment)
        auto tex = std::make_unique<nxui::Texture>();
        nxui::GpuDevice::EssentialScope essential; // the buttons always draw
        bool ok = false;
        if (data != m_iconFiles.end()) {
            ok = tex->loadFromPixels(app().gpu(), app().renderer(), data->second.rgba.data(), data->second.w, data->second.h);
            m_iconFiles.erase(data);
        }
        if (!ok) // (not prefetched — a renamed icon, a new build: from the card then)
            ok = tex->loadFromFile(app().gpu(), app().renderer(), std::string(kAssets) + "icons/" + name + ".png", 96);
        if (!ok)
            tex.reset(); // (not there: not asked for again)
        it = m_icons.emplace(name, std::move(tex)).first;
    }
    if (!it->second || !it->second->valid()) return;
    r.drawTexture(it->second.get(), {cx - size * 0.5f, cy - size * 0.5f, size, size}, tint);
}

void CardsActivity::frost(nxui::Renderer& r, const nxui::Rect& rect, float radius, const nxui::Color& tint) {
    if (m3() && !m_keepGlass) { // Material 3 / Soft: their own surface instead of glass (as see-through as the glass was)
        const float k = std::min(1.f, tint.a / 0.86f);
        if (soft() && k > 0.9f) softSurface(r, rect, radius, m_m3.surfaceC, k);
        else r.drawRoundedRect(rect, m_m3.surfaceC.withAlpha(k), radius);
        return;
    }
    if (m_frosted) r.drawOffscreenRounded(0, rect, radius, kWhite.withAlpha(std::min(1.f, tint.a * 3.f)));
    r.drawRoundedRect(rect, tint, radius);
}

void CardsActivity::glassCircle(nxui::Renderer& r, float cx, float cy, float d, bool focused, const char* name,
                                float iconSize, float a, float pressed) {
    const float s = 1.f - 0.08f * pressed;
    d *= s;
    const nxui::Rect box{cx - d * 0.5f, cy - d * 0.5f, d, d};
    frost(r, box, d * 0.5f, focused ? nxui::Color(1.f, 1.f, 1.f, 0.22f * a) : glassTint(a));
    const float pulse = 0.8f + 0.2f * std::sin(m_decoTime * 5.f);
    r.drawRoundedRectOutline(box, focused ? accent(pulse * a) : kGlassEdge.withAlpha(kGlassEdge.a * a), d * 0.5f,
                             focused ? 3.f : 1.5f);
    icon(r, name, cx, cy, iconSize * s, kWhite.withAlpha(a));
}

void CardsActivity::drawBackground(nxui::Renderer& r) {
    r.drawGradientRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.36f, 0.41f, 0.55f, 1.f),
                       nxui::Color(0.22f, 0.25f, 0.34f, 1.f));
    auto bgOf = [this](std::uint64_t id) -> const nxui::Texture* {
        auto it = m_art.find(id);
        return it != m_art.end() && it->second.bg && it->second.bg->valid() ? it->second.bg.get() : nullptr;
    };
    // Until its background has come: the game's card art (or its small copy),
    // so the backdrop changes the moment the selection does.
    auto standInOf = [this](std::uint64_t id) -> const nxui::Texture* {
        auto it = m_art.find(id);
        if (it != m_art.end()) {
            if (it->second.card && it->second.card->valid()) return it->second.card.get();
            if (it->second.stock && it->second.stock->valid()) return it->second.stock.get();
        }
        auto th = m_thumbs.find(id);
        return th != m_thumbs.end() && th->second.tex ? th->second.tex.get() : nullptr;
    };
    (void)standInOf; // (the very first one, below, when there's no background at all yet)
    const nxui::Rect screen{0.f, 0.f, 1280.f, 720.f};
    // A slow drift (zoom and pan), so the art feels alive; launching, it leans in.
    const bool motion = m_settings.motion && m_settings.bgMotion && !m_gpuSlow; // (a slow GPU: it stays still)
    const int style = launchStyle();
    const float lean = !m_leaving ? 0.f
                     : style == kDive ? 0.45f * easeIn(m_leaveT)
                     : style == kZoom || style == kFlip ? 0.10f * easeInOut(m_leaveT) : 0.f;
    // (Kept small: the zoom is how far the picture is blown up past its pixels; 1.06-1.09 made
    // every background visibly soft. Still, it's 1:1.)
    const float zoom = (motion ? 1.025f + 0.01f * std::sin(m_decoTime * 0.11f) : 1.f) + lean;
    const float panX = motion ? 0.25f * std::sin(m_decoTime * 0.07f) : 0.f;
    const float panY = motion ? 0.2f * std::cos(m_decoTime * 0.05f) : 0.f;
    if (m_wallTex && m_wallTex->valid()) { // Settings > Look > Background: one picture for everything
        drawCover(r, m_wallTex.get(), screen, 0.f, kWhite, 0.f, 0.f, zoom, panX, panY);
    } else {
        // Only real backgrounds: the chosen game's once it's loaded (fading in
        // over the one before), the one before until then.
        if (m_bgId != m_bgShowId && bgOf(m_bgId)) {
            m_bgFromId = bgOf(m_bgShowId) ? m_bgShowId : 0;
            m_bgShowId = m_bgId;
            m_bgShowAt = m_time;
        }
        if (m_bgWantId != m_bgId) {
            m_bgWantId = m_bgId;
            m_bgWantAt = m_time;
        }
        const float in = m_settings.motion ? easeOut((m_time - m_bgShowAt) / 0.3f) : 1.f;
        // The chosen game still without one after 2 s (none to be had): the old one fades away.
        const float stale = m_bgShowId != m_bgId ? 1.f - easeOut(std::max(0.f, m_time - m_bgWantAt - 2.f) / 0.5f) : 1.f;
        if (in < 1.f)
            if (const nxui::Texture* from = bgOf(m_bgFromId))
                drawCover(r, from, screen, 0.f, kWhite, 0.f, 0.f, zoom, panX, panY);
        if (const nxui::Texture* shown = bgOf(m_bgShowId)) {
            drawCover(r, shown, screen, 0.f, kWhite.withAlpha(in * stale), 0.f, 0.f, zoom, panX, panY);
        } else if (m_bgShowId == 0) { // nothing loaded yet (HOME just started): the chosen card, softly
            if (const nxui::Texture* stand = standInOf(m_bgId))
                drawCover(r, stand, screen, 0.f, kWhite.withAlpha(0.5f), 0.f, 0.f, zoom, panX, panY);
        }
    }
    if (m3()) { // the art far back, under the scheme's dark surface (Background softness: how far)
        const float fade = 1.f - (m_leaving && (style == kZoom || style == kFlip) ? easeOut(m_leaveT * 2.f) : 0.f);
        r.drawRect(screen, m_m3.surface.withAlpha((soft() || snow() ? 0.94f : 0.55f + 0.3f * static_cast<float>(m_settings.haze) / 80.f) * fade));
        r.drawGradientRect({0.f, 260.f, 1280.f, 460.f}, m_m3.surface.withAlpha(0.f), m_m3.surface.withAlpha(0.55f * fade));
        return;
    }
    // The haze over it (Settings > Background softness), and a little depth at the edges.
    const float haze = static_cast<float>(m_settings.haze) / 100.f
                     * (1.f - (m_leaving && (style == kZoom || style == kFlip) ? easeOut(m_leaveT * 2.f) : 0.f));
    r.drawRect(screen, nxui::Color(0.38f, 0.43f, 0.56f, haze));
    r.drawGradientRect({0.f, 0.f, 1280.f, 140.f}, nxui::Color(0.05f, 0.06f, 0.10f, 0.35f), nxui::Color(0.05f, 0.06f, 0.10f, 0.f));
    r.drawGradientRect({0.f, 560.f, 1280.f, 160.f}, nxui::Color(0.05f, 0.06f, 0.10f, 0.f), nxui::Color(0.05f, 0.06f, 0.10f, 0.40f));
}

void CardsActivity::drawTopBar(nxui::Renderer& r, float a) {
    if (m3()) return drawTopBarM3(r, a);
    if (a <= 0.001f) return;
    const bool top = m_zone == Zone::Top && !m_moving;
    const float y = kTopY - 18.f * (1.f - a) - m_barLift; // (m_barLift: up off the screen for the details panel)
    const float ring = 0.8f + 0.2f * std::sin(m_decoTime * 5.f);
    auto pressedOf = [this](int index) {
        return m_pressZone == 0 && m_pressIndex == index ? std::sin(clamp01(m_pressT) * 3.14159f) : 0.f;
    };
    auto badge = [&](float x, float cy, int count) {
        const std::string n = count > 99 ? "99+" : std::to_string(count);
        const float bw = std::max(24.f, measured(m_fBadge, n).x + 14.f);
        const float s = 1.f + (m_settings.motion ? 0.06f * std::sin(m_decoTime * 4.f) : 0.f);
        const nxui::Rect b = scaled({x, cy, bw, 24.f}, s);
        r.drawRoundedRect(b, kRed.withAlpha(a), b.height * 0.5f);
        textMid(r, m_fBadge, n, b.x + (b.width - measured(m_fBadge, n).x) * 0.5f, b.y + b.height * 0.5f, kWhite.withAlpha(a));
    };
    glassCircle(r, kMenuX, y, kCircle, top && m_topSel == kTopMenu, "dots", 34.f, a, pressedOf(kTopMenu));
    glassCircle(r, kDiscordX, y, kCircle, top && m_topSel == kTopDiscord, "discord", 40.f, a, pressedOf(kTopDiscord));
#ifdef SWITCHU_MENU
    // Counting walks every DM: only when Discord's store changed, not every frame.
    if (m_discord.version() != m_unreadDmsVersion) {
        m_unreadDmsVersion = m_discord.version();
        m_unreadDms = m_discord.unreadDms();
    }
    const int dms = m_discord.started() ? m_unreadDms : 0;
    if (dms > 0) badge(kDiscordX + 14.f, y - 40.f, dms);
#endif
    glassCircle(r, kSortX, y, kCircle, top && m_topSel == kTopSort, "sort", 34.f, a, pressedOf(kTopSort));

    // The pill: you (and whether you're online), the time, battery, free space, Nextendo.
    const float face = 34.f, gap = 16.f;
    const bool showFree = m_settings.showFree && !m_free.empty();
    const std::string players = m_playersTotal < 0 ? "?" : std::to_string(m_playersTotal);
    const float wClock = measured(m_fPill, m_clock).x, wBattery = measured(m_fPill, m_battery).x;
    const float wFree = showFree ? measured(m_fPill, m_free).x : 0.f;
    const float wPlayers = 30.f + 6.f + measured(m_fPill, players).x;
    const float bolt = m_charging ? 18.f : 0.f;
    // The chip's temperature: a thermometer, the degrees and a bar (red and pulsing when hot).
    const bool showTemp = m_settings.showTemp && m_temp >= 0;
    const std::string temp = showTemp ? std::to_string(m_temp) + "\xC2\xB0" : std::string();
    const float wTemp = showTemp ? 24.f + measured(m_fPill, temp).x + 6.f + 26.f : 0.f;
    const float width = 9.f + face + 14.f + wClock + gap + bolt + wBattery + (showTemp ? gap + wTemp : 0.f)
                      + (showFree ? gap + 26.f + wFree : 0.f) + (m_settings.players ? gap + wPlayers : 0.f) + 18.f;
    // Keep the center fixed as optional items and measured text widths change.
    const nxui::Rect pill{kPillCenterX - width * 0.5f, y - 26.f, width, 52.f};
    frost(r, pill, 26.f, glassTint(a));
    r.drawRoundedRectOutline(pill, kGlassEdge.withAlpha(kGlassEdge.a * a), 26.f, 1.5f);
    float x = pill.x + 9.f;
    const nxui::Rect faceRect{x, y - face * 0.5f, face, face};
    if (m_avatar && m_avatar->valid()) r.drawTextureRounded(m_avatar.get(), faceRect, face * 0.5f, kWhite.withAlpha(a));
    else r.drawCircle({x + face * 0.5f, y}, face * 0.5f, nxui::Color(1.f, 1.f, 1.f, 0.3f * a), 32);
    // Online: a green dot on the picture.
    r.drawCircle({x + face - 3.f, y + face * 0.5f - 3.f}, 7.f, nxui::Color(0.08f, 0.09f, 0.12f, a), 16);
    r.drawCircle({x + face - 3.f, y + face * 0.5f - 3.f}, 5.f,
                 (m_online ? kGreen : nxui::Color(0.6f, 0.62f, 0.66f, 1.f)).withAlpha(a), 16);
    m_userHit = {x - 9.f, y - 26.f, face + 18.f, 52.f};
    if (top && m_topSel == kTopUser)
        r.drawRoundedRectOutline(scaled(faceRect, 1.3f), accent(ring * a), face * 0.65f, 3.f);
    x += face + 14.f;
    textMid(r, m_fPill, m_clock, x, y, kWhite.withAlpha(a));
    x += wClock + gap;
    if (m_charging) {
        switchu::battery_drawing::drawLightningBolt(r, {x - 3.f, y - 11.f, 22.f, 22.f}, kGreen.withAlpha(a),
                                                    nxui::Color(0.f, 0.f, 0.f, 0.25f * a), 0.f);
        x += bolt;
    }
    textMid(r, m_fPill, m_battery, x, y, kWhite.withAlpha(a));
    x += wBattery;
    if (showTemp) {
        x += gap;
        const bool hot = m_temp >= 60, warm = m_temp >= 48;
        const float pulse = hot && m_settings.motion ? 0.55f + 0.45f * std::sin(m_decoTime * 6.f) : 1.f;
        const nxui::Color tone = hot ? kRed : warm ? nxui::Color(1.f, 0.72f, 0.3f, 1.f) : kGreen;
        icon(r, "thermo", x + 9.f, y, 24.f, (hot ? tone : kWhite).withAlpha(a * pulse));
        x += 24.f;
        textMid(r, m_fPill, temp, x, y, (hot ? tone : kWhite).withAlpha(a));
        x += measured(m_fPill, temp).x + 6.f;
        const nxui::Rect bar{x, y - 3.5f, 26.f, 7.f};
        r.drawRoundedRect(bar, nxui::Color(1.f, 1.f, 1.f, 0.2f * a), 3.5f);
        const float level = clamp01((static_cast<float>(m_temp) - 25.f) / 50.f); // 25..75 C
        r.drawRoundedRect({bar.x, bar.y, std::max(7.f, bar.width * level), bar.height}, tone.withAlpha(a * pulse), 3.5f);
        x += 26.f;
    }
    if (showFree) {
        x += gap;
        // An SD card (the thermometer is the temperature's).
        const nxui::Color sd(0.39f, 0.82f, 1.f, a);
        const nxui::Rect card{x + 2.f, y - 10.f, 15.f, 20.f};
        r.drawRoundedRectOutline(card, sd, 3.f, 2.f);
        for (int i = 0; i < 3; ++i) r.drawRect({card.x + 3.5f + 3.f * static_cast<float>(i), card.y + 3.f, 1.5f, 4.f}, sd);
        x += 26.f;
        textMid(r, m_fPill, m_free, x, y, kWhite.withAlpha(a));
        x += wFree;
    }
    if (m_settings.players) {
        x += gap;
        m_playersHit = {x - 8.f, y - 22.f, wPlayers + 16.f, 44.f};
        icon(r, "friends", x + 15.f, y, 30.f, kWhite.withAlpha(a));
        textMid(r, m_fPill, players, x + 36.f, y, kWhite.withAlpha(a));
        if (top && m_topSel == kTopPlayers) r.drawRoundedRectOutline(m_playersHit, accent(ring * a), 22.f, 3.f);
    }

    // The bell, music, power, settings.
    icon(r, "bell", kBellX, y, 36.f, kWhite.withAlpha(a));
    if (top && m_topSel == kTopBell)
        r.drawRoundedRectOutline({kBellX - 26.f, y - 26.f, 52.f, 52.f}, accent(ring * a), 26.f, 3.f);
    if (m_unread > 0) badge(kBellX + 6.f, y - 37.f, m_unread);
    glassCircle(r, kMusicX, y, kCircle, top && m_topSel == kTopMusic, "music", 34.f, a, pressedOf(kTopMusic));
    if (m_sp.playing || (homeMusic() && !m_audio.paused())) {
        for (int i = 0; i < 3; ++i) {
            const float hgt = 3.f + 5.f * (0.5f + 0.5f * std::sin(m_decoTime * (5.f + i * 1.7f) + i));
            r.drawRect({kMusicX - 8.f + i * 6.f, y + 25.f - hgt, 3.f, hgt}, kWhite.withAlpha(0.8f * a));
        }
    }
    glassCircle(r, kPowerX, y, kCircle, top && m_topSel == kTopPower, "power", 34.f, a, pressedOf(kTopPower));
    glassCircle(r, kGearX, y, kCircle, top && m_topSel == kTopGear, "gear", 36.f, a, pressedOf(kTopGear));
}

float CardsActivity::haloFade(int index) const {
    if (!halo()) return 1.f;
    const float d = std::abs(static_cast<float>(index) - m_scroll);
    return d <= 1.f ? 1.f - 0.4f * d : d <= 2.f ? 0.6f - 0.28f * (d - 1.f) : std::max(0.f, 0.32f * (3.f - d));
}

// Moving: a card on its way to its new place is drawn part way (it glides);
// the others jiggle (GlossyIcon::setJiggle); a dragged grid tile is under the finger.
bool CardsActivity::cardRect(int index, nxui::Rect& card, float& chosen) {
    if (morphing()) { // IconGrid::renderLayoutMorph: each one from its place in one layout to the other's
        nxui::Rect row{}, tile{};
        float cRow = 0.f, cTile = 0.f;
        m_forceLayout = 0;
        bool inRow = cardRectAt(index, row, cRow);
        m_forceLayout = 1;
        bool inGrid = cardRectAt(index, tile, cTile) && index / m_gridPer == m_gridShown;
        m_forceLayout = -1;
        // Off the row's screen: it grows in at its tile (from 0.85, as it fades
        // in), all of them alike. (Flying in from where they'd be in the row,
        // the far right ones came on one after another.)
        if (!rowShows(index)) row = scaled(tile, 0.85f);
        if (!inGrid) tile = row; // not on the grid's page: it stays in the row, fading
        if (!rowShows(index) && !inGrid) return false;
        const float e = suInOutCubic(m_gridIn);
        card = {row.x + (tile.x - row.x) * e, row.y + (tile.y - row.y) * e, row.width + (tile.width - row.width) * e,
                row.height + (tile.height - row.height) * e};
        chosen = cRow + (cTile - cRow) * e;
        return true;
    }
    if (!cardRectAt(index, card, chosen)) return false;
    const auto& page = games();
    if (index < 0 || index >= static_cast<int>(page.size())) return true;
    if (!m_glides.empty()) {
        auto g = m_glides.find(page[(size_t)index].id);
        if (g != m_glides.end()) {
            const float left = 1.f - suOutCubic(g->second.t / g->second.dur);
            card.x += g->second.dx * left;
            card.y += g->second.dy * left;
        }
    }
    if (m_moving && index == sel() && m_moveTouch && gridOn()) {
        card.x = m_moveTouchX - card.width * 0.5f;
        card.y = m_moveTouchY - card.height * 0.5f;
    } else if (m_moveJiggle > 0.001f && index != sel()) {
        const float jig = m_moveJiggle, p = m_moveTime, seed = static_cast<float>(index) * 1.7f;
        const float sq = std::sin(p * 10.2f + seed * 2.3f);
        const float jw = card.width * (1.f + 0.012f * jig * sq), jh = card.height * (1.f - 0.012f * jig * sq);
        card.x += (card.width - jw) * 0.5f + 2.2f * jig * std::sin(p * 9.0f + seed);
        card.y += (card.height - jh) * 0.5f + 1.8f * jig * std::sin(p * 11.3f + seed * 1.7f);
        card.width = jw;
        card.height = jh;
    }
    return true;
}

// On the row's screen (as the row lays it out now, whichever layout is shown).
bool CardsActivity::rowShows(int index) const {
    const float rel = static_cast<float>(index) - m_scroll;
    if (wheelOn()) return wheelAt(rel).shown;
    const float x0 = kCardFirstX + rel * kCardPitch;
    return x0 < 1290.f && x0 + kCardPitch > -10.f;
}

float CardsActivity::rowPitch() const {
    return wheelOn() ? layout::wheel::kPitch * wheelScale() : kCardPitch;
}

bool CardsActivity::cardRectAt(int index, nxui::Rect& card, float& chosen) {
    const float rel = static_cast<float>(index) - m_scroll;
    // A page switch slides the row in from the side.
    float slide = (1.f - easeOut(m_pageIn)) * 160.f * static_cast<float>(m_pageDir);
    // Launching: the others make way.
    if (m_leaving && m_leaveIndex >= 0 && index != m_leaveIndex && launchStyle() == kZoom)
        slide += (index < m_leaveIndex ? -1.f : 1.f) * 420.f * easeIn(m_leaveT / 0.5f);
    if (gridOn()) {
        card = gridTileRect(index);
        if (card.x > 1290.f || card.x + card.width < -10.f) return false;
        chosen = index == sel() ? 1.f : 0.f;
        const float fs = gridFocusScale(index);
        if (std::abs(fs - 1.f) > 0.001f) card = scaled(card, fs);
        if (m_moving && index == sel()) // picked up: SwitchU's ghost, 1.07 and breathing
            card = scaled(card, 1.07f + 0.025f * std::sin(m_moveTime * 7.f));
        if (m_leaving) {
            const int style = launchStyle();
            if (style == kFade && index == m_leaveIndex) {
                const float hop = 0.5f - 0.5f * std::cos(6.28318f * clamp01(m_leaveT / 0.6f));
                card = scaled(card, 1.f + 0.06f * hop);
                card.y -= 20.f * hop;
            }
            if (style == kDive) {
                const float k = 1.f + 2.4f * easeIn(m_leaveT / 0.8f);
                card = {640.f + (card.x - 640.f) * k, 330.f + (card.y - 330.f) * k, card.width * k, card.height * k};
            }
        }
        return true;
    }
    if (wheelOn()) {
        // Each row.
        // Launching from the wheel, the chosen one starts from its big cover.
        const float k = std::max(0.f, rel + 1.f);
        const float rise = 1.f - easeOut((m_intro - 0.1f - 0.07f * k) / 0.5f);
        if (m_leaving && index == m_leaveIndex) {
            card = wheelCoverRect(slide);
        } else {
            const layout::WheelSlot w = wheelAt(rel);
            if (!w.shown) return false;
            card = {w.x + slide, w.y + 60.f * rise, w.w, w.h};
        }
        chosen = clamp01(1.f - std::abs(rel));
        if (m_moving && index == sel()) { // picked up
            card = scaled(card, 1.05f);
            card.x += (m_settings.wheelLeft ? 1.f : -1.f) * (22.f + 3.f * std::sin(m_decoTime * 6.f)); // (toward the middle)
        }
    } else {
        const float x0 = kCardFirstX + rel * kCardPitch + slide;
        float cx = x0 + kCardW * 0.5f; // the card's middle
        if (halo()) {
            if (std::abs(rel) > 2.95f) return false;
        } else if (x0 > 1290.f || x0 + kCardPitch < -10.f) {
            return false;
        }
        chosen = clamp01(1.f - std::abs(rel));
        const float grow = easeOutBack(chosen);
        float w = kCardW + kCardGrowW * grow, h = kCardH + kCardGrowH * grow;
        if (halo()) {
            // Halo (Settings > Look > Layout): the chosen card in the middle of the screen, a little
            // bigger; the others either side, smaller the further they are (haloFade fades them).
            // Between whole places (scrolling) the size and the place blend, so it glides.
            static const float kOffset[] = {0.f, 236.f, 415.f, 573.f, 731.f};
            static const float kSize[] = {1.06f, 0.76f, 0.58f, 0.5f, 0.5f};
            const float d = std::min(std::abs(rel), 3.f);
            const int at = static_cast<int>(d);
            const float f = d - static_cast<float>(at);
            const float offset = kOffset[at] + (kOffset[at + 1] - kOffset[at]) * f;
            const float size = (kSize[at] + (kSize[at + 1] - kSize[at]) * f) * (1.f + 0.03f * (grow - chosen)); // (the little pop)
            cx = 640.f + (rel < 0.f ? -offset : offset) + slide;
            w = kCardW * size;
            h = kCardH * size;
        }
        // Opening: the cards rise in one after another.
        const float k = std::max(0.f, rel + 1.f);
        const float rise = 1.f - easeOut((m_intro - 0.1f - 0.07f * k) / 0.5f);
        float lift = 7.f * chosen;
        if (m_moving && index == sel()) { // picked up
            w *= 1.05f;
            h *= 1.05f;
            lift += 22.f + 3.f * std::sin(m_decoTime * 6.f);
        }
        card = {cx - w * 0.5f, kCardMidY - h * 0.5f - lift + 60.f * rise, w, h};
    }
    if (m3() && !halo()) { // (Material 3: the row runs between the rail and the right edge)
        if (card.x < kM3Left) {
            card.width -= kM3Left - card.x;
            card.x = kM3Left;
        }
        if (card.x + card.width > kM3CardsRight) card.width = kM3CardsRight - card.x;
        if (card.width < 24.f) return false;
    }
    if (m_leaving) {
        const int style = launchStyle();
        if (style == kFade && index == m_leaveIndex) { // a smooth hop: up, a little bigger, and back down
            const float hop = 0.5f - 0.5f * std::cos(6.28318f * clamp01(m_leaveT / 0.6f));
            card = scaled(card, 1.f + 0.05f * hop);
            card.y -= 34.f * hop;
        }
        if (style == kDive) { // the whole row rushes at you
            const float k = 1.f + 2.4f * easeIn(m_leaveT / 0.8f);
            card = {640.f + (card.x - 640.f) * k, 330.f + (card.y - 330.f) * k, card.width * k, card.height * k};
        }
    }
    return true;
}

// ---------------------------------------------------------------- the cross view

// A game picked at random from the Games page (any game: not the one chosen
// now, nor a running one), chosen for him; A starts it.
void CardsActivity::surpriseMe() {
    const int page = pageHidden(kGames) ? m_page : kGames;
    const auto& list = pageGames(page);
    std::vector<int> pick;
    for (size_t i = 0; i < list.size(); ++i) {
        const Game& g = list[i];
        if (!g.action.empty() || isRunning(g.id)) continue;
        if (page == m_page && static_cast<int>(i) == sel() && list.size() > 1) continue;
        pick.push_back(static_cast<int>(i));
    }
    if (pick.empty()) {
        say("There's no game to pick from.");
        return;
    }
    static std::uint64_t seed = armGetSystemTick();
    seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
    const int index = pick[static_cast<size_t>((seed >> 33) % pick.size())];
    jumpTo(page, index);
    m_audio.play("tab_transition");
    say(trf("How about {game}? Press A to play.", {list[(size_t)index].name}));
}

// A custom page taken away: the pages after it move down one, in your order,
// the hidden ones and the one shown.
void CardsActivity::eraseCustomPage(int page) {
    if (page < kPageCount || page >= pageCount()) return;
    m_settings.customPages.erase(m_settings.customPages.begin() + page - kPageCount);
    for (auto* list : {&m_settings.pageOrder, &m_settings.hiddenPages}) {
        list->erase(std::remove(list->begin(), list->end(), page), list->end());
        for (int& id : *list) if (id > page) --id;
    }
    for (int p = page; p + 1 < Settings::kMaxPages; ++p) m_sels[p] = m_sels[p + 1];
    if (m_page == page) m_page = kGames;
    else if (m_page > page) --m_page;
}

// Genre pages: one for each genre of his games (the Games page's, by
// nlib.cc's genres), biggest first, as many as there's room for next to his
// own pages (20 in all). Off: all taken away.
void CardsActivity::syncGenrePages() {
    std::vector<std::pair<std::string, std::vector<std::string>>> want;
    if (m_settings.genrePages) {
        std::map<std::string, std::vector<std::string>> by;
        for (const Game& g : m_pages[kGames]) {
            if (!g.id || g.homebrew) continue;
            const auto it = m_genres.find(g.id);
            if (it != m_genres.end() && !it->second.empty()) by[it->second].push_back(idText(g.id));
        }
        for (auto& [name, ids] : by) want.emplace_back(name, std::move(ids)); // (every genre, one game or more)
        std::stable_sort(want.begin(), want.end(), [](const auto& a, const auto& b) { return a.second.size() > b.second.size(); });
        int own = 0;
        for (const CustomPage& p : m_settings.customPages) own += p.genre ? 0 : 1;
        const int room = static_cast<int>(Settings::kMaxCustomPages) - own; // (his own pages first)
        if (static_cast<int>(want.size()) > room) want.resize(static_cast<size_t>(std::max(0, room)));
    }
    bool changed = false;
    LibraryEdit edit(*this);
    for (int i = static_cast<int>(m_settings.customPages.size()) - 1; i >= 0; --i) { // gone: taken away
        const CustomPage& p = m_settings.customPages[(size_t)i];
        if (!p.genre) continue;
        const bool kept = std::any_of(want.begin(), want.end(), [&](const auto& w) { return w.first == p.name; });
        if (!kept) {
            eraseCustomPage(kPageCount + i);
            changed = true;
        }
    }
    for (auto& [name, ids] : want) {
        auto it = std::find_if(m_settings.customPages.begin(), m_settings.customPages.end(),
                               [&](const CustomPage& p) { return p.genre && p.name == name; });
        if (it == m_settings.customPages.end()) {
            if (m_settings.customPages.size() >= Settings::kMaxCustomPages) break;
            CustomPage page;
            page.name = name;
            page.titles = ids;
            page.genre = true;
            m_settings.customPages.push_back(std::move(page));
            changed = true;
        } else if (it->titles != ids) {
            it->titles = ids;
            changed = true;
        }
    }
    if (!changed) return;
    m_settings.normalizePages();
    m_settings.save();
    rebuildCustomPages();
    requeueArt();
}

// ---------------------------------------------------------------- backups

namespace {
// What a backup keeps besides the settings (not spotify.json: a sign-in).
const char* const kBackupFiles[] = {"genres.json", "lists.json"};

bool copyFile(const std::string& from, const std::string& to) {
    std::ifstream in(from, std::ios::binary);
    if (!in) return false;
    std::ofstream out(to + ".tmp", std::ios::binary | std::ios::trunc);
    out << in.rdbuf();
    out.close();
    if (!out) return false;
    std::error_code ec;
    std::filesystem::remove(to, ec);
    std::filesystem::rename(to + ".tmp", to, ec);
    return !ec;
}

} // namespace


bool CardsActivity::backupNow(bool quiet) {
    if (!m_settings.readable) return false; // (nothing of his to keep)
    const std::time_t now = std::time(nullptr);
    char name[32];
    std::strftime(name, sizeof(name), "%Y-%m-%d_%H%M%S", std::localtime(&now));
    const std::string dir = std::string(kBackups) + "/" + name;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    bool ok = !ec;
    if (ok) {
        std::ofstream f(dir + "/settings.json", std::ios::binary | std::ios::trunc);
        f << m_settings.text();
        ok = static_cast<bool>(f);
    }
    for (const char* file : kBackupFiles) copyFile(std::string("sdmc:/config/CardsNX/") + file, dir + "/" + file);
    // The 5 newest kept.
    auto all = listBackups();
    for (size_t i = 5; i < all.size(); ++i) std::filesystem::remove_all(std::string(kBackups) + "/" + all[i], ec);
    if (!quiet) say(ok ? "Backed up: config/CardsNX/backups." : "The backup couldn't be written to the SD card.");
    return ok;
}

void CardsActivity::autoBackup() {
    if (!m_settings.readable || m_settings.startedFresh) return; // (a damaged start: the old backups are what's wanted)
    const auto all = listBackups();
    if (!all.empty()) {
        std::tm t{};
        if (std::sscanf(all.front().c_str(), "%d-%d-%d", &t.tm_year, &t.tm_mon, &t.tm_mday) == 3) {
            t.tm_year -= 1900;
            t.tm_mon -= 1;
            const std::time_t at = std::mktime(&t);
            if (at > 0 && std::time(nullptr) - at < 7 * 24 * 3600) return;
        }
    }
    backupNow(true);
}

void CardsActivity::openBackups() {
    std::vector<MenuItem> items;
    items.push_back(action("Back up now", [this]() { backupNow(false); }));
    items.back().glyph = "download";
    for (const std::string& dir : listBackups()) {
        std::string label = dir; // 2026-11-22_164000 -> 2026-11-22 16:40
        if (label.size() >= 15 && label[10] == '_') label = label.substr(0, 10) + "  " + label.substr(11, 2) + ":" + label.substr(13, 2);
        items.push_back(action(trf("Restore {date}", {label}), [this, dir, label]() {
            openMenu(trf("Put back the settings from {date}? Your settings now are backed up first.", {label}),
                     {action("Restore", [this, dir]() { restoreBackup(dir); }, true), action("Cancel", [] {})});
        }));
        items.back().glyph = "restart";
    }
    if (items.size() == 1) items.push_back(info("No backups yet.", []() { return std::string(); }));
    items.push_back(action("Back", [] {}));
    openMenu("Backups", std::move(items));
}

// Put back: his settings now are backed up first (to undo it); then the
// backup's settings are read in place (as settings.restore.json is at a start)
// and everything shown is made again from them.
void CardsActivity::restoreBackup(const std::string& dir) {
    const std::string from = std::string(kBackups) + "/" + dir;
    if (!std::filesystem::exists(from + "/settings.json")) {
        say("That backup isn't there any more.");
        return;
    }
    if (!m_settings.startedFresh) backupNow(true);
    for (const char* file : kBackupFiles)
        if (std::filesystem::exists(from + "/" + file)) copyFile(from + "/" + file, std::string("sdmc:/config/CardsNX/") + file);
    if (!copyFile(from + "/settings.json", Settings::kRestore)) {
        say("The backup couldn't be read.");
        return;
    }
    {
        LibraryEdit edit(*this);
        m_settings.load(); // (reads settings.restore.json, saves it as settings.json, removes it)
        m_settings.startedFresh = false;
        m_favDirty = true;
        auto genres = loadGenres();
        for (auto& [id, g] : genres) m_genres[id] = std::move(g);
        applyNames();
        applyOrder(kHomebrew);
        applyOrder(kNintendo);
        rebuildCustomPages();
    }
    sortGames(m_settings.sort, false);
    applyTheme();
    if (m_page >= pageCount() || pageHidden(m_page)) goToPage(firstShownPage());
    requeueArt();
    m_sheetOpen = false; // (Settings shows the old values: closed)
    m_sheet.clear();
    m_audio.play("toggle_on");
    say("Settings restored. A new language shows after a restart.");
}

// ---------------------------------------------------------------- the details panel

void CardsActivity::openCrossInfo() {
    if (games().empty()) return;
    if (!m_crossInfo) m_crossBack = takeBackArm(); // (B: back where it was opened from)
    m_crossInfo = true;
    m_crossInfoSel = 0;
    m_crossFacts.id = 0; // (read again for this game)
    m_crossInfoScroll = 0;
    crossInfoFacts();
    if (const Game* g = current()) wantInfo(g->id);
    m_audio.play("show_modal");
    wantArt();
}

// Its achievements, earned of all (its pack's own and the milestones it can have).
void CardsActivity::crossInfoFacts() {
    const Game* g = current();
    if (!g || m_crossFacts.id == g->id) return;
    namespace ach = switchu::achievements;
    m_crossFacts = {};
    m_crossFacts.id = g->id;
    if (g->homebrew || !g->action.empty()) return;
    const ach::Earned earned = ach::load();
    const switchu::packs::Pack pack = switchu::packs::load(g->id);
    for (const switchu::packs::Achievement& p : pack.list) {
        ++m_crossFacts.achTotal;
        m_crossFacts.achEarned += earned.when.count(ach::key(g->id, ("p." + p.id).c_str())) ? 1 : 0;
    }
    const ach::Facts play{g->playSeconds};
    if (ach::milestonesEnabled())
        for (const ach::Milestone& m : ach::kPerGame) {
            if (!hasPerfect(m, pack)) continue;
            ++m_crossFacts.achTotal;
            m_crossFacts.achEarned += earned.when.count(ach::key(g->id, m.id)) || ach::progress(m, play) >= 1.f ? 1 : 0;
        }
}

std::vector<CardsActivity::CrossItem> CardsActivity::crossInfoActions() {
    std::vector<CrossItem> items;
    const Game* gp = current();
    if (!gp) return items;
    const Game g = *gp;
    items.push_back({isRunning(g.id) ? "Resume" : "Play", "play", nullptr, [this]() {
        m_crossInfo = false;
        press(1, sel());
        play();
    }});
    if (g.id && g.action != "get")
        items.push_back({isFavourite(g.id) ? "Unfavourite" : "Favourite", "star", nullptr,
                         [this, g]() { toggleFavourite(g); }});
    if (g.id) items.push_back({"Note", "tag", nullptr, [this, g]() { editNote(g); }});
    if (!g.homebrew && g.action.empty())
        items.push_back({"Achievements", "trophy", nullptr, [this, g]() { openAchievements(g); }});
    items.push_back({"More options", "dots", nullptr, [this]() { openOptions(); }});
    return items;
}

// The panel's buttons: left / right its buttons (along the bottom), A runs
// one; up / down scroll the description; L / R (ZL / ZR) the game before or
// after (the panel stays); B or + closes it.
void CardsActivity::updateCrossInfo() {
    auto& in = app().input();
    using B = nxui::Button;
    if (in.isDown(B::B) || in.isDown(B::Plus) || games().empty()) {
        m_crossInfo = false;
        m_audio.play("hide_modal");
        auto back = std::exchange(m_crossBack, nullptr); // B: back where it was opened from (+: closed)
        if (back && in.isDown(B::B) && !games().empty()) back();
        return;
    }
    const auto actions = crossInfoActions();
    const int n = static_cast<int>(actions.size());
    const bool left = in.isDown(B::DLeft) || in.isDown(B::LStickL) || in.isDown(B::RStickL);
    const bool right = in.isDown(B::DRight) || in.isDown(B::LStickR) || in.isDown(B::RStickR);
    if (left || right) {
        const int to = std::clamp(m_crossInfoSel + (left ? -1 : 1), 0, std::max(0, n - 1));
        if (to != m_crossInfoSel) m_audio.play("navigation");
        m_crossInfoSel = to;
    }
    if (in.isDown(B::DUp) || in.isDown(B::LStickU) || in.isDown(B::RStickU)) m_crossInfoScroll = std::max(0, m_crossInfoScroll - 1);
    if (in.isDown(B::DDown) || in.isDown(B::LStickD) || in.isDown(B::RStickD)) ++m_crossInfoScroll; // (drawing keeps it in range)
    if (in.isDown(B::L) || in.isDown(B::R) || in.isDown(B::ZL) || in.isDown(B::ZR)) {
        select(sel() + (in.isDown(B::L) || in.isDown(B::ZL) ? -1 : 1));
        crossInfoFacts();
        m_crossInfoScroll = 0;
        if (const Game* g = current()) wantInfo(g->id);
        m_crossInfoSel = std::min(m_crossInfoSel, static_cast<int>(crossInfoActions().size()) - 1);
    }
    if (in.isDown(B::A) && m_crossInfoSel >= 0 && m_crossInfoSel < n) {
        m_audio.play("activation");
        auto run = actions[(size_t)m_crossInfoSel].run;
        run();
    }
    if (in.isDown(B::X)) askClose();
}

// The panel on this game: its facts wanted first, if they aren't known yet.
void CardsActivity::wantInfo(std::uint64_t id) {
    if (!id || m_infos.count(id)) return;
    std::lock_guard<std::mutex> lk(m_mu);
    m_genreWant.erase(std::remove(m_genreWant.begin(), m_genreWant.end(), id), m_genreWant.end());
    m_genreWant.push_back(id); // (taken from the back: next)
    m_genreAsked.insert(id);
    m_cv.notify_all();
}

void CardsActivity::editNote(const Game& game) {
    const std::string key = idText(game.id);
    const auto it = m_settings.notes.find(key);
    askText("Note", "A line for yourself (empty: no note)", it != m_settings.notes.end() ? it->second : "", 80,
            [this, key](const std::string& text) {
                const auto first = text.find_first_not_of(" \t\r\n");
                if (first == std::string::npos) m_settings.notes.erase(key);
                else m_settings.notes[key] = text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
                m_settings.save();
            });
}

// ---------------------------------------------------------------- a channel (Channels: A)

void CardsActivity::openChannel() {
    if (!current() || m_leaving) return;
    m_chanOpen = true;
    m_chanSel = 1; // (Play, as the Wii's Start)
    m_chanSwap = 1.f;
    m_chanDir = 0;
    m_chanAt = m_time; // (it zooms in from now, not by the time since it was last open)
    if (!m_settings.motion) m_chanIn = 1.f;
    m_audio.play("show_modal");
    wantArt();
}

// The tiles behind on the chosen one's page, at once (L / R didn't move them).
void CardsActivity::channelPageCatchUp() {
    if (!gridOn() || m_gridPer <= 0) return;
    m_gridShown = m_gridFrom = std::max(0, sel()) / m_gridPer;
    m_gridSlideT = 1.f;
}

// quiet: given way to something else (a launch, Move, closeEverything), no sound of its own.
void CardsActivity::closeChannel(bool quiet) {
    if (!m_chanOpen) return;
    channelPageCatchUp();
    m_chanOpen = false;
    if (!m_settings.motion) m_chanIn = 0.f;
    if (!quiet) m_audio.play("hide_modal");
}

// L / R: the channel before or after (HOME behind stays as it is until it closes).
void CardsActivity::channelStep(int dir) {
    const int n = static_cast<int>(games().size());
    const int to = std::clamp(sel() + dir, 0, n - 1);
    if (n == 0 || to == sel()) return;
    select(to); // (its sound, its background asked for)
    m_sheen = 1.f; // (the tiles behind stay still: no light across the new one, no page slide; closing catches them up)
    m_chanDir = dir;
    m_chanSwap = m_settings.motion ? 0.f : 1.f;
    wantArt();
}

void CardsActivity::channelStart() {
    closeChannel(true); // (it zooms away as the game starts from its tile)
    m_audio.play("activation");
    press(1, sel());
    play();
}

// Left / right choose Back or Play, A presses it; B goes back; L / R (ZL / ZR)
// the channel before or after; + the game's options over it; X closes the open game.
void CardsActivity::updateChannel() {
    auto& in = app().input();
    using B = nxui::Button;
    if (!channelsOn() || !current() || m_moving || m_leaving) { // (+ > Move, Play...: it gives way)
        closeChannel(true);
        return;
    }
    if (in.isDown(B::B)) {
        closeChannel();
        return;
    }
    if (in.isDown(B::Plus)) {
        openOptions(); // (they close back to the channel)
        return;
    }
    const bool left = in.isDown(B::DLeft) || in.isDown(B::LStickL) || in.isDown(B::RStickL);
    const bool right = in.isDown(B::DRight) || in.isDown(B::LStickR) || in.isDown(B::RStickR);
    if ((left && m_chanSel != 0) || (right && m_chanSel != 1)) {
        m_chanSel = left ? 0 : 1;
        m_audio.play("navigation");
    }
    if (in.isDown(B::L) || in.isDown(B::ZL)) channelStep(-1);
    else if (in.isDown(B::R) || in.isDown(B::ZR)) channelStep(1);
    if (in.isDown(B::A)) {
        if (m_chanSel == 1) channelStart();
        else closeChannel();
        return;
    }
    if (in.isDown(B::X)) askClose();
}

// Touch: Back, Start, the arrows at the sides; outside the panel: back.
bool CardsActivity::channelTouch(float x, float y) {
    auto& in = app().input();
    if (!in.touchUp()) return in.isTouching();
    using namespace layout::channel;
    const int n = static_cast<int>(games().size());
    if (layout::inBox(kStart, x, y)) {
        m_chanSel = 1;
        channelStart();
    } else if (layout::inBox(kBack, x, y)) {
        m_chanSel = 0;
        closeChannel();
    } else if (x < layout::channel::kPanel.x && sel() > 0) {
        channelStep(-1);
    } else if (x >= layout::channel::kPanel.x + layout::channel::kPanel.w && sel() < n - 1) {
        channelStep(1);
    } else if (!layout::inBox(layout::channel::kPanel, x, y)) {
        closeChannel();
    }
    return true;
}

void CardsActivity::drawChannel(nxui::Renderer& r) {
    const float dt = std::clamp(m_time - m_chanAt, 0.f, 0.1f);
    m_chanAt = m_time;
    if (!channelsOn() || m_moving || m_leaving) closeChannel(true);
    m_chanIn += ((m_chanOpen ? 1.f : 0.f) - m_chanIn) * (m_settings.motion ? std::min(1.f, dt * 11.f) : 1.f);
    if (!m_chanOpen && m_chanIn < 0.01f) m_chanIn = 0.f;
    m_chanSwap = std::min(1.f, m_chanSwap + dt / layout::channel::kSwapSec);
    m_chanSpin = std::fmod(m_chanSpin + dt * layout::channel::kTurnsPerSecond, 1.f);
    if (m_chanIn <= 0.001f) return;
    const Game* gp = current();
    if (!gp) return;
    const Game& g = *gp;
    using namespace layout::channel;
    const float e = easeOut(m_chanIn), a = e;
    // It grows out of the middle of the screen (as the Wii's zooms out of its tile).
    const float k = 0.9f + 0.1f * e;
    auto at = [k](const layout::Box& b) {
        return nxui::Rect{640.f + (b.x - 640.f) * k, 360.f + (b.y - 360.f) * k, b.w * k, b.h * k};
    };
    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, 0.9f * a)); // (nearly hides HOME: what's behind it doesn't show L / R)
    const nxui::Rect panel = at(layout::channel::kPanel);
    const float pr = 30.f * k;
    frost(r, panel, pr, nxui::Color(0.06f, 0.07f, 0.10f, 0.88f * a));
    r.drawRoundedRectOutline(panel, nxui::Color(1.f, 1.f, 1.f, 0.18f * a), pr, 2.f);

    // The picture: the game's background picture, else its cover, else its icon,
    // filling the frame; L / R slide the next one in from its side.
    const nxui::Rect frame = at(kArt);
    const float fr = 22.f * k;
    auto it = m_art.find(g.id);
    const Art* art = it != m_art.end() ? &it->second : nullptr;
    const auto th = m_thumbs.find(g.id);
    const nxui::Texture* pic = art && art->bg && art->bg->valid() && art->bgKind != ArtKind::Icon ? art->bg.get()
                             : art && art->card && art->card->valid() && art->kind != ArtKind::Icon ? art->card.get()
                             : art && art->stock && art->stock->valid() ? art->stock.get()
                             : art && art->icon && art->icon->valid() ? art->icon.get()
                             : th != m_thumbs.end() && th->second.tex && th->second.tex->valid() ? th->second.tex.get() // (96 px: last)
                                                                                                  : nullptr;
    const float swap = easeOut(m_chanSwap);
    r.drawRoundedRect(frame, nxui::Color(0.02f, 0.03f, 0.05f, 0.9f * a), fr);
    r.pushClipRect(frame);
    const nxui::Rect face{frame.x + (1.f - swap) * 90.f * static_cast<float>(m_chanDir), frame.y, frame.width, frame.height};
    if (pic) drawCover(r, pic, face, fr, kWhite.withAlpha(a * swap));
    else {
        const std::string name = fit(m_fTitle, g.name, frame.width - 80.f);
        textMid(r, m_fTitle, name, face.x + (face.width - measured(m_fTitle, name).x) * 0.5f, face.y + face.height * 0.5f,
                kMuted.withAlpha(a * swap));
    }
    r.popClipRect();
    r.drawRoundedRectOutline(frame, nxui::Color(1.f, 1.f, 1.f, 0.30f * a), fr, 2.f);
    { // its name on a shade along the picture's bottom
        const float sh = 74.f * k;
        const nxui::Rect strip{frame.x, frame.y + frame.height - sh, frame.width, sh};
        r.beginRoundedMask(frame, fr);
        r.drawGradientRect(strip, nxui::Color(0.f, 0.f, 0.f, 0.f), nxui::Color(0.f, 0.f, 0.f, 0.62f * a));
        r.endRoundedMask();
        const float room = frame.width - 64.f - (m_settings.channelDisc && g.action.empty() ? 2.f * kDiscR * k + 40.f : 0.f);
        const std::string name = fit(m_fLabel, g.name, room);
        textMid(r, m_fLabel, name, frame.x + 32.f * k, strip.y + sh * 0.58f, kWhite.withAlpha(a * swap));
    }

    // A game's disc, turning: the game's icon over all of it, the light on
    // it staying put (as a real disc's does), the hub and hole in the middle.
    if (m_settings.channelDisc && g.action.empty()) {
        const nxui::Vec2 c{640.f + (kDiscX - 640.f) * k, 360.f + (kDiscY - 360.f) * k};
        const float R = kDiscR * k * (0.7f + 0.3f * e);
        r.drawCircle({c.x + 3.f, c.y + 7.f}, R + 2.f, nxui::Color(0.f, 0.f, 0.f, 0.35f * a), 64);
        const nxui::Texture* label = art && art->stock && art->stock->valid() ? art->stock.get()
                                   : art && art->icon && art->icon->valid() ? art->icon.get() : nullptr;
        if (label) r.drawTextureDisc(label, c, R, m_chanSpin * 6.2831853f, kWhite.withAlpha(a));
        else r.drawCircle(c, R, nxui::Color(0.86f, 0.88f, 0.92f, a), 64);
        for (int w = 0; w < 2; ++w) { // two soft wedges of light, opposite each other
            const float a0 = -2.2f + 3.14159265f * static_cast<float>(w);
            constexpr int kSteps = 6;
            for (int st = 0; st < kSteps; ++st) {
                const float t0 = a0 + 0.12f * static_cast<float>(st), t1 = t0 + 0.12f;
                const float fade = 1.f - static_cast<float>(st) / kSteps;
                r.drawTriangle(c, {c.x + std::cos(t0) * R * 0.98f, c.y + std::sin(t0) * R * 0.98f},
                               {c.x + std::cos(t1) * R * 0.98f, c.y + std::sin(t1) * R * 0.98f},
                               nxui::Color(1.f, 1.f, 1.f, 0.16f * fade * a));
            }
        }
        r.drawCircle(c, R * 0.2f, nxui::Color(0.82f, 0.85f, 0.90f, 0.92f * a), 40); // the hub
        r.drawCircle(c, R * 0.09f, nxui::Color(0.05f, 0.06f, 0.09f, a), 24);         // the hole
    }

    // Back and Play, big, the chosen one lit.
    const std::string startWord = isRunning(g.id) ? "Resume" : g.action == "get" ? "Get" : "Play";
    const struct { layout::Box box; const char* word; int index; } buttons[] = {{kBack, "Back", 0}, {kStart, startWord.c_str(), 1}};
    for (const auto& b : buttons) {
        const nxui::Rect rect = at(b.box);
        const bool chosen = m_chanSel == b.index;
        const float rad = rect.height * 0.5f;
        frost(r, rect, rad, chosen ? accent(0.92f * a) : glassTint(1.4f * a));
        r.drawRoundedRectOutline(rect, chosen ? nxui::Color(1.f, 1.f, 1.f, 0.85f * a) : nxui::Color(1.f, 1.f, 1.f, 0.22f * a),
                                 rad, chosen ? 3.f : 1.5f);
        if (chosen) {
            const float ring = 0.5f + 0.5f * std::sin(m_decoTime * 4.f);
            r.drawRoundedRectOutline(scaled(rect, 1.f + 0.04f * ring), accent(0.45f * (1.f - ring) * a), rad * 1.04f, 2.f);
        }
        const std::string word = fit(m_fPlay, b.word, rect.width - 40.f);
        textMid(r, m_fPlay, word, rect.x + (rect.width - measured(m_fPlay, word).x) * 0.5f, rect.y + rect.height * 0.5f,
                kWhite.withAlpha(a));
    }

    // The arrows beside it: L / R, or a tap, for the channel before / after.
    const int n = static_cast<int>(games().size());
    const float ay = frame.y + frame.height * 0.5f;
    if (sel() > 0) glassCircle(r, panel.x * 0.5f, ay, 52.f, false, "prev", 24.f, a, 0.f);
    if (sel() < n - 1) glassCircle(r, 1280.f - panel.x * 0.5f, ay, 52.f, false, "next", 24.f, a, 0.f);
}

void CardsActivity::drawCrossInfo(nxui::Renderer& r) {
    static float lastAt = 0.f;
    const float dt = std::clamp(m_time - lastAt, 0.f, 0.1f);
    lastAt = m_time;
    m_crossInfoIn += ((m_crossInfo ? 1.f : 0.f) - m_crossInfoIn) * (m_settings.motion ? std::min(1.f, dt * 12.f) : 1.f);
    if (!m_crossInfo && m_crossInfoIn < 0.01f) m_crossInfoIn = 0.f;
    if (m_crossInfoIn <= 0.001f) return;
    const Game* gp = current();
    if (!gp) return;
    const Game& g = *gp;
    crossInfoFacts(); // (the game changed under it: L / R, a touch)
    const float e = easeOut(m_crossInfoIn), a = e;
    const float w = 560.f;
    const nxui::Rect panel{1280.f - w * e, 0.f, w, 720.f};
    frost(r, panel, 0.f, nxui::Color(0.05f, 0.06f, 0.09f, 0.86f * a));
    r.drawRect({panel.x, 0.f, 1.5f, 720.f}, nxui::Color(1.f, 1.f, 1.f, 0.14f * a));
    const float x = panel.x + 32.f, cw = w - 64.f;
    const auto infoIt = m_infos.find(g.id);
    const GameInfo* info = infoIt != m_infos.end() && infoIt->second.found ? &infoIt->second : nullptr;

    // The art: the background picture (wide), else the card's; its icon over the corner.
    float y = 84.f;
    const auto it = m_art.find(g.id);
    const nxui::Rect art{x, y, cw, std::floor(cw * 0.40f)};
    const nxui::Texture* tex = nullptr;
    bool box = false;
    if (it != m_art.end()) {
        if (it->second.bg && it->second.bg->valid()) {
            tex = it->second.bg.get();
        } else if (it->second.card && it->second.card->valid()) {
            tex = it->second.card.get();
            box = it->second.kind == ArtKind::Box;
        }
    }
    if (tex) drawCover(r, tex, art, 14.f, kWhite.withAlpha(a), box ? 0.125f : 0.f, 0.f);
    else r.drawRoundedRect(art, nxui::Color(0.28f, 0.31f, 0.40f, 0.6f * a), 14.f);
    const nxui::Texture* stock = it != m_art.end() && it->second.stock && it->second.stock->valid() ? it->second.stock.get() : nullptr;
    if (stock) {
        const nxui::Rect ic{art.x + 14.f, art.y + art.height - 82.f, 68.f, 68.f};
        r.drawRoundedRect({ic.x - 3.f, ic.y - 3.f, ic.width + 6.f, ic.height + 6.f}, nxui::Color(0.f, 0.f, 0.f, 0.35f * a), 12.f);
        r.drawTextureRounded(stock, ic, 10.f, kWhite.withAlpha(a));
    }
    r.drawRoundedRectOutline(art, accent(0.5f * a), 14.f, 2.f);
    y = art.y + art.height + 26.f;

    textMid(r, m_fTitle, fit(m_fTitle, g.name, cw), x, y, kWhite.withAlpha(a));
    y += 28.f;
    std::string by = info && !info->publisher.empty() ? info->publisher : g.author;
    if (info && !info->developer.empty() && info->developer != by) by += (by.empty() ? "" : " / ") + info->developer;
    if (!g.version.empty()) by += (by.empty() ? "" : "  ·  ") + std::string("v") + g.version;
    if (!by.empty()) {
        textMid(r, m_fBody, fit(m_fBody, by, cw), x, y, kMuted.withAlpha(a));
        y += 30.f;
    }

    // The facts: three columns.
    struct Fact { std::string label, value; };
    std::vector<Fact> facts;
    facts.push_back({tr("Played"), playTime(g.playSeconds)});
    facts.push_back({tr("Last played"), lastPlayed(g.lastPlayed)});
    if (g.launches) facts.push_back({tr("Times started"), std::to_string(g.launches)});
    if (info && !info->released.empty()) facts.push_back({tr("Released"), info->released.substr(0, 10)});
    if (info && !info->genres.empty()) facts.push_back({tr("Genre"), info->genres.front()});
    if (info && !info->players.empty()) facts.push_back({tr("Players"), info->players});
    if (info && !info->size.empty()) facts.push_back({tr("Size"), info->size});
    if (info && !info->rating.empty()) facts.push_back({tr("Rating"), info->rating});
    if (m_settings.players && !g.homebrew) facts.push_back({tr("Online now"), std::to_string(onlineOf(g))});
    if (m_crossFacts.id == g.id && m_crossFacts.achTotal > 0)
        facts.push_back({tr("Achievements"), std::to_string(m_crossFacts.achEarned) + " / " + std::to_string(m_crossFacts.achTotal)});
    if (facts.size() > 9) facts.resize(9);
    const float colW = cw / 3.f;
    for (size_t i = 0; i < facts.size(); ++i) {
        const float fx = x + static_cast<float>(i % 3) * colW;
        const float fy = y + static_cast<float>(i / 3) * 44.f;
        textMid(r, m_fBadge, fit(m_fBadge, facts[i].label, colW - 10.f), fx, fy, kMuted.withAlpha(0.8f * a));
        textMid(r, m_fPill, fit(m_fPill, facts[i].value, colW - 10.f), fx, fy + 19.f, kWhite.withAlpha(a));
    }
    y += static_cast<float>((facts.size() + 2) / 3) * 44.f + 6.f;
    const auto note = m_settings.notes.find(idText(g.id));
    if (note != m_settings.notes.end() && !note->second.empty()) {
        textMid(r, m_fBody, fit(m_fBody, "“" + note->second + "”", cw), x, y, accent(a));
        y += 28.f;
    }

    // The description (up / down scroll it), down to the buttons.
    const float buttonsY = 720.f - 92.f;
    if (info && !info->description.empty()) {
        static std::uint64_t wrappedFor = 0;
        static std::vector<std::string> lines;
        if (wrappedFor != g.id) { // (wrapped once a game, not each frame)
            std::string text = info->description;
            for (char& c : text) if (c == '\n' || c == '\r') c = ' ';
            lines = wrap(m_fBody, text, cw);
            wrappedFor = g.id;
        }
        const int room = std::max(0, static_cast<int>((buttonsY - 14.f - y) / 23.f));
        m_crossInfoScroll = std::clamp(m_crossInfoScroll, 0, std::max(0, static_cast<int>(lines.size()) - room));
        for (int l = 0; l < room && m_crossInfoScroll + l < static_cast<int>(lines.size()); ++l)
            textMid(r, m_fBody, lines[(size_t)(m_crossInfoScroll + l)], x, y + 10.f + static_cast<float>(l) * 23.f,
                    nxui::Color(1.f, 1.f, 1.f, 0.78f * a));
        if (static_cast<int>(lines.size()) > room && room > 0) // more: a hint
            textMid(r, m_fBadge, m_crossInfoScroll + room < static_cast<int>(lines.size()) ? "▼" : "▲",
                    x + cw - 10.f, buttonsY - 12.f, kMuted.withAlpha(a));
    } else if (!m_infos.count(g.id) && !g.homebrew && g.action.empty() && g.id) {
        textMid(r, m_fBody, "Looking up this game...", x, y + 10.f, kMuted.withAlpha(0.7f * a));
    }

    // The buttons along the bottom.
    const auto actions = crossInfoActions();
    const float bw = cw / static_cast<float>(std::max<size_t>(1, actions.size()));
    for (size_t i = 0; i < actions.size(); ++i) {
        const nxui::Rect b{x + static_cast<float>(i) * bw + 3.f, buttonsY, bw - 6.f, 64.f};
        const bool chosen = static_cast<int>(i) == m_crossInfoSel;
        r.drawRoundedRect(b, chosen ? accent(0.24f * a) : nxui::Color(1.f, 1.f, 1.f, 0.06f * a), 12.f);
        if (chosen) r.drawRoundedRectOutline(b, accent(0.9f * a), 12.f, 2.f);
        icon(r, actions[i].glyph.c_str(), b.x + b.width * 0.5f, b.y + 22.f, 20.f, kWhite.withAlpha(a));
        const std::string label = fit(m_fBadge, actions[i].label, b.width - 8.f);
        textMid(r, m_fBadge, label, b.x + (b.width - measured(m_fBadge, tr(label)).x) * 0.5f, b.y + 48.f,
                kWhite.withAlpha(a * (chosen ? 1.f : 0.75f)));
    }
}

// + > Icon picture (and a category's, Settings > Cross view > Category icons):
// SteamGridDB's icons for the game, your own pictures, or its own icon back.
void CardsActivity::openIconPicker(const Game& g, const std::string& key, bool mineOnly, const std::string& query) {
    m_pickIconMode = true;
    m_pickIconMine = mineOnly;
    m_pickIconKey = key;
    m_pickCover = m_pickHero = false;
    m_pickWall = 0;
    m_pickGame = g;
    m_pickQuery = query;
    m_pickChoices.clear();
    m_pickTex.clear();
    m_pickSel = 0;
    const std::string sgdbKey = mineOnly ? std::string() : m_key;
    startPickJob([g, sgdbKey, query, mineOnly]() {
        offScreenCore();
        std::vector<TitleChoice> choices;
        if (!mineOnly) choices = iconChoices(forLookup(g), sgdbKey, 15, query);
        TitleChoice own; // "its own icon": the custom one taken away
        own.own = true;
        if (!mineOnly) {
            const std::vector<std::uint8_t> icon = gameIcon(g);
            int w = 0, h = 0;
            if (stbi_uc* px = icon.empty() ? nullptr : decodePicture(icon.data(), static_cast<int>(icon.size()), w, h)) {
                own.rgba.assign(px, px + static_cast<size_t>(w) * h * 4);
                stbi_image_free(px);
                shrink(own.rgba, w, h, 160);
                own.w = w;
                own.h = h;
            }
        }
        choices.insert(choices.begin(), std::move(own));
        if (query.empty()) {
            std::vector<TitleChoice> mine = myPictures(mineOnly ? 20 : 8);
            choices.insert(choices.begin() + 1, std::make_move_iterator(mine.begin()), std::make_move_iterator(mine.end()));
        }
        const size_t most = static_cast<size_t>(kPickCols * kPickRows);
        if (choices.size() > most) choices.resize(most);
        threadDone();
        return choices;
    });
    if (!m_pickOpen) {
        m_pickIn = m_settings.motion ? 0.f : 1.f;
        m_audio.play("show_modal");
        m_pickBack = takeBackArm(); // (B: back where it was opened from)
    }
    m_pickOpen = true;
    if (mineOnly) say("Your pictures: put PNG or JPG files in config/CardsNX/my-pictures.");
}

// Settings > Cross view > Category icons: a picture of his for each page's
// category (and System), from config/CardsNX/my-pictures.
void CardsActivity::openCategoryIcons() {
    std::vector<MenuItem> items;
    auto row = [this, &items](const std::string& label, const std::string& key) {
        items.push_back(action(label, [this, key, label]() {
            Game dummy;
            dummy.name = label;
            openIconPicker(dummy, key, true);
        }));
        items.back().value = [this, key]() { return tr(customIconFile(key).empty() ? "Default" : "Custom"); };
    };
    for (int p : crossPages()) row(pageName(p), "page-" + std::to_string(p));
    row(tr("System"), "system");
    items.push_back(action("Back", [] {}));
    openMenu("Category icons", std::move(items));
}

// Settings > Sound > Your music: every song found, on or off, in the order
// they play; one chosen: play it, turn it off or on, move it, delete it.
void CardsActivity::openMusicManager(int chosen) {
    const auto& all = m_audio.allTracks();
    const auto& titles = m_audio.allTitles();
    if (all.empty()) {
        openMenu("Your music", {info("No songs yet. Put MP3, OGG or WAV files in the music folder on the SD card, then Look for new music.",
                                     []() { return std::string(); }),
                                action("Look for new music", [this]() {
                                    m_audio.rescan();
                                    say("Looking in the music folder for new songs...");
                                }),
                                action("Back", [] {})});
        return;
    }
    // In the order they play: his order first, then as found (as Audio does).
    std::vector<size_t> list(all.size());
    for (size_t i = 0; i < list.size(); ++i) list[i] = i;
    auto rank = [this](const std::string& path) {
        const auto& order = m_settings.musicOrder;
        const auto it = std::find(order.begin(), order.end(), path);
        return it == order.end() ? order.size() : static_cast<size_t>(it - order.begin());
    };
    std::stable_sort(list.begin(), list.end(), [&](size_t a, size_t b) { return rank(all[a]) < rank(all[b]); });
    const std::string playing = m_audio.playingPath();
    std::vector<MenuItem> items;
    for (size_t k = 0; k < list.size(); ++k) {
        const std::string path = all[list[k]];
        const std::string title = list[k] < titles.size() ? titles[list[k]] : path;
        const int at = static_cast<int>(k);
        items.push_back(action(title, [this, path, at]() { openSongMenu(path, at); }));
        items.back().glyph = path == playing ? "play" : "music";
        items.back().value = [this, path]() {
            const auto& off = m_settings.musicOff;
            return tr(std::find(off.begin(), off.end(), path) != off.end() ? "Off" : "On");
        };
    }
    items.push_back(action("Back", [] {}));
    openMenu(trf("Your music · {n}", {std::to_string(all.size())}), std::move(items));
    m_menuSel = std::clamp(chosen, 0, static_cast<int>(m_menu.size()) - 1);
}

void CardsActivity::openSongMenu(const std::string& path, int at) {
    auto apply = [this]() {
        applyMusicList();
        m_settings.save();
    };
    // His order: every song as it plays now, then this one moved.
    auto move = [this, apply, path, at](int by) {
        const auto& all = m_audio.allTracks();
        std::vector<std::string> order(all.begin(), all.end());
        auto rank = [this](const std::string& p) {
            const auto& o = m_settings.musicOrder;
            const auto it = std::find(o.begin(), o.end(), p);
            return it == o.end() ? o.size() : static_cast<size_t>(it - o.begin());
        };
        std::stable_sort(order.begin(), order.end(), [&](const std::string& a, const std::string& b) { return rank(a) < rank(b); });
        const auto it = std::find(order.begin(), order.end(), path);
        if (it == order.end()) return;
        const int from = static_cast<int>(it - order.begin());
        const int to = std::clamp(from + by, 0, static_cast<int>(order.size()) - 1);
        if (to == from) return;
        std::string song = order[(size_t)from];
        order.erase(order.begin() + from);
        order.insert(order.begin() + to, song);
        m_settings.musicOrder = order;
        apply();
        openMusicManager(at + (to - from));
    };
    const auto& off = m_settings.musicOff;
    const bool isOff = std::find(off.begin(), off.end(), path) != off.end();
    std::vector<MenuItem> items;
    if (!isOff)
        items.push_back(action("Play now", [this, path]() {
            m_audio.setMusic(true, m_settings.musicVolume);
            // Its place among the songs played (on, in order).
            const auto& all = m_audio.allTracks();
            std::vector<std::string> on;
            for (const std::string& p : all)
                if (std::find(m_settings.musicOff.begin(), m_settings.musicOff.end(), p) == m_settings.musicOff.end()) on.push_back(p);
            auto rank = [this](const std::string& p) {
                const auto& o = m_settings.musicOrder;
                const auto it = std::find(o.begin(), o.end(), p);
                return it == o.end() ? o.size() : static_cast<size_t>(it - o.begin());
            };
            std::stable_sort(on.begin(), on.end(), [&](const std::string& a, const std::string& b) { return rank(a) < rank(b); });
            const auto it = std::find(on.begin(), on.end(), path);
            if (it != on.end()) m_audio.playTrack(static_cast<size_t>(it - on.begin()));
        }));
    items.push_back(action(isOff ? "Turn on" : "Turn off", [this, apply, path, at, isOff]() {
        auto& list = m_settings.musicOff;
        if (isOff) list.erase(std::remove(list.begin(), list.end(), path), list.end());
        else list.push_back(path);
        apply();
        openMusicManager(at);
    }));
    items.push_back(action("Add to a playlist", [this, path]() { openAddToPlaylist(path); }));
    items.push_back(action("Rename", [this, path, at]() { renameSong(path, at); }));
    items.push_back(action("Move up", [move]() { move(-1); }));
    items.push_back(action("Move down", [move]() { move(1); }));
    items.push_back(action("Delete from the SD card", [this, apply, path, at]() {
        openMenu("Delete this song from the SD card? It can't be undone.",
                 {action("Delete", [this, apply, path, at]() {
                      if (m_audio.playingPath() == path) m_audio.skip(1);
                      std::error_code ec;
                      std::filesystem::remove(path, ec);
                      auto& off = m_settings.musicOff;
                      off.erase(std::remove(off.begin(), off.end(), path), off.end());
                      auto& order = m_settings.musicOrder;
                      order.erase(std::remove(order.begin(), order.end(), path), order.end());
                      m_settings.save();
                      m_audio.rescan();
                      say(ec ? "The song couldn't be deleted." : "Deleted.");
                  }, true),
                  action("Cancel", [this, at]() { openMusicManager(at); })});
    }));
    items.push_back(action("Back", [this, at]() { openMusicManager(at); }));
    const std::string name = std::filesystem::path(path).filename().string();
    openMenu(name, std::move(items));
    m_menuBack = [this, at]() { openMusicManager(at); };
}

// The song's file renamed (its kind kept); its place in the order, on / off
// and the playlists go with it.
void CardsActivity::renameSong(const std::string& path, int at) {
    const std::filesystem::path old(path);
    askText("Rename the song", "Its name on the SD card", old.stem().string(), 60, [this, path, at, old](const std::string& text) {
        std::string name = text;
        for (char& c : name)
            if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') c = ' ';
        while (!name.empty() && (name.back() == ' ' || name.back() == '.')) name.pop_back();
        if (name.empty() || name == old.stem().string()) { openMusicManager(at); return; }
        const std::string to = (old.parent_path() / (name + old.extension().string())).string();
        std::error_code ec;
        if (std::filesystem::exists(to, ec)) { say("There's a song with that name already."); openMusicManager(at); return; }
        const bool playing = m_audio.playingPath() == path;
        if (playing) m_audio.skip(1); // (let go of its file)
        std::filesystem::rename(path, to, ec);
        if (ec) { say("The song couldn't be renamed."); openMusicManager(at); return; }
        auto swap = [&](std::vector<std::string>& list) { std::replace(list.begin(), list.end(), path, to); };
        swap(m_settings.musicOff);
        swap(m_settings.musicOrder);
        for (auto& [listName, songs] : m_settings.playlists) swap(songs);
        m_settings.save();
        m_audio.rescan();
        say(trf("Renamed: {name}", {name}));
    });
}

// ---------------------------------------------------------------- the row (Cross view > Style > Row)

namespace {
constexpr float kRowTabsY = 112.f;   // the page tabs' middle
constexpr float kRowY = 168.f;       // the tiles' top
constexpr float kRowBig = 232.f;     // the chosen tile
constexpr float kRowSmall = 156.f;   // the others
constexpr float kRowGap = 18.f;
constexpr float kRowX = 64.f;        // where the chosen one sits
} // namespace

void CardsActivity::drawCrossRow(nxui::Renderer& r) {
    const float dt = std::clamp(m_time - m_crossDrawnAt, 0.f, 0.1f);
    m_crossDrawnAt = m_time;
    const float k = m_settings.motion ? std::min(1.f, dt * 14.f) : 1.f;
    m_crossListIn = std::min(1.f, m_crossListIn + dt * 5.f);
    const float intro = easeOut(m_intro * 2.2f);
    const float listA = intro * easeOut(m_crossListIn);
    const float slide = (1.f - easeOut(m_crossListIn)) * 50.f;

    // Behind: the game's art; dimmed or dark if he likes; a shade at the bottom for the words.
    if (m_settings.crossBg > 0)
        r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.02f, 0.03f, 0.05f, (m_settings.crossBg == 1 ? 0.45f : 0.88f) * intro));
    r.drawGradientRect({0.f, 300.f, 1280.f, 420.f}, nxui::Color(0.f, 0.f, 0.f, 0.f), nxui::Color(0.f, 0.f, 0.f, 0.55f * intro));

    // The page tabs along the top (and System last): the strip scrolls to keep
    // the chosen one in sight; up from the games, they have the focus.
    const auto pages = crossPages();
    const int cat = crossCat();
    std::vector<float> tabX, tabW;
    rowTabPlaces(tabX, tabW);
    if (cat >= 0 && cat < static_cast<int>(tabX.size())) {
        float want = m_rowTabX;
        if (tabX[(size_t)cat] - want < 0.f) want = tabX[(size_t)cat];                             // (off to the left)
        if (tabX[(size_t)cat] + tabW[(size_t)cat] - want > 1216.f - kRowX) want = tabX[(size_t)cat] + tabW[(size_t)cat] - (1216.f - kRowX);
        m_rowTabX += (want - m_rowTabX) * k;
    }
    for (size_t i = 0; i < tabX.size(); ++i) {
        const float x = kRowX + tabX[i] - m_rowTabX;
        if (x > 1280.f || x + tabW[i] < 0.f) continue;
        const std::string name = static_cast<int>(i) >= static_cast<int>(pages.size()) ? tr("System") : pageName(pages[i]);
        const bool on = static_cast<int>(i) == cat;
        nxui::Font& f = on ? m_fLabel : m_fBody;
        const float edge = std::clamp(std::min(x - 8.f, 1272.f - (x + tabW[i])) / 40.f, 0.f, 1.f); // (fading at the screen's sides)
        if (on && m_rowTabs) { // the focus: a pill around it
            const float pulse = 0.8f + 0.2f * std::sin(m_decoTime * 5.f);
            r.drawRoundedRect({x - 14.f, kRowTabsY - 20.f, tabW[i] + 28.f, 40.f}, accent(0.20f * intro), 20.f);
            r.drawRoundedRectOutline({x - 14.f, kRowTabsY - 20.f, tabW[i] + 28.f, 40.f}, accent(pulse * intro), 20.f, 2.5f);
        }
        textMid(r, f, name, x, kRowTabsY, kWhite.withAlpha(intro * edge * (on ? 1.f : 0.6f)));
        if (on && !m_rowTabs) r.drawRoundedRect({x, kRowTabsY + 16.f, tabW[i], 3.f}, accent(intro), 1.5f);
    }

    // The tiles: the chosen one first on the left, big; the rest after it.
    const bool sys = m_crossSystem;
    const auto items = sys ? crossSystem() : std::vector<CrossItem>{};
    const auto& list = games();
    const int n = sys ? static_cast<int>(items.size()) : static_cast<int>(list.size());
    const int at = sys ? m_crossSysSel : std::max(0, sel());
    m_rowScroll += (static_cast<float>(at) - m_rowScroll) * k;
    if (n == 0) {
        textMid(r, m_fLabel, "Nothing on this page yet.", kRowX, kRowY + kRowBig * 0.5f, kMuted.withAlpha(listA));
        return;
    }
    const float scale = crossScale();
    const float big = kRowBig * scale, small = kRowSmall * scale;
    // x of tile i: the chosen at kRowX (big), the ones before it off to the left, after it to the right.
    auto tileAt = [&](int i, float& x, float& size) {
        const float d = static_cast<float>(i) - m_rowScroll;
        const float near = std::clamp(1.f - std::abs(d), 0.f, 1.f);
        size = small + (big - small) * near;
        if (d >= 0.f) x = kRowX + big * std::min(1.f, d) + kRowGap * std::min(1.f, d) + std::max(0.f, d - 1.f) * (small + kRowGap);
        else x = kRowX + d * (small + kRowGap);
        x += slide;
    };
    const int first = std::max(0, static_cast<int>(std::floor(m_rowScroll)) - 1);
    for (int i = first; i < n; ++i) {
        float x, size;
        tileAt(i, x, size);
        if (x > 1290.f) break;
        if (x + size < -10.f) continue;
        const bool chosen = i == at;
        const float a = listA * (x < kRowX - 4.f ? std::clamp(1.f - (kRowX - x) / (small + kRowGap), 0.f, 1.f) : 1.f);
        if (a <= 0.01f) continue;
        const nxui::Rect box{x, kRowY + (big - size), size, size}; // (bottoms lined up)
        if (chosen && !m_rowTabs) {
            r.drawRoundedRect({box.x - 5.f, box.y - 5.f, box.width + 10.f, box.height + 10.f}, accent(0.18f * a), 16.f);
            r.drawRoundedRectOutline({box.x - 5.f, box.y - 5.f, box.width + 10.f, box.height + 10.f}, accent(0.95f * a), 16.f, 3.f);
        }
        if (sys) {
            frost(r, box, 12.f, glassTint(a));
            icon(r, items[(size_t)i].glyph.c_str(), box.x + size * 0.5f, box.y + size * 0.5f, size * 0.32f, kWhite.withAlpha(a));
            continue;
        }
        const Game& g = list[(size_t)i];
        const auto it = m_art.find(g.id);
        const nxui::Texture* tex = it != m_art.end() && it->second.stock && it->second.stock->valid() ? it->second.stock.get() : nullptr;
        if (tex) {
            r.drawTextureRounded(tex, box, 12.f, kWhite.withAlpha(a));
        } else {
            frost(r, box, 12.f, glassTint(a));
            icon(r, g.homebrew ? "tag" : "pad", box.x + size * 0.5f, box.y + size * 0.5f, size * 0.3f, kWhite.withAlpha(a * 0.8f));
        }
        if (isFavourite(g.id))
            icon(r, "star", box.x + size - 16.f, box.y + 16.f, 20.f, nxui::Color(1.f, 0.8f, 0.2f, a));
        if (isRunning(g.id)) { // open now: a green bar under it
            r.drawRoundedRect({box.x + size * 0.3f, box.y + size + 6.f, size * 0.4f, 4.f}, kGreen.withAlpha(a), 2.f);
        }
    }

    // Under the chosen: its name and what's known about it.
    const float y0 = kRowY + big + 46.f;
    const float x0 = kRowX + slide;
    if (sys) {
        const CrossItem& item = items[(size_t)at];
        textMid(r, m_fTitle, item.label, x0, y0, kWhite.withAlpha(listA));
        if (item.value) {
            const std::string v = item.value();
            if (!v.empty()) textMid(r, m_fBody, v, x0, y0 + 34.f, kMuted.withAlpha(listA));
        }
        return;
    }
    const Game& g = list[(size_t)at];
    textMid(r, m_fTitle, fit(m_fTitle, g.name, 1150.f), x0, y0, kWhite.withAlpha(listA));
    float y = y0 + 34.f;
    std::string about;
    const int info = m_settings.crossInfo;
    if (info != 3 && (g.playSeconds || g.lastPlayed)) {
        if (info == 0) about = trf("{time} played", {playTime(g.playSeconds)}) + "  ·  " + lastPlayed(g.lastPlayed);
        else if (info == 1) about = trf("{time} played", {playTime(g.playSeconds)});
        else about = lastPlayed(g.lastPlayed);
    } else if (info != 3 && !g.author.empty()) {
        about = g.author;
    }
    float ax = x0;
    const int online = m_settings.players ? onlineOf(g) : 0;
    if (online > 0) {
        r.drawCircle({ax + 7.f, y}, 6.f, kGreen.withAlpha(listA), 20);
        const std::string on = trf("{n} online", {std::to_string(online)});
        textMid(r, m_fBody, on, ax + 20.f, y, kWhite.withAlpha(listA));
        ax += 20.f + measured(m_fBody, on).x + 22.f;
    }
    if (!about.empty()) textMid(r, m_fBody, fit(m_fBody, about, 1200.f - ax), ax, y, kMuted.withAlpha(listA));
    y += 30.f;
    const auto note = m_settings.notes.find(idText(g.id));
    if (note != m_settings.notes.end() && !note->second.empty()) {
        textMid(r, m_fBadge, fit(m_fBadge, note->second, 1150.f), x0, y, accent(0.9f * listA));
        y += 26.f;
    }
    // What the eShop says about it (kept on the SD card once fetched): who made it,
    // when, the genre and players; then its description, as much as fits.
    const auto infoIt = m_infos.find(g.id);
    if (infoIt != m_infos.end() && infoIt->second.found) {
        const GameInfo& info = infoIt->second;
        std::string facts;
        auto add = [&facts](const std::string& v) {
            if (v.empty()) return;
            if (!facts.empty()) facts += "  ·  ";
            facts += v;
        };
        add(info.publisher);
        add(info.released.substr(0, std::min<size_t>(10, info.released.size())));
        if (!info.genres.empty()) add(info.genres.front());
        if (!info.players.empty()) add(trf("{n} players", {info.players}));
        if (!facts.empty()) {
            textMid(r, m_fBody, fit(m_fBody, facts, 1150.f), x0, y + 4.f, nxui::Color(1.f, 1.f, 1.f, 0.85f * listA));
            y += 32.f;
        }
        if (!info.description.empty()) {
            static std::uint64_t wrappedFor = 0;
            static std::vector<std::string> lines;
            if (wrappedFor != g.id) { // (wrapped once a game)
                std::string text = info.description;
                for (char& c : text) if (c == '\n' || c == '\r') c = ' ';
                lines = wrap(m_fBody, text, 1150.f);
                wrappedFor = g.id;
            }
            const float bottom = 690.f;
            const int room = std::max(0, static_cast<int>((bottom - y) / 23.f));
            for (int l = 0; l < room && l < static_cast<int>(lines.size()); ++l) {
                std::string line = lines[(size_t)l];
                if (l == room - 1 && l + 1 < static_cast<int>(lines.size())) line = fit(m_fBody, line + " ...", 1150.f);
                textMid(r, m_fBody, line, x0, y + 6.f + static_cast<float>(l) * 23.f, nxui::Color(1.f, 1.f, 1.f, 0.7f * listA));
            }
            y += static_cast<float>(std::min<int>(room, static_cast<int>(lines.size()))) * 23.f;
        }
    } else if (!g.homebrew && g.action.empty() && g.id && !m_infos.count(g.id)) {
        textMid(r, m_fBody, "Looking up this game...", x0, y + 4.f, kMuted.withAlpha(0.6f * listA));
    }
}

void CardsActivity::rowTabPlaces(std::vector<float>& x, std::vector<float>& w) {
    const auto pages = crossPages();
    const int cats = static_cast<int>(pages.size()) + (m_settings.crossSystemCat ? 1 : 0);
    const int cat = crossCat();
    float at = 0.f;
    for (int i = 0; i < cats; ++i) {
        const std::string name = i >= static_cast<int>(pages.size()) ? tr("System") : pageName(pages[(size_t)i]);
        const float width = measured(i == cat ? m_fLabel : m_fBody, name).x;
        x.push_back(at);
        w.push_back(width);
        at += width + 34.f;
    }
}

// A tap: a tab goes to its page; a tile is chosen, and tapped again it starts.
bool CardsActivity::crossRowTouch(float x, float y) {
    auto& in = app().input();
    if (!in.touchUp()) return in.isTouching();
    if (std::abs(in.touchStartX() - x) > 30.f || std::abs(in.touchStartY() - y) > 30.f) { // a swipe
        const float dx = x - in.touchStartX(), dy = y - in.touchStartY();
        const int step = std::abs(dx) > std::abs(dy) ? (dx < 0.f ? 3 : -3) : 0;
        if (std::abs(dy) > std::abs(dx)) crossCatTo(crossCat() + (dy < 0.f ? 1 : -1));
        else if (m_crossSystem) m_crossSysSel = std::clamp(m_crossSysSel + step, 0, static_cast<int>(crossSystem().size()) - 1);
        else if (!games().empty()) select(sel() + step);
        return true;
    }
    if (y < kRowY - 10.f) { // the tabs
        std::vector<float> tabX, tabW;
        rowTabPlaces(tabX, tabW);
        for (size_t i = 0; i < tabX.size(); ++i) {
            const float tx = kRowX + tabX[i] - m_rowTabX;
            if (x >= tx - 14.f && x < tx + tabW[i] + 14.f) {
                crossCatTo(static_cast<int>(i));
                return true;
            }
        }
        return true;
    }
    const float scale = crossScale();
    const float big = kRowBig * scale, small = kRowSmall * scale;
    if (y > kRowY + big + 10.f) return true;
    const int n = m_crossSystem ? static_cast<int>(crossSystem().size()) : static_cast<int>(games().size());
    const int at = m_crossSystem ? m_crossSysSel : sel();
    int hit = -1;
    if (x >= kRowX && x < kRowX + big) hit = at;
    else if (x >= kRowX + big + kRowGap) hit = at + 1 + static_cast<int>((x - kRowX - big - kRowGap) / (small + kRowGap));
    else if (x < kRowX) hit = at - 1 - static_cast<int>((kRowX - x) / (small + kRowGap));
    if (hit < 0 || hit >= n) return true;
    if (hit == at) {
        if (m_crossSystem) {
            auto items = crossSystem();
            m_audio.play("activation");
            auto run = items[(size_t)hit].run;
            run();
        } else {
            press(1, sel());
            play();
        }
    } else if (m_crossSystem) {
        m_crossSysSel = hit;
        m_audio.play("navigation");
    } else {
        select(hit);
    }
    return true;
}

// ---------------------------------------------------------------- playlists

void CardsActivity::applyMusicList() {
    const auto it = m_settings.playlists.find(m_settings.playlist);
    if (!m_settings.playlist.empty() && it != m_settings.playlists.end())
        m_audio.setPlaylist({}, it->second, true); // (only its songs, in its order)
    else
        m_audio.setPlaylist(m_settings.musicOff, m_settings.musicOrder);
}

void CardsActivity::newPlaylist(std::function<void(const std::string&)> then) {
    askText("New playlist", "Its name", "", 40, [this, then](const std::string& text) {
        std::string name = text;
        while (!name.empty() && name.back() == ' ') name.pop_back();
        while (!name.empty() && name.front() == ' ') name.erase(name.begin());
        if (name.empty()) return;
        m_settings.playlists[name]; // (made, empty, if it wasn't there)
        m_settings.save();
        then(name);
    });
}

void CardsActivity::openPlaylists(int chosen) {
    std::vector<MenuItem> items;
    items.push_back(action("New playlist", [this]() { newPlaylist([this](const std::string& name) { openPlaylist(name); }); }));
    items.back().glyph = "playlist";
    for (const auto& [name, songs] : m_settings.playlists) {
        const std::string n = name;
        items.push_back(action(n, [this, n]() { openPlaylist(n); }));
        items.back().glyph = n == m_settings.playlist ? "play" : "music";
        items.back().value = [this, n]() {
            const auto it = m_settings.playlists.find(n);
            return trf("{n} songs", {std::to_string(it == m_settings.playlists.end() ? 0 : it->second.size())});
        };
    }
    items.push_back(action("Back", [] {}));
    openMenu("Playlists", std::move(items));
    m_menuSel = std::clamp(chosen, 0, static_cast<int>(m_menu.size()) - 1);
}

void CardsActivity::openPlaylist(const std::string& name) {
    if (!m_settings.playlists.count(name)) {
        openPlaylists();
        return;
    }
    const bool playing = m_settings.playlist == name;
    std::vector<MenuItem> items;
    items.push_back(action(playing ? "Stop playing this playlist" : "Play this playlist", [this, name, playing]() {
        m_settings.playlist = playing ? std::string() : name;
        applyMusicList();
        m_settings.save();
        say(playing ? tr("Playing all your songs.") : trf("Playing {name}.", {name}));
    }));
    items.push_back(action("Add or remove songs", [this, name]() { openPlaylistAdd(name); }));
    items.push_back(action("Rename", [this, name]() {
        askText("Rename playlist", "Its name", name, 40, [this, name](const std::string& text) {
            if (text.empty() || text == name || m_settings.playlists.count(text)) return;
            m_settings.playlists[text] = m_settings.playlists[name];
            m_settings.playlists.erase(name);
            if (m_settings.playlist == name) m_settings.playlist = text;
            m_settings.save();
            openPlaylist(text);
        });
    }));
    items.push_back(action("Delete playlist", [this, name]() {
        openMenu(trf("Delete the playlist {name}? The songs stay on the SD card.", {name}),
                 {action("Delete", [this, name]() {
                      m_settings.playlists.erase(name);
                      if (m_settings.playlist == name) m_settings.playlist.clear();
                      applyMusicList();
                      m_settings.save();
                      openPlaylists();
                  }, true),
                  action("Cancel", [this, name]() { openPlaylist(name); })});
    }));
    items.push_back(action("Back", [this]() { openPlaylists(); }));
    openMenu(trf("{name} · {n} songs", {name, std::to_string(m_settings.playlists[name].size())}), std::move(items));
    m_menuBack = [this]() { openPlaylists(); };
}

// Every song: in the playlist or not; one chosen goes in (at the end) or out.
void CardsActivity::openPlaylistAdd(const std::string& name, int chosen) {
    const auto& all = m_audio.allTracks();
    const auto& titles = m_audio.allTitles();
    std::vector<MenuItem> items;
    for (size_t i = 0; i < all.size(); ++i) {
        const std::string path = all[i];
        const int at = static_cast<int>(i);
        items.push_back(action(i < titles.size() ? titles[i] : path, [this, name, path, at]() {
            auto& list = m_settings.playlists[name];
            const auto it = std::find(list.begin(), list.end(), path);
            if (it == list.end()) list.push_back(path);
            else list.erase(it);
            if (m_settings.playlist == name) applyMusicList();
            m_settings.save();
            openPlaylistAdd(name, at);
        }));
        items.back().value = [this, name, path]() { // (find: drawing never adds a playlist)
            const auto pl = m_settings.playlists.find(name);
            if (pl == m_settings.playlists.end()) return std::string();
            const auto& list = pl->second;
            return tr(std::find(list.begin(), list.end(), path) != list.end() ? "In it" : "");
        };
    }
    if (all.empty()) items.push_back(info("No songs yet. Put some in the music folder, or copy a game's (+ > Info… > Copy its music).",
                                          []() { return std::string(); }));
    items.push_back(action("Done", [this, name]() { openPlaylist(name); }));
    openMenu(trf("Songs in {name}", {name}), std::move(items));
    m_menuBack = [this, name]() { openPlaylist(name); };
    m_menuSel = std::clamp(chosen, 0, static_cast<int>(m_menu.size()) - 1);
}

void CardsActivity::openAddToPlaylist(const std::string& path) {
    auto add = [this, path](const std::string& name) {
        auto& list = m_settings.playlists[name];
        if (std::find(list.begin(), list.end(), path) == list.end()) list.push_back(path);
        if (m_settings.playlist == name) applyMusicList();
        m_settings.save();
        say(trf("Added to {name}.", {name}));
    };
    std::vector<MenuItem> items;
    for (const auto& [name, songs] : m_settings.playlists) {
        const std::string n = name;
        items.push_back(action(n, [add, n]() { add(n); }));
    }
    items.push_back(action("New playlist", [this, add]() { newPlaylist(add); }));
    items.push_back(action("Back", [] {}));
    openMenu("Add to a playlist", std::move(items));
}

// ---------------------------------------------------------------- a game's music

void CardsActivity::copyGameMusic(const Game& game) {
    if (m_gmJob == 3 && m_gm) {
        say(trf("Already copying {game}'s music: {done} of {found}.",
                {m_gmGame, std::to_string(m_gm->done.load()), std::to_string(m_gm->found.load())}));
        return;
    }
    if (m_gmJob) { say("Wait a moment: still looking at the last game's music."); return; }
    if (m_gmFiles && m_gmId == game.id) { openSongPicker(); return; } // (still open)
    m_audio.stopPreview();
    m_gmFiles.reset();
    m_gmGame = game.name;
    m_gmId = game.id;
    m_gmHearing = -1;
    const std::uint64_t id = game.id;
    const std::string name = game.name;
    if (std::FILE* f = std::fopen("sdmc:/config/CardsNX/gamemusic.log", "a")) { // (so a try always shows)
        std::fprintf(f, "asked: %s (%016llX)\n", name.c_str(), static_cast<unsigned long long>(id));
        std::fclose(f);
    }
    gameMusicJob(1, [this, id, name]() {
        std::string why;
        std::unique_ptr<gamemusic::GameFiles> files = gamemusic::GameFiles::open(id, name, why);
        std::lock_guard<std::mutex> lk(m_gmMu);
        m_gmOpened = std::move(files);
        m_gmWhy = why;
    });
    say(trf("Looking for {game}'s music...", {name}));
}

// The job on its thread; m_gmJobDone when it's done (onUpdate looks).
void CardsActivity::gameMusicJob(int job, std::function<void()> work) {
    if (m_gmThread.joinable()) m_gmThread.join();
    m_gmJob = job;
    m_gmJobDone = false;
    try {
        m_gmThread = std::thread([this, work = std::move(work)]() {
            offScreenCore();
            work();
            threadDone();
            m_gmJobDone = true;
        });
    } catch (...) {
        m_gmJob = 0;
        notifyCard(m_gmGame, tr("No music copied: it couldn't start"), "music");
    }
}

void CardsActivity::checkGameMusicJob() {
    if (!m_gmJob || !m_gmJobDone) return;
    if (m_gmThread.joinable()) m_gmThread.join();
    const int job = m_gmJob.exchange(0);
    m_gmJobDone = false;
    if (job == 1) {
        std::string why;
        {
            std::lock_guard<std::mutex> lk(m_gmMu);
            m_gmFiles = std::move(m_gmOpened);
            why = m_gmWhy;
        }
        if (!m_gmFiles) { notifyCard(m_gmGame, trf("No music copied: {why}", {why}), "music"); return; }
        if (m_gmFiles->songs.empty()) {
            std::string kinds;
            for (const auto& [ext, n] : m_gmFiles->skipped) kinds += (kinds.empty() ? "" : ", ") + ext;
            notifyCard(m_gmGame,
                       kinds.empty() ? tr("No music found in this game")
                                     : trf("Its music is in a format that can't be read yet ({kinds})", {kinds}), "music");
            m_gmFiles.reset();
            return;
        }
        openSongPicker();
    } else if (job == 2) {
        std::vector<std::uint8_t> song;
        std::unique_ptr<gamemusic::WavStream> stream;
        std::string why;
        {
            std::lock_guard<std::mutex> lk(m_gmMu);
            song = std::move(m_gmHeard);
            stream = std::move(m_gmHeardStream);
            why = m_gmWhy;
        }
        if (song.empty() && !stream) { say(trf("It can't be played: {why}", {why})); m_gmHearing = -1; return; }
        m_audio.setMusic(true, m_settings.musicVolume);
        if (stream) m_audio.preview(std::move(stream));
        else m_audio.preview(std::move(song));
        if (!m_audio.previewing()) { say("It can't be played."); m_gmHearing = -1; }
    } else if (job == 3) {
        checkGameMusic();
    }
}

// The game's songs: X hears one (X again: stops), Y chooses it or leaves it
// out, A has the rest (rename); then copy the chosen ones. B in a song's own
// list comes back here, where it was.
constexpr int kSongRows = 3; // the rows above the songs: copy, all, none

void CardsActivity::listenToSong(int k) {
    if (!m_gmFiles || k < 0 || k >= static_cast<int>(m_gmFiles->songs.size())) return;
    if (m_gmHearing == k && m_audio.previewing()) { // (X again: stop)
        m_audio.stopPreview();
        m_gmHearing = -1;
        return;
    }
    if (m_gmJob) { say("Wait a moment..."); return; }
    m_gmHearing = k;
    gamemusic::GameFiles* files = m_gmFiles.get();
    const gamemusic::Song song = files->songs[(size_t)k];
    gameMusicJob(2, [this, files, song]() {
        std::vector<std::uint8_t> data;
        std::unique_ptr<gamemusic::WavStream> stream;
        std::string why;
        if (song.sub >= 0) { // (vgmstream's: decoded as it plays)
            stream = gamemusic::WavStream::open(gamemusic::VgmSong::open(files->fileSet(), song.path, song.sub, why));
            if (!stream && why.empty()) why = "it couldn't be opened";
        } else if (!files->read(song, data, why)) {
            data.clear();
        } else if (!gamemusic::isStream(data)) {
            data.clear();
            why = "not a song it can play";
        }
        std::lock_guard<std::mutex> lk(m_gmMu);
        m_gmHeard = std::move(data);
        m_gmHeardStream = std::move(stream);
        m_gmWhy = why;
    });
}

void CardsActivity::openSongPicker(int chosen) {
    if (!m_gmFiles) return;
    auto& songs = m_gmFiles->songs;
    std::vector<MenuItem> items;
    items.push_back(action("Copy the chosen songs", [this]() {
        if (!m_gmFiles || m_gmJob) return;
        int n = 0;
        for (const auto& s : m_gmFiles->songs) n += s.chosen;
        if (!n) { say("Choose a song first."); openSongPicker(0); return; }
        m_audio.stopPreview();
        m_gmHearing = -1;
        m_gm = std::make_unique<gamemusic::Progress>();
        gamemusic::Progress* p = m_gm.get();
        gamemusic::GameFiles* files = m_gmFiles.get();
        const std::string name = m_gmGame;
        gameMusicJob(3, [p, files, name]() { gamemusic::copySongs(*files, name, *p); });
        say(trf("Copying {n} of {game}'s songs... you can carry on.", {std::to_string(n), name}));
    }));
    items.back().glyph = "download";
    items.back().value = [this]() -> std::string {
        if (!m_gmFiles) return {};
        int n = 0;
        std::uint64_t bytes = 0;
        for (const auto& s : m_gmFiles->songs)
            if (s.chosen) { ++n; bytes += s.bytes(); }
        return std::to_string(n) + " · " + std::to_string(bytes >> 20) + " MB";
    };
    items.push_back(action("Choose all", [this]() {
        for (auto& s : m_gmFiles->songs) s.chosen = true;
    }));
    items.back().stay = true;
    items.push_back(action("Choose none", [this]() {
        for (auto& s : m_gmFiles->songs) s.chosen = false;
    }));
    items.back().stay = true;
    for (size_t i = 0; i < songs.size(); ++i) {
        const int k = static_cast<int>(i);
        items.push_back(action(songs[i].name, [this, k]() { openSongOptions(k); }));
        items.back().glyph = "music";
        items.back().value = [this, k]() -> std::string {
            if (!m_gmFiles || k >= static_cast<int>(m_gmFiles->songs.size())) return {};
            const bool hearing = k == m_gmHearing && (m_audio.previewing() || m_gmJob == 2);
            return (hearing ? tr("Playing") + "  " : std::string()) + tr(m_gmFiles->songs[(size_t)k].chosen ? "On" : "Off");
        };
        items.back().aHint = "More";
        items.back().onX = [this, k]() { listenToSong(k); };
        items.back().xHint = [this, k]() -> const char* {
            return k == m_gmHearing && (m_audio.previewing() || m_gmJob == 2) ? "Stop" : "Listen";
        };
        items.back().yHint = [this, k]() -> const char* {
            return m_gmFiles && k < static_cast<int>(m_gmFiles->songs.size()) && m_gmFiles->songs[(size_t)k].chosen ? "Leave out" : "Choose";
        };
        items.back().onY = [this, k]() {
            if (!m_gmFiles || m_gmJob == 3) return;
            auto& song = m_gmFiles->songs[(size_t)k];
            song.chosen = !song.chosen;
            m_audio.play(song.chosen ? "toggle_on" : "toggle_off");
        };
    }
    items.push_back(action("Done", [this]() {
        m_audio.stopPreview();
        m_gmHearing = -1;
        if (!m_gmJob) m_gmFiles.reset(); // (its files closed)
    }));
    m_gmPickerTitle = trf("{game} · {n} songs", {m_gmGame, std::to_string(songs.size())});
    openMenu(m_gmPickerTitle, std::move(items));
    m_menuSel = std::clamp(chosen, 0, static_cast<int>(m_menu.size()) - 1);
}

void CardsActivity::openSongOptions(int k) {
    if (!m_gmFiles || k < 0 || k >= static_cast<int>(m_gmFiles->songs.size())) return;
    const int row = k + kSongRows;
    const gamemusic::Song& s = m_gmFiles->songs[(size_t)k];
    std::vector<MenuItem> items;
    const bool hearing = m_gmHearing == k && m_audio.previewing();
    items.push_back(action(hearing ? "Stop listening" : "Listen", [this, k, row]() {
        listenToSong(k);
        openSongPicker(row);
    }));
    items.back().glyph = hearing ? "pause" : "play";
    items.push_back(action(s.chosen ? "Leave it out" : "Choose it", [this, k, row]() {
        auto& song = m_gmFiles->songs[(size_t)k];
        song.chosen = !song.chosen;
        openSongPicker(row);
    }));
    items.back().glyph = "check";
    items.push_back(action("Rename", [this, k, row]() {
        const std::string now = m_gmFiles->songs[(size_t)k].name;
        askText("Rename the song", "Its name on the SD card", now, 60, [this, k, row](const std::string& text) {
            if (!m_gmFiles || k >= static_cast<int>(m_gmFiles->songs.size())) return;
            std::string name = text;
            for (char& c : name)
                if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') c = ' ';
            while (!name.empty() && (name.back() == ' ' || name.back() == '.')) name.pop_back();
            if (!name.empty()) m_gmFiles->songs[(size_t)k].name = name;
            openSongPicker(row);
        });
    }));
    items.back().glyph = "tag";
    items.push_back(action("Back", [this, row]() { openSongPicker(row); }));
    openMenu(s.name + " · " + std::to_string(std::max<std::uint64_t>(1, s.bytes() >> 20)) + " MB", std::move(items));
    m_menuBack = [this, row]() { openSongPicker(row); };
}

// Done: its songs found by the music player, a playlist of them, and a word.
void CardsActivity::checkGameMusic() {
    std::unique_ptr<gamemusic::Progress> p = std::move(m_gm);
    m_gmFiles.reset(); // (its files closed)
    if (!p) return;
    std::vector<std::string> files;
    std::string error;
    {
        std::lock_guard<std::mutex> lk(p->mu);
        files = p->files;
        error = p->error;
    }
    if (!files.empty()) {
        auto& list = m_settings.playlists[m_gmGame];
        for (const std::string& f : files)
            if (std::find(list.begin(), list.end(), f) == list.end()) list.push_back(f);
        m_settings.save();
        m_audio.rescan();
        notifyCard(m_gmGame, trf("{n} songs copied: Settings > Sound > Playlists", {std::to_string(files.size())}), "music");
    } else if (!error.empty()) {
        notifyCard(m_gmGame, trf("No music copied: {why}", {error}), "music");
    } else {
        notifyCard(m_gmGame, tr("No music copied"), "music");
    }
}

// Y: Cards, Wheel, Grid, Channels, the cross view, and round again.
void CardsActivity::cycleView() {
    const layout::Layout to = layout::next(layout::current(m_settings));
    setLayout(to);
    if (to != layout::Layout::Cross) say(layout::name(to)); // (the cross view says its own)
}

// One way to change the home layout (Y, Settings > Look > Home layout): the row
// and the grid morph into each other as before; the cross view comes and goes
// as before; between the row's own looks (and the grid's) the page fades in.
// The selection, the page and the scroll stay.
void CardsActivity::setLayout(layout::Layout to) {
    using layout::Layout;
    const Layout from = layout::current(m_settings);
    if (to == from) return;
    Settings want = m_settings;
    layout::apply(want, to);
    const bool styleChanged = want.rowStyle != m_settings.rowStyle || want.gridStyle != m_settings.gridStyle;
    m_settings.rowStyle = want.rowStyle;
    m_settings.gridStyle = want.gridStyle;
    if (from == Layout::Cross) setCrossView(false); // (to the row or the grid, as it was)
    if (to == Layout::Cross) {
        if (m_settings.gridView) toggleGrid(); // (the grid goes: the cards under it, not shown)
        setCrossView(true);
        return;
    }
    if (m_settings.gridView != want.gridView) {
        if (want.gridView) applyGridLayout(); // (Channels' tiles or the icons', before it morphs into them)
        toggleGrid();                         // (saves)
        return;
    }
    if (want.gridView) applyGridLayout();
    if (styleChanged) { // the same model, another look: it fades in where it was
        m_dragging = false;
        m_flingV = 0.f;
        m_scroll = static_cast<float>(std::max(0, sel()));
        m_pageDir = 0;
        m_pageIn = m_settings.motion ? 0.f : 1.f;
        if (noPanel() && m_zone == Zone::Bottom) m_zone = Zone::Cards;
        m_audio.play("toggle_on");
        wantArt();
    }
    m_settings.save();
}

void CardsActivity::setCrossView(bool on) {
    if (on == m_settings.xmbView) return;
    m_settings.xmbView = on;
    m_settings.save();
    m_zone = Zone::Cards;
    m_crossSystem = false;
    m_crossCat = static_cast<float>(crossCat());
    m_crossRow = static_cast<float>(std::max(0, sel()));
    m_rowScroll = m_crossRow;
    m_rowTabs = false;
    m_crossListIn = m_settings.motion ? 0.f : 1.f;
    m_scroll = static_cast<float>(std::max(0, sel())); // (the cards: where they were)
    m_audio.play(on ? "toggle_on" : "toggle_off");
    if (on) say("Cross view");
    wantArt();
}

std::vector<int> CardsActivity::crossPages() const {
    std::vector<int> pages;
    for (int p : m_settings.pageOrder)
        if (p >= 0 && p < pageCount() && !pageHidden(p)) pages.push_back(p);
    if (pages.empty()) pages.push_back(m_page);
    return pages;
}

float CardsActivity::crossX() const { return m_settings.crossPos == 1 ? 470.f : 250.f; }
float CardsActivity::crossScale() const { return m_settings.crossSize == 0 ? 0.8f : m_settings.crossSize == 2 ? 1.18f : 1.f; }

int CardsActivity::crossCat() const {
    const auto pages = crossPages();
    if (m_crossSystem) return static_cast<int>(pages.size());
    for (size_t i = 0; i < pages.size(); ++i)
        if (pages[i] == m_page) return static_cast<int>(i);
    return 0;
}

void CardsActivity::crossCatTo(int cat) {
    const auto pages = crossPages();
    cat = std::clamp(cat, 0, static_cast<int>(pages.size()) - (m_settings.crossSystemCat ? 0 : 1));
    if (cat == crossCat()) return;
    m_crossListIn = m_settings.motion ? 0.f : 1.f;
    if (cat == static_cast<int>(pages.size())) {
        m_crossSystem = true;
        m_crossSysSel = 0;
        m_crossSysRow = 0.f;
        m_rowScroll = 0.f;
        m_audio.play("tab_transition");
        return;
    }
    m_crossSystem = false;
    if (pages[(size_t)cat] == m_page) {
        m_audio.play("tab_transition");
    } else {
        goToPage(pages[(size_t)cat], cat > crossCat() ? 1 : -1);
    }
    m_crossRow = static_cast<float>(std::max(0, sel()));
    m_rowScroll = m_crossRow; // (the row: from where that page was, not sliding over from the last one)
}

// System: what the bar's buttons do, as a list.
std::vector<CardsActivity::CrossItem> CardsActivity::crossSystem() {
    std::vector<CrossItem> items;
    items.push_back({"Settings", "gear", nullptr, [this]() { openSettings(); }});
    items.push_back({"Search games", "search", nullptr, [this]() { searchGames(); }});
    items.push_back({"Surprise me", "shuffle", nullptr, [this]() { surpriseMe(); }});
    items.push_back({"Sort games", "sort", [this]() { return tr(kSortNames[std::clamp(m_settings.sort, 0, kSorts - 1)]); },
                     [this]() { activateTop(kTopSort); }});
    if (m_settings.players)
        items.push_back({"Nextendo players", "nextendo",
                         [this]() { return m_playersTotal >= 0 ? trf("{n} online", {std::to_string(m_playersTotal)}) : std::string(); },
                         [this]() { openPlayerList(); }});
    items.push_back({"Notifications", "bell", nullptr, [this]() { openNotifications(); }});
    items.push_back({"Quick Settings", "sun", nullptr, [this]() { openQuick(); }});
    items.push_back({"Power", "power", nullptr, [this]() { openPower(); }});
    return items;
}

// The cross view's buttons: left / right the category, up / down the list
// (up from its top: the bar), A starts it, + its options; L / R five rows,
// ZL / ZR the category too. Y as everywhere. False: the bar's turn.
bool CardsActivity::updateCross(float dt) {
    auto& in = app().input();
    using B = nxui::Button;
    if (m_crossSystem && !m_settings.crossSystemCat) m_crossSystem = false; // (turned off while it was chosen)
    if (m_crossInfo) {
        updateCrossInfo();
        return true;
    }
    const bool left = in.isHeld(B::DLeft) || in.isHeld(B::LStickL) || in.isHeld(B::RStickL);
    const bool right = in.isHeld(B::DRight) || in.isHeld(B::LStickR) || in.isHeld(B::RStickR);
    const bool up = in.isHeld(B::DUp) || in.isHeld(B::LStickU) || in.isHeld(B::RStickU);
    const bool down = in.isHeld(B::DDown) || in.isHeld(B::LStickD) || in.isHeld(B::RStickD);
    const bool leftDown = in.isDown(B::DLeft) || in.isDown(B::LStickL) || in.isDown(B::RStickL);
    const bool rightDown = in.isDown(B::DRight) || in.isDown(B::LStickR) || in.isDown(B::RStickR);
    const bool upDown = in.isDown(B::DUp) || in.isDown(B::LStickU) || in.isDown(B::RStickU);
    const bool downDown = in.isDown(B::DDown) || in.isDown(B::LStickD) || in.isDown(B::RStickD);

    if (m_settings.crossStyle == 1) {
        // The row: left / right the games; ZL / ZR the games too (held: on
        // and on); up to the page tabs (left / right there change page, down
        // back to the games, up again the bar); L / R the pages from anywhere.
        int step = leftDown ? -1 : rightDown ? 1 : 0;
        if (step) m_crossVRepeat = 0.32f;
        else if (left || right) {
            if ((m_crossVRepeat -= dt) <= 0.f) {
                step = left ? -1 : 1;
                m_crossVRepeat = 0.07f;
            }
        }
        int zstep = in.isDown(B::ZL) ? -1 : in.isDown(B::ZR) ? 1 : 0;
        if (zstep) m_rowZRepeat = 0.32f;
        else if (in.isHeld(B::ZL) || in.isHeld(B::ZR)) {
            if ((m_rowZRepeat -= dt) <= 0.f) {
                zstep = in.isHeld(B::ZL) ? -1 : 1;
                m_rowZRepeat = 0.07f;
            }
        }
        if (in.isDown(B::L)) crossCatTo(crossCat() - 1);
        if (in.isDown(B::R)) crossCatTo(crossCat() + 1);
        if (m_rowTabs) {
            if (step) crossCatTo(crossCat() + step);
            if (downDown) {
                m_rowTabs = false;
                m_audio.play("navigation");
            } else if (upDown) {
                m_rowTabs = false;
                m_zone = Zone::Top;
                m_audio.play("navigation");
            }
            step = 0;
        } else if (upDown) {
            m_rowTabs = true;
            m_audio.play("navigation");
        }
        if (!step) step = zstep;
        if (step && m_crossSystem) {
            const int to = std::clamp(m_crossSysSel + step, 0, static_cast<int>(crossSystem().size()) - 1);
            if (to != m_crossSysSel) m_audio.play("navigation");
            m_crossSysSel = to;
        } else if (step && !games().empty()) {
            select(sel() + step);
            m_crossInfoScroll = 0;
        }
        (void)down;
        if (!m_crossSystem) // (its details under it: first in the queue, once each time it's chosen)
            if (const Game* g = current(); g && g->id != m_rowInfoAsked) {
                m_rowInfoAsked = g->id;
                if (!g->homebrew && g->action.empty()) wantInfo(g->id);
            }
    } else {
    int across = leftDown ? -1 : rightDown ? 1 : 0;
    if (across) m_crossRepeat = 0.35f;
    else if (left || right) {
        if ((m_crossRepeat -= dt) <= 0.f) {
            across = left ? -1 : 1;
            m_crossRepeat = 0.18f;
        }
    }
    if (in.isDown(B::ZL)) across = -1;
    if (in.isDown(B::ZR)) across = 1;
    if (across) crossCatTo(crossCat() + across);

    int vert = upDown ? -1 : downDown ? 1 : 0;
    if (vert) m_crossVRepeat = 0.32f;
    else if (up || down) {
        if ((m_crossVRepeat -= dt) <= 0.f) {
            vert = up ? -1 : 1;
            m_crossVRepeat = 0.07f;
        }
    }
    if (in.isDown(B::L)) vert = -5;
    if (in.isDown(B::R)) vert = 5;
    if (m_crossSystem) {
        const int n = static_cast<int>(crossSystem().size());
        if (vert < 0 && m_crossSysSel == 0 && upDown) {
            m_zone = Zone::Top; // (to the bar)
            m_audio.play("navigation");
        } else if (vert) {
            const int to = std::clamp(m_crossSysSel + vert, 0, n - 1);
            if (to != m_crossSysSel) m_audio.play("navigation");
            m_crossSysSel = to;
        }
    } else if (vert < 0 && sel() <= 0 && upDown) {
        m_zone = Zone::Top;
        m_audio.play("navigation");
    } else if (vert && !games().empty()) {
        select(sel() + vert);
    }
    } // (the cross)

    if (in.isDown(B::A)) {
        if (m_crossSystem) {
            auto items = crossSystem();
            if (m_crossSysSel >= 0 && m_crossSysSel < static_cast<int>(items.size())) {
                m_audio.play("activation");
                auto run = items[(size_t)m_crossSysSel].run;
                run();
            }
        } else if (!games().empty()) {
            press(1, sel());
            play();
        }
        return true;
    }
    if (in.isDown(B::Plus) && !m_crossSystem && !games().empty()) {
        if (m_settings.crossPlusDetails) openCrossInfo();
        else openOptions();
    }
    if (in.isDown(B::X)) askClose();
    if (in.isDown(B::Minus)) openQuick();
    if (in.isDown(B::RStick)) searchGames();
    // Y: a tap, the next look; held half a second, the game is picked up to
    // move, in the cards (the list has no room to show it).
    if (in.isDown(B::Y)) {
        m_yAt = m_time;
        m_yArmed = true;
    }
    if (m_yArmed && in.isHeld(B::Y) && m_time - m_yAt >= 0.5f) {
        m_yArmed = false;
        if (!m_crossSystem && !games().empty()) {
            setCrossView(false);
            startMove();
        }
    }
    if (m_yArmed && in.isUp(B::Y)) {
        m_yArmed = false;
        cycleView();
    }
    return true;
}

namespace {
constexpr float kCrossCatY = 158.f;    // the categories' icons
constexpr float kCrossCatStep = 200.f;
constexpr float kCrossSelY = 400.f;    // the chosen row's middle

// A row's place and size at d rows from the chosen (fractions while it eases).
void crossRow(float d, float& y, float& size, float& alpha) {
    if (d <= 0.f) {
        y = kCrossSelY + d * 122.f; // one row shows above the chosen, under the categories
        size = 128.f + std::max(-1.f, d) * 64.f;
        alpha = std::clamp(1.f + d * 0.6f, 0.f, 1.f) * (d < -1.f ? std::clamp(2.f + d, 0.f, 1.f) : 1.f);
    } else {
        y = d <= 1.f ? kCrossSelY + d * 124.f : kCrossSelY + 124.f + (d - 1.f) * 94.f;
        size = 128.f - std::min(1.f, d) * 56.f;
        alpha = std::clamp(1.f - std::max(0.f, d - 1.f) * 0.18f, 0.f, 1.f);
    }
}
} // namespace

void CardsActivity::drawCross(nxui::Renderer& r) {
    if (m_settings.crossStyle == 1) drawCrossRow(r);
    else drawCrossList(r);
}

void CardsActivity::drawCrossList(nxui::Renderer& r) {
    const float kCrossX = crossX();
    const float scale = crossScale();
    const float dt = std::clamp(m_time - m_crossDrawnAt, 0.f, 0.1f);
    m_crossDrawnAt = m_time;
    const float k = m_settings.motion ? std::min(1.f, dt * 13.f) : 1.f;
    const int cat = crossCat();
    m_crossCat += (static_cast<float>(cat) - m_crossCat) * k;
    m_crossRow += (static_cast<float>(std::max(0, sel())) - m_crossRow) * k;
    m_crossSysRow += (static_cast<float>(m_crossSysSel) - m_crossSysRow) * k;
    m_crossListIn = std::min(1.f, m_crossListIn + dt * 5.f);
    const float intro = easeOut(m_intro * 2.2f);
    const float listA = intro * easeOut(m_crossListIn);
    const float listDx = (1.f - easeOut(m_crossListIn)) * 40.f;

    // Behind: the game's art (Settings > Cross view > Background), dimmed or dark if he likes.
    if (m_settings.crossBg > 0)
        r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.02f, 0.03f, 0.05f, (m_settings.crossBg == 1 ? 0.45f : 0.88f) * intro));
    // A shade on the left, where the list is read.
    // (One smooth gradient: 20 strips of falling shade showed as lines.)
    r.drawGradientRectH({0.f, 0.f, 960.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, 0.36f * intro), nxui::Color(0.f, 0.f, 0.f, 0.f));

    // The categories.
    const auto pages = crossPages();
    const int cats = static_cast<int>(pages.size()) + (m_settings.crossSystemCat ? 1 : 0);
    auto catGlyph = [&](int i) -> const char* {
        if (i >= static_cast<int>(pages.size())) return "gear";
        switch (pages[(size_t)i]) {
            case kGames: return "pad";
            case kHomebrew: return "tag";
            case kNintendo: return "home";
            case kMedia: return "music";
            default: return "copy";
        }
    };
    for (int i = 0; i < cats; ++i) {
        const float d = static_cast<float>(i) - m_crossCat;
        const float x = kCrossX + d * kCrossCatStep;
        if (x < -100.f || x > 1380.f) continue;
        const float near = std::clamp(1.f - std::abs(d), 0.f, 1.f);
        const float a = intro * (d < 0.f ? std::clamp(1.f + d * 0.7f, 0.f, 1.f) * 0.7f : 0.55f + 0.45f * near);
        if (a <= 0.01f) continue;
        const float size = 52.f + 16.f * near;
        if (near > 0.01f)
            r.drawCircle({x, kCrossCatY}, size * 0.62f, accent(0.16f * near * a), 32);
        const std::string catKey = i >= static_cast<int>(pages.size()) ? std::string("system") : "page-" + std::to_string(pages[(size_t)i]);
        if (const nxui::Texture* mine = customIcon(catKey)) // his own picture (Settings > Cross view > Category icons)
            r.drawTextureRounded(mine, {x - size * 0.5f, kCrossCatY - size * 0.5f, size, size}, size * 0.2f, kWhite.withAlpha(a));
        else
            icon(r, catGlyph(i), x, kCrossCatY, size * 0.6f, kWhite.withAlpha(a));
        if (!m_settings.crossNames) continue;
        const std::string name = i >= static_cast<int>(pages.size()) ? tr("System") : pageName(pages[(size_t)i]);
        const float w = measured(m_fLabel, name).x * (0.82f + 0.18f * near);
        r.drawText(name, {x - w * 0.5f, kCrossCatY + 44.f}, &m_fLabel, kWhite.withAlpha(a * (0.6f + 0.4f * near)),
                   0.82f + 0.18f * near);
    }

    const float textX = kCrossX + 84.f + listDx;
    if (m_crossSystem) {
        const auto items = crossSystem();
        for (size_t i = 0; i < items.size(); ++i) {
            float y, size, a;
            crossRow(static_cast<float>(i) - m_crossSysRow, y, size, a);
            size *= scale;
            a *= listA;
            if (a <= 0.01f || y < 230.f || y > 760.f) continue;
            const bool chosen = static_cast<int>(i) == m_crossSysSel;
            const float s = size * 0.55f;
            r.drawCircle({kCrossX + listDx, y}, s * 0.75f, chosen ? accent(0.3f * a) : nxui::Color(1.f, 1.f, 1.f, 0.07f * a), 32);
            icon(r, items[i].glyph.c_str(), kCrossX + listDx, y, s * 0.6f, kWhite.withAlpha(a));
            textMid(r, chosen ? m_fTitle : m_fLabel, items[i].label, textX, y - (items[i].value ? 12.f : 0.f), kWhite.withAlpha(a));
            if (items[i].value) {
                const std::string v = items[i].value();
                if (!v.empty()) textMid(r, m_fBody, v, textX, y + 18.f, kMuted.withAlpha(a));
            }
        }
        return;
    }

    const auto& list = games();
    if (list.empty()) {
        textMid(r, m_fLabel, "Nothing on this page yet.", textX - 84.f, kCrossSelY, kMuted.withAlpha(listA));
        return;
    }
    const int first = std::max(0, static_cast<int>(std::floor(m_crossRow)) - 2);
    const int last = std::min(static_cast<int>(list.size()) - 1, static_cast<int>(std::ceil(m_crossRow)) + 6);
    for (int i = first; i <= last; ++i) {
        const Game& g = list[(size_t)i];
        float y, size, a;
        crossRow(static_cast<float>(i) - m_crossRow, y, size, a);
        size *= scale;
        a *= listA * (1.f - 0.55f * m_crossInfoIn * (i == sel() ? 0.f : 1.f)); // (the others step back for the panel)
        if (a <= 0.01f || y < 230.f || y > 780.f) continue;
        const bool chosen = i == sel();
        const nxui::Rect box{kCrossX + listDx - size * 0.5f, y - size * 0.5f, size, size};
        const auto it = m_art.find(g.id);
        const nxui::Texture* tex = nullptr;
        if (it != m_art.end()) {
            // (Only its icon: the title picture stood in until it came -- another picture, then the right one.)
            if (it->second.stock && it->second.stock->valid()) tex = it->second.stock.get();
        }
        if (chosen) // a soft glow behind the chosen one
        {
            r.drawRoundedRect({box.x - 6.f, box.y - 6.f, box.width + 12.f, box.height + 12.f}, accent(0.14f * a), 18.f);
            r.drawRoundedRectOutline({box.x - 6.f, box.y - 6.f, box.width + 12.f, box.height + 12.f}, accent(0.8f * a), 18.f, 2.5f);
        }
        if (tex) {
            r.drawTextureRounded(tex, box, 12.f * size / 128.f, kWhite.withAlpha(a));
        } else {
            frost(r, box, 12.f, glassTint(a));
            icon(r, g.homebrew ? "tag" : "pad", box.x + size * 0.5f, y, size * 0.4f, kWhite.withAlpha(a * 0.8f));
        }
        if (isFavourite(g.id))
            icon(r, "star", box.x + size - 10.f, box.y + 10.f, 18.f * size / 128.f + 4.f, nxui::Color(1.f, 0.8f, 0.2f, a));
        const float tx = kCrossX + listDx + size * 0.5f + 26.f;
        if (!chosen) {
            textMid(r, m_fLabel, fit(m_fLabel, g.name, 1240.f - tx), tx, y, kWhite.withAlpha(a * 0.85f));
            continue;
        }
        // The chosen one: its name, then what's known about it.
        textMid(r, m_fTitle, fit(m_fTitle, g.name, 1240.f - tx), tx, y - 18.f, kWhite.withAlpha(a));
        std::string about;
        const int info = m_settings.crossInfo;
        if (info != 3 && (g.playSeconds || g.lastPlayed)) {
            if (info == 0) about = trf("{time} played", {playTime(g.playSeconds)}) + "  ·  " + lastPlayed(g.lastPlayed);
            else if (info == 1) about = trf("{time} played", {playTime(g.playSeconds)});
            else about = lastPlayed(g.lastPlayed);
        } else if (info != 3 && !g.author.empty()) {
            about = g.author;
        }
        const auto note = m_settings.notes.find(idText(g.id));
        if (note != m_settings.notes.end() && !note->second.empty()) // his note, under it all
            textMid(r, m_fBadge, fit(m_fBadge, note->second, 1240.f - tx), tx, y + 46.f, accent(0.9f * a));
        float ax = tx;
        const int online = m_settings.players ? onlineOf(g) : 0;
        if (online > 0) {
            r.drawCircle({ax + 7.f, y + 20.f}, 6.f, kGreen.withAlpha(a), 20);
            const std::string n = trf("{n} online", {std::to_string(online)});
            textMid(r, m_fBody, n, ax + 20.f, y + 20.f, kWhite.withAlpha(a));
            ax += 20.f + measured(m_fBody, n).x + 22.f;
        }
        if (isRunning(g.id)) {
            icon(r, "play", ax + 7.f, y + 20.f, 14.f, kGreen.withAlpha(a));
            textMid(r, m_fBody, "Open now", ax + 20.f, y + 20.f, kGreen.withAlpha(a));
            ax += 20.f + measured(m_fBody, tr("Open now")).x + 22.f;
        }
        if (!about.empty()) textMid(r, m_fBody, fit(m_fBody, about, 1240.f - ax), ax, y + 20.f, kMuted.withAlpha(a));
    }
}

// A tap: a category goes to it; a row is chosen, and tapped again it starts.
bool CardsActivity::crossTouch(float x, float y) {
    if (m_settings.crossStyle == 1) return crossRowTouch(x, y);
    const float kCrossX = crossX();
    auto& in = app().input();
    if (!in.touchUp()) return in.isTouching();
    if (std::abs(in.touchStartX() - x) > 30.f || std::abs(in.touchStartY() - y) > 30.f) { // a swipe
        const float dx = x - in.touchStartX(), dy = y - in.touchStartY();
        if (std::abs(dx) > std::abs(dy)) crossCatTo(crossCat() + (dx < 0.f ? 1 : -1));
        else if (m_crossSystem) m_crossSysSel = std::clamp(m_crossSysSel + (dy < 0.f ? 3 : -3), 0, static_cast<int>(crossSystem().size()) - 1);
        else if (!games().empty()) select(sel() + (dy < 0.f ? 3 : -3));
        return true;
    }
    if (y < kCrossCatY + 70.f) {
        const int cat = crossCat() + static_cast<int>(std::lround((x - kCrossX) / kCrossCatStep));
        crossCatTo(cat);
        return true;
    }
    // Which row: the nearest middle.
    const int n = m_crossSystem ? static_cast<int>(crossSystem().size()) : static_cast<int>(games().size());
    const int at = m_crossSystem ? m_crossSysSel : sel();
    int best = -1;
    float bestD = 1e9f;
    for (int i = std::max(0, at - 2); i < std::min(n, at + 7); ++i) {
        float ry, size, a;
        crossRow(static_cast<float>(i - at), ry, size, a);
        if (a > 0.05f && std::abs(ry - y) < bestD) {
            bestD = std::abs(ry - y);
            best = i;
        }
    }
    if (best < 0 || bestD > 70.f) return true;
    if (best == at) {
        if (m_crossSystem) {
            auto items = crossSystem();
            m_audio.play("activation");
            auto run = items[(size_t)best].run;
            run();
        } else {
            press(1, sel());
            play();
        }
    } else if (m_crossSystem) {
        m_crossSysSel = best;
        m_audio.play("navigation");
    } else {
        select(best);
    }
    return true;
}

// Y / Settings > Look > Grid view: the card row or SwitchU's Wii U grid.
void CardsActivity::toggleGrid() {
    m_settings.gridView = !m_settings.gridView;
    m_settings.save();
    m_gridShown = m_gridFrom = std::max(0, sel()) / m_gridPer;
    m_gridSlideT = 1.f;
    m_gridBumpT = -1.f;
    m_gridBump = m_gridDrag = 0.f;
    m_dragging = false;
    m_gridFocus = m_gridUnfocus = -1; // the chosen tile grows in
    m_curInit = false;                // the cursor appears on it
    m_pillShown.clear();
    if (m_zone == Zone::Bottom && gridOn()) m_zone = Zone::Cards;
    m_audio.play(gridOn() ? "toggle_on" : "toggle_off");
    wantArt();
}

// A page's horizontal offset: IconGrid's slide (the new page comes in over
// 0.34 s, inOutCubic, the old one leaving ahead of it), its edge bump, a finger.
float CardsActivity::gridPageDx(int page) const {
    if (m_gridSlideT < 1.f) {
        const float in = (1.f - suInOutCubic(m_gridSlideT)) * kGridStride * static_cast<float>(m_gridDir);
        if (page == m_gridShown) return in;
        if (page == m_gridFrom) return in - kGridStride * static_cast<float>(m_gridDir);
        return in + static_cast<float>(page - m_gridShown) * kGridStride;
    }
    return static_cast<float>(page - m_gridShown) * kGridStride + m_gridBump + m_gridDrag + m_gridSettle;
}

nxui::Rect CardsActivity::gridTileRect(int index) const {
    const int page = index / m_gridPer, local = index % m_gridPer;
    const int col = local % m_gridCols, row = local / m_gridCols;
    return {m_gridOriginX + static_cast<float>(col) * (m_gridCellW + m_gridPadX) + gridPageDx(page),
            m_gridOriginY + static_cast<float>(row) * (m_gridCellH + m_gridPadY), m_gridCellW, m_gridCellH};
}

// GlossyIcon::onFocusGained / Lost: 1.075 over 0.18 s (outBack), back over 0.20 s (outCubic).
float CardsActivity::gridFocusScale(int index) const {
    if (index == m_gridFocus) return 1.f + 0.075f * suOutBack(m_gridFocusT / 0.18f);
    if (index == m_gridUnfocus) return 1.075f - 0.075f * suOutCubic(m_gridUnfocusT / 0.20f);
    return 1.f;
}

float CardsActivity::gridFocusGlow(int index) const {
    if (index == m_gridFocus) return suOutCubic(m_gridFocusT / 0.16f);
    if (index == m_gridUnfocus) return 1.f - suOutCubic(m_gridUnfocusT / 0.16f);
    return 0.f;
}

void CardsActivity::gridSlideTo(int page) {
    if (page == m_gridShown) return;
    m_gridFrom = m_gridShown;
    m_gridDir = page > m_gridShown ? 1 : -1;
    m_gridShown = page;
    m_gridSlideT = 0.f;
    m_gridBumpT = -1.f;
    m_gridBump = 0.f;
    (m_gridDir < 0 ? m_arrowKickL : m_arrowKickR) = 1.f;
}

// L / R (fromEdge false) keep the cell, as IconGrid::startPageTransition;
// the row's ends (fromEdge true) carry on along the row from the other side,
// as WiiUMenuApp::flipPageFromEdge. The first / last page: the edge bump.
float CardsActivity::touchSpeed() const {
    if (m_touchTrail.size() < 2) return 0.f;
    const auto& a = m_touchTrail.front();
    const auto& b = m_touchTrail.back();
    const float dt = b.first - a.first;
    return dt > 0.008f ? (b.second - a.second) / dt : 0.f;
}

// A finger let go of the grid's pages offset px from the shown one's place,
// moving at speed px/s. A flick turns the page however short it was (a very
// hard one up to three); a slow drag past a third of a tile, one; else it goes
// back. Either way the pages carry on from where they are, at that speed.
void CardsActivity::gridTouchRelease(float offset, float speed) {
    auto& page = games();
    const int n = static_cast<int>(page.size());
    int count = 0;
    // (A normal swipe is one page: two or three only for a clearly hard flick,
    // as 1600 px/s a page turned plain swipes into two, 2026-11-11.)
    if (std::abs(speed) > 500.f && (speed < 0.f) == (offset < 0.f))
        count = 1 + (std::abs(speed) > 3500.f ? 1 : 0) + (std::abs(speed) > 5200.f ? 1 : 0);
    else if (std::abs(offset) > m_gridCellW / 3.f)
        count = 1;
    if (offset > 0.f) count = -count;
    int target = m_gridShown;
    if (n > 0 && count != 0) {
        const int pages = (n + m_gridPer - 1) / m_gridPer;
        target = std::clamp(m_gridShown + count, 0, pages - 1);
    }
    if (target != m_gridShown) {
        const int s = std::clamp(sel(), 0, n - 1);
        const int old = m_gridShown;
        m_gridShown = m_gridFrom = target;
        m_gridSlideT = 1.f;
        m_zone = Zone::Cards;
        select(std::min(n - 1, target * m_gridPer + s % m_gridPer));
        m_audio.play("tab_transition");
        offset += static_cast<float>(target - old) * kGridStride; // (the new page, where it is now)
    }
    m_gridSettle = offset;
    m_gridSettleV = std::clamp(speed, -6000.f, 6000.f);
}

// A flick on the grid: count pages on (or back), the same cell on the page it
// lands on (the nearest tile on a short last page); the edge bump past the ends.
void CardsActivity::gridPages(int count) {
    auto& page = games();
    if (page.empty() || count == 0 || m_gridSlideT < 1.f) return;
    const int n = static_cast<int>(page.size());
    const int pages = (n + m_gridPer - 1) / m_gridPer;
    const int s = std::clamp(sel(), 0, n - 1);
    const int target = std::clamp(s / m_gridPer + count, 0, pages - 1);
    if (target == s / m_gridPer) {
        gridPage(count > 0 ? 1 : -1, false); // (the edge's bump)
        return;
    }
    const int to = std::min(n - 1, target * m_gridPer + s % m_gridPer);
    m_zone = Zone::Cards;
    gridSlideTo(target);
    select(to);
    m_audio.play("tab_transition");
}

void CardsActivity::gridPage(int dir, bool fromEdge) {
    auto& page = games();
    if (page.empty() || m_gridSlideT < 1.f) return;
    const int n = static_cast<int>(page.size());
    const int pages = (n + m_gridPer - 1) / m_gridPer;
    const int s = std::clamp(sel(), 0, n - 1);
    const int target = s / m_gridPer + dir;
    if (target < 0 || target >= pages) {
        if (m_gridBumpT < 0.f) {
            m_gridBumpDir = dir;
            m_gridBumpT = 0.f;
        }
        return;
    }
    const int local = s % m_gridPer;
    const int row = local / m_gridCols;
    const int col = fromEdge ? (dir > 0 ? 0 : m_gridCols - 1) : local % m_gridCols;
    int to = target * m_gridPer + row * m_gridCols + col;
    if (to >= n) to = n - 1; // a short last page: the nearest tile on it
    m_zone = Zone::Cards;
    gridSlideTo(target);
    select(to);
    m_audio.play("tab_transition");
}

// One step on the grid. Left / right along the row (its ends turn the page);
// up / down a row within the page; up from the top row leaves the grid.
bool CardsActivity::gridMove(int dx, int dy) {
    auto& page = games();
    if (page.empty()) return dy >= 0;
    const int n = static_cast<int>(page.size());
    const int s = std::clamp(sel(), 0, n - 1);
    const int local = s % m_gridPer, col = local % m_gridCols, row = local / m_gridCols;
    if (dx) {
        if ((dx < 0 && col == 0) || (dx > 0 && (col == m_gridCols - 1 || s + 1 >= n))) {
            gridPage(dx, true);
            return true;
        }
        select(s + dx);
        return true;
    }
    if (dy < 0) {
        if (row == 0) return false; // the top bar
        select(s - m_gridCols);
        return true;
    }
    if (row + 1 < m_gridRows && s + m_gridCols < std::min(n, (s / m_gridPer + 1) * m_gridPer))
        select(s + m_gridCols);
    return true;
}

void CardsActivity::updateGrid(float dt) {
    const bool motion = m_settings.motion;
    const float layout = gridOn() ? 1.f : 0.f; // (evenly over 0.40 s; eased where it's drawn, as SwitchU's)
    m_gridIn = motion ? (m_gridIn < layout ? std::min(layout, m_gridIn + dt / 0.40f) : std::max(layout, m_gridIn - dt / 0.40f))
                      : layout;
    if (!gridOn()) return;

    m_gridPulse += dt * 2.8f;
    m_curWave += dt;
    m_curTeleport = std::max(0.f, m_curTeleport - dt / 0.18f);
    m_gridFocusT += dt;
    m_gridUnfocusT += dt;
    m_arrowKickL = std::max(0.f, m_arrowKickL - dt / kGridArrowKick);
    m_arrowKickR = std::max(0.f, m_arrowKickR - dt / kGridArrowKick);
    if (m_gridSlideT < 1.f) m_gridSlideT = motion ? std::min(1.f, m_gridSlideT + dt / kGridSlideSec) : 1.f;
    if (!m_dragging && (m_gridSettle != 0.f || m_gridSettleV != 0.f)) {
        // Critically damped (no wobble), in small steps so a slow frame can't overshoot.
        constexpr float kW = 15.f;
        for (float left = dt; left > 0.f && motion; left -= 1.f / 240.f) {
            const float h = std::min(left, 1.f / 240.f);
            m_gridSettleV += (-kW * kW * m_gridSettle - 2.f * kW * m_gridSettleV) * h;
            m_gridSettle += m_gridSettleV * h;
        }
        if (!motion || (std::abs(m_gridSettle) < 0.5f && std::abs(m_gridSettleV) < 8.f)) m_gridSettle = m_gridSettleV = 0.f;
    }
    if (m_gridBumpT >= 0.f) { // IconGrid::bumpEdge: out 26 px in 0.10 s, back with outElastic in 0.34 s
        m_gridBumpT += dt;
        const float out = -static_cast<float>(m_gridBumpDir) * kGridBumpPx;
        if (m_gridBumpT < 0.10f) m_gridBump = out * suOutCubic(m_gridBumpT / 0.10f);
        else if (m_gridBumpT < 0.44f) m_gridBump = out * (1.f - suOutElastic((m_gridBumpT - 0.10f) / 0.34f));
        else { m_gridBump = 0.f; m_gridBumpT = -1.f; }
    }

    auto& page = games();
    const int n = static_cast<int>(page.size());
    if (n == 0) return;
    const int s = std::clamp(sel(), 0, n - 1);
    // The selection moved some other way (touch, Move, a sort): its page.
    if (s / m_gridPer != m_gridShown && m_gridSlideT >= 1.f && !m_dragging) {
        if (m_curInit) gridSlideTo(s / m_gridPer);
        else m_gridShown = m_gridFrom = s / m_gridPer;
    }
    // Focus: the grid has it while the cursor is in it (the bar takes it).
    const int focused = m_zone == Zone::Cards ? s : -1;
    if (focused != m_gridFocus) {
        m_gridUnfocus = m_gridFocus;
        m_gridUnfocusT = 0.f;
        m_gridFocus = focused;
        m_gridFocusT = 0.f;
    }

    // The cursor (SelectionCursor): the chosen tile at its focused size, 4 px
    // out; it glides there (0.2 s, longer for far moves, outCubic) and rides
    // along while the page slides.
    const nxui::Rect target = suGrow(scaled(gridTileRect(s), 1.075f), 4.f);
    if (!m_curInit || !motion) {
        m_curRect = m_curFrom = m_curTo = target;
        m_curT = 1.f;
        if (!m_curInit) m_curTeleport = 1.f;
        m_curInit = true;
    } else if (m_gridSlideT < 1.f || m_dragging || m_gridBumpT >= 0.f || m_gridSettle != 0.f) {
        m_curRect = m_curFrom = m_curTo = target;
        m_curT = 1.f;
    } else {
        if (std::abs(target.x - m_curTo.x) > 0.5f || std::abs(target.y - m_curTo.y) > 0.5f) {
            m_curFrom = m_curRect;
            m_curTo = target;
            m_curT = 0.f;
            // SelectionCursor::computeAdaptiveDuration (same size and corners: distance only).
            const float dxc = (target.x + target.width * 0.5f) - (m_curRect.x + m_curRect.width * 0.5f);
            const float dyc = (target.y + target.height * 0.5f) - (m_curRect.y + m_curRect.height * 0.5f);
            const float dist = std::clamp(std::sqrt(dxc * dxc + dyc * dyc) / 320.f, 0.f, 2.4f);
            m_curDur = std::clamp(0.2f * (1.f + dist * 0.5f), 0.2f * 0.95f, 0.2f * 2.8f);
        }
        m_curT = std::min(1.f, m_curT + dt / m_curDur);
        m_curRect = suLerp(m_curFrom, m_curTo, suOutCubic(m_curT));
    }

    // The title pill (TitlePillWidget::setText): it resizes to the new name
    // over 0.22 s (outCubic) and the text rises in (0.32 -> 1 over 0.18 s).
    m_pillT = std::min(1.f, m_pillT + dt / 0.22f);
    m_pillReveal = std::min(1.f, m_pillReveal + dt / 0.18f * 0.68f);
    const std::string name = m_moving ? tr("Move: ") + page[(size_t)s].name : page[(size_t)s].name;
    if (name != m_pillText || m_pillShown.empty()) {
        const float curX = m_pillXFrom + (m_pillXTo - m_pillXFrom) * suOutCubic(m_pillT);
        const float curW = m_pillWFrom + (m_pillWTo - m_pillWFrom) * suOutCubic(m_pillT);
        m_pillText = name;
        std::string shown = name;
        if (m_fGridPill.valid()) { // ellipsized to 736 (screen width - 420 at most)
            while (shown.size() > 1 && m_fGridPill.measure(shown + "...").x > 736.f && m_fGridPill.measure(shown).x > 736.f) {
                size_t cut = shown.size() - 1;
                while (cut > 0 && (static_cast<unsigned char>(shown[cut]) & 0xC0u) == 0x80u) --cut;
                shown.erase(cut);
            }
            if (shown != name) shown += "...";
        }
        const float w = (m_fGridPill.valid() ? m_fGridPill.measure(shown).x : measured(m_fLabel, shown).x) + 44.f;
        const bool first = m_pillShown.empty();
        m_pillShown = shown;
        m_pillXTo = (1280.f - w) * 0.5f;
        m_pillWTo = w;
        if (first) {
            m_pillXFrom = m_pillXTo;
            m_pillWFrom = w;
            m_pillT = 1.f;
            m_pillReveal = 1.f;
        } else {
            m_pillXFrom = curX;
            m_pillWFrom = curW;
            m_pillT = 0.f;
            m_pillReveal = 0.32f;
        }
    }

    // The page dots: the new page's dot pops (0.30 s).
    const int shown = s / m_gridPer;
    if (shown != m_dotsPage) {
        if (m_dotsPage >= 0) m_dotsPop = 0.f;
        m_dotsPage = shown;
    }
    m_dotsPop = std::min(0.30f, m_dotsPop + dt);
    // The page arrows fade in where there's a page to go to.
    const int pages = (n + m_gridPer - 1) / m_gridPer;
    auto fade = [dt](float& a, bool on) { a = std::clamp(a + (on ? dt : -dt) / kGridArrowFade, 0.f, 1.f); };
    fade(m_arrowShowL, shown > 0);
    fade(m_arrowShowR, shown < pages - 1);
}

void CardsActivity::drawGrid(nxui::Renderer& r) {
    auto& page = games();
    const float gridIn = suInOutCubic(m_gridIn); // (the row fades by the same curve: drawCards)
    if (page.empty()) {
        textMid(r, m_fLabel, m_page == kHomebrew ? "No homebrew in sdmc:/switch"
                             : m_page == kMedia  ? "No media apps yet"
                             : m_page >= kPageCount ? "This page is empty. Use + on a game or app to add it."
                                                 : "No games installed", 480.f, 340.f,
                kWhite.withAlpha(gridIn));
        return;
    }
    if (!m_gridAssetsTried) { // SwitchU's own: the system font for the pill, its button glyphs, its arrows
        m_gridAssetsTried = true;
        auto& gpu = app().gpu();
        auto& ren = app().renderer();
        PlFontData font{};
        if (R_SUCCEEDED(plGetSharedFontByType(&font, PlSharedFontType_Standard)))
            m_fGridPill.loadFromMemory(gpu, ren, font.address, font.size, 24);
        m_fGridGlyph.load(gpu, ren, "sdmc:/switch/CardsNX/fonts/switch_icons.ttf", 24);
        for (int side = 0; side < 2; ++side) {
            auto tex = std::make_unique<nxui::Texture>();
            const std::string file = std::string("sdmc:/switch/CardsNX/icons/") + (side ? "page_arrow_right.png" : "page_arrow_left.png");
            if (tex->loadFromFile(gpu, ren, file)) (side ? m_gridArrowR : m_gridArrowL) = std::move(tex);
        }
    }
    const int n = static_cast<int>(page.size());
    const int s = std::clamp(sel(), 0, n - 1);
    const float making = othersAlpha();
    const bool shader = app().gpu().offscreenReady();

    // GlassPanel's liquid glass (the screen behind, refracted), else its frosted look.
    auto glass = [&](const nxui::Rect& rc, float radius, const nxui::Color& base, const nxui::Color& border,
                     const nxui::Color& highlight, float borderW, float op) {
        if (shader) {
            r.captureToOffscreen(true);
            m_glassTookCopy = true; // (the blurred copy is made again after the tiles: draw())
            r.drawLiquidGlass(0, rc, radius, base, op, 0.f);
        } else {
            nxui::Color body = base;
            body.a = std::max(body.a, 0.16f);
            r.drawFrostedInset(rc, body, border, highlight, radius, op);
        }
        if (highlight.a > 0.01f)
            r.drawRoundedRectOutline({rc.x + 1.f, rc.y + 1.f, rc.width - 2.f, rc.height - 2.f},
                                     highlight.withAlpha(highlight.a * 0.55f * op), std::max(0.f, radius - 1.f), 1.f);
        if (borderW > 0.f) r.drawRoundedRectOutline(rc, border.withAlpha(border.a * 0.80f * op), radius, borderW);
    };

    // The tiles (GlossyIcon), the page and its neighbours.
    const int pageLo = std::max(0, std::min(m_gridShown, m_gridFrom) - 1);
    const int pageHi = std::max(m_gridShown, m_gridFrom) + 1;
    // (A card being moved goes last: over the others, as SwitchU's ghost.)
    std::vector<int> order;
    for (int i = pageLo * m_gridPer; i < std::min(n, (pageHi + 1) * m_gridPer); ++i)
        if (!(m_moving && i == s)) order.push_back(i);
    if (m_moving) order.push_back(s);
    for (int i : order) {
        if (launchDrawsCard() && i == m_leaveIndex) continue; // drawn on top (drawLaunch)
        if (morphing() && i / m_gridPer != m_gridShown) continue; // (only the page it morphs into)
        nxui::Rect tile;
        float t = 0.f;
        if (!cardRect(i, tile, t)) continue;
        // GlossyIcon::startAppear at HOME's start: scale and fade in (outExpo), staggered.
        const int local = i % m_gridPer;
        const float delay = 0.1f + 0.03f * static_cast<float>(local % m_gridCols + local / m_gridCols);
        const float appear = m_intro >= 1.f ? 1.f : suOutExpo((m_intro - delay) / 0.4f);
        float a = making * gridIn * easeOut(m_pageIn) * std::min(1.f, appear * 1.33f);
        if (m_moving && i == s) a *= 0.80f + 0.08f * std::sin(m_moveTime * 8.f); // the ghost's pulse
        if (a <= 0.01f) continue;
        if (appear < 0.999f) tile = scaled(tile, appear);
        const float pressed = m_pressZone == 1 && m_pressIndex == i ? std::sin(clamp01(m_pressT) * 3.14159f) : 0.f;
        if (pressed > 0.f) tile = scaled(tile, 1.f - 0.05f * pressed);
        const Game& g = page[(size_t)i];
        const float sc = tile.height / m_gridCellH; // (Channels' tiles are wide: their height)

        if (channelsOn()) {
            // A channel: a wide glass tile filled with the game's picture (cropped to
            // its shape); the chosen one has its name along the bottom.
            const float rad = layout::kChannelRadius * sc;
            r.drawRoundedRect({tile.x + 1.f, tile.y + 6.f, tile.width, tile.height},
                              nxui::Color(0.02f, 0.04f, 0.06f, 0.22f * a), rad + 1.f);
            glass(tile, rad, kSuTile, kSuBorder, kSuHighlight, 1.f, a);
            const nxui::Rect face{tile.x + 5.f * sc, tile.y + 5.f * sc, tile.width - 10.f * sc, tile.height - 10.f * sc};
            auto it = m_art.find(g.id);
            const Art* art = it != m_art.end() ? &it->second : nullptr;
            // Settings > Channels > Tile picture. Background: the game's background picture at
            // a tile's size, asked for the whole page and kept (never swapped for another
            // picture as the cursor moves); the console's icon until it comes, or when the game
            // has no wide one. Icon: always the icon.
            const nxui::Texture* icon = art && art->stock && art->stock->valid() ? art->stock.get()
                                      : art && art->icon && art->icon->valid() ? art->icon.get() : nullptr;
            const nxui::Texture* pic = icon;
            const nxui::Texture* over = nullptr;
            float overIn = 1.f;
            if (m_settings.channelArt == 0 && art) {
                const bool here = art->tile && art->tile->valid();
                const bool wide = here && (art->tileKind == ArtKind::Banner || art->tileKind == ArtKind::Grid);
                if (wide) { // its picture, fading in once, over the empty glass
                    pic = nullptr;
                    over = art->tile.get();
                    overIn = easeOut((m_time - art->tileIn) / 0.35f);
                    if (overIn >= 1.f) {
                        pic = over;
                        over = nullptr;
                    }
                } else if (!here && art->tileAsked) {
                    pic = nullptr; // on its way: the empty glass, not the icon and then the picture
                }
            }
            if (pic) {
                const layout::Crop c = layout::wideCrop(static_cast<float>(pic->width()), static_cast<float>(pic->height()),
                                                        face.width / face.height);
                r.drawTextureSubRounded(pic, {c.x, c.y, c.w, c.h}, face, rad - 3.f, kWhite.withAlpha(a));
            } else if (over) {
                // (fading in below)
            } else if (m_settings.channelArt == 0 && art && art->tileAsked) {
                // (on its way)
            } else {
                const std::string name = fit(m_fBody, g.name, face.width - 24.f);
                textMid(r, m_fBody, name, face.x + (face.width - measured(m_fBody, name).x) * 0.5f, face.y + face.height * 0.5f,
                        kMuted.withAlpha(a));
            }
            const float focus = gridFocusGlow(i);
            if (over && overIn > 0.01f) drawCover(r, over, face, rad - 3.f, kWhite.withAlpha(a * overIn));
            // Its name, on a dark strip along the bottom: the chosen one's (Settings > Channels: every one's).
            const float named = std::max(focus, m_settings.channelNames ? 1.f : 0.f);
            if (named > 0.01f) {
                const float sh = 34.f * sc;
                const nxui::Rect strip{face.x, face.y + face.height - sh, face.width, sh};
                r.pushClipRect(strip);
                r.drawRoundedRect(face, nxui::Color(0.02f, 0.03f, 0.05f, 0.62f * a * named), rad - 3.f);
                r.popClipRect();
                const std::string name = fit(m_fBody, g.name, strip.width - 24.f, std::min(1.f, sc));
                textMid(r, m_fBody, name, strip.x + 12.f, strip.y + sh * 0.5f, kWhite.withAlpha(a * named), std::min(1.f, sc));
            }
        } else {
            r.drawRoundedRect({tile.x + 1.f, tile.y + 6.f, tile.width, tile.height},
                              nxui::Color(0.02f, 0.04f, 0.06f, 0.20f * a), kGridIconRadius + 1.f);
            glass(tile, kGridIconRadius, kSuTile, kSuBorder, kSuHighlight, 1.f, a);

            // The console's icon, 8 px in, its corners 3 px tighter; a spinner while it loads.
            auto it = m_art.find(g.id);
            const nxui::Texture* icon = it != m_art.end() && it->second.stock && it->second.stock->valid()
                                            ? it->second.stock.get() : nullptr;
            if (icon) {
                nxui::Rect tr{tile.x + 8.f * sc, tile.y + 8.f * sc, tile.width - 16.f * sc, tile.height - 16.f * sc};
                const float ta = static_cast<float>(icon->width()) / std::max(1.f, static_cast<float>(icon->height()));
                if (ta > 1.001f) { const float h = tr.width / ta; tr.y += (tr.height - h) * 0.5f; tr.height = h; }
                else if (ta < 0.999f) { const float w = tr.height * ta; tr.x += (tr.width - w) * 0.5f; tr.width = w; }
                r.drawTextureRounded(icon, tr, kGridIconRadius - 3.f, kWhite.withAlpha(a));
            } else {
                const nxui::Vec2 c{tile.x + tile.width * 0.5f, tile.y + tile.height * 0.5f};
                const float outer = std::clamp(tile.width * 0.105f, 8.f, 16.f), inner = outer * 0.48f;
                for (int k = 0; k < 10; ++k) {
                    const float ang = m_gridPulse * 2.8f + 6.28318531f / 10.f * static_cast<float>(k);
                    const float w = 1.f - static_cast<float>(k) / 10.f;
                    r.drawLine({c.x + std::cos(ang) * inner, c.y + std::sin(ang) * inner},
                               {c.x + std::cos(ang) * outer, c.y + std::sin(ang) * outer},
                               gridCursor((0.14f + 0.72f * w) * a), std::max(1.f, 2.4f - 0.9f * (static_cast<float>(k) / 10.f)));
                }
            }

        }
        // Focused: a soft cyan glow 5 px out.
        const float glow = gridFocusGlow(i);
        if (glow > 0.01f) {
            const float breathe = 0.5f + 0.5f * std::sin(m_gridPulse * 1.8f + 0.4f);
            r.drawRoundedRectOutline(suGrow(tile, 5.f * glow),
                                     m_settings.accent == 0 ? nxui::Color(0.65f, 0.90f, 1.f, (0.08f + 0.04f * breathe) * glow * a)
                                                            : accent((0.10f + 0.05f * breathe) * glow * a),
                                     kGridIconRadius + 5.f, 2.f);
        }
        // Open now (suspended): the breathing green ring and the play badge.
        if (isRunning(g.id)) {
            const float pulse = 0.5f + 0.5f * std::sin(m_gridPulse);
            const nxui::Color green(0.20f, 0.92f, 0.50f, 1.f);
            r.drawRoundedRectOutline(suGrow(tile, 5.f), green.withAlpha((0.28f + 0.42f * pulse) * a * 0.55f),
                                     kGridIconRadius + 5.f, 4.5f);
            r.drawRoundedRectOutline(suGrow(tile, 2.f), green.withAlpha((0.55f + 0.35f * pulse) * a),
                                     kGridIconRadius + 2.f, 3.2f);
            const float bs = 28.f * sc;
            const nxui::Vec2 bc{tile.x + tile.width - bs - 4.f * sc + bs * 0.5f, tile.y + tile.height - bs - 4.f * sc + bs * 0.5f};
            r.drawCircle(bc, bs * 0.58f, green.withAlpha((0.20f + 0.25f * pulse) * a), 20);
            r.drawCircle(bc, bs * 0.5f, nxui::Color(0.06f, 0.10f, 0.08f, 0.90f * a), 16);
            const float th = bs * 0.45f, tw = th * 0.85f;
            r.drawTriangle({bc.x - tw * 0.35f, bc.y - th * 0.5f}, {bc.x - tw * 0.35f, bc.y + th * 0.5f},
                           {bc.x + tw * 0.65f, bc.y}, green.withAlpha(0.98f * a));
        }
        if (m_settings.gridStars && isFavourite(g.id)) { // starred: top left
            const float bs = 26.f * sc;
            const nxui::Vec2 sc0{tile.x + 4.f * sc + bs * 0.5f, tile.y + 4.f * sc + bs * 0.5f};
            r.drawCircle(sc0, bs * 0.5f, nxui::Color(0.05f, 0.07f, 0.09f, 0.75f * a), 16);
            CardsActivity::icon(r, "star", sc0.x, sc0.y, bs * 0.62f, nxui::Color(1.f, 0.8f, 0.2f, a));
        }
    }

    // The cursor (SelectionCursor): two breathing rings, 2 and 5 px out, and a
    // short pulse when it appears.
    if (m_curInit && m_zone == Zone::Cards && !morphing() && !(launchDrawsCard() && s == m_leaveIndex)) {
        const float op = making * gridIn * easeOut(m_pageIn);
        const float arrival = m_curTeleport * (2.f - m_curTeleport);
        nxui::Rect rc = m_curRect;
        float cr = kGridCursorRadius;
        if (arrival > 0.01f) {
            rc = suGrow(rc, 4.f * arrival);
            cr += 4.f * arrival;
            r.drawRoundedRectOutline(suGrow(rc, 7.f * arrival), gridCursor(0.28f * arrival * op),
                                     cr + 7.f * arrival, 2.f);
        }
        const float wave = std::sin(m_curWave * 3.5f) * 0.5f + 0.5f;
        r.drawRoundedRectOutline(suGrow(rc, 5.f), gridCursor((0.28f + 0.22f * wave) * op * 0.55f),
                                 cr + 5.f, kGridCursorBorder + 1.5f);
        r.drawRoundedRectOutline(suGrow(rc, 2.f), gridCursor((0.72f + 0.20f * wave) * op), cr + 2.f,
                                 kGridCursorBorder);
    }

    const float uiA = gridIn * easeOut((m_intro - 0.3f) * 2.f) * othersAlpha();
    if (uiA <= 0.01f) return;
    const int pages = (n + m_gridPer - 1) / m_gridPer;

    // The page arrows (L / R here), kicked outward when a page turns.
    auto arrow = [&](bool left, float show, float kick) {
        const nxui::Texture* tex = left ? m_gridArrowL.get() : m_gridArrowR.get();
        if (show <= 0.002f || !tex || !tex->valid()) return;
        const float e = show * show * (3.f - 2.f * show), bump = kick * kick;
        const float outward = (left ? -1.f : 1.f) * ((1.f - e) * 16.f + bump * 9.f);
        const float scale = (0.86f + 0.14f * e) * (1.f + 0.18f * bump);
        const float cx = (left ? kGridArrowInset : 1280.f - kGridArrowInset) + outward;
        const float cy = 90.f + 540.f * 0.5f;
        const float w = kGridArrowW * scale, h = kGridArrowH * scale;
        r.drawTexture(tex, {cx - w * 0.5f, cy - h * 0.5f, w, h}, nxui::Color(1.f, 1.f, 1.f, e * uiA));
        if (m_fGridGlyph.valid()) {
            const std::string glyph = suGlyph(left ? 0xE0E4 : 0xE0E5);
            const nxui::Vec2 gs = m_fGridGlyph.measure(glyph);
            r.drawText(glyph, {cx - gs.x * 0.70f * 0.5f, cy + h * 0.5f + 6.f}, &m_fGridGlyph,
                       kWhite.withAlpha(0.9f * e * uiA), 0.70f);
        }
    };
    arrow(true, m_arrowShowL, m_arrowKickL);
    arrow(false, m_arrowShowR, m_arrowKickR);

    // The title pill: SwitchU's panel glass (alpha 0.90, its border and shine
    // stronger), 9 / 22 padding, the system font. (Settings > Grid view > Game name.)
    if (m_settings.gridPill) {
        nxui::Font& font = m_fGridPill.valid() ? m_fGridPill : m_fLabel;
        const float textH = font.measure(m_pillShown.empty() ? std::string("Ag") : m_pillShown).y;
        const float h = textH + 18.f;
        const float x = m_pillXFrom + (m_pillXTo - m_pillXFrom) * suOutCubic(m_pillT);
        const float w = m_pillWFrom + (m_pillWTo - m_pillWFrom) * suOutCubic(m_pillT);
        if (w > 0.5f && !m_pillShown.empty()) {
            const nxui::Rect pill{x, kGridPillY, w, h};
            glass(pill, h * 0.5f, kSuPanel.withAlpha(0.90f), kSuBorder.withAlpha(0.84f), kSuHighlight.withAlpha(0.42f),
                  0.f, 0.98f * uiA);
            const nxui::Rect content{pill.x + 22.f, pill.y + 9.f, std::max(0.f, pill.width - 44.f), textH};
            const float reveal = std::clamp(m_pillReveal, 0.f, 1.f);
            const nxui::Vec2 ts = font.measure(m_pillShown);
            r.pushClipRect(content);
            r.drawText(m_pillShown, {content.x + (content.width - ts.x) * 0.5f, content.y + (1.f - reveal) * 3.f}, &font,
                       kWhite.withAlpha(uiA * reveal), 1.f);
            r.popClipRect();
        }
    }

    // The page dots (PageIndicator): a glass pill, 4 px dots 14 apart, the
    // current one green and popping when the page changes.
    if (pages > 1 && m_settings.gridDots) {
        constexpr float dotR = 4.f, gap = 14.f;
        const float dotsW = static_cast<float>(pages) * dotR * 2.f + static_cast<float>(pages - 1) * gap;
        const nxui::Rect pill{(1280.f - (dotsW + 36.f)) * 0.5f, kGridDotsY, dotsW + 36.f, kGridDotsH};
        glass(pill, pill.height * 0.5f, kSuPanel, kSuBorder, kSuHighlight, 1.f, uiA);
        const float popP = std::clamp(m_dotsPop / 0.30f, 0.f, 1.f);
        const bool popping = m_dotsPop < 0.30f;
        const float activeR = dotR * (1.f + 0.34f * std::sin(popP * 3.14159265f));
        const float startX = pill.x + 18.f, cy = pill.y + pill.height * 0.5f;
        for (int p = 0; p < pages; ++p) {
            const float cx = startX + static_cast<float>(p) * (dotR * 2.f + gap) + dotR;
            const bool cur = p == m_dotsPage;
            if (cur && popping)
                r.drawCircle({cx, cy}, dotR + 11.f * popP, kSuDotOn.withAlpha(0.30f * (1.f - popP) * uiA), 20);
            const nxui::Color c = cur ? kSuDotOn : kSuDotOff;
            r.drawCircle({cx, cy}, cur ? activeR : dotR, c.withAlpha(c.a * uiA), 16);
        }
    }
}

void CardsActivity::drawCards(nxui::Renderer& r) {
    if (gridOn() && !morphing()) {
        drawGrid(r);
        return;
    }
    if (morphing()) drawGrid(r); // the tiles coming (or going), the cards over them going (or coming)
    const float rowIn = 1.f - suInOutCubic(m_gridIn);
    auto& page = games();
    if (page.empty()) {
        if (morphing()) return; // (the grid says it)
        textMid(r, m_fLabel, m_page == kHomebrew ? "No homebrew in sdmc:/switch"
                             : m_page == kMedia  ? "No media apps yet"
                             : m_page >= kPageCount ? "This page is empty. Use + on a game or app to add it."
                                                 : "No games installed", 480.f, kCardMidY,
                kWhite);
        return;
    }
    const bool cardsFocused = m_zone == Zone::Cards;
    const float pageAlpha = easeOut(m_pageIn);
    const float making = othersAlpha() * rowIn; // launching: the others fade (and the grid coming: all of them)
    if (m_page >= kPageCount && !m3()) { // a page of your own: its name over the cards (Material 3: the title)
        const std::string name = fit(m_fBody, pageName(m_page), 640.f);
        const float nx = wheelOn() ? wheelAt(0.f).x + 4.f : kCardFirstX + 4.f;
        textMid(r, m_fBody, name, nx, 100.f, kMuted.withAlpha(0.95f * pageAlpha * making), 0.9f);
    }
    if (!morphing()) { // (morphing with the grid: flat cards, below, from cardRect)
        if (wheelOn()) {
            drawWheel(r, false);
            return;
        }
    }
    for (int i = 0; i < static_cast<int>(page.size()); ++i) {
        if (launchDrawsCard() && i == m_leaveIndex) continue; // drawn on top (drawLaunch)
        if (morphing() && !rowShows(i)) continue; // (a tile only: it grows in on the grid)
        nxui::Rect card;
        float t = 0.f;
        if (!cardRect(i, card, t)) continue;
        const Game& g = page[(size_t)i];
        if (glassCard(g)) continue; // glass: drawn over the blur (drawCardExtras)
        const float k = std::max(0.f, static_cast<float>(i) - m_scroll + 1.f);
        const float term = (m_intro - 0.1f - 0.07f * k) / 0.5f;
        const float alpha = pageAlpha * easeOut(term) * making * haloFade(i);
        if (alpha <= 0.01f) continue;
        // The opening's compromise: a card that is still rising draws without
        // its text. Fitting and rasterizing a fresh name cost milliseconds on
        // the screen's thread — exactly during the animation — so the name
        // waits until the card has landed; the raster budget then brings the
        // names in over the following frames, without stalls.
        const bool landed = m_intro >= 1.f || term >= 1.f;
        const float pressed = m_pressZone == 1 && m_pressIndex == i ? std::sin(clamp01(m_pressT) * 3.14159f) : 0.f;
        if (pressed > 0.f) card = scaled(card, 1.f - 0.05f * pressed);

        const float shadow = 0.18f + 0.18f * t + (m_moving && i == sel() ? 0.2f : 0.f);
        r.drawRoundedRect({card.x - 3.f, card.y + 6.f + 6.f * t, card.width + 6.f, card.height + 6.f},
                          nxui::Color(0.f, 0.f, 0.f, shadow * alpha), kCardRadius + 3.f);
        if (soft()) softSurface(r, card, kCardRadius, m_m3.surface, alpha); // (Soft: raised off the surface)
        auto it = m_art.find(g.id);
        const bool haveCard = it != m_art.end() && it->second.card && it->second.card->valid();
        const nxui::Texture* tex = haveCard ? it->second.card.get() : nullptr;
        const float artIn = haveCard ? easeOut((m_time - it->second.cardIn) / 0.35f) : 0.f;
        // The very small cover: there at once (read for every game while HOME
        // started), drawn until the full one fades in over it.
        const auto th = m_thumbs.find(g.id);
        const nxui::Texture* thumbTex =
            th != m_thumbs.end() && th->second.tex && (!haveCard || artIn < 1.f) ? th->second.tex.get() : nullptr;
        const float thumbIn = thumbTex ? easeOut(std::min(1.f, (m_time - th->second.in) / 0.2f)) : 0.f;
        if (thumbTex) {
            drawCover(r, thumbTex, card, kCardRadius, kWhite.withAlpha(alpha * thumbIn),
                      th->second.kind == ArtKind::Box ? 0.125f : 0.f, 0.f); // (trimmed as the full one is)
        }
        // Under the art (and while it's coming): the name on glass.
        if (artIn < 1.f && !thumbTex) {
            r.drawRoundedRect(card, nxui::Color(0.28f, 0.31f, 0.40f, 0.85f * alpha), kCardRadius);
            if (landed) {
                const std::string name = fit(m_fLabel, g.name, card.width - 28.f, 0.9f);
                textMid(r, m_fLabel, name, card.x + (card.width - measured(m_fLabel, name).x * 0.9f) * 0.5f,
                        card.y + card.height * 0.5f, kMuted.withAlpha(alpha * (1.f - artIn)), 0.9f);
            }
        }
        if (tex) {
            // A Switch case cover without the red Nintendo Switch band on top:
            // the rest is the card's own shape, so all of it shows.
            const bool box = it->second.kind == ArtKind::Box;
            drawCover(r, tex, card, kCardRadius, kWhite.withAlpha(alpha * artIn), box ? 0.125f : 0.f, 0.f);
        }
        if (i < sel() && !m_moving && !halo()) // the ones already passed sit back a little
            r.drawRoundedRect(card, nxui::Color(0.f, 0.f, 0.f, 0.30f * (1.f - t) * alpha), kCardRadius);
        if (t > 0.01f) {
            const float ring = cardsFocused ? 0.85f + 0.15f * std::sin(m_decoTime * 4.f) : 0.55f;
            cardRing(r, card, accent(ring * t * alpha), m3());
        }
    }
}

// Wheel (Settings.rowStyle 2): the chosen game's cover large on the left with
// its name, and the page's games as glass rows on an arc down the right, the
// chosen one in the middle. The cover goes under the screen's blurred copy;
// the rows (glass) over it: drawCards draws the one, drawCardExtras the other.
void CardsActivity::drawWheel(nxui::Renderer& r, bool rows) {
    auto& page = games();
    const int n = static_cast<int>(page.size());
    if (n == 0) return;
    const float pageAlpha = easeOut(m_pageIn);
    const float making = othersAlpha();
    const int s = std::clamp(sel(), 0, n - 1);
    const float slide = (1.f - easeOut(m_pageIn)) * 160.f * static_cast<float>(m_pageDir);
    if (!rows) {
        if (launchDrawsCard() && s == m_leaveIndex) return; // (drawLaunch has it)
        const Game& g = page[(size_t)s];
        const float a = pageAlpha * easeOut((m_intro - 0.1f) / 0.5f) * making;
        if (a <= 0.01f) return;
        const nxui::Rect cover = wheelCoverRect(slide);
        // Its name may run a little past the cover: toward the rows, or (the cover on the right) to the edge.
        const float room = m_settings.wheelLeft ? 1260.f - cover.x : cover.width + 190.f;
        auto it = m_art.find(g.id);
        const bool haveCard = it != m_art.end() && it->second.card && it->second.card->valid();
        const float artIn = haveCard ? easeOut((m_time - it->second.cardIn) / 0.35f) : 0.f;
        const auto th = m_thumbs.find(g.id);
        if (glassCard(g)) {
            r.drawRoundedRect(cover, glassTint(1.3f * a), kCardRadius);
            if (haveCard) {
                const nxui::Texture* ic = it->second.card.get();
                const float side = cover.width * 0.6f;
                const nxui::Rect sq{cover.x + (cover.width - side) * 0.5f, cover.y + (cover.height - side) * 0.42f, side, side};
                r.drawTextureRounded(ic, faceRect(ic, sq, cover.width * 0.86f), 34.f, kWhite.withAlpha(a * artIn));
            }
        } else {
            if (th != m_thumbs.end() && th->second.tex && th->second.tex->valid() && artIn < 1.f)
                drawCover(r, th->second.tex.get(), cover, kCardRadius, kWhite.withAlpha(a),
                          th->second.kind == ArtKind::Box ? 0.125f : 0.f, 0.f);
            else if (!haveCard)
                r.drawRoundedRect(cover, nxui::Color(0.28f, 0.31f, 0.40f, 0.85f * a), kCardRadius);
            if (haveCard)
                drawCover(r, it->second.card.get(), cover, kCardRadius, kWhite.withAlpha(a * artIn),
                          it->second.kind == ArtKind::Box ? 0.125f : 0.f, 0.f);
        }
        const std::string name = fit(m_fLabel, g.name, room);
        textMid(r, m_fLabel, name, cover.x, cover.y + cover.height + 34.f, kWhite.withAlpha(a));
        const std::string about = !g.action.empty() ? g.author : g.path.empty() ? lastPlayed(g.lastPlayed)
                                : !g.author.empty() ? g.author : tr("Homebrew");
        const std::string by = fit(m_fBody, about, room);
        textMid(r, m_fBody, by, cover.x, cover.y + cover.height + 66.f, kMuted.withAlpha(a));
        return;
    }
    const float reach = layout::wheel::kShown / wheelScale();
    const int lo = std::max(0, static_cast<int>(std::floor(m_scroll - reach)));
    const int hi = std::min(n - 1, static_cast<int>(std::ceil(m_scroll + reach)));
    for (int i = lo; i <= hi; ++i) {
        if (m_leaving && i == m_leaveIndex) continue; // (it launches from its cover: cardRect)
        nxui::Rect row;
        float t = 0.f;
        if (!cardRect(i, row, t)) continue;
        const float rel = static_cast<float>(i) - m_scroll;
        const layout::WheelSlot w = wheelAt(rel);
        const float k = std::max(0.f, std::abs(rel));
        const float term = (m_intro - 0.1f - 0.05f * k) / 0.5f;
        const float a = pageAlpha * easeOut(term) * making * w.alpha;
        if (a <= 0.01f) continue;
        const Game& g = page[(size_t)i];
        const float radius = row.height * 0.5f;
        frost(r, row, radius, glassTint((1.f + 0.35f * t) * a));
        r.drawRoundedRectOutline(row, nxui::Color(1.f, 1.f, 1.f, 0.16f * a), radius, 1.5f);
        // Its picture, a rounded square at the left: the console's icon, else its cover.
        const float side = row.height - 12.f;
        const nxui::Rect pic{row.x + 6.f, row.y + 6.f, side, side};
        auto it = m_art.find(g.id);
        const Art* art = it != m_art.end() ? &it->second : nullptr;
        const auto th = m_thumbs.find(g.id);
        const nxui::Texture* tex = art && art->icon && art->icon->valid() ? art->icon.get()
                                 : art && art->stock && art->stock->valid() ? art->stock.get()
                                 : glassCard(g) && art && art->card && art->card->valid() ? art->card.get()
                                 : th != m_thumbs.end() && th->second.tex && th->second.tex->valid() ? th->second.tex.get() : nullptr;
        if (tex) drawCover(r, tex, pic, side * 0.3f, kWhite.withAlpha(a));
        else r.drawRoundedRect(pic, nxui::Color(1.f, 1.f, 1.f, 0.08f * a), side * 0.3f);
        const float scale = 0.95f * w.scale;
        const float textX = pic.x + side + 16.f, room = row.x + row.width - textX - (isFavourite(g.id) ? 46.f : 22.f);
        const std::string name = fit(m_fLabel, g.name, room, scale);
        textMid(r, m_fLabel, name, textX, row.y + row.height * 0.5f, kWhite.withAlpha(a), scale);
        if (isFavourite(g.id))
            icon(r, "star", row.x + row.width - 28.f, row.y + row.height * 0.5f, 22.f * w.scale, nxui::Color(1.f, 0.8f, 0.2f, a));
        if (isRunning(g.id))
            r.drawCircle({pic.x + side - 4.f, pic.y + 4.f}, 7.f, kGreen.withAlpha(a), 16);
        if (t > 0.01f) {
            const float ring = m_zone == Zone::Cards ? 0.85f + 0.15f * std::sin(m_decoTime * 4.f) : 0.55f;
            r.drawRoundedRectOutline(row, accent(ring * t * a), radius, 3.f);
        }
        if (m_moving && i == sel()) { // picked up: arrows above and below
            const float bob = 4.f * std::sin(m_decoTime * 6.f);
            glassCircle(r, row.x + row.width * 0.5f, row.y - 26.f - bob, 40.f, false, "arrows", 22.f, a, 0.f);
            glassCircle(r, row.x + row.width * 0.5f, row.y + row.height + 26.f + bob, 40.f, false, "arrows", 22.f, a, 0.f);
        }
    }
}

// Nextendo: players online in each game now (a glass pill, its dot breathing);
// what's open now; and the light that crosses the card just chosen.
void CardsActivity::drawCardExtras(nxui::Renderer& r) {
    if (gridOn() && !morphing()) return; // the grid's tiles draw everything themselves
    if (wheelOn() && !morphing()) { // its rows are glass: drawn over the blurred copy
        drawWheel(r, true);
        return;
    }
    auto& page = games();
    const float making = othersAlpha() * (1.f - suInOutCubic(m_gridIn)); // (fading as the grid comes)
    for (int i = 0; i < static_cast<int>(page.size()); ++i) {
        if (launchDrawsCard() && i == m_leaveIndex) continue;
        if (morphing() && !rowShows(i)) continue;
        nxui::Rect card;
        float t = 0.f;
        if (!cardRect(i, card, t)) continue;
        const float k = std::max(0.f, static_cast<float>(i) - m_scroll + 1.f);
        const float term = (m_intro - 0.1f - 0.07f * k) / 0.5f;
        const float alpha = easeOut(m_pageIn) * easeOut(term) * making * haloFade(i);
        if (alpha <= 0.01f) continue;
        const bool landed = m_intro >= 1.f || term >= 1.f; // the name waits for the landing (see drawCards)

        const Game& g = page[(size_t)i];
        if (glassCard(g)) {
            // An app, in the glass of the rest of the screen: the blurred
            // background through it, its icon floating on a soft glow of its
            // own colours, its name and what it is below.
            const float pressed = m_pressZone == 1 && m_pressIndex == i ? std::sin(clamp01(m_pressT) * 3.14159f) : 0.f;
            if (pressed > 0.f) card = scaled(card, 1.f - 0.05f * pressed);
            r.drawRoundedRect({card.x - 3.f, card.y + 6.f + 6.f * t, card.width + 6.f, card.height + 6.f},
                              nxui::Color(0.f, 0.f, 0.f, (0.10f + 0.10f * t) * alpha), kCardRadius + 3.f);
            if (m3()) softSurface(r, card, kCardRadius, m_m3.surfaceC, 0.92f * alpha); // tonal (Soft: raised)
            else frost(r, card, kCardRadius, glassTint((1.f + 0.25f * t) * alpha));
            // A sheen of glass at the top, in the card's own rounded shape (a plain gradient's
            // square corners stuck out past the card's): its shape in bands, fainter going down.
            for (int band = 1; band <= (m3() ? 0 : 4); ++band) {
                r.pushClipRect({card.x, card.y, card.width, 18.f * static_cast<float>(band)});
                r.drawRoundedRect(card, nxui::Color(1.f, 1.f, 1.f, 0.018f * alpha), kCardRadius);
                r.popClipRect();
            }
            auto it = m_art.find(g.id);
            const nxui::Texture* tex = it != m_art.end() && it->second.card && it->second.card->valid() ? it->second.card.get()
                                                                                                        : nullptr;
            const float artIn = tex ? easeOut((m_time - it->second.cardIn) / 0.35f) : 0.f;
            // The icon inside the card's border, with room around it. Nintendo's
            // (HomeNX's own pictures) as they're drawn; an app's square icon rounded.
            const bool nintendo = !g.action.empty();
            const float sc = std::min(1.f, card.height / kCardH); // (Halo's smaller cards: all of it smaller)
            const float side = ((nintendo ? 160.f : 150.f) + 8.f * t) * sc;
            const nxui::Rect iconRect{card.x + (card.width - side) * 0.5f, card.y + ((nintendo ? 36.f : 40.f) - 4.f * t) * sc,
                                      side, side};
            if (tex) {
                const float a = alpha * artIn;
                if (nintendo) {
                    r.drawTexture(tex, iconRect, kWhite.withAlpha(a));
                } else {
                    const nxui::Rect face = faceRect(tex, iconRect, card.width - 24.f);
                    const float round = face.height < side ? 16.f : 34.f;
                    r.drawRoundedRect({face.x, face.y + 6.f, face.width, face.height},
                                      nxui::Color(0.f, 0.f, 0.f, 0.18f * a), round); // a soft shadow under it
                    r.drawTextureRounded(tex, face, round, kWhite.withAlpha(a));
                }
            } else if (!nintendo) {
                r.drawRoundedRect(iconRect, nxui::Color(1.f, 1.f, 1.f, 0.08f * alpha), 34.f);
            }
            if (landed) {
                const float ns = fitScale(m_fLabel, g.name, (card.width - 24.f) / sc) * sc;
                const std::string name = fit(m_fLabel, g.name, card.width - 24.f, ns);
                r.drawText(name, {card.x + (card.width - measured(m_fLabel, name).x * ns) * 0.5f, iconRect.y + side + 26.f * sc},
                           &m_fLabel, kWhite.withAlpha(alpha), ns);
                const std::string about = !g.action.empty() ? g.author
                                        : g.path.empty() ? lastPlayed(g.lastPlayed) // installed: a forwarder, a game without a cover
                                        : !g.author.empty() ? g.author : tr("Homebrew");
                const std::string by = fit(m_fBody, about, card.width - 28.f, sc);
                r.drawText(by, {card.x + (card.width - measured(m_fBody, by).x * sc) * 0.5f, iconRect.y + side + 58.f * sc}, &m_fBody,
                           kMuted.withAlpha(alpha), sc);
            }
            if (!m3()) r.drawRoundedRectOutline(card, nxui::Color(1.f, 1.f, 1.f, 0.20f * alpha), kCardRadius, 1.5f);
            if (nroUpdate(g)) { // a newer version: a green "Update" tag in the corner
                const bool busy = g.path == m_nroUpdating;
                const std::string tag = busy ? std::to_string(static_cast<int>(m_nroProgress.load() * 100.f)) + "%" : "Update";
                const float tw = measured(m_fBadge, tag).x + 22.f;
                const nxui::Rect pill{card.x + card.width - tw - 12.f, card.y + 12.f, tw, 26.f};
                r.drawRoundedRect(pill, kGreen.withAlpha(alpha), 13.f);
                textMid(r, m_fBadge, tag, pill.x + 11.f, pill.y + 13.f, kWhite.withAlpha(alpha));
            }
            if (i < sel() && !m_moving && !halo()) r.drawRoundedRect(card, nxui::Color(0.f, 0.f, 0.f, 0.22f * (1.f - t) * alpha), kCardRadius);
            if (t > 0.01f) {
                const float ring = m_zone == Zone::Cards ? 0.85f + 0.15f * std::sin(m_decoTime * 4.f) : 0.55f;
                cardRing(r, card, accent(ring * t * alpha), m3());
            }
        }

        if (m_moving && i == sel()) { // picked up: arrows either side
            const float bob = 4.f * std::sin(m_decoTime * 6.f);
            glassCircle(r, card.x - 30.f - bob, card.y + card.height * 0.5f, 46.f, false, "arrows", 26.f, alpha, 0.f);
            glassCircle(r, card.x + card.width + 30.f + bob, card.y + card.height * 0.5f, 46.f, false, "arrows", 26.f,
                        alpha, 0.f);
        }

        if (i == sel() && m_sheen < 1.f && t > 0.5f) {
            const float e = easeOut(m_sheen);
            const float x = card.x - 120.f + (card.width + 240.f) * e;
            const float fade = std::sin(e * 3.14159f) * 0.28f * alpha;
            r.pushClipRect(card);
            r.beginRoundedMask(card, kCardRadius); // (its corners: the card's own, not the rect's)
            for (int band = 0; band < 2; ++band) { // a wide soft band and a narrow bright one
                const float w = band ? 26.f : 80.f, al = band ? fade : fade * 0.45f;
                const nxui::Color c(1.f, 1.f, 1.f, al);
                r.drawTriangle({x, card.y}, {x + w, card.y}, {x - 90.f, card.y + card.height}, c);
                r.drawTriangle({x + w, card.y}, {x + w - 90.f, card.y + card.height}, {x - 90.f, card.y + card.height}, c);
            }
            r.endRoundedMask();
            r.popClipRect();
        }

        const auto cartridge = gameCardMarker(g, m_gameCard);
        if ((cartridge == GameCardMarker::Inserted && m_settings.showInsertedGameCardIcon()) ||
            (cartridge == GameCardMarker::Required && m_settings.showRequiredGameCardIcon())) {
            icon(r, cartridge == GameCardMarker::Inserted ? "gamecard" : "gamecard-required",
                 card.x + card.width - 26.f, card.y + 28.f, 28.f, kWhite.withAlpha(alpha));
        }

        if (isFavourite(g.id)) { // starred: bottom right
            const nxui::Vec2 c{card.x + card.width - 30.f, card.y + card.height - 30.f};
            r.drawCircle(c, 19.f, nxui::Color(0.05f, 0.07f, 0.09f, 0.55f * alpha), 24);
            icon(r, "star", c.x, c.y, 24.f, nxui::Color(1.f, 0.8f, 0.2f, alpha));
        }

        if (isRunning(g.id)) { // open now: a pill at the bottom of its card
            const std::string word = "Open now";
            const float w = 20.f + 10.f + measured(m_fBadge, word).x + 16.f;
            const nxui::Rect pill{card.x + (card.width - w) * 0.5f, card.y + card.height - 46.f, w, 32.f};
            frost(r, pill, 16.f, nxui::Color(0.05f, 0.07f, 0.09f, 0.55f * alpha));
            r.drawRoundedRectOutline(pill, nxui::Color(1.f, 1.f, 1.f, 0.2f * alpha), 16.f, 1.5f);
            icon(r, "play", pill.x + 20.f, pill.y + 16.f, 16.f, kGreen.withAlpha(alpha));
            textMid(r, m_fBadge, word, pill.x + 34.f, pill.y + 16.f, kWhite.withAlpha(alpha));
        }

        if (!m_settings.players) continue;
        auto p = m_players.find(page[(size_t)i].id);
        if (p == m_players.end() || p->second <= 0) continue;
        const std::string n = std::to_string(p->second);
        const nxui::Rect badge{card.x + 14.f, card.y + 14.f, 34.f + measured(m_fCount, n).x + 14.f, 34.f};
        const nxui::Color dot = m3() ? nxui::Color(0.12f, 0.55f, 0.16f, 1.f) : kGreen;
        if (m3()) {
            r.drawRoundedRect(badge, nxui::Color(0.77f, 0.96f, 0.69f, 0.95f * alpha), 17.f);
        } else {
            frost(r, badge, 17.f, nxui::Color(0.05f, 0.07f, 0.09f, 0.42f * alpha));
            r.drawRoundedRectOutline(badge, nxui::Color(1.f, 1.f, 1.f, 0.16f * alpha), 17.f, 1.5f);
        }
        const float breathe = m_settings.motion ? 0.5f + 0.5f * std::sin(m_decoTime * 3.f) : 0.5f;
        r.drawCircle({badge.x + 18.f, badge.y + 17.f}, 8.f + 4.f * breathe, dot.withAlpha(0.25f * (1.f - breathe) * alpha), 24);
        r.drawCircle({badge.x + 18.f, badge.y + 17.f}, 8.f, dot.withAlpha(alpha), 24);
        textMid(r, m_fCount, n, badge.x + 33.f, badge.y + 17.f,
                (m3() ? nxui::Color(0.04f, 0.23f, 0.f, 1.f) : kWhite).withAlpha(alpha));
        if (i < sel() && !m_moving && !halo()) r.drawRoundedRect(badge, nxui::Color(0.f, 0.f, 0.f, 0.30f * (1.f - t) * alpha), 17.f);
    }
}

int CardsActivity::launchStyle() const {
    if (!m_settings.motion) return kNoAnimation;
    const int style = std::clamp(m_settings.launchStyle, 0, kLaunchStyles - 1);
    // The cross view has no cards to zoom, flip or rush at you: it fades.
    if (m_settings.xmbView && (style == kZoom || style == kFlip || style == kDive)) return kFade;
    return style;
}

bool CardsActivity::launchDrawsCard() const {
    const int style = launchStyle();
    return m_leaving && m_leaveIndex >= 0 && (style == kZoom || style == kFlip);
}

float CardsActivity::othersAlpha() const {
    if (!m_leaving) return 1.f;
    switch (launchStyle()) {
        case kFade:
        case kNoAnimation: return 1.f; // the screen dims over them
        case kDive: return 1.f - smoothstep(0.45f, 0.85f, m_leaveT);
        default: return 1.f - easeIn(m_leaveT / 0.5f);
    }
}

// Starting a game (Settings > Look > Launch animation):
//  Card jump     the card hops, then the screen fades into the game.
//  Splash screen the screen goes soft, the game's art fills it with its icon and name.
//  Card zoom     the card lifts and opens out to the whole screen.
//  Card flip     the card turns over to the game's banner, which fills the screen.
//  Dive in       the row rushes at you, a flash, then black.
void CardsActivity::drawLaunch(nxui::Renderer& r) {
    if (!m_leaving) return;
    const nxui::Rect screen{0.f, 0.f, 1280.f, 720.f};
    const float t = clamp01(m_leaveT);
    const int style = launchStyle();
    const Game* g = m_leaveIndex >= 0 && m_leaveIndex < static_cast<int>(games().size()) ? &games()[(size_t)m_leaveIndex]
                                                                                        : nullptr;
    auto it = g ? m_art.find(g->id) : m_art.end();
    const Art* art = it != m_art.end() ? &it->second : nullptr;
    const bool glass = g && glassCard(*g);
    auto valid = [](const std::unique_ptr<nxui::Texture>& tex) { return tex && tex->valid(); };
    // The game's art: at full size once it's here, else the background's.
    auto bigArt = [&]() -> const nxui::Texture* {
        if (g && valid(m_launchTex) && m_launchTexId == g->id) return m_launchTex.get();
        if (art && valid(art->bg) && art->bgKind != ArtKind::Icon) return art->bg.get();
        return nullptr;
    };
    auto iconOf = [&]() -> const nxui::Texture* {
        if (art && valid(art->icon)) return art->icon.get();
        if (glass && art && valid(art->card)) return art->card.get();
        return nullptr;
    };
    auto drawIcon = [&](const nxui::Texture* ic, const nxui::Rect& rect, float a) {
        if (g && !g->action.empty()) r.drawTexture(ic, rect, kWhite.withAlpha(a)); // HomeNX's icon as it's drawn
        else r.drawTextureRounded(ic, rect, std::min(rect.width, rect.height) * 0.22f, kWhite.withAlpha(a));
    };
    // The card's face (box art, or an app's icon on glass) in a rect.
    auto drawFace = [&](const nxui::Rect& rect, float radius) {
        if (glass) {
            frost(r, rect, radius, nxui::Color(0.10f, 0.12f, 0.17f, 0.55f));
            if (const nxui::Texture* ic = art && valid(art->card) ? art->card.get() : nullptr) {
                const float side = std::min(rect.width, rect.height) * 0.6f;
                drawIcon(ic, faceRect(ic, {rect.x + (rect.width - side) * 0.5f, rect.y + (rect.height - side) * 0.42f, side, side},
                                      rect.width * 0.86f), 1.f);
            }
        } else if (art && valid(art->card)) {
            drawCover(r, art->card.get(), rect, radius, kWhite, art->kind == ArtKind::Box ? 0.125f : 0.f, 0.f);
        } else {
            r.drawRoundedRect(rect, nxui::Color(0.28f, 0.31f, 0.40f, 1.f), radius);
        }
    };
    float black = 0.f;
    if (!g) {
        black = smoothstep(0.1f, 1.f, t); // nothing to show (power, a system applet): a fade
    } else if (style == kFade) {
        // Card jump: the card hops (cardRect), then everything fades into the game.
        black = smoothstep(0.5f, 1.f, t);
    } else if (style == kSplash) {
        // The screen goes soft and dark; the game's art comes up through it.
        const float soft = smoothstep(0.f, 0.3f, t);
        if (m_frosted) r.drawOffscreenRounded(0, screen, 0.f, kWhite.withAlpha(soft));
        r.drawRect(screen, nxui::Color(0.03f, 0.04f, 0.06f, 0.6f * soft));
        const float in = smoothstep(0.18f, 0.5f, t);
        if (const nxui::Texture* big = bigArt())
            drawCover(r, big, screen, 0.f, kWhite.withAlpha(in), 0.f, 0.f, 1.10f - 0.06f * easeOut(t));
        r.drawGradientRect({0.f, 300.f, 1280.f, 420.f}, nxui::Color(0.f, 0.f, 0.f, 0.f), nxui::Color(0.f, 0.f, 0.f, 0.6f * in));
        const float show = smoothstep(0.3f, 0.55f, t);
        if (const nxui::Texture* ic = iconOf()) {
            const float side = 140.f * (0.92f + 0.08f * easeOut((t - 0.3f) / 0.4f));
            const float scale = side / std::max({1, ic->width(), ic->height()});
            const float w = ic->width() * scale, h = ic->height() * scale;
            drawIcon(ic, {640.f - w * 0.5f, 300.f - h * 0.5f, w, h}, show);
        }
        const float ts = fitScale(m_fTitle, g->name, 1000.f);
        const std::string name = fit(m_fTitle, g->name, 1000.f, ts);
        textMid(r, m_fTitle, name, 640.f - measured(m_fTitle, name).x * ts * 0.5f, 410.f, kWhite.withAlpha(show), ts);
        const std::string starting = tr("Starting") + std::string(1 + static_cast<int>(m_time * 3.f) % 3, '.');
        textMid(r, m_fBody, starting, 640.f - measured(m_fBody, tr("Starting") + "..").x * 0.5f, 450.f, kMuted.withAlpha(show));
        black = smoothstep(0.8f, 1.f, t);
    } else if (style == kZoom) {
        const float lift = easeOut(t / 0.14f);
        const float open = easeInOut((t - 0.12f) / 0.6f);
        nxui::Rect from = scaled(m_leaveFrom, 1.f + 0.06f * lift);
        from.y -= 12.f * lift;
        const nxui::Rect rect = lerpRect(from, screen, open);
        const float radius = kCardRadius * (1.f - open);
        r.drawRoundedRect({rect.x - 8.f, rect.y + 12.f, rect.width + 16.f, rect.height + 16.f},
                          nxui::Color(0.f, 0.f, 0.f, 0.35f * (1.f - open)), radius + 8.f);
        drawFace(rect, radius);
        // The game's own art takes over as it opens out.
        const float artA = smoothstep(0.f, 0.45f, open);
        if (!glass && artA > 0.f)
            if (const nxui::Texture* big = bigArt()) drawCover(r, big, rect, radius, kWhite.withAlpha(artA), 0.f, 0.f, 1.f + 0.06f * open);
        if (rect.width > 1100.f) // its name, briefly, before black
            textMid(r, m_fTitle, g->name, 64.f, 650.f, kWhite.withAlpha(smoothstep(0.55f, 0.7f, t) * (1.f - smoothstep(0.8f, 0.95f, t))));
        black = smoothstep(0.62f, 1.f, t);
    } else if (style == kFlip) {
        const float turn = easeInOut(t / 0.45f);           // to the middle, turning over
        const float open = easeInOut((t - 0.45f) / 0.38f); // the banner fills the screen
        const nxui::Rect middle{320.f, 180.f, 640.f, 360.f};
        nxui::Rect rect = open > 0.f ? lerpRect(middle, screen, open) : lerpRect(m_leaveFrom, middle, turn);
        const float radius = 22.f * (1.f - open);
        const bool back = turn >= 0.5f;
        if (open <= 0.f) { // turning: narrow at the half-way point
            const float w = rect.width * std::max(0.02f, std::abs(std::cos(3.14159f * turn)));
            rect = {rect.x + (rect.width - w) * 0.5f, rect.y, w, rect.height};
        }
        r.drawRoundedRect({rect.x - 6.f, rect.y + 10.f, rect.width + 12.f, rect.height + 12.f},
                          nxui::Color(0.f, 0.f, 0.f, 0.3f * (1.f - open)), radius + 6.f);
        if (!back) {
            drawFace(rect, radius);
        } else if (const nxui::Texture* big = glass ? nullptr : bigArt()) {
            drawCover(r, big, rect, radius, kWhite);
        } else { // no banner: its icon on glass
            frost(r, rect, radius, nxui::Color(0.10f, 0.12f, 0.17f, 0.7f));
            if (const nxui::Texture* ic = iconOf()) {
                const float side = std::min(rect.width, rect.height) * 0.5f;
                drawIcon(ic, {rect.x + (rect.width - side) * 0.5f, rect.y + (rect.height - side) * 0.5f, side, side}, 1.f);
            }
        }
        black = smoothstep(0.7f, 1.f, t);
    } else if (style == kDive) {
        const float flash = 0.85f * smoothstep(0.55f, 0.72f, t) * (1.f - smoothstep(0.72f, 0.9f, t));
        if (flash > 0.f) r.drawRect(screen, nxui::Color(1.f, 1.f, 1.f, flash));
        black = smoothstep(0.72f, 1.f, t);
    } else {
        black = t; // off: straight to black
    }
    if (m_left) black = 1.f;
    if (black > 0.f) r.drawRect(screen, nxui::Color(0.f, 0.f, 0.f, black));
}

const nxui::Texture* CardsActivity::gameIconTexture() {
    const Game* g = current();
    if (!g) return nullptr;
    auto it = m_art.find(g->id);
    return it != m_art.end() && it->second.icon && it->second.icon->valid() ? it->second.icon.get() : nullptr;
}

void CardsActivity::drawPanel(nxui::Renderer& r, float a) {
    if (m3()) return drawPanelM3(r, a);
    if (a <= 0.001f) return;
    const nxui::Rect panel{kPanel.x, kPanel.y + 40.f * (1.f - a), kPanel.width, kPanel.height};
    frost(r, panel, kPanelRadius, glassTint(1.12f * a));
    r.drawRoundedRectOutline(panel, nxui::Color(1.f, 1.f, 1.f, 0.22f * a), kPanelRadius, 1.5f);
    const Game* gp = current();
    if (!gp) return;
    const Game& g = *gp;
    const bool running = isRunning(g.id);
    // Its details fade and slide in when the chosen game changes.
    const float d = easeOut(m_detailIn);
    const float da = a * d, dx = 14.f * (1.f - d);

    const nxui::Rect iconRect{panel.x + 25.f + dx, panel.y + 20.f, 78.f, 78.f};
    float picRight = iconRect.x + iconRect.width;
    if (const nxui::Texture* ic = gameIconTexture()) {
        auto art = m_art.find(g.id);
        if (art != m_art.end() && art->second.iconKind == ArtKind::Title) {
            // Its own picture, no background: a little bigger, at its own shape (a logo is wide; the name moves along).
            const float aspect = ic->height() > 0 ? static_cast<float>(ic->width()) / static_cast<float>(ic->height()) : 1.f;
            const float w = std::min(150.f, 90.f * aspect), h = w / std::max(aspect, 0.1f);
            const nxui::Rect pic{iconRect.x - 6.f, iconRect.y + iconRect.height * 0.5f - h * 0.5f, w, h};
            r.drawTexture(ic, pic, kWhite.withAlpha(da));
            picRight = std::max(picRight, pic.x + pic.width - 3.f);
        } else if (!g.action.empty()) {
            r.drawTexture(ic, iconRect, kWhite.withAlpha(da)); // HomeNX's icon as it's drawn
        } else {
            r.drawTextureRounded(ic, iconRect, 18.f, kWhite.withAlpha(da));
        }
    }
    const float tx = picRight + 15.f;
    const float maxW = panel.x + panel.width - 30.f - tx;
    // The opening's compromise (see drawCards): the words wait until the panel
    // has slid into place, so the fit searches and the fresh rasters don't
    // land in the middle of the movement.
    const bool landed = a >= 0.999f;
    if (landed) {
        const float ts = fitScale(m_fTitle, g.name, maxW);
        r.drawText(fit(m_fTitle, g.name, maxW, ts), {tx, panel.y + 20.f + (1.f - ts) * 14.f}, &m_fTitle, kWhite.withAlpha(da), ts);
    }
    std::string about;
    if (!g.action.empty()) about = g.author;
    else if (g.homebrew && !g.path.empty()) about = g.author.empty() ? tr("Homebrew") : trf("Homebrew by {author}", {g.author});
    else if (running) about = playTime(g.playSeconds) + "    " + tr("Open now: Resume carries on");
    else about = playTime(g.playSeconds) + "    " + lastPlayed(g.lastPlayed);
    if (const NroUpdate* u = nroUpdate(g)) {
        const std::string to = versionName(u->latest);
        about += "    " + (to.empty() ? tr("Update to the latest version") : trf("Update to {version}", {to})) + " (+)";
    }
    if (landed) {
        r.drawText(fit(m_fBody, about, maxW), {tx, panel.y + 60.f}, &m_fBody, kMuted.withAlpha(da));
        if (!g.version.empty()) {
            icon(r, "tag", tx + 8.f, panel.y + 95.f, 17.f, kMuted.withAlpha(da));
            const std::string vn = versionName(g.version), v = vn.empty() ? g.version : vn;
            textMid(r, m_fBody, v, tx + 22.f, panel.y + 95.f, kMuted.withAlpha(da), 0.95f);
        }
    }

    // Play, its options, the page button, back (as HOME: News).
    const bool bottom = m_zone == Zone::Bottom;
    auto pressedOf = [this](int index) {
        return m_pressZone == 2 && m_pressIndex == index ? std::sin(clamp01(m_pressT) * 3.14159f) : 0.f;
    };
    const float by = panel.y + 108.f;
    const nxui::Rect playRect = scaled({panel.x + 22.f, by, 262.f, 77.f}, 1.f - 0.06f * pressedOf(0));
    r.drawRoundedRect(playRect, kWhite.withAlpha(a), playRect.height * 0.5f);
    if (bottom && m_bottomSel == 0) {
        const float ring = 0.8f + 0.2f * std::sin(m_decoTime * 5.f);
        r.drawRoundedRectOutline({playRect.x - 4.f, playRect.y - 4.f, playRect.width + 8.f, playRect.height + 8.f},
                                 accent(ring * a), playRect.height * 0.5f + 4.f, 3.f);
    }
    const nxui::Color ink(0.f, 0.f, 0.f, a);
    const char* word = running ? "Resume" : g.action == "get" ? "Get" : g.path.empty() && g.action.empty() && !g.homebrew ? "Play" : "Open";
    const float playW = 24.f + 10.f + measured(m_fPlay, word).x;
    const float px = playRect.x + (playRect.width - playW) * 0.5f;
    icon(r, "play", px + 12.f, playRect.y + playRect.height * 0.5f, 24.f, ink);
    textMid(r, m_fPlay, word, px + 34.f, playRect.y + playRect.height * 0.5f, ink);
    glassCircle(r, panel.x + 22.f + 262.f + 8.f + 38.5f, by + 38.5f, 77.f, bottom && m_bottomSel == 1, "dots", 32.f, a,
                pressedOf(1));
    const float right = panel.x + panel.width - 22.f;
    glassCircle(r, right - 77.f - 8.f - 38.5f, by + 38.5f, 77.f, bottom && m_bottomSel == 2, "grid", 32.f, a, pressedOf(2));
#ifdef SWITCHU_MENU
    if (m_settings.panelApp == "news") {
        glassCircle(r, right - 38.5f, by + 38.5f, 77.f, bottom && m_bottomSel == 3, "news", 32.f, a, pressedOf(3));
    } else if (!m_settings.panelApp.empty()) { // a card's own picture in it
        const Game* card = panelCard();
        auto it = card ? m_art.find(card->id) : m_art.end();
        const nxui::Texture* pic = it != m_art.end() && it->second.icon && it->second.icon->valid() ? it->second.icon.get() : nullptr;
        glassCircle(r, right - 38.5f, by + 38.5f, 77.f, bottom && m_bottomSel == 3, pic ? "" : "play", 30.f, a, pressedOf(3));
        if (pic) {
            const float s = 44.f * (1.f - 0.06f * pressedOf(3));
            r.drawTextureRounded(pic, {right - 38.5f - s * 0.5f, by + 38.5f - s * 0.5f, s, s}, 12.f, kWhite.withAlpha(a));
        } else if (card) {
            wantPanelIcon(*card);
        }
    }
#else
    glassCircle(r, right - 38.5f, by + 38.5f, 77.f, bottom && m_bottomSel == 3, "home", 34.f, a, pressedOf(3));
#endif
    // Which page this is: a dot each under the page button, in your order (not the hidden ones).
    int shownPages = 0;
    for (int page : m_settings.pageOrder) shownPages += pageHidden(page) ? 0 : 1;
    for (int p = 0, at = 0; p < pageCount(); ++p) {
        if (pageHidden(m_settings.pageOrder[(size_t)p])) continue;
        const bool here = m_settings.pageOrder[(size_t)p] == m_page;
        const float cx = right - 77.f - 8.f - 38.5f + (static_cast<float>(at++) - static_cast<float>(shownPages - 1) * 0.5f) * 10.f;
        r.drawCircle({cx, by + 77.f + 9.f}, here ? 3.5f : 2.5f, kWhite.withAlpha((here ? 0.95f : 0.4f) * a), 12);
    }
}

// ---------------------------------------------------------------- Material 3 (Settings > Look > Style)

namespace {
// Focus rings that follow the shape they're around: `gap` out from its edge, `t` thick (an
// outline strokes inward from the rectangle it's given).
void ringRect(nxui::Renderer& r, const nxui::Rect& b, float radius, const nxui::Color& c, float gap = 0.f, float t = 3.f) {
    const float o = gap + t;
    r.drawRoundedRectOutline({b.x - o, b.y - o, b.width + 2.f * o, b.height + 2.f * o}, c, radius + o, t);
}
// ...around a connected group's button: round at the group's end(s), less round inside.
void ringSegment(nxui::Renderer& r, const nxui::Rect& b, bool first, bool last, float inner, const nxui::Color& c,
                 float gap = 0.f, float t = 3.f) {
    const float outer = b.height * 0.5f;
    if (first == last) {
        ringRect(r, b, first ? outer : inner, c, gap, t);
        return;
    }
    const float o = gap + t, half = std::round(b.x + b.width * 0.5f) - b.x;
    const nxui::Rect ring{b.x - o, b.y - o, b.width + 2.f * o, b.height + 2.f * o};
    r.pushClipRect({ring.x, ring.y, half + o, ring.height});
    r.drawRoundedRectOutline(ring, c, (first ? outer : inner) + o, t);
    r.popClipRect();
    r.pushClipRect({b.x + half, ring.y, b.width - half + o, ring.height});
    r.drawRoundedRectOutline(ring, c, (last ? outer : inner) + o, t);
    r.popClipRect();
}
// ...around one of the bumpy shapes (drawBumpy), bump for bump.
void ringBumpy(nxui::Renderer& r, float cx, float cy, float radius, int lobes, float depth, float turn, const nxui::Color& c,
               float gap = 0.f, float t = 3.f) {
    constexpr int kSteps = 96;
    nxui::Vec2 lastIn{}, lastOut{};
    for (int i = 0; i <= kSteps; ++i) {
        const float k = 6.28318f * static_cast<float>(i) / kSteps;
        const float rr = radius * (1.f - depth + depth * std::cos(static_cast<float>(lobes) * (k - turn)));
        const nxui::Vec2 in{cx + (rr + gap) * std::sin(k), cy - (rr + gap) * std::cos(k)};
        const nxui::Vec2 out{cx + (rr + gap + t) * std::sin(k), cy - (rr + gap + t) * std::cos(k)};
        if (i) {
            r.drawTriangle(lastIn, lastOut, out, c);
            r.drawTriangle(lastIn, out, in, c);
        }
        lastIn = in;
        lastOut = out;
    }
}
nxui::Color mixed(const nxui::Color& x, const nxui::Color& y, float t) {
    return nxui::Color(x.r + (y.r - x.r) * t, x.g + (y.g - x.g) * t, x.b + (y.b - x.b) * t, x.a + (y.a - x.a) * t);
}
const nxui::Color kM3Error(1.f, 0.71f, 0.67f, 1.f), kM3OnError(0.41f, 0.f, 0.02f, 1.f); // Material 3's error colours
} // namespace

// Its colours, each frame: a dark scheme from one seed, the chosen game's colour (from its cover
// or icon; the highlight colour when it's grey or not here yet), eased so a new game's blend in.
void CardsActivity::updateM3() {
    if (!m_headFont) {
        m_headFont = true;
        m_fHead.load(app().gpu(), app().renderer(), std::string(kAssets) + "fonts/Inter-700.ttf", 40);
    }
    nxui::Color target = kAccents[std::clamp(m_settings.accent, 0, kAccentCount - 1)].color;
    if (const Game* g = current()) {
        auto art = m_art.find(g->id);
        auto th = m_thumbs.find(g->id);
        if (art != m_art.end() && art->second.seed.a > 0.f) target = art->second.seed;
        else if (th != m_thumbs.end() && th->second.seed.a > 0.f) target = th->second.seed;
    }
    m_m3Dt = std::clamp(m_time - m_m3Time, 0.f, 0.1f);
    m_m3Time = m_time;
    const float k = m_m3Seed.a <= 0.f || !m_settings.motion ? 1.f : 1.f - std::exp(-m_m3Dt * 5.f);
    m_m3Seed = nxui::Color(m_m3Seed.r + (target.r - m_m3Seed.r) * k, m_m3Seed.g + (target.g - m_m3Seed.g) * k,
                           m_m3Seed.b + (target.b - m_m3Seed.b) * k, 1.f);
    // The rail opening out (or back).
    const float want = m_railWant ? 1.f : 0.f;
    m_railOpen += (want - m_railOpen) * (m_settings.motion ? 1.f - std::exp(-m_m3Dt * 12.f) : 1.f);
    if (std::abs(want - m_railOpen) < 0.002f) m_railOpen = want;
    float h, s, l;
    toHsl(m_m3Seed, h, s, l);
    // The game's colour, clearly: a pale cover's hue is made strong enough to read as its own.
    const float p = s < 0.08f ? s : std::clamp(s * 1.25f, 0.45f, 0.9f), n = std::min(1.f, s / 0.6f);
    M3Colors& c = m_m3;
    c.primary = hsl(h, p, 0.84f);
    c.onPrimary = hsl(h, p, 0.17f);
    c.primaryC = hsl(h, p * 0.8f, 0.52f);
    c.onPrimaryC = hsl(h, p * 0.4f, 0.98f);
    c.secondaryC = hsl(h, 0.26f * n, 0.31f);
    c.onSecondaryC = hsl(h, 0.8f * n, 0.92f);
    c.tertiaryC = hsl(h + 0.28f, 0.42f * n, 0.39f);
    c.onTertiaryC = hsl(h + 0.28f, 0.9f * n, 0.92f);
    c.surface = hsl(h, 0.21f * n, 0.075f);
    c.surfaceC = hsl(h, 0.19f * n, 0.135f);
    c.surfaceHigh = hsl(h, 0.16f * n, 0.18f);
    c.onSurface = hsl(h, 0.26f * n, 0.92f);
    c.onSurfaceVar = hsl(h, 0.17f * n, 0.80f);
    c.outline = hsl(h, 0.09f * n, 0.59f);
    c.shadowDark = hsl(h, 0.12f * n, 0.09f);
    c.shadowLight = hsl(h, 0.08f * n, 0.25f);
    if (soft()) { // Soft (dark): one surface for everything, raised or pressed in; the game's colour for what's on
        const nxui::Color face = hsl(h, 0.10f * n, 0.165f);
        c.surface = c.surfaceC = c.surfaceHigh = c.secondaryC = c.tertiaryC = face;
        c.onSecondaryC = c.onSurfaceVar;
        c.primary = hsl(h, p, 0.70f);
        c.onPrimary = hsl(h, p, 0.12f);
        c.primaryC = hsl(h, p, 0.55f);
        c.onPrimaryC = nxui::Color(1.f, 1.f, 1.f, 1.f);
        c.shadowDark = hsl(h, 0.14f * n, 0.085f);
        c.shadowLight = hsl(h, 0.08f * n, 0.245f);
    }
    if (snow()) { // Snow: no game colour, no accent; near-black, soft greys, white for what's on
        const nxui::Color white(0.961f, 0.961f, 0.969f, 1.f), ink(0.067f, 0.067f, 0.067f, 1.f);
        c.primary = c.primaryC = c.tertiaryC = white;
        c.onPrimary = c.onPrimaryC = c.onTertiaryC = ink;
        c.surface = nxui::Color(0.055f, 0.055f, 0.063f, 1.f);       // #0e0e10
        c.surfaceC = nxui::Color(0.106f, 0.106f, 0.118f, 1.f);      // #1b1b1e
        c.surfaceHigh = nxui::Color(0.122f, 0.122f, 0.133f, 1.f);   // #1f1f22
        c.secondaryC = nxui::Color(0.165f, 0.165f, 0.180f, 1.f);    // #2a2a2e
        c.onSecondaryC = c.onSurface = white;
        c.onSurfaceVar = nxui::Color(0.557f, 0.557f, 0.576f, 1.f);  // #8e8e93
        c.outline = nxui::Color(0.227f, 0.227f, 0.243f, 1.f);
        c.shadowDark = nxui::Color(0.f, 0.f, 0.f, 1.f);
        c.shadowLight = c.secondaryC;
    }
}

// Soft's surfaces: lifted by a dark shadow below-right and a light one above-left (a few wider,
// fainter layers each, for softness), or pressed in: dark along the top-left inside edge, light
// along the bottom-right. Material 3: a plain shape.
void CardsActivity::softSurface(nxui::Renderer& r, const nxui::Rect& b, float radius, const nxui::Color& face, float a,
                                bool pressed) {
    if (!soft()) {
        r.drawRoundedRect(b, face.withAlpha(a), radius);
        return;
    }
    const M3Colors& c = m_m3;
    if (pressed) {
        r.drawRoundedRect(b, c.shadowLight.withAlpha(a), radius);
        r.drawRoundedRect({b.x, b.y, b.width - 2.f, b.height - 2.f}, c.shadowDark.withAlpha(a), radius);
        r.drawRoundedRect({b.x + 4.f, b.y + 4.f, b.width - 5.f, b.height - 5.f}, mixed(face, c.shadowDark, 0.25f).withAlpha(a),
                          std::max(0.f, radius - 2.f));
        return;
    }
    for (int k = 4; k >= 1; --k) {
        const float s = 2.5f * static_cast<float>(k), o = 4.f + static_cast<float>(k);
        r.drawRoundedRect({b.x + o - s, b.y + o - s, b.width + 2.f * s, b.height + 2.f * s}, c.shadowDark.withAlpha(0.2f * a),
                          radius + s);
        r.drawRoundedRect({b.x - o - s, b.y - o - s, b.width + 2.f * s, b.height + 2.f * s}, c.shadowLight.withAlpha(0.12f * a),
                          radius + s);
    }
    r.drawRoundedRect(b, face.withAlpha(a), radius);
}

// The panel's buttons, left to right, as activateBottom numbers them: Play, (Material 3: the
// Album), +, the page button, and the panel button (Settings > Home > Panel button).
std::vector<int> CardsActivity::bottomSlots() const {
    std::vector<int> slots{0};
    if (m3()) slots.push_back(4);
    slots.push_back(1);
    slots.push_back(2);
#ifdef SWITCHU_MENU
    if (!m_settings.panelApp.empty()) slots.push_back(3); // (Nothing: no button)
#else
    slots.push_back(3);
#endif
    return slots;
}

// The rail, top to bottom: the three bars, Discord, your pages (not the hidden ones), music, power,
// Settings. Opened out it also has the rest of the old menu: News, Users, Pages, Quick, Updates.
std::vector<CardsActivity::RailEntry> CardsActivity::railEntries(bool expanded) const {
    std::vector<RailEntry> list{{kRailTop, kTopMenu}, {kRailTop, kTopDiscord}};
    for (int p = 0; p < pageCount(); ++p)
        if (!pageHidden(m_settings.pageOrder[(size_t)p])) list.push_back({kRailPage, m_settings.pageOrder[(size_t)p]});
    if (expanded) {
#ifdef SWITCHU_MENU
        list.push_back({kRailExtra, kXNews});
#endif
        for (int x : {kXSearch, kXAchievements, kXUsers, kXPages, kXQuick, kXUpdates}) list.push_back({kRailExtra, x});
    }
    list.push_back({kRailTop, kTopMusic});
    list.push_back({kRailTop, kTopPower});
    list.push_back({kRailTop, kTopGear});
#ifndef SWITCHU_MENU
    if (expanded) list.push_back({kRailExtra, kXClose});
#endif
    return list;
}

// Opens the rail out (or back); what was chosen on it stays chosen.
void CardsActivity::setRail(bool open) {
    if (open == m_railWant) return;
    const std::vector<RailEntry> from = railEntries(m_railWant), to = railEntries(open);
    const RailEntry at = m_railSel >= 0 && m_railSel < static_cast<int>(from.size()) ? from[(size_t)m_railSel]
                                                                                      : RailEntry{kRailTop, kTopMenu};
    m_railWant = open;
    m_railSel = 0;
    for (size_t i = 0; i < to.size(); ++i)
        if (to[i].kind == at.kind && to[i].value == at.value) m_railSel = static_cast<int>(i);
    if (open) {
        m_zone = Zone::Top;
        m_onRail = true;
    }
    if (!m_settings.motion) m_railOpen = open ? 1.f : 0.f;
    m_audio.play(open ? "show_modal" : "hide_modal");
}

// Onto the rail, at the page you're on.
void CardsActivity::toRail() {
    const std::vector<RailEntry> list = railEntries(m_railWant);
    m_railSel = 0;
    for (size_t i = 0; i < list.size(); ++i)
        if (list[i].kind == kRailPage && list[i].value == m_page) m_railSel = static_cast<int>(i);
    m_zone = Zone::Top;
    m_onRail = true;
    m_audio.play("navigation");
}

void CardsActivity::activateRail(RailEntry e) {
    if (e.kind == kRailTop && e.value == kTopMenu) { // the three bars: the rail opens out (and back)
        setRail(!m_railWant);
        return;
    }
    setRail(false);
    if (e.kind == kRailTop) {
        activateTop(e.value);
    } else if (e.kind == kRailPage) {
        goToPage(e.value, 0);
        toRail(); // (still on the rail: up and down go on through the pages)
    } else {
        m_audio.play("activation");
        switch (e.value) {
#ifdef SWITCHU_MENU
            case kXNews: openNews(); break;
#endif
            case kXUsers: openUsers(); break;
            case kXPages: openPagePicker(); break;
            case kXQuick: openQuick(); break;
            case kXUpdates: openHomebrewUpdates(); break;
            case kXAchievements: openTrophies(); break;
            case kXSearch: openSearch(); break;
#ifndef SWITCHU_MENU
            case kXClose:
                m_settings.save();
                app().requestExit();
                break;
#endif
            default: break;
        }
    }
}

// The d-pad, Material 3's way. The rail: up and down; right (or B) to the cards. The header (the
// chips, you, Nextendo, the bell): left and right; down to the cards. The cards: up to the header,
// down to the panel, left from the first card onto the rail. The panel: left from Play onto the rail.
void CardsActivity::navigateM3(int move, bool fresh, bool up, bool down, bool a, bool b) {
    auto nav = [this]() { m_audio.play("navigation"); };
    if (m_railWant && !(m_zone == Zone::Top && m_onRail)) { // opened out: it keeps the focus
        m_zone = Zone::Top;
        m_onRail = true;
    }
    if (m_zone == Zone::Top && m_onRail) {
        const std::vector<RailEntry> list = railEntries(m_railWant);
        const int n = static_cast<int>(list.size());
        m_railSel = std::clamp(m_railSel, 0, n - 1);
        if (up && m_railSel > 0) {
            --m_railSel;
            nav();
        }
        if (down && m_railSel < n - 1) {
            ++m_railSel;
            nav();
        }
        if (b || (move > 0 && fresh)) {
            if (m_railWant) {
                setRail(false);
            } else {
                m_zone = Zone::Cards;
                nav();
            }
        } else if (a) {
            activateRail(list[(size_t)m_railSel]);
        }
        return;
    }
    if (m_zone == Zone::Top) {
        std::vector<int> items{kTopSort, kTopUser};
        if (m_settings.players) items.push_back(kTopPlayers);
        items.push_back(kTopBell);
        int at = static_cast<int>(std::find(items.begin(), items.end(), m_topSel) - items.begin());
        if (at >= static_cast<int>(items.size())) at = 0;
        m_topSel = items[(size_t)at];
        if (move < 0 && at == 0) {
            if (fresh) toRail();
            return;
        }
        if (move) {
            const int next = std::clamp(at + move, 0, static_cast<int>(items.size()) - 1);
            if (next != at) nav();
            m_topSel = items[(size_t)next];
        }
        if (down || b) {
            m_zone = Zone::Cards;
            nav();
        } else if (a) {
            activateTop(m_topSel);
        }
        return;
    }
    if (m_zone == Zone::Cards) {
        if (move < 0 && sel() == 0) {
            if (fresh) toRail();
            return;
        }
        if (move) select(sel() + move);
        if (up) {
            m_zone = Zone::Top;
            m_onRail = false;
            if (m_topSel != kTopUser && m_topSel != kTopPlayers && m_topSel != kTopBell) m_topSel = kTopSort;
            nav();
        } else if (down) {
            m_zone = Zone::Bottom;
            nav();
        } else if (a) {
            press(1, sel());
            play();
        }
        return;
    }
    const std::vector<int> slots = bottomSlots();
    int at = static_cast<int>(std::find(slots.begin(), slots.end(), m_bottomSel) - slots.begin());
    if (at >= static_cast<int>(slots.size())) at = 0;
    m_bottomSel = slots[(size_t)at];
    if (move < 0 && at == 0) {
        if (fresh) toRail();
        return;
    }
    if (move) {
        const int next = std::clamp(at + move, 0, static_cast<int>(slots.size()) - 1);
        if (next != at) nav();
        m_bottomSel = slots[(size_t)next];
    }
    if (up || b) {
        m_zone = Zone::Cards;
        nav();
    } else if (a) {
        activateBottom(m_bottomSel);
    }
}

// The rail on the left. Narrow: icons (the pages named under theirs). Opened out (the three bars):
// wider, everything named beside its icon, and the rest of the old menu in it; each entry slides
// from one place to the other. The page you're on sits on a pill of the game's colour, which
// slides to a new page. Chosen, an entry's own shape gets a ring.
void CardsActivity::drawRailM3(nxui::Renderer& r, float a) {
    m_railHit.clear();
    if (a <= 0.001f) return;
    const M3Colors& c = m_m3;
    const float e = easeInOut(m_railOpen);
    const bool focus = m_zone == Zone::Top && m_onRail && !m_moving;
    const float ring = 0.8f + 0.2f * std::sin(m_decoTime * 5.f);
    const float spin = m_settings.motion ? m_decoTime * 0.25f : 0.f;
    auto pressedOf = [this](int index) {
        return m_pressZone == 0 && m_pressIndex == index ? std::sin(clamp01(m_pressT) * 3.14159f) : 0.f;
    };
    if (e > 0.001f) r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, 0.45f * e * a));
    const nxui::Rect rail{16.f - 24.f * (1.f - a), 16.f, 84.f + 188.f * e, 688.f};
    softSurface(r, rail, 42.f, c.surfaceC, (0.9f + 0.08f * e) * a);
    const float cx = rail.x + 42.f;

    const std::vector<RailEntry> small = railEntries(false), big = railEntries(true);
    const std::vector<RailEntry>& now = m_railWant ? big : small;
    auto same = [](const RailEntry& x, const RailEntry& y) { return x.kind == y.kind && x.value == y.value; };
    auto indexIn = [&](const std::vector<RailEntry>& list, const RailEntry& en) {
        for (size_t i = 0; i < list.size(); ++i)
            if (same(list[i], en)) return static_cast<int>(i);
        return -1;
    };
    const RailEntry* chosen = focus && m_railSel >= 0 && m_railSel < static_cast<int>(now.size()) ? &now[(size_t)m_railSel] : nullptr;
    // Narrow: fixed places, the pages spread between Discord and music. Opened out: a list.
    int pages = 0;
    for (const RailEntry& en : small) pages += en.kind == kRailPage ? 1 : 0;
    const float pitch = pages ? std::min(64.f, (540.f - 168.f) / static_cast<float>(pages)) : 0.f;
    auto smallY = [&](int i) {
        const RailEntry& en = small[(size_t)i];
        if (en.kind == kRailPage) return 168.f + pitch * static_cast<float>(i - 2) + 16.f;
        return en.value == kTopMenu ? 52.f : en.value == kTopDiscord ? 110.f : en.value == kTopMusic ? 572.f
             : en.value == kTopPower ? 624.f : 676.f;
    };
    const float rh = std::min(46.f, (692.f - 150.f) / static_cast<float>(std::max<size_t>(1, big.size() - 2)));
    auto bigY = [&](int i) { return i == 0 ? 52.f : i == 1 ? 110.f : 150.f + rh * static_cast<float>(i - 2) + rh * 0.5f; };
    struct Spot {
        RailEntry en;
        float y, alpha;
        nxui::Rect pill; // the shape it's chosen (and, a page, shown as where you are) in
    };
    std::vector<Spot> spots;
    std::vector<float> pageYs;
    for (int i = 0; i < static_cast<int>(big.size()); ++i) {
        const int j = indexIn(small, big[(size_t)i]);
        const float y = j >= 0 ? smallY(j) + (bigY(i) - smallY(j)) * e : bigY(i);
        const nxui::Rect narrow{cx - 28.f, y - 16.f, 56.f, 32.f};
        const nxui::Rect wide{rail.x + 8.f, y - (rh - 6.f) * 0.5f, 256.f, rh - 6.f};
        spots.push_back({big[(size_t)i], y, j >= 0 ? 1.f : e, lerpRect(narrow, wide, e)});
        if (big[(size_t)i].kind == kRailPage) pageYs.push_back(y);
    }
    // The page pill: its place among the pages eases to the page you're on.
    float here = 0.f;
    for (int i = 0, at = 0; i < static_cast<int>(small.size()); ++i)
        if (small[(size_t)i].kind == kRailPage) {
            if (small[(size_t)i].value == m_page) here = static_cast<float>(at);
            ++at;
        }
    m_m3Pill = m_m3Pill < 0.f || !m_settings.motion ? here : m_m3Pill + (here - m_m3Pill) * (1.f - std::exp(-m_m3Dt * 14.f));
    float pillY = -1000.f;
    if (!pageYs.empty()) {
        const float at = std::clamp(m_m3Pill, 0.f, static_cast<float>(pageYs.size() - 1));
        const size_t lo = static_cast<size_t>(at), hi = std::min(lo + 1, pageYs.size() - 1);
        pillY = pageYs[lo] + (pageYs[hi] - pageYs[lo]) * (at - static_cast<float>(lo));
        const nxui::Rect narrow{cx - 28.f, pillY - 16.f, 56.f, 32.f};
        const nxui::Rect wide{rail.x + 8.f, pillY - (rh - 6.f) * 0.5f, 256.f, rh - 6.f};
        const nxui::Rect fill = lerpRect(narrow, wide, e);
        if (soft()) softSurface(r, fill, fill.height * 0.5f, c.surface, a, true); // (Soft: pressed in)
        else r.drawRoundedRect(fill, c.primaryC.withAlpha(a), fill.height * 0.5f);
    }

    for (const Spot& s : spots) {
        if (s.alpha <= 0.01f) continue;
        const float al = s.alpha * a;
        const int at = indexIn(now, s.en);
        const bool isChosen = chosen && same(*chosen, s.en);
        if (s.en.kind == kRailTop && s.en.value == kTopMenu) {
            const nxui::Rect pill{cx - 28.f, s.y - 20.f, 56.f, 40.f};
            if (isChosen) {
                r.drawRoundedRect(pill, c.onSurface.withAlpha(0.10f * al), 20.f);
                ringRect(r, pill, 20.f, c.primary.withAlpha(ring * al));
            }
            icon(r, "menu", cx, s.y, 28.f, c.onSurfaceVar.withAlpha(al));
            if (at >= 0) m_railHit.push_back({at, {pill.x - 6.f, pill.y - 6.f, pill.width + 12.f, pill.height + 12.f}});
            continue;
        }
        if (s.en.kind == kRailTop && s.en.value == kTopDiscord) { // the big button: a slowly turning "sunny" shape
            const float fs = 1.f - 0.1f * pressedOf(kTopDiscord);
            drawBumpy(r, cx, s.y, 31.f * fs, 8, 0.09f, c.primaryC.withAlpha(al), spin);
            icon(r, "discord", cx, s.y, 34.f * fs, c.onPrimaryC.withAlpha(al));
            if (isChosen) ringBumpy(r, cx, s.y, 31.f * fs, 8, 0.09f, spin, c.primary.withAlpha(ring * al));
            if (e > 0.01f) textMid(r, m_fPill, "Discord", cx + 46.f, s.y, c.onSurface.withAlpha(e * al));
#ifdef SWITCHU_MENU
            const int dms = m_discord.started() ? m_discord.unreadDms() : 0;
            if (dms > 0) {
                const std::string n = dms > 99 ? "99+" : std::to_string(dms);
                const float bw = std::max(22.f, measured(m_fBadge, n).x + 12.f);
                const nxui::Rect badge{cx + 10.f, s.y - 36.f, bw, 22.f};
                r.drawRoundedRect(badge, kM3Error.withAlpha(al), 11.f);
                textMid(r, m_fBadge, n, badge.x + (bw - measured(m_fBadge, n).x) * 0.5f, badge.y + 11.f, kM3OnError.withAlpha(al));
            }
#endif
            if (at >= 0) m_railHit.push_back({at, {cx - 36.f, s.y - 36.f, 72.f + 150.f * e, 72.f}});
            continue;
        }
        const char* glyph = "folder";
        std::string name;
        if (s.en.kind == kRailPage) {
            const int page = s.en.value;
            glyph = page == kGames ? "pad" : page == kHomebrew ? "cube" : page == kNintendo ? "store" : page == kMedia ? "playc" : "folder";
            name = pageName(page);
        } else if (s.en.kind == kRailTop) {
            glyph = s.en.value == kTopMusic ? "music" : s.en.value == kTopPower ? "power" : "gear";
            name = s.en.value == kTopMusic ? "Music" : s.en.value == kTopPower ? "Power" : "Settings";
        } else {
            static const char* const kGlyphs[] = {"news", "friends", "copy", "sun", "download", "home", "trophy", "search"};
            static const char* const kNames[] = {"News", "Users", "Pages", "Quick", "Updates", "Close", "Achievements", "Search"};
            glyph = kGlyphs[std::clamp(s.en.value, 0, 7)];
            name = kNames[std::clamp(s.en.value, 0, 7)];
        }
        // How much of the page pill is under it (it slides across the pages between).
        const float under = s.en.kind == kRailPage ? clamp01(1.f - std::abs(pillY - s.y) / 30.f) : 0.f;
        const nxui::Color onPill = soft() ? c.primary : c.onPrimaryC;
        if (isChosen) {
            if (under < 0.5f) r.drawRoundedRect(s.pill, c.onSurface.withAlpha(0.10f * al), s.pill.height * 0.5f);
            ringRect(r, s.pill, s.pill.height * 0.5f, c.primary.withAlpha(ring * al));
        }
        const float pressed = s.en.kind == kRailTop ? pressedOf(s.en.value) : 0.f;
        const float ix = cx + (s.pill.x + 26.f - cx) * e;
        icon(r, glyph, ix, s.y, (s.en.kind == kRailPage ? 22.f : 26.f) * (1.f - 0.1f * pressed),
             mixed(c.onSurfaceVar, onPill, under).withAlpha(al));
        if (s.en.kind == kRailTop && s.en.value == kTopMusic && m_settings.music) { // playing: a little level meter
            for (int i = 0; i < 3; ++i) {
                const float hgt = 3.f + 5.f * (0.5f + 0.5f * std::sin(m_decoTime * (5.f + i * 1.7f) + i));
                r.drawRect({ix - 8.f + i * 6.f, s.y + 22.f - hgt, 3.f, hgt}, c.primary.withAlpha(0.9f * al));
            }
        }
        if (e < 0.99f && s.en.kind == kRailPage && pitch >= 54.f) { // narrow: the page's name under its icon
            const std::string shown = fit(m_fBadge, name, 76.f, 0.8f);
            textMid(r, m_fBadge, shown, cx - measured(m_fBadge, shown).x * 0.4f, s.y + 28.f,
                    mixed(c.onSurfaceVar, c.onSurface, under).withAlpha((1.f - e) * al), 0.8f);
        }
        if (e > 0.01f) { // opened out: beside it
            const float tx = ix + 30.f;
            const std::string shown = fit(m_fPill, name, rail.x + rail.width - 20.f - tx, 0.9f);
            textMid(r, m_fPill, shown, tx, s.y, mixed(c.onSurface, onPill, under).withAlpha(e * al), 0.9f);
        }
        if (at >= 0)
            m_railHit.push_back({at, {s.pill.x - 4.f, s.pill.y - 6.f, s.pill.width + 8.f, s.pill.height + 12.f}});
    }
}

// The header, Material 3's way: the page's name big, the status as one connected button group
// (you and the time, Nextendo, the bell, battery, free space, temperature) and the sort modes as
// chips. Where each was drawn is kept for touch; chosen, a ring follows its shape.
void CardsActivity::drawTopBarM3(nxui::Renderer& r, float a) {
    for (nxui::Rect& hit : m_topHit) hit = {};
    for (nxui::Rect& hit : m_chipHit) hit = {};
    if (a <= 0.001f) return;
    const M3Colors& c = m_m3;
    const bool top = m_zone == Zone::Top && !m_onRail && !m_moving;
    const float ring = 0.8f + 0.2f * std::sin(m_decoTime * 5.f);
    const float spin = m_settings.motion ? m_decoTime * 0.25f : 0.f;
    auto pressedOf = [this](int index) {
        return m_pressZone == 0 && m_pressIndex == index ? std::sin(clamp01(m_pressT) * 3.14159f) : 0.f;
    };
    const float drop = 18.f * (1.f - a); // (coming in: from a little above, as the bar does)

    // The status: one connected button group, right-aligned.
    const float gy = 22.f - drop, gh = 52.f, gcy = gy + gh * 0.5f, pad = 16.f, face = 34.f;
    const bool showFree = m_settings.showFree && !m_free.empty();
    const bool showTemp = m_settings.showTemp && m_temp >= 0;
    const std::string players = m_playersTotal < 0 ? "?" : std::to_string(m_playersTotal);
    const std::string unread = m_unread > 99 ? "99+" : std::to_string(m_unread);
    const std::string temp = showTemp ? std::to_string(m_temp) + "\xC2\xB0" : std::string();
    const float w[6] = { // you and the time, Nextendo, the bell, battery, free space, temperature (0: not shown)
        10.f + face + 12.f + measured(m_fPill, m_clock).x + pad,
        m_settings.players ? pad + 26.f + 6.f + measured(m_fPill, players).x + pad : 0.f,
        pad + 26.f + (m_unread > 0 ? 8.f + measured(m_fPill, unread).x : 0.f) + pad,
        pad + (m_charging ? 18.f : 0.f) + measured(m_fPill, m_battery).x + pad,
        showFree ? pad + 22.f + 6.f + measured(m_fPill, m_free).x + pad : 0.f,
        showTemp ? pad + 24.f + measured(m_fPill, temp).x + pad : 0.f,
    };
    int count = 0, last = 0;
    float total = 0.f;
    for (int i = 0; i < 6; ++i)
        if (w[i] > 0.f) {
            total += w[i];
            ++count;
            last = i;
        }
    total += 4.f * static_cast<float>(count - 1);
    const float groupLeft = kM3Right - total;
    float x = groupLeft;
    if (soft()) softSurface(r, {groupLeft, gy, total, gh}, gh * 0.5f, c.surfaceHigh, a); // (raised as one)
    for (int i = 0, nth = 0; i < 6; ++i) {
        if (w[i] <= 0.f) continue;
        const nxui::Rect seg{x, gy, w[i], gh};
        const bool first = nth++ == 0;
        x += w[i] + 4.f;
        drawSegment(r, seg, c.surfaceHigh.withAlpha(0.95f * a), first, i == last, 12.f);
        // A button (for touch), and chosen: a ring along its shape.
        auto place = [&](int item) {
            m_topHit[item] = seg;
            if (top && m_topSel == item) ringSegment(r, seg, first, i == last, 12.f, c.primary.withAlpha(ring * a));
        };
        const nxui::Color ink = c.onSurfaceVar.withAlpha(a);
        switch (i) {
            case 0: { // you (in a "cookie" frame; a dot: online), the time
                const float fx = seg.x + 10.f + face * 0.5f, ps = 1.f - 0.1f * pressedOf(kTopUser);
                drawBumpy(r, fx, gcy, (face * 0.5f + 4.f) * ps, 9, 0.08f, c.primary.withAlpha(a), -spin);
                const float f = face * ps;
                if (m_avatar && m_avatar->valid())
                    r.drawTextureRounded(m_avatar.get(), {fx - f * 0.5f, gcy - f * 0.5f, f, f}, f * 0.5f, kWhite.withAlpha(a));
                else r.drawCircle({fx, gcy}, f * 0.5f, c.secondaryC.withAlpha(a), 32);
                r.drawCircle({fx + 13.f, gcy + 13.f}, 6.5f, c.surfaceHigh.withAlpha(a), 16);
                r.drawCircle({fx + 13.f, gcy + 13.f}, 4.5f, (m_online ? kGreen : c.outline).withAlpha(a), 16);
                textMid(r, m_fPill, m_clock, seg.x + 10.f + face + 12.f, gcy, c.onSurface.withAlpha(a));
                place(kTopUser);
                break;
            }
            case 1:
                icon(r, "friends", seg.x + pad + 13.f, gcy, 26.f * (1.f - 0.1f * pressedOf(kTopPlayers)), ink);
                textMid(r, m_fPill, players, seg.x + pad + 32.f, gcy, ink);
                place(kTopPlayers);
                break;
            case 2:
                icon(r, "bell", seg.x + pad + 13.f, gcy, 26.f * (1.f - 0.1f * pressedOf(kTopBell)),
                     (m_unread > 0 ? c.primary : c.onSurfaceVar).withAlpha(a));
                if (m_unread > 0) textMid(r, m_fPill, unread, seg.x + pad + 34.f, gcy, c.onSurface.withAlpha(a));
                place(kTopBell);
                break;
            case 3: {
                float bx = seg.x + pad;
                if (m_charging) {
                    switchu::battery_drawing::drawLightningBolt(r, {bx - 3.f, gcy - 11.f, 22.f, 22.f}, kGreen.withAlpha(a),
                                                                nxui::Color(0.f, 0.f, 0.f, 0.25f * a), 0.f);
                    bx += 18.f;
                }
                textMid(r, m_fPill, m_battery, bx, gcy, ink);
                break;
            }
            case 4:
                icon(r, "sdcard", seg.x + pad + 11.f, gcy, 22.f, ink);
                textMid(r, m_fPill, m_free, seg.x + pad + 28.f, gcy, ink);
                break;
            case 5: { // red and pulsing when hot
                const bool hot = m_temp >= 60, warm = m_temp >= 48;
                const float pulse = hot && m_settings.motion ? 0.55f + 0.45f * std::sin(m_decoTime * 6.f) : 1.f;
                const nxui::Color tone = hot ? kRed : warm ? nxui::Color(1.f, 0.72f, 0.3f, 1.f) : c.onSurfaceVar;
                icon(r, "thermo", seg.x + pad + 11.f, gcy, 22.f, tone.withAlpha(a * pulse));
                textMid(r, m_fPill, temp, seg.x + pad + 24.f, gcy, tone.withAlpha(a));
                break;
            }
            default: break;
        }
    }

    // The page's name, big, and how many are on it.
    const float room = groupLeft - 24.f - kM3Left;
    const std::string title = pageName(m_page);
    const float ts = fitScale(m_fHead, title, room, 0.6f);
    const std::string shown = fit(m_fHead, title, room, ts);
    const int n = static_cast<int>(games().size());
    const bool apps = m_page == kHomebrew || m_page == kNintendo || m_page == kMedia;
    const std::string sub = n == 1 ? tr(apps ? "1 app" : "1 game") : trf(apps ? "{n} apps" : "{n} games", {std::to_string(n)});
    // (Halo: in the middle of the screen, or of the room left of the status when that's nearer)
    auto middle = [&](float w) { return halo() ? std::max(kM3Left, std::min(640.f - w * 0.5f, groupLeft - 24.f - w)) : kM3Left; };
    textMid(r, m_fHead, shown, middle(measured(m_fHead, shown).x * ts), 44.f - drop, c.onSurface.withAlpha(a), ts);
    textMid(r, m_fBody, sub, middle(measured(m_fBody, sub).x) + 2.f, 80.f - drop, c.onSurfaceVar.withAlpha(a));

    // The chips: the sort modes (the Games page); elsewhere the sort button goes to the next page.
    const float chipY = 98.f - drop, chipH = 36.f;
    auto chipW = [&](const std::string& label) { return 14.f + 20.f + 8.f + measured(m_fPill, label).x * 0.9f + 18.f; };
    auto chip = [&](int index, float cx0, const std::string& label, const char* glyph, bool on, bool focus) {
        const float cw = chipW(label);
        const nxui::Rect box{cx0, chipY, cw, chipH};
        if (soft()) softSurface(r, box, chipH * 0.5f, c.surfaceC, a, on); // (Soft: pressed in when on)
        else r.drawRoundedRect(box, on ? c.primary.withAlpha(a) : c.surfaceC.withAlpha(0.9f * a), chipH * 0.5f);
        const nxui::Color ink = (on ? (soft() ? c.primary : c.onPrimary) : c.onSurfaceVar).withAlpha(a);
        icon(r, glyph, cx0 + 24.f, chipY + chipH * 0.5f, 20.f, ink);
        textMid(r, m_fPill, label, cx0 + 42.f, chipY + chipH * 0.5f, ink, 0.9f);
        m_chipHit[index] = box;
        if (focus && top && m_topSel == kTopSort) ringRect(r, box, chipH * 0.5f, c.primary.withAlpha(ring * a));
        return cw;
    };
    if (m_page == kGames) {
        static const char* const kSortGlyphs[] = {"history", "az", "trend", "order"}; // (as kSortNames)
        float cx0 = kM3Left;
        if (halo()) { // the row of chips in the middle
            float all = 8.f * 3.f;
            for (int i = 0; i < 4; ++i) all += chipW(tr(kSortNames[kSortCycle[i]]));
            cx0 = 640.f - all * 0.5f;
        }
        for (int i = 0; i < 4; ++i) {
            const int sort = kSortCycle[i];
            const bool on = sort == m_settings.sort;
            cx0 += chip(i, cx0, tr(kSortNames[sort]), on ? "check" : kSortGlyphs[sort], on, on) + 8.f;
        }
    } else {
        int pos = pagePos(m_page);
        for (int i = 0; i < pageCount(); ++i) { // the next page shown (as switchPage)
            pos = (pos + 1) % pageCount();
            if (!pageHidden(m_settings.pageOrder[(size_t)pos])) break;
        }
        const std::string next = pageName(m_settings.pageOrder[(size_t)pos]);
        chip(0, halo() ? 640.f - chipW(next) * 0.5f : kM3Left, next, "next", false, true);
    }
}

// The panel, Material 3's way: a round sheet; the game's title picture (or its icon), its name
// big, what's known about it, and its buttons as one connected group (bottomSlots).
void CardsActivity::drawPanelM3(nxui::Renderer& r, float a) {
    for (nxui::Rect& hit : m_bottomHit) hit = {};
    if (a <= 0.001f) return;
    const M3Colors& c = m_m3;
    const nxui::Rect panel{kPanel.x, kPanel.y + 40.f * (1.f - a), kPanel.width, kPanel.height};
    softSurface(r, panel, kPanelRadius, c.surfaceHigh, 0.94f * a);
    const Game* gp = current();
    if (!gp) return;
    const Game& g = *gp;
    const bool running = isRunning(g.id);
    // Its details fade and slide in when the chosen game changes.
    const float d = easeOut(m_detailIn);
    const float da = a * d, dx = 14.f * (1.f - d);
    const float cy = panel.y + panel.height * 0.5f;

    // The buttons, on the right: Play big, then the rest square.
    const bool bottom = m_zone == Zone::Bottom;
    const float ring = 0.8f + 0.2f * std::sin(m_decoTime * 5.f);
    const std::vector<int> slots = bottomSlots();
    const float bh = 76.f, playW = 188.f, sq = 76.f, gap = soft() ? 14.f : 4.f;
    const float left = panel.x + panel.width - 24.f - playW - static_cast<float>(slots.size() - 1) * (sq + gap);
    float x = left;
    for (size_t i = 0; i < slots.size(); ++i) {
        const int slot = slots[i];
        const float w = slot == 0 ? playW : sq;
        const nxui::Rect box{x, cy - bh * 0.5f, w, bh};
        x += w + gap;
        m_bottomHit[slot] = box;
        const float pressed = m_pressZone == 2 && m_pressIndex == slot ? std::sin(clamp01(m_pressT) * 3.14159f) : 0.f;
        const nxui::Rect b = scaled(box, 1.f - 0.06f * pressed);
        const bool first = i == 0, lastOne = i + 1 == slots.size();
        const float round = slot == 0 ? bh * 0.5f : 24.f; // (Soft: each button raised on its own)
        if (soft()) softSurface(r, b, round, slot == 0 ? c.primaryC : c.secondaryC, a);
        else drawSegment(r, b, (slot == 0 ? c.primaryC : c.secondaryC).withAlpha(a), first, lastOne, 16.f);
        if (bottom && m_bottomSel == slot) {
            if (soft()) ringRect(r, b, round, c.primary.withAlpha(ring * a));
            else ringSegment(r, b, first, lastOne, 16.f, c.primary.withAlpha(ring * a));
        }
        const nxui::Color ink = (slot == 0 ? c.onPrimaryC : c.onSecondaryC).withAlpha(a);
        const float bx = b.x + b.width * 0.5f, by = b.y + b.height * 0.5f;
        switch (slot) {
            case 0: {
                const char* word = running ? "Resume" : g.action == "get" ? "Get"
                                 : g.path.empty() && g.action.empty() && !g.homebrew ? "Play" : "Open";
                const float ww = 26.f + 10.f + measured(m_fPlay, word).x;
                icon(r, "play", bx - ww * 0.5f + 13.f, by, 26.f, ink);
                textMid(r, m_fPlay, word, bx - ww * 0.5f + 36.f, by, ink);
                break;
            }
            case 4: icon(r, "photo", bx, by, 32.f, ink); break;
            case 1: icon(r, "dots", bx, by, 32.f, ink); break;
            case 2: icon(r, "grid", bx, by, 30.f, ink); break;
            case 3:
#ifdef SWITCHU_MENU
                if (m_settings.panelApp == "news") {
                    icon(r, "news", bx, by, 32.f, ink);
                } else { // a card's own picture in it
                    const Game* card = panelCard();
                    auto it = card ? m_art.find(card->id) : m_art.end();
                    const nxui::Texture* pic =
                        it != m_art.end() && it->second.icon && it->second.icon->valid() ? it->second.icon.get() : nullptr;
                    if (pic) {
                        r.drawTextureRounded(pic, {bx - 22.f, by - 22.f, 44.f, 44.f}, 12.f, kWhite.withAlpha(a));
                    } else {
                        icon(r, "play", bx, by, 28.f, ink);
                        if (card) wantPanelIcon(*card);
                    }
                }
#else
                icon(r, "home", bx, by, 32.f, ink);
#endif
                break;
            default: break;
        }
    }

    // On the left: its title picture (Settings > Look > Title pictures) or its icon.
    float tx = panel.x + 30.f + dx;
    if (const nxui::Texture* ic = gameIconTexture()) {
        auto art = m_art.find(g.id);
        if (art != m_art.end() && art->second.iconKind == ArtKind::Title) {
            const float aspect = ic->height() > 0 ? static_cast<float>(ic->width()) / static_cast<float>(ic->height()) : 1.f;
            const float h = std::min(120.f, 240.f / std::max(aspect, 0.1f)), w = h * aspect;
            r.drawTexture(ic, {tx, cy - h * 0.5f, w, h}, kWhite.withAlpha(da));
            tx += w + 26.f;
        } else {
            const nxui::Rect box{tx, cy - 52.f, 104.f, 104.f};
            if (!g.action.empty()) r.drawTexture(ic, box, kWhite.withAlpha(da)); // HomeNX's icon as it's drawn
            else r.drawTextureRounded(ic, box, 28.f, kWhite.withAlpha(da));
            tx += box.width + 26.f;
        }
    }
    // The words wait until the panel has landed (see drawPanel).
    if (a < 0.999f) return;
    const float right = left - 24.f;
    const float ts = fitScale(m_fHead, g.name, right - tx, 0.55f);
    textMid(r, m_fHead, fit(m_fHead, g.name, right - tx, ts), tx, cy - 20.f, c.onSurface.withAlpha(da), ts);
    std::vector<std::string> facts;
    if (!g.action.empty()) {
        if (!g.author.empty()) facts.push_back(g.author);
    } else if (g.homebrew && !g.path.empty()) {
        facts.push_back(g.author.empty() ? tr("Homebrew") : trf("Homebrew by {author}", {g.author}));
    } else {
        facts.push_back(playTime(g.playSeconds));
        facts.push_back(running ? tr("Open now: Resume carries on") : lastPlayed(g.lastPlayed));
    }
    if (!g.version.empty()) {
        const std::string vn = versionName(g.version);
        facts.push_back(vn.empty() ? g.version : vn);
    }
    if (const NroUpdate* u = nroUpdate(g)) {
        const std::string to = versionName(u->latest);
        facts.push_back((to.empty() ? tr("Update to the latest version") : trf("Update to {version}", {to})) + " (+)");
    }
    float fx = tx;
    const float fy = cy + 24.f;
    for (size_t i = 0; i < facts.size() && fx < right - 40.f; ++i) {
        if (i) {
            r.drawCircle({fx + 10.f, fy}, 2.5f, c.outline.withAlpha(da), 12);
            fx += 20.f;
        }
        const std::string s = fit(m_fPill, facts[i], right - fx, 0.9f);
        textMid(r, m_fPill, s, fx, fy, c.onSurfaceVar.withAlpha(da), 0.9f);
        fx += measured(m_fPill, s).x * 0.9f;
    }
}

// The power menu, Material 3's way: a round sheet, each choice a round tile with its icon in a
// shape of its own; the chosen one fills with the game's colour (Power Off: the error colours).
void CardsActivity::drawPowerM3(nxui::Renderer& r) {
    const M3Colors& c = m_m3;
    const float a = easeOut(m_powerIn);
    const float ring = 0.8f + 0.2f * std::sin(m_decoTime * 5.f);
    const float spin = m_settings.motion ? m_decoTime * 0.25f : 0.f;
    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, 0.55f * a));
    const nxui::Rect card = scaled(kPowerCard, 0.94f + 0.06f * easeOutBack(m_powerIn));
    softSurface(r, card, 44.f, c.surfaceC, 0.98f * a);
    const float dy = card.y - kPowerCard.y, hy = kPowerCard.y + 44.f + dy;
    drawBumpy(r, kPowerCard.x + 52.f, hy, 22.f, 9, 0.08f, c.primaryC.withAlpha(a), spin);
    icon(r, "power", kPowerCard.x + 52.f, hy, 24.f, c.onPrimaryC.withAlpha(a));
    textMid(r, m_fTitle, "Power", kPowerCard.x + 86.f, hy, c.onSurface.withAlpha(a));
    const std::string hint = "A Choose    B Back";
    textMid(r, m_fBody, hint, kPowerCard.x + kPowerCard.width - 36.f - measured(m_fBody, hint).x, hy, c.onSurfaceVar.withAlpha(a));
    static const int kLobes[4] = {9, 8, 4, 6}; // a cookie, a sun, a clover, a flower
    static const float kDepth[4] = {0.08f, 0.09f, 0.14f, 0.11f};
    const int n = std::min<int>(4, static_cast<int>(m_powerItems.size()));
    for (int i = 0; i < n; ++i) {
        // The chosen one rises a little and fills with the game's colour.
        float& lift = m_powerLift[i];
        const float want = i == m_powerSel ? 1.f : 0.f;
        lift += (want - lift) * (m_settings.motion ? 0.25f : 1.f);
        const PowerLook& look = kPowerLooks[i];
        const float rise = easeOut((m_powerIn - 0.06f * i) / 0.8f); // they rise in, one by one
        nxui::Rect tile = scaled(powerTile(i), 1.f + 0.04f * lift);
        tile.y += dy - 6.f * lift + 30.f * (1.f - rise);
        const float ta = a * rise;
        if (soft()) softSurface(r, tile, 32.f, c.surfaceHigh, ta, lift > 0.5f);
        else r.drawRoundedRect(tile, mixed(c.surfaceHigh, c.primaryC, lift).withAlpha(ta), 32.f);
        if (lift > 0.5f) ringRect(r, tile, 32.f, c.primary.withAlpha(ring * ta));
        const bool off = i == 2;
        const nxui::Color shape = off ? kM3Error : mixed(c.secondaryC, c.primary, lift);
        const nxui::Color glyph = off ? kM3OnError : mixed(c.onSecondaryC, c.onPrimary, lift);
        const float ix = tile.x + tile.width * 0.5f, iy = tile.y + 80.f;
        drawBumpy(r, ix, iy, 40.f + 4.f * lift, kLobes[i], kDepth[i], shape.withAlpha(ta), spin * (0.3f + 0.7f * lift));
        icon(r, look.glyph, ix, iy, 34.f, glyph.withAlpha(ta));
        const nxui::Color ink = mixed(c.onSurface, soft() ? c.primary : c.onPrimaryC, lift);
        const std::string name = look.name;
        textMid(r, m_fLabel, name, tile.x + (tile.width - measured(m_fLabel, name).x) * 0.5f, tile.y + 150.f, ink.withAlpha(ta));
        const std::string about = fit(m_fBody, look.about, tile.width - 20.f, 0.85f);
        textMid(r, m_fBody, about, tile.x + (tile.width - measured(m_fBody, about).x * 0.85f) * 0.5f, tile.y + 180.f,
                ink.withAlpha(0.8f * ta), 0.85f);
    }
}

// One row: a toggle switch, a slider, a choice (< value >), a value, or an action.
void CardsActivity::drawRow(nxui::Renderer& r, MenuItem& item, const nxui::Rect& row, bool chosen, float a, bool wide) {
    const float ring = 0.8f + 0.2f * std::sin(m_decoTime * 5.f);
    if (chosen) {
        r.drawRoundedRect(row, nxui::Color(1.f, 1.f, 1.f, 0.12f * a), 16.f);
        r.drawRoundedRectOutline(row, accent(ring * a), 16.f, 2.f);
    }
    const float cy = row.y + row.height * 0.5f;
    float x = row.x + 18.f;
    if (item.mediaTrack) {
        constexpr float Size = 48.f;
        const nxui::Rect tile{x, cy - Size * 0.5f, Size, Size};
        const nxui::Texture* cover = nullptr;
#ifdef SWITCHU_MENU
        if (const auto found = m_switubeCovers.find(item.coverUrl); found != m_switubeCovers.end())
            cover = found->second.get();
#endif
        if (cover) {
            drawCover(r, cover, tile, 8.f, kWhite.withAlpha(a));
        } else {
            r.drawRoundedRect(tile, nxui::Color(1.f, 1.f, 1.f, 0.10f * a), 8.f);
            icon(r, "music", tile.x + Size * 0.5f, cy, 22.f, kMuted.withAlpha(a));
        }
        x += Size + 16.f;
    } else if (item.picture) {
        const float s = std::min(40.f, row.height - 10.f);
        r.drawTextureRounded(item.picture, {x, cy - s * 0.5f, s, s}, s * 0.5f, kWhite.withAlpha(a));
        x += s + 14.f;
    } else if (item.glyph) { // its icon on a little glass tile
        const float s = std::min(34.f, row.height - 12.f);
        const nxui::Rect tile{x, cy - s * 0.5f, s, s};
        if (m3()) {
            r.drawRoundedRect(tile, (item.danger ? kM3Error : m_m3.secondaryC).withAlpha(a), s * 0.5f);
            icon(r, item.glyph, tile.x + s * 0.5f, cy, s * 0.58f, (item.danger ? kM3OnError : m_m3.onSecondaryC).withAlpha(a));
        } else {
            r.drawRoundedRect(tile, item.danger ? nxui::Color(1.f, 0.27f, 0.25f, 0.85f * a) : nxui::Color(1.f, 1.f, 1.f, 0.12f * a),
                              s * 0.3f);
            icon(r, item.glyph, tile.x + s * 0.5f, cy, s * 0.58f, kWhite.withAlpha(a));
        }
        x += s + 14.f;
    }
    // The control on the right, and the room it leaves for the label.
    const float right = row.x + row.width - 18.f;
    float control = 0.f;
    const nxui::Color blue = m3() ? m_m3.primary.withAlpha(a) : nxui::Color(0.55f, 0.75f, 1.f, a);
    switch (item.kind) {
        case MenuItem::Toggle: {
            const float on = item.level ? item.level() : 0.f;
            if (item.anim < 0.f) item.anim = on;
            item.anim += (on - item.anim) * (m_settings.motion ? 0.3f : 1.f);
            const nxui::Rect track{right - 56.f, cy - 16.f, 56.f, 32.f};
            if (m3()) { // Material 3's switch: off, an outlined track and a small handle; on, filled and a bigger one
                const float t = item.anim;
                r.drawRoundedRect(track, mixed(m_m3.surfaceHigh, m_m3.primary, t).withAlpha(a), 16.f);
                if (t < 0.99f) r.drawRoundedRectOutline(track, m_m3.outline.withAlpha((1.f - t) * a), 16.f, 2.f);
                r.drawCircle({track.x + 16.f + 24.f * t, cy}, 8.f + 4.f * t, mixed(m_m3.outline, m_m3.onPrimary, t).withAlpha(a), 24);
                control = 70.f;
                break;
            }
            r.drawRoundedRect(track, nxui::Color(1.f, 1.f, 1.f, 0.22f * a), 16.f);
            r.drawRoundedRect(track, kGreen.withAlpha(item.anim * a), 16.f);
            const float knob = track.x + 16.f + 24.f * item.anim;
            r.drawCircle({knob, cy + 1.5f}, 13.5f, nxui::Color(0.f, 0.f, 0.f, 0.22f * a), 24); // its shadow
            r.drawCircle({knob, cy}, 13.f, kWhite.withAlpha(a), 24);
            control = 70.f;
            break;
        }
        case MenuItem::Slider: {
            const float v = item.level ? clamp01(item.level()) : 0.f;
            const float bw = wide ? 220.f : 150.f;
            const nxui::Rect bar{right - bw, cy - 4.f, bw, 8.f};
            if (m3()) { // Material 3's slider: a thick track, filled in the game's colour, a bar for a handle
                const float hx = bar.x + bar.width * v;
                const nxui::Rect filled{bar.x, cy - 8.f, hx - 6.f - bar.x, 16.f};
                const nxui::Rect rest{hx + 6.f, cy - 8.f, bar.x + bar.width - hx - 6.f, 16.f};
                if (filled.width > 2.f) r.drawRoundedRect(filled, m_m3.primary.withAlpha(a), std::min(8.f, filled.width * 0.5f));
                if (rest.width > 2.f) r.drawRoundedRect(rest, m_m3.secondaryC.withAlpha(a), std::min(8.f, rest.width * 0.5f));
                r.drawRoundedRect({hx - 2.f, cy - 20.f, 4.f, 40.f}, m_m3.primary.withAlpha(a), 2.f);
                const std::string pct = item.value ? item.value() : std::string();
                textMid(r, m_fBody, pct, bar.x - 16.f - measured(m_fBody, pct).x, cy, m_m3.onSurfaceVar.withAlpha(a));
                control = bw + 70.f;
                break;
            }
            r.drawRoundedRect(bar, nxui::Color(1.f, 1.f, 1.f, 0.22f * a), 4.f);
            r.drawRoundedRect({bar.x, bar.y, std::max(8.f, bar.width * v), bar.height}, accent(a), 4.f);
            r.drawCircle({bar.x + bar.width * v, cy}, 11.f, kWhite.withAlpha(a), 24);
            const std::string pct = item.value ? item.value() : std::string();
            textMid(r, m_fBody, pct, bar.x - 16.f - measured(m_fBody, pct).x, cy, kMuted.withAlpha(a));
            control = bw + 70.f;
            break;
        }
        case MenuItem::Choice: {
            // The value in a glass pill, < and > either side of it.
            const std::string v = item.value ? item.value() : std::string();
            const float vw = measured(m_fPill, v).x;
            const nxui::Rect pill{right - vw - 60.f, cy - 18.f, vw + 60.f, 36.f};
            r.drawRoundedRect(pill, m3() ? m_m3.secondaryC.withAlpha(a) : nxui::Color(1.f, 1.f, 1.f, (chosen ? 0.14f : 0.08f) * a), 18.f);
            chevron(r, pill.x + 16.f, cy, 13.f, kMuted.withAlpha(0.75f * a), -1.f);
            textMid(r, m_fPill, v, pill.x + 30.f, cy, blue);
            chevron(r, pill.x + pill.width - 16.f, cy, 13.f, kMuted.withAlpha(0.75f * a));
            control = pill.width + 14.f;
            break;
        }
        default: {
            // Settings' actions open something: a ">" says so.
            const float arrow = wide && item.kind == MenuItem::Action && !item.danger ? 22.f : 0.f;
            if (arrow > 0.f) chevron(r, right - 6.f, cy, 15.f, kMuted.withAlpha(0.6f * a));
            const std::string v = item.value ? item.value() : std::string();
            if (!v.empty()) { // as much room as the label leaves (a song's whole title)
                const float maxV = std::max(120.f, right - arrow - x - measured(m_fPill, item.label).x - 30.f);
                const std::string shown = fit(m_fPill, v, maxV);
                textMid(r, m_fPill, shown, right - arrow - measured(m_fPill, shown).x, cy,
                        item.kind == MenuItem::Info ? kMuted.withAlpha(a) : blue);
                control = measured(m_fPill, shown).x + 16.f + arrow;
            } else {
                control = arrow;
            }
            break;
        }
    }
    const float room = right - control - x;
    const nxui::Color soft = m3() ? m_m3.onSurfaceVar : kMuted;
    const nxui::Color labelColour = item.danger ? (m3() ? kM3Error.withAlpha(a) : nxui::Color(1.f, 0.45f, 0.42f, a))
                                  : item.kind == MenuItem::Info && !item.value ? soft.withAlpha(a)
                                                                               : (m3() ? m_m3.onSurface : kWhite).withAlpha(a);
    if (!item.detail.empty() && (wide || item.mediaTrack || item.kind == MenuItem::Info)) {
        textMid(r, m_fPill, fit(m_fPill, item.label, room), x, cy - 11.f, labelColour);
        textMid(r, m_fBody, fit(m_fBody, item.detail, room, 0.88f), x, cy + 13.f, soft.withAlpha(0.8f * a), 0.88f);
    } else {
        textMid(r, m_fPill, fit(m_fPill, item.label, room), x, cy, labelColour);
    }
}

void CardsActivity::drawPopup(nxui::Renderer& r) {
    if (m_notifOpen) {
        const float a = easeOut(m_menuIn);
        // A card for each: a bell on an accent tile, who or what, then the words.
        const float rows = static_cast<float>(std::max<size_t>(1, m_notifRows.size()));
        nxui::Rect box{kGearX + 38.f - 460.f, 84.f - 12.f * (1.f - a), 460.f, 60.f + rows * 74.f + 40.f};
        r.drawRoundedRect({box.x - 4.f, box.y + 10.f, box.width + 8.f, box.height + 4.f}, nxui::Color(0.f, 0.f, 0.f, 0.28f * a),
                          28.f); // its shadow
        if (m3()) {
            softSurface(r, box, 32.f, m_m3.surfaceC, 0.98f * a);
        } else {
            frost(r, box, 24.f, nxui::Color(0.10f, 0.11f, 0.15f, 0.82f * a));
            r.drawRoundedRectOutline(box, nxui::Color(1.f, 1.f, 1.f, 0.14f * a), 24.f, 1.5f);
            r.drawGradientRect({box.x + 2.f, box.y + 2.f, box.width - 4.f, 56.f}, nxui::Color(1.f, 1.f, 1.f, 0.06f * a),
                               nxui::Color(1.f, 1.f, 1.f, 0.f));
        }
        icon(r, "bell", box.x + 32.f, box.y + 30.f, 24.f, kWhite.withAlpha(a));
        textMid(r, m_fLabel, "Notifications", box.x + 54.f, box.y + 30.f, kWhite.withAlpha(a));
        if (m_notifRows.empty())
            textMid(r, m_fBody, "You're all caught up", box.x + 22.f, box.y + 82.f, kMuted.withAlpha(a));
        for (size_t i = 0; i < m_notifRows.size(); ++i) {
            const nxui::Rect card{box.x + 12.f, box.y + 58.f + static_cast<float>(i) * 74.f, box.width - 24.f, 68.f};
            r.drawRoundedRect(card, nxui::Color(1.f, 1.f, 1.f, 0.06f * a), 16.f);
            const nxui::Rect tile{card.x + 10.f, card.y + 17.f, 34.f, 34.f};
            r.drawRoundedRect(tile, accent(0.85f * a), 10.f);
            icon(r, "bell", tile.x + 17.f, tile.y + 17.f, 19.f, onAccent(a));
            const float tx = tile.x + tile.width + 12.f, room = card.x + card.width - 12.f - tx;
            textMid(r, m_fPill, fit(m_fPill, m_notifRows[i].first, room), tx, card.y + 22.f, kWhite.withAlpha(a));
            textMid(r, m_fBody, fit(m_fBody, m_notifRows[i].second, room), tx, card.y + 48.f, kMuted.withAlpha(a));
        }
        if (m_notifRows.empty()) drawHints(r, box.x + box.width - 20.f, box.y + box.height - 22.f, {{"B", "Close"}}, a);
        else drawHints(r, box.x + box.width - 20.f, box.y + box.height - 22.f, {{"X", "Clear all"}, {"B", "Close"}}, a);
        return;
    }
    // The list, or (just closed) its ghost fading out: drawn, never given input.
    const bool ghost = m_menu.empty();
    if (ghost && (m_menuOut <= 0.f || m_menuGhost.empty())) return;
    std::vector<MenuItem>& menu = ghost ? m_menuGhost : m_menu; // (drawRow takes a row to change)
    const std::string& title = ghost ? m_menuGhostTitle : m_menuTitle;
    const float a = ghost ? easeOut(m_menuOut) : easeOut(m_menuIn);
    // Opened from the + sheet: dimmed from the first frame (the sheet fading under it draws none),
    // gliding from the sheet's 0.5 down to the list's 0.42 as the sheet fades.
    const float dim = m_menuKeepDim && !ghost ? std::max(0.42f, 0.5f * easeOut(m_optOut)) : 0.42f * a;
    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, dim));
    nxui::Rect base;
    float rowH = 56.f;
    popupGeometry(menu.size(), base, rowH, m_switubeBrowseOpen);
    const nxui::Rect box = scaled(base, 0.94f + 0.06f * a);
    r.drawRoundedRect({box.x - 4.f, box.y + 12.f, box.width + 8.f, box.height + 4.f}, nxui::Color(0.f, 0.f, 0.f, 0.3f * a),
                      32.f); // its shadow
    if (m3()) {
        softSurface(r, box, 36.f, m_m3.surfaceC, 0.98f * a);
    } else {
        frost(r, box, 28.f, nxui::Color(0.10f, 0.11f, 0.15f, 0.85f * a));
        r.drawRoundedRectOutline(box, nxui::Color(1.f, 1.f, 1.f, 0.14f * a), 28.f, 1.5f);
        r.drawGradientRect({box.x + 2.f, box.y + 2.f, box.width - 4.f, 60.f}, nxui::Color(1.f, 1.f, 1.f, 0.06f * a),
                           nxui::Color(1.f, 1.f, 1.f, 0.f)); // a sheen
    }
    r.drawText(fit(m_fLabel, title, box.width - 48.f), {box.x + 26.f, box.y + 22.f}, &m_fLabel,
               (m3() ? m_m3.onSurface : kWhite).withAlpha(a));
    // The rows as one grouped list: a glass block, hairlines between them.
    const auto visibleRows = m_switubeBrowseOpen ? kMusicPopupRows : kPopupRows;
    const size_t n = menu.size(), shown = std::min(n, visibleRows), top = popupTop(n, m_menuSel, visibleRows);
    r.drawRoundedRect({box.x + 14.f, box.y + 62.f, box.width - 28.f, rowH * static_cast<float>(shown) + 2.f},
                      m3() ? m_m3.surfaceHigh.withAlpha(a) : nxui::Color(1.f, 1.f, 1.f, 0.05f * a), m3() ? 24.f : 18.f);
    for (size_t i = top; i < top + shown; ++i) {
        const nxui::Rect row{box.x + 14.f, box.y + 66.f + rowH * static_cast<float>(i - top), box.width - 28.f, rowH - 6.f};
        const int at = static_cast<int>(i);
        if (i + 1 < n && at != m_menuSel && at + 1 != m_menuSel)
            r.drawRect({row.x + 16.f, row.y + row.height + 2.5f, row.width - 32.f, 1.f}, nxui::Color(1.f, 1.f, 1.f, 0.08f * a));
        drawRow(r, menu[i], row, at == m_menuSel, a, false);
    }
    // The keys, the chosen row's own too (X / Y) where it has them.
    std::vector<std::pair<const char*, const char*>> keys;
    const MenuItem* on = m_menuSel >= 0 && m_menuSel < static_cast<int>(n) ? &menu[(size_t)m_menuSel] : nullptr;
    if (on && on->songOptions) { // (YouTube Music's songs: X has their options)
        keys.push_back({"A", "Play"});
        keys.push_back({"X", "Options"});
    } else if (!on || on->kind != MenuItem::Info) keys.push_back({"A", on && on->aHint ? on->aHint : "Choose"});
    if (on && on->onX) keys.push_back({"X", on->xHint ? on->xHint() : "X"});
    if (on && on->onY) keys.push_back({"Y", on->yHint ? on->yHint() : "Y"});
    keys.push_back({"B", "Back"});
    drawHints(r, box.x + box.width - 24.f, box.y + box.height - 26.f, keys, a);
}

void CardsActivity::drawHints(nxui::Renderer& r, float right, float cy,
                              std::initializer_list<std::pair<const char*, const char*>> hints, float a) {
    drawHints(r, right, cy, std::vector<std::pair<const char*, const char*>>(hints), a);
}

void CardsActivity::drawHints(nxui::Renderer& r, float right, float cy,
                              const std::vector<std::pair<const char*, const char*>>& hints, float a) {
    float x = right;
    for (auto it = std::rbegin(hints); it != std::rend(hints); ++it) {
        x -= measured(m_fBody, it->second).x * 0.9f;
        textMid(r, m_fBody, it->second, x, cy, (m3() ? m_m3.onSurfaceVar : kMuted).withAlpha(a), 0.9f);
        const float bw = std::max(28.f, measured(m_fBadge, it->first).x + 16.f);
        const nxui::Rect pill{x - 8.f - bw, cy - 14.f, bw, 28.f};
        if (m3()) {
            r.drawRoundedRect(pill, m_m3.secondaryC.withAlpha(a), 14.f);
        } else {
            r.drawRoundedRect(pill, nxui::Color(1.f, 1.f, 1.f, 0.16f * a), 14.f);
            r.drawRoundedRectOutline(pill, nxui::Color(1.f, 1.f, 1.f, 0.22f * a), 14.f, 1.f);
        }
        textMid(r, m_fBadge, it->first, pill.x + (bw - measured(m_fBadge, it->first).x) * 0.5f, cy,
                (m3() ? m_m3.onSecondaryC : kWhite).withAlpha(a));
        x = pill.x - 22.f;
    }
}

void CardsActivity::drawQuick(nxui::Renderer& r) {
    if (!m_quickOpen) return;
    const float a = easeOut(m_quickIn);
    const float ring = 0.8f + 0.2f * std::sin(m_decoTime * 5.f);
    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, 0.30f * a));
    const nxui::Rect p = quickPanel((1.f - a) * 480.f);
    frost(r, p, 30.f, nxui::Color(0.08f, 0.09f, 0.13f, 0.86f * a));
    r.drawRoundedRectOutline(p, nxui::Color(1.f, 1.f, 1.f, 0.16f * a), 30.f, 1.5f);
    r.drawGradientRect({p.x + 2.f, p.y + 2.f, p.width - 4.f, 70.f}, nxui::Color(1.f, 1.f, 1.f, 0.05f * a),
                       nxui::Color(1.f, 1.f, 1.f, 0.f));
    const float x0 = p.x + kQuickPad, w = quickInnerW();
    const nxui::Color card(1.f, 1.f, 1.f, 0.06f * a), cardEdge(1.f, 1.f, 1.f, 0.10f * a);
    auto box = [&](const nxui::Rect& rect, bool focused) {
        r.drawRoundedRect(rect, focused ? nxui::Color(1.f, 1.f, 1.f, 0.12f * a) : card, 18.f);
        r.drawRoundedRectOutline(rect, focused ? accent(ring * a) : cardEdge, 18.f, focused ? 2.5f : 1.f);
    };
    textMid(r, m_fLabel, "Quick Settings", x0 + 4.f, p.y + 32.f, kWhite.withAlpha(a));
    textMid(r, m_fPill, m_clock, p.x + p.width - kQuickPad - measured(m_fPill, m_clock).x, p.y + 32.f, kMuted.withAlpha(a));

    // The status: battery (a little battery, filled), how warm the console is.
    const nxui::Rect status{x0, p.y + kQStatusY, w, kQStatusH};
    box(status, false);
    const float sy = status.y + status.height * 0.5f;
    const nxui::Rect batt{status.x + 18.f, sy - 9.f, 34.f, 18.f};
    r.drawRoundedRectOutline(batt, kWhite.withAlpha(0.9f * a), 4.f, 2.f);
    r.drawRect({batt.x + batt.width + 1.f, sy - 4.f, 3.f, 8.f}, kWhite.withAlpha(0.9f * a));
    const float level = m_quick.battery < 0 ? 0.f : static_cast<float>(m_quick.battery) / 100.f;
    r.drawRoundedRect({batt.x + 3.f, batt.y + 3.f, (batt.width - 6.f) * level, batt.height - 6.f},
                      (m_quick.battery >= 0 && m_quick.battery <= 15 ? kRed : kGreen).withAlpha(a), 2.f);
    std::string power = m_quick.battery < 0 ? std::string("-") : std::to_string(m_quick.battery) + "%";
    if (m_quick.charging) power += "  " + tr("Charging");
    textMid(r, m_fPill, power, batt.x + batt.width + 14.f, sy, kWhite.withAlpha(a));
    if (m_quick.temperature >= 0) {
        const int t = m_quick.temperature;
        const nxui::Color tone = t >= 60 ? kRed : t >= 48 ? nxui::Color(1.f, 0.72f, 0.3f, 1.f) : kGreen;
        const std::string temp = std::to_string(t) + "\xC2\xB0" "C  " + tr(t >= 60 ? "Hot" : t >= 48 ? "Warm" : "Optimal");
        const float tx = status.x + status.width - 18.f - measured(m_fPill, temp).x;
        r.drawCircle({tx - 12.f, sy}, 5.f, tone.withAlpha(a), 16);
        textMid(r, m_fPill, temp, tx, sy, kWhite.withAlpha(a));
    }

    // The music player: the song, its buttons, how far it is.
    const nxui::Rect player{x0, p.y + kQPlayerY, w, kQPlayerH};
    box(player, false);
    // The source: YouTube Music (yt), Spotify (sp), or HOME's songs; spot: one of the two services.
    const bool yt = switubeOn(), sp = spotifyOn(), spot = yt || sp;
    std::string song = m_settings.music && !m_audio.trackName().empty() ? m_audio.trackName() : std::string("Not playing");
    if (yt) song = !m_sp.track.empty() ? m_sp.track : m_sp.connected ? "Nothing playing" : "Connecting to HomeNX Media...";
    if (sp) song = !m_sp.track.empty() ? m_sp.track : spotifySignedIn() ? std::string("Nothing playing") : m_sp.device;
    const float ss = fitScale(m_fPill, song, w - 36.f, 0.8f);
    textMid(r, m_fPill, fit(m_fPill, song, w - 36.f, ss), player.x + 18.f, player.y + 26.f, kWhite.withAlpha(a), ss);
    const std::string from = !spot ? tr("HOME music")
                           : sp ? (m_sp.artist.empty() ? std::string("Spotify") : "Spotify    " + m_sp.artist)
                           : m_sp.artist.empty() ? std::string(m_sp.online ? "YouTube Music" : "Downloads") : m_sp.artist;
    textMid(r, m_fBody, fit(m_fBody, from, w - 36.f, 0.9f), player.x + 18.f, player.y + 50.f, kMuted.withAlpha(0.8f * a), 0.9f);
    const bool playing = spot ? m_sp.playing : m_settings.music && !m_audio.paused();
    const char* buttons[kQPlayerButtons] = {"prev", playing ? "pause" : "play", "next", "repeat", "shuffle", "playlist"};
    for (int i = 0; i < kQPlayerButtons; ++i) {
        const nxui::Vec2 c = quickPlayerButton(p, i);
        const bool on = (i == 3 && (spot ? m_sp.repeat != 0 : m_settings.repeat))
                     || (i == 4 && (spot ? m_sp.shuffle : m_settings.shuffle)) || (i == 5 && m_quickPlaylist);
        const bool focused = m_quickRow == kQPlayer && m_quickCol == i && !m_quickPlaylist;
        const float d = i == 1 ? 52.f : 44.f;
        r.drawCircle(c, d * 0.5f, (i == 1 ? kWhite.withAlpha(0.92f * a) : on ? accent(0.35f * a) : nxui::Color(1.f, 1.f, 1.f, 0.08f * a)), 32);
        if (focused)
            r.drawRoundedRectOutline({c.x - d * 0.5f - 4.f, c.y - d * 0.5f - 4.f, d + 8.f, d + 8.f}, accent(ring * a), d * 0.5f + 4.f, 2.5f);
        icon(r, buttons[i], c.x, c.y, i == 1 ? 24.f : 22.f, i == 1 ? nxui::Color(0.f, 0.f, 0.f, a) : kWhite.withAlpha(a));
    }
    const float length = spot ? m_sp.durationMs / 1000.f : m_audio.duration();
    const float songAt = yt ? switubePos() : sp ? spotifyPos() : m_audio.position();
    if (length > 0.f && (spot || m_settings.music)) {
        const float done = clamp01(songAt / length);
        const float by = player.y + kQPlayerH - 18.f;
        const nxui::Rect bar{player.x + 62.f, by - 2.f, w - 124.f, 4.f};
        r.drawRoundedRect(bar, nxui::Color(1.f, 1.f, 1.f, 0.18f * a), 2.f);
        r.drawRoundedRect({bar.x, bar.y, bar.width * done, bar.height}, accent(a), 2.f);
        textMid(r, m_fBody, clockText(songAt), player.x + 16.f, by, kMuted.withAlpha(a), 0.85f);
        const std::string total = clockText(length);
        textMid(r, m_fBody, total, player.x + w - 16.f - measured(m_fBody, total).x * 0.85f, by, kMuted.withAlpha(a), 0.85f);
    }

    // Music, Sound Effects, Brightness: a label, the value, a bar to slide.
    struct Slider { const char* name; const char* glyph; int value; };
    const Slider sliders[3] = {
        {"Music", "music", spot ? m_sp.volume : m_settings.musicVolume},
        {"Sound Effects", "speaker", m_settings.soundVolume},
        {"Brightness", "sun", m_quick.brightness < 0.f ? -1 : static_cast<int>(std::lround(m_quick.brightness * 100.f))},
    };
    for (int i = 0; i < 3; ++i) {
        const nxui::Rect row{x0, p.y + kQSliderY[i], w, kQSliderH};
        box(row, m_quickRow == kQMusic + i && !m_quickPlaylist);
        icon(r, sliders[i].glyph, row.x + 26.f, row.y + row.height * 0.5f, 24.f, kWhite.withAlpha(a));
        textMid(r, m_fPill, sliders[i].name, row.x + 52.f, row.y + 18.f, kWhite.withAlpha(a), 0.92f);
        const std::string v = sliders[i].value < 0 ? std::string("-") : std::to_string(sliders[i].value) + "%";
        textMid(r, m_fBody, v, row.x + row.width - 18.f - measured(m_fBody, v).x, row.y + 18.f, kMuted.withAlpha(a));
        const nxui::Rect bar{row.x + 52.f, row.y + 36.f, row.width - 72.f, 6.f};
        const float f = sliders[i].value < 0 ? 0.f : static_cast<float>(sliders[i].value) / 100.f;
        r.drawRoundedRect(bar, nxui::Color(1.f, 1.f, 1.f, 0.18f * a), 3.f);
        r.drawRoundedRect({bar.x, bar.y, std::max(6.f, bar.width * f), bar.height}, accent(a), 3.f);
        r.drawCircle({bar.x + bar.width * f, bar.y + 3.f}, 8.f, kWhite.withAlpha(a), 20);
    }

    // Airplane Mode, Wi-Fi, Bluetooth: switches.
    struct Switch { const char* name; const char* glyph; bool on; };
    const Switch switches[3] = {{"Airplane Mode", "airplane", m_quick.airplane},
                                {"Wi-Fi", "wifi", m_quick.wifi && !m_quick.airplane},
                                {"Bluetooth", "bluetooth", m_quick.bluetooth}};
    for (int i = 0; i < 3; ++i) {
        const nxui::Rect row{x0, p.y + kQToggleY[i], w, kQToggleH};
        box(row, m_quickRow == kQAirplane + i && !m_quickPlaylist);
        const float cy = row.y + row.height * 0.5f;
        icon(r, switches[i].glyph, row.x + 26.f, cy, 24.f, kWhite.withAlpha(a));
        textMid(r, m_fPill, switches[i].name, row.x + 52.f, cy, kWhite.withAlpha(a), 0.92f);
        const nxui::Rect track{row.x + row.width - 18.f - 52.f, cy - 14.f, 52.f, 28.f};
        r.drawRoundedRect(track, switches[i].on ? kGreen.withAlpha(a) : nxui::Color(1.f, 1.f, 1.f, 0.22f * a), 14.f);
        r.drawCircle({track.x + (switches[i].on ? 38.f : 14.f), cy}, 11.f, kWhite.withAlpha(a), 24);
    }

    // Power: Sleep, Restart, Power Off, Hekate.
    const char* powerGlyph[kQPowerButtons] = {"moon", "restart", "power", "hekate"};
    const char* powerName[kQPowerButtons] = {"Sleep", "Restart", "Power Off", "Hekate"};
    for (int i = 0; i < kQPowerButtons; ++i) {
        const nxui::Rect b = quickPowerButton(p, i);
        box(b, m_quickRow == kQPower && m_quickCol == i && !m_quickPlaylist);
        icon(r, powerGlyph[i], b.x + b.width * 0.5f, b.y + 38.f, 32.f, kWhite.withAlpha(a));
        const std::string n = powerName[i];
        textMid(r, m_fBody, n, b.x + (b.width - measured(m_fBody, n).x * 0.9f) * 0.5f, b.y + 76.f, kWhite.withAlpha(a), 0.9f);
    }

    // The playlist, beside the panel.
    if (m_quickPlaylist) {
        const float la = a * easeOut(m_quickListIn);
        const auto& titles = m_audio.titles();
        const nxui::Rect list = quickPlaylist(p, titles.size());
        const nxui::Rect shown{list.x + 20.f * (1.f - la), list.y, list.width, list.height};
        frost(r, shown, 24.f, nxui::Color(0.08f, 0.09f, 0.13f, 0.88f * la));
        r.drawRoundedRectOutline(shown, nxui::Color(1.f, 1.f, 1.f, 0.16f * la), 24.f, 1.5f);
        textMid(r, m_fLabel, "Playlist", shown.x + 20.f, shown.y + 28.f, kWhite.withAlpha(la));
        if (titles.empty()) textMid(r, m_fBody, "No songs", shown.x + 20.f, shown.y + 76.f, kMuted.withAlpha(la));
        r.pushClipRect({shown.x, shown.y + 52.f, shown.width, shown.height - 58.f});
        const float scroll = std::max(0.f, 46.f * static_cast<float>(m_quickListSel) - (shown.height - 120.f));
        for (size_t i = 0; i < titles.size(); ++i) {
            const nxui::Rect row{shown.x + 10.f, shown.y + 56.f + 46.f * static_cast<float>(i) - scroll, shown.width - 20.f, 40.f};
            const bool now = static_cast<long>(i) == m_audio.playing() && m_settings.music;
            if (static_cast<int>(i) == m_quickListSel) {
                r.drawRoundedRect(row, nxui::Color(1.f, 1.f, 1.f, 0.12f * la), 14.f);
                r.drawRoundedRectOutline(row, accent(ring * la), 14.f, 2.f);
            }
            if (now) icon(r, "music", row.x + 18.f, row.y + 20.f, 18.f, accent(la));
            textMid(r, m_fBody, fit(m_fBody, titles[i], row.width - 50.f), row.x + 36.f, row.y + 20.f,
                    (now ? accent(1.f) : kWhite).withAlpha(la));
        }
        r.popClipRect();
    }
}

// Settings: a glass sheet, its sections on the left and their rows on the right.
void CardsActivity::drawSheet(nxui::Renderer& r) {
    if (!m_sheetOpen || m_sheet.empty()) return;
    const float a = easeOut(m_sheetIn);
    r.drawRect({0.f, 0.f, 1280.f, 720.f}, nxui::Color(0.f, 0.f, 0.f, 0.45f * a));
    const nxui::Rect sheet = scaled(kSheet, 0.95f + 0.05f * a);
    // Material 3: solid round surfaces; what's chosen in the game's colour, a ring along its shape.
    const bool md = m3();
    const float spin = md && m_settings.motion ? m_decoTime * 0.25f : 0.f;
    const nxui::Color ink = md ? m_m3.onSurface : kWhite;
    if (md) {
        softSurface(r, sheet, 44.f, m_m3.surface, 0.98f * a);
    } else {
        frost(r, sheet, 34.f, nxui::Color(0.08f, 0.09f, 0.13f, 0.86f * a));
        r.drawRoundedRectOutline(sheet, nxui::Color(1.f, 1.f, 1.f, 0.16f * a), 34.f, 1.5f);
        r.drawGradientRect({sheet.x + 2.f, sheet.y + 2.f, sheet.width - 4.f, 80.f}, nxui::Color(1.f, 1.f, 1.f, 0.05f * a),
                           nxui::Color(1.f, 1.f, 1.f, 0.f));
    }
    const float dy = sheet.y - kSheet.y, hy = kSheet.y + 46.f + dy;
    if (md) {
        drawBumpy(r, kSecX + 20.f, hy, 22.f, 9, 0.08f, m_m3.primaryC.withAlpha(a), spin);
        icon(r, "gear", kSecX + 20.f, hy, 24.f, m_m3.onPrimaryC.withAlpha(a));
    } else {
        icon(r, "gear", kSecX + 20.f, hy, 32.f, kWhite.withAlpha(a));
    }
    textMid(r, m_fTitle, "Settings", kSecX + (md ? 52.f : 46.f), hy, ink.withAlpha(a));
    // Where you are: the section's tile and name over its rows.
    const Section& here = m_sheet[(size_t)m_sheetSec];
    const nxui::Rect hereTile{kRowsX, hy - 19.f, 38.f, 38.f};
    if (md) drawBumpy(r, hereTile.x + 19.f, hy, 20.f, 8, 0.09f, m_m3.primaryC.withAlpha(a), spin);
    else r.drawRoundedRect(hereTile, sectionTint(here.icon).withAlpha(a), 11.f);
    icon(r, here.icon, hereTile.x + 19.f, hy, 22.f, (md ? m_m3.onPrimaryC : kWhite).withAlpha(a));
    textMid(r, m_fLabel, here.name, hereTile.x + 52.f, hy, ink.withAlpha(a));

    // Sections: a darker column, each one's icon on a tile of its colour.
    const float ring = 0.8f + 0.2f * std::sin(m_decoTime * 5.f);
    const float colTop = kSheetTop - 10.f + dy;
    r.drawRoundedRect({kSecX - 10.f, colTop, kSecW + 20.f, sheet.y + sheet.height - 12.f - colTop},
                      md ? m_m3.surfaceC.withAlpha(a) : nxui::Color(0.f, 0.f, 0.f, 0.14f * a), md ? 28.f : 22.f);
    const float h = secH(m_sheet.size());
    for (size_t i = 0; i < m_sheet.size(); ++i) {
        const nxui::Rect row{kSecX, kSheetTop + h * static_cast<float>(i) + dy, kSecW, h - 8.f};
        const bool on = static_cast<int>(i) == m_sheetSec;
        if (md) { // a pill in the game's colour; its icon and name on it
            const float cy = row.y + row.height * 0.5f;
            if (on) {
                if (soft()) softSurface(r, row, row.height * 0.5f, m_m3.surface, a, true);
                else r.drawRoundedRect(row, m_m3.primaryC.withAlpha(a), row.height * 0.5f);
                if (!m_sheetOnRows) ringRect(r, row, row.height * 0.5f, m_m3.primary.withAlpha(ring * a));
            }
            icon(r, m_sheet[i].icon, row.x + 26.f, cy, 22.f, (on ? (soft() ? m_m3.primary : m_m3.onPrimaryC) : m_m3.onSurfaceVar).withAlpha(a));
            textMid(r, m_fPill, m_sheet[i].name, row.x + 50.f, cy, (on ? (soft() ? m_m3.primary : m_m3.onPrimaryC) : m_m3.onSurface).withAlpha(a));
            continue;
        }
        if (on) {
            r.drawRoundedRect(row, nxui::Color(1.f, 1.f, 1.f, (m_sheetOnRows ? 0.10f : 0.16f) * a), 14.f);
            if (!m_sheetOnRows) r.drawRoundedRectOutline(row, accent(ring * a), 14.f, 2.f);
        }
        const float cy = row.y + row.height * 0.5f, ts = std::min(32.f, row.height - 8.f);
        const nxui::Rect tile{row.x + 10.f, cy - ts * 0.5f, ts, ts};
        r.drawRoundedRect(tile, sectionTint(m_sheet[i].icon).withAlpha((on ? 1.f : 0.8f) * a), ts * 0.28f);
        icon(r, m_sheet[i].icon, tile.x + ts * 0.5f, cy, ts * 0.6f, kWhite.withAlpha(a));
        textMid(r, m_fPill, m_sheet[i].name, tile.x + ts + 12.f, cy, kWhite.withAlpha((on ? 1.f : 0.78f) * a));
    }

    // Rows (scrolled to keep the chosen one in view; they slide in on a new section).
    auto& rows = m_sheet[(size_t)m_sheetSec].rows;
    const float visible = kRowsBottom - kSheetTop;
    const float want = std::clamp(sheetRowY(rows, (size_t)m_sheetRow) - visible * 0.5f + kRowH * 0.5f, 0.f,
                                  std::max(0.f, sheetRowY(rows, rows.size()) - visible));
    if (!m_sheetFree) m_sheetScroll += (want - m_sheetScroll) * (m_settings.motion ? 0.25f : 1.f);
    const float ra = a * easeOut(m_sheetRowsIn), slide = 24.f * (1.f - easeOut(m_sheetRowsIn));
    r.pushClipRect({kRowsX - 8.f, kSheetTop + dy - 4.f, kRowsW + 16.f, visible + 8.f});
    // Grouped lists: a glass block behind each group's rows, its heading over it, hairlines between them.
    for (size_t i = 0; i < rows.size();) {
        if (rows[i].kind == MenuItem::Header) {
            ++i;
            continue;
        }
        size_t end = i;
        while (end < rows.size() && rows[end].kind != MenuItem::Header) ++end;
        const float top = sheetRowY(rows, i);
        const nxui::Rect group{kRowsX + slide, kSheetTop + top - m_sheetScroll + dy, kRowsW, sheetRowY(rows, end) - top - 8.f};
        if (md) {
            softSurface(r, group, 24.f, m_m3.surfaceC, ra);
        } else {
            r.drawRoundedRect(group, nxui::Color(1.f, 1.f, 1.f, 0.05f * ra), 18.f);
            r.drawRoundedRectOutline(group, nxui::Color(1.f, 1.f, 1.f, 0.07f * ra), 18.f, 1.f);
        }
        i = end;
    }
    for (size_t i = 0; i < rows.size(); ++i) {
        const bool isHeading = rows[i].kind == MenuItem::Header;
        const nxui::Rect row{kRowsX + slide, kSheetTop + sheetRowY(rows, i) - m_sheetScroll + dy, kRowsW, (isHeading ? kHeadH : kRowH) - 8.f};
        if (row.y > kRowsBottom + dy || row.y + row.height < kSheetTop + dy) continue;
        if (isHeading) {
            textMid(r, m_fBody, rows[i].label, row.x + 18.f, row.y + row.height * 0.5f + 8.f,
                    (md ? m_m3.primary : kMuted).withAlpha(ra), 0.9f);
            continue;
        }
        const int at = static_cast<int>(i);
        const bool chosen = m_sheetOnRows && at == m_sheetRow;
        if (i + 1 < rows.size() && rows[i + 1].kind != MenuItem::Header && !chosen && !(m_sheetOnRows && at + 1 == m_sheetRow))
            r.drawRect({row.x + 18.f, row.y + row.height + 3.5f, row.width - 36.f, 1.f},
                       md ? m_m3.outline.withAlpha(0.3f * ra) : nxui::Color(1.f, 1.f, 1.f, 0.08f * ra));
        drawRow(r, rows[i], row, chosen, ra, true);
    }
    r.popClipRect();
    drawHints(r, kRowsX + kRowsW, (kRowsBottom + kSheet.y + kSheet.height) * 0.5f + dy,
              {{"A", "Choose"}, {"< >", "Change"}, {"L R", "Section"}, {"B", "Back"}}, a);
}

// ---- Grid view: every card of the page, seven across; L / R through the pages, A plays it.
namespace {
constexpr int kPageGridCols = 7;
constexpr float kPageGridX = 64.f, kPageGridW = 1152.f, kPageGridTop = 118.f, kPageGridGap = 20.f;
constexpr float kPageGridTileW = (kPageGridW - kPageGridGap * (kPageGridCols - 1)) / kPageGridCols, kPageGridTileH = kPageGridTileW * 1.4f;
constexpr float kPageGridPitch = kPageGridTileH + 46.f;
} // namespace

void CardsActivity::updatePageGrid() {
    auto& in = app().input();
    using B = nxui::Button;
    m_pageGridIn = std::min(1.f, m_pageGridIn + 0.08f);
    if (in.isDown(B::B)) {
        m_pageGridOpen = false;
        m_audio.play("hide_modal");
        return;
    }
    if (in.isDown(B::L) || in.isDown(B::R) || in.isDown(B::ZL) || in.isDown(B::ZR)) {
        switchPage(in.isDown(B::R) || in.isDown(B::ZR) ? 1 : -1);
        m_pageGridScroll = 0.f;
        m_audio.play("tab_transition");
        return;
    }
    const int n = static_cast<int>(games().size());
    if (in.isDown(B::A) && n) {
        m_pageGridOpen = false;
        play();
        return;
    }
    int next = sel();
    if (in.isDown(B::DLeft) || in.isDown(B::LStickL)) next -= 1;
    if (in.isDown(B::DRight) || in.isDown(B::LStickR)) next += 1;
    if ((in.isDown(B::DUp) || in.isDown(B::LStickU)) && next >= kPageGridCols) next -= kPageGridCols;
    if (in.isDown(B::DDown) || in.isDown(B::LStickD)) next = std::min(next + kPageGridCols, n - 1);
    if (n && next != sel()) select(std::clamp(next, 0, n - 1));
    // The chosen row kept in view (the one before it showing a little).
    const float want = std::max(0.f, static_cast<float>(sel() / kPageGridCols) * kPageGridPitch - kPageGridPitch * 0.55f);
    m_pageGridScroll += (want - m_pageGridScroll) * (m_settings.motion ? 0.25f : 1.f);
}

void CardsActivity::drawPageGrid(nxui::Renderer& r) {
    if (!m_pageGridOpen) return;
    const float a = easeOut(m_pageGridIn);
    const bool md = m3();
    const nxui::Color ink = md ? m_m3.onSurface : kWhite, quiet = md ? m_m3.onSurfaceVar : kMuted;
    frost(r, {0.f, 0.f, 1280.f, 720.f}, 0.f, md ? m_m3.surface.withAlpha(0.9f * a) : nxui::Color(0.05f, 0.07f, 0.13f, 0.82f * a));
    const float dy = 16.f * (1.f - a);
    // The page's name and how many, then the pages as tabs.
    const auto& page = games();
    const std::string title = pageName(m_page);
    textMid(r, m_fTitle, title, kPageGridX, 62.f + dy, ink.withAlpha(a));
    textMid(r, m_fBody, std::to_string(page.size()), kPageGridX + measured(m_fTitle, title).x + 14.f, 66.f + dy, quiet.withAlpha(a));
    std::vector<int> tabs;
    for (int p : m_settings.pageOrder)
        if (!pageHidden(p)) tabs.push_back(p);
    float tx = kPageGridX + kPageGridW;
    for (auto it = tabs.rbegin(); it != tabs.rend(); ++it) {
        const std::string name = pageName(*it);
        const float w = measured(m_fPill, name).x + 40.f;
        tx -= w;
        const nxui::Rect pill{tx, 40.f + dy, w, 44.f};
        const bool on = *it == m_page;
        if (on) r.drawRoundedRect(pill, (md ? m_m3.primary : kWhite).withAlpha(a), 22.f);
        else r.drawRoundedRect(pill, (md ? m_m3.surfaceHigh : nxui::Color(1.f, 1.f, 1.f, 0.08f)).withAlpha(a), 22.f);
        textMid(r, m_fPill, name, tx + 20.f, pill.y + 22.f,
                (on ? (md ? m_m3.onPrimary : nxui::Color(0.07f, 0.07f, 0.09f, 1.f)) : ink).withAlpha(a));
        tx -= 8.f;
    }
    if (!tabs.empty()) textMid(r, m_fBody, "L R", tx - 34.f, 62.f + dy, quiet.withAlpha(0.7f * a), 0.85f);
    // The cards.
    r.pushClipRect({0.f, kPageGridTop - 14.f, 1280.f, 720.f - kPageGridTop - 50.f});
    const float ring = 0.85f + 0.15f * std::sin(m_decoTime * 4.f);
    for (int i = 0; i < static_cast<int>(page.size()); ++i) {
        const float y = kPageGridTop + static_cast<float>(i / kPageGridCols) * kPageGridPitch - m_pageGridScroll + dy;
        if (y > 720.f || y + kPageGridPitch < kPageGridTop - 14.f) continue;
        const Game& g = page[(size_t)i];
        const nxui::Rect card{kPageGridX + static_cast<float>(i % kPageGridCols) * (kPageGridTileW + kPageGridGap), y, kPageGridTileW, kPageGridTileH};
        const float radius = 18.f;
        const auto art = m_art.find(g.id);
        const auto th = m_thumbs.find(g.id);
        const bool full = art != m_art.end() && art->second.card && art->second.card->valid();
        const nxui::Texture* tex = full ? art->second.card.get() : th != m_thumbs.end() && th->second.tex ? th->second.tex.get() : nullptr;
        const bool box = full ? art->second.kind == ArtKind::Box : th != m_thumbs.end() && th->second.kind == ArtKind::Box;
        if (tex) drawCover(r, tex, card, radius, kWhite.withAlpha(a), box ? 0.125f : 0.f, 0.f);
        else {
            r.drawRoundedRect(card, nxui::Color(0.28f, 0.31f, 0.40f, 0.85f * a), radius);
            const std::string name = fit(m_fBody, g.name, card.width - 16.f, 0.8f);
            textMid(r, m_fBody, name, card.x + (card.width - measured(m_fBody, name).x * 0.8f) * 0.5f, card.y + card.height * 0.5f,
                    kMuted.withAlpha(a), 0.8f);
        }
        const bool chosen = i == sel();
        if (chosen) cardRing(r, card, accent(ring * a), md);
        const std::string name = fit(m_fBody, g.name, card.width, 0.8f);
        textMid(r, m_fBody, name, card.x + (card.width - measured(m_fBody, name).x * 0.8f) * 0.5f, card.y + card.height + 18.f,
                (chosen ? ink : quiet).withAlpha(a), 0.8f);
    }
    r.popClipRect();
    if (page.empty()) textMid(r, m_fBody, tr("Nothing on this page yet"), kPageGridX, 200.f + dy, quiet.withAlpha(a));
    drawHints(r, kPageGridX + kPageGridW, 690.f, {{"A", "Play"}, {"L R", "Pages"}, {"B", "Back"}}, a);
}

void CardsActivity::openPagePicker() {
    std::vector<MenuItem> items;
    for (int page : m_settings.pageOrder)
        if (!pageHidden(page)) items.push_back(action(pageName(page), [this, page]() { goToPage(page); }));
    items.push_back(action("Manage custom pages", [this]() { openCustomPages(); }));
    openMenu("Pages", std::move(items));
}

#ifdef SWITCHU_MENU
// The user's friend code, to give to others (Nintendo gives one to a linked Nintendo Account).
CardsActivity::MenuItem CardsActivity::friendCodeRow() {
    if (!m_friendCodeJob.valid()) {
        AccountUid me{};
        me.uid[0] = m_user.uid[0];
        me.uid[1] = m_user.uid[1];
        m_friendCodeJob = std::async(std::launch::async, [me]() {
            offScreenCore();
            std::string code = loadFriendCode(me);
            threadDone();
            return code;
        });
    }
    return info("Friend code", [this]() {
        if (m_friendCodeJob.valid()) return tr("Reading...");
        return m_friendCode.empty() ? tr("Needs a Nintendo Account") : m_friendCode;
    });
}
#endif

// The saves on the console, by game, then each one (a user's, or the console's own): deleted
// after a second "for good". A game that's open is left alone.
void CardsActivity::openSaveData(std::uint64_t only) {
    struct Save {
        std::uint64_t id, app, size;
        bool device;
        AccountUid uid;
    };
    std::vector<Save> saves;
    FsSaveDataInfoReader reader;
    if (R_FAILED(fsOpenSaveDataInfoReader(&reader, FsSaveDataSpaceId_User))) {
        say("Save data can't be read here.");
        return;
    }
    FsSaveDataInfo got[32];
    s64 n = 0;
    while (R_SUCCEEDED(fsSaveDataInfoReaderRead(&reader, got, 32, &n)) && n > 0)
        for (s64 i = 0; i < n && i < 32; ++i) {
            const FsSaveDataInfo& s = got[i];
            if (s.save_data_type != FsSaveDataType_Account && s.save_data_type != FsSaveDataType_Device) continue;
            if (only && s.application_id != only) continue;
            saves.push_back({s.save_data_id, s.application_id, s.size, s.save_data_type == FsSaveDataType_Device, s.uid});
        }
    fsSaveDataInfoReaderClose(&reader);
    auto nameOf = [this](std::uint64_t app) {
        for (const auto& page : m_pages)
            for (const Game& g : page)
                if (g.id == app) return g.name;
        return idText(app);
    };
    auto sizeText = [](std::uint64_t bytes) {
        char buf[32];
        if (bytes >= (1ull << 30)) std::snprintf(buf, sizeof(buf), "%.1f GB", static_cast<double>(bytes) / (1ull << 30));
        else std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1ull << 20));
        return std::string(buf);
    };
    std::vector<MenuItem> items;
    if (!only) { // the games with saves
        std::map<std::uint64_t, std::uint64_t> total;
        for (const Save& s : saves) total[s.app] += s.size;
        for (const auto& [app, bytes] : total) {
            items.push_back(action(nameOf(app), [this, app = app]() { openSaveData(app); }));
            items.back().value = [text = sizeText(bytes)]() { return text; };
        }
        std::sort(items.begin(), items.end(), [](const MenuItem& a, const MenuItem& b) { return a.label < b.label; });
        if (items.empty()) items.push_back(info("No save data.", nullptr));
        openMenu("Delete save data", std::move(items));
        return;
    }
    const std::vector<User> users = listUsers();
    for (const Save& s : saves) {
        std::string who = tr("Every user (the console's own save)");
        if (!s.device)
            for (const User& u : users)
                if (u.uid.uid[0] == s.uid.uid[0] && u.uid.uid[1] == s.uid.uid[1]) who = u.name;
        const std::string game = nameOf(s.app);
        const std::uint64_t id = s.id, app = s.app;
        items.push_back(action(who, [this, id, app, game, who]() {
            openMenu(trf("Delete {game}'s save for {user}?", {game, who}), {
                info("This can't be undone.", nullptr),
                action("Delete for good", [this, id, app]() {
                    if (runningId() == app) {
                        say("Close the game first.");
                        return;
                    }
                    say(R_SUCCEEDED(fsDeleteSaveDataFileSystemBySaveDataSpaceId(FsSaveDataSpaceId_User, id)) ? "Deleted."
                                                                                                            : "That didn't delete.");
                }, true),
                action("Keep it", []() {}),
            });
        }));
        items.back().value = [text = sizeText(s.size)]() { return text; };
    }
    if (items.empty()) items.push_back(info("No save data.", nullptr));
    openMenu(nameOf(only), std::move(items));
}

// + > About this game: its play time and the rest, its pictures in the Album and its saves.
void CardsActivity::openGameInfo(const Game& g) {
    std::vector<MenuItem> items;
    items.push_back(info("Played", [s = g.playSeconds]() { return playTime(s); }));
    items.push_back(info("Launches", [n = g.launches]() { return std::to_string(n); }));
    items.push_back(info(lastPlayed(g.lastPlayed), nullptr));
    if (!g.version.empty()) items.push_back(info("Version", [v = g.version]() { return v; }));
    items.push_back(info("Title ID", [id = g.id]() { return idText(id); }));
    items.push_back(action("Screenshots and videos", [this, id = g.id]() {
        m_galleryApp = id;
        openGallery(3);
    }));
    items.push_back(action("Save data", [this, id = g.id]() { openSaveData(id); }));
    openMenu(g.name, std::move(items));
}

// After the intro (once): Settings' own rows for the few choices worth making first.
void CardsActivity::openFirstSetup() {
    buildSettings();
    std::vector<MenuItem> items;
    for (const char* label : {"Language", "Clock", "Music", "Lock screen", "SteamGridDB key"})
        for (const Section& s : m_sheet)
            for (const MenuItem& row : s.rows)
                if (row.kind != MenuItem::Header && row.label == label && items.size() < 8) items.push_back(row);
    items.push_back(action("Done", []() {}));
    openMenu("Set up CardsNX", std::move(items));
}

// The bug report: the logs, the console's versions, the Switch user's name and the Discord one,
// sent to #log-reports (with a note), or only kept on the SD card. It says what goes, first.
void CardsActivity::openBugReport() {
    openMenu("Make a bug report", {
        info("Sends your logs, Switch user and Discord name", nullptr),
        action("Write what went wrong, then send", [this]() {
            askText("What went wrong?", "A few words help a lot", "", 500,
                    [this](const std::string& note) { makeAndSendReport(note, true); });
        }),
        action("Send without a note", [this]() { makeAndSendReport("", true); }),
        action("Only save it on the SD card", [this]() { makeAndSendReport("", false); }),
    });
}

void CardsActivity::makeAndSendReport(const std::string& note, bool send) {
    if (m_reportJob.valid()) {
        say("The last report is still on its way.");
        return;
    }
    std::string switchUser = "?";
    for (const User& u : listUsers())
        if (u.uid.uid[0] == m_user.uid[0] && u.uid.uid[1] == m_user.uid[1]) switchUser = u.name;
    std::string discordUser = "not signed in";
#ifdef SWITCHU_MENU
    if (!m_discord.myUsername().empty()) discordUser = m_discord.myUsername();
    else if (!m_discord.accounts().empty()) discordUser = m_discord.accounts().front().username;
    const std::string home = "HOME";
#else
    const std::string home = "homebrew app";
#endif
    const std::string info = "CardsNX build " + std::string(HOMENX_BUILD) + "\nRunning as " + home + "\nSystem " + m_console.firmware
                             + "\nAtmosphere " + m_console.atmosphere + "\nSwitch user " + switchUser + "\nDiscord " + discordUser
                             + "\nLanguage " + (m_settings.language.empty() ? std::string("console's") : m_settings.language)
                             + "\nGames " + std::to_string(m_pages[kGames].size()) + ", homebrew "
                             + std::to_string(m_pages[kHomebrew].size()) + "\nFree on the SD card " + m_free
                             + (note.empty() ? std::string() : "\nNote: " + note) + "\n";
    const std::string path = makeBugReport(info);
    if (path.empty()) {
        say("The bug report couldn't be written.");
        return;
    }
    if (!send) {
        say("Bug report saved: HomeNX-bug-report.zip on the SD card. Attach it to your GitHub issue.");
        return;
    }
    const std::vector<std::pair<std::string, std::string>> fields = {
        {"build", HOMENX_BUILD}, {"home", home}, {"firmware", m_console.firmware}, {"atmosphere", m_console.atmosphere},
        {"switch_user", switchUser}, {"discord_user", discordUser}, {"note", note},
    };
    m_reportJob = std::async(std::launch::async, [path, fields]() {
        offScreenCore();
        const long status = sendBugReport(path, fields);
        threadDone();
        return status;
    });
    say("Sending the bug report...");
}

std::string CardsActivity::pageName(int page) const {
    if (page >= 0 && page < kPageCount) return tr(kPageNames[page]);
    const int index = page - kPageCount;
    return index >= 0 && index < static_cast<int>(m_settings.customPages.size())
        ? m_settings.customPages[static_cast<size_t>(index)].name : std::string();
}

void CardsActivity::rebuildCustomPages() {
    LibraryEdit edit(*this);
    // Collections reference the installed library. They never duplicate files
    // or remove a title from its original page.
    std::map<std::string, Game> library;
    for (int page = 0; page < kPageCount; ++page)
        for (const Game& game : m_pages[page]) library.emplace(idText(game.id), game);
    for (int page = kPageCount; page < Settings::kMaxPages; ++page) {
        const std::uint64_t selected = m_sels[page] >= 0 && m_sels[page] < static_cast<int>(m_pages[page].size())
            ? m_pages[page][static_cast<size_t>(m_sels[page])].id : 0;
        m_pages[page].clear();
        if (page < pageCount()) {
            for (const auto& id : m_settings.customPages[page - kPageCount].titles)
                if (const auto it = library.find(id); it != library.end()) m_pages[page].push_back(it->second);
        }
        m_sels[page] = 0;
        for (size_t i = 0; i < m_pages[page].size(); ++i)
            if (m_pages[page][i].id == selected) m_sels[page] = static_cast<int>(i);
    }
    if (m_page >= pageCount() || pageHidden(m_page)) m_page = firstShownPage();
    m_scroll = static_cast<float>(sel());
}

void CardsActivity::openCustomPages() {
    std::vector<MenuItem> items;
    if (m_settings.customPages.size() < Settings::kMaxCustomPages)
        items.push_back(action("Create page", [this]() {
            askText("New page", "Name your collection", "", 32, [this](const std::string& input) {
                std::string name = input;
                const auto first = name.find_first_not_of(" \r\n\t");
                if (first == std::string::npos) return;
                name = name.substr(first, name.find_last_not_of(" \r\n\t") - first + 1);
                if (m_settings.customPages.size() >= Settings::kMaxCustomPages) return;
                m_settings.customPages.push_back({name, {}});
                m_settings.normalizePages();
                m_settings.save();
                rebuildCustomPages();
                goToPage(pageCount() - 1);
                say("Page created. Use + on a game or app to add it to your page.");
            });
        }));
    for (int page = kPageCount; page < pageCount(); ++page) {
        if (m_settings.customPages[page - kPageCount].genre) continue; // (Settings > Home > Genre pages has those)
        items.push_back(action(pageName(page), [this, page]() { editCustomPage(page); }));
        items.back().detail = trf("{n} games and apps", {std::to_string(m_pages[page].size())});
    }
    items.push_back(action("Back", [] {}));
    openMenu("Custom pages", std::move(items));
}

void CardsActivity::editCustomPage(int page) {
    if (page < kPageCount || page >= pageCount()) return;
    openMenu(pageName(page), {
        action("Open page", [this, page]() {
            auto& hidden = m_settings.hiddenPages;
            hidden.erase(std::remove(hidden.begin(), hidden.end(), page), hidden.end());
            m_settings.save();
            refreshGameCardPresentation(); // (shown again: its moved games off their pages again)
            goToPage(page);
        }),
        action("Rename page", [this, page]() {
            askText("Rename page", "Give this collection a name", pageName(page), 32, [this, page](const std::string& name) {
                if (page >= pageCount() || name.find_first_not_of(" \t\r\n") == std::string::npos) return;
                m_settings.customPages[page - kPageCount].name = name;
                m_settings.save();
                openCustomPages();
            });
        }),
        action("Delete page", [this, page]() {
            openMenu("Delete this page? Your games and apps stay installed.", {
                action("Delete page", [this, page]() {
                    if (page >= pageCount()) return;
                    LibraryEdit edit(*this); // (shown again without it: its moved games back on their pages)
                    const bool hadMoved = !m_settings.customPages[page - kPageCount].moved.empty();
                    eraseCustomPage(page);
                    m_settings.normalizePages();
                    m_settings.save();
                    rebuildCustomPages();
                    requeueArt();
                    openCustomPages();
                    if (hadMoved) say("The games moved to that page are back on their own pages.");
                }, true), action("Cancel", [] {})});
        }, true), action("Back", [this]() { openCustomPages(); })});
}

// + > Move to… > Add a copy to a page…: the card onto a custom page as a copy;
// it stays where it is too. B: back to the + sheet's Move to….
void CardsActivity::addToCustomPage(const Game& game) {
    std::vector<MenuItem> items;
    for (int page = kPageCount; page < pageCount(); ++page)
        if (!m_settings.customPages[page - kPageCount].genre) // (made from genres: they'd be undone)
        items.push_back(action(pageName(page), [this, page, game]() {
            LibraryEdit edit(*this);
            const std::string id = idText(game.id);
            auto& custom = m_settings.customPages[page - kPageCount];
            if (std::find(custom.titles.begin(), custom.titles.end(), id) == custom.titles.end()) custom.titles.push_back(id);
            m_settings.save();
            rebuildCustomPages();
            requeueArt();
            say(trf("{game} added to {page}", {game.name, pageName(page)}));
        }));
    items.push_back(action("Create a page", [this]() { openCustomPages(); }));
    openMenu("Add a copy to a page…", std::move(items));
    const std::uint64_t id = game.id;
    m_menuBack = [this, id]() { // (openMenu starts it empty)
        const Game* now = current();
        if (!now || now->id != id) return; // (the sheet is for the card chosen)
        openOptions();
        if (m_optOpen) showOptionLevel(plus::Level::MoveTo);
    };
}

void CardsActivity::notifyCard(std::string title, std::string message, std::string glyph) {
    if (glyph == "pad" && (m_locked || m_asleep)) return;
    if (glyph != "discord") {
        const std::string kind = glyph == "trophy" ? "achievement" : glyph == "pad" ? "controller" : "system";
        std::lock_guard<std::mutex> guard(m_mu);
        m_notifyOut.push_back({kind, title, message});
        ++m_unread;
    }
    if (!m_settings.notificationCards) { say(message); return; }
    if (m_notices.size() >= 8) m_notices.pop_front();
    m_notices.push_back({std::move(title), std::move(message), std::move(glyph)});
}

void CardsActivity::updateNotices(float dt) {
    if (!m_settings.notificationCards) { m_notices.clear(); m_notice = {}; }
    if (m_notice.title.empty() && !m_notices.empty()) {
        m_notice = std::move(m_notices.front());
        m_notices.pop_front();
        m_noticeAge = 0.f;
    }
    if (!m_notice.title.empty()) {
        m_noticeAge += dt;
        if (m_noticeAge >= 5.f) m_notice = {};
    }
    const int battery = m_battery.empty() ? -1 : std::atoi(m_battery.c_str());
    if (m_charging || battery > 25) m_lastBatteryNotice = 101;
    if (battery >= 0 && !m_charging) {
        const int threshold = battery <= 5 ? 5 : battery <= 10 ? 10 : battery <= 20 ? 20 : 101;
        if (threshold < m_lastBatteryNotice) {
            m_lastBatteryNotice = threshold;
            notifyCard("Battery low", trf("{n}% remaining. Connect the charger.", {std::to_string(battery)}), "power");
        }
    }
    m_controllerCheckIn -= dt;
    if (m_controllerCheckIn > 0.f) return;
    m_controllerCheckIn = 1.f;
    int controllers = 0;
    for (int id = 0; id < 8; ++id)
        if (hidGetNpadStyleSet(static_cast<HidNpadIdType>(id)) & ~HidNpadStyleTag_NpadHandheld) ++controllers;
    // Handheld is the Joy-Cons on the rails, not a wireless connection event.
    const int change = m_controllerNotices.observe(controllers, m_locked, m_asleep);
    if (change)
        notifyCard(change > 0 ? "Controller connected" : "Controller disconnected",
                   trf("{n} connected", {std::to_string(controllers)}), "pad");
}

void CardsActivity::drawNotificationCard(nxui::Renderer& r) {
    const bool transferring = m_storageJob.valid();
    const Notice display = transferring ? Notice{"Moving software", trf("{game}: please wait until the transfer finishes.", {m_storageGame}), "copy"} : m_notice;
    if (display.glyph == "pad" && (m_locked || m_asleep)) return;
    if (display.title.empty() || (!m_settings.notificationCards && !transferring) || m_leaving) return;
    const float a = transferring ? 1.f : std::min(1.f, m_noticeAge / 0.22f) * std::min(1.f, (5.f - m_noticeAge) / 0.3f);
    const float entrance = m_settings.motion ? 1.f - easeOut(a) : 0.f;
    const nxui::Rect panel{780.f + 480.f * entrance, 108.f, 460.f, 122.f};
    r.drawRoundedRect({panel.x - 4.f, panel.y + 8.f, panel.width + 8.f, panel.height + 8.f},
                      nxui::Color(0.f, 0.f, 0.f, 0.28f * a), 27.f);
    frost(r, panel, 24.f, nxui::Color(0.07f, 0.09f, 0.14f, 0.96f * a));
    r.drawRoundedRectOutline(panel, accent(0.65f * a), 24.f, 1.5f);
    // The icon on its own at the left; the name, then the message clear of it, in one column.
    r.drawCircle({panel.x + 42.f, panel.y + 56.f}, 25.f, accent(0.18f * a));
    icon(r, display.glyph.c_str(), panel.x + 42.f, panel.y + 56.f, 27.f, accent(a));
    const float textX = panel.x + 84.f, textW = panel.x + panel.width - 24.f - textX;
    textMid(r, m_fLabel, fit(m_fLabel, display.title, textW), textX, panel.y + 30.f, kWhite.withAlpha(a));
    size_t cut = display.text.size();
    while (cut > 0 && measured(m_fBody, display.text.substr(0, cut)).x > textW) {
        const auto space = display.text.rfind(' ', cut - 1);
        if (space == std::string::npos) break;
        cut = space;
    }
    textMid(r, m_fBody, fit(m_fBody, display.text.substr(0, cut), textW), textX, panel.y + 66.f, kMuted.withAlpha(a));
    if (cut < display.text.size())
        textMid(r, m_fBody, fit(m_fBody, display.text.substr(cut + 1), textW), textX, panel.y + 90.f, kMuted.withAlpha(a));
    if (!transferring) r.drawRoundedRect({panel.x + 24.f, panel.y + panel.height - 6.f, (panel.width - 48.f) * std::max(0.f, 1.f - m_noticeAge / 5.f), 2.f}, accent(0.7f * a), 1.f);
}

void CardsActivity::readStorage(bool withTitles) {
    m_storageWantTitles |= withTitles;
    if (m_storageReadJob.valid()) return; // (updateStorage asks again when it's done)
    std::set<std::uint64_t> titles;
    if (m_storageWantTitles) // (a call for each title: only for the list, not at every Settings)
        for (int page = 0; page < kPageCount; ++page)
            for (const auto& game : m_pages[page])
                if (game.path.empty() && game.action.empty()) titles.insert(game.id);
    m_storageWantTitles = false;
    m_storageReadJob = std::async(std::launch::async, [titles]() {
        offScreenCore();
        StorageSnapshot result;
        const Result initialized = nsInitialize();
        for (int i = 0; i < 2; ++i) {
            s64 total = 0, free = 0;
            const Result rc = R_FAILED(initialized) ? initialized
                : nsGetStorageSize(i == 0 ? NcmStorageId_BuiltInUser : NcmStorageId_SdCard, &total, &free);
            if (R_SUCCEEDED(rc) && total >= 0 && free >= 0 && free <= total) {
                char text[80];
                constexpr double kGb = 1024.0 * 1024.0 * 1024.0; // (as System Settings counts)
                std::snprintf(text, sizeof(text), "%.1f", static_cast<double>(free) / kGb);
                const std::string left = text;
                std::snprintf(text, sizeof(text), "%.1f", static_cast<double>(total) / kGb);
                result.summary[i] = trf("{free} GB free of {total} GB", {left, text});
            } else result.summary[i] = "Unavailable";
        }
        if (R_SUCCEEDED(initialized)) for (const auto id : titles) {
            bool console = false, sd = false, card = false;
            s32 count = 0, offset = 0;
            do {
                NsApplicationContentMetaStatus statuses[64]{};
                const Result rc = nsListApplicationContentMetaStatus(id, offset, statuses, 64, &count);
                if (R_FAILED(rc) || count < 0 || count > 64) break;
                for (s32 i = 0; i < count; ++i) {
                    console |= statuses[i].storageID == NcmStorageId_BuiltInUser;
                    sd |= statuses[i].storageID == NcmStorageId_SdCard;
                    card |= statuses[i].storageID == NcmStorageId_GameCard;
                }
                offset += count;
            } while (count == 64);
            result.locations[id] = console && sd ? "Console + microSD" : console ? "Console memory"
                                 : sd ? "microSD card" : card ? "Game card" : "Unavailable";
        }
        if (R_SUCCEEDED(initialized)) nsExit();
        threadDone();
        return result;
    });
}

void CardsActivity::openStorage() {
    readStorage(true);
    std::vector<MenuItem> items;
    items.push_back(info("Console memory", [this]() { return m_storageSummary[0]; }));
    items.push_back(info("microSD card", [this]() { return m_storageSummary[1]; }));
    std::map<std::string, Game> installed;
    for (int page = 0; page < kPageCount; ++page)
        for (const Game& game : m_pages[page])
            if (game.path.empty() && game.action.empty()) installed.emplace(game.name + idText(game.id), game);
    for (const auto& [key, game] : installed) {
        items.push_back(action(game.name, [this, game]() {
            openMenu(trf("Move {game}", {game.name}), {
                action("To microSD card", [this, game]() { moveSoftware(game, true); }),
                action("To console memory", [this, game]() { moveSoftware(game, false); }),
                action("Back", [this]() { openStorage(); })});
        }));
        items.back().value = [this, id = game.id]() {
            const auto at = m_storageLocations.find(id);
            return at != m_storageLocations.end() ? at->second : std::string("Reading...");
        };
    }
    openMenu("Storage — installed software", std::move(items));
}

bool CardsActivity::softwareBusy(std::uint64_t id) const {
    if (runningId() == id) return true;
#ifdef SWITCHU_MENU
    if (m_launcher.suspendedTitleId() == id) return true;
#endif
    u64 ownTitle = 0;
    return R_SUCCEEDED(svcGetInfo(&ownTitle, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0)) && ownTitle == id;
}

void CardsActivity::moveSoftware(const Game& game, bool toSd) {
    if (m_storageJob.valid() || m_deleteJob.valid()) { say("Another software operation is already running."); return; }
    // A borrowed game's homebrew still has that installed title open.
    if (softwareBusy(game.id)) { say("Close this software before moving it."); return; }
    openMenu(trf(toSd ? "Move {game} to microSD?" : "Move {game} to console memory?", {game.name}), {
        action("Move software (save data stays on console)", [this, game, toSd]() {
            if (m_storageJob.valid() || m_deleteJob.valid() || softwareBusy(game.id)) {
                say("Close this software and wait for other operations to finish first.");
                return;
            }
            m_storageGame = game.name;
            m_storageJob = std::async(std::launch::async, [id = game.id, toSd]() {
                offScreenCore();
                const Result rc = switchu::storage::moveApplication(id, toSd ? NcmStorageId_SdCard : NcmStorageId_BuiltInUser);
                threadDone();
                return rc;
            });
            say(trf("Moving {game}. Keep the microSD card inserted until the transfer finishes.", {game.name}));
        }), action("Cancel", [this]() { openStorage(); })});
}

void CardsActivity::updateStorage() {
    if (m_storageReadJob.valid() && m_storageReadJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto snapshot = m_storageReadJob.get();
        m_storageSummary = std::move(snapshot.summary);
        if (!snapshot.locations.empty()) m_storageLocations = std::move(snapshot.locations);
        if (m_storageWantTitles) readStorage();
    }
    if (!m_storageJob.valid()) return;
    if (m_storageJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    const auto rc = m_storageJob.get();
    if (R_SUCCEEDED(rc)) {
        notifyCard("Software moved", trf("{game} has been transferred.", {m_storageGame}), "copy");
        reloadGames();
        readStorage();
    } else {
        char code[32];
        std::snprintf(code, sizeof(code), " (0x%08X)", rc);
        notifyCard("Transfer could not finish", trf("Check destination space and close the software, then try again.{code}", {code}), "copy");
    }
}

} // namespace cards

void cards::CardsActivity::onAfterPresent(nxui::Renderer&) {
#ifdef SWITCHU_MENU
    if (m_wakeStart && m_wakePresentedFrames < 3 && ++m_wakePresentedFrames == 3) {
        app().gpu().waitIdle();
        switchu::menu::smi_cmd::sendSimple(switchu::smi::SystemMessage::LockFramePresented);
    }
#endif
}
