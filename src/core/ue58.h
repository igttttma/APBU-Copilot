#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <Windows.h>

namespace ue58 {

// Runtime-resolved RVAs, VTables, and Property Offsets.
// Initialized to verified defaults for ++UE5+Release-5.8-CL-58210709,
// then dynamically updated at startup via AOB scanning + UE5 FProperty reflection.
struct RuntimeOffsets {
    // AOB-scanned RVAs
    uintptr_t RvaGNames        = 0x09A491C0;
    uintptr_t RvaGObjects      = 0x09B171C0;
    uintptr_t RvaHeadShrinkJz  = 0x0491CC80; // 74 1F -> EB 1F
    uintptr_t RvaSeatYawHi     = 0x049EDBEB; // minsd xmm2, +125.0 (8B)
    uintptr_t RvaSeatYawLo     = 0x049EDBFA; // maxsd xmm2, -125.0 (8B)

    // Dynamically resolved from Default__PlayerCameraManager->VTable
    void**    PcmVTable        = nullptr;
    uintptr_t RvaPcmVTableFallback = 0x07FE3D68;

    int VtableIdxProcessEvent     = 0x4A; // 74
    int VtableIdxUpdateViewTarget = 270;  // +0x870 / 8

    // Dynamically resolved FProperty offsets (with verified UE 5.8 defaults)
    uintptr_t OffPcmPCOwner             = 0x02A8;
    uintptr_t OffPcmViewTargetTarget    = 0x0340;
    uintptr_t OffPcmViewTargetPov       = 0x0350; // ViewTarget + 0x10
    uintptr_t OffPcmCamCachePov         = 0x15E0; // CameraCachePrivate + 0x10

    uintptr_t OffActorRole              = 0x0168;
    uint8_t   RoleAuthority             = 3;
    uintptr_t OffActorRootComponent     = 0x01B8;
    uintptr_t OffSceneRelLocation       = 0x0148;

    uintptr_t OffPawnUseCtrlRotByte     = 0x02B0;
    uint8_t   MaskUseCtrlRotYaw         = 0x02;
    uintptr_t OffPawnController         = 0x02D8;

    uintptr_t OffCharacterMesh          = 0x0328;
    uintptr_t OffCharacterMovement      = 0x0330;
    uintptr_t OffCmcOrientRotByte       = 0x02F8;
    uint8_t   MaskOrientRotToMovement   = 0x10;

    uintptr_t OffSkelMeshAnimInstance   = 0x0998;
    uintptr_t OffAnimInstProxy          = 0x0370;
    uintptr_t OffProxyHeadScale         = 0x5740;
    uintptr_t OffMeshOverrideMaterials  = 0x0578;
    uintptr_t OffMiScalarParams         = 0x01F0;
    uintptr_t OffPrimitiveOwnerNoSee    = 0x029C;
    uint8_t   MaskOwnerNoSee            = 0x10;

    uintptr_t OffTjCharParts            = 0x0798;
    uintptr_t OffTjCrewBLost            = 0x0C58;
    uintptr_t OffTjCrewClimbLadder      = 0x0C90;
    uintptr_t OffTjCrewSeat             = 0x0E18;
    uintptr_t OffTjStationKind          = 0x0300;

    uintptr_t OffTjPlaneFlight          = 0x02CC;
    uintptr_t OffTjPlaneFlags0          = 0x0330; // OffTjPlaneFlight + 0x64
    uintptr_t OffTjPlaneThreatKind      = 0x0350;
    uintptr_t OffTjPlaneThreatPos       = 0x0358;

    uintptr_t OffTjGsBStaging           = 0x0304;
    uintptr_t OffTjGsPhase              = 0x0311;
    uintptr_t OffTjGsMoney              = 0x0318;
    uintptr_t OffTjGsActive             = 0x0358;
    uintptr_t OffTjGsPlane              = 0x0400;
};

RuntimeOffsets& O();

// Runs AOB scans (.text) + dynamic UClass/FProperty reflection at startup
void ResolveAll();

struct FName {
    int32_t ComparisonIndex;
    int32_t Number;
};

struct FVector {
    double X;
    double Y;
    double Z;
};

struct FRotator {
    double Pitch;
    double Yaw;
    double Roll;
};

struct FMinimalViewInfo {
    FVector  Location;      // +0x00
    FRotator Rotation;      // +0x18
    float    FOV;           // +0x30
    float    DesiredFOV;    // +0x34
};

struct UObject {
    void**   VTable;        // +0x00
    int32_t  ObjectFlags;   // +0x08
    int32_t  InternalIndex; // +0x0C
    UObject* ClassPrivate;  // +0x10
    FName    NamePrivate;   // +0x18
    UObject* OuterPrivate;  // +0x20
};

// UE 5.8 FUObjectItem: 24 bytes, Object* at +0x08
struct FUObjectItem {
    uint64_t FlagsOrRef;    // +0x00
    UObject* Object;        // +0x08
    uint64_t Pad;           // +0x10
};
static_assert(sizeof(FUObjectItem) == 24, "FUObjectItem must be 24 bytes");

// UE 5.8 FChunkedFixedUObjectArray: PreAllocatedObjects removed, Num/Max reordered
struct FChunkedFixedUObjectArray {
    FUObjectItem** Objects;     // +0x00
    int32_t        NumElements; // +0x08
    int32_t        MaxElements; // +0x0C
    int32_t        NumChunks;   // +0x10
    int32_t        MaxChunks;   // +0x14
};

struct FNamePool {
    uint8_t  Lock[8];
    uint32_t CurrentBlock;
    uint32_t CurrentByteCursor;
    uint8_t* Blocks[8192];
};

inline uintptr_t GetImageBase() {
    return reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
}

inline std::string GetFNameString(const FName& name) {
    if (name.ComparisonIndex < 0) return "";
    auto* pool = reinterpret_cast<FNamePool*>(GetImageBase() + O().RvaGNames);
    uint32_t blockIdx = static_cast<uint32_t>(name.ComparisonIndex) >> 16;
    uint32_t offset   = (static_cast<uint32_t>(name.ComparisonIndex) & 0xFFFF) * 2;
    if (blockIdx > pool->CurrentBlock) return "";
    uint8_t* block = pool->Blocks[blockIdx];
    if (!block) return "";

    uint16_t header = *reinterpret_cast<uint16_t*>(block + offset);
    bool isWide = (header & 1) != 0;
    uint16_t len = header >> 6;
    if (len == 0 || len > 512) return "";

    const uint8_t* strPtr = block + offset + 2;
    std::string out;
    if (!isWide) {
        out.assign(reinterpret_cast<const char*>(strPtr), len);
    } else {
        out.reserve(len);
        const wchar_t* wstr = reinterpret_cast<const wchar_t*>(strPtr);
        for (uint16_t i = 0; i < len; ++i) {
            out.push_back(wstr[i] < 128 ? static_cast<char>(wstr[i]) : '?');
        }
    }
    return out;
}

inline std::string GetObjectName(UObject* obj) {
    if (!obj) return "";
    return GetFNameString(obj->NamePrivate);
}

inline std::string GetClassName(UObject* obj) {
    if (!obj || !obj->ClassPrivate) return "";
    return GetFNameString(obj->ClassPrivate->NamePrivate);
}

inline bool IsA(UObject* obj, const char* targetClassName) {
    if (!obj || !obj->ClassPrivate) return false;
    UObject* cls = obj->ClassPrivate;
    for (int depth = 0; depth < 32 && cls; ++depth) {
        if (GetObjectName(cls) == targetClassName) return true;
        cls = *reinterpret_cast<UObject**>(reinterpret_cast<uint8_t*>(cls) + 0x40);
    }
    return false;
}

inline void ProcessEvent(UObject* obj, UObject* func, void* params) {
    if (!obj || !func || !obj->VTable) return;
    using FnProcessEvent = void(__fastcall*)(UObject*, UObject*, void*);
    auto fn = reinterpret_cast<FnProcessEvent>(obj->VTable[O().VtableIdxProcessEvent]);
    if (fn) {
        fn(obj, func, params);
    }
}

inline UObject* FindFunction(const char* ownerClassName, const char* funcName) {
    auto* arr = reinterpret_cast<FChunkedFixedUObjectArray*>(GetImageBase() + O().RvaGObjects);
    if (!arr || !arr->Objects) return nullptr;
    int32_t total  = arr->NumElements;
    int32_t chunks = arr->NumChunks;
    for (int32_t c = 0; c < chunks; ++c) {
        FUObjectItem* chunk = arr->Objects[c];
        if (!chunk) continue;
        int32_t count = total - c * 65536;
        if (count > 65536) count = 65536;
        for (int32_t i = 0; i < count; ++i) {
            UObject* obj = chunk[i].Object;
            if (!obj || !obj->ClassPrivate) continue;
            if (GetObjectName(obj) == funcName &&
                obj->OuterPrivate &&
                GetObjectName(obj->OuterPrivate) == ownerClassName) {
                return obj;
            }
        }
    }
    return nullptr;
}

inline UObject* FindObjectByName(const char* objName) {
    auto* arr = reinterpret_cast<FChunkedFixedUObjectArray*>(GetImageBase() + O().RvaGObjects);
    if (!arr || !arr->Objects) return nullptr;
    int32_t total  = arr->NumElements;
    int32_t chunks = arr->NumChunks;
    for (int32_t c = 0; c < chunks; ++c) {
        FUObjectItem* chunk = arr->Objects[c];
        if (!chunk) continue;
        int32_t count = total - c * 65536;
        if (count > 65536) count = 65536;
        for (int32_t i = 0; i < count; ++i) {
            UObject* obj = chunk[i].Object;
            if (!obj || !obj->ClassPrivate) continue;
            if (GetObjectName(obj) == objName) {
                return obj;
            }
        }
    }
    return nullptr;
}

// Safely checks whether a cached UObject* is still present in GUObjectArray and not destroyed.
inline bool IsObjectAlive(const UObject* target) {
    if (!target) return false;
    auto* arr = reinterpret_cast<FChunkedFixedUObjectArray*>(GetImageBase() + O().RvaGObjects);
    if (!arr || !arr->Objects) return false;
    int32_t total  = arr->NumElements;
    int32_t chunks = arr->NumChunks;
    for (int32_t c = 0; c < chunks; ++c) {
        FUObjectItem* chunk = arr->Objects[c];
        if (!chunk) continue;
        int32_t count = total - c * 65536;
        if (count > 65536) count = 65536;
        for (int32_t i = 0; i < count; ++i) {
            if (chunk[i].Object == target) {
                return (target->ObjectFlags & 0x00C00000) == 0;
            }
        }
    }
    return false;
}

template <typename Fn>
inline void ForEachObject(Fn&& callback) {
    auto* arr = reinterpret_cast<FChunkedFixedUObjectArray*>(GetImageBase() + O().RvaGObjects);
    if (!arr || !arr->Objects) return;
    int32_t total  = arr->NumElements;
    int32_t chunks = arr->NumChunks;
    for (int32_t c = 0; c < chunks; ++c) {
        FUObjectItem* chunk = arr->Objects[c];
        if (!chunk) continue;
        int32_t count = total - c * 65536;
        if (count > 65536) count = 65536;
        for (int32_t i = 0; i < count; ++i) {
            UObject* obj = chunk[i].Object;
            if (obj) callback(obj);
        }
    }
}

} // namespace ue58
