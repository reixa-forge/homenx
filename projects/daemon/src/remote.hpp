#pragma once
// The companion app's remote: a virtual Pro Controller (hid:dbg's HDLS, as sys-botbase does), the
// keyboard (typing into the Switch's own keyboard, which takes a USB keyboard), brightness, and
// rumble to find the Switch.
#include <switch.h>
#include <malloc.h>
#include <algorithm>
#include <string>

namespace switchu::daemon::remote {

inline bool g_dbg = false, g_pad = false, g_lbl = false, g_hid = false;
inline void* g_work = nullptr;
inline HiddbgHdlsSessionId g_session{};
inline HiddbgHdlsHandle g_handle{};
inline HiddbgHdlsState g_state{};
inline u64 g_usedAt = 0, g_pressAt = 0;

inline u64 nowMs() { return armTicksToNs(armGetSystemTick()) / 1'000'000ULL; }
inline bool dbg() {
    if (!g_dbg) g_dbg = R_SUCCEEDED(hiddbgInitialize());
    return g_dbg;
}

inline bool attach() {
    if (g_pad) return true;
    if (!dbg()) return false;
    if (!g_work) {
        void* work = _memalign_r(_REENT, 0x1000, 0x1000);
        if (!work) return false;
        if (R_FAILED(hiddbgAttachHdlsWorkBuffer(&g_session, work, 0x1000))) {
            _free_r(_REENT, work);
            return false;
        }
        g_work = work;
    }
    HiddbgHdlsDeviceInfo info{};
    info.deviceType = HidDeviceType_FullKey3;
    info.npadInterfaceType = HidNpadInterfaceType_Bluetooth;
    info.singleColorBody = RGBA8_MAXALPHA(30, 33, 41);
    info.singleColorButtons = RGBA8_MAXALPHA(230, 232, 240);
    info.colorLeftGrip = info.colorRightGrip = RGBA8_MAXALPHA(30, 33, 41);
    if (R_FAILED(hiddbgAttachHdlsVirtualDevice(&g_handle, &info))) return false;
    g_state = {};
    g_state.battery_level = 4;
    hiddbgSetHdlsState(g_handle, &g_state);
    g_pad = true;
    g_usedAt = nowMs();
    svcSleepThread(200'000'000ULL); // (the console takes a moment to see a new controller)
    return true;
}

// The phone sends the whole controller each time: the buttons held (HidNpadButton bits; HOME 18,
// Capture 19, as sys-botbase), and the sticks (-1..1).
inline void pad(u64 buttons, float x, float y, float rx, float ry) {
    if (!attach()) return;
    buttons &= 0xCFFCFULL; // A B X Y, L R ZL ZR, + -, the D-pad, HOME, Capture
    const u64 was = g_state.buttons;
    const u64 t = nowMs();
    if ((was & ~buttons) && t - g_pressAt < 70) svcSleepThread((70 - (t - g_pressAt)) * 1'000'000ULL); // a quick tap still counts
    if (buttons & ~was) g_pressAt = nowMs();
    g_state.buttons = buttons;
    g_state.analog_stick_l.x = static_cast<s32>(std::clamp(x, -1.f, 1.f) * 32767.f);
    g_state.analog_stick_l.y = static_cast<s32>(std::clamp(y, -1.f, 1.f) * 32767.f);
    g_state.analog_stick_r.x = static_cast<s32>(std::clamp(rx, -1.f, 1.f) * 32767.f);
    g_state.analog_stick_r.y = static_cast<s32>(std::clamp(ry, -1.f, 1.f) * 32767.f);
    hiddbgSetHdlsState(g_handle, &g_state);
    g_usedAt = nowMs();
}

// Nothing from the phone for 10 s: let go of what it held (it may have lost its connection). Two
// minutes: the virtual controller goes, so games only see the real ones.
inline void idle() {
    if (!g_pad) return;
    const u64 quiet = nowMs() - g_usedAt;
    if (quiet > 10000 && (g_state.buttons || g_state.analog_stick_l.x || g_state.analog_stick_l.y || g_state.analog_stick_r.x
                          || g_state.analog_stick_r.y)) {
        g_state.buttons = 0;
        g_state.analog_stick_l = g_state.analog_stick_r = {};
        hiddbgSetHdlsState(g_handle, &g_state);
    }
    if (quiet > 120000) {
        hiddbgDetachHdlsVirtualDevice(g_handle);
        g_pad = false;
    }
}

// A character as a US keyboard's key (0: none it can type).
inline int usage(char c, bool& shift) {
    shift = false;
    if (c >= 'a' && c <= 'z') return 0x04 + (c - 'a');
    if (c >= 'A' && c <= 'Z') return shift = true, 0x04 + (c - 'A');
    if (c >= '1' && c <= '9') return 0x1E + (c - '1');
    if (c == '0') return 0x27;
    if (c == '\n') return 0x28;
    if (c == ' ') return 0x2C;
    static constexpr char kPlain[] = "-=[]\\;'`,./", kShifted[] = "_+{}|:\"~<>?", kTop[] = "!@#$%^&*()";
    static constexpr int kCodes[] = {0x2D, 0x2E, 0x2F, 0x30, 0x31, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38};
    for (int i = 0; i < 11; ++i) {
        if (c == kPlain[i]) return kCodes[i];
        if (c == kShifted[i]) return shift = true, kCodes[i];
    }
    for (int i = 0; i < 10; ++i)
        if (c == kTop[i]) return shift = true, i == 9 ? 0x27 : 0x1E + i;
    return 0;
}

inline void press(int code, bool shift) {
    HiddbgKeyboardAutoPilotState down{}, up{};
    down.modifiers = shift ? HidKeyboardModifier_Shift : 0;
    down.keys[code / 64] = 1ULL << (code % 64);
    hiddbgSetKeyboardAutoPilotState(&down);
    svcSleepThread(30'000'000ULL);
    hiddbgSetKeyboardAutoPilotState(&up);
    svcSleepThread(30'000'000ULL);
}

inline void type(const std::string& text) {
    if (!dbg()) return;
    for (size_t i = 0; i < text.size() && i < 200; ++i) {
        bool shift = false;
        if (const int code = usage(text[i], shift)) press(code, shift);
    }
    hiddbgUnsetKeyboardAutoPilotState();
}

inline void key(int code) { // Enter (0x28) or Backspace (0x2A)
    if (!dbg() || (code != 0x28 && code != 0x2A)) return;
    press(code, false);
    hiddbgUnsetKeyboardAutoPilotState();
}

// Brightness 0..100 (-1: leave it); what it is now comes back.
inline int brightness(int set) {
    if (!g_lbl) g_lbl = R_SUCCEEDED(lblInitialize());
    if (!g_lbl) return -1;
    if (set >= 0) lblSetCurrentBrightnessSetting(std::clamp(set, 5, 100) / 100.f);
    float now = 0.f;
    return R_SUCCEEDED(lblGetCurrentBrightnessSetting(&now)) ? static_cast<int>(now * 100.f + 0.5f) : -1;
}

// Find my Switch: its controllers buzz, four times. (Best effort: whatever takes it.)
inline void rumble() {
    if (!g_hid) g_hid = R_SUCCEEDED(hidInitialize());
    if (!g_hid) return;
    HidVibrationDeviceHandle h[6]{};
    int n = 0;
    if (R_SUCCEEDED(hidInitializeVibrationDevices(h + n, 2, HidNpadIdType_Handheld, HidNpadStyleTag_NpadHandheld))) n += 2;
    if (R_SUCCEEDED(hidInitializeVibrationDevices(h + n, 2, HidNpadIdType_No1, HidNpadStyleTag_NpadFullKey))) n += 2;
    if (R_SUCCEEDED(hidInitializeVibrationDevices(h + n, 2, HidNpadIdType_No1, HidNpadStyleTag_NpadJoyDual))) n += 2;
    if (!n) return;
    HidVibrationValue on[6], off[6];
    for (int i = 0; i < 6; ++i) {
        on[i] = {0.9f, 160.f, 0.9f, 320.f};
        off[i] = {0.f, 160.f, 0.f, 320.f};
    }
    for (int k = 0; k < 4; ++k) {
        hidSendVibrationValues(h, on, n);
        svcSleepThread(450'000'000ULL);
        hidSendVibrationValues(h, off, n);
        svcSleepThread(250'000'000ULL);
    }
}

} // namespace switchu::daemon::remote
