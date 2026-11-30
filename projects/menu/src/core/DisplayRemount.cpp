#include "core/DisplayRemount.hpp"

#ifdef HOMENX_OWN_DISPLAY
#include "core/DebugLog.hpp"
#include <nxui/Application.hpp>
#include <nxui/core/GpuDevice.hpp>
#include <switchu/remount_edge.hpp>
#include <switch.h>
#include <sys/stat.h>
#include <atomic>
#include <filesystem>
#include <fstream>

// libnx's vi.c: `__attribute__((weak)) u64 __nx_vi_layer_id = 0;` - the layer
// viCreateLayer opens instead of asking am for a new managed one.
extern "C" u64 __nx_vi_layer_id;

namespace homenx::display {
namespace {

constexpr const char* kRequestPath = "sdmc:/config/switch-frame-tap/need_capture_remount";
constexpr u64 kPollNs = 500'000'000ULL;       // the protocol's ~500 ms
constexpr u64 kRetryNs = 1'000'000'000ULL;    // a remount that failed: try again each second
// Crash marker, as main.cpp's resolution.try: written before the old swapchain
// goes, removed once a frame was presented on the new one (or HOME exits
// cleanly). deko3d traps on any failed binder call in the swapchain (create:
// nwindowConfigureBuffer; every frame: dequeue/queue - dk_swapchain.cpp,
// dk_device.cpp RaiseError), and after a remount every one of them goes
// through Switch Frame Tap's mitm. One that fails there would crash HOME ~23 s
// into every boot; with the marker the next HOME start skips the remount.
constexpr const char* kCrashMarker = "sdmc:/config/CardsNX/remount.try";
// Kept for 30 s after the first present on the new swapchain, not just to it:
// the sysmodule starts its capture once binder geometry came, so the frames
// right after the remount are the riskiest dequeue/queue calls.
constexpr u64 kMarkerKeepNs = 30'000'000'000ULL;
// A HOME crash (qlaunch's place) ends the boot, so the next HOME start is the
// next boot: a disable that lasted one start would crash every other boot.
// The marker becomes this file, and while it exists HOME never remounts.
constexpr const char* kDisabledFile = "sdmc:/config/CardsNX/remount.off";

ViDisplay g_display{};
ViLayer g_layer{};
NWindow g_window{};
bool g_open = false;          // vi + display + layer + window all open
u64 g_layerId = 0;            // am's managed layer from boot: reopened on a remount

std::atomic<bool> g_requested{false}; // watcher -> main thread: one appearance seen
std::atomic<bool> g_stop{false};
Thread g_thread{};
bool g_threadStarted = false;
alignas(0x1000) u8 g_threadStack[0x8000];

bool g_retrying = false;      // a remount left no swapchain: retried from the turn hook
u64 g_retryAtTick = 0;
u32 g_failures = 0;
u64 g_remountStartTick = 0;
u32 g_reopenLayerFailures = 0;
u64 g_firstPresentTick = 0;   // != 0: the marker goes kMarkerKeepNs after this
// This many failed reopens in a row: remount.off, as after a crash (below).
constexpr u32 kDisableAfterFailures = 10;

// The first, then one in 30: a retry each second would otherwise fill menu.log.
bool logThisOne(u32 n) { return n <= 1 || n % 30 == 0; }

void clearCrashMarker() {
    std::error_code ec;
    std::filesystem::remove(kCrashMarker, ec);
}

// The crash marker becomes remount.off (kDisabledFile). FS RenameFile fails when
// the target exists, so an existing remount.off is kept and only the marker
// goes; a failed rename (or no marker, e.g. its write failed) creates
// remount.off instead. The marker is removed only once remount.off is really
// there: otherwise it stays, and the next HOME start tries again.
// Returns whether remount.off exists now.
bool crashMarkerToDisabled() {
    std::error_code ec;
    if (!std::filesystem::exists(kDisabledFile, ec)) {
        std::filesystem::rename(kCrashMarker, kDisabledFile, ec);
        if (!std::filesystem::exists(kDisabledFile, ec)) std::ofstream(kDisabledFile) << "1";
    }
    if (!std::filesystem::exists(kDisabledFile, ec)) return false;
    std::filesystem::remove(kCrashMarker, ec);
    return true;
}

// GpuDevice's first-frame hook (endFrame, main thread): starts the 30 s.
void noteFirstPresent() { g_firstPresentTick = armGetSystemTick(); }

// The steps of libnx's __nx_win_init (nx/source/display/default_window.c), in
// its order, undoing what was opened when one fails, but returning the rc
// instead of aborting so a remount can keep HOME running. `reuseLayerId` != 0
// opens that managed layer again (viCreateLayer -> OpenLayer) instead of
// asking am for another one (appletCreateManagedDisplayLayer): a second
// managed layer for the same applet is not something HOME has ever done, the
// old one would stay behind it. If reopening it fails, a new one is asked for.
Result openWindow(u64 reuseLayerId, const char** step) {
    Result rc = viInitialize(ViServiceType_Default);
    if (R_FAILED(rc)) { *step = "viInitialize"; return rc; }
    rc = viOpenDefaultDisplay(&g_display);
    if (R_FAILED(rc)) { *step = "viOpenDefaultDisplay"; viExit(); return rc; }

    __nx_vi_layer_id = reuseLayerId;
    rc = viCreateLayer(&g_display, &g_layer);
    __nx_vi_layer_id = 0;
    if (R_FAILED(rc) && reuseLayerId != 0) {
        ++g_reopenLayerFailures;
        if (logThisOne(g_reopenLayerFailures))
            DebugLog::log("[sftap] reopening layer %llu failed rc=0x%X (%u times): asking am for a new one",
                          static_cast<unsigned long long>(reuseLayerId), rc, g_reopenLayerFailures);
        rc = viCreateLayer(&g_display, &g_layer);
    }
    if (R_FAILED(rc)) { *step = "viCreateLayer"; viCloseDisplay(&g_display); viExit(); return rc; }
    // Known from here on, before any later step can fail: a retry reopens
    // this layer instead of asking am for one more each second (a closed
    // managed layer stays am's until the applet exits).
    g_layerId = g_layer.layer_id;

    rc = viSetLayerScalingMode(&g_layer, ViScalingMode_FitToLayer);
    if (R_FAILED(rc)) *step = "viSetLayerScalingMode";
    if (R_SUCCEEDED(rc)) {
        rc = nwindowCreateFromLayer(&g_window, &g_layer);
        if (R_FAILED(rc)) *step = "nwindowCreateFromLayer";
    }
    if (R_FAILED(rc)) {
        viCloseLayer(&g_layer);
        viCloseDisplay(&g_display);
        viExit();
        return rc;
    }
    // libnx's default size; GpuDevice sets 1920x1080 itself on a TV at boot,
    // and deko3d's swapchain sets the framebuffers' size on every window.
    nwindowSetDimensions(&g_window, 1280, 720);
    g_open = true;
    return 0;
}

// __nx_win_exit's steps. viExit must take vi's refcount to 0 (nothing else in
// the menu opens vi): only then does the next viInitialize ask sm for a new
// vi:m session, which is the one Switch Frame Tap's mitm wraps.
void closeWindow() {
    if (!g_open) return;
    nwindowClose(&g_window);
    const Result rcLayer = viCloseLayer(&g_layer);
    const Result rcDisplay = viCloseDisplay(&g_display);
    viExit();
    g_open = false;
    if (R_FAILED(rcLayer) || R_FAILED(rcDisplay))
        DebugLog::log("[sftap] closing the old display: layer rc=0x%X display rc=0x%X", rcLayer, rcDisplay);
}

void watchThread(void*) {
    switchu::RemountEdge edge;
    while (!g_stop.load(std::memory_order_acquire)) {
        struct stat st;
        if (edge.observe(stat(kRequestPath, &st) == 0))
            g_requested.store(true, std::memory_order_release);
        for (u64 slept = 0; slept < kPollNs && !g_stop.load(std::memory_order_acquire); slept += 50'000'000ULL)
            svcSleepThread(50'000'000ULL);
    }
}

u64 msSince(u64 tick) { return armTicksToNs(armGetSystemTick() - tick) / 1'000'000ULL; }

void failed(const char* step, Result rc) {
    ++g_failures;
    g_retrying = true;
    g_retryAtTick = armGetSystemTick() + armNsToTicks(kRetryNs);
    if (logThisOne(g_failures))
        DebugLog::log("[sftap] remount requested -> failed at %s rc=0x%X (try %u; HOME keeps running, not drawing, retry in 1 s)",
                      step, rc, g_failures);
    // Still retried (HOME has no display otherwise), but the next boots must
    // not go through this again: a remount that cannot get a swapchain back in
    // 10 s will not do better on the next boot.
    if (g_failures == kDisableAfterFailures) {
        const bool off = crashMarkerToDisabled();
        DebugLog::log("[sftap] %u failed reopens in a row: %s", g_failures,
                      off ? "remount disabled for the next boots (remount.off written)" : "could not write remount.off");
    }
}

// Main thread, outside a frame. Opens what is missing and makes the swapchain.
void reopen(nxui::Application& app) {
    nxui::GpuDevice& gpu = app.gpu();
    if (!g_open) {
        const char* step = "?";
        const Result rc = openWindow(g_layerId, &step);
        if (R_FAILED(rc)) { failed(step, rc); return; }
    }
    if (!gpu.makeSwapchain()) { failed("makeSwapchain", MAKERESULT(Module_Libnx, LibnxError_BadGfxInit)); return; }
    // Asked again while this one was under way: the session just made is
    // already new, no second remount for it.
    g_requested.store(false, std::memory_order_release);
    DebugLog::log("[sftap] remount requested -> done in %llu ms (layer %llu%s)",
                  static_cast<unsigned long long>(msSince(g_remountStartTick)),
                  static_cast<unsigned long long>(g_layerId),
                  g_failures ? ", after retries" : "");
    g_retrying = false;
    g_failures = 0;
    // The marker goes 30 s after the first frame shown on the new swapchain
    // (onTurn). (The boot's resolution hook fired long ago: initialize()
    // presents a frame, so the first-frame hook is free.)
    nxui::GpuDevice::setFirstFrameHook(noteFirstPresent);
    app.requestRedraw(); // the new layer shows nothing until the next present
}

void onTurn(nxui::Application& app) {
    // Zero on almost every turn: one compare. Otherwise one tick read.
    if (g_firstPresentTick != 0 && armGetSystemTick() - g_firstPresentTick >= armNsToTicks(kMarkerKeepNs)) {
        g_firstPresentTick = 0;
        clearCrashMarker();
        DebugLog::log("[sftap] remount ok: 30 s of frames on the new display, %s removed", kCrashMarker);
    }
    if (g_retrying) {
        if (armGetSystemTick() >= g_retryAtTick) reopen(app);
        return;
    }
    // The only cost on an ordinary turn: one atomic load.
    if (!g_requested.load(std::memory_order_relaxed)) return;
    g_requested.store(false, std::memory_order_relaxed);
    g_remountStartTick = armGetSystemTick();
    DebugLog::log("[sftap] remount request seen: reopening the display (layer %llu)",
                  static_cast<unsigned long long>(g_layerId));
    g_firstPresentTick = 0; // a new remount: its own 30 s from its own first present
    if (!(std::ofstream(kCrashMarker) << "1")) // see kCrashMarker
        DebugLog::log("[sftap] could not write %s: remounting without the crash marker", kCrashMarker);
    // 1. GPU idle, swapchain gone (its buffers released from the window).
    app.gpu().dropSwapchain();
    // 2. Window, layer, display, vi session closed: the old binder session
    //    (made before the mitm) is gone with them.
    closeWindow();
    // 3. A new vi session (through the mitm now), the same managed layer, a
    //    new window, and a swapchain on the same framebuffers: deko3d
    //    registers them on the window (setPreallocatedBuffer), which is the
    //    geometry Switch Frame Tap waits for.
    reopen(app);
}

} // namespace

void initWindow() {
    const char* step = "?";
    const Result rc = openWindow(0, &step);
    if (R_FAILED(rc)) {
        DebugLog::log("[menu] display init failed at %s rc=0x%X", step, rc);
        diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_BadGfxInit)); // as __nx_win_init
    }
}

void exitWindow() {
    if (g_threadStarted) {
        g_stop.store(true, std::memory_order_release);
        threadWaitForExit(&g_thread);
        threadClose(&g_thread);
        g_threadStarted = false;
    }
    // A clean exit is not a crash (reboots are frequent): the marker just
    // goes - also inside the 30 s, once the new swapchain has presented. Only
    // a remount that never got a swapchain back (still retrying) is turned
    // into remount.off: clearing the marker then would let the next boot
    // remount into the same invisible display again.
    const bool noSwapchain = g_retrying;
    closeWindow();
    if (!noSwapchain) {
        clearCrashMarker(); // whatever a remount did, it didn't crash HOME
    } else {
        const bool off = crashMarkerToDisabled();
        DebugLog::log("[sftap] exit while the remount had no swapchain back: %s",
                      off ? "remount disabled for the next boots" : "could not write remount.off, marker kept");
    }
}

void beforePowerOff() {
    // A reboot or power-off asked for from the menu ends HOME without
    // __appExit, so exitWindow's clean-exit rule never ran and a reboot inside
    // a remount's 30 s left the marker: the next boot took it for a crash and
    // turned remounts off for good (menu.log 2026-11-29: "requesting reboot"
    // 23 s after a remount that was presenting, then remount.off all day).
    // Same decision as exitWindow: a swapchain came back -> not a crash.
    if (g_retrying) return; // no swapchain back: the marker stays, as on exit
    g_firstPresentTick = 0;
    std::error_code ec;
    if (!std::filesystem::exists(kCrashMarker, ec)) return;
    clearCrashMarker();
    DebugLog::log("[sftap] power off / reboot inside a remount's 30 s: not a crash, %s removed", kCrashMarker);
}

void startRemountWatch() {
    nxui::GpuDevice::setWindow(&g_window);
    nxui::Application::setTurnHook(onTurn);
    std::error_code ec;
    if (std::filesystem::exists(kCrashMarker, ec)) {
        const bool off = crashMarkerToDisabled(); // the marker stays unless remount.off is there
        DebugLog::log("[sftap] the last HOME crashed during or after a display remount (%s was still there)",
                      kCrashMarker);
        if (!off) {
            // the marker stays, so the next start tries again; no remount now
            DebugLog::log("[sftap] could not write %s: remount off for this start", kDisabledFile);
            return;
        }
    }
    // Every start while it exists (the window is ours all the same; only the
    // watcher stays off).
    if (std::filesystem::exists(kDisabledFile, ec)) {
        DebugLog::log("[sftap] remount disabled: delete %s to turn it back on", kDisabledFile);
        return;
    }
    // A plain file check off the render thread: the poll itself never waits
    // on the frame. (The menu has one FS session, __nx_fs_num_sessions = 1, so
    // a stat stuck on the SD card can still hold up file access elsewhere.)
    // Below the main thread's priority (0x2C).
    const Result rc = threadCreate(&g_thread, watchThread, nullptr, g_threadStack, sizeof(g_threadStack), 0x3B, -2);
    if (R_SUCCEEDED(rc) && R_SUCCEEDED(threadStart(&g_thread))) {
        g_threadStarted = true;
    } else {
        if (R_SUCCEEDED(rc)) threadClose(&g_thread);
        DebugLog::log("[sftap] remount watcher not started rc=0x%X: Switch Frame Tap's requests are ignored", rc);
    }
}

} // namespace homenx::display
#endif
