// Autostart + media-control bridge companion for VI Radio - Yandex Music Edition 0.1.5.
//
// 1. Autostart: when the game starts and Yandex Music is not running, starts
//    the official app minimized (no focus steal).
// 2. Bridge: Windows routes an unhandled WM_APPCOMMAND media key to the
//    "current" media session, which is Spotify/YouTube when those are active.
//    The base mod sends WM_APPCOMMAND to the Yandex Music window, so with
//    another player around Spotify starts instead of Yandex Music.  This ASI:
//      - follows the base log lines "background: Yandex window Play/Pause/
//        Next/Previous" (yandex_radio.log, written by the base mod);
//      - sends the same command directly to the Yandex Music media session
//        through Windows SMTC (TryPlayAsync/TryPauseAsync/TrySkipNextAsync/
//        TrySkipPreviousAsync), never touching other players' sessions;
//      - if Yandex Music has no media session yet (fresh app start, never
//        played this run), briefly focuses its window, presses its play/pause
//        hotkey K (scancode) and returns focus to the game once, so the
//        session is created; every later command goes through SMTC only;
//      - once SMTC is ready, neutralizes the base's SendMessageTimeoutW call
//        in background() (base+0x49946) so the unhandled WM_APPCOMMAND can no
//        longer leak to Spotify/YouTube.  If this companion is not loaded (or
//        SMTC is unavailable), the base keeps its original behavior.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdarg>
#include <string>
#include <vector>
#include <algorithm>

// ---- base mod 0.1.5 offsets ---------------------------------------------
static constexpr uintptr_t RVA_BG_SENDMSG_CALL = 0x49946; // call [SendMessageTimeoutW]
static const uint8_t BG_SENDMSG_EXPECT[6] = { 0xFF, 0x15, 0x6C, 0x7C, 0x04, 0x00 };
// mov eax, 1 ; nop  -> delivered=true, handled=false (result slot stays 0)
static const uint8_t BG_SENDMSG_PATCH[6] = { 0xB8, 0x01, 0x00, 0x00, 0x00, 0x90 };

static const DWORD POLL_MS = 25;
static const DWORD RELAUNCH_MIN_MS = 15000;

// ---- WinRT ABI (manually declared, MinGW has no windows.media.control.h) --
typedef void* HSTRING_;
typedef HRESULT(__stdcall* RoInitializeFn)(int);
typedef HRESULT(__stdcall* RoGetActivationFactoryFn)(HSTRING_, const GUID*, void**);
typedef HRESULT(__stdcall* WindowsCreateStringFn)(const wchar_t*, UINT32, HSTRING_*);
typedef HRESULT(__stdcall* WindowsDeleteStringFn)(HSTRING_);
typedef const wchar_t* (__stdcall* WindowsGetStringRawBufferFn)(HSTRING_, UINT32*);

static RoInitializeFn pRoInitialize = nullptr;
static RoGetActivationFactoryFn pRoGetActivationFactory = nullptr;
static WindowsCreateStringFn pWindowsCreateString = nullptr;
static WindowsDeleteStringFn pWindowsDeleteString = nullptr;
static WindowsGetStringRawBufferFn pWindowsGetStringRawBuffer = nullptr;

static const GUID IID_SMTC_STATICS = { 0x2050c4ee, 0x11a0, 0x57de, { 0xae, 0xd7, 0xc9, 0x7c, 0x70, 0x33, 0x82, 0x45 } };
static const GUID IID_ASYNC_INFO = { 0x00000036, 0x0000, 0x0000, { 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };

static inline void** vt(void* o) { return *reinterpret_cast<void***>(o); }
static void releaseObj(void* o) {
    if (o) reinterpret_cast<uint32_t(__stdcall*)(void*)>(vt(o)[2])(o);
}
static HRESULT qiObj(void* o, const GUID* iid, void** out) {
    return reinterpret_cast<HRESULT(__stdcall*)(void*, const GUID*, void**)>(vt(o)[0])(o, iid, out);
}

// ---- globals ------------------------------------------------------------
static HMODULE g_module = nullptr;
static std::wstring g_dir;
static std::wstring g_logPath;
static std::wstring g_modLogPath;
static std::wstring g_exePath;       // resolved Yandex Music executable
static CRITICAL_SECTION g_logCs;
static bool g_logCsReady = false;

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

static std::string toUtf8(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return "";
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

static std::wstring lowerWide(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s) {
        if (c >= L'A' && c <= L'Z') out.push_back(static_cast<wchar_t>(c - L'A' + L'a'));
        else out.push_back(c);
    }
    return out;
}

// ---- file helpers -------------------------------------------------------
static bool readFileFrom(const std::wstring& path, uint64_t offset, std::string& out, uint64_t& newOffset) {
    out.clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size;
    if (!GetFileSizeEx(h, &size)) { CloseHandle(h); return false; }
    uint64_t total = static_cast<uint64_t>(size.QuadPart);
    if (total < offset) offset = 0; // truncated / recreated
    if (total == offset) { newOffset = total; CloseHandle(h); return true; }
    LARGE_INTEGER pos; pos.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(h, pos, nullptr, FILE_BEGIN)) { CloseHandle(h); return false; }
    uint64_t avail = total - offset;
    if (avail > 256u * 1024u) avail = 256u * 1024u;
    out.resize(static_cast<size_t>(avail));
    size_t got = 0;
    while (got < out.size()) {
        DWORD r = 0;
        if (!ReadFile(h, out.data() + got, static_cast<DWORD>(out.size() - got), &r, nullptr) || r == 0) break;
        got += r;
    }
    out.resize(got);
    newOffset = offset + got;
    CloseHandle(h);
    return true;
}

// ---- Yandex Music executable discovery / process check -----------------
static std::wstring parseExecutableFromCommand(const std::wstring& cmd) {
    size_t i = 0;
    while (i < cmd.size() && (cmd[i] == L' ' || cmd[i] == L'\t')) ++i;
    std::wstring path;
    if (i < cmd.size() && cmd[i] == L'"') {
        ++i;
        while (i < cmd.size() && cmd[i] != L'"') path.push_back(cmd[i++]);
    } else {
        while (i < cmd.size() && cmd[i] != L' ' && cmd[i] != L'\t') path.push_back(cmd[i++]);
    }
    return path;
}

static bool fileExists(const std::wstring& path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

static std::wstring findYandexExe() {
    // 1) URI protocol registration: HKCU/HKLM \Software\Classes\yandexmusic\shell\open\command
    const wchar_t* keys[] = {
        L"Software\\Classes\\yandexmusic\\shell\\open\\command",
        L"Software\\yandexmusic\\shell\\open\\command",
    };
    HKEY roots[] = { HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE };
    for (HKEY root : roots) {
        for (const wchar_t* key : keys) {
            wchar_t buf[2048];
            DWORD bytes = sizeof(buf) - sizeof(wchar_t);
            if (RegGetValueW(root, key, nullptr, RRF_RT_REG_SZ, nullptr, buf, &bytes) == ERROR_SUCCESS) {
                buf[sizeof(buf) / sizeof(wchar_t) - 1] = 0;
                std::wstring p = parseExecutableFromCommand(buf);
                if (!p.empty() && fileExists(p)) return p;
            }
        }
    }
    // 2) Default install folder: %LOCALAPPDATA%\Programs\YandexMusic\*.exe (largest non-uninstall)
    wchar_t local[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        std::wstring pattern = std::wstring(local) + L"\\Programs\\YandexMusic\\*.exe";
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            std::wstring best;
            uint64_t bestSize = 0;
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                std::wstring name = lowerWide(fd.cFileName);
                if (name.find(L"uninstall") != std::wstring::npos) continue;
                uint64_t sz = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
                if (sz > bestSize) {
                    bestSize = sz;
                    std::wstring dir = std::wstring(local) + L"\\Programs\\YandexMusic\\";
                    best = dir + fd.cFileName;
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
            if (!best.empty() && fileExists(best)) return best;
        }
    }
    return L"";
}

static bool processPathMatchesYandex(const std::wstring& path) {
    if (path.empty()) return false;
    std::wstring low = lowerWide(path);
    if (low.find(L"uninstall") != std::wstring::npos) return false;
    if (low.find(L"\\yandexmusic\\") != std::wstring::npos) return true;
    if (low.find(L"\\yandex music\\") != std::wstring::npos) return true;
    if (!g_exePath.empty()) {
        std::wstring target = lowerWide(g_exePath);
        if (low == target) return true;
    }
    return false;
}

static std::wstring processImagePath(DWORD pid) {
    if (pid == 0) return L"";
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return L"";
    wchar_t buf[32768];
    DWORD size = static_cast<DWORD>(sizeof(buf) / sizeof(buf[0]));
    const BOOL ok = QueryFullProcessImageNameW(h, 0, buf, &size);
    CloseHandle(h);
    if (!ok || size == 0) return L"";
    return std::wstring(buf, size);
}

static bool isYandexRunning() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    bool found = false;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID == GetCurrentProcessId()) continue;
            std::wstring path = processImagePath(pe.th32ProcessID);
            if (path.empty()) continue;
            if (processPathMatchesYandex(path)) { found = true; break; }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}

static bool launchYandexMinimized(std::wstring& err) {
    if (g_exePath.empty()) g_exePath = findYandexExe();
    if (g_exePath.empty()) { err = L"executable not found"; return false; }
    std::wstring dir = g_exePath;
    size_t slash = dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) dir.resize(slash); else dir.clear();
    std::wstring cmd = L"\"" + g_exePath + L"\"";
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(0);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_SHOWMINNOACTIVE;
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(g_exePath.c_str(), cmdBuf.data(), nullptr, nullptr, FALSE,
                             0, nullptr, dir.empty() ? nullptr : dir.c_str(), &si, &pi);
    if (!ok) {
        wchar_t msg[128];
        std::swprintf(msg, 128, L"CreateProcessW error %lu", static_cast<unsigned long>(GetLastError()));
        err = msg;
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

// ---- WinRT / SMTC -------------------------------------------------------
static bool loadWinRt() {
    HMODULE h = LoadLibraryW(L"api-ms-win-core-winrt-l1-1-0.dll");
    if (!h) h = LoadLibraryW(L"combase.dll");
    if (!h) return false;
    pRoInitialize = reinterpret_cast<RoInitializeFn>(reinterpret_cast<void*>(GetProcAddress(h, "RoInitialize")));
    pRoGetActivationFactory = reinterpret_cast<RoGetActivationFactoryFn>(reinterpret_cast<void*>(GetProcAddress(h, "RoGetActivationFactory")));
    HMODULE h2 = GetModuleHandleW(L"combase.dll");
    if (!h2) h2 = LoadLibraryW(L"combase.dll");
    if (!h2) return false;
    pWindowsCreateString = reinterpret_cast<WindowsCreateStringFn>(reinterpret_cast<void*>(GetProcAddress(h2, "WindowsCreateString")));
    pWindowsDeleteString = reinterpret_cast<WindowsDeleteStringFn>(reinterpret_cast<void*>(GetProcAddress(h2, "WindowsDeleteString")));
    pWindowsGetStringRawBuffer = reinterpret_cast<WindowsGetStringRawBufferFn>(reinterpret_cast<void*>(GetProcAddress(h2, "WindowsGetStringRawBuffer")));
    return pRoInitialize && pRoGetActivationFactory && pWindowsCreateString && pWindowsDeleteString && pWindowsGetStringRawBuffer;
}

// IAsyncOperation<T>: wait for completion (status via QI IAsyncInfo slot 7) and
// return GetResults (slot 8).  timeoutMs <= 0: fire-and-forget, returns S_OK.
static HRESULT asyncFinish(void* op, void** out, DWORD timeoutMs) {
    if (!op) return E_POINTER;
    if (timeoutMs == 0) {
        if (out) *out = nullptr;
        return S_OK;
    }
    void* info = nullptr;
    HRESULT hr = qiObj(op, &IID_ASYNC_INFO, &info);
    if (hr < 0 || !info) return hr;
    const ULONGLONG end = GetTickCount64() + timeoutMs;
    for (;;) {
        int st = -1;
        hr = reinterpret_cast<HRESULT(__stdcall*)(void*, int*)>(vt(info)[7])(info, &st);
        if (hr < 0) { releaseObj(info); return hr; }
        if (st != 0) {
            releaseObj(info);
            if (st != 1) return E_FAIL;
            return reinterpret_cast<HRESULT(__stdcall*)(void*, void**)>(vt(op)[8])(op, out);
        }
        if (GetTickCount64() >= end) { releaseObj(info); return HRESULT_FROM_WIN32(ERROR_TIMEOUT); }
        Sleep(5);
    }
}

static void* getSessionManager(DWORD timeoutMs) {
    if (!pRoGetActivationFactory) return nullptr;
    const wchar_t* name = L"Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager";
    HSTRING_ cls = nullptr;
    if (FAILED(pWindowsCreateString(name, static_cast<UINT32>(wcslen(name)), &cls)) || !cls) return nullptr;
    void* statics = nullptr;
    HRESULT hr = pRoGetActivationFactory(cls, &IID_SMTC_STATICS, &statics);
    pWindowsDeleteString(cls);
    if (hr < 0 || !statics) return nullptr;
    void* op = nullptr;
    hr = reinterpret_cast<HRESULT(__stdcall*)(void*, void**)>(vt(statics)[6])(statics, &op);
    releaseObj(statics);
    if (hr < 0 || !op) return nullptr;
    void* mgr = nullptr;
    hr = asyncFinish(op, &mgr, timeoutMs);
    releaseObj(op);
    if (hr < 0) return nullptr;
    return mgr;
}

struct SessionEntry {
    void* session = nullptr;
    std::wstring id;
    int status = 0;
};

static bool isYandexSessionId(const std::wstring& id) {
    std::wstring low = lowerWide(id);
    return low.find(L"yandex.music") != std::wstring::npos
        || low.find(L"yandex music") != std::wstring::npos
        || low.find(L"yandexmusic") != std::wstring::npos
        || low.find(L"ru.yandex.desktop") != std::wstring::npos
        || low.find(L"a025c540.yandex") != std::wstring::npos;
}

static void releaseSessions(std::vector<SessionEntry>& v) {
    for (auto& e : v) releaseObj(e.session);
    v.clear();
}

static std::vector<SessionEntry> listSessions(void* mgr) {
    std::vector<SessionEntry> out;
    if (!mgr) return out;
    void* col = nullptr;
    HRESULT hr = reinterpret_cast<HRESULT(__stdcall*)(void*, void**)>(vt(mgr)[7])(mgr, &col);
    if (hr < 0 || !col) return out;
    uint32_t count = 0;
    hr = reinterpret_cast<HRESULT(__stdcall*)(void*, uint32_t*)>(vt(col)[7])(col, &count);
    if (hr < 0 || count > 256) count = 0;
    for (uint32_t i = 0; i < count; ++i) {
        void* s = nullptr;
        if (reinterpret_cast<HRESULT(__stdcall*)(void*, uint32_t, void**)>(vt(col)[6])(col, i, &s) < 0 || !s) continue;
        SessionEntry e;
        e.session = s;
        void* hid = nullptr;
        if (reinterpret_cast<HRESULT(__stdcall*)(void*, void**)>(vt(s)[6])(s, &hid) >= 0 && hid) {
            uint32_t len = 0;
            const wchar_t* p = pWindowsGetStringRawBuffer(hid, &len);
            if (p) e.id.assign(p, len);
            pWindowsDeleteString(hid);
        }
        void* pi = nullptr;
        if (reinterpret_cast<HRESULT(__stdcall*)(void*, void**)>(vt(s)[9])(s, &pi) >= 0 && pi) {
            int st = 0;
            if (reinterpret_cast<HRESULT(__stdcall*)(void*, int*)>(vt(pi)[7])(pi, &st) >= 0) e.status = st;
            releaseObj(pi);
        }
        out.push_back(e);
    }
    releaseObj(col);
    return out;
}

// pick the Yandex session: playing (4) > paused (5) > any other Yandex session
static SessionEntry* pickYandexSession(std::vector<SessionEntry>& v, int* outIndex) {
    int best = -1;
    int bestRank = -1;
    for (size_t i = 0; i < v.size(); ++i) {
        if (!isYandexSessionId(v[i].id)) continue;
        int rank = v[i].status == 4 ? 3 : (v[i].status == 5 ? 2 : 1);
        if (rank > bestRank) { bestRank = rank; best = static_cast<int>(i); }
    }
    if (outIndex) *outIndex = best;
    return best >= 0 ? &v[static_cast<size_t>(best)] : nullptr;
}

// action: 0 play, 1 pause, 2 next, 3 previous.  Returns true if the session
// call returned an async operation and its result (if awaited) was true.
static int smtcAction(void* session, int action, DWORD awaitMs, bool* gotResult) {
    if (gotResult) *gotResult = false;
    if (!session) return -1;
    static const int slots[4] = { 10, 11, 16, 17 }; // TryPlay/TryPause/TrySkipNext/TrySkipPrevious
    void* op = nullptr;
    HRESULT hr = reinterpret_cast<HRESULT(__stdcall*)(void*, void**)>(vt(session)[slots[action]])(session, &op);
    if (hr < 0 || !op) { if (op) releaseObj(op); return static_cast<int>(hr < 0 ? hr : E_FAIL); }
    if (awaitMs == 0) { releaseObj(op); return 0; }
    bool res = false;
    void* raw = nullptr;
    hr = asyncFinish(op, &raw, awaitMs);
    releaseObj(op);
    if (SUCCEEDED(hr)) {
        res = raw != nullptr;
        if (gotResult) *gotResult = true;
    }
    return res ? 1 : (SUCCEEDED(hr) ? 0 : static_cast<int>(hr));
}

// ---- focus Yandex window + press K (only when there is no Yandex session) --
static HWND findYandexWindow(DWORD* outPid) {
    struct Pick { HWND hwnd = nullptr; long long score = -1; DWORD pid = 0; };
    Pick pick;
    auto cb = [](HWND hwnd, LPARAM lp) -> BOOL {
        Pick* pk = reinterpret_cast<Pick*>(lp);
        if (GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;
        wchar_t cls[64] = L"";
        GetClassNameW(hwnd, cls, 64);
        if (wcscmp(cls, L"Chrome_WidgetWin_1") != 0) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        std::wstring path = processImagePath(pid);
        if (!processPathMatchesYandex(path)) return TRUE;
        wchar_t title[256] = L"";
        GetWindowTextW(hwnd, title, 256);
        if (title[0] == 0) return TRUE;
        RECT rc{};
        long long area = 0;
        if (GetWindowRect(hwnd, &rc)) {
            long long w = std::max<long long>(0, rc.right - rc.left);
            long long h = std::max<long long>(0, rc.bottom - rc.top);
            area = w * h;
        }
        long long score = area + (IsWindowVisible(hwnd) ? (1LL << 60) : 0);
        if (score > pk->score) { pk->score = score; pk->hwnd = hwnd; pk->pid = pid; }
        return TRUE;
    };
    EnumWindows(cb, reinterpret_cast<LPARAM>(&pick));
    if (pick.hwnd && outPid) *outPid = pick.pid;
    return pick.hwnd;
}

static bool waitForeground(HWND wanted, DWORD timeoutMs) {
    const ULONGLONG end = GetTickCount64() + timeoutMs;
    for (;;) {
        if (GetForegroundWindow() == wanted && IsWindow(wanted)) return true;
        if (GetTickCount64() >= end) return false;
        Sleep(10);
    }
}

static bool gameIsForeground() {
#ifdef AUTOSTART_RELAX_FOREGROUND
    return true;
#endif
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

static bool windowIsYandex(HWND hwnd, DWORD* outPid = nullptr) {
    if (!hwnd) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (outPid) *outPid = pid;
    if (pid == 0) return false;
    return processPathMatchesYandex(processImagePath(pid));
}

// After launching Yandex Music ourselves, keep it out of the way: minimize its
// main window and return foreground to the game window if the app took focus.
static void tameLaunchedYandex(HWND gameFg, bool wasGameFg, DWORD waitMs) {
    const ULONGLONG end = GetTickCount64() + waitMs;
    bool sawWindow = false;
    for (;;) {
        struct Pick { HWND hwnd = nullptr; DWORD pid = 0; };
        Pick p;
        auto cb = [](HWND h, LPARAM lp) -> BOOL {
            Pick* pk = reinterpret_cast<Pick*>(lp);
            wchar_t cls[64] = L"";
            GetClassNameW(h, cls, 64);
            if (wcscmp(cls, L"Chrome_WidgetWin_1") != 0) return TRUE;
            wchar_t title[256] = L"";
            GetWindowTextW(h, title, 256);
            if (title[0] == 0) return TRUE;
            DWORD pid = 0;
            if (!windowIsYandex(h, &pid)) return TRUE;
            pk->hwnd = h;
            pk->pid = pid;
            return FALSE;
        };
        EnumWindows(cb, reinterpret_cast<LPARAM>(&p));
        if (p.hwnd) {
            sawWindow = true;
            if (IsWindowVisible(p.hwnd) && !IsIconic(p.hwnd)) ShowWindow(p.hwnd, SW_MINIMIZE);
        }
        HWND fg = GetForegroundWindow();
        DWORD fgPid = 0;
        const bool fgYandex = windowIsYandex(fg, &fgPid);
        if (wasGameFg && fgYandex && gameFg && IsWindow(gameFg)) SetForegroundWindow(gameFg);
        if (sawWindow && (!wasGameFg || !fgYandex)) break;
        if (GetTickCount64() >= end) break;
        Sleep(100);
    }
    if (sawWindow) logf("autostart: Yandex Music window minimized%s",
                        wasGameFg ? "; game focus restored" : "");
}

static bool forceForeground(HWND target) {
    if (!target || !IsWindow(target)) return false;
    if (GetForegroundWindow() == target) return true;
    if (IsIconic(target)) { ShowWindow(target, SW_RESTORE); Sleep(60); }
    if (!IsWindowVisible(target)) { ShowWindow(target, SW_SHOW); Sleep(60); }
    SetForegroundWindow(target);
    if (waitForeground(target, 300)) return true;
    keybd_event(VK_MENU, 0, 0, 0);
    Sleep(20);
    SetForegroundWindow(target);
    Sleep(20);
    keybd_event(VK_MENU, 0, KEYEVENTF_KEYUP, 0);
    return waitForeground(target, 500);
}

static bool sendScanEvent(BYTE scan, bool down) {
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = 0;
    input.ki.wScan = scan;
    input.ki.dwFlags = KEYEVENTF_SCANCODE | (down ? 0 : KEYEVENTF_KEYUP);
    return SendInput(1, &input, sizeof(INPUT)) == 1;
}

static void sendPlayPauseKey() {
    INPUT inputs[2]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = 0;
    inputs[0].ki.wScan = 0x25; // PC scancode of K
    inputs[0].ki.dwFlags = KEYEVENTF_SCANCODE;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = 0;
    inputs[1].ki.wScan = 0x25;
    inputs[1].ki.dwFlags = KEYEVENTF_SCANCODE | KEYEVENTF_KEYUP;
    SendInput(2, inputs, sizeof(INPUT));
}

static bool altTabBack(HWND expected) {
    sendScanEvent(0x38, true);  // left Alt
    Sleep(50);
    sendScanEvent(0x0F, true);  // Tab
    Sleep(50);
    sendScanEvent(0x0F, false);
    Sleep(50);
    sendScanEvent(0x38, false);
    return waitForeground(expected, 800);
}

static bool startYandexWithHotkey() {
    HWND game = GetForegroundWindow();
    if (!game) return false;
    DWORD gamePid = 0;
    GetWindowThreadProcessId(game, &gamePid);
#ifndef AUTOSTART_RELAX_FOREGROUND
    if (gamePid != GetCurrentProcessId()) {
        logf("hotkey: game is not foreground; skipped");
        return false;
    }
#endif
    DWORD yPid = 0;
    HWND yandex = findYandexWindow(&yPid);
    if (!yandex) { logf("hotkey: Yandex Music window not found; skipped"); return false; }
    const bool wasMinimized = IsIconic(yandex) != 0;
    const bool wasHidden = !IsWindowVisible(yandex);
    if (!forceForeground(yandex)) { logf("hotkey: could not focus Yandex Music"); return false; }
    Sleep(300);
    HWND fg = GetForegroundWindow();
    DWORD fgPid = 0;
    if (fg) GetWindowThreadProcessId(fg, &fgPid);
    if (fgPid != yPid) {
        logf("hotkey: foreground changed before key; skipped");
        forceForeground(game);
        return false;
    }
    sendPlayPauseKey();
    Sleep(180);
    if (wasMinimized || wasHidden) ShowWindow(yandex, SW_MINIMIZE);
    bool back = forceForeground(game);
    if (!back) back = altTabBack(game);
    logf("hotkey: K sent to Yandex Music; focus returned=%d", back ? 1 : 0);
    return true;
}

// ---- base background() suppression --------------------------------------
static int g_suppressState = 0; // 0 not tried, 1 patched, 2 mismatch/not found (retry until base loaded), 3 failed

static bool trySuppressBackground() {
    HMODULE m = GetModuleHandleW(L"yandex_radio.asi");
    if (!m) return false;
    if (g_suppressState == 1) return true;
    uintptr_t site = reinterpret_cast<uintptr_t>(m) + RVA_BG_SENDMSG_CALL;
    uint8_t cur[6] = { 0 };
    SIZE_T got = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(site), cur, 6, &got) || got != 6) {
        if (g_suppressState != 3) logf("bridge: cannot read base background site %llx", static_cast<unsigned long long>(site));
        g_suppressState = 3;
        return false;
    }
    if (std::memcmp(cur, BG_SENDMSG_PATCH, 6) == 0) { g_suppressState = 1; return true; }
    if (std::memcmp(cur, BG_SENDMSG_EXPECT, 6) != 0) {
        if (g_suppressState != 2) logf("bridge: base background signature differs; WM_APPCOMMAND left untouched");
        g_suppressState = 2;
        return false;
    }
    DWORD oldProtect = 0;
    if (!VirtualProtect(reinterpret_cast<LPVOID>(site), 8, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        if (g_suppressState != 3) logf("bridge: VirtualProtect failed on background site");
        g_suppressState = 3;
        return false;
    }
    SIZE_T written = 0;
    WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<LPVOID>(site), BG_SENDMSG_PATCH, 6, &written);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<LPCVOID>(site), 6);
    VirtualProtect(reinterpret_cast<LPVOID>(site), 8, oldProtect, nullptr);
    if (written == 6) {
        g_suppressState = 1;
        logf("bridge: base WM_APPCOMMAND suppressed at %llx; using SMTC directly", static_cast<unsigned long long>(site));
        return true;
    }
    g_suppressState = 3;
    logf("bridge: could not patch the base background site");
    return false;
}

// ---- command handling ---------------------------------------------------
static int yandexStatusNow(std::wstring* idOut) {
    void* mgr = getSessionManager(1500);
    if (!mgr) return -1;
    std::vector<SessionEntry> v = listSessions(mgr);
    SessionEntry* y = pickYandexSession(v, nullptr);
    int st = -1;
    if (y) {
        st = y->status;
        if (idOut) *idOut = y->id;
    }
    releaseSessions(v);
    releaseObj(mgr);
    return st;
}

static void waitForYandexSession(DWORD maxMs, std::wstring* idOut, int* statusOut) {
    const ULONGLONG end = GetTickCount64() + maxMs;
    for (;;) {
        void* mgr = getSessionManager(1500);
        if (mgr) {
            std::vector<SessionEntry> v = listSessions(mgr);
            SessionEntry* y = pickYandexSession(v, nullptr);
            if (y) {
                if (idOut) *idOut = y->id;
                if (statusOut) *statusOut = y->status;
                releaseSessions(v);
                releaseObj(mgr);
                return;
            }
            releaseSessions(v);
            releaseObj(mgr);
        }
        if (GetTickCount64() >= end) return;
        Sleep(60);
    }
}

static void handleCommand(const char* cmd) {
    int action = -1;
    if (std::strcmp(cmd, "Play") == 0) action = 0;
    else if (std::strcmp(cmd, "Pause") == 0) action = 1;
    else if (std::strcmp(cmd, "Next") == 0) action = 2;
    else if (std::strcmp(cmd, "Previous") == 0) action = 3;
    if (action < 0) return;

    void* mgr = getSessionManager(2000);
    if (!mgr) { logf("bridge: %s: SMTC manager unavailable", cmd); return; }
    std::vector<SessionEntry> v = listSessions(mgr);
    SessionEntry* y = pickYandexSession(v, nullptr);

    if (action == 0) { // Play
        if (y) {
            std::string id = toUtf8(y->id);
            bool got = false;
            int r = smtcAction(y->session, 0, 1200, &got);
            logf("bridge: Play -> SMTC '%s' (status=%d) ok=%d got=%d", id.c_str(), y->status, r, got ? 1 : 0);
            releaseSessions(v);
            releaseObj(mgr);
            if (r <= 0) {
                int st = yandexStatusNow(nullptr);
                if (st != 4) {
                    logf("bridge: Play: SMTC returned no result (status=%d); trying hotkey fallback", st);
                    startYandexWithHotkey();
                }
            }
            return;
        }
        releaseSessions(v);
        releaseObj(mgr);
        logf("bridge: Play: no Yandex SMTC session yet; starting Yandex Music playback");
        if (startYandexWithHotkey()) {
            std::wstring id;
            int st = -1;
            waitForYandexSession(1500, &id, &st);
            if (!id.empty()) logf("bridge: Yandex session appeared: '%s' status=%d", toUtf8(id).c_str(), st);
            else logf("bridge: Yandex session did not appear after hotkey");
        }
        return;
    }

    if (!y) {
        releaseSessions(v);
        releaseObj(mgr);
        logf("bridge: %s: no Yandex SMTC session; skipped", cmd);
        return;
    }
    std::string id = toUtf8(y->id);
    int status = y->status;
    bool got = false;
    int r = smtcAction(y->session, action, 1200, &got);
    logf("bridge: %s -> SMTC '%s' (status=%d) ok=%d got=%d", cmd, id.c_str(), status, r, got ? 1 : 0);
    releaseSessions(v);
    releaseObj(mgr);
    if (action == 1 && r <= 0) {
        int st = yandexStatusNow(nullptr);
        if (st == 4 && gameIsForeground()) {
            // SMTC pause failed and Yandex is still playing: use the hotkey to stop it.
            logf("bridge: Pause: SMTC returned no result (status=%d); trying hotkey fallback", st);
            startYandexWithHotkey();
        }
    }
}

// ---- thread -------------------------------------------------------------
static void run() {
    wchar_t dirBuf[32768];
    DWORD dn = GetModuleFileNameW(g_module ? g_module : nullptr, dirBuf, 32768);
    if (dn == 0 || dn >= 32768) return;
    std::wstring modPath(dirBuf, dn);
    size_t slash = modPath.find_last_of(L"\\/");
    g_dir = (slash == std::wstring::npos) ? L"." : modPath.substr(0, slash);
    g_logPath = g_dir + L"\\yandex_radio_autostart.log";
    g_modLogPath = g_dir + L"\\yandex_radio.log";
    logf("autostart: started (pid %lu)", static_cast<unsigned long>(GetCurrentProcessId()));

    g_exePath = findYandexExe();
    if (g_exePath.empty()) {
        logf("autostart: Yandex Music executable not found (protocol yandexmusic / %LOCALAPPDATA%\\Programs\\YandexMusic)");
    } else {
        std::wstring shown = g_exePath;
        size_t cut = shown.find_last_of(L"\\/");
        if (cut != std::wstring::npos && cut + 1 < shown.size()) shown = L"..." + shown.substr(cut);
        logf("autostart: Yandex Music exe: %s", toUtf8(shown).c_str());
    }

    // Record the log end before anything else so commands written while the
    // app is starting are not missed.
    uint64_t offset = 0;
    {
        HANDLE h = CreateFileW(g_modLogPath.c_str(), GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER sz;
            if (GetFileSizeEx(h, &sz)) offset = static_cast<uint64_t>(sz.QuadPart);
            CloseHandle(h);
        }
    }

    if (!isYandexRunning()) {
        HWND gameFg = GetForegroundWindow();
        DWORD gamePid = 0;
        if (gameFg) GetWindowThreadProcessId(gameFg, &gamePid);
        const bool wasGameFg = gameFg != nullptr && gamePid == GetCurrentProcessId();
        std::wstring err;
        if (launchYandexMinimized(err)) {
            logf("autostart: Yandex Music was not running; launched minimized");
            tameLaunchedYandex(gameFg, wasGameFg, 4000);
        } else {
            logf("autostart: launch failed: %s", toUtf8(err).c_str());
        }
    } else {
        logf("autostart: Yandex Music already running");
    }

    // WinRT / SMTC init.
    bool smtcReady = false;
    if (!loadWinRt()) {
        logf("bridge: WinRT entry points unavailable; media bridge disabled");
    } else {
        HRESULT hr = pRoInitialize(1); // RO_INIT_MULTITHREADED
        logf("bridge: RoInitialize hr=%08lx", static_cast<unsigned long>(hr));
        void* mgr = getSessionManager(2000);
        if (mgr) {
            smtcReady = true;
            releaseObj(mgr);
            logf("bridge: SMTC ready");
        } else {
            logf("bridge: SMTC manager unavailable; media bridge disabled");
        }
    }

    // Tail the base mod log from its current end.
    std::string pending;
    ULONGLONG lastLaunch = 0;
    int launchCount = 0;
    ULONGLONG nextSuppressTry = 0;
    bool suppressLoggedNotFound = false;

    for (;;) {
        const ULONGLONG now = GetTickCount64();

        if (smtcReady && g_suppressState != 1 && now >= nextSuppressTry) {
            nextSuppressTry = now + 500;
            if (!trySuppressBackground()) {
                if (g_suppressState == 3 && !suppressLoggedNotFound) {
                    suppressLoggedNotFound = true;
                }
            }
        }

        std::string chunk;
        uint64_t newOffset = offset;
        if (readFileFrom(g_modLogPath, offset, chunk, newOffset) && newOffset != offset) {
            offset = newOffset;
            pending.append(chunk);
            size_t nl;
            while ((nl = pending.find('\n')) != std::string::npos) {
                std::string line = pending.substr(0, nl);
                pending.erase(0, nl + 1);
                while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
                if (line.empty()) continue;

                const std::string bg = "background: Yandex window ";
                size_t p = line.find(bg);
                if (p != std::string::npos) {
                    std::string rest = line.substr(p + bg.size());
                    size_t sp = rest.find(' ');
                    std::string cmd = (sp == std::string::npos) ? rest : rest.substr(0, sp);
                    if (smtcReady) {
                        handleCommand(cmd.c_str());
                    } else {
                        logf("bridge: saw '%s' but SMTC is not ready; not forwarded", cmd.c_str());
                    }
                    continue;
                }
                if (line.find("beat: Yandex Music is not running") != std::string::npos) {
                    if (g_exePath.empty()) g_exePath = findYandexExe();
                    if (!g_exePath.empty() && !isYandexRunning()
                        && launchCount < 5 && (lastLaunch == 0 || now - lastLaunch >= RELAUNCH_MIN_MS)) {
                        HWND gameFg = GetForegroundWindow();
                        DWORD gamePid = 0;
                        if (gameFg) GetWindowThreadProcessId(gameFg, &gamePid);
                        const bool wasGameFg = gameFg != nullptr && gamePid == GetCurrentProcessId();
                        std::wstring err;
                        if (launchYandexMinimized(err)) {
                            lastLaunch = now;
                            ++launchCount;
                            logf("autostart: Yandex Music was closed during the game; launched again (%d)", launchCount);
                            tameLaunchedYandex(gameFg, wasGameFg, 4000);
                        } else {
                            lastLaunch = now;
                            ++launchCount;
                            logf("autostart: relaunch failed: %s", toUtf8(err).c_str());
                        }
                    }
                }
            }
            if (pending.size() > 64u * 1024u) pending.erase(0, pending.size() - 64u * 1024u);
        }
        Sleep(POLL_MS);
    }
}

static DWORD WINAPI threadProc(LPVOID) {
    run();
    return 0;
}

#ifdef AUTOSTART_STANDALONE
int main() {
    run();
    return 0;
}
#else
extern "C" BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = hinst;
        DisableThreadLibraryCalls(hinst);
        InitializeCriticalSection(&g_logCs);
        g_logCsReady = true;
        HANDLE h = CreateThread(nullptr, 0, threadProc, nullptr, 0, nullptr);
        if (h != nullptr) CloseHandle(h);
    }
    return TRUE;
}
#endif
