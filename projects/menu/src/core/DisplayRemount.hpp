#pragma once
// HOME's display (vi session, managed layer, window), opened by the menu itself
// instead of libnx's __nx_win_init, so it can be opened again when Switch Frame
// Tap asks (sdmc:/config/switch-frame-tap/need_capture_remount).
//
// Why: the Switch Frame Tap sysmodule starts ~23 s after boot, after HOME has
// made its vi session. Its vi mitm then never sees HOME's binder calls
// (setPreallocatedBuffer, queueBuffer) and the stream has to guess finished
// frames (seeded content-sync, ~14 fps against ~60 fps with binders). A vi
// session made after the mitm exists passes through it.
//
// Only the library-applet HOME on deko3d (the homebrew .nro and the SDL2
// backend keep libnx's default window).
#if !defined(SWITCHU_HOMEBREW) && defined(NXUI_BACKEND_DEKO3D)
#define HOMENX_OWN_DISPLAY 1

namespace homenx::display {

// __appInit: what libnx's __nx_win_init did (and the same abort when it
// fails: HOME can't run without a screen).
void initWindow();
// __appExit: stops the request watcher, closes the window and vi.
void exitWindow();
// main(), before app.initialize(): hands the window to nxui's GpuDevice,
// installs the turn hook and starts the request watcher - unless remounts are
// off: a HOME that crashed during or within 30 s of a remount leaves
// sdmc:/config/CardsNX/remount.try, which the next start turns into
// remount.off; while remount.off exists HOME never remounts (delete it to
// turn remounts back on).
void startRemountWatch();
// Before a reboot or power-off the menu asks for (those end HOME without
// __appExit): a remount whose swapchain came back is not a crash, so its
// crash marker goes, as exitWindow does on a clean exit.
void beforePowerOff();

} // namespace homenx::display

#endif
