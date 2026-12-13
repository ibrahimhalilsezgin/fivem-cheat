#include "Hooks.h"
#include <Windows.h>
#include "Core/Memory.hpp"
#include "Core/Crypto.hpp"
#include "Core/Stealth.hpp"
#include "Core/ModuleStomp.hpp"
#include "Core/StackSpoof.hpp"
#include "Core/ScreenGuard.hpp"
#include "Core/AntiAnalysis.hpp"
#include "Game/Offsets.hpp"
#include "Render/D3DRenderer.hpp"
#include "Core/MinHookLite.h"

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
