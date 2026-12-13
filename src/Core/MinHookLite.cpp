#include "MinHookLite.h"
#include <cstring>
#include <cstdint>

// luaD_pcall (b3889, RVA 0x30CC50) ilk 26 byte'i tam komut sinirlarinda:
//   4 x mov [rsp+xx] (5+5+5+5) + push r14 (2) + sub rsp,0x20 (4) = 26
// 14-byte absoluten JMP + 12 NOP ile 26 byte'i kapsiyoruz.
static constexpr size_t PATCH_SIZE = 26;
static constexpr size_t TRAMP_SIZE = 64;

struct HookEntry {
    void* target;
    void* detour;
    void* trampoline;
    uint8_t saved[PATCH_SIZE];
    bool created;
    bool enabled;
};

static HookEntry g_hooks[8] = {};
static bool g_init = false;
static SRWLOCK g_lock = SRWLOCK_INIT;

static void WriteJmp(void* dst, void* target, size_t total) {
    DWORD old = 0;
    if (!VirtualProtect(dst, total, PAGE_EXECUTE_READWRITE, &old)) return;
    uint8_t* p = (uint8_t*)dst;
    // Once authority: once payload yazilir, en son FF25 (jump) konur.
    memset(p + 2, 0, 4);
    uintptr_t a = (uintptr_t)target;
    memcpy(p + 6, &a, sizeof(a));
    for (size_t i = 14; i < total; ++i) p[i] = 0x90;
    p[0] = 0xFF;
    p[1] = 0x25;
    VirtualProtect(dst, total, old, &old);
}

static HookEntry* FindHook(void* target) {
    for (auto& h : g_hooks) {
        if (h.created && h.target == target) return &h;
    }
    return nullptr;
}

MH_STATUS WINAPI MH_Initialize(VOID) {
    AcquireSRWLockExclusive(&g_lock);
    MH_STATUS r = g_init ? MH_ERROR_ALREADY_INITIALIZED : MH_OK;
    g_init = true;
    ReleaseSRWLockExclusive(&g_lock);
    return r;
}

MH_STATUS WINAPI MH_Uninitialize(VOID) {
    AcquireSRWLockExclusive(&g_lock);
    for (auto& h : g_hooks) {
        if (!h.created) continue;
        if (h.enabled) {
            DWORD old = 0;
            if (VirtualProtect(h.target, PATCH_SIZE, PAGE_EXECUTE_READWRITE, &old)) {
                memcpy(h.target, h.saved, PATCH_SIZE);
                VirtualProtect(h.target, PATCH_SIZE, old, &old);
            }
            h.enabled = false;
        }
        if (h.trampoline) VirtualFree(h.trampoline, 0, MEM_RELEASE);
        h = {};
    }
    g_init = false;
    ReleaseSRWLockExclusive(&g_lock);
    return MH_OK;
}

MH_STATUS WINAPI MH_CreateHook(LPVOID pTarget, LPVOID pDetour, LPVOID* ppOriginal) {
    if (!pTarget || !pDetour) return MH_ERROR_UNSUPPORTED_FUNCTION;
    MEMORY_BASIC_INFORMATION mbi = {};
    if (!VirtualQuery(pTarget, &mbi, sizeof(mbi))) return MH_ERROR_NOT_EXECUTABLE;
    if (mbi.State != MEM_COMMIT) return MH_ERROR_NOT_EXECUTABLE;
    if (!(mbi.Protect & PAGE_EXECUTE_READ) && !(mbi.Protect & PAGE_EXECUTE_READWRITE))
        return MH_ERROR_NOT_EXECUTABLE;

    AcquireSRWLockExclusive(&g_lock);
    if (!g_init) {
        ReleaseSRWLockExclusive(&g_lock);
        return MH_ERROR_NOT_INITIALIZED;
    }
    if (FindHook(pTarget)) {
        ReleaseSRWLockExclusive(&g_lock);
        return MH_ERROR_ALREADY_CREATED;
    }

    HookEntry* slot = nullptr;
    for (auto& h : g_hooks) {
        if (!h.created) { slot = &h; break; }
    }
    if (!slot) {
        ReleaseSRWLockExclusive(&g_lock);
        return MH_ERROR_MEMORY_ALLOC;
    }

    void* tramp = VirtualAlloc(nullptr, TRAMP_SIZE, MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    if (!tramp) {
        ReleaseSRWLockExclusive(&g_lock);
        return MH_ERROR_MEMORY_ALLOC;
    }

    memcpy(slot->saved, pTarget, PATCH_SIZE);
    memcpy(tramp, slot->saved, PATCH_SIZE);
    WriteJmp((uint8_t*)tramp + PATCH_SIZE, (uint8_t*)pTarget + PATCH_SIZE, 14);

    DWORD old = 0;
    VirtualProtect(tramp, TRAMP_SIZE, PAGE_EXECUTE_READ, &old);

    slot->target = pTarget;
    slot->detour = pDetour;
    slot->trampoline = tramp;
    slot->created = true;
    slot->enabled = false;
    if (ppOriginal) *ppOriginal = tramp;

    ReleaseSRWLockExclusive(&g_lock);
    return MH_OK;
}

MH_STATUS WINAPI MH_RemoveHook(LPVOID pTarget) {
    AcquireSRWLockExclusive(&g_lock);
    HookEntry* h = FindHook(pTarget);
    if (!h) {
        ReleaseSRWLockExclusive(&g_lock);
        return MH_ERROR_NOT_CREATED;
    }
    if (h->enabled) {
        DWORD old = 0;
        if (VirtualProtect(h->target, PATCH_SIZE, PAGE_EXECUTE_READWRITE, &old)) {
            memcpy(h->target, h->saved, PATCH_SIZE);
            VirtualProtect(h->target, PATCH_SIZE, old, &old);
        }
    }
    if (h->trampoline) VirtualFree(h->trampoline, 0, MEM_RELEASE);
    *h = {};
    ReleaseSRWLockExclusive(&g_lock);
    return MH_OK;
}

MH_STATUS WINAPI MH_EnableHook(LPVOID pTarget) {
    AcquireSRWLockExclusive(&g_lock);
    if (pTarget == MH_ALL_HOOKS) {
        for (auto& h : g_hooks) {
            if (h.created && !h.enabled) {
                WriteJmp(h.target, h.detour, PATCH_SIZE);
                h.enabled = true;
            }
        }
        ReleaseSRWLockExclusive(&g_lock);
        return MH_OK;
    }
    HookEntry* h = FindHook(pTarget);
    if (!h) {
        ReleaseSRWLockExclusive(&g_lock);
        return MH_ERROR_NOT_CREATED;
    }
    if (h->enabled) {
        ReleaseSRWLockExclusive(&g_lock);
        return MH_ERROR_ENABLED;
    }
    WriteJmp(h->target, h->detour, PATCH_SIZE);
    h->enabled = true;
    ReleaseSRWLockExclusive(&g_lock);
    return MH_OK;
}

MH_STATUS WINAPI MH_DisableHook(LPVOID pTarget) {
    AcquireSRWLockExclusive(&g_lock);
    if (pTarget == MH_ALL_HOOKS) {
        for (auto& h : g_hooks) {
            if (h.created && h.enabled) {
                DWORD old = 0;
                if (VirtualProtect(h.target, PATCH_SIZE, PAGE_EXECUTE_READWRITE, &old)) {
                    memcpy(h.target, h.saved, PATCH_SIZE);
                    VirtualProtect(h.target, PATCH_SIZE, old, &old);
                }
                h.enabled = false;
            }
        }
        ReleaseSRWLockExclusive(&g_lock);
        return MH_OK;
    }
    HookEntry* h = FindHook(pTarget);
    if (!h) {
        ReleaseSRWLockExclusive(&g_lock);
        return MH_ERROR_NOT_CREATED;
    }
    if (!h->enabled) {
        ReleaseSRWLockExclusive(&g_lock);
        return MH_ERROR_DISABLED;
    }
    DWORD old = 0;
    if (VirtualProtect(h->target, PATCH_SIZE, PAGE_EXECUTE_READWRITE, &old)) {
        memcpy(h->target, h->saved, PATCH_SIZE);
        VirtualProtect(h->target, PATCH_SIZE, old, &old);
    }
    h->enabled = false;
    ReleaseSRWLockExclusive(&g_lock);
    return MH_OK;
}

const char* WINAPI MH_StatusToString(MH_STATUS status) {
    switch (status) {
        case MH_OK: return "MH_OK";
        case MH_ERROR_ALREADY_INITIALIZED: return "MH_ERROR_ALREADY_INITIALIZED";
        case MH_ERROR_NOT_INITIALIZED: return "MH_ERROR_NOT_INITIALIZED";
        case MH_ERROR_ALREADY_CREATED: return "MH_ERROR_ALREADY_CREATED";
        case MH_ERROR_NOT_CREATED: return "MH_ERROR_NOT_CREATED";
        case MH_ERROR_ENABLED: return "MH_ERROR_ENABLED";
        case MH_ERROR_DISABLED: return "MH_ERROR_DISABLED";
        case MH_ERROR_NOT_EXECUTABLE: return "MH_ERROR_NOT_EXECUTABLE";
        case MH_ERROR_UNSUPPORTED_FUNCTION: return "MH_ERROR_UNSUPPORTED_FUNCTION";
        case MH_ERROR_MEMORY_ALLOC: return "MH_ERROR_MEMORY_ALLOC";
        case MH_ERROR_MEMORY_PROTECT: return "MH_ERROR_MEMORY_PROTECT";
        case MH_ERROR_MODULE_NOT_FOUND: return "MH_ERROR_MODULE_NOT_FOUND";
        case MH_ERROR_FUNCTION_NOT_FOUND: return "MH_ERROR_FUNCTION_NOT_FOUND";
        default: return "MH_UNKNOWN";
    }
}
