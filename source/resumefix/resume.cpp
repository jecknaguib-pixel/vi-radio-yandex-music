// Watchdog companion for VI Radio - Yandex Music Edition 0.1.5.
//
// Yandex Music's Electron Media Session integration can stop answering
// TryPlayAsync after a while (a known Chromium Media Session issue).  The
// base mod then logs "yandex=paused" and cannot resume playback through SMTC.
// This plugin follows the "link:" states the base writes to yandex_radio.log
// and, when the game still wants our station but Yandex Music has stayed
// paused (ours=true radio_on=true game_paused=false yandex=paused), briefly
// activates the official Yandex Music window, sends its default "k"
// Play/Pause shortcut (scancode, so the keyboard layout does not matter) and
// returns focus to the game.  It never patches the base mod.
//
// It acts only while the game window is in front, waits a few seconds after
// the paused state first appears, and gives up for that episode after a few
// attempts.  No audio capture or game memory is touched.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdarg>
#include <string>
#include <algorithm>

static HMODULE g_module = nullptr;
static std::wstring g_logPath;
static CRITICAL_SECTION g_logCs;
static bool g_logCsReady = false;

static const wchar_t* kResumeLogName = L"\\yandex_radio_resume.log";
static const wchar_t* kModLogName = L"\\yandex_radio.log";

static const DWORD PAUSED_GRACE_MS = 2500;
static const DWORD RETRY_DELAY_MS = 15000;
static const int MAX_ATTEMPTS = 3;
static const DWORD FOCUS_SETTLE_MS = 400;
static const DWORD AFTER_KEY_MS = 250;

static void appendLog(const std::wstring& path, const std::string& line) {
    if (path.empty()) return;
    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA,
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
    appendLog(g_logPath, line);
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

static std::wstring lowerAscii(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s) {
        if (c >= L'A' && c <= L'Z') out.push_back(static_cast<wchar_t>(c - L'A' + L'a'));
        else out.push_back(c);
    }
    return out;
}

// ---- finding the official Yandex Music window --------------------------
static std::wstring processImagePath(DWORD pid) {
    if (pid == 0) return L"";
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (h == nullptr) return L"";
    wchar_t buf[32768];
    DWORD size = static_cast<DWORD>(sizeof(buf) / sizeof(buf[0]));
    const BOOL ok = QueryFullProcessImageNameW(h, 0, buf, &size);
    CloseHandle(h);
    if (!ok || size == 0) return L"";
    return std::wstring(buf, size);
}

static bool isYandexMusicProcessPath(const std::wstring& path) {
    if (path.empty()) return false;
    const std::wstring low = lowerAscii(path);
    return low.find(L"\\yandexmusic\\") != std::wstring::npos
        || low.find(L"\\yandex music\\") != std::wstring::npos;
}

struct YandexWindowPick {
    HWND hwnd = nullptr;
    long long score = -1;
};

static BOOL CALLBACK enumYandexWindow(HWND hwnd, LPARAM lparam) {
    auto* pick = reinterpret_cast<YandexWindowPick*>(lparam);
    if (!IsWindowVisible(hwnd)) return TRUE;
    if (GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;
    if (GetWindowTextLengthW(hwnd) == 0) return TRUE;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    std::wstring path = processImagePath(pid);
    if (!isYandexMusicProcessPath(path)) return TRUE;

    RECT rc{};
    const bool haveRect = GetWindowRect(hwnd, &rc) != 0;
    long long area = 0;
    if (haveRect) {
        const long long w = std::max(0L, rc.right - rc.left);
        const long long h = std::max(0L, rc.bottom - rc.top);
        area = w * h;
    }
    wchar_t cls[128] = L"";
    GetClassNameW(hwnd, cls, static_cast<int>(sizeof(cls) / sizeof(cls[0])));
    long long score = area;
    if (wcscmp(cls, L"Chrome_WidgetWin_1") == 0) score += 1LL << 60;

    if (score > pick->score) {
        pick->score = score;
        pick->hwnd = hwnd;
    }
    return TRUE;
}

static HWND findYandexWindow(DWORD* outPid = nullptr) {
    YandexWindowPick pick;
    EnumWindows(enumYandexWindow, reinterpret_cast<LPARAM>(&pick));
    if (pick.hwnd != nullptr && outPid != nullptr) {
        DWORD pid = 0;
        GetWindowThreadProcessId(pick.hwnd, &pid);
        *outPid = pid;
    }
    return pick.hwnd;
}

// ---- foreground helpers ------------------------------------------------
static HWND currentForeground() {
    return GetForegroundWindow();
}

static bool waitForeground(HWND wanted, DWORD timeoutMs) {
    const ULONGLONG end = GetTickCount64() + timeoutMs;
    for (;;) {
        if (currentForeground() == wanted && IsWindow(wanted)) return true;
        if (GetTickCount64() >= end) return false;
        Sleep(10);
    }
}

static bool isGameForeground() {
    HWND fg = currentForeground();
    if (fg == nullptr) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

enum class FocusResult {
    Already,
    Plain,
    Alt,
    Failed,
};

static const char* focusResultName(FocusResult result) {
    switch (result) {
        case FocusResult::Already: return "already";
        case FocusResult::Plain: return "SetForegroundWindow";
        case FocusResult::Alt: return "Alt trick";
        case FocusResult::Failed: return "failed";
    }
    return "unknown";
}

static FocusResult forceForeground(HWND target) {
    if (target == nullptr || !IsWindow(target)) return FocusResult::Failed;
    if (currentForeground() == target) return FocusResult::Already;

    if (IsIconic(target)) {
        ShowWindow(target, SW_RESTORE);
        Sleep(80);
    }

    // While the game is in front, a plain call is normally allowed.
    SetForegroundWindow(target);
    if (waitForeground(target, 350)) return FocusResult::Plain;

    // A temporary Alt press lifts the foreground lock, just like the manual
    // Alt+Tab the player would use.
    const BYTE vkMenu = VK_MENU;
    keybd_event(vkMenu, 0, 0, 0);
    Sleep(20);
    SetForegroundWindow(target);
    Sleep(20);
    keybd_event(vkMenu, 0, KEYEVENTF_KEYUP, 0);
    if (waitForeground(target, 600)) return FocusResult::Alt;
    return FocusResult::Failed;
}

static bool sendScanEvent(BYTE scan, bool down) {
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = 0;
    input.ki.wScan = scan;
    input.ki.dwFlags = KEYEVENTF_SCANCODE | (down ? 0 : KEYEVENTF_KEYUP);
    return SendInput(1, &input, sizeof(INPUT)) == 1;
}

// Last-resort return to the game.  Before we switched to Yandex Music the
// game was the previous foreground window, so one Alt+Tab should bring it
// back even where SetForegroundWindow is locked down.
static bool altTabTo(HWND expected) {
    const bool altDown = sendScanEvent(0x38, true); // left Alt
    Sleep(60);
    const bool tabDown = sendScanEvent(0x0F, true); // Tab
    Sleep(60);
    const bool tabUp = sendScanEvent(0x0F, false);
    Sleep(60);
    const bool altUp = sendScanEvent(0x38, false);
    const bool ok = waitForeground(expected, 900);
    if (!ok) {
        logf("resume: Alt+Tab return failed (send results %d%d%d%d)",
             altDown ? 1 : 0, tabDown ? 1 : 0, tabUp ? 1 : 0, altUp ? 1 : 0);
    }
    return ok;
}

// ---- sending the Play/Pause hotkey ------------------------------------
static bool sendPlayPauseKey() {
    // 0x25 is the PC scancode of the physical K key ("k" is Yandex Music's
    // default Play/Pause shortcut).  Scancode input bypasses the active
    // keyboard layout, so it works in Russian too.
    INPUT inputs[2]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = 0;
    inputs[0].ki.wScan = 0x25;
    inputs[0].ki.dwFlags = KEYEVENTF_SCANCODE;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = 0;
    inputs[1].ki.wScan = 0x25;
    inputs[1].ki.dwFlags = KEYEVENTF_SCANCODE | KEYEVENTF_KEYUP;
    const UINT sent = SendInput(2, inputs, sizeof(INPUT));
    if (sent != 2) {
        logf("resume: SendInput failed (%u/2, error %lu)",
             static_cast<unsigned>(sent), static_cast<unsigned long>(GetLastError()));
        return false;
    }
    return true;
}

static bool activateYandexAndPressPlay(bool requireGameForeground) {
    HWND game = currentForeground();
    if (game == nullptr) return false;
    DWORD gamePid = 0;
    GetWindowThreadProcessId(game, &gamePid);
    if (requireGameForeground && gamePid != GetCurrentProcessId()) {
        logf("resume: game is not foreground; skipped");
        return false;
    }

    DWORD yandexPid = 0;
    HWND yandex = findYandexWindow(&yandexPid);
    if (yandex == nullptr) {
        logf("resume: Yandex Music window not found; skipped");
        return false;
    }
    const bool wasMinimized = IsIconic(yandex) != 0;

    const FocusResult toYandex = forceForeground(yandex);
    if (toYandex == FocusResult::Failed) {
        logf("resume: could not bring Yandex Music to the foreground");
        return false;
    }
    Sleep(FOCUS_SETTLE_MS);

    // Do not send the key unless the foreground really is the Yandex window.
    HWND fg = currentForeground();
    DWORD fgPid = 0;
    if (fg == nullptr) {
        logf("resume: no foreground window after activating Yandex Music");
        forceForeground(game);
        return false;
    }
    GetWindowThreadProcessId(fg, &fgPid);
    if (fgPid != yandexPid) {
        logf("resume: foreground changed to another process before the key; skipped");
        forceForeground(game);
        return false;
    }

    logf("resume: sending K (Yandex focus via %s, fg pid %lu)",
         focusResultName(toYandex), static_cast<unsigned long>(fgPid));
    const bool sent = sendPlayPauseKey();
    logf("resume: K send %s", sent ? "ok" : "failed");
    Sleep(AFTER_KEY_MS);

    if (wasMinimized) ShowWindow(yandex, SW_MINIMIZE);
    FocusResult toGame = forceForeground(game);
    bool restored = toGame != FocusResult::Failed;
    if (!restored) {
        logf("resume: direct return to the game failed; trying Alt+Tab");
        restored = altTabTo(game);
    }
    if (!restored) {
        logf("resume: WARNING could not return focus to the game window");
    }
    logf("resume: %s Yandex Music Play/Pause hotkey (window %llx, pid %lu; "
         "focus %s, restore %s)",
         sent ? "sent" : "failed to send",
         static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(yandex)),
         static_cast<unsigned long>(yandexPid),
         focusResultName(toYandex), restored ? "ok" : "failed");
    return sent && restored;
}

// ---- base mod log reader ----------------------------------------------
struct LinkState {
    bool want = false;
    bool paused = false;
    ULONGLONG pausedSince = 0;
    ULONGLONG nextAttempt = 0;
    int attempts = 0;
    bool loggedWaiting = false;
    bool gaveUp = false;
};

static bool parseBoolField(const std::string& text, const char* name, bool& out) {
    const std::string needle = std::string(name) + "=";
    const size_t pos = text.find(needle);
    if (pos == std::string::npos) return false;
    const size_t value = pos + needle.size();
    if (text.compare(value, 4, "true") == 0) { out = true; return true; }
    if (text.compare(value, 5, "false") == 0) { out = false; return true; }
    return false;
}

static bool parseYandexState(const std::string& text, bool& paused) {
    const size_t pos = text.find("yandex=");
    if (pos == std::string::npos) return false;
    const std::string value = text.substr(pos + 7);
    if (value.compare(0, 6, "paused") == 0) { paused = true; return true; }
    if (value.compare(0, 7, "playing") == 0) { paused = false; return true; }
    paused = false;
    return true;
}

static void resetPauseEpisode(LinkState& state) {
    state.paused = false;
    state.pausedSince = 0;
    state.attempts = 0;
    state.nextAttempt = 0;
    state.gaveUp = false;
}

static void handleLinkLine(const std::string& line, LinkState& state, ULONGLONG now) {
    const size_t marker = line.find("link: ");
    if (marker == std::string::npos) return;
    const std::string text = line.substr(marker + 6);

    bool ours = false;
    bool radioOn = false;
    bool gamePaused = false;
    bool yandexPaused = false;
    const bool oursOk = parseBoolField(text, "ours", ours);
    const bool radioOk = parseBoolField(text, "radio_on", radioOn);
    const bool gamePausedOk = parseBoolField(text, "game_paused", gamePaused);
    const bool yandexOk = parseYandexState(text, yandexPaused);

    // Ignore non-state link lines such as "link: song text -> ...".  They
    // appear around track changes and must not disturb a pending pause
    // episode.  Every real state line begins with "ours=".
    if (!oursOk) return;

    // Playback is ours and audible only while the game itself wants the
    // station: selected, radio switched on, and the game is not paused.
    const bool wanted = oursOk && ours && radioOk && radioOn &&
                        gamePausedOk && !gamePaused;
    state.want = wanted;

    if (!yandexOk &&
        text.find("waiting for Yandex media session") != std::string::npos) {
        // The media session can be absent for a moment during its own
        // recreation; never toggle the app blindly in that case.  The
        // paused-state path is the one we can verify.
        if (!state.loggedWaiting) {
            state.loggedWaiting = true;
            logf("resume: base mod is waiting for the Yandex media session");
        }
    } else if (yandexOk) {
        state.loggedWaiting = false;
    }

    if (!wanted) {
        resetPauseEpisode(state);
        return;
    }
    if (!yandexOk) {
        // "(idle)" or a line without a media-session state: do not guess.
        resetPauseEpisode(state);
        return;
    }
    if (!yandexPaused) {
        resetPauseEpisode(state);
        return;
    }

    // The base mod reports the exact stuck state:
    // ours=true radio_on=true game_paused=false yandex=paused.
    // A short pause during a track change is normal; the watcher adds a grace
    // period before acting.
    if (!state.paused) {
        state.paused = true;
        state.pausedSince = now;
    }
}

class LogWatcher {
public:
    bool open(const std::wstring& path) {
        if (handle_ != INVALID_HANDLE_VALUE) return true;
        handle_ = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle_ == INVALID_HANDLE_VALUE) return false;
        // Only follow lines written from now on: the log is append-only over
        // many game sessions and old states must not trigger an action.
        LARGE_INTEGER zero;
        zero.QuadPart = 0;
        SetFilePointerEx(handle_, zero, nullptr, FILE_END);
        return true;
    }

    void poll(LinkState& state, ULONGLONG now) {
        if (handle_ == INVALID_HANDLE_VALUE) return;
        char buf[4096];
        for (;;) {
            DWORD read = 0;
            if (!ReadFile(handle_, buf, sizeof(buf), &read, nullptr) || read == 0) break;
            pending_.append(buf, read);
            size_t nl;
            while ((nl = pending_.find('\n')) != std::string::npos) {
                std::string line = pending_.substr(0, nl);
                pending_.erase(0, nl + 1);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                handleLinkLine(line, state, now);
            }
            if (pending_.size() > 64 * 1024) pending_.clear();
        }
    }

private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    std::string pending_;
};

static DWORD WINAPI watcherThread(LPVOID) {
    const std::wstring dir = moduleDir();
    if (!dir.empty()) g_logPath = dir + kResumeLogName;
    logf("resume: started (pid %lu)", static_cast<unsigned long>(GetCurrentProcessId()));

    const std::wstring modLog = dir + kModLogName;
    LogWatcher watcher;
    bool announcedMissingLog = false;
    for (int i = 0; i < 100 && !watcher.open(modLog); ++i) {
        if (!announcedMissingLog) {
            logf("resume: waiting for yandex_radio.log");
            announcedMissingLog = true;
        }
        Sleep(100);
    }
    if (!watcher.open(modLog)) {
        logf("resume: yandex_radio.log is not readable; watcher inactive");
        return 0;
    }

    LinkState state;
    for (;;) {
        const ULONGLONG now = GetTickCount64();
        watcher.poll(state, now);

        if (state.want && state.paused && state.pausedSince != 0 && state.attempts < MAX_ATTEMPTS) {
            if (now >= state.pausedSince + PAUSED_GRACE_MS && now >= state.nextAttempt) {
                if (!isGameForeground()) {
                    // Keep the attempt for when the player is back in the game.
                    state.nextAttempt = now + 1000;
                } else {
                    ++state.attempts;
                    state.nextAttempt = now + RETRY_DELAY_MS;
                    const bool ok = activateYandexAndPressPlay(true);
                    if (!ok) {
                        logf("resume: attempt %d/%d did not complete; will retry in %lu s",
                             state.attempts, MAX_ATTEMPTS,
                             static_cast<unsigned long>(RETRY_DELAY_MS / 1000));
                    }
                }
            }
        }
        // Once the base reports playing (or no longer wants our station), the
        // state change resets the attempt counter in handleLinkLine.
        if (state.want && state.paused && state.attempts >= MAX_ATTEMPTS && !state.gaveUp
            && now >= state.nextAttempt) {
            logf("resume: giving up for this pause episode after %d attempts; "
                 "use the Yandex Music window if it is still paused", MAX_ATTEMPTS);
            state.gaveUp = true;
        }

        Sleep(80);
    }
}

#ifdef RESUME_TEST
// Standalone smoke test for the focus/hotkey path (not part of the ASI).
// Build as yandex_radio_resume_test.exe, start Yandex Music, pause it, then
// run this from a console window.
int main() {
    // Create a message queue for this thread, as a normal interactive process
    // would have.  The standalone test exe has no window loop.
    MSG msg{};
    PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);
    g_logPath = L"yandex_radio_resume_test.log";
    logf("resume test: started");
    const bool ok = activateYandexAndPressPlay(false);
    logf("resume test: %s", ok ? "ok" : "failed");
    return ok ? 0 : 1;
}
#endif

#ifndef RESUME_TEST
extern "C" BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = hinst;
        DisableThreadLibraryCalls(hinst);
        InitializeCriticalSection(&g_logCs);
        g_logCsReady = true;
        HANDLE h = CreateThread(nullptr, 0, watcherThread, nullptr, 0, nullptr);
        if (h != nullptr) CloseHandle(h);
    }
    return TRUE;
}
#endif
