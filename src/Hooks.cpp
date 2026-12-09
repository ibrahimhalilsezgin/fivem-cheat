#include "Hooks.h"
#include <Windows.h>
#include <vector>
#include <Psapi.h>
#include "LuaEngine.h"
#include "Core/Memory.hpp"
#include "Core/Crypto.hpp"
#include "Core/Stealth.hpp"
#include "Core/ModuleStomp.hpp"
#include "Core/StackSpoof.hpp"
#include "Core/ScreenGuard.hpp"
#include "Core/AntiAnalysis.hpp"
#include "Game/Offsets.hpp"
#include "Render/D3DRenderer.hpp"
#include <cstring>

extern LE g_le;

// MinHook stub definitions (replace with real MinHook in production)
#define MH_OK 0
#define MH_ALL_HOOKS nullptr
typedef int MH_STATUS;
MH_STATUS MH_Initialize() { return MH_OK; }
MH_STATUS MH_Uninitialize() { return MH_OK; }
MH_STATUS MH_CreateHook(void* target, void* detour, void** original) { *original = target; return MH_OK; }
MH_STATUS MH_EnableHook(void* target) { return MH_OK; }
MH_STATUS MH_DisableHook(void* target) { return MH_OK; }

// ============================================================
//  Pattern Scanner
// ============================================================

static std::vector<int> _PtoB(const char* p) {
    std::vector<int> b;
    char* s = const_cast<char*>(p);
    char* e = s + strlen(p);
    for (char* c = s; c < e; ++c) {
        if (*c == '?') {
            if (++c < e && *c == '?') ++c;
            b.push_back(-1);
        } else if (*c != ' ') {
            b.push_back(strtol(c, &c, 16));
        }
    }
    return b;
}

static void* _Scan(const char* mod, const char* sig) {
    HMODULE hm = GetModuleHandleA(mod);
    if (!hm) return nullptr;

    MODULEINFO mi;
    GetModuleInformation(GetCurrentProcess(), hm, &mi, sizeof(MODULEINFO));

    uint8_t* base = (uint8_t*)mi.lpBaseOfDll;
    size_t sz = mi.SizeOfImage;
    auto pat = _PtoB(sig);
    size_t psz = pat.size();
    auto d = pat.data();
    if (psz == 0 || sz <= psz) return nullptr;

    for (size_t i = 0; i < sz - psz; ++i) {
        bool ok = true;
        for (size_t j = 0; j < psz; ++j) {
            if (d[j] != -1 && d[j] != base[i + j]) {
                ok = false;
                break;
            }
        }
        if (ok) return (void*)&base[i];
    }
    return nullptr;
}

// ============================================================
//  Lua Hook - Trampoline stomped modülde
// ============================================================

struct lua_State;
typedef int(__cdecl* _lb_t)(lua_State*, const char*, size_t, const char*, const char*);
_lb_t _pOrig = nullptr;

static uintptr_t g_luaAddr = 0;
static uint8_t g_luaOrigBytes[14] = {};
static void* g_luaDetour = nullptr;

static void WriteLuaPatch() {
    if (!g_luaAddr || !g_luaDetour) return;
    DWORD old = 0;
    if (!VirtualProtect((void*)g_luaAddr, 14, PAGE_EXECUTE_READWRITE, &old)) return;
    uint8_t* p = (uint8_t*)g_luaAddr;
    p[0] = 0xFF; p[1] = 0x25;
    p[2] = 0; p[3] = 0; p[4] = 0; p[5] = 0;
    uintptr_t det = (uintptr_t)g_luaDetour;
    memcpy(p + 6, &det, sizeof(det));
    VirtualProtect((void*)g_luaAddr, 14, old, &old);
}

static void RestoreLuaOriginal() {
    if (!g_luaAddr) return;
    DWORD old = 0;
    if (!VirtualProtect((void*)g_luaAddr, 14, PAGE_EXECUTE_READWRITE, &old)) return;
    memcpy((void*)g_luaAddr, g_luaOrigBytes, sizeof(g_luaOrigBytes));
    VirtualProtect((void*)g_luaAddr, 14, old, &old);
}

int __cdecl _Detour(lua_State* L, const char* buf, size_t sz, const char* name, const char* mode) {
    RestoreLuaOriginal();
    g_le.Attach(L);
    int result = _pOrig ? _pOrig(L, buf, sz, name, mode) : 0;
    WriteLuaPatch();
    return result;
}

// Encrypted signature
static constexpr uint8_t _SIG_KEY = 0x5A;
static const char _ENC_PAT[] = {
    '4'^_SIG_KEY, '8'^_SIG_KEY, ' '^_SIG_KEY, '8'^_SIG_KEY, '9'^_SIG_KEY, ' '^_SIG_KEY,
    '5'^_SIG_KEY, 'C'^_SIG_KEY, ' '^_SIG_KEY, '2'^_SIG_KEY, '4'^_SIG_KEY, ' '^_SIG_KEY,
    '?'^_SIG_KEY, ' '^_SIG_KEY, '4'^_SIG_KEY, '8'^_SIG_KEY, ' '^_SIG_KEY, '8'^_SIG_KEY,
    '9'^_SIG_KEY, ' '^_SIG_KEY, '7'^_SIG_KEY, '4'^_SIG_KEY, ' '^_SIG_KEY, '2'^_SIG_KEY,
    '4'^_SIG_KEY, ' '^_SIG_KEY, '?'^_SIG_KEY, ' '^_SIG_KEY, '5'^_SIG_KEY, '7'^_SIG_KEY,
    ' '^_SIG_KEY, '4'^_SIG_KEY, '8'^_SIG_KEY, ' '^_SIG_KEY, '8'^_SIG_KEY, '3'^_SIG_KEY,
    ' '^_SIG_KEY, 'E'^_SIG_KEY, 'C'^_SIG_KEY, ' '^_SIG_KEY, '3'^_SIG_KEY, '0'^_SIG_KEY,
    ' '^_SIG_KEY, '4'^_SIG_KEY, 'C'^_SIG_KEY, ' '^_SIG_KEY, '8'^_SIG_KEY, 'B'^_SIG_KEY,
    ' '^_SIG_KEY, 'C'^_SIG_KEY, '2'^_SIG_KEY, ' '^_SIG_KEY, '4'^_SIG_KEY, '9'^_SIG_KEY,
    ' '^_SIG_KEY, '8'^_SIG_KEY, 'B'^_SIG_KEY, ' '^_SIG_KEY, 'D'^_SIG_KEY, '8'^_SIG_KEY,
    ' '^_SIG_KEY, '4'^_SIG_KEY, '8'^_SIG_KEY, ' '^_SIG_KEY, '8'^_SIG_KEY, 'B'^_SIG_KEY,
    ' '^_SIG_KEY, 'F'^_SIG_KEY, 'A'^_SIG_KEY, ' '^_SIG_KEY, '4'^_SIG_KEY, '8'^_SIG_KEY,
    ' '^_SIG_KEY, '8'^_SIG_KEY, 'B'^_SIG_KEY, ' '^_SIG_KEY, 'F'^_SIG_KEY, '1'^_SIG_KEY,
    0 ^ _SIG_KEY
};

static std::string _DecryptPat() {
    std::string r;
    r.reserve(sizeof(_ENC_PAT));
    for (size_t i = 0; i < sizeof(_ENC_PAT); i++) {
        char c = _ENC_PAT[i] ^ _SIG_KEY;
        if (c == 0) break;
        r += c;
    }
    return r;
}

// ============================================================
//  Ana Setup - Tüm anti-detection katmanları burada başlatılır
// ============================================================

void Hk::Setup() {
    // [KATMAN 1] Anti-debug kontrolü
    if (Stealth::IsBeingDebugged()) return;

    // [KATMAN 2] Module Stomping - kayıtsız bellek sorununu çözer
    Stomp::Initialize();

    // [KATMAN 3] Call Stack Spoofing hazırlığı
    StackSpoof::Initialize();

    // [KATMAN 4] MinHook başlat
    if (MH_Initialize() != MH_OK) return;

    // Hedef modül ismini runtime'da çöz
    XC("citizen-scripting-lua.dll", modName);

    bool isFM = false;
    for (int i = 0; i < 10; ++i) {
        if (GetModuleHandleA(modName)) {
            isFM = true;
            break;
        }
        Sleep(500);
    }

    if (isFM) {
        // 3889'da eski prolog pattern'i değişti; önce export'u dene
        void* addr = Stealth::Api<void*>(modName, "luaL_loadbufferx");
        if (!addr) {
            std::string pat = _DecryptPat();
            addr = _Scan(modName, pat.c_str());
            if (!pat.empty()) SecureZeroMemory(&pat[0], pat.size());
        }

        if (addr) {
            // [KATMAN 5] Gerçek Lua hook - state'i yakala, Lua executor'ı çalıştır
            g_luaAddr = (uintptr_t)addr;
            memcpy(g_luaOrigBytes, addr, sizeof(g_luaOrigBytes));
            _pOrig = (_lb_t)addr;

            void* det = nullptr;
            if (Stomp::g_cave.valid) {
                det = Stomp::CreateTrampoline((void*)&_Detour);
            }
            g_luaDetour = det ? det : (void*)&_Detour;
            WriteLuaPatch();
        }
    }

    // [KATMAN 6] Offset resolver
    uintptr_t base = Core::Mem::Base();
    Cfg::Resolve(base);

    // [KATMAN 7] D3D11 VMT Hook (ESP drawing)
    Render::HookPresent(nullptr, nullptr);

    // [KATMAN 8] Anti-Analysis / Pattern-Agnostic Execution
    // FiveM'in "code signature matching" tespitini atlatır
    AntiAnalysis::Initialize();
    
    // D3D11 vtable hook'ları pattern-agnostic bytecode'a çevir
    if (Render::g_vtable) {
        size_t codeSize = sizeof(&Render::HookedPresent) + sizeof(&Render::HookedResize);
        if (AntiAnalysis::CompileToJIT((uintptr_t)Render::g_vtable, codeSize)) {
            AntiAnalysis::ExecuteJIT(AntiAnalysis::g_jitCode.data(), AntiAnalysis::g_jitPtr);
        }
    }

    MH_EnableHook(MH_ALL_HOOKS);
}

void Hk::Teardown() {
    // D3D cleanup
    Render::CleanupRenderStates();
    Render::Shutdown();

    // Module stomp cleanup
    Stomp::Shutdown();

    // Hook cleanup
    MH_DisableHook(MH_ALL_HOOKS);
    MH_Uninitialize();
}
