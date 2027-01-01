#include "core/config.h"
#include "core/log.h"
#include "core/ue58.h"
#include "mods/camera_mod.h"
#include "mods/economy_mod.h"
#include "mods/input_manager.h"
#include "mods/rescue_mod.h"
#include "mods/telemetry_mod.h"
#include "overlay/hud_widgets.h"
#include "overlay/overlay_manager.h"

#include <Windows.h>
#include <atomic>

namespace {

constexpr const wchar_t* kUnloadEventName = L"Local\\APBUMod_UnloadEvent";

HMODULE           g_hModule = nullptr;
std::atomic<bool> g_Running{true};
std::atomic<int>  g_InFlightCalls{0};

// APlayerCameraManager::UpdateViewTarget(FTViewTarget& OutVT, float DeltaTime) @ vtable[270] (+0x870)
using FnUpdateViewTarget = void(__fastcall*)(ue58::UObject* self, void* outVT, float deltaTime);
FnUpdateViewTarget g_OrigUpdateViewTarget = nullptr;
void**             g_PcmVTableSlot        = nullptr;

void __fastcall Hook_UpdateViewTarget(ue58::UObject* pcm, void* outVT, float deltaTime) {
    g_InFlightCalls.fetch_add(1, std::memory_order_acquire);

    // Detect world/PlayerCameraManager swap (e.g. ClientTravel into multiplayer lobby)
    static ue58::UObject* s_LastPcm = nullptr;
    if (pcm != s_LastPcm) {
        s_LastPcm = pcm;
        mods::CameraMod::Get().OnWorldChanged();
        mods::TelemetryMod::Get().InvalidateCache();
    }

    mods::CameraMod::Get().PreUpdate(pcm);
    g_OrigUpdateViewTarget(pcm, outVT, deltaTime);

    // Strictly GameThread: sample telemetry, evaluate auto-rescue, and apply camera offset
    mods::TelemetryMod::Get().Tick();
    bool inGameplay = false;
    if (pcm) {
        auto* target = *reinterpret_cast<ue58::UObject**>(
            reinterpret_cast<uint8_t*>(pcm) + ue58::O().OffPcmViewTargetTarget);
        inGameplay = target && ue58::IsA(target, "TJCrew") &&
                     (mods::TelemetryMod::Get().GetCachedGameState() != nullptr);
        if (inGameplay) {
            mods::RescueMod::Get().Tick(pcm, target);
            mods::EconomyMod::Get().Tick();
        }
        mods::CameraMod::Get().PostUpdate(pcm, deltaTime);
    }
    core::ModStateBus::Get().PublishInGameplay(inGameplay);

    g_InFlightCalls.fetch_sub(1, std::memory_order_release);
}

bool InstallCameraHook() {
    void** vtable = ue58::O().PcmVTable;
    if (!vtable) {
        vtable = reinterpret_cast<void**>(ue58::GetImageBase() + ue58::O().RvaPcmVTableFallback);
    }
    void** slot = &vtable[ue58::O().VtableIdxUpdateViewTarget];

    DWORD oldProtect = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &oldProtect)) {
        core::Log("ERROR: VirtualProtect failed (err=%lu)", GetLastError());
        return false;
    }

    g_OrigUpdateViewTarget = reinterpret_cast<FnUpdateViewTarget>(*slot);
    *slot                  = reinterpret_cast<void*>(&Hook_UpdateViewTarget);
    g_PcmVTableSlot        = slot;

    DWORD tmp = 0;
    VirtualProtect(slot, sizeof(void*), oldProtect, &tmp);
    return true;
}

void RemoveCameraHook() {
    if (g_PcmVTableSlot && g_OrigUpdateViewTarget) {
        DWORD oldProtect = 0;
        if (VirtualProtect(g_PcmVTableSlot, sizeof(void*), PAGE_READWRITE, &oldProtect)) {
            *g_PcmVTableSlot = reinterpret_cast<void*>(g_OrigUpdateViewTarget);
            DWORD tmp = 0;
            VirtualProtect(g_PcmVTableSlot, sizeof(void*), oldProtect, &tmp);
        }
    }
    for (int i = 0; i < 100 && g_InFlightCalls.load(std::memory_order_acquire) > 0; ++i) {
        Sleep(5);
    }
    Sleep(30);
}

DWORD WINAPI ModThread(LPVOID) {
    core::Log("=== APBUMod Injected! Base=0x%llX ===",
              static_cast<unsigned long long>(ue58::GetImageBase()));

    core::LoadConfig();
    ue58::ResolveAll();
    mods::TelemetryMod::Get().Init();
    mods::CameraMod::Get().Init();
    mods::RescueMod::Get().Init();

    if (!InstallCameraHook()) {
        core::CloseLog();
        FreeLibraryAndExitThread(g_hModule, 0);
        return 0;
    }

    auto& overlayMgr = overlay::OverlayManager::Get();
    overlay::RegisterDefaultHudWidgets(overlayMgr);
    overlayMgr.Initialize();

    mods::InputManager input;
    input.Init();

    mods::InputCallbacks inputCb{};
    inputCb.OnCameraCycle  = [](const char* src) { mods::CameraMod::Get().CycleMode(src); };
    inputCb.OnRescueToggle = [](const char* src) { mods::RescueMod::Get().Toggle(src); };
    inputCb.OnAddCash      = [](const char* src) { mods::EconomyMod::Get().RequestAddCash(1000, src); };

    HANDLE hUnloadEvent = CreateEventW(nullptr, TRUE, FALSE, kUnloadEventName);
    if (hUnloadEvent) ResetEvent(hUnloadEvent);

    while (g_Running.load(std::memory_order_relaxed)) {
        if (hUnloadEvent && WaitForSingleObject(hUnloadEvent, 0) == WAIT_OBJECT_0) {
            core::Log("Unload signal received.");
            break;
        }
        input.Poll(inputCb);
        Sleep(16);
    }

    input.Shutdown();
    mods::CameraMod::Get().Shutdown();
    overlayMgr.Shutdown();
    RemoveCameraHook();

    if (hUnloadEvent) CloseHandle(hUnloadEvent);

    core::Log("=== APBUMod Unloaded Cleanly ===");
    core::CloseLog();
    FreeLibraryAndExitThread(g_hModule, 0);
    return 0;
}

} // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_hModule = hModule;
        DisableThreadLibraryCalls(hModule);
        HANDLE hThread = CreateThread(nullptr, 0, ModThread, nullptr, 0, nullptr);
        if (hThread) CloseHandle(hThread);
    }
    return TRUE;
}
