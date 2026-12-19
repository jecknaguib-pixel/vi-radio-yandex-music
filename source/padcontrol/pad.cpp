// Controller volume companion for VI Radio - Yandex Music Edition 0.1.5.
//
// The mod already maps Ctrl+Up/Down to its station volume (5% per step, with
// hold-to-repeat).  Gamepads only get the B/X skip actions.  This plugin adds
// L2/LT = volume down and R2/RT = volume up while the game's radio menu is
// held open, using the mod's own station-volume setter with a 10% step.
//
// The radio wheel is hold-to-open: d-pad left on the pad, Q in a car on the
// keyboard, Left on foot (the same hold keys the mod's own input thread uses).
// The mod's X/B skip uses that same d-pad-left hold, which is why it only acts
// inside the menu.  This plugin reads the controller directly (XInput, or a
// DualSense over HID when no XInput pad is connected), checks the same hold
// key, and calls the mod's setter at yandex_radio.asi+0x26A60.  It never
// patches the mod.
//
// The setter offsets are for the exact 0.1.5 build shipped with the mod.  A
// version/signature check runs before anything is called; on any other build
// the plugin refuses to touch the setter and only logs.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdarg>
#include <string>
#include <vector>
#include <atomic>
#include <algorithm>

// ---- mod layout (0.1.5) -------------------------------------------------
static constexpr uintptr_t RVA_VERSION     = 0x919A1; // "(Yandex Music v0.1.5)"
static constexpr uintptr_t RVA_PAD_READ_B10 = 0x4A1BB;
static constexpr uintptr_t RVA_SET_VOLUME  = 0x26A60;
static constexpr uintptr_t RVA_VOL_HANDLER = 0x27B42;
static constexpr uintptr_t RVA_RADIO_STATE = 0x288B10; // 0 none, 1 car, 2 portable (context, not the open wheel)
static constexpr uintptr_t RVA_CAR_FLAG    = 0x288A90;
static constexpr uintptr_t RVA_CAR_LEVEL   = 0x206064;
static constexpr uintptr_t RVA_PORT_MENU   = 0x206060;
static constexpr uint16_t BUTTON_DPAD_LEFT = 0x0004; // XInput button layout
static constexpr int KEY_Q = 0x51; // VK_Q

static constexpr int VOLUME_STEP = 10;
static constexpr int TRIGGER_THRESHOLD = 64;
static constexpr DWORD VOLUME_HOLD_MS = 300;
static constexpr DWORD VOLUME_REPEAT_MS = 100;

// ---- process / log ------------------------------------------------------
static HMODULE g_module = nullptr;
static std::wstring g_logPath;
static CRITICAL_SECTION g_logCs;
static bool g_logCsReady = false;

static void appendLog(const std::string& line) {
    if (g_logPath.empty()) return;
    HANDLE h = CreateFileW(g_logPath.c_str(), FILE_APPEND_DATA,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD wrote = 0;
    WriteFile(h, line.data(), static_cast<DWORD>(line.size()), &wrote, nullptr);
    CloseHandle(h);
}

static void logf(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n < 0) return;
    std::string line(buf, static_cast<size_t>(std::min<int>(n, static_cast<int>(sizeof(buf)) - 1)));
    line.push_back('\n');
    if (g_logCsReady) EnterCriticalSection(&g_logCs);
    appendLog(line);
    if (g_logCsReady) LeaveCriticalSection(&g_logCs);
}

static std::wstring moduleDir() {
    wchar_t buf[32768];
    DWORD n = GetModuleFileNameW(g_module, buf, 32768);
    if (n == 0 || n >= 32768) return L"";
    std::wstring p(buf, n);
    size_t slash = p.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return L".";
    return p.substr(0, slash);
}

#ifdef PAD_TEST
// Test-only input injection: a file in the plugin folder asks the plugin to
// simulate a trigger tap or hold, so the mod's setter can be verified without
// a physical pad.  The final build does not contain this code.
static uint64_t g_testLtUntil = 0;
static uint64_t g_testRtUntil = 0;
static uint64_t g_nextTestPoll = 0;

static void pollTestFile(const std::wstring& dir, uint64_t now) {
    if (now < g_nextTestPoll) return;
    g_nextTestPoll = now + 50;
    const std::wstring path = dir + L"\\yandex_radio_pad_test.txt";
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    char buf[64];
    DWORD n = 0;
    ReadFile(h, buf, sizeof(buf) - 1, &n, nullptr);
    CloseHandle(h);
    DeleteFileW(path.c_str());
    if (n == 0) return;

    std::string cmd(buf, n);
    while (!cmd.empty() && (cmd.back() == '\r' || cmd.back() == '\n'
                            || cmd.back() == ' ' || cmd.back() == '\t')) {
        cmd.pop_back();
    }
    size_t start = 0;
    while (start < cmd.size() && (cmd[start] == ' ' || cmd[start] == '\t')) ++start;
    cmd.erase(0, start);

    if (cmd == "lt") {
        g_testLtUntil = now + 50;
        logf("pad test: LT tap");
    } else if (cmd == "rt") {
        g_testRtUntil = now + 50;
        logf("pad test: RT tap");
    } else if (cmd == "lthold") {
        g_testLtUntil = now + 1500;
        logf("pad test: LT hold 1.5 s");
    } else if (cmd == "rthold") {
        g_testRtUntil = now + 1500;
        logf("pad test: RT hold 1.5 s");
    } else if (cmd == "off") {
        g_testLtUntil = 0;
        g_testRtUntil = 0;
        logf("pad test: release");
    } else {
        logf("pad test: unknown command '%s'", cmd.c_str());
    }
}
#endif

// ---- memory reads -------------------------------------------------------
static bool readBytes(uintptr_t addr, void* buf, size_t n) {
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(addr), buf, n, &got) != 0
        && got == n;
}

static bool readU8(uintptr_t addr, uint8_t& out) {
    return readBytes(addr, &out, 1);
}

static bool readI32(uintptr_t addr, int32_t& out) {
    return readBytes(addr, &out, 4);
}

// ---- mod validation -----------------------------------------------------
static bool validateMod(uintptr_t base) {
    char version[32];
    static const char expected[] = "(Yandex Music v0.1.5)";
    if (!readBytes(base + RVA_VERSION, version, sizeof(expected))) return false;
    if (std::memcmp(version, expected, sizeof(expected)) != 0) return false;
#ifdef PAD_TEST
    logf("pad test: validate: version ok");
#endif

    static const uint8_t sigPad[] = {
        0x44, 0x0F, 0xB6, 0x35, 0x4D, 0xE9, 0x23, 0x00,
        0x45, 0x84, 0xF6, 0x0F, 0x94, 0xC0,
    };
    uint8_t got[32];
    if (!readBytes(base + RVA_PAD_READ_B10, got, sizeof(got))) return false;
    if (std::memcmp(got, sigPad, sizeof(sigPad)) != 0) return false;
#ifdef PAD_TEST
    logf("pad test: validate: b10 read ok");
#endif

    static const uint8_t sigSet[] = {
        0x55, 0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x81,
        0xEC, 0xF0, 0x00, 0x00, 0x00, 0x48, 0x8D, 0xAC,
        0x24, 0x80, 0x00, 0x00, 0x00, 0x48, 0xC7, 0x45,
    };
    if (!readBytes(base + RVA_SET_VOLUME, got, sizeof(sigSet))) return false;
    if (std::memcmp(got, sigSet, sizeof(sigSet)) != 0) return false;
#ifdef PAD_TEST
    logf("pad test: validate: volume setter ok");
#endif

    static const uint8_t sigHandler[] = {
        0x0F, 0xB6, 0x0D, 0x47, 0x0F, 0x26, 0x00, 0x84,
        0xC9, 0x0F, 0x95, 0xC1, 0x48, 0x89, 0xFA, 0x4C,
        0x8D, 0x05, 0x0C, 0xE5, 0x1D, 0x00,
    };
    if (!readBytes(base + RVA_VOL_HANDLER, got, sizeof(sigHandler))) return false;
    if (std::memcmp(got, sigHandler, sizeof(sigHandler)) != 0) return false;
#ifdef PAD_TEST
    logf("pad test: validate: volume handler ok");
#endif

    return true;
}

// ---- foreground ---------------------------------------------------------
static bool gameInFront() {
    HWND w = GetForegroundWindow();
    if (w == nullptr) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    return pid == GetCurrentProcessId();
}

// ---- XInput -------------------------------------------------------------
struct XInputGamepadRaw {
    uint16_t buttons;
    uint8_t leftTrigger;
    uint8_t rightTrigger;
    int16_t thumbLX;
    int16_t thumbLY;
    int16_t thumbRX;
    int16_t thumbRY;
};
struct XInputStateRaw {
    uint32_t packetNumber;
    XInputGamepadRaw gamepad;
};
using XInputGetStateFn = uint32_t (WINAPI*)(uint32_t, XInputStateRaw*);

static XInputGetStateFn loadXInput() {
    const wchar_t* names[] = { L"xinput1_4.dll", L"xinput9_1_0.dll", L"xinput1_3.dll" };
    for (const wchar_t* name : names) {
        HMODULE m = LoadLibraryW(name);
        if (m == nullptr) continue;
        auto f = reinterpret_cast<XInputGetStateFn>(reinterpret_cast<void*>(
            GetProcAddress(m, "XInputGetState")));
        if (f == nullptr) {
            FARPROC ordinal = GetProcAddress(m, reinterpret_cast<LPCSTR>(static_cast<uintptr_t>(2)));
            f = reinterpret_cast<XInputGetStateFn>(reinterpret_cast<void*>(ordinal));
        }
        if (f != nullptr) {
            logf("pad: XInput loaded from %ls", name);
            return f;
        }
        FreeLibrary(m);
    }
    return nullptr;
}

// ---- DualSense HID ------------------------------------------------------
static std::atomic<uint8_t> g_hidLt{ 0 };
static std::atomic<uint8_t> g_hidRt{ 0 };
static std::atomic<uint16_t> g_hidButtons{ 0 };
static std::atomic<bool> g_hidPresent{ false };
static std::atomic<bool> g_xinputConnected{ false };

static std::wstring lowerWide(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s) {
        if (c >= L'A' && c <= L'Z') out.push_back(static_cast<wchar_t>(c - L'A' + L'a'));
        else out.push_back(c);
    }
    return out;
}

static bool classifyDualSense(const std::wstring& path, bool& bluetooth) {
    const std::wstring low = lowerWide(path);
    if (low.find(L"vid_054c") != std::wstring::npos) {
        bluetooth = false;
    } else if (low.find(L"vid&0002054c") != std::wstring::npos) {
        bluetooth = true;
    } else {
        return false;
    }
    return low.find(L"0ce6") != std::wstring::npos || low.find(L"0df2") != std::wstring::npos;
}

static bool findDualSense(std::wstring& outPath, bool& outBluetooth) {
    UINT count = 0;
    if (GetRawInputDeviceList(nullptr, &count, sizeof(RAWINPUTDEVICELIST)) == static_cast<UINT>(-1)
        || count == 0) {
        return false;
    }
    std::vector<RAWINPUTDEVICELIST> list(count);
    UINT got = GetRawInputDeviceList(list.data(), &count, sizeof(RAWINPUTDEVICELIST));
    if (got == static_cast<UINT>(-1)) return false;

    for (UINT i = 0; i < got; ++i) {
        if (list[i].dwType != RIM_TYPEHID) continue;
        UINT chars = 0;
        if (GetRawInputDeviceInfoW(list[i].hDevice, RIDI_DEVICENAME, nullptr, &chars)
                == static_cast<UINT>(-1) || chars == 0) {
            continue;
        }
        std::wstring name(chars, L'\0');
        if (GetRawInputDeviceInfoW(list[i].hDevice, RIDI_DEVICENAME, name.data(), &chars)
                == static_cast<UINT>(-1)) {
            continue;
        }
        const size_t nul = name.find(L'\0');
        if (nul != std::wstring::npos) name.resize(nul);

        bool bt = false;
        if (!classifyDualSense(name, bt)) continue;

        RID_DEVICE_INFO info{};
        info.cbSize = sizeof(info);
        UINT infoSize = sizeof(info);
        if (GetRawInputDeviceInfoW(list[i].hDevice, RIDI_DEVICEINFO, &info, &infoSize)
                == static_cast<UINT>(-1)) {
            continue;
        }
        if (info.dwType != RIM_TYPEHID) continue;
        if (info.hid.usUsagePage != 1 || info.hid.usUsage != 5) continue;

        outPath = name;
        outBluetooth = bt;
        return true;
    }
    return false;
}

static bool parseDualSenseReport(bool bluetooth, const uint8_t* report, size_t len,
                                 uint8_t& lt, uint8_t& rt, uint16_t& buttons) {
    if (len < 6) return false;
    size_t buttonIndex = 0;
    if (!bluetooth) {
        if (report[0] != 0x01) return false;
        buttonIndex = 8; // USB 64-byte report
    } else if (report[0] == 0x31) {
        buttonIndex = 9; // full Bluetooth report
    } else if (report[0] == 0x01) {
        buttonIndex = 5; // short Bluetooth report
    } else {
        return false;
    }
    if (len <= buttonIndex) return false;
    lt = report[buttonIndex - 3];
    rt = report[buttonIndex - 2];
    buttons = 0;
    const uint8_t b = report[buttonIndex];
    if ((b & 0x0f) >= 5 && (b & 0x0f) <= 7) buttons |= BUTTON_DPAD_LEFT; // left, with either diagonal
    if (b & 0x40) buttons |= 0x2000; // Circle
    if (b & 0x10) buttons |= 0x4000; // Square
    return true;
}

static void closeHid(HANDLE& h, uint8_t*& buf) {
    if (h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
        h = INVALID_HANDLE_VALUE;
    }
    if (buf != nullptr) {
        delete[] buf;
        buf = nullptr;
    }
    g_hidLt.store(0);
    g_hidRt.store(0);
    g_hidButtons.store(0);
    g_hidPresent.store(false);
}

static DWORD WINAPI hidThread(LPVOID) {
    HANDLE h = INVALID_HANDLE_VALUE;
    uint8_t* buf = nullptr;
    constexpr DWORD reportLen = 256; // larger than any DualSense input report; ReadFile returns one report
    bool bluetooth = false;
    bool loggedMissing = false;

    for (;;) {
        if (g_xinputConnected.load()) {
            if (h != INVALID_HANDLE_VALUE) {
                logf("pad: XInput controller connected; DualSense HID input paused");
                closeHid(h, buf);
            }
            Sleep(250);
            continue;
        }

        if (h == INVALID_HANDLE_VALUE) {
            std::wstring path;
            if (!findDualSense(path, bluetooth)) {
                if (!loggedMissing) {
                    logf("pad: no DualSense HID pad found yet");
                    loggedMissing = true;
                }
                Sleep(500);
                continue;
            }
            loggedMissing = false;
            h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            nullptr, OPEN_EXISTING, 0, nullptr);
            if (h == INVALID_HANDLE_VALUE) {
                logf("pad: DualSense found but could not be opened (error %lu)", GetLastError());
                Sleep(1000);
                continue;
            }
            buf = new uint8_t[reportLen];
            g_hidLt.store(0);
            g_hidRt.store(0);
            g_hidPresent.store(true);
            logf("pad: DualSense found over HID (%s)", bluetooth ? "Bluetooth" : "USB");
        }

        DWORD read = 0;
        if (!ReadFile(h, buf, reportLen, &read, nullptr) || read == 0) {
            const DWORD err = GetLastError();
            logf("pad: DualSense HID read stopped (error %lu)", static_cast<unsigned long>(err));
            closeHid(h, buf);
            Sleep(500);
            continue;
        }

        uint8_t lt = 0, rt = 0;
        uint16_t buttons = 0;
        if (parseDualSenseReport(bluetooth, buf, read, lt, rt, buttons)) {
            g_hidLt.store(lt);
            g_hidRt.store(rt);
            g_hidButtons.store(buttons);
        }
    }
}

// ---- volume action ------------------------------------------------------
struct ModInfo {
    uintptr_t base = 0;
    bool valid = false;
};

static bool changeStationVolume(ModInfo& mod, bool up) {
    uint8_t carByte = 0;
    if (!readU8(mod.base + RVA_CAR_FLAG, carByte)) return false;
    const bool car = carByte != 0;
    const uintptr_t levelAddr = mod.base + (car ? RVA_CAR_LEVEL : RVA_PORT_MENU);

    int32_t raw = 0;
    if (!readI32(levelAddr, raw)) return false;
    const int oldLevel = std::clamp(static_cast<int>(raw), 0, 100);
    const int newLevel = std::clamp(oldLevel + (up ? VOLUME_STEP : -VOLUME_STEP), 0, 100);
    if (newLevel == oldLevel) return false;

    using SetStationVolumeFn = void (*)(int, int);
    auto setLevel = reinterpret_cast<SetStationVolumeFn>(
        reinterpret_cast<void*>(mod.base + RVA_SET_VOLUME));
    setLevel(car ? 1 : 0, newLevel);

    int32_t after = 0;
    if (readI32(levelAddr, after)) {
        logf("pad: %s station volume %d%% -> %d%% (%s)",
             up ? "RT" : "LT", oldLevel, static_cast<int>(after), car ? "car" : "portable");
    } else {
        logf("pad: %s station volume %d%% -> %d%% (%s)",
             up ? "RT" : "LT", oldLevel, newLevel, car ? "car" : "portable");
    }
    return true;
}

// ---- 0.1.5 sanity check ------------------------------------------------
static bool readRadioState(ModInfo& mod, uint8_t& state, uint8_t& car) {
    if (!mod.valid) return false;
    if (!readU8(mod.base + RVA_RADIO_STATE, state)) return false;
    if (!readU8(mod.base + RVA_CAR_FLAG, car)) return false;
    return true;
}

static bool keyDown(int vk) {
    return GetAsyncKeyState(vk) < 0;
}

// ---- main thread --------------------------------------------------------
static DWORD WINAPI padThread(LPVOID) {
    const std::wstring dir = moduleDir();
    if (!dir.empty()) g_logPath = dir + L"\\yandex_radio_pad.log";
    logf("pad: started (pid %lu)", static_cast<unsigned long>(GetCurrentProcessId()));

    XInputGetStateFn xi = loadXInput();
    if (xi == nullptr) logf("pad: XInput not available; DualSense HID only");

    HANDLE hHid = CreateThread(nullptr, 0, hidThread, nullptr, 0, nullptr);
    if (hHid != nullptr) CloseHandle(hHid);

    ModInfo mod;
    bool invalidLogged = false;
    bool xinputConnected[4] = { false, false, false, false };
    uint64_t nextXInputScan = 0;
    int prevSource = -1;
    bool prevActive = false;
    bool prevLt = false, prevRt = false;
    uint64_t ltRepeatAt = 0, rtRepeatAt = 0;
    uint64_t nextModCheck = 0;
    bool missingLogged = false;
#ifdef PAD_TEST
    bool testPrevFront = false;
#endif

    for (;;) {
        const uint64_t now = GetTickCount64();
#ifdef PAD_TEST
        pollTestFile(dir, now);
#endif

        // ---------- controller ----------
        bool xconn = false;
        bool xconnChanged = false;
        uint16_t xbuttons = 0;
        uint8_t lt = 0, rt = 0;
        if (xi != nullptr) {
            const bool scan = now >= nextXInputScan;
            if (scan) nextXInputScan = now + 2000; // empty XInput slots are slow to ask
            for (uint32_t i = 0; i < 4; ++i) {
                if (!xinputConnected[i] && !scan) continue;
                XInputStateRaw st{};
                const bool ok = xi(i, &st) == 0;
                if (ok != xinputConnected[i]) {
                    logf("pad: XInput controller %u %s", i + 1, ok ? "connected" : "gone");
                    xinputConnected[i] = ok;
                    xconnChanged = true;
                }
                if (ok) {
                    xconn = true;
                    xbuttons |= st.gamepad.buttons;
                    lt = std::max(lt, st.gamepad.leftTrigger);
                    rt = std::max(rt, st.gamepad.rightTrigger);
                }
            }
        }
        g_xinputConnected.store(xconn);

        int source = 0;
        uint16_t buttons = 0;
        if (xconn) {
            source = 1;
            buttons = xbuttons;
        } else if (g_hidPresent.load()) {
            source = 2;
            lt = g_hidLt.load();
            rt = g_hidRt.load();
            buttons = g_hidButtons.load();
        }

#ifdef PAD_TEST
        if (now < g_testLtUntil) lt = 255;
        if (now < g_testRtUntil) rt = 255;
#endif

        const bool sourceChanged = source != prevSource;
        if (sourceChanged) {
            const char* name = source == 1 ? "XInput" : (source == 2 ? "DualSense HID" : "none");
            logf("pad: input source: %s", name);
            prevSource = source;
        }
        if (xconnChanged || sourceChanged) {
            // The first reading after a controller or source change is a baseline.
            prevLt = lt >= TRIGGER_THRESHOLD;
            prevRt = rt >= TRIGGER_THRESHOLD;
            ltRepeatAt = rtRepeatAt = 0;
        }

        // ---------- mod ----------
        if (now >= nextModCheck) {
            nextModCheck = now + 500;
            HMODULE m = GetModuleHandleW(L"yandex_radio.asi");
            if (m == nullptr) {
                if (mod.valid || !missingLogged) {
                    logf("pad: yandex_radio.asi not loaded; waiting");
                    missingLogged = true;
                }
                mod = ModInfo{};
            } else {
                missingLogged = false;
                const uintptr_t base = reinterpret_cast<uintptr_t>(m);
                if (base != mod.base) {
                    if (validateMod(base)) {
                        mod.base = base;
                        mod.valid = true;
                        invalidLogged = false;
                        logf("pad: yandex_radio.asi v0.1.5 found at %llx",
                             static_cast<unsigned long long>(base));
                    } else {
                        mod = ModInfo{};
                        if (!invalidLogged) {
                            logf("pad: yandex_radio.asi is not the supported v0.1.5 build; "
                                 "controller volume disabled");
                            invalidLogged = true;
                        }
                    }
                }
            }
        }

        uint8_t radioState = 0, car = 0;
        const bool radioStateRead = readRadioState(mod, radioState, car);

        // ---------- triggers ----------
        const bool nowLt = lt >= TRIGGER_THRESHOLD;
        const bool nowRt = rt >= TRIGGER_THRESHOLD;
        const bool front = gameInFront();
#ifdef PAD_TEST
        if (front != testPrevFront) {
            logf("pad test: game in front=%d", front ? 1 : 0);
            testPrevFront = front;
        }
#endif
        // The radio wheel is hold-to-open.  Mirror the mod's own X/B skip
        // (d-pad left held) and the keyboard radio-wheel keys its input thread
        // uses: Q in a car, Left on foot.  The state byte is only the radio
        // context; it is 1 in a car even while the wheel is closed, so it
        // cannot be the gate on its own.
        const bool dpadLeft = (buttons & BUTTON_DPAD_LEFT) != 0;
        const bool radioKey = dpadLeft
            || (radioStateRead && radioState != 0
                && (car ? (keyDown(KEY_Q) || keyDown(VK_CAPITAL)) : keyDown(VK_LEFT)));
        const bool active = mod.valid && radioStateRead && radioState != 0 && radioKey && front;
        if (active != prevActive) {
            logf("pad: radio menu %s (state=%u car=%u)", active ? "held" : "released",
                 static_cast<unsigned>(radioState), static_cast<unsigned>(car));
            prevActive = active;
        }

        if (!active) {
            ltRepeatAt = rtRepeatAt = 0;
        } else if (nowLt && nowRt) {
            ltRepeatAt = rtRepeatAt = 0;
        } else {
            if (!nowLt) ltRepeatAt = 0;
            if (!nowRt) rtRepeatAt = 0;

            if (nowLt && !prevLt && !nowRt) {
                if (changeStationVolume(mod, false)) ltRepeatAt = now + VOLUME_HOLD_MS;
            } else if (nowRt && !prevRt && !nowLt) {
                if (changeStationVolume(mod, true)) rtRepeatAt = now + VOLUME_HOLD_MS;
            } else if (nowLt && !nowRt && ltRepeatAt != 0 && now >= ltRepeatAt) {
                if (changeStationVolume(mod, false)) ltRepeatAt = now + VOLUME_REPEAT_MS;
                else ltRepeatAt = 0;
            } else if (nowRt && !nowLt && rtRepeatAt != 0 && now >= rtRepeatAt) {
                if (changeStationVolume(mod, true)) rtRepeatAt = now + VOLUME_REPEAT_MS;
                else rtRepeatAt = 0;
            }
        }

        prevLt = nowLt;
        prevRt = nowRt;

        Sleep(10);
    }
}

extern "C" BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = hinst;
        DisableThreadLibraryCalls(hinst);
        InitializeCriticalSection(&g_logCs);
        g_logCsReady = true;
        HANDLE h = CreateThread(nullptr, 0, padThread, nullptr, 0, nullptr);
        if (h != nullptr) CloseHandle(h);
    }
    return TRUE;
}
