#include "core/ue58.h"
#include "core/log.h"

#include <unordered_map>

namespace ue58 {

namespace {

RuntimeOffsets g_Offsets;

bool GetTextSection(uintptr_t base, const uint8_t*& outStart, size_t& outSize) {
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
    auto* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        if (std::memcmp(sec[i].Name, ".text", 5) == 0) {
            outStart = reinterpret_cast<const uint8_t*>(base + sec[i].VirtualAddress);
            outSize  = sec[i].Misc.VirtualSize;
            return true;
        }
    }
    return false;
}

// Fast masked pattern scanner (-1 = wildcard)
const uint8_t* ScanPattern(const uint8_t* start, size_t size, const int16_t* pat, size_t patLen) {
    if (!start || size < patLen || patLen == 0) return nullptr;
    const size_t limit = size - patLen;
    const uint8_t first = static_cast<uint8_t>(pat[0]);
    for (size_t i = 0; i <= limit; ++i) {
        if (pat[0] >= 0 && start[i] != first) continue;
        bool ok = true;
        for (size_t j = 1; j < patLen; ++j) {
            if (pat[j] >= 0 && start[i + j] != static_cast<uint8_t>(pat[j])) {
                ok = false;
                break;
            }
        }
        if (ok) return start + i;
    }
    return nullptr;
}

uintptr_t ResolveRipRel(uintptr_t base, const uint8_t* insnAddr, size_t dispOffset, size_t insnLen) {
    int32_t disp = 0;
    std::memcpy(&disp, insnAddr + dispOffset, sizeof(int32_t));
    uintptr_t target = reinterpret_cast<uintptr_t>(insnAddr) + insnLen + disp;
    return target - base;
}

struct PropInfo {
    uintptr_t Offset   = 0;
    uint8_t   ByteMask = 0;
    bool      Found    = false;
};

PropInfo FindPropertyOffset(UObject* cls, const char* propName) {
    PropInfo res{};
    if (!cls) return res;
    for (int depth = 0; depth < 16 && cls; ++depth) {
        uint8_t* prop = *reinterpret_cast<uint8_t**>(reinterpret_cast<uint8_t*>(cls) + 0x50); // ChildProperties
        int guard = 0;
        while (prop && guard++ < 512) {
            FName fn = *reinterpret_cast<FName*>(prop + 0x20); // NamePrivate
            if (GetFNameString(fn) == propName) {
                int32_t offInt = *reinterpret_cast<int32_t*>(prop + 0x44); // Offset_Internal
                res.Offset   = static_cast<uintptr_t>(offInt);
                res.ByteMask = *(prop + 0x72); // FBoolProperty::ByteMask (valid for BoolProperty)
                res.Found    = true;
                return res;
            }
            prop = *reinterpret_cast<uint8_t**>(prop + 0x18); // FField::Next
        }
        cls = *reinterpret_cast<UObject**>(reinterpret_cast<uint8_t*>(cls) + 0x40); // SuperStruct
    }
    return res;
}

void ResolveAobs(uintptr_t base) {
    const uint8_t* textStart = nullptr;
    size_t         textSize  = 0;
    if (!GetTextSection(base, textStart, textSize)) {
        core::Log("[UE58] WARN: Could not locate .text section, using fallback RVAs");
        return;
    }

    int aobOk = 0;

    // 1. GNames (FNamePool)
    constexpr int16_t kPatGNames[] = {
        0x8B, 0xFA, 0x8B, 0xD9, 0x74, 0x09,
        0x4C, 0x8D, 0x3D, -1, -1, -1, -1,
        0xEB, 0x16, 0x48, 0x8D, 0x0D, -1, -1, -1, -1, 0xE8
    };
    if (const uint8_t* hit = ScanPattern(textStart, textSize, kPatGNames, std::size(kPatGNames))) {
        g_Offsets.RvaGNames = ResolveRipRel(base, hit + 6, 3, 7);
        ++aobOk;
    }

    // 2. GObjects (GUObjectArray::ObjObjects)
    constexpr int16_t kPatGObjects[] = {
        0x48, 0xC1, 0xE9, 0x10, 0x48, 0x8D, 0x14, 0x40,
        0x48, 0x8B, 0x05, -1, -1, -1, -1,
        0x48, 0x8B, 0x0C, 0xC8, 0x48, 0x8D, 0x04, 0xD1
    };
    if (const uint8_t* hit = ScanPattern(textStart, textSize, kPatGObjects, std::size(kPatGObjects))) {
        g_Offsets.RvaGObjects = ResolveRipRel(base, hit + 8, 3, 7);
        ++aobOk;
    }

    // 3. Head-Shrink JZ (wildcard byte 7 so it matches both original 0x74 and patched 0xEB)
    constexpr int16_t kPatHeadShrink[] = {
        0x80, 0xBB, -1, -1, 0x00, 0x00, 0x00,
        -1, 0x1F,
        0x48, 0xB8, 0x00, 0x00, 0x00, 0xE0, 0x4D, 0x62, 0x50, 0x3F
    };
    if (const uint8_t* hit = ScanPattern(textStart, textSize, kPatHeadShrink, std::size(kPatHeadShrink))) {
        g_Offsets.RvaHeadShrinkJz = static_cast<uintptr_t>((hit + 7) - reinterpret_cast<const uint8_t*>(base));
        ++aobOk;
    }

    // 4. Pilot Seat +/-125 deg Yaw Clamp (minsd + lea + maxsd)
    constexpr int16_t kPatYawClamp[] = {
        0xF2, 0x0F, 0x5D, 0x15, -1, -1, -1, -1,
        0x48, 0x8D, 0xBB, -1, -1, 0x00, 0x00,
        0xF2, 0x0F, 0x5F, 0x15, -1, -1, -1, -1
    };
    if (const uint8_t* hit = ScanPattern(textStart, textSize, kPatYawClamp, std::size(kPatYawClamp))) {
        g_Offsets.RvaSeatYawHi = static_cast<uintptr_t>(hit - reinterpret_cast<const uint8_t*>(base));
        g_Offsets.RvaSeatYawLo = g_Offsets.RvaSeatYawHi + 15;
        ++aobOk;
    }

    core::Log("[UE58] AOB scan (%d/4): GNames=0x%08llX GObjects=0x%08llX HeadJz=0x%08llX YawClamp=0x%08llX",
              aobOk,
              static_cast<unsigned long long>(g_Offsets.RvaGNames),
              static_cast<unsigned long long>(g_Offsets.RvaGObjects),
              static_cast<unsigned long long>(g_Offsets.RvaHeadShrinkJz),
              static_cast<unsigned long long>(g_Offsets.RvaSeatYawHi));
}

void ResolveReflection(uintptr_t base) {
    // 1. Dynamically resolve PlayerCameraManager vtable from CDO
    if (UObject* pcmCdo = FindObjectByName("Default__PlayerCameraManager")) {
        g_Offsets.PcmVTable = pcmCdo->VTable;
    } else {
        g_Offsets.PcmVTable = reinterpret_cast<void**>(base + g_Offsets.RvaPcmVTableFallback);
    }

    // 2. Index UClass objects once
    std::unordered_map<std::string, UObject*> classes;
    ForEachObject([&](UObject* obj) {
        if (!obj->ClassPrivate) return;
        if (GetObjectName(obj->ClassPrivate) == "Class") {
            classes[GetObjectName(obj)] = obj;
        }
    });

    int okCount = 0;
    int totalCount = 0;

    auto resolveOff = [&](const char* clsName, const char* propName, uintptr_t& dst, uintptr_t extraDelta = 0) {
        ++totalCount;
        auto it = classes.find(clsName);
        if (it == classes.end()) return;
        PropInfo p = FindPropertyOffset(it->second, propName);
        if (p.Found) {
            dst = p.Offset + extraDelta;
            ++okCount;
        }
    };

    auto resolveBool = [&](const char* clsName, const char* propName, uintptr_t& dstOff, uint8_t& dstMask) {
        ++totalCount;
        auto it = classes.find(clsName);
        if (it == classes.end()) return;
        PropInfo p = FindPropertyOffset(it->second, propName);
        if (p.Found) {
            dstOff  = p.Offset;
            if (p.ByteMask != 0) dstMask = p.ByteMask;
            ++okCount;
        }
    };

    resolveOff("PlayerCameraManager", "PCOwner",            g_Offsets.OffPcmPCOwner);
    resolveOff("PlayerCameraManager", "ViewTarget",         g_Offsets.OffPcmViewTargetTarget);
    resolveOff("PlayerCameraManager", "ViewTarget",         g_Offsets.OffPcmViewTargetPov, 0x10);
    resolveOff("PlayerCameraManager", "CameraCachePrivate", g_Offsets.OffPcmCamCachePov,   0x10);

    resolveOff("Actor",          "Role",             g_Offsets.OffActorRole);
    resolveOff("Actor",          "RootComponent",    g_Offsets.OffActorRootComponent);
    resolveOff("SceneComponent", "RelativeLocation", g_Offsets.OffSceneRelLocation);

    resolveBool("Pawn", "bUseControllerRotationYaw", g_Offsets.OffPawnUseCtrlRotByte, g_Offsets.MaskUseCtrlRotYaw);
    resolveOff ("Pawn", "Controller",                g_Offsets.OffPawnController);

    resolveOff ("Character",                  "Mesh",                     g_Offsets.OffCharacterMesh);
    resolveOff ("Character",                  "CharacterMovement",        g_Offsets.OffCharacterMovement);
    resolveBool("CharacterMovementComponent", "bOrientRotationToMovement", g_Offsets.OffCmcOrientRotByte, g_Offsets.MaskOrientRotToMovement);

    resolveOff ("SkeletalMeshComponent", "AnimScriptInstance",    g_Offsets.OffSkelMeshAnimInstance);
    resolveOff ("MeshComponent",         "OverrideMaterials",     g_Offsets.OffMeshOverrideMaterials);
    resolveOff ("MaterialInstance",      "ScalarParameterValues", g_Offsets.OffMiScalarParams);
    resolveBool("PrimitiveComponent",    "bOwnerNoSee",           g_Offsets.OffPrimitiveOwnerNoSee, g_Offsets.MaskOwnerNoSee);

    resolveOff("TJCharacterBase", "Parts",       g_Offsets.OffTjCharParts);
    resolveOff("TJCrew",          "bLost",       g_Offsets.OffTjCrewBLost);
    resolveOff("TJCrew",          "ClimbLadder", g_Offsets.OffTjCrewClimbLadder);
    resolveOff("TJCrew",          "Seat",        g_Offsets.OffTjCrewSeat);
    resolveOff("TJStation",       "Kind",        g_Offsets.OffTjStationKind);

    resolveOff("TJPlane",     "F",          g_Offsets.OffTjPlaneFlight);
    g_Offsets.OffTjPlaneFlags0 = g_Offsets.OffTjPlaneFlight + 0x64;
    resolveOff("TJPlane",     "ThreatKind", g_Offsets.OffTjPlaneThreatKind);
    resolveOff("TJPlane",     "ThreatPos",  g_Offsets.OffTjPlaneThreatPos);

    resolveOff("TJGameState", "bStaging",   g_Offsets.OffTjGsBStaging);
    resolveOff("TJGameState", "Phase",      g_Offsets.OffTjGsPhase);
    resolveOff("TJGameState", "Money",      g_Offsets.OffTjGsMoney);
    resolveOff("TJGameState", "Active",     g_Offsets.OffTjGsActive);
    resolveOff("TJGameState", "Plane",      g_Offsets.OffTjGsPlane);

    core::Log("[UE58] Reflection resolved %d/%d properties | PCM VTable=0x%p",
              okCount, totalCount, g_Offsets.PcmVTable);
}

} // namespace

RuntimeOffsets& O() {
    return g_Offsets;
}

void ResolveAll() {
    uintptr_t base = GetImageBase();
    ResolveAobs(base);
    ResolveReflection(base);
}

} // namespace ue58
