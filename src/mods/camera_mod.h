#pragma once

#include "core/state_bus.h"
#include "core/ue58.h"

#include <atomic>
#include <mutex>
#include <unordered_set>

namespace mods {

class CameraMod {
public:
    static CameraMod& Get();

    void Init();
    void CycleMode(const char* sourceTag);

    // Called inside Hook_UpdateViewTarget BEFORE original UpdateViewTarget
    void PreUpdate(ue58::UObject* pcm);
    // Called inside Hook_UpdateViewTarget AFTER original UpdateViewTarget
    void PostUpdate(ue58::UObject* pcm, float deltaTime);
    // Called whenever PlayerCameraManager changes (ClientTravel / room switch / main menu)
    void OnWorldChanged();
    // Restores all game state & patches cleanly before unload
    void Shutdown();

private:
    CameraMod() = default;

    void SetMeshFPOn(ue58::UObject* mesh, float fpOnVal);
    void SetCrewFPMaterialCutout(ue58::UObject* pawn, bool enableCutout);
    void SetPilotYawUnlock(bool unlock);
    void SetHeadVisible(ue58::UObject* pawn, bool showHead);
    void ApplyPawnRotationMode(ue58::UObject* pawn, bool enableFreeOrient);
    void ApplyPawnState(ue58::UObject* pawn, bool enableThirdPerson);
    double ComputeCollisionFraction(ue58::UObject* pawn, const ue58::FVector& start, const ue58::FVector& end);
    bool IsPilotingPlane(ue58::UObject* pawn) const;

    std::atomic<int>  m_Mode{static_cast<int>(core::CamMode::FirstPerson)};
    std::atomic<bool> m_NeedStateRefresh{false};

    ue58::UObject* m_FnSetOwnerNoSee   = nullptr;
    ue58::UObject* m_FnLineTraceSingle = nullptr;
    ue58::UObject* m_FnSetScalarParam  = nullptr;
    ue58::UObject* m_KslDefaultObject  = nullptr;
    ue58::UObject* m_LastPawn          = nullptr;
    ue58::FName    m_NameFPOn{0, 0};

    double m_CurrentArmFrac = 1.0;

    bool   m_HasAppliedVtOffset = false;
    double m_LastVtDx = 0.0;
    double m_LastVtDy = 0.0;
    double m_LastVtDz = 0.0;
    bool   m_LastPiloting = false;

    bool m_SavedRotFlags     = false;
    bool m_OrigUseCtrlRotYaw = true;
    bool m_OrigOrientToMove  = false;

    bool    m_HeadPatchActive  = false;
    bool    m_YawClampUnlocked = false;
    uint8_t m_OrigYawClampHi[8]{};
    uint8_t m_OrigYawClampLo[8]{};

    std::mutex m_VisMutex;
    std::unordered_set<ue58::UObject*> m_HiddenByGameComps;
};

} // namespace mods
