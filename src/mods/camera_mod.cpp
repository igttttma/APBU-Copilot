#include "mods/camera_mod.h"
#include "mods/telemetry_mod.h"
#include "core/config.h"
#include "core/log.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace mods {

namespace {

constexpr double kPi = 3.14159265358979323846;

struct TArrayRaw {
    void*   Data;
    int32_t Num;
    int32_t Max;
};

struct alignas(16) LineTraceSingleParams {
    ue58::UObject* WorldContextObject; // +0x0000
    ue58::FVector  Start;              // +0x0008
    ue58::FVector  End;                // +0x0020
    uint8_t        TraceChannel;       // +0x0038
    uint8_t        bTraceComplex;      // +0x0039
    uint8_t        Pad3A[6];           // +0x003A
    TArrayRaw      ActorsToIgnore;     // +0x0040
    uint8_t        DrawDebugType;      // +0x0050
    uint8_t        Pad51[7];           // +0x0051
    uint8_t        OutHit[256];        // +0x0058
    uint8_t        bIgnoreSelf;        // +0x0158
    uint8_t        Pad159[3];          // +0x0159
    float          TraceColor[4];      // +0x015C
    float          TraceHitColor[4];   // +0x016C
    float          DrawTime;           // +0x017C
    uint8_t        ReturnValue;        // +0x0180
    uint8_t        Pad181[7];          // +0x0181
};
static_assert(offsetof(LineTraceSingleParams, OutHit) == 0x0058, "OutHit offset mismatch");
static_assert(offsetof(LineTraceSingleParams, ReturnValue) == 0x0180, "ReturnValue offset mismatch");

bool IsOwnerNoSee(ue58::UObject* comp) {
    if (!comp) return false;
    uint8_t b = *reinterpret_cast<uint8_t*>(
        reinterpret_cast<uint8_t*>(comp) + ue58::OFF_PRIMITIVE_OWNER_NO_SEE_BYTE);
    return (b & ue58::MASK_OWNER_NO_SEE) != 0;
}

} // namespace

CameraMod& CameraMod::Get() {
    static CameraMod inst;
    return inst;
}

void CameraMod::Init() {
    m_FnSetOwnerNoSee   = ue58::FindFunction("PrimitiveComponent", "SetOwnerNoSee");
    m_FnLineTraceSingle = ue58::FindFunction("KismetSystemLibrary", "LineTraceSingle");
    m_FnSetScalarParam  = ue58::FindFunction("MaterialInstanceDynamic", "SetScalarParameterValue");
    m_KslDefaultObject  = ue58::FindObjectByName("Default__KismetSystemLibrary");
    core::ModStateBus::Get().PublishCamera(core::CamMode::FirstPerson, false);
}

void CameraMod::CycleMode(const char* sourceTag) {
    int nextMode = (m_Mode.load(std::memory_order_relaxed) + 1) % 3;
    m_Mode.store(nextMode, std::memory_order_relaxed);
    m_NeedStateRefresh.store(true, std::memory_order_release);
    core::ModStateBus::Get().PublishCamera(static_cast<core::CamMode>(nextMode), m_LastPiloting);
    const char* label = (nextMode == static_cast<int>(core::CamMode::ThirdNear)) ? "Third-Person (NEAR)"
                      : (nextMode == static_cast<int>(core::CamMode::ThirdFar))  ? "Third-Person (FAR)"
                                                                                 : "First-Person";
    core::Log("[Camera] %s -> %s", sourceTag, label);
}

void CameraMod::SetMeshFPOn(ue58::UObject* mesh, float fpOnVal) {
    if (reinterpret_cast<uintptr_t>(mesh) < 0x10000 || !m_FnSetScalarParam) return;
    if ((mesh->ObjectFlags & 0x00C00000) != 0) return;

    auto* mats = reinterpret_cast<TArrayRaw*>(
        reinterpret_cast<uint8_t*>(mesh) + ue58::OFF_MESH_OVERRIDE_MATERIALS);
    if (reinterpret_cast<uintptr_t>(mats->Data) < 0x10000 || mats->Num <= 0 || mats->Num > 64) return;
    auto** matPtrs = reinterpret_cast<ue58::UObject**>(mats->Data);

    for (int32_t i = 0; i < mats->Num; ++i) {
        ue58::UObject* mid = matPtrs[i];
        if (reinterpret_cast<uintptr_t>(mid) < 0x10000) continue;
        if ((mid->ObjectFlags & 0x00C00000) != 0) continue;

        if (m_NameFPOn.ComparisonIndex == 0) {
            auto* scalars = reinterpret_cast<TArrayRaw*>(
                reinterpret_cast<uint8_t*>(mid) + ue58::OFF_MI_SCALAR_PARAMS);
            if (reinterpret_cast<uintptr_t>(scalars->Data) >= 0x10000 && scalars->Num > 0 && scalars->Num < 64) {
                auto* raw = reinterpret_cast<uint8_t*>(scalars->Data);
                for (int32_t s = 0; s < scalars->Num; ++s) {
                    ue58::FName fn = *reinterpret_cast<ue58::FName*>(raw + s * 36);
                    if (ue58::GetFNameString(fn) == "FPOn") {
                        m_NameFPOn = fn;
                        break;
                    }
                }
            }
        }

        if (m_NameFPOn.ComparisonIndex != 0) {
            struct {
                ue58::FName ParameterName;
                float       Value;
            } params{m_NameFPOn, fpOnVal};
            ue58::ProcessEvent(mid, m_FnSetScalarParam, &params);
        }
    }
}

void CameraMod::SetCrewFPMaterialCutout(ue58::UObject* pawn, bool enableCutout) {
    if (reinterpret_cast<uintptr_t>(pawn) < 0x10000 || !m_FnSetScalarParam) return;
    if ((pawn->ObjectFlags & 0x00C00000) != 0) return;

    const float val = enableCutout ? 1.0f : 0.0f;
    auto* pBytes = reinterpret_cast<uint8_t*>(pawn);

    ue58::UObject* mainMesh = *reinterpret_cast<ue58::UObject**>(pBytes + ue58::OFF_CHARACTER_MESH);
    SetMeshFPOn(mainMesh, val);

    auto* parts = reinterpret_cast<TArrayRaw*>(pBytes + ue58::OFF_TJCHAR_PARTS);
    if (reinterpret_cast<uintptr_t>(parts->Data) >= 0x10000 && parts->Num > 0 && parts->Num <= 32) {
        auto** partPtrs = reinterpret_cast<ue58::UObject**>(parts->Data);
        for (int32_t i = 0; i < parts->Num; ++i) {
            SetMeshFPOn(partPtrs[i], val);
        }
    }
}

void CameraMod::SetPilotYawUnlock(bool unlock) {
    uint8_t* addrHi = reinterpret_cast<uint8_t*>(ue58::GetImageBase() + ue58::RVA_SEAT_YAW_CLAMP_HI);
    uint8_t* addrLo = reinterpret_cast<uint8_t*>(ue58::GetImageBase() + ue58::RVA_SEAT_YAW_CLAMP_LO);
    if (unlock && !m_YawClampUnlocked) {
        if (addrHi[0] == 0xF2 && addrHi[1] == 0x0F && addrHi[2] == 0x5D && addrHi[3] == 0x15 &&
            addrLo[0] == 0xF2 && addrLo[1] == 0x0F && addrLo[2] == 0x5F && addrLo[3] == 0x15) {
            std::memcpy(m_OrigYawClampHi, addrHi, 8);
            std::memcpy(m_OrigYawClampLo, addrLo, 8);
            DWORD oldProt = 0;
            if (VirtualProtect(addrHi, 24, PAGE_EXECUTE_READWRITE, &oldProt)) {
                std::memset(addrHi, 0x90, 8);
                std::memset(addrLo, 0x90, 8);
                DWORD tmp = 0;
                VirtualProtect(addrHi, 24, oldProt, &tmp);
                FlushInstructionCache(GetCurrentProcess(), addrHi, 24);
                m_YawClampUnlocked = true;
                core::Log("[Camera] Pilot 360-deg Yaw Orbit: UNLOCKED");
            }
        }
    } else if (!unlock && m_YawClampUnlocked) {
        DWORD oldProt = 0;
        if (VirtualProtect(addrHi, 24, PAGE_EXECUTE_READWRITE, &oldProt)) {
            std::memcpy(addrHi, m_OrigYawClampHi, 8);
            std::memcpy(addrLo, m_OrigYawClampLo, 8);
            DWORD tmp = 0;
            VirtualProtect(addrHi, 24, oldProt, &tmp);
            FlushInstructionCache(GetCurrentProcess(), addrHi, 24);
            m_YawClampUnlocked = false;
            core::Log("[Camera] Pilot 360-deg Yaw Orbit: RESTORED");
        }
    }
}

void CameraMod::SetHeadVisible(ue58::UObject* pawn, bool showHead) {
    uint8_t* jzAddr = reinterpret_cast<uint8_t*>(ue58::GetImageBase() + ue58::RVA_HEAD_SHRINK_JZ);

    if (showHead && !m_HeadPatchActive) {
        if (*jzAddr == 0x74 && *(jzAddr + 1) == 0x1F) {
            DWORD oldProt = 0;
            if (VirtualProtect(jzAddr, 1, PAGE_EXECUTE_READWRITE, &oldProt)) {
                *jzAddr = 0xEB;
                DWORD tmp = 0;
                VirtualProtect(jzAddr, 1, oldProt, &tmp);
                FlushInstructionCache(GetCurrentProcess(), jzAddr, 1);
                m_HeadPatchActive = true;
            }
        }
    } else if (!showHead && m_HeadPatchActive) {
        if (*jzAddr == 0xEB && *(jzAddr + 1) == 0x1F) {
            DWORD oldProt = 0;
            if (VirtualProtect(jzAddr, 1, PAGE_EXECUTE_READWRITE, &oldProt)) {
                *jzAddr = 0x74;
                DWORD tmp = 0;
                VirtualProtect(jzAddr, 1, oldProt, &tmp);
                FlushInstructionCache(GetCurrentProcess(), jzAddr, 1);
                m_HeadPatchActive = false;
            }
        }
    }

    if (showHead && pawn) {
        auto* pBytes = reinterpret_cast<uint8_t*>(pawn);
        ue58::UObject* mesh = *reinterpret_cast<ue58::UObject**>(pBytes + ue58::OFF_CHARACTER_MESH);
        if (mesh) {
            ue58::UObject* animInst = *reinterpret_cast<ue58::UObject**>(
                reinterpret_cast<uint8_t*>(mesh) + ue58::OFF_SKELMESH_ANIMINSTANCE);
            if (animInst) {
                uint8_t* proxy = *reinterpret_cast<uint8_t**>(
                    reinterpret_cast<uint8_t*>(animInst) + ue58::OFF_ANIMINST_PROXY);
                if (proxy) {
                    auto* headScale = reinterpret_cast<ue58::FVector*>(proxy + ue58::OFF_PROXY_HEAD_SCALE);
                    headScale->X = 1.0;
                    headScale->Y = 1.0;
                    headScale->Z = 1.0;
                }
            }
        }
    }
}

void CameraMod::ApplyPawnRotationMode(ue58::UObject* pawn, bool enableFreeOrient) {
    if (!pawn) return;
    auto* pBytes = reinterpret_cast<uint8_t*>(pawn);
    ue58::UObject* cmc = *reinterpret_cast<ue58::UObject**>(pBytes + ue58::OFF_CHARACTER_MOVEMENT);
    if (!cmc) return;
    auto* cBytes = reinterpret_cast<uint8_t*>(cmc);

    uint8_t& yawByte    = *(pBytes + ue58::OFF_PAWN_USE_CTRL_ROT_BYTE);
    uint8_t& orientByte = *(cBytes + ue58::OFF_CMC_ORIENT_ROT_BYTE);

    if (!m_SavedRotFlags) {
        m_OrigUseCtrlRotYaw = (yawByte & ue58::MASK_USE_CTRL_ROT_YAW) != 0;
        m_OrigOrientToMove  = (orientByte & ue58::MASK_ORIENT_ROT_TO_MOVEMENT) != 0;
        m_SavedRotFlags = true;
    }

    if (enableFreeOrient) {
        yawByte    &= ~ue58::MASK_USE_CTRL_ROT_YAW;
        orientByte |=  ue58::MASK_ORIENT_ROT_TO_MOVEMENT;
    } else {
        if (m_OrigUseCtrlRotYaw) yawByte |= ue58::MASK_USE_CTRL_ROT_YAW;
        else                     yawByte &= ~ue58::MASK_USE_CTRL_ROT_YAW;
        if (m_OrigOrientToMove)  orientByte |= ue58::MASK_ORIENT_ROT_TO_MOVEMENT;
        else                     orientByte &= ~ue58::MASK_ORIENT_ROT_TO_MOVEMENT;
    }
}

void CameraMod::ApplyPawnState(ue58::UObject* pawn, bool enableThirdPerson) {
    SetHeadVisible(pawn, enableThirdPerson);
    if (!pawn) return;

    SetCrewFPMaterialCutout(pawn, !enableThirdPerson);
    ApplyPawnRotationMode(pawn, enableThirdPerson);

    if (!m_FnSetOwnerNoSee) return;
    std::lock_guard<std::mutex> lock(m_VisMutex);

    auto callSetOwnerNoSee = [&](ue58::UObject* comp, bool newVal) {
        struct { bool bNewOwnerNoSee; } params{newVal};
        ue58::ProcessEvent(comp, m_FnSetOwnerNoSee, &params);
    };

    if (enableThirdPerson) {
        ue58::ForEachObject([&](ue58::UObject* obj) {
            if (obj->OuterPrivate != pawn) return;
            if (!ue58::IsA(obj, "PrimitiveComponent")) return;
            if (IsOwnerNoSee(obj)) {
                m_HiddenByGameComps.insert(obj);
                callSetOwnerNoSee(obj, false);
            }
        });
    } else {
        if (m_HiddenByGameComps.empty()) return;
        std::unordered_set<ue58::UObject*> liveSet;
        ue58::ForEachObject([&](ue58::UObject* obj) {
            if (m_HiddenByGameComps.count(obj)) liveSet.insert(obj);
        });
        for (ue58::UObject* comp : liveSet) {
            callSetOwnerNoSee(comp, true);
        }
        m_HiddenByGameComps.clear();
    }
}

double CameraMod::ComputeCollisionFraction(ue58::UObject* pawn, const ue58::FVector& start, const ue58::FVector& end) {
    if (!m_FnLineTraceSingle || !m_KslDefaultObject || !pawn) return 1.0;

    LineTraceSingleParams p{};
    p.WorldContextObject = pawn;
    p.Start = start;
    p.End = end;
    p.TraceChannel = 1; // Camera channel
    p.bTraceComplex = 0;

    ue58::UObject* ignoreList[1] = { pawn };
    p.ActorsToIgnore.Data = ignoreList;
    p.ActorsToIgnore.Num  = 1;
    p.ActorsToIgnore.Max  = 1;

    p.DrawDebugType = 0;
    p.bIgnoreSelf   = 1;

    ue58::ProcessEvent(m_KslDefaultObject, m_FnLineTraceSingle, &p);

    bool hit = (p.ReturnValue != 0) && ((p.OutHit[0xAD] & 0x01) != 0);
    if (!hit) return 1.0;

    float hitTime = 1.0f;
    std::memcpy(&hitTime, &p.OutHit[0x04], sizeof(float));
    hitTime = std::clamp(hitTime, 0.0f, 1.0f);

    double dx = end.X - start.X;
    double dy = end.Y - start.Y;
    double dz = end.Z - start.Z;
    double totalLen = std::sqrt(dx * dx + dy * dy + dz * dz);
    double marginFrac = (totalLen > 1.0) ? (14.0 / totalLen) : 0.0;
    return std::clamp(static_cast<double>(hitTime) - marginFrac, 0.08, 1.0);
}

bool CameraMod::IsPilotingPlane(ue58::UObject* pawn) const {
    if (!pawn) return false;
    auto* pBytes = reinterpret_cast<const uint8_t*>(pawn);
    ue58::UObject* seat = *reinterpret_cast<ue58::UObject* const*>(pBytes + ue58::OFF_TJCREW_SEAT);
    if (!seat) return false;
    uint8_t kind = *(reinterpret_cast<const uint8_t*>(seat) + ue58::OFF_TJSTATION_KIND);
    return (kind == 1 || kind == 2);
}

void CameraMod::OnWorldChanged() {
    // World / PlayerCameraManager swapped (ClientTravel / room switch / main menu):
    // Never touch actors from the previous world (may be partially torn down / pending GC).
    m_LastPawn           = nullptr;
    m_HasAppliedVtOffset = false;
    m_LastVtDx = m_LastVtDy = m_LastVtDz = 0.0;
    m_LastPiloting       = false;
    m_SavedRotFlags      = false;
    m_CurrentArmFrac     = 1.0;
    {
        std::lock_guard<std::mutex> lock(m_VisMutex);
        m_HiddenByGameComps.clear();
    }
    SetPilotYawUnlock(false);
    SetHeadVisible(nullptr, false);
    if (m_Mode.load(std::memory_order_relaxed) != static_cast<int>(core::CamMode::FirstPerson)) {
        m_NeedStateRefresh.store(true, std::memory_order_relaxed);
    }
}

void CameraMod::PreUpdate(ue58::UObject* pcm) {
    if (pcm && m_HasAppliedVtOffset) {
        auto* baseBytes = reinterpret_cast<uint8_t*>(pcm);
        auto* vtPov = reinterpret_cast<ue58::FMinimalViewInfo*>(baseBytes + ue58::OFF_PCM_VIEWTARGET_POV);
        vtPov->Location.X -= m_LastVtDx;
        vtPov->Location.Y -= m_LastVtDy;
        vtPov->Location.Z -= m_LastVtDz;
        m_HasAppliedVtOffset = false;
    }
}

void CameraMod::PostUpdate(ue58::UObject* pcm, float deltaTime) {
    if (!pcm) return;

    auto* baseBytes = reinterpret_cast<uint8_t*>(pcm);
    ue58::UObject* target = *reinterpret_cast<ue58::UObject**>(baseBytes + ue58::OFF_PCM_VIEWTARGET_TARGET);
    bool isCharacter = target && (ue58::IsA(target, "TJCrew") || ue58::IsA(target, "Character"));
    if (!isCharacter) return;

    static ue58::UObject* s_loggedTarget = nullptr;
    if (s_loggedTarget != target) {
        s_loggedTarget = target;
        core::Log("[Camera] Active ViewTarget: %s [%s]",
                  ue58::GetObjectName(target).c_str(),
                  ue58::GetClassName(target).c_str());
    }

    auto mode = static_cast<core::CamMode>(m_Mode.load(std::memory_order_relaxed));
    bool tp   = (mode != core::CamMode::FirstPerson);
    bool piloting = IsPilotingPlane(target);

    if (piloting != m_LastPiloting) {
        m_LastPiloting = piloting;
        m_CurrentArmFrac = 1.0;
        m_NeedStateRefresh.store(true, std::memory_order_relaxed);
        core::ModStateBus::Get().PublishCamera(mode, piloting);
        core::Log("[Camera] Seat state -> %s (3rdPerson=%s)",
                  piloting ? "PILOTING (Plane)" : "ON FOOT (Character)",
                  tp ? "ON" : "OFF");
    }

    if (target != m_LastPawn) {
        // Only restore previous pawn if we were actively in 3rd-person AND it is still alive
        if (tp && m_LastPawn && ue58::IsObjectAlive(m_LastPawn)) {
            ApplyPawnState(m_LastPawn, false);
        } else if (m_LastPawn) {
            std::lock_guard<std::mutex> lock(m_VisMutex);
            m_HiddenByGameComps.clear();
        }
        m_LastPawn = target;
        m_SavedRotFlags = false;
        m_CurrentArmFrac = 1.0;
        if (tp) m_NeedStateRefresh.store(true, std::memory_order_relaxed);
    }

    if (m_NeedStateRefresh.exchange(false, std::memory_order_acq_rel)) {
        ApplyPawnState(target, tp);
    }

    SetPilotYawUnlock(tp && piloting);

    if (!tp) return;

    if (!piloting) {
        ApplyPawnRotationMode(target, true);
    }
    SetCrewFPMaterialCutout(target, false);

    auto* cachePov = reinterpret_cast<ue58::FMinimalViewInfo*>(baseBytes + ue58::OFF_PCM_CAMCACHE_POV);
    auto* vtPov    = reinterpret_cast<ue58::FMinimalViewInfo*>(baseBytes + ue58::OFF_PCM_VIEWTARGET_POV);
    const ue58::FVector origLoc = vtPov->Location;

    const double pitchRad = vtPov->Rotation.Pitch * (kPi / 180.0);
    const double yawRad   = vtPov->Rotation.Yaw   * (kPi / 180.0);
    const double cp = std::cos(pitchRad);
    const double sp = std::sin(pitchRad);
    const double cy = std::cos(yawRad);
    const double sy = std::sin(yawRad);

    const auto& cfg = core::GetConfig();
    double dx = 0.0, dy = 0.0, dz = 0.0;

    if (piloting) {
        const double dist   = (mode == core::CamMode::ThirdNear) ? cfg.PlaneNearDistance : cfg.PlaneFarDistance;
        const double height = (mode == core::CamMode::ThirdNear) ? cfg.PlaneNearHeight   : cfg.PlaneFarHeight;

        ue58::FVector pivot = TelemetryMod::Get().GetPlaneCenter();
        ue58::FVector targetLoc{
            pivot.X - (cp * cy) * dist,
            pivot.Y - (cp * sy) * dist,
            pivot.Z - (sp * dist) + height
        };
        dx = targetLoc.X - origLoc.X;
        dy = targetLoc.Y - origLoc.Y;
        dz = targetLoc.Z - origLoc.Z;
    } else {
        const double dist   = (mode == core::CamMode::ThirdNear) ? cfg.NearDistance : cfg.FarDistance;
        const double height = (mode == core::CamMode::ThirdNear) ? cfg.NearHeight   : cfg.FarHeight;

        const double fullDx = -(cp * cy) * dist;
        const double fullDy = -(cp * sy) * dist;
        const double fullDz = (-sp * dist) + height;

        ue58::FVector end{ origLoc.X + fullDx, origLoc.Y + fullDy, origLoc.Z + fullDz };
        double targetFrac = ComputeCollisionFraction(target, origLoc, end);

        if (targetFrac < m_CurrentArmFrac) {
            m_CurrentArmFrac = targetFrac;
        } else {
            double dt = std::clamp(static_cast<double>(deltaTime), 0.001, 0.05);
            double alpha = std::min(1.0, dt * 8.0);
            m_CurrentArmFrac += (targetFrac - m_CurrentArmFrac) * alpha;
        }

        dx = fullDx * m_CurrentArmFrac;
        dy = fullDy * m_CurrentArmFrac;
        dz = fullDz * m_CurrentArmFrac;
    }

    ue58::FVector finalLoc{ origLoc.X + dx, origLoc.Y + dy, origLoc.Z + dz };
    vtPov->Location    = finalLoc;
    cachePov->Location = finalLoc;

    m_LastVtDx = dx;
    m_LastVtDy = dy;
    m_LastVtDz = dz;
    m_HasAppliedVtOffset = true;
}

void CameraMod::Shutdown() {
    if (m_Mode.load() != static_cast<int>(core::CamMode::FirstPerson)) {
        m_Mode.store(static_cast<int>(core::CamMode::FirstPerson));
        m_NeedStateRefresh.store(true);
        Sleep(60);
    }
    SetPilotYawUnlock(false);
    ue58::UObject* livePawn = ue58::IsObjectAlive(m_LastPawn) ? m_LastPawn : nullptr;
    SetHeadVisible(livePawn, false);
    if (livePawn) SetCrewFPMaterialCutout(livePawn, true);
    m_LastPawn = nullptr;
}

} // namespace mods
