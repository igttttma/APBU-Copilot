#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <Windows.h>

namespace ue58 {

// Verified RVAs for TrashJet-Win64-Shipping.exe (++UE5+Release-5.8-CL-58210709)
constexpr uintptr_t RVA_GNAMES        = 0x09A491C0;
constexpr uintptr_t RVA_GOBJECTS      = 0x09B171C0;
constexpr uintptr_t RVA_GENGINE       = 0x09B9CB08;
constexpr uintptr_t RVA_PCM_VTABLE        = 0x07FE3D68;
constexpr uintptr_t RVA_HEAD_SHRINK_JZ    = 0x0491CC80; // 74 1F -> EB 1F skips HeadScale=0.001
constexpr uintptr_t RVA_SEAT_YAW_CLAMP_HI = 0x049EDBEB; // 8 bytes: minsd xmm2, +125.0
constexpr uintptr_t RVA_SEAT_YAW_CLAMP_LO = 0x049EDBFA; // 8 bytes: maxsd xmm2, -125.0

constexpr int VTABLE_IDX_PROCESSEVENT   = 0x4A; // 74
constexpr int VTABLE_IDX_DOUPDATECAMERA = 270;  // 0x870 / 8

// Verified property offsets
constexpr uintptr_t OFF_PCM_PCOWNER                 = 0x02A8; // APlayerController*
constexpr uintptr_t OFF_PCM_VIEWTARGET_TARGET       = 0x0340;
constexpr uintptr_t OFF_PCM_VIEWTARGET_POV          = 0x0350;
constexpr uintptr_t OFF_PCM_CAMCACHE_POV            = 0x15E0;
constexpr uintptr_t OFF_PAWN_USE_CTRL_ROT_BYTE      = 0x02B0;
constexpr uint8_t   MASK_USE_CTRL_ROT_YAW           = 0x02;
constexpr uintptr_t OFF_PAWN_CONTROLLER             = 0x02D8; // AController*
constexpr uintptr_t OFF_CHARACTER_MESH              = 0x0328;
constexpr uintptr_t OFF_CHARACTER_MOVEMENT          = 0x0330;
constexpr uintptr_t OFF_TJCHAR_PARTS                = 0x0798;
constexpr uintptr_t OFF_MESH_OVERRIDE_MATERIALS     = 0x0578;
constexpr uintptr_t OFF_MI_SCALAR_PARAMS            = 0x01F0;
constexpr uintptr_t OFF_CMC_ORIENT_ROT_BYTE         = 0x02F8;
constexpr uint8_t   MASK_ORIENT_ROT_TO_MOVEMENT     = 0x10;
constexpr uintptr_t OFF_SKELMESH_ANIMINSTANCE       = 0x0998;
constexpr uintptr_t OFF_ANIMINST_PROXY              = 0x0370;
constexpr uintptr_t OFF_PROXY_HEAD_SCALE            = 0x5740;
constexpr uintptr_t OFF_PRIMITIVE_OWNER_NO_SEE_BYTE = 0x029C;
constexpr uint8_t   MASK_OWNER_NO_SEE               = 0x10;
constexpr uint8_t   MASK_ONLY_OWNER_SEE             = 0x20;

constexpr uintptr_t OFF_ACTOR_ROLE                  = 0x0168; // ENetRole LocalRole (3 = ROLE_Authority)
constexpr uint8_t   ROLE_AUTHORITY                  = 3;
constexpr uintptr_t OFF_ACTOR_ROOTCOMPONENT         = 0x01B8;
constexpr uintptr_t OFF_SCENE_REL_LOCATION          = 0x0148;
constexpr uintptr_t OFF_TJCREW_BLOST                = 0x0C58; // bool
constexpr uintptr_t OFF_TJCREW_CLIMBLADDER          = 0x0C90; // AActor*
constexpr uintptr_t OFF_TJCREW_SEAT                 = 0x0E18; // ATJStation*
constexpr uintptr_t OFF_TJSTATION_KIND              = 0x0300; // uint8 (1=Pilot, 2=Co-Pilot)

// Verified MFD / Flight telemetry offsets (TJPlane & TJGameState)
constexpr uintptr_t OFF_TJPLANE_FLIGHT      = 0x02CC; // FTJFlight (104 bytes)
constexpr uintptr_t OFF_TJPLANE_FLAGS0      = 0x0330; // OFF_TJPLANE_FLIGHT + 0x64 (bit 0x01 = bAirborne)
constexpr uintptr_t OFF_TJPLANE_THREAT_KIND = 0x0350; // uint8
constexpr uintptr_t OFF_TJPLANE_THREAT_POS  = 0x0358; // FVector (24 bytes)
constexpr uintptr_t OFF_TJGS_BSTAGING       = 0x0304; // bool
constexpr uintptr_t OFF_TJGS_PHASE          = 0x0311; // uint8
constexpr uintptr_t OFF_TJGS_MONEY          = 0x0318; // int32 (Cash on hand, Host-authoritative)
constexpr uintptr_t OFF_TJGS_ACTIVE         = 0x0358; // FTJContract (72 bytes)
constexpr uintptr_t OFF_TJGS_PLANE          = 0x0400; // ATJPlane*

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
    auto* pool = reinterpret_cast<FNamePool*>(GetImageBase() + RVA_GNAMES);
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
        // UStruct::SuperStruct is at +0x40 in UE 5.8
        cls = *reinterpret_cast<UObject**>(reinterpret_cast<uint8_t*>(cls) + 0x40);
    }
    return false;
}

inline void ProcessEvent(UObject* obj, UObject* func, void* params) {
    if (!obj || !func || !obj->VTable) return;
    using FnProcessEvent = void(__fastcall*)(UObject*, UObject*, void*);
    auto fn = reinterpret_cast<FnProcessEvent>(obj->VTable[VTABLE_IDX_PROCESSEVENT]);
    if (fn) {
        fn(obj, func, params);
    }
}

inline UObject* FindFunction(const char* ownerClassName, const char* funcName) {
    auto* arr = reinterpret_cast<FChunkedFixedUObjectArray*>(GetImageBase() + RVA_GOBJECTS);
    if (!arr || !arr->Objects) return nullptr;
    int32_t total = arr->NumElements;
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
    auto* arr = reinterpret_cast<FChunkedFixedUObjectArray*>(GetImageBase() + RVA_GOBJECTS);
    if (!arr || !arr->Objects) return nullptr;
    int32_t total = arr->NumElements;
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
// Never dereferences `target` until confirmed in GUObjectArray, preventing UAF crashes across ClientTravel/GC.
inline bool IsObjectAlive(const UObject* target) {
    if (!target) return false;
    auto* arr = reinterpret_cast<FChunkedFixedUObjectArray*>(GetImageBase() + RVA_GOBJECTS);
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
                // RF_BeginDestroyed (0x00400000) | RF_FinishDestroyed (0x00800000)
                return (target->ObjectFlags & 0x00C00000) == 0;
            }
        }
    }
    return false;
}

template <typename Fn>
inline void ForEachObject(Fn&& callback) {
    auto* arr = reinterpret_cast<FChunkedFixedUObjectArray*>(GetImageBase() + RVA_GOBJECTS);
    if (!arr || !arr->Objects) return;
    int32_t total = arr->NumElements;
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
