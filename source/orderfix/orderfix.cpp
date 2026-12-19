// Companion for the Yandex Music radio mod (v0.1.5 / the reported build):
//  1. Restores The Vault's own radio label (the installed mod renames its text
//     object to the custom station's label) and gives the custom station its
//     own text key/object, so The Vault and "Yandex Music" are both correct.
//  2. Keeps the clone's station order above every stock order (the original
//     orderfix job).
//  3. Gives the custom station a VISE picture as its radio tile without
//     touching The Vault's icon slot. The mod must run with custom_icon = false.
//
// The icon is loaded by scripts\vi_radio_icon.luau. This ASI waits for that
// script's "vi_radio_icon: loaded 0x..." line in the VISE log and uses the key.
// It never changes the mod's config and does not write outside the radio UI
// table, the clone's order and The Vault's text string pointer.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdarg>
#include <cstdlib>
#include <string>
#include <atomic>

static const uint32_t RC_HASH = 0xF60CF1EAu;       // joaat("vip_radio_custom")
static const uint32_t VAULT_KEY = 0x6C6E7C4Au;     // text key of The Vault
static const uintptr_t O_LIST = 0x40;
static const uintptr_t O_COUNT = 0x840;
static const uintptr_t O_TAB = 0x8;
static const uintptr_t O_TAB_CNT = 0x10;
static const uintptr_t O_CHANGE = 0x978;
static const uintptr_t ST_ASSET = 0x360;
static const uintptr_t AS_ORDER = 0xC;
static const uintptr_t FN_TEXT_RESOLVE = 0x37580D0;

using ResolveFn = uintptr_t (*)(uintptr_t ctx, uint32_t key, uintptr_t flag, uintptr_t out);

static HMODULE g_module = nullptr;
static uintptr_t g_image = 0;
static std::wstring g_pluginDir;
static std::wstring g_statePath;
static std::wstring g_modLogPath;
static std::wstring g_viseLogPath;
static std::wstring g_ourLogPath;

// Our custom station's text object: {vtable, char*}.  The vtable is copied
// from The Vault's real object; the string is the mod's clone label buffer.
alignas(16) static uint8_t g_customTextObjStorage[16];
static char g_vaultLabel[] = "The Vault";
static char g_fallbackLabel[] = "Yandex Music";

// The text lookup runs on game threads. Set both atomics before installing the
// jump; the hook only reads them.
static std::atomic<uintptr_t> g_prevResolve{0};
static std::atomic<uintptr_t> g_customTextObj{0};

extern "C" uintptr_t resolveHook(uintptr_t ctx, uint32_t key, uintptr_t flag, uintptr_t out);

static void appendLog(const std::wstring& path, const std::string& line) {
    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(h, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
    CloseHandle(h);
}

static void logf(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n < 0) return;
    std::string line(buf, static_cast<size_t>(n) < sizeof(buf) ? static_cast<size_t>(n) : sizeof(buf) - 1);
    line.push_back('\n');
    appendLog(g_ourLogPath, line);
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

static std::wstring parentOf(const std::wstring& dir) {
    size_t slash = dir.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return L".";
    return dir.substr(0, slash);
}

// Read at most maxBytes from the end of a file.  Logs are append-only and can
// grow across game runs; the newest run is at the end.
static bool readFilePart(const std::wstring& path, uint64_t maxBytes, std::string& out) {
    out.clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size;
    if (!GetFileSizeEx(h, &size)) { CloseHandle(h); return false; }
    uint64_t total = static_cast<uint64_t>(size.QuadPart);
    uint64_t start = (maxBytes != 0 && total > maxBytes) ? total - maxBytes : 0;
    if (start != 0) {
        LARGE_INTEGER pos; pos.QuadPart = static_cast<LONGLONG>(start);
        if (!SetFilePointerEx(h, pos, nullptr, FILE_BEGIN)) { CloseHandle(h); return false; }
    }
    uint64_t remain = total - start;
    if (remain > 16u * 1024u * 1024u) remain = 16u * 1024u * 1024u;
    out.resize(static_cast<size_t>(remain));
    size_t off = 0;
    while (off < out.size()) {
        DWORD got = 0;
        DWORD want = static_cast<DWORD>(out.size() - off);
        if (!ReadFile(h, out.data() + off, want, &got, nullptr)) { CloseHandle(h); return false; }
        if (got == 0) break;
        off += got;
    }
    out.resize(off);
    CloseHandle(h);
    return true;
}

static bool readMem(uintptr_t addr, void* buf, size_t size) {
    if (addr == 0 || size == 0) return false;
    SIZE_T n = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(addr), buf, size, &n) != 0
        && n == size;
}
static bool readU32(uintptr_t addr, uint32_t& v) { return readMem(addr, &v, 4); }
static bool readU64(uintptr_t addr, uint64_t& v) { return readMem(addr, &v, 8); }
static bool writeU32(uintptr_t addr, uint32_t v) {
    SIZE_T n = 0;
    return WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<LPVOID>(addr), &v, 4, &n) != 0
        && n == 4;
}
static bool writeU64(uintptr_t addr, uint64_t v) {
    SIZE_T n = 0;
    return WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<LPVOID>(addr), &v, 8, &n) != 0
        && n == 8;
}

// Read a NUL-terminated string.  Strings of interest are short; a failed read
// (for example a stale pointer in a log from a previous run) is a miss.
static bool readStringAt(uintptr_t addr, std::string& out, size_t maxLen = 512) {
    out.clear();
    if (addr == 0 || maxLen == 0) return false;
    char buf[512];
    size_t want = maxLen < sizeof(buf) ? maxLen : sizeof(buf);
    if (!readMem(addr, buf, want)) {
        // A string near the end of a readable region may fail as one large
        // read.  Fall back to byte reads so a valid short label is still
        // found, stopping at an unreadable byte or the terminator.
        size_t got = 0;
        while (got < want) {
            if (!readMem(addr + got, buf + got, 1)) break;
            if (buf[got] == '\0') { ++got; break; }
            ++got;
        }
        if (got == 0) return false;
        want = got;
    }
    for (size_t i = 0; i < want; ++i) {
        if (buf[i] == '\0') { out.assign(buf, i); return true; }
    }
    out.assign(buf, want);
    return true;
}

static bool findNumber(const std::string& s, const char* key, uint64_t& value) {
    std::string pat = std::string("\"") + key + "\":";
    size_t pos = s.find(pat);
    if (pos == std::string::npos) return false;
    pos += pat.size();
    while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\r' || s[pos] == '\n')) ++pos;
    if (pos >= s.size() || s[pos] < '0' || s[pos] > '9') return false;
    uint64_t v = 0;
    while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
        v = v * 10 + static_cast<uint64_t>(s[pos] - '0');
        ++pos;
    }
    value = v;
    return true;
}

// The mod log for the current run has a line like:
//   text obj 0x1940d3c9d0 string pointer 0x1940c0aefb -> clone label buffer ... ("Yandex Music")
// (Newer builds log "station text obj ..." without "string pointer"; they use
// a separate object and are handled by the row-key check below.)
static bool findRenamedVaultTextObject(const std::string& text, uintptr_t& obj) {
    size_t end = text.size();
    while (end > 0) {
        size_t nl = text.rfind('\n', end - 1);
        size_t start = (nl == std::string::npos) ? 0 : nl + 1;
        size_t lineEnd = end;
        if (lineEnd > start && text[lineEnd - 1] == '\r') --lineEnd;
        std::string line = text.substr(start, lineEnd - start);
        if (line.find("text obj 0x") != std::string::npos
            && line.find("string pointer 0x") != std::string::npos) {
            size_t p = line.find("text obj 0x");
            uint64_t v = std::strtoull(line.c_str() + p + 11, nullptr, 16);
            if (v > 0x10000) { obj = static_cast<uintptr_t>(v); return true; }
        }
        if (nl == std::string::npos) break;
        end = nl;
    }
    return false;
}

static bool findCustomRow(uintptr_t r, uintptr_t& row, uint32_t& key, uint64_t& icon) {
    uintptr_t tab = 0;
    if (!readU64(r + O_TAB, tab) || tab == 0) return false;
    uint32_t raw = 0;
    if (!readU32(r + O_TAB_CNT, raw)) return false;
    uint32_t n = raw & 0xFFFFu;
    if (n == 0 || n > 4096) return false;
    for (uint32_t i = 0; i < n; ++i) {
        uintptr_t e = tab + static_cast<uintptr_t>(i) * 0x18;
        uint32_t h = 0;
        if (!readU32(e, h) || h != RC_HASH) continue;
        if (!readU32(e + 4, key) || !readU64(e + 8, icon)) return false;
        row = e;
        return true;
    }
    return false;
}

static bool installTextHook(std::wstring& why) {
    const uintptr_t site = g_image + FN_TEXT_RESOLVE;
    if ((site & 7u) != 0) { why = L"text lookup is not 8-byte aligned"; return false; }
    uint8_t head[8];
    if (!readMem(site, head, sizeof(head))) { why = L"text lookup is not readable"; return false; }
    if (head[0] != 0xE9) {
        why = L"text lookup does not start with a 5-byte jump";
        return false;
    }
    int32_t rel = 0;
    std::memcpy(&rel, head + 1, 4);
    const uintptr_t previous = site + 5 + static_cast<intptr_t>(rel);
    if (previous == 0 || previous == site) { why = L"text lookup jump target is invalid"; return false; }

    // A page within rel32 of the site.  The relay is a 12-byte absolute jump
    // to our hook; the game-visible site gets a 5-byte jump to the relay.
    void* relay = nullptr;
    MEMORY_BASIC_INFORMATION mbi;
    uintptr_t a = g_image;
    while (a < g_image + 0x70000000u) {
        if (VirtualQuery(reinterpret_cast<LPCVOID>(a), &mbi, sizeof(mbi)) == 0) break;
        uintptr_t b = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
        if (mbi.State == MEM_FREE && mbi.RegionSize >= 0x20000) {
            uintptr_t want = (b + 0xFFFFu) & ~static_cast<uintptr_t>(0xFFFFu);
            void* p = VirtualAlloc(reinterpret_cast<LPVOID>(want), 0x1000,
                                   MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            if (p != nullptr) { relay = p; break; }
        }
        if (b + mbi.RegionSize <= a) break;
        a = b + mbi.RegionSize;
    }
    if (relay == nullptr) { why = L"no free page within 2 GB of the image"; return false; }

    uint8_t stub[12] = {0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xE0};
    const uintptr_t hookAddr = reinterpret_cast<uintptr_t>(&resolveHook);
    std::memcpy(stub + 2, &hookAddr, 8);
    std::memcpy(relay, stub, sizeof(stub));
    DWORD oldProtect = 0;
    if (!VirtualProtect(relay, 0x1000, PAGE_EXECUTE_READ, &oldProtect)) {
        why = L"could not make the relay executable";
        return false;
    }
    FlushInstructionCache(GetCurrentProcess(), relay, sizeof(stub));

    const uintptr_t relayAddr = reinterpret_cast<uintptr_t>(relay);
    const int64_t delta = static_cast<int64_t>(relayAddr) - static_cast<int64_t>(site + 5);
    if (delta < INT32_MIN || delta > INT32_MAX) {
        why = L"relay is outside the rel32 range";
        return false;
    }
    uint8_t jump[5];
    jump[0] = 0xE9;
    int32_t jrel = static_cast<int32_t>(delta);
    std::memcpy(jump + 1, &jrel, 4);

    if (!VirtualProtect(reinterpret_cast<LPVOID>(site), 8, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        why = L"could not make the text lookup writable";
        return false;
    }
    g_prevResolve.store(previous, std::memory_order_release);

    // Function entries are 16-byte aligned here; the 5-byte jump fits in one
    // aligned 8-byte word.  A compare-exchange makes the write atomic and
    // keeps the three following bytes intact.
    uint64_t expected = 0;
    if (!readMem(site, &expected, 8)) {
        VirtualProtect(reinterpret_cast<LPVOID>(site), 8, oldProtect, nullptr);
        why = L"text lookup bytes are not readable";
        return false;
    }
    uint64_t desired = expected;
    std::memcpy(&desired, jump, 5);
    bool patched = false;
    for (;;) {
        uint8_t cur[5];
        std::memcpy(cur, &expected, 5);
        if (cur[0] != 0xE9) break;
        LONG64 got = InterlockedCompareExchange64(reinterpret_cast<volatile LONG64*>(site),
                                                  static_cast<LONG64>(desired),
                                                  static_cast<LONG64>(expected));
        if (static_cast<uint64_t>(got) == expected) { patched = true; break; }
        expected = static_cast<uint64_t>(got);
        desired = expected;
        std::memcpy(&desired, jump, 5);
    }
    VirtualProtect(reinterpret_cast<LPVOID>(site), 8, oldProtect, nullptr);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<LPCVOID>(site), 5);
    if (!patched) { why = L"text lookup bytes changed while patching"; return false; }
    logf("label: text hook installed at %llx (previous target %llx, relay %llx)",
         static_cast<unsigned long long>(site), static_cast<unsigned long long>(previous),
         static_cast<unsigned long long>(relayAddr));
    return true;
}

static void fixOrder(uintptr_t r, uintptr_t clone) {
    uint32_t count = 0;
    if (!readU32(r + O_COUNT, count) || count == 0 || count > 255) return;
    uintptr_t list = 0;
    if (!readU64(r + O_LIST, list) || list == 0) return;
    uint64_t cloneAsset = 0;
    if (!readU64(clone + ST_ASSET, cloneAsset) || cloneAsset == 0) return;
    uint32_t current = 0;
    if (!readU32(static_cast<uintptr_t>(cloneAsset) + AS_ORDER, current)) return;
    uint32_t maxOther = 0;
    for (uint32_t i = 0; i < count; ++i) {
        uint64_t st = 0;
        if (!readU64(static_cast<uintptr_t>(list) + static_cast<uintptr_t>(i) * 8, st)) continue;
        if (st == 0 || static_cast<uintptr_t>(st) == clone) continue;
        uint64_t asset = 0;
        if (!readU64(static_cast<uintptr_t>(st) + ST_ASSET, asset) || asset == 0) continue;
        uint32_t o = 0;
        if (readU32(static_cast<uintptr_t>(asset) + AS_ORDER, o) && o > maxOther) maxOther = o;
    }
    if (current > maxOther) {
        logf("order: already unique (clone order %x, max stock %x)", current, maxOther);
        return;
    }
    if (maxOther > 0xFFFFFFFFu - 1000u) {
        logf("order: stock max order %x is too high to add 1000 without wrapping; left unchanged", maxOther);
        return;
    }
    uint32_t wanted = maxOther + 1000u;
    bool ok = writeU32(static_cast<uintptr_t>(cloneAsset) + AS_ORDER, wanted);
    if (ok) writeU32(r + O_CHANGE, 1);
    logf("order: clone order %x -> %x (max stock %x) write=%d", current, wanted, maxOther, ok ? 1 : 0);
}

static bool findPictureKeyFromVise(uint64_t& key, bool& failed) {
    failed = false;
    std::string text;
    if (!readFilePart(g_viseLogPath, 1024u * 1024u, text)) return false;
    const std::string marker = "vi_radio_icon: loaded 0x";
    const std::string failMarker = "vi_radio_icon: failed";
    // Only a marker after the current run's directory-watch line is ours.
    size_t boundary = text.rfind("luau directory watch active:");
    if (boundary == std::string::npos) boundary = text.rfind("Luau directory watch active:");
    size_t p = text.rfind(marker);
    if (p != std::string::npos && (boundary == std::string::npos || p > boundary)) {
        uint64_t v = std::strtoull(text.c_str() + p + marker.size(), nullptr, 16);
        if (v != 0) { key = v; return true; }
    }
    size_t f = text.rfind(failMarker);
    if (f != std::string::npos && (boundary == std::string::npos || f > boundary)) {
        failed = true;
    }
    return false;
}

// Hook entry.  The original chain is the mod's (and behind it VISE's) text
// lookup.  We only own the custom station's key; every other key, including
// The Vault's and the song title/artist keys, goes to the existing chain.
extern "C" uintptr_t resolveHook(uintptr_t ctx, uint32_t key, uintptr_t flag, uintptr_t out) {
    if (key == RC_HASH) return g_customTextObj.load(std::memory_order_acquire);
    ResolveFn prev = reinterpret_cast<ResolveFn>(g_prevResolve.load(std::memory_order_acquire));
    return prev ? prev(ctx, key, flag, out) : 0;
}

static void run() {
    const std::wstring dir = moduleDir();
    if (dir.empty()) return;
    g_pluginDir = dir;
    g_statePath = dir + L"\\yandex_radio_state.json";
    g_modLogPath = dir + L"\\yandex_radio.log";
    g_viseLogPath = parentOf(dir) + L"\\vise.log";
    g_ourLogPath = dir + L"\\yandex_radio_restore.log";
    logf("started; pid %lu", static_cast<unsigned long>(GetCurrentProcessId()));

    uint64_t pid = 0, image = 0, r = 0, clone = 0, label = 0;
    bool stateReady = false;
    // The base mod waits 30-40 s for the game radio UI before writing the
    // state file; give it up to 3 minutes, then leave quietly instead of
    // polling forever if the base mod is missing or failed to start.
    for (int attempt = 0; attempt < 720; ++attempt) {
        std::string json;
        if (readFilePart(g_statePath, 64u * 1024u, json)
            && findNumber(json, "pid", pid) && pid == GetCurrentProcessId()
            && findNumber(json, "image", image)
            && findNumber(json, "R", r)
            && findNumber(json, "clone", clone)
            && findNumber(json, "label", label)
            && image != 0 && r != 0 && clone != 0) {
            stateReady = true;
            break;
        }
        Sleep(250);
    }
    if (!stateReady) {
        logf("state: timed out waiting for yandex_radio_state.json for this process; nothing changed");
        return;
    }
    g_image = static_cast<uintptr_t>(image);
    logf("state: image %llx R %llx clone %llx label %llx",
         static_cast<unsigned long long>(image), static_cast<unsigned long long>(r),
         static_cast<unsigned long long>(clone), static_cast<unsigned long long>(label));

    uintptr_t row = 0;
    uint32_t rowKey = 0;
    uint64_t rowIcon = 0;
    for (int i = 0; i < 120; ++i) {
        if (findCustomRow(static_cast<uintptr_t>(r), row, rowKey, rowIcon)) break;
        Sleep(250);
    }
    if (row == 0) {
        logf("custom UI row not found; nothing changed");
        return;
    }
    logf("ui: custom row %llx key %08x icon %016llx",
         static_cast<unsigned long long>(row), rowKey,
         static_cast<unsigned long long>(rowIcon));

    // Label fix.  The installed mod changed The Vault's text pointer to its
    // clone label and used The Vault's text key for the custom row.  Newer
    // mods already use RC_HASH and a separate object; if the row is already
    // RC_HASH, leave its labels alone.
    if (rowKey == RC_HASH) {
        logf("label: row already uses RC_HASH; leaving labels to the mod");
    } else if (rowKey == VAULT_KEY) {
        std::string modLog;
        uintptr_t vaultObj = 0;
        if (!readFilePart(g_modLogPath, 4u * 1024u * 1024u, modLog)
            || !findRenamedVaultTextObject(modLog, vaultObj)) {
            logf("label: no renamed The Vault text object in the mod log; labels left untouched");
        } else {
            uint64_t vtable = 0;
            uintptr_t oldStringPtr = 0;
            std::string currentText;
            bool okObj = readU64(vaultObj, vtable) && vtable != 0
                      && readU64(vaultObj + 8, oldStringPtr) && oldStringPtr != 0
                      && readStringAt(oldStringPtr, currentText) && !currentText.empty();
            if (!okObj) {
                logf("label: The Vault text object %llx is not readable; labels left untouched",
                     static_cast<unsigned long long>(vaultObj));
            } else {
                std::string customLabel;
                uintptr_t labelPtr = static_cast<uintptr_t>(label);
                if (labelPtr == 0 || !readStringAt(labelPtr, customLabel) || customLabel.empty()) {
                    labelPtr = reinterpret_cast<uintptr_t>(g_fallbackLabel);
                    customLabel = g_fallbackLabel;
                }
                if (customLabel == "The Vault") {
                    logf("label: configured custom label equals 'The Vault'; labels left untouched");
                } else {
                    bool needRestore = (customLabel != "The Vault")
                        && (oldStringPtr == labelPtr || currentText == customLabel);
                    std::memcpy(g_customTextObjStorage, &vtable, 8);
                    std::memcpy(g_customTextObjStorage + 8, &labelPtr, 8);
                    g_customTextObj.store(reinterpret_cast<uintptr_t>(g_customTextObjStorage),
                                          std::memory_order_release);
                    std::wstring why;
                    if (!installTextHook(why)) {
                        logf("label: text hook failed: %ls; custom label left to the mod",
                             why.c_str());
                    } else if (!writeU32(row + 4, RC_HASH)) {
                        logf("label: could not write the custom row key; The Vault text left untouched");
                    } else {
                        if (needRestore) {
                            if (writeU64(vaultObj + 8, reinterpret_cast<uint64_t>(g_vaultLabel))) {
                                logf("label: The Vault text restored (obj %llx, was %llx, now '%s')",
                                     static_cast<unsigned long long>(vaultObj),
                                     static_cast<unsigned long long>(oldStringPtr),
                                     g_vaultLabel);
                            } else {
                                logf("label: could not restore The Vault text (obj %llx)",
                                     static_cast<unsigned long long>(vaultObj));
                            }
                        } else {
                            logf("label: custom row now uses RC_HASH; The Vault text was already its own ('%s')",
                                 currentText.c_str());
                        }
                        writeU32(static_cast<uintptr_t>(r) + O_CHANGE, 0x00010001u);
                    }
                }
            }
        }
    } else {
        logf("label: custom row key %08x is neither RC_HASH nor The Vault's key; left untouched",
             rowKey);
    }

    fixOrder(static_cast<uintptr_t>(r), static_cast<uintptr_t>(clone));

    // Icon.  The mod is configured with custom_icon = false, so it leaves The
    // Vault's icon slot alone.  Our script loads a VISE picture; use its key
    // as the custom row's icon once it has really been loaded in this run.
    uint64_t pictureKey = 0;
    bool pictureFailed = false;
    bool found = findPictureKeyFromVise(pictureKey, pictureFailed);
    for (int i = 0; !found && !pictureFailed && i < 180; ++i) {
        Sleep(2000);
        found = findPictureKeyFromVise(pictureKey, pictureFailed);
    }
    if (found) {
        uintptr_t row2 = 0;
        uint32_t key2 = 0;
        uint64_t icon2 = 0;
        if (findCustomRow(static_cast<uintptr_t>(r), row2, key2, icon2)
            && writeU64(row2 + 8, pictureKey)) {
            writeU32(static_cast<uintptr_t>(r) + O_CHANGE, 0x00010001u);
            logf("icon: custom row %llx icon %016llx -> VISE picture %016llx",
                 static_cast<unsigned long long>(row2),
                 static_cast<unsigned long long>(icon2),
                 static_cast<unsigned long long>(pictureKey));
        } else {
            logf("icon: could not write VISE picture key %016llx",
                 static_cast<unsigned long long>(pictureKey));
        }
    } else {
        logf("icon: no VISE picture (%s); leaving the stock custom icon",
             pictureFailed ? "script reported failure" : "timed out");
    }
    logf("done");
}

static DWORD WINAPI threadProc(LPVOID) {
    run();
    return 0;
}

extern "C" BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = hinst;
        DisableThreadLibraryCalls(hinst);
        HANDLE h = CreateThread(nullptr, 0, threadProc, nullptr, 0, nullptr);
        if (h != nullptr) CloseHandle(h);
    }
    return TRUE;
}
