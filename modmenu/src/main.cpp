// Asphalt 8: Airborne Gold Edition (4.4.0.9 / 4.4.0j code) mod menu.
// 32-bit in-process DLL (A8MOD_INPROC): loaded into Asphalt8.exe, installs
// runtime patches ported from the public 4.4.0j Cheat Engine tables, and
// restores the original instruction bytes on disable / reset / exit.
// No game file is modified on disk.
//
// Build with -DA8MOD_INPROC: exports A8ModMenuStart, uses local memory APIs,
// an 840x640 top-level panel and a compact MOD pill for touch.
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0600
#include <windows.h>
#ifndef A8MOD_INPROC
#include <tlhelp32.h>
#include <psapi.h>
#endif
#include <shellapi.h>
#include <cstdint>
#include <cstdio>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <string>
#include <functional>
#include <algorithm>
#ifndef MOD_NOREPEAT
#define MOD_NOREPEAT 0x4000
#endif

static const wchar_t* kTitle = L"Asphalt 8 Mod Menu";
static const wchar_t* kBuild = L"Gold Edition 4.4.0.9  •  4.4.0j offsets  •  Insert = menu";

// ---------------------------------------------------------------- logging
static FILE* g_log = nullptr;
static void LogLine(const char* fmt, ...) {
    if (!g_log) return;
    va_list ap; va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
}

// ---------------------------------------------------------------- process / memory
static uint32_t g_pid = 0;
static uint32_t g_base = 0;
static bool g_attached = false;
static uint64_t g_attachTick = 0;
static const SIZE_T kCaveSize = 4096;

#ifdef A8MOD_INPROC
/* In-process: the DLL runs inside Asphalt8.exe, so every patch read and
 * write is a local operation on this process's own memory. */
static bool ReadRemote(uint32_t addr, void* buf, size_t n) {
    if (!addr || !buf) return false;
    memcpy(buf, (const void*)(uintptr_t)addr, n);
    return true;
}
static bool WriteRemote(uint32_t addr, const void* buf, size_t n) {
    if (!addr || !buf) return false;
    memcpy((void*)(uintptr_t)addr, buf, n);
    return true;
}
static bool WriteProtected(uint32_t addr, const void* data, size_t n) {
    void* p = (void*)(uintptr_t)addr;
    DWORD old = 0;
    if (!VirtualProtect(p, n, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(p, data, n);
    DWORD tmp = 0;
    VirtualProtect(p, n, old, &tmp);
    FlushInstructionCache(GetCurrentProcess(), p, n);
    return true;
}
/* Allocate a code cave within rel32 reach of the hook site, so both the
 * 5-byte E9 at the site and the jumps back to the game stay in range. */
static void* AllocateCave(uint32_t rva) {
    const int64_t base = (int64_t)g_base;
    const int64_t site = base + (int64_t)rva + 5;
    const int64_t kReach = 0x7FF00000LL;
    for (int64_t step = 0x10000; step <= 0x20000000; step <<= 1) {
        for (int sign = 1; sign >= -1; sign -= 2) {
            int64_t hint = (base + 0x10000 + sign * 2 * step) & ~(int64_t)0xFFFF;
            if (hint < 0x10000 || hint > 0x7FFF0000) continue;
            void* p = VirtualAlloc((void*)(uintptr_t)hint, kCaveSize,
                                   MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
            if (!p) continue;
            int64_t d = (int64_t)(uintptr_t)p - site;
            if (d >= -kReach && d <= kReach) return p;
            VirtualFree(p, 0, MEM_RELEASE);
        }
    }
    void* p = VirtualAlloc(nullptr, kCaveSize, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (p) {
        int64_t d = (int64_t)(uintptr_t)p - site;
        if (d >= -kReach && d <= kReach) return p;
        VirtualFree(p, 0, MEM_RELEASE);
    }
    return nullptr;
}
static void FreeCave(uint32_t cave) {
    if (cave) VirtualFree((void*)(uintptr_t)cave, 0, MEM_RELEASE);
}
#else
static HANDLE g_process = nullptr;

static bool ReadRemote(uint32_t addr, void* buf, size_t n) {
    if (!g_process) return false;
    SIZE_T got = 0;
    return ReadProcessMemory(g_process, (LPCVOID)(uintptr_t)addr, buf, n, &got) && got == n;
}
static bool WriteRemote(uint32_t addr, const void* buf, size_t n) {
    if (!g_process) return false;
    SIZE_T wrote = 0;
    return WriteProcessMemory(g_process, (LPVOID)(uintptr_t)addr, buf, n, &wrote) && wrote == n;
}
static bool WriteProtected(uint32_t addr, const void* data, size_t n) {
    if (!g_process) return false;
    DWORD old = 0;
    if (!VirtualProtectEx(g_process, (LPVOID)(uintptr_t)addr, n, PAGE_EXECUTE_READWRITE, &old)) return false;
    SIZE_T wrote = 0;
    BOOL ok = WriteProcessMemory(g_process, (LPVOID)(uintptr_t)addr, data, n, &wrote);
    DWORD tmp = 0;
    VirtualProtectEx(g_process, (LPVOID)(uintptr_t)addr, n, old, &tmp);
    FlushInstructionCache(g_process, (LPCVOID)(uintptr_t)addr, n);
    return ok && wrote == n;
}

static DWORD FindGamePid() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    DWORD pid = 0;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"Asphalt8.exe") == 0) { pid = pe.th32ProcessID; break; }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return pid;
}

static bool GetModuleBase(DWORD pid, HANDLE process, uint32_t& base) {
    base = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap != INVALID_HANDLE_VALUE) {
        MODULEENTRY32W me{};
        me.dwSize = sizeof(me);
        if (Module32FirstW(snap, &me)) {
            for (;;) {
                if (_wcsicmp(me.szModule, L"Asphalt8.exe") == 0) {
                    base = (uint32_t)(uintptr_t)me.modBaseAddr;
                    break;
                }
                if (base != 0) break;
                if (!Module32NextW(snap, &me)) break;
            }
        }
        CloseHandle(snap);
    }
    if (base) return true;
    HMODULE mods[16]; DWORD needed = 0;
    if (EnumProcessModules(process, mods, sizeof(mods), &needed) && needed >= sizeof(HMODULE)) {
        base = (uint32_t)(uintptr_t)mods[0];
        return base != 0;
    }
    return false;
}
static void FreeCave(uint32_t cave) {
    if (cave) VirtualFreeEx(g_process, (LPVOID)(uintptr_t)cave, 0, MEM_RELEASE);
}
#endif

static uint32_t CheckGameBase(uint32_t base) {
    // Original bytes at the main credit-encoding site identify the 4.4.0j code.
    const uint8_t sig[] = {0x8B, 0x47, 0x04, 0x8B, 0xCE};
    uint8_t got[sizeof(sig)]{};
    if (!ReadRemote(base + 0x1AEC56, got, sizeof(got))) return 0;
    if (memcmp(got, sig, sizeof(sig)) != 0) return 0;
    return base;
}

// ---------------------------------------------------------------- patch engine
struct Injection {
    uint32_t rva;
    std::vector<uint8_t> orig;
    uint32_t cave = 0;
    bool active = false;
};
struct DirectPatch {
    uint32_t rva;
    std::vector<uint8_t> orig;
    std::vector<uint8_t> patched;
    bool active = false;
};

static void Push32(std::vector<uint8_t>& v, uint32_t x) {
    v.push_back((uint8_t)(x & 0xFF)); v.push_back((uint8_t)((x >> 8) & 0xFF));
    v.push_back((uint8_t)((x >> 16) & 0xFF)); v.push_back((uint8_t)((x >> 24) & 0xFF));
}
static void EmitJmpRva(std::vector<uint8_t>& c, uint32_t cave, uint32_t base, uint32_t targetRva) {
    uint32_t from = cave + (uint32_t)c.size();
    int32_t rel = (int32_t)((int64_t)base + targetRva - ((int64_t)from + 5));
    c.push_back(0xE9); Push32(c, (uint32_t)rel);
}
static void EmitJccRva(std::vector<uint8_t>& c, uint32_t cave, uint32_t base, uint8_t cc, uint32_t targetRva) {
    uint32_t from = cave + (uint32_t)c.size();
    int32_t rel = (int32_t)((int64_t)base + targetRva - ((int64_t)from + 6));
    c.push_back(0x0F); c.push_back(cc); Push32(c, (uint32_t)rel);
}

static bool VerifyOrig(const Injection& inj) {
    if (!g_attached) return false;
    uint8_t got[64]{};
    if (inj.orig.size() > sizeof(got)) return false;
    if (!ReadRemote(g_base + inj.rva, got, inj.orig.size())) return false;
    return memcmp(got, inj.orig.data(), inj.orig.size()) == 0;
}
static bool VerifyOrig(const DirectPatch& p) {
    if (!g_attached) return false;
    uint8_t got[64]{};
    if (p.orig.size() > sizeof(got)) return false;
    if (!ReadRemote(g_base + p.rva, got, p.orig.size())) return false;
    return memcmp(got, p.orig.data(), p.orig.size()) == 0;
}

static bool DirectEnable(DirectPatch& p) {
    if (p.active) return true;
    if (!VerifyOrig(p)) { LogLine("FAIL direct 0x%X: signature mismatch", p.rva); return false; }
    if (!WriteProtected(g_base + p.rva, p.patched.data(), p.patched.size())) return false;
    p.active = true;
    LogLine("ON  direct 0x%X (%zu bytes)", p.rva, p.patched.size());
    return true;
}
static void DirectDisable(DirectPatch& p) {
    if (!p.active) return;
    if (g_attached) WriteProtected(g_base + p.rva, p.orig.data(), p.orig.size());
    p.active = false;
    LogLine("OFF direct 0x%X", p.rva);
}

typedef std::function<std::vector<uint8_t>(uint32_t cave, uint32_t base)> CodeBuilder;
static bool InjectionEnable(Injection& inj, const CodeBuilder& build, uint32_t dataOff = 0,
                            const void* data = nullptr, size_t dataLen = 0) {
    if (inj.active) return true;
    if (!VerifyOrig(inj)) { LogLine("FAIL inject 0x%X: signature mismatch", inj.rva); return false; }
    uint32_t cave = 0;
#ifdef A8MOD_INPROC
    cave = (uint32_t)(uintptr_t)AllocateCave(inj.rva);
    if (!cave) {
        LogLine("FAIL inject 0x%X: no code cave within rel32 reach of base 0x%X", inj.rva, g_base);
        return false;
    }
#else
    cave = (uint32_t)(uintptr_t)VirtualAllocEx(g_process, nullptr, kCaveSize,
                                               MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!cave) { LogLine("FAIL inject 0x%X: VirtualAllocEx error %lu", inj.rva, GetLastError()); return false; }
#endif
    std::vector<uint8_t> code = build(cave, g_base);
    int64_t delta = (int64_t)cave - ((int64_t)g_base + inj.rva + 5);
    if (code.empty() || code.size() + 64 > kCaveSize ||
        (data && dataLen && dataOff + dataLen > kCaveSize) ||
        delta < -2147483647LL - 1 || delta > 2147483647LL) {
        FreeCave(cave);
        return false;
    }
    if (!WriteRemote(cave, code.data(), code.size()) ||
        (data && dataLen && !WriteRemote(cave + dataOff, data, dataLen))) {
        FreeCave(cave);
        return false;
    }
    std::vector<uint8_t> patch(inj.orig.size(), 0x90);
    patch[0] = 0xE9;
    int32_t rel = (int32_t)delta;
    memcpy(patch.data() + 1, &rel, 4);
    if (!WriteProtected(g_base + inj.rva, patch.data(), patch.size())) {
        FreeCave(cave);
        return false;
    }
    inj.cave = cave;
    inj.active = true;
    LogLine("ON  inject 0x%X cave=0x%X code=%zu", inj.rva, cave, code.size());
    return true;
}
static void InjectionDisable(Injection& inj) {
    if (!inj.active) return;
    if (g_attached) WriteProtected(g_base + inj.rva, inj.orig.data(), inj.orig.size());
    if (g_attached && inj.cave) {
        Sleep(2); // let any thread that may be inside the cave finish before releasing it
        FreeCave(inj.cave);
    }
    inj.cave = 0; inj.active = false;
    LogLine("OFF inject 0x%X", inj.rva);
}

// ---------------------------------------------------------------- mods
enum ModId {
    MOD_CREDITS = 0,
    MOD_FREE_BUY,
    MOD_MONEY_MOD,
    MOD_UNLIMITED_MASTERY,
    MOD_FREE_BOOSTERS,
    MOD_TRY_ALL,
    MOD_MAX_ALL,
    MOD_PRO_ALL,
    MOD_UNLOCK_RND,
    MOD_UNLOCK_SEASONS,
    MOD_UNLOCK_MOTO,
    MOD_UNLIMITED_NITRO,
    MOD_UNLIMITED_DRIFT,
    MOD_UNLIMITED_SPEED,
    MOD_NO_CRASH,
    MOD_SAFE_CRASH,
    MOD_NO_TRAFFIC,
    MOD_GHOST,
    MOD_CAREER_FINISH,
    MOD_COUNT
};

struct ModText { ModId id; const wchar_t* label; const wchar_t* tip; };
static const ModText kModText[MOD_COUNT] = {
    {MOD_CREDITS, L"Set Credits",
     L"Sets the credits value written by the game's secure wallet. Enable, then open the garage, buy something or finish a race to apply. Disable after applying."},
    {MOD_FREE_BUY, L"Free Buy Credit Vehicles",
     L"Makes credit-priced vehicles, boosters and decals use the free-buy price path. Disables Money Mod."},
    {MOD_MONEY_MOD, L"Money Mod (Tokens to Credits)",
     L"Makes purchases treat token prices as credits. Alternative to Free Buy; mutually exclusive with it."},
    {MOD_UNLIMITED_MASTERY, L"Unlimited Mastery Rewards",
     L"Resets mastery reward flags and the unlock threshold so Mastery races can be replayed and claimed repeatedly for Pro Kit boxes, engine cards, tokens and blueprints. Main source of real Pro Kit cards offline."},
    {MOD_FREE_BOOSTERS, L"Free Boosters (no consumption)",
     L"Using a booster no longer consumes a booster charge."},
    {MOD_TRY_ALL, L"Try All Vehicles",
     L"Lets you try every vehicle in events and career events without owning it."},
    {MOD_MAX_ALL, L"Max All Cars (temporary)",
     L"Sets all four standard upgrade slots of the displayed car to MAX (5) in the tuning view. Preview/temporary; allows Max-level events and R&D."},
    {MOD_PRO_ALL, L"Pro All Cars (temporary)",
     L"Sets all four Pro Kit upgrade slots of the displayed car to level 5 in the tuning view (temporary / visual). Use Unlimited Mastery Rewards for real Pro Kit cards and upgrades."},
    {MOD_UNLOCK_RND, L"Unlock R&D Labs",
     L"Unlocks R&D Lab events."},
    {MOD_UNLOCK_SEASONS, L"Unlock All Seasons",
     L"Unlocks every career season and its events."},
    {MOD_UNLOCK_MOTO, L"Unlock Moto Blitz",
     L"Unlocks Moto Blitz seasons and its mastery gates."},
    {MOD_UNLIMITED_NITRO, L"Unlimited Nitro",
     L"Nitro is not consumed while racing."},
    {MOD_UNLIMITED_DRIFT, L"Unlimited Drift",
     L"Drifting is not cut short."},
    {MOD_UNLIMITED_SPEED, L"Unlimited Speed",
     L"Raises the car's speed limit."},
    {MOD_NO_CRASH, L"No Crash",
     L"Your car does not crash."},
    {MOD_SAFE_CRASH, L"Safe Crash",
     L"A crash does not take you out of the race."},
    {MOD_NO_TRAFFIC, L"No Traffic",
     L"Races are set up without traffic."},
    {MOD_GHOST, L"Ghost Vehicle",
     L"Your car can drive through other cars."},
    {MOD_CAREER_FINISH, L"Career Finish",
     L"Finishes the current race in your favour on supported race modes. Enable during a race, then disable afterwards. Useful for farming credits and rewards."}
};

// Patch objects
static Injection inj_credits{0x1AEC56, {0x8B, 0x47, 0x04, 0x8B, 0xCE}};
static std::wstring g_dataDir;
static HWND g_hwnd = nullptr;
static uint32_t g_creditsValue = 9000000;
static int g_panelX = -1, g_panelY = -1; // 840x640 panel top-left, desktop pixels
static int g_pillX = -1, g_pillY = -1;   // collapsed MOD pill top-left
static bool g_expanded = false;          // false: compact always-visible MOD pill
static bool g_pillPressed = false, g_pillDragging = false;
static bool g_dragging = false;
static POINT g_dragCursorStart{}, g_dragGrab{};
static bool g_pollInsertDown = false;
static bool g_insertHandled = false; /* this Insert press was already handled by hook/hotkey */

static void InitDataDir() {
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        g_dataDir = std::wstring(buf) + L"\\Asphalt8ModMenu\\";
    } else {
        wchar_t tmp[MAX_PATH]{};
        DWORD m = GetTempPathW(MAX_PATH, tmp);
        g_dataDir = (m > 0 && m < MAX_PATH ? std::wstring(tmp) : std::wstring(L".\\")) + L"Asphalt8ModMenu\\";
    }
    CreateDirectoryW(g_dataDir.c_str(), nullptr);
}
static std::wstring ConfigPath() { return g_dataDir + L"Asphalt8ModMenu.ini"; }
static std::wstring LogPath() { return g_dataDir + L"Asphalt8ModMenu.log"; }
static void LoadConfig() {
    if (g_dataDir.empty()) return;
    std::wstring path = ConfigPath();
    int c = (int)GetPrivateProfileIntW(L"trainer", L"credits", 9000000, path.c_str());
    if (c < 0) c = 0;
    if (c > 999999999) c = 999999999;
    g_creditsValue = (uint32_t)c;
    g_panelX = (int)GetPrivateProfileIntW(L"window", L"x", (UINT)-1, path.c_str());
    g_panelY = (int)GetPrivateProfileIntW(L"window", L"y", (UINT)-1, path.c_str());
    g_pillX = (int)GetPrivateProfileIntW(L"window", L"pill_x", (UINT)-1, path.c_str());
    g_pillY = (int)GetPrivateProfileIntW(L"window", L"pill_y", (UINT)-1, path.c_str());
}
static void SaveConfig() {
    if (g_dataDir.empty()) return;
    std::wstring path = ConfigPath();
    wchar_t buf[32];
    swprintf(buf, 32, L"%u", g_creditsValue);
    WritePrivateProfileStringW(L"trainer", L"credits", buf, path.c_str());
    if (g_panelX >= 0 && g_panelY >= 0) {
        swprintf(buf, 32, L"%ld", (long)g_panelX);
        WritePrivateProfileStringW(L"window", L"x", buf, path.c_str());
        swprintf(buf, 32, L"%ld", (long)g_panelY);
        WritePrivateProfileStringW(L"window", L"y", buf, path.c_str());
    }
    if (g_pillX >= 0 && g_pillY >= 0) {
        swprintf(buf, 32, L"%ld", (long)g_pillX);
        WritePrivateProfileStringW(L"window", L"pill_x", buf, path.c_str());
        swprintf(buf, 32, L"%ld", (long)g_pillY);
        WritePrivateProfileStringW(L"window", L"pill_y", buf, path.c_str());
    }
}

static Injection inj_price{0x9BAE63, {0x8B, 0x30, 0x39, 0x56, 0x30}};
static int g_priceMode = 0; // 0 off, 1 free buy (2), 2 money mod (0)

static Injection inj_mastery{0x4EC3C7, {0x3B, 0x90, 0x00, 0x02, 0x00, 0x00}};
static DirectPatch dp_mastery_reward{0x83777D,
    {0x75,0x12,0x8B,0x0F,0x8B,0xC6,0x5F,0x89,0x0E,0x66,0xC7,0x46,0x04,0x00,0x00},
    {0x90,0x90,0x8B,0x0F,0x8B,0xC6,0x5F,0x89,0x0E,0x66,0xC7,0x46,0x04,0x01,0x00}};

static Injection inj_boosters{0x83B24E, {0x83,0x86,0x08,0x04,0x00,0x00,0xF0}};
static DirectPatch dp_tryall{0x1AEEC6, {0x74,0x11,0x51,0x8D,0x4D,0x08}, {0x75,0x11,0x51,0x8D,0x4D,0x08}};
static Injection inj_max{0xB9103F, {0x8B,0x07,0x89,0x01,0x8B,0x47,0x04}};
static Injection inj_pro{0xB91055, {0x8B,0x47,0x10,0x89,0x41,0x10}};
static Injection inj_rnd{0xAA76C5, {0x89,0x83,0xD0,0x00,0x00,0x00}};
static Injection inj_seasons{0x66577D, {0x5E,0x8B,0x44,0xC8,0x04}};
static Injection inj_events{0x9DD3A3, {0x3B,0x93,0x80,0x00,0x00,0x00}};
static Injection inj_moto{0xB46F88, {0x8B,0x46,0x04,0x89,0x84,0x24,0xC4,0x00,0x00,0x00}};
static Injection inj_moto2{0x72BC05, {0x3B,0x90,0xFC,0x01,0x00,0x00}};

static Injection inj_nitro{0xD0799D, {0x8B,0x41,0x28,0x83,0xC1,0x28}};
static Injection inj_drift{0x75CDD8, {0x80,0x7F,0x40,0x00,0x0F,0x84,0x3D,0x01,0x00,0x00}};
static Injection inj_speed{0x4B34F9, {0xF3,0x0F,0x11,0x45,0xEC}};
static Injection inj_nocrash{0xD03541, {0x38,0x86,0xE7,0x01,0x00,0x00}};
static DirectPatch dp_safecrash{0xD03619, {0x74}, {0x75}};
static Injection inj_notraffic{0xAC4DA, {0x0F,0xB6,0x46,0x33,0x88,0x42,0x33}};
static DirectPatch dp_ghost{0xD0311D, {0x80,0xBF,0x76,0x01,0x00,0x00,0x00},
                            {0x90,0x90,0x90,0x90,0x90,0x90,0x90}};
static Injection inj_career{0xDE3345, {0x8B,0x40,0x10,0x89,0x44,0x24,0x14}};
static std::vector<DirectPatch> g_careerDirect = {
    {0xADA214, {0x0F,0x85,0xD6,0x04,0x00,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}},
    {0xB4FA17, {0x74,0x0E}, {0x90,0x90}},
    {0xB4FA7A, {0x3B,0x44,0x24,0x1C}, {0x90,0x90,0x90,0x90}},
    {0xBB91AE, {0x76,0x10}, {0x90,0x90}},
    {0xC723BB, {0x76,0x10}, {0x90,0x90}},
    {0x14F091, {0x76,0x3F}, {0x90,0x90}},
};

// ---------------------------------------------------------------- mod actions
static bool g_modEnabled[MOD_COUNT]{};

static bool CreditsApply(uint32_t value) {
    g_creditsValue = value;
    if (!g_attached) return false;
    if (!inj_credits.active) {
        bool ok = InjectionEnable(inj_credits, [](uint32_t cave, uint32_t base) {
            std::vector<uint8_t> c;
            c.push_back(0x8B); c.push_back(0x35); Push32(c, cave + 0x800); // mov esi,[credits]
            const uint8_t orig[] = {0x8B,0x47,0x04,0x8B,0xCE};
            c.insert(c.end(), orig, orig + sizeof(orig));
            EmitJmpRva(c, cave, base, 0x1AEC5B);
            return c;
        }, 0x800, &value, sizeof(value));
        if (!ok) return false;
        g_modEnabled[MOD_CREDITS] = true;
        LogLine("Credits value = %u", value);
        return true;
    }
    if (!WriteRemote(inj_credits.cave + 0x800, &value, sizeof(value))) return false;
    LogLine("Credits value updated = %u", value);
    return true;
}
static void CreditsDisable() {
    InjectionDisable(inj_credits);
    g_modEnabled[MOD_CREDITS] = false;
}

static bool PriceModeSet(int mode) {
    if (mode == g_priceMode) return true;
    if (inj_price.active) { InjectionDisable(inj_price); g_priceMode = 0; }
    if (mode == 0) {
        g_modEnabled[MOD_FREE_BUY] = false;
        g_modEnabled[MOD_MONEY_MOD] = false;
        return true;
    }
    uint32_t val = (mode == 1) ? 2 : 0;
    bool ok = InjectionEnable(inj_price, [val](uint32_t cave, uint32_t base) {
        std::vector<uint8_t> c;
        c.push_back(0x8B); c.push_back(0x30);                 // mov esi,[eax]
        c.push_back(0xC7); c.push_back(0x46); c.push_back(0x30); Push32(c, val); // mov dword [esi+30],val
        c.push_back(0x39); c.push_back(0x56); c.push_back(0x30); // cmp [esi+30],edx
        EmitJmpRva(c, cave, base, 0x9BAE68);
        return c;
    });
    if (!ok) return false;
    g_priceMode = mode;
    g_modEnabled[MOD_FREE_BUY] = (mode == 1);
    g_modEnabled[MOD_MONEY_MOD] = (mode == 2);
    return true;
}

static bool MasteryEnable() {
    if (g_modEnabled[MOD_UNLIMITED_MASTERY]) return true;
    bool ok = InjectionEnable(inj_mastery, [](uint32_t cave, uint32_t base) {
        std::vector<uint8_t> c;
        // mov dword [eax+0x200], 0
        c.push_back(0xC7); c.push_back(0x80); Push32(c, 0x200); Push32(c, 0);
        c.insert(c.end(), inj_mastery.orig.begin(), inj_mastery.orig.end());
        EmitJmpRva(c, cave, base, 0x4EC3CD);
        return c;
    });
    if (!ok) return false;
    if (!DirectEnable(dp_mastery_reward)) {
        InjectionDisable(inj_mastery);
        return false;
    }
    g_modEnabled[MOD_UNLIMITED_MASTERY] = true;
    return true;
}
static void MasteryDisable() {
    DirectDisable(dp_mastery_reward);
    InjectionDisable(inj_mastery);
    g_modEnabled[MOD_UNLIMITED_MASTERY] = false;
}

static bool CareerFinishEnable() {
    if (g_modEnabled[MOD_CAREER_FINISH]) return true;
    // Direct patches first (revert if one fails).
    size_t i = 0;
    for (; i < g_careerDirect.size(); ++i) {
        if (!DirectEnable(g_careerDirect[i])) break;
    }
    if (i != g_careerDirect.size()) {
        while (i--) DirectDisable(g_careerDirect[i]);
        return false;
    }
    bool ok = InjectionEnable(inj_career, [](uint32_t cave, uint32_t base) {
        std::vector<uint8_t> c;
        // mov dword [eax+0x10], 0x15
        c.push_back(0xC7); c.push_back(0x40); c.push_back(0x10); Push32(c, 0x15);
        c.insert(c.end(), inj_career.orig.begin(), inj_career.orig.end());
        EmitJmpRva(c, cave, base, 0xDE334C);
        return c;
    });
    if (!ok) {
        for (size_t j = 0; j < g_careerDirect.size(); ++j) DirectDisable(g_careerDirect[j]);
        return false;
    }
    g_modEnabled[MOD_CAREER_FINISH] = true;
    return true;
}
static void CareerFinishDisable() {
    InjectionDisable(inj_career);
    for (size_t i = 0; i < g_careerDirect.size(); ++i) DirectDisable(g_careerDirect[i]);
    g_modEnabled[MOD_CAREER_FINISH] = false;
}

static bool SetModEnabled(ModId id, bool enable) {
    if (!g_attached) return false;
    bool ok = true;
    switch (id) {
        case MOD_CREDITS:
            if (enable) ok = CreditsApply(g_creditsValue); else CreditsDisable();
            break;
        case MOD_FREE_BUY:
            ok = PriceModeSet(enable ? 1 : 0);
            break;
        case MOD_MONEY_MOD:
            ok = PriceModeSet(enable ? 2 : 0);
            break;
        case MOD_UNLIMITED_MASTERY:
            if (enable) ok = MasteryEnable(); else MasteryDisable();
            break;
        case MOD_FREE_BOOSTERS:
            if (enable) {
                ok = InjectionEnable(inj_boosters, [](uint32_t cave, uint32_t base) {
                    std::vector<uint8_t> c;
                    const uint8_t add0[] = {0x83,0x86,0x08,0x04,0x00,0x00,0x00};
                    c.insert(c.end(), add0, add0 + sizeof(add0));
                    EmitJmpRva(c, cave, base, 0x83B255);
                    return c;
                });
            } else InjectionDisable(inj_boosters);
            g_modEnabled[id] = inj_boosters.active;
            break;
        case MOD_TRY_ALL:
            if (enable) ok = DirectEnable(dp_tryall); else DirectDisable(dp_tryall);
            g_modEnabled[id] = dp_tryall.active;
            break;
        case MOD_MAX_ALL:
            if (enable) {
                ok = InjectionEnable(inj_max, [](uint32_t cave, uint32_t base) {
                    std::vector<uint8_t> c;
                    // mov dword [edi+0/4/8/C], 5
                    c.push_back(0xC7); c.push_back(0x07); Push32(c, 5);
                    for (int off : {4, 8, 12}) {
                        c.push_back(0xC7); c.push_back(0x47); c.push_back((uint8_t)off); Push32(c, 5);
                    }
                    c.insert(c.end(), inj_max.orig.begin(), inj_max.orig.end());
                    EmitJmpRva(c, cave, base, 0xB91046);
                    return c;
                });
            } else InjectionDisable(inj_max);
            g_modEnabled[id] = inj_max.active;
            break;
        case MOD_PRO_ALL:
            if (enable) {
                ok = InjectionEnable(inj_pro, [](uint32_t cave, uint32_t base) {
                    std::vector<uint8_t> c;
                    for (int off : {0x10, 0x14, 0x18, 0x1C}) {
                        c.push_back(0xC7); c.push_back(0x47); c.push_back((uint8_t)off); Push32(c, 5);
                    }
                    c.insert(c.end(), inj_pro.orig.begin(), inj_pro.orig.end());
                    EmitJmpRva(c, cave, base, 0xB9105B);
                    return c;
                });
            } else InjectionDisable(inj_pro);
            g_modEnabled[id] = inj_pro.active;
            break;
        case MOD_UNLOCK_RND:
            if (enable) {
                ok = InjectionEnable(inj_rnd, [](uint32_t cave, uint32_t base) {
                    std::vector<uint8_t> c;
                    c.push_back(0xB8); Push32(c, 0); // mov eax,0
                    c.insert(c.end(), inj_rnd.orig.begin(), inj_rnd.orig.end());
                    EmitJmpRva(c, cave, base, 0xAA76CB);
                    return c;
                });
            } else InjectionDisable(inj_rnd);
            g_modEnabled[id] = inj_rnd.active;
            break;
        case MOD_UNLOCK_SEASONS:
            if (enable) {
                ok = InjectionEnable(inj_seasons, [](uint32_t cave, uint32_t base) {
                    std::vector<uint8_t> c;
                    // mov dword [eax+ecx*8+4], 0; pop esi; mov eax,[eax+ecx*8+4]
                    c.push_back(0xC7); c.push_back(0x44); c.push_back(0xC8); c.push_back(0x04); Push32(c, 0);
                    c.insert(c.end(), inj_seasons.orig.begin(), inj_seasons.orig.end());
                    EmitJmpRva(c, cave, base, 0x665782);
                    return c;
                });
                if (ok) {
                    ok = InjectionEnable(inj_events, [](uint32_t cave, uint32_t base) {
                        std::vector<uint8_t> c;
                        // mov dword [ebx+0x80], 0 (replaces the season/event lock comparison)
                        c.push_back(0xC7); c.push_back(0x83); Push32(c, 0x80); Push32(c, 0);
                        EmitJmpRva(c, cave, base, 0x9DD3A9);
                        return c;
                    });
                    if (!ok) InjectionDisable(inj_seasons);
                }
            } else {
                InjectionDisable(inj_events);
                InjectionDisable(inj_seasons);
            }
            g_modEnabled[id] = inj_seasons.active && inj_events.active;
            break;
        case MOD_UNLOCK_MOTO:
            if (enable) {
                ok = InjectionEnable(inj_moto, [](uint32_t cave, uint32_t base) {
                    std::vector<uint8_t> c;
                    // mov dword [esi+4], 0; mov eax,[esi+4]; mov [esp+0xC4],eax
                    c.push_back(0xC7); c.push_back(0x46); c.push_back(0x04); Push32(c, 0);
                    c.insert(c.end(), inj_moto.orig.begin(), inj_moto.orig.end());
                    EmitJmpRva(c, cave, base, 0xB46F92);
                    return c;
                });
                if (ok) {
                    ok = InjectionEnable(inj_moto2, [](uint32_t cave, uint32_t base) {
                        std::vector<uint8_t> c;
                        // mov dword [eax+0x1FC], 0; cmp edx,[eax+0x1FC]
                        c.push_back(0xC7); c.push_back(0x80); Push32(c, 0x1FC); Push32(c, 0);
                        c.insert(c.end(), inj_moto2.orig.begin(), inj_moto2.orig.end());
                        EmitJmpRva(c, cave, base, 0x72BC0B);
                        return c;
                    });
                    if (!ok) InjectionDisable(inj_moto);
                }
            } else {
                InjectionDisable(inj_moto2);
                InjectionDisable(inj_moto);
            }
            g_modEnabled[id] = inj_moto.active && inj_moto2.active;
            break;
        case MOD_UNLIMITED_NITRO:
            if (enable) {
                ok = InjectionEnable(inj_nitro, [](uint32_t cave, uint32_t base) {
                    std::vector<uint8_t> c;
                    // mov dword [ecx+0x28], 0xF9D75A18
                    c.push_back(0xC7); c.push_back(0x41); c.push_back(0x28); Push32(c, 0xF9D75A18u);
                    c.insert(c.end(), inj_nitro.orig.begin(), inj_nitro.orig.end());
                    EmitJmpRva(c, cave, base, 0xD079A3);
                    return c;
                });
            } else InjectionDisable(inj_nitro);
            g_modEnabled[id] = inj_nitro.active;
            break;
        case MOD_UNLIMITED_DRIFT:
            if (enable) {
                ok = InjectionEnable(inj_drift, [](uint32_t cave, uint32_t base) {
                    std::vector<uint8_t> c;
                    const uint8_t set1[] = {0xC6,0x47,0x40,0x01};
                    c.insert(c.end(), set1, set1 + sizeof(set1));
                    const uint8_t cmp[] = {0x80,0x7F,0x40,0x00};
                    c.insert(c.end(), cmp, cmp + sizeof(cmp));
                    EmitJccRva(c, cave, base, 0x84, 0x75CF1F); // je 0x75CF1F
                    EmitJmpRva(c, cave, base, 0x75CDE2);       // else return
                    return c;
                });
            } else InjectionDisable(inj_drift);
            g_modEnabled[id] = inj_drift.active;
            break;
        case MOD_UNLIMITED_SPEED:
            if (enable) {
                ok = InjectionEnable(inj_speed, [](uint32_t cave, uint32_t base) {
                    std::vector<uint8_t> c;
                    // mov dword [ebp-0x14], 0x7F800000 (+inf float)
                    c.push_back(0xC7); c.push_back(0x45); c.push_back(0xEC); Push32(c, 0x7F800000u);
                    EmitJmpRva(c, cave, base, 0x4B34FE);
                    return c;
                });
            } else InjectionDisable(inj_speed);
            g_modEnabled[id] = inj_speed.active;
            break;
        case MOD_NO_CRASH:
            if (enable) {
                ok = InjectionEnable(inj_nocrash, [](uint32_t cave, uint32_t base) {
                    std::vector<uint8_t> c;
                    c.push_back(0xB0); c.push_back(0x00); // mov al,0
                    c.insert(c.end(), inj_nocrash.orig.begin(), inj_nocrash.orig.end());
                    EmitJmpRva(c, cave, base, 0xD03547);
                    return c;
                });
            } else InjectionDisable(inj_nocrash);
            g_modEnabled[id] = inj_nocrash.active;
            break;
        case MOD_SAFE_CRASH:
            if (enable) ok = DirectEnable(dp_safecrash); else DirectDisable(dp_safecrash);
            g_modEnabled[id] = dp_safecrash.active;
            break;
        case MOD_NO_TRAFFIC:
            if (enable) {
                ok = InjectionEnable(inj_notraffic, [](uint32_t cave, uint32_t base) {
                    std::vector<uint8_t> c;
                    const uint8_t set0[] = {0xC6,0x46,0x33,0x00};
                    c.insert(c.end(), set0, set0 + sizeof(set0));
                    c.insert(c.end(), inj_notraffic.orig.begin(), inj_notraffic.orig.end());
                    EmitJmpRva(c, cave, base, 0xAC4E1);
                    return c;
                });
            } else InjectionDisable(inj_notraffic);
            g_modEnabled[id] = inj_notraffic.active;
            break;
        case MOD_GHOST:
            if (enable) ok = DirectEnable(dp_ghost); else DirectDisable(dp_ghost);
            g_modEnabled[id] = dp_ghost.active;
            break;
        case MOD_CAREER_FINISH:
            if (enable) ok = CareerFinishEnable(); else CareerFinishDisable();
            break;
        default: ok = false; break;
    }
    if (!ok) LogLine("FAILED toggling mod %d -> %s", (int)id, enable ? "on" : "off");
    return ok;
}

static void DisableAllMods() {
    if (!g_attached) return;
    for (int i = 0; i < MOD_COUNT; ++i) {
        if (g_modEnabled[i]) SetModEnabled((ModId)i, false);
    }
    // Defensive cleanup of anything left active.
    CareerFinishDisable();
    MasteryDisable();
    CreditsDisable();
    PriceModeSet(0);
    InjectionDisable(inj_boosters); InjectionDisable(inj_max); InjectionDisable(inj_pro);
    InjectionDisable(inj_rnd); InjectionDisable(inj_seasons); InjectionDisable(inj_events);
    InjectionDisable(inj_moto); InjectionDisable(inj_moto2);
    InjectionDisable(inj_nitro); InjectionDisable(inj_drift); InjectionDisable(inj_speed);
    InjectionDisable(inj_nocrash); InjectionDisable(inj_notraffic);
    DirectDisable(dp_tryall); DirectDisable(dp_safecrash); DirectDisable(dp_ghost);
}

static void ResetPatchObjects() {
    inj_credits.active = false; inj_credits.cave = 0;
    inj_price.active = false; inj_price.cave = 0; g_priceMode = 0;
    inj_mastery.active = false; inj_mastery.cave = 0; dp_mastery_reward.active = false;
    inj_boosters.active = false; inj_boosters.cave = 0;
    dp_tryall.active = false;
    inj_max.active = false; inj_max.cave = 0; inj_pro.active = false; inj_pro.cave = 0;
    inj_rnd.active = false; inj_rnd.cave = 0;
    inj_seasons.active = false; inj_seasons.cave = 0;
    inj_events.active = false; inj_events.cave = 0;
    inj_moto.active = false; inj_moto.cave = 0;
    inj_moto2.active = false; inj_moto2.cave = 0;
    inj_nitro.active = false; inj_nitro.cave = 0;
    inj_drift.active = false; inj_drift.cave = 0;
    inj_speed.active = false; inj_speed.cave = 0;
    inj_nocrash.active = false; inj_nocrash.cave = 0;
    dp_safecrash.active = false;
    inj_notraffic.active = false; inj_notraffic.cave = 0;
    dp_ghost.active = false;
    inj_career.active = false; inj_career.cave = 0;
    for (auto& d : g_careerDirect) d.active = false;
    memset(g_modEnabled, 0, sizeof(g_modEnabled));
}

#ifdef A8MOD_INPROC
static void DetachGame() {
    g_pid = 0; g_base = 0; g_attached = false;
    ResetPatchObjects();
}
static bool AttachGame() {
    if (g_attached) return true;
    uint32_t base = (uint32_t)(uintptr_t)GetModuleHandleW(nullptr);
    if (!base) return false;
    if (!CheckGameBase(base)) {
        LogLine("Build signature does not match 4.4.0j (base=0x%X); patches disabled", base);
        return false;
    }
    g_pid = GetCurrentProcessId();
    g_base = base;
    g_attached = true;
    g_attachTick = GetTickCount64();
    ResetPatchObjects();
    LogLine("Attached pid=%lu base=0x%X (in-process)", g_pid, base);
    return true;
}
#else
static void DetachGame() {
    if (g_process) CloseHandle(g_process);
    g_process = nullptr;
    g_pid = 0; g_base = 0; g_attached = false;
    ResetPatchObjects();
}
static bool AttachGame() {
    if (g_attached) return true;
    DWORD pid = FindGamePid();
    if (!pid) return false;
    HANDLE h = OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_QUERY_INFORMATION,
                           FALSE, pid);
    if (!h) h = OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE | 0x1000, FALSE, pid);
    if (!h) return false;
    uint32_t base = 0;
    if (!GetModuleBase(pid, h, base) || !base) { CloseHandle(h); return false; }
    g_process = h; g_pid = pid; g_base = base;
    if (!CheckGameBase(base)) {
        LogLine("Found pid %lu base=0x%X but build signature does not match 4.4.0j", pid, base);
        CloseHandle(g_process); g_process = nullptr; g_pid = 0; g_base = 0; return false;
    }
    g_attached = true;
    g_attachTick = GetTickCount64();
    ResetPatchObjects();
    LogLine("Attached pid=%lu base=0x%X", pid, base);
    return true;
}
#endif

static bool g_autoExit = false;
static bool g_hiddenStart = false;
static bool g_selfTest = false;
static uint64_t g_startTick = 0;
static const UINT WM_APP_TOGGLE = WM_APP + 1;
static const UINT WM_APP_SHUTDOWN = WM_APP + 2;
static HHOOK g_kbHook = nullptr;
static bool g_insertDown = false;
static uint64_t g_lastHotkeyTick = 0;

// ---------------------------------------------------------------- UI layout
static const int kWinW = 840, kWinH = 640;
static const int kPillW = 96, kPillH = 48;

static void GetDesktopSize(int& w, int& h) {
    w = GetSystemMetrics(SM_CXSCREEN);
    h = GetSystemMetrics(SM_CYSCREEN);
    if (w <= 0) w = 1152;
    if (h <= 0) h = 800;
}
static void ClampToDesktop(int& x, int& y, int w, int h) {
    int dw = 0, dh = 0;
    GetDesktopSize(dw, dh);
    int maxX = std::max(0, dw - w), maxY = std::max(0, dh - h);
    x = std::max(0, std::min(x, maxX));
    y = std::max(0, std::min(y, maxY));
}
static void EnsurePositions() {
    int dw = 0, dh = 0;
    GetDesktopSize(dw, dh);
    if (g_panelX < 0 || g_panelY < 0) {
        g_panelX = std::max(0, (dw - kWinW) / 2);
        g_panelY = std::max(0, (dh - kWinH) / 2);
    }
    if (g_pillX < 0 || g_pillY < 0) { g_pillX = 12; g_pillY = 12; }
    ClampToDesktop(g_panelX, g_panelY, kWinW, kWinH);
    ClampToDesktop(g_pillX, g_pillY, kPillW, kPillH);
}
static HFONT g_fontTitle = nullptr, g_fontSub = nullptr, g_fontSec = nullptr, g_fontItem = nullptr, g_fontSmall = nullptr, g_fontBoldItem = nullptr;
static LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION && lParam) {
        const KBDLLHOOKSTRUCT* k = (const KBDLLHOOKSTRUCT*)lParam;
        if (k->vkCode == VK_INSERT) {
            if (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN) {
                if (!g_insertDown) {
                    g_insertDown = true;
                    g_insertHandled = true;
                    if (g_hwnd) PostMessageW(g_hwnd, WM_APP_TOGGLE, 0, 0);
                }
            } else if (wParam == WM_KEYUP || wParam == WM_SYSKEYUP) {
                g_insertDown = false;
            }
            return 1; // swallow Insert so the game does not also react to it
        }
    }
    return CallNextHookEx(g_kbHook, nCode, wParam, lParam);
}

static RECT g_closeRect{796, 16, 824, 44}; // top-right close/hide
static RECT g_exitRect{758, 592, 820, 622};
static RECT g_creditsInputRect{};
static std::vector<RECT> g_rowRects(MOD_COUNT);
static std::vector<bool> g_rowHasRect(MOD_COUNT, false);

static void AddRowRect(ModId id, int x, int y, int w) {
    g_rowRects[id] = RECT{x, y, x + w, y + 32};
    g_rowHasRect[id] = true;
}
static void BuildLayout() {
    const int leftX = 24, rightX = 436, colW = 380;
    int y = 118;
    AddRowRect(MOD_CREDITS, leftX, y, colW);
    g_creditsInputRect = RECT{leftX + 136, y + 4, leftX + 136 + 126, y + 30};
    y += 38;
    for (ModId id : {MOD_FREE_BUY, MOD_MONEY_MOD, MOD_UNLIMITED_MASTERY, MOD_FREE_BOOSTERS}) {
        AddRowRect(id, leftX, y, colW); y += 34;
    }
    y = 360; // below Garage section header
    for (ModId id : {MOD_TRY_ALL, MOD_MAX_ALL, MOD_PRO_ALL}) {
        AddRowRect(id, leftX, y, colW); y += 34;
    }
    y = 118;
    for (ModId id : {MOD_UNLOCK_RND, MOD_UNLOCK_SEASONS, MOD_UNLOCK_MOTO}) {
        AddRowRect(id, rightX, y, colW); y += 34;
    }
    y = 256;
    for (ModId id : {MOD_UNLIMITED_NITRO, MOD_UNLIMITED_DRIFT, MOD_UNLIMITED_SPEED, MOD_NO_CRASH,
                     MOD_SAFE_CRASH, MOD_NO_TRAFFIC, MOD_GHOST, MOD_CAREER_FINISH}) {
        AddRowRect(id, rightX, y, colW); y += 34;
    }
}

static std::wstring g_statusText = L"Waiting for Asphalt8.exe...";
static std::wstring g_lastAction = L"Toggle options; progress is saved by the game when it writes its profile.";
static COLORREF g_lastActionColor = RGB(180,190,205);
static int g_hoverMod = -1;
static bool g_editingCredits = false;
static std::wstring g_editBuf;

static std::wstring FormatCredits(uint32_t v) {
    wchar_t buf[32]; swprintf(buf, 32, L"%u", v); return buf;
}
static RECT ToggleRect(int modId) {
    if (modId < 0 || modId >= MOD_COUNT || !g_rowHasRect[modId]) return RECT{0,0,0,0};
    RECT r = g_rowRects[modId];
    return RECT{r.right - 54, r.top + 5, r.right - 10, r.top + 27};
}
static bool InRect(const RECT& r, int x, int y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

static void FillRoundRect(HDC hdc, RECT r, int radius, COLORREF fill, COLORREF border) {
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ ob = SelectObject(hdc, br), op = SelectObject(hdc, pen);
    RoundRect(hdc, r.left, r.top, r.right, r.bottom, radius, radius);
    SelectObject(hdc, ob); SelectObject(hdc, op);
    DeleteObject(br); DeleteObject(pen);
}
static void DrawTextColor(HDC hdc, const std::wstring& s, int x, int y, int w, int h, COLORREF col, HFONT font, UINT fmt = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX) {
    HGDIOBJ old = SelectObject(hdc, font);
    SetTextColor(hdc, col); SetBkMode(hdc, TRANSPARENT);
    RECT r{x, y, x + w, y + h};
    DrawTextW(hdc, s.c_str(), (int)s.size(), &r, fmt);
    SelectObject(hdc, old);
}

static void PaintUI(HWND hwnd) {
    PAINTSTRUCT ps; HDC hdc = BeginPaint(hwnd, &ps);

    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, kWinW, kWinH);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);

    // background
    RECT full{0, 0, kWinW, kWinH};
    HBRUSH bg = CreateSolidBrush(RGB(18, 20, 27));
    FillRect(mem, &full, bg); DeleteObject(bg);
    HPEN border = CreatePen(PS_SOLID, 2, RGB(64, 70, 88));
    HGDIOBJ oldPen = SelectObject(mem, border);
    HGDIOBJ oldBrush = SelectObject(mem, GetStockObject(NULL_BRUSH));
    RoundRect(mem, 1, 1, kWinW - 1, kWinH - 1, 18, 18);
    SelectObject(mem, oldPen); SelectObject(mem, oldBrush); DeleteObject(border);

    // header
    DrawTextColor(mem, L"ASPHALT 8 MOD MENU", 24, 14, 520, 32, RGB(255, 72, 128), g_fontTitle);
    DrawTextColor(mem, kBuild, 26, 48, 700, 22, RGB(160, 170, 190), g_fontSub);
    COLORREF stColor = g_attached ? RGB(94, 235, 145) : RGB(255, 185, 90);
    DrawTextColor(mem, g_statusText, 26, 70, 720, 20, stColor, g_fontSub);
    // close / hide button
    FillRoundRect(mem, g_closeRect, 8, RGB(34, 38, 50), RGB(74, 80, 100));
    DrawTextColor(mem, L"X", g_closeRect.left, g_closeRect.top - 1, g_closeRect.right - g_closeRect.left, g_closeRect.bottom - g_closeRect.top,
                  RGB(210, 215, 225), g_fontBoldItem, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    // separator
    HPEN sep = CreatePen(PS_SOLID, 1, RGB(48, 54, 70));
    SelectObject(mem, sep); MoveToEx(mem, 22, 94, nullptr); LineTo(mem, kWinW - 22, 94); SelectObject(mem, oldPen); DeleteObject(sep);

    // columns backgrounds? subtle panel
    FillRoundRect(mem, RECT{16, 104, 412, 552}, 12, RGB(23, 26, 35), RGB(38, 43, 58));
    FillRoundRect(mem, RECT{428, 104, 824, 552}, 12, RGB(23, 26, 35), RGB(38, 43, 58));

    // Section headers
    DrawTextColor(mem, L"CURRENCY & PRO KIT CARDS", 34, 96, 350, 20, RGB(255, 120, 165), g_fontSec);
    DrawTextColor(mem, L"GARAGE & UPGRADES", 34, 338, 350, 20, RGB(255, 120, 165), g_fontSec);
    DrawTextColor(mem, L"PROGRESSION", 446, 96, 350, 20, RGB(255, 120, 165), g_fontSec);
    DrawTextColor(mem, L"RACE & DRIVING", 446, 234, 350, 20, RGB(255, 120, 165), g_fontSec);

    // Rows
    for (int i = 0; i < MOD_COUNT; ++i) {
        if (!g_rowHasRect[i]) continue;
        const ModText& mt = kModText[i];
        RECT r = g_rowRects[i];
        bool active = g_modEnabled[i];
        bool hover = (g_hoverMod == i);
        if (hover) FillRoundRect(mem, RECT{r.left + 2, r.top + 1, r.right - 2, r.bottom - 1}, 7, RGB(33, 37, 50), RGB(33, 37, 50));
        COLORREF labelCol = active ? RGB(115, 245, 160) : RGB(225, 229, 238);
        int labelX = r.left + 10;
        int labelW = (int)(r.right - r.left) - 80;
        if (i == MOD_CREDITS) {
            DrawTextColor(mem, mt.label, labelX, r.top, 122, 32, labelCol, g_fontItem);
            // input box
            bool focused = g_editingCredits;
            FillRoundRect(mem, g_creditsInputRect, 6, RGB(30, 34, 45), focused ? RGB(255, 90, 150) : RGB(62, 68, 86));
            std::wstring shown = focused ? (g_editBuf.empty() ? L"|" : g_editBuf) : FormatCredits(g_creditsValue);
            DrawTextColor(mem, shown, g_creditsInputRect.left + 8, g_creditsInputRect.top, 110, g_creditsInputRect.bottom - g_creditsInputRect.top,
                          focused ? RGB(255, 255, 255) : RGB(235, 238, 246), g_fontItem);
        } else {
            DrawTextColor(mem, mt.label, labelX, r.top, labelW, 32, labelCol, g_fontItem);
        }
        // toggle pill
        RECT tr = ToggleRect(i);
        COLORREF pillBg = active ? RGB(46, 196, 113) : RGB(52, 58, 74);
        FillRoundRect(mem, tr, 22, pillBg, pillBg);
        int knob = 18;
        int kx = active ? (tr.right - knob - 2) : (tr.left + 2);
        HBRUSH kb = CreateSolidBrush(RGB(245, 247, 250));
        HGDIOBJ op2 = SelectObject(mem, GetStockObject(NULL_PEN));
        HGDIOBJ ob2 = SelectObject(mem, kb);
        Ellipse(mem, kx, tr.top + 2, kx + knob, tr.top + 2 + knob);
        SelectObject(mem, ob2); SelectObject(mem, op2); DeleteObject(kb);
    }

    // Pro Kit info box (left panel, below the garage rows)
    FillRoundRect(mem, RECT{24, 468, 404, 544}, 8, RGB(28, 31, 42), RGB(44, 50, 67));
    DrawTextColor(mem, L"PRO KIT CARDS", 36, 473, 350, 16, RGB(255, 130, 170), g_fontSec);
    DrawTextColor(mem,
        L"Pro Kit cards are server-secured. Enable Unlimited Mastery Rewards and replay Mastery races to collect boxes, cards and tokens. Pro All Cars previews level 5 only.",
        36, 490, 356, 48, RGB(170, 180, 198), g_fontSmall, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);

    // footer separator
    HPEN sep2 = CreatePen(PS_SOLID, 1, RGB(48, 54, 70));
    SelectObject(mem, sep2); MoveToEx(mem, 22, 574, nullptr); LineTo(mem, kWinW - 22, 574); SelectObject(mem, oldPen); DeleteObject(sep2);

    int hover = g_hoverMod;
    if (hover >= 0 && hover < MOD_COUNT) {
        DrawTextColor(mem, kModText[hover].tip, 26, 582, 712, 46, RGB(205, 212, 226), g_fontSmall, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
    } else {
        DrawTextColor(mem, g_lastAction, 26, 584, 712, 22, g_lastActionColor, g_fontSmall);
        DrawTextColor(mem, L"Insert / MOD pill: menu  •  F5: reset patches  •  Hover an option for details", 26, 606, 712, 18, RGB(130, 140, 160), g_fontSmall);
    }
    // exit button
    FillRoundRect(mem, g_exitRect, 7, RGB(45, 50, 66), RGB(90, 98, 122));
    DrawTextColor(mem, L"Exit", g_exitRect.left, g_exitRect.top, g_exitRect.right - g_exitRect.left, g_exitRect.bottom - g_exitRect.top,
                  RGB(225, 229, 238), g_fontBoldItem, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    BitBlt(hdc, 0, 0, kWinW, kWinH, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp); DeleteObject(bmp); DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

/* Compact always-visible pill shown when the panel is collapsed: tap to
 * expand, drag to move. The dot is green when the build signature matched. */
static void PaintPill(HWND hwnd) {
    PAINTSTRUCT ps; HDC hdc = BeginPaint(hwnd, &ps);
    RECT full{0, 0, kPillW, kPillH};
    HBRUSH bg = CreateSolidBrush(RGB(18, 20, 27));
    FillRect(hdc, &full, bg);
    DeleteObject(bg);
    HPEN pen = CreatePen(PS_SOLID, 2, RGB(255, 72, 128));
    HGDIOBJ oldPen = SelectObject(hdc, pen);
    HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    RoundRect(hdc, 2, 2, kPillW - 2, kPillH - 2, 14, 14);
    SelectObject(hdc, oldPen); SelectObject(hdc, oldBrush); DeleteObject(pen);
    DrawTextColor(hdc, L"MOD", 4, 0, kPillW - 20, kPillH, RGB(255, 90, 145), g_fontBoldItem,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    HBRUSH dot = CreateSolidBrush(g_attached ? RGB(115, 245, 160) : RGB(255, 185, 90));
    HGDIOBJ ob = SelectObject(hdc, dot);
    HGDIOBJ op = SelectObject(hdc, GetStockObject(NULL_PEN));
    Ellipse(hdc, kPillW - 20, 10, kPillW - 10, 20);
    SelectObject(hdc, ob); SelectObject(hdc, op); DeleteObject(dot);
    EndPaint(hwnd, &ps);
}

static void CommitCreditsEdit() {
    if (!g_editingCredits) return;
    g_editingCredits = false;
    bool changed = false;
    if (!g_editBuf.empty()) {
        uint64_t v = 0;
        for (wchar_t c : g_editBuf) if (c >= L'0' && c <= L'9') v = v * 10 + (c - L'0');
        if (v > 999999999ULL) v = 999999999ULL;
        if ((uint32_t)v != g_creditsValue) { g_creditsValue = (uint32_t)v; changed = true; }
    }
    g_editBuf.clear();
    if (changed) {
        LogLine("Credits value set to %u", g_creditsValue);
        SaveConfig();
        if (g_attached && inj_credits.active) {
            bool ok = CreditsApply(g_creditsValue);
            g_lastAction = ok ? L"Credits value updated live." : L"Credits value saved, but live update failed - see log.";
            g_lastActionColor = ok ? RGB(115, 245, 160) : RGB(255, 110, 110);
        } else {
            g_lastAction = L"Credits value saved. Enable the Set Credits toggle to apply it.";
            g_lastActionColor = RGB(170, 180, 200);
        }
    }
}

static void ToggleModFromUI(ModId id) {
    if (!g_attached) { g_lastAction = L"Not attached yet - start Asphalt 8 first."; g_lastActionColor = RGB(255, 180, 90); return; }
    if (id == MOD_CREDITS) {
        if (g_modEnabled[MOD_CREDITS]) {
            CreditsDisable();
            g_lastAction = L"Credits patch disabled.";
            g_lastActionColor = RGB(170, 180, 200);
        } else {
            bool ok = CreditsApply(g_creditsValue);
            g_lastAction = ok ? L"Credits patch enabled. Open the garage / finish a race to apply, then toggle off to keep it clean."
                              : L"Could not apply credits patch - see log.";
            g_lastActionColor = ok ? RGB(115, 245, 160) : RGB(255, 110, 110);
        }
    } else {
        bool want = !g_modEnabled[id];
        bool ok = SetModEnabled(id, want);
        if (ok) {
            if (id == MOD_UNLIMITED_MASTERY && want) {
                g_lastAction = L"Unlimited Mastery Rewards enabled - repeat mastery races to collect Pro Kit boxes, engine cards and tokens.";
                g_lastActionColor = RGB(115, 245, 160);
            } else {
                g_lastAction = want ? (std::wstring(L"Enabled: ") + kModText[id].label) : (std::wstring(L"Disabled: ") + kModText[id].label);
                g_lastActionColor = want ? RGB(115, 245, 160) : RGB(170, 180, 200);
            }
        } else {
            g_lastAction = std::wstring(L"Failed: ") + kModText[id].label + L" (see log)";
            g_lastActionColor = RGB(255, 110, 110);
        }
    }
    LogLine("UI toggle %d -> %s", (int)id, g_modEnabled[id] ? "ON" : "OFF");
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------- Win32 UI
static bool AllPatchesRestored();

static void UpdateStatus() {
    wchar_t buf[128];
#ifdef A8MOD_INPROC
    if (g_attached) {
        swprintf(buf, 128, L"● Attached in-process  (PID %lu)", g_pid);
        g_statusText = buf;
    } else {
        g_statusText = L"● Asphalt8.exe build not recognised - patches disabled";
    }
#else
    if (g_attached) {
        swprintf(buf, 128, L"● Attached to Asphalt8.exe  (PID %lu)", g_pid);
        g_statusText = buf;
    } else {
        g_statusText = L"● Waiting for Asphalt8.exe...";
    }
#endif
}

/* F5 in-process: restore every patch, verify the original bytes, clear the
 * toggles. The game keeps running and can be patched again. */
static void ResetAllPatches() {
    if (g_attached) DisableAllMods();
    bool ok = g_attached && AllPatchesRestored();
    UpdateStatus();
    g_lastAction = ok ? L"Patches reset. All original bytes verified."
                      : L"Patches reset, but restore check FAILED - see log.";
    g_lastActionColor = ok ? RGB(115, 245, 160) : RGB(255, 110, 110);
    LogLine("F5 reset: restored=%s", ok ? "ok" : "FAIL");
    if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
}

/* Return focus to the CoreWindow so the game receives keyboard/pointer input
 * while the menu is collapsed to its pill. */
static void FocusGameWindow() {
    HWND game = FindWindowW(L"WineCoreWindow", nullptr);
    if (!game || !IsWindow(game)) return;
    DWORD gtid = GetWindowThreadProcessId(game, nullptr);
    DWORD mytid = GetCurrentThreadId();
    bool attached = (gtid && gtid != mytid) ? (AttachThreadInput(gtid, mytid, TRUE) != FALSE) : false;
    SetForegroundWindow(game);
    SetFocus(game);
    if (attached) AttachThreadInput(gtid, mytid, FALSE);
}

static void RaiseMenuWindow() {
    if (!g_hwnd) return;
    SetWindowPos(g_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    HWND fg = GetForegroundWindow();
    DWORD fgTid = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    DWORD myTid = GetCurrentThreadId();
    bool attached = false;
    if (fgTid && fgTid != myTid) attached = AttachThreadInput(fgTid, myTid, TRUE) != FALSE;
    BringWindowToTop(g_hwnd);
    SetForegroundWindow(g_hwnd);
    SetFocus(g_hwnd);
    if (attached) AttachThreadInput(fgTid, myTid, FALSE);
}

static void ExpandPanel() {
    if (!g_hwnd) return;
    if (g_editingCredits) CommitCreditsEdit();
    if (g_expanded && IsWindowVisible(g_hwnd)) { RaiseMenuWindow(); return; }
    g_expanded = true;
    int dw = 0, dh = 0;
    GetDesktopSize(dw, dh);
    if (g_panelX < 0 || g_panelY < 0) {
        g_panelX = std::max(0, (dw - kWinW) / 2);
        g_panelY = std::max(0, (dh - kWinH) / 2);
    }
    ClampToDesktop(g_panelX, g_panelY, kWinW, kWinH);
    SetWindowPos(g_hwnd, HWND_TOPMOST, g_panelX, g_panelY, kWinW, kWinH, SWP_SHOWWINDOW);
    InvalidateRect(g_hwnd, nullptr, FALSE);
    UpdateWindow(g_hwnd);
    RaiseMenuWindow();
    LogLine("Window shown (panel)");
}

static void CollapseToPill(bool focusGame) {
    if (!g_hwnd) return;
    if (g_editingCredits) CommitCreditsEdit();
    if (g_dragging) { g_dragging = false; ReleaseCapture(); }
    g_pillPressed = false;
    g_pillDragging = false;
    if (!g_expanded && IsWindowVisible(g_hwnd)) {
        if (focusGame) FocusGameWindow();
        return;
    }
    g_expanded = false;
    g_hoverMod = -1;
    SaveConfig();
    ClampToDesktop(g_pillX, g_pillY, kPillW, kPillH);
    SetWindowPos(g_hwnd, HWND_TOPMOST, g_pillX, g_pillY, kPillW, kPillH, SWP_SHOWWINDOW | SWP_NOACTIVATE);
    InvalidateRect(g_hwnd, nullptr, FALSE);
    UpdateWindow(g_hwnd);
    if (focusGame) FocusGameWindow();
    LogLine("Window collapsed to pill");
}

static void HandleHotkeyToggle() {
    uint64_t now = GetTickCount64();
    if (now - g_lastHotkeyTick < 200) return;
    g_lastHotkeyTick = now;
    LogLine("Hotkey toggle -> %s", g_expanded ? "pill" : "panel");
    if (g_expanded) CollapseToPill(true); else ExpandPanel();
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            g_hwnd = hwnd;
            BuildLayout();
            { BOOL hr = RegisterHotKey(hwnd, 1, MOD_NOREPEAT, VK_INSERT); LogLine("RegisterHotKey insert: %d err=%lu", (int)hr, GetLastError()); }
            g_kbHook = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyboardProc, GetModuleHandleW(nullptr), 0);
            LogLine("Keyboard hook install: %s err=%lu", g_kbHook ? "ok" : "FAIL", GetLastError());
            SetTimer(hwnd, 1, 400, nullptr);
            return 0;
        }
        case WM_PAINT:
            if (g_expanded) PaintUI(hwnd); else PaintPill(hwnd);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_MOUSEACTIVATE:
            /* Deliver the click without the default activation path: in a
             * game-mode session that activation can fail, and Windows then
             * discards the button-down while still sending the button-up.
             * MA_NOACTIVATE keeps pill taps and panel clicks reliable while
             * expanded; the overlay raises itself when the panel opens. */
            return MA_NOACTIVATE;
        case WM_TIMER:
            if (wParam == 1) {
                bool changed = false;
#ifdef A8MOD_INPROC
                /* Poll Insert: the low-level hook / RegisterHotKey are best
                 * effort under Wine, this works whenever the game has focus. */
                bool ins = (GetAsyncKeyState(VK_INSERT) & 0x8000) != 0;
                if (ins && !g_pollInsertDown && !g_insertHandled) HandleHotkeyToggle();
                g_pollInsertDown = ins;
                if (!ins) g_insertHandled = false;
#else
                if (!g_attached) {
                    if (g_autoExit && g_startTick && GetTickCount64() - g_startTick > 180000) {
                        LogLine("Auto-exit: Asphalt8.exe not found after 180 seconds");
                        DestroyWindow(hwnd);
                        return 0;
                    }
                    if (AttachGame()) {
                        g_lastAction = L"Attached. Toggle options; progress is saved by the game when it writes its profile.";
                        g_lastActionColor = RGB(115, 245, 160);
                        changed = true;
                    }
                } else {
                    DWORD pid = FindGamePid();
                    if (!pid || pid != g_pid) {
                        LogLine("Game process exited");
                        DetachGame();
                        g_lastAction = L"Game exited. Waiting for Asphalt8.exe...";
                        g_lastActionColor = RGB(170, 180, 200);
                        changed = true;
                        if (g_autoExit) { DestroyWindow(hwnd); return 0; }
                    }
                }
#endif
                std::wstring oldStatus = g_statusText;
                UpdateStatus();
                if (g_statusText != oldStatus) changed = true;
                if (changed) InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_DISPLAYCHANGE: {
            int nx = g_expanded ? g_panelX : g_pillX;
            int ny = g_expanded ? g_panelY : g_pillY;
            ClampToDesktop(nx, ny, g_expanded ? kWinW : kPillW, g_expanded ? kWinH : kPillH);
            if (g_expanded) { g_panelX = nx; g_panelY = ny; } else { g_pillX = nx; g_pillY = ny; }
            if (g_hwnd) {
                SetWindowPos(g_hwnd, HWND_TOPMOST, nx, ny, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
                InvalidateRect(g_hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_APP_SHUTDOWN:
            DestroyWindow(hwnd);
            return 0;
        case WM_HOTKEY:
            if (wParam == 1) { g_insertHandled = true; HandleHotkeyToggle(); }
            return 0;
        case WM_APP_TOGGLE:
            g_insertHandled = true;
            HandleHotkeyToggle();
            return 0;
        case WM_MOUSEMOVE: {
            if (!g_expanded) {
                if (g_pillPressed) {
                    POINT pt{}; GetCursorPos(&pt);
                    int dx = pt.x - g_dragCursorStart.x, dy = pt.y - g_dragCursorStart.y;
                    if (!g_pillDragging && (abs(dx) > 6 || abs(dy) > 6)) g_pillDragging = true;
                    if (g_pillDragging) {
                        int nx = pt.x - g_dragGrab.x, ny = pt.y - g_dragGrab.y;
                        ClampToDesktop(nx, ny, kPillW, kPillH);
                        if (nx != g_pillX || ny != g_pillY) {
                            g_pillX = nx; g_pillY = ny;
                            SetWindowPos(hwnd, HWND_TOPMOST, nx, ny, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
                        }
                    }
                }
                return 0;
            }
            if (g_dragging) {
                POINT pt{}; GetCursorPos(&pt);
                int nx = pt.x - g_dragGrab.x, ny = pt.y - g_dragGrab.y;
                ClampToDesktop(nx, ny, kWinW, kWinH);
                if (nx != g_panelX || ny != g_panelY) {
                    g_panelX = nx; g_panelY = ny;
                    SetWindowPos(hwnd, HWND_TOPMOST, nx, ny, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
                }
                return 0;
            }
            int x = (short)LOWORD(lParam), y = (short)HIWORD(lParam);
            int hover = -1;
            for (int i = 0; i < MOD_COUNT; ++i) {
                if (g_rowHasRect[i] && InRect(g_rowRects[i], x, y)) { hover = i; break; }
            }
            if (hover != g_hoverMod) { g_hoverMod = hover; InvalidateRect(hwnd, nullptr, FALSE); }
            if (InRect(g_creditsInputRect, x, y) || hover >= 0 || InRect(g_closeRect, x, y) || InRect(g_exitRect, x, y))
                SetCursor(LoadCursor(nullptr, IDC_HAND));
            else
                SetCursor(LoadCursor(nullptr, IDC_ARROW));
            return 0;
        }
        case WM_LBUTTONDOWN: {
            if (!g_expanded) {
                /* Tap expands the pill; dragging beyond a small slop moves it. */
                g_pillPressed = true;
                g_pillDragging = false;
                GetCursorPos(&g_dragCursorStart);
                RECT wr{}; GetWindowRect(hwnd, &wr);
                g_dragGrab.x = g_dragCursorStart.x - wr.left;
                g_dragGrab.y = g_dragCursorStart.y - wr.top;
                SetCapture(hwnd);
                return 0;
            }
            int x = (short)LOWORD(lParam), y = (short)HIWORD(lParam);
            bool hitCreditsInput = InRect(g_creditsInputRect, x, y);
            if (g_editingCredits && !hitCreditsInput) {
                CommitCreditsEdit();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            if (x >= 0 && x < kWinW && y >= 0 && y < 94 && !InRect(g_closeRect, x, y)) {
                g_dragging = true;
                GetCursorPos(&g_dragCursorStart);
                RECT wr{}; GetWindowRect(hwnd, &wr);
                g_dragGrab.x = g_dragCursorStart.x - wr.left;
                g_dragGrab.y = g_dragCursorStart.y - wr.top;
                SetCapture(hwnd);
                return 0;
            }
            if (InRect(g_closeRect, x, y)) {
                CollapseToPill(true);
                return 0;
            }
            if (InRect(g_exitRect, x, y)) { DestroyWindow(hwnd); return 0; }
            if (hitCreditsInput) {
                g_editingCredits = true;
                g_editBuf.clear();
                SetFocus(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            for (int i = 0; i < MOD_COUNT; ++i) {
                if (g_rowHasRect[i] && InRect(g_rowRects[i], x, y)) {
                    ToggleModFromUI((ModId)i);
                    return 0;
                }
            }
            return 0;
        }
        case WM_LBUTTONUP:
            if (!g_expanded) {
                bool wasPressed = g_pillPressed, wasDragging = g_pillDragging;
                g_pillPressed = false;
                g_pillDragging = false;
                if (wasPressed) {
                    ReleaseCapture();
                    if (wasDragging) SaveConfig();
                    else ExpandPanel();
                }
                return 0;
            }
            if (g_dragging) {
                g_dragging = false;
                ReleaseCapture();
                SaveConfig();
            }
            return 0;
        case WM_CAPTURECHANGED:
            g_dragging = false;
            g_pillPressed = false;
            g_pillDragging = false;
            return 0;
        case WM_CHAR:
            if (g_editingCredits) {
                wchar_t ch = (wchar_t)wParam;
                if (ch >= L'0' && ch <= L'9' && g_editBuf.size() < 9) g_editBuf.push_back(ch);
                else if (ch == 8 && !g_editBuf.empty()) g_editBuf.pop_back();
                else if (ch == 13) { CommitCreditsEdit(); }
                else if (ch == 27) { g_editingCredits = false; g_editBuf.clear(); }
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            break;
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                if (g_editingCredits) { g_editingCredits = false; g_editBuf.clear(); InvalidateRect(hwnd, nullptr, FALSE); }
                else if (g_expanded) CollapseToPill(true);
                return 0;
            }
            if (wParam == VK_F5) {
#ifdef A8MOD_INPROC
                ResetAllPatches();
#else
                if (g_attached) { DisableAllMods(); DetachGame(); }
                UpdateStatus();
                g_lastAction = L"Patches reset. Reattaching to Asphalt 8...";
                g_lastActionColor = RGB(170, 180, 200);
                InvalidateRect(hwnd, nullptr, FALSE);
#endif
                return 0;
            }
            if (wParam == VK_INSERT) { g_insertHandled = true; HandleHotkeyToggle(); return 0; }
            break;
        case WM_DESTROY:
            KillTimer(hwnd, 1);
            if (g_kbHook) { UnhookWindowsHookEx(g_kbHook); g_kbHook = nullptr; }
            UnregisterHotKey(hwnd, 1);
            if (g_attached) {
                DisableAllMods();
                bool restored = AllPatchesRestored();
                LogLine("Exit: patches restored=%s", restored ? "ok" : "FAIL");
            }
            DetachGame();
            SaveConfig();
            for (HFONT* f : {&g_fontTitle, &g_fontBoldItem, &g_fontSub, &g_fontSec, &g_fontItem, &g_fontSmall}) {
                if (*f) { DeleteObject(*f); *f = nullptr; }
            }
            g_hwnd = nullptr;
            if (g_log) { LogLine("Trainer exiting"); fclose(g_log); g_log = nullptr; }
            PostQuitMessage(0);
            return 0;
        default: break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ---------------------------------------------------------------- selftest
static bool AllPatchesRestored() {
    for (auto& inj : {&inj_credits, &inj_price, &inj_mastery, &inj_boosters, &inj_max, &inj_pro, &inj_rnd,
                      &inj_seasons, &inj_events, &inj_moto, &inj_moto2, &inj_nitro, &inj_drift, &inj_speed,
                      &inj_nocrash, &inj_notraffic, &inj_career}) {
        if (!VerifyOrig(*inj)) { LogLine("RESTORE CHECK failed: inject 0x%X", inj->rva); return false; }
    }
    for (auto& dp : {&dp_mastery_reward, &dp_tryall, &dp_safecrash, &dp_ghost}) {
        if (!VerifyOrig(*dp)) { LogLine("RESTORE CHECK failed: direct 0x%X", dp->rva); return false; }
    }
    for (auto& d : g_careerDirect) {
        if (!VerifyOrig(d)) { LogLine("RESTORE CHECK failed: direct 0x%X", d.rva); return false; }
    }
    return true;
}

static bool SelftestAttach(int tries) {
#ifdef A8MOD_INPROC
    (void)tries;
    return AttachGame();
#else
    for (int i = 0; i < tries; ++i) {
        if (AttachGame()) return true;
        Sleep(500);
    }
    return false;
#endif
}
static int RunSelfTest() {
#ifdef A8MOD_INPROC
    LogLine("SELFTEST: in-process attach");
#else
    LogLine("SELFTEST: waiting for Asphalt8.exe");
#endif
    if (!SelftestAttach(60)) { LogLine("SELFTEST: FAIL could not attach"); return 2; }
    int failed = 0;
    for (int i = 0; i < MOD_COUNT; ++i) {
        ModId id = (ModId)i;
        bool ok = false;
        if (id == MOD_CREDITS) ok = CreditsApply(1234567);
        else ok = SetModEnabled(id, true);
        bool stateOn = g_modEnabled[id];
        bool okOff = false;
        if (id == MOD_CREDITS) { CreditsDisable(); okOff = !inj_credits.active; }
        else { okOff = SetModEnabled(id, false) && !g_modEnabled[id]; }
        bool restored = false;
        if (id == MOD_CREDITS) restored = VerifyOrig(inj_credits);
        else if (id == MOD_FREE_BUY || id == MOD_MONEY_MOD) restored = VerifyOrig(inj_price);
        else if (id == MOD_UNLIMITED_MASTERY) restored = VerifyOrig(inj_mastery) && VerifyOrig(dp_mastery_reward);
        else if (id == MOD_FREE_BOOSTERS) restored = VerifyOrig(inj_boosters);
        else if (id == MOD_TRY_ALL) restored = VerifyOrig(dp_tryall);
        else if (id == MOD_MAX_ALL) restored = VerifyOrig(inj_max);
        else if (id == MOD_PRO_ALL) restored = VerifyOrig(inj_pro);
        else if (id == MOD_UNLOCK_RND) restored = VerifyOrig(inj_rnd);
        else if (id == MOD_UNLOCK_SEASONS) restored = VerifyOrig(inj_seasons) && VerifyOrig(inj_events);
        else if (id == MOD_UNLOCK_MOTO) restored = VerifyOrig(inj_moto) && VerifyOrig(inj_moto2);
        else if (id == MOD_UNLIMITED_NITRO) restored = VerifyOrig(inj_nitro);
        else if (id == MOD_UNLIMITED_DRIFT) restored = VerifyOrig(inj_drift);
        else if (id == MOD_UNLIMITED_SPEED) restored = VerifyOrig(inj_speed);
        else if (id == MOD_NO_CRASH) restored = VerifyOrig(inj_nocrash);
        else if (id == MOD_SAFE_CRASH) restored = VerifyOrig(dp_safecrash);
        else if (id == MOD_NO_TRAFFIC) restored = VerifyOrig(inj_notraffic);
        else if (id == MOD_GHOST) restored = VerifyOrig(dp_ghost);
        else if (id == MOD_CAREER_FINISH) {
            restored = VerifyOrig(inj_career);
            for (auto& d : g_careerDirect) restored = restored && VerifyOrig(d);
        }
        LogLine("SELFTEST mod %2d %-32ls enable=%s state=%s disable=%s restored=%s",
                i, kModText[i].label, ok ? "ok" : "FAIL", stateOn ? "on" : "OFF", okOff ? "ok" : "FAIL", restored ? "ok" : "FAIL");
        if (!ok || !stateOn || !okOff || !restored) failed++;
    }

    // Combo test: enable every compatible option at once (Free Buy and Money Mod are mutually exclusive),
    // make sure the game survives with all caves installed, then remove everything and verify original bytes.
    LogLine("SELFTEST combo: enabling all compatible mods at once");
    bool comboOk = CreditsApply(1234567);
    int comboFailures = 0;
    for (int i = 0; i < MOD_COUNT; ++i) {
        if (i == MOD_CREDITS || i == MOD_MONEY_MOD || g_modEnabled[i]) continue;
        if (!SetModEnabled((ModId)i, true)) { comboFailures++; LogLine("SELFTEST combo: failed to enable mod %d", i); }
    }
    Sleep(2500);
#ifdef A8MOD_INPROC
    /* In-process: the game stays alive as long as this process runs. */
    bool alive = g_attached && GetModuleHandleW(nullptr) != nullptr;
#else
    DWORD alivePid = FindGamePid();
    bool alive = alivePid && alivePid == g_pid;
#endif
    LogLine("SELFTEST combo: credits=%s enable_failures=%d game_alive=%s",
            comboOk ? "ok" : "FAIL", comboFailures, alive ? "yes" : "NO");
    DisableAllMods();
    bool restoredAll = AllPatchesRestored();
    LogLine("SELFTEST combo: restored=%s", restoredAll ? "ok" : "FAIL");
    if (!comboOk || comboFailures || !alive || !restoredAll) failed++;
#ifndef A8MOD_INPROC
    DetachGame();
#endif
    LogLine("SELFTEST: %s (%d failures)", failed ? "FAIL" : "PASS", failed);
    if (g_log) fflush(g_log);
    return failed ? 1 : 0;
}

// ---------------------------------------------------------------- overlay window / entry
static bool CreateOverlayWindow(HINSTANCE hInst) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"A8ModMenuWnd";
    wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    RegisterClassExW(&wc);

    g_fontTitle = CreateFontW(-26, 0, 0, 0, FW_HEAVY, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    g_fontBoldItem = CreateFontW(-16, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    g_fontSub = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    g_fontSec = CreateFontW(-12, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    g_fontItem = CreateFontW(-15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    g_fontSmall = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    /* A panel-sized (840x640) top-level window, opaque, plus a compact 96x48
     * MOD pill when collapsed. Never a monitor-sized or color-keyed layered
     * window: the iPad compositor draws top-level non-desktop-covering GDI
     * windows over the game's Metal layer. */
    EnsurePositions();
    int w = g_expanded ? kWinW : kPillW;
    int h = g_expanded ? kWinH : kPillH;
    int x = g_expanded ? g_panelX : g_pillX;
    int y = g_expanded ? g_panelY : g_pillY;
    int dw = 0, dh = 0;
    GetDesktopSize(dw, dh);
    LogLine("Overlay desktop=%dx%d %s=(%d,%d) size=%dx%d",
            dw, dh, g_expanded ? "panel" : "pill", x, y, w, h);
    g_hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"A8ModMenuWnd", kTitle,
                             WS_POPUP, x, y, w, h, nullptr, nullptr, hInst, nullptr);
    if (!g_hwnd) {
        LogLine("CreateWindow failed %lu", GetLastError());
        return false;
    }
    if (g_expanded) {
        ShowWindow(g_hwnd, SW_SHOW);
        InvalidateRect(g_hwnd, nullptr, FALSE);
        UpdateWindow(g_hwnd);
        RaiseMenuWindow();
    } else {
        ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);
        InvalidateRect(g_hwnd, nullptr, FALSE);
        UpdateWindow(g_hwnd);
    }
    return true;
}

static void RunMessageLoop() {
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

#ifdef A8MOD_INPROC
static HINSTANCE g_hinst = nullptr;
static LONG g_started = 0;

static DWORD WINAPI OverlayThreadProc(LPVOID) {
    g_startTick = GetTickCount64();
    InitDataDir();
    const char* start = getenv("A8MOD_START");
    g_expanded = start && (_stricmp(start, "panel") == 0);
    const char* selftest = getenv("A8MOD_SELFTEST");
    g_selfTest = selftest && *selftest && strcmp(selftest, "0") != 0;
    std::wstring logPath = LogPath();
    g_log = _wfopen(logPath.c_str(), L"w");
    LogLine("Asphalt8ModMenu start (inproc=1 panel=%d selftest=%d)", g_expanded ? 1 : 0, g_selfTest ? 1 : 0);
    LoadConfig();
    EnsurePositions();
    if (AttachGame()) {
        g_lastAction = L"Attached. Toggle options; progress is saved by the game when it writes its profile.";
        g_lastActionColor = RGB(115, 245, 160);
    }
    UpdateStatus();
    if (g_selfTest) {
        int rc = RunSelfTest();
        LogLine("SELFTEST RESULT: %s", rc ? "FAIL" : "PASS");
        UpdateStatus();
    }
    if (!CreateOverlayWindow(g_hinst)) {
        if (g_log) { fclose(g_log); g_log = nullptr; }
        return 1;
    }
    RunMessageLoop();
    if (g_log) { fclose(g_log); g_log = nullptr; }
    return 0;
}

/* Called by the DXGI loader once, outside DllMain. Idempotent. */
extern "C" __declspec(dllexport) void WINAPI A8ModMenuStart(void) {
    if (InterlockedCompareExchange(&g_started, 1, 0) != 0) return;
    HANDLE thread = CreateThread(nullptr, 0, OverlayThreadProc, nullptr, 0, nullptr);
    if (thread) CloseHandle(thread);
    else g_started = 0;
}

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_hinst = hinst;
        DisableThreadLibraryCalls(hinst);
    } else if (reason == DLL_PROCESS_DETACH && reserved == nullptr) {
        /* Explicit unload only (the DXGI loader keeps the DLL loaded). The
         * window thread restores every patch before it exits. */
        if (g_hwnd) PostMessageW(g_hwnd, WM_APP_SHUTDOWN, 0, 0);
    }
    return TRUE;
}
#else
int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR, int) {
    int argc = 0; LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; i < argc; ++i) {
        if (wcscmp(argv[i], L"--auto") == 0) g_autoExit = true;
        else if (wcscmp(argv[i], L"--hidden") == 0) g_hiddenStart = true;
        else if (wcscmp(argv[i], L"--selftest") == 0) g_selfTest = true;
    }
    if (argv) LocalFree(argv);
    (void)g_autoExit;
    (void)g_hiddenStart;

    HANDLE instanceMutex = nullptr;
    if (!g_selfTest) {
        SetLastError(0);
        instanceMutex = CreateMutexW(nullptr, TRUE, L"Local\\Asphalt8ModMenu_SingleInstance");
        if (instanceMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
            CloseHandle(instanceMutex);
            return 0;
        }
    }

    InitDataDir();
    std::wstring logPath = LogPath();
    g_log = _wfopen(logPath.c_str(), L"w");
    g_startTick = GetTickCount64();
    LogLine("Asphalt8ModMenu start (auto=%d hidden=%d selftest=%d)", g_autoExit ? 1 : 0, g_hiddenStart ? 1 : 0, g_selfTest ? 1 : 0);
    LoadConfig();
    if (g_selfTest) {
        int rc = RunSelfTest();
        if (instanceMutex) CloseHandle(instanceMutex);
        return rc;
    }
    if (!CreateOverlayWindow(hInst)) {
        if (instanceMutex) CloseHandle(instanceMutex);
        if (g_log) { fclose(g_log); g_log = nullptr; }
        return 1;
    }
    RunMessageLoop();
    if (instanceMutex) CloseHandle(instanceMutex);
    return 0;
}
#endif
