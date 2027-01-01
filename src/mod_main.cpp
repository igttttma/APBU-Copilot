#include "ue58.h"
#include "dx12_overlay.h"
#include "mfd_data.h"
#include "mfd_ui.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <share.h>
#include <string>
#include <unordered_set>

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr const wchar_t* kUnloadEventName = L"Local\\APBUMod_UnloadEvent";
constexpr const char*    kConfigPath      = "D:\\APBU_Mods\\config.ini";
constexpr const char*    kLogPath         = "D:\\APBU_Mods\\apbu_mod.log";

// Camera mode cycle on F1: 0 = First-Person, 1 = Third-Person Near, 2 = Third-Person Far
enum CamMode : int {
    MODE_FIRST_PERSON = 0,
    MODE_THIRD_NEAR   = 1,
    MODE_THIRD_FAR    = 2,
};

HMODULE g_hModule = nullptr;
std::atomic<bool> g_Running{true};
std::atomic<int>  g_CamMode{MODE_FIRST_PERSON};
std::atomic<bool> g_MfdVisible{true};
std::atomic<bool> g_AutoRescue{true};
std::atomic<bool> g_NeedStateRefresh{false};
std::atomic<int>  g_InFlightCalls{0};

constexpr double kServerUnstickCooldownSec = 29.0;

// Presets (editable in config.ini)
float g_NearDistance      = 150.0f;
float g_NearHeight        = 20.0f;
float g_FarDistance       = 260.0f;
float g_FarHeight         = 35.0f;
float g_PlaneNearDistance = 2400.0f;
float g_PlaneNearHeight   = 360.0f;
float g_PlaneFarDistance  = 3800.0f;
float g_PlaneFarHeight    = 560.0f;

// Smooth SpringArm fraction (0..1) for cabin anti-clipping
double g_CurrentArmFrac = 1.0;

using FnDoUpdateCamera = void(__fastcall*)(ue58::UObject* self, float deltaTime);
FnDoUpdateCamera g_OrigDoUpdateCamera = nullptr;
void**           g_PcmVTableSlot = nullptr;

ue58::UObject* g_FnSetOwnerNoSee      = nullptr;
ue58::UObject* g_FnLineTraceSingle    = nullptr;
ue58::UObject* g_FnSetScalarParam     = nullptr;
ue58::UObject* g_FnServerUnstick      = nullptr;
ue58::UObject* g_FnGetCurrentLanguage = nullptr;
ue58::UObject* g_KslDefaultObject     = nullptr;
ue58::UObject* g_KilDefaultObject     = nullptr;
ULONGLONG      g_LastUnstickSentMs    = 0;
bool           g_IsChinese            = false;
int            g_LangPollTick         = 0;
std::string    g_LastLangCode;
ue58::UObject* g_LastPawn          = nullptr;
ue58::UObject* g_CachedGameState   = nullptr;
ue58::UObject* g_CachedPlane       = nullptr;
int            g_TelemetryScanTick = 0;
ue58::FName    g_NameFPOn{0, 0};

// Track exact delta applied to ViewTarget.POV so we subtract it cleanly before next frame's DoUpdateCamera
bool   g_HasAppliedVtOffset = false;
double g_LastVtDx = 0.0;
double g_LastVtDy = 0.0;
double g_LastVtDz = 0.0;
bool   g_LastPiloting = false;

// Track original pawn rotation flags so we restore them cleanly
bool g_SavedRotFlags     = false;
bool g_OrigUseCtrlRotYaw = true;
bool g_OrigOrientToMove  = false;

// Track head-shrink patch state (base + RVA_HEAD_SHRINK_JZ: 0x74 -> 0xEB)
bool    g_HeadPatchActive = false;
// Track pilot seat ±125° yaw clamp unlock (0x049EDBEB + 0x049EDBFA, 8 bytes each)
bool    g_YawClampUnlocked = false;
uint8_t g_OrigYawClampHi[8]{};
uint8_t g_OrigYawClampLo[8]{};

std::mutex g_VisMutex;
std::unordered_set<ue58::UObject*> g_HiddenByGameComps;

std::mutex g_LogMutex;
FILE* g_LogFile = nullptr;

void Log(const char* fmt, ...) {
    std::lock_guard<std::mutex> lock(g_LogMutex);
    if (!g_LogFile) {
        g_LogFile = _fsopen(kLogPath, "a", _SH_DENYNO);
    }
    if (!g_LogFile) return;

    SYSTEMTIME st;
    GetLocalTime(&st);
    fprintf(g_LogFile, "[%02d:%02d:%02d.%03d] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);

    va_list args;
    va_start(args, fmt);
    vfprintf(g_LogFile, fmt, args);
    va_end(args);

    fprintf(g_LogFile, "\n");
    fflush(g_LogFile);
}

void SaveConfig() {
    FILE* f = _fsopen(kConfigPath, "w", _SH_DENYNO);
    if (!f) return;
    fprintf(f, "[Presets]\n");
    fprintf(f, "NearDistance=%.1f\n", g_NearDistance);
    fprintf(f, "NearHeight=%.1f\n", g_NearHeight);
    fprintf(f, "FarDistance=%.1f\n", g_FarDistance);
    fprintf(f, "FarHeight=%.1f\n", g_FarHeight);
    fprintf(f, "PlaneNearDistance=%.1f\n", g_PlaneNearDistance);
    fprintf(f, "PlaneNearHeight=%.1f\n", g_PlaneNearHeight);
    fprintf(f, "PlaneFarDistance=%.1f\n", g_PlaneFarDistance);
    fprintf(f, "PlaneFarHeight=%.1f\n", g_PlaneFarHeight);
    fprintf(f, "AutoRescue=%d\n", g_AutoRescue.load() ? 1 : 0);
    fclose(f);
}

void LoadConfig() {
    FILE* f = _fsopen(kConfigPath, "r", _SH_DENYNO);
    if (!f) {
        SaveConfig();
        Log("Created default config at %s", kConfigPath);
        return;
    }
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        std::string key(line);
        std::string val(eq + 1);
        auto trim = [](std::string& s) {
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
            size_t i = 0;
            while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
            s.erase(0, i);
        };
        trim(key);
        trim(val);
        if (key == "NearDistance")           g_NearDistance      = std::clamp(static_cast<float>(atof(val.c_str())), 60.0f, 600.0f);
        else if (key == "NearHeight")        g_NearHeight        = std::clamp(static_cast<float>(atof(val.c_str())), -80.0f, 160.0f);
        else if (key == "FarDistance")       g_FarDistance       = std::clamp(static_cast<float>(atof(val.c_str())), 60.0f, 600.0f);
        else if (key == "FarHeight")         g_FarHeight         = std::clamp(static_cast<float>(atof(val.c_str())), -80.0f, 160.0f);
        else if (key == "PlaneNearDistance") g_PlaneNearDistance = std::clamp(static_cast<float>(atof(val.c_str())), 800.0f, 8000.0f);
        else if (key == "PlaneNearHeight")   g_PlaneNearHeight   = std::clamp(static_cast<float>(atof(val.c_str())), -500.0f, 2000.0f);
        else if (key == "PlaneFarDistance")  g_PlaneFarDistance  = std::clamp(static_cast<float>(atof(val.c_str())), 800.0f, 10000.0f);
        else if (key == "PlaneFarHeight")    g_PlaneFarHeight    = std::clamp(static_cast<float>(atof(val.c_str())), -500.0f, 2500.0f);
        else if (key == "AutoRescue")        g_AutoRescue.store(atoi(val.c_str()) != 0);
    }
    fclose(f);
    Log("Loaded presets: Char=(%.0f/%.0f) Plane=(%.0f/%.0f)",
        g_NearDistance, g_FarDistance, g_PlaneNearDistance, g_PlaneFarDistance);
}

struct TArrayRaw {
    void*   Data;
    int32_t Num;
    int32_t Max;
};

void SetMeshFPOn(ue58::UObject* mesh, float fpOnVal) {
    if (!mesh || !g_FnSetScalarParam) return;
    auto* mats = reinterpret_cast<TArrayRaw*>(reinterpret_cast<uint8_t*>(mesh) + ue58::OFF_MESH_OVERRIDE_MATERIALS);
    if (!mats->Data || mats->Num <= 0 || mats->Num > 64) return;
    auto** matPtrs = reinterpret_cast<ue58::UObject**>(mats->Data);

    for (int32_t i = 0; i < mats->Num; ++i) {
        ue58::UObject* mid = matPtrs[i];
        if (!mid) continue;

        if (g_NameFPOn.ComparisonIndex == 0) {
            auto* scalars = reinterpret_cast<TArrayRaw*>(reinterpret_cast<uint8_t*>(mid) + ue58::OFF_MI_SCALAR_PARAMS);
            if (scalars->Data && scalars->Num > 0 && scalars->Num < 64) {
                auto* raw = reinterpret_cast<uint8_t*>(scalars->Data);
                for (int32_t s = 0; s < scalars->Num; ++s) {
                    ue58::FName fn = *reinterpret_cast<ue58::FName*>(raw + s * 36);
                    if (ue58::GetFNameString(fn) == "FPOn") {
                        g_NameFPOn = fn;
                        break;
                    }
                }
            }
        }

        if (g_NameFPOn.ComparisonIndex != 0) {
            struct {
                ue58::FName ParameterName;
                float       Value;
            } params{g_NameFPOn, fpOnVal};
            ue58::ProcessEvent(mid, g_FnSetScalarParam, &params);
        }
    }
}

void SetCrewFPMaterialCutout(ue58::UObject* pawn, bool enableCutout) {
    if (!pawn || !g_FnSetScalarParam) return;
    const float val = enableCutout ? 1.0f : 0.0f;
    auto* pBytes = reinterpret_cast<uint8_t*>(pawn);

    ue58::UObject* mainMesh = *reinterpret_cast<ue58::UObject**>(pBytes + ue58::OFF_CHARACTER_MESH);
    SetMeshFPOn(mainMesh, val);

    auto* parts = reinterpret_cast<TArrayRaw*>(pBytes + ue58::OFF_TJCHAR_PARTS);
    if (parts->Data && parts->Num > 0 && parts->Num <= 32) {
        auto** partPtrs = reinterpret_cast<ue58::UObject**>(parts->Data);
        for (int32_t i = 0; i < parts->Num; ++i) {
            SetMeshFPOn(partPtrs[i], val);
        }
    }
}

void SetPilotYawUnlock(bool unlock) {
    uint8_t* addrHi = reinterpret_cast<uint8_t*>(ue58::GetImageBase() + ue58::RVA_SEAT_YAW_CLAMP_HI);
    uint8_t* addrLo = reinterpret_cast<uint8_t*>(ue58::GetImageBase() + ue58::RVA_SEAT_YAW_CLAMP_LO);
    if (unlock && !g_YawClampUnlocked) {
        if (addrHi[0] == 0xF2 && addrHi[1] == 0x0F && addrHi[2] == 0x5D && addrHi[3] == 0x15 &&
            addrLo[0] == 0xF2 && addrLo[1] == 0x0F && addrLo[2] == 0x5F && addrLo[3] == 0x15) {
            std::memcpy(g_OrigYawClampHi, addrHi, 8);
            std::memcpy(g_OrigYawClampLo, addrLo, 8);
            DWORD oldProt = 0;
            if (VirtualProtect(addrHi, 24, PAGE_EXECUTE_READWRITE, &oldProt)) {
                std::memset(addrHi, 0x90, 8);
                std::memset(addrLo, 0x90, 8);
                DWORD tmp = 0;
                VirtualProtect(addrHi, 24, oldProt, &tmp);
                FlushInstructionCache(GetCurrentProcess(), addrHi, 24);
                g_YawClampUnlocked = true;
                Log("Pilot 360-deg Yaw Orbit: UNLOCKED (0x049EDBEB/BFA)");
            }
        }
    } else if (!unlock && g_YawClampUnlocked) {
        DWORD oldProt = 0;
        if (VirtualProtect(addrHi, 24, PAGE_EXECUTE_READWRITE, &oldProt)) {
            std::memcpy(addrHi, g_OrigYawClampHi, 8);
            std::memcpy(addrLo, g_OrigYawClampLo, 8);
            DWORD tmp = 0;
            VirtualProtect(addrHi, 24, oldProt, &tmp);
            FlushInstructionCache(GetCurrentProcess(), addrHi, 24);
            g_YawClampUnlocked = false;
            Log("Pilot 360-deg Yaw Orbit: RESTORED (+/-125 clamp)");
        }
    }
}

void SetHeadVisible(ue58::UObject* pawn, bool showHead) {
    uint8_t* jzAddr = reinterpret_cast<uint8_t*>(ue58::GetImageBase() + ue58::RVA_HEAD_SHRINK_JZ);

    if (showHead && !g_HeadPatchActive) {
        if (*jzAddr == 0x74 && *(jzAddr + 1) == 0x1F) {
            DWORD oldProt = 0;
            if (VirtualProtect(jzAddr, 1, PAGE_EXECUTE_READWRITE, &oldProt)) {
                *jzAddr = 0xEB;
                DWORD tmp = 0;
                VirtualProtect(jzAddr, 1, oldProt, &tmp);
                FlushInstructionCache(GetCurrentProcess(), jzAddr, 1);
                g_HeadPatchActive = true;
            }
        }
    } else if (!showHead && g_HeadPatchActive) {
        if (*jzAddr == 0xEB && *(jzAddr + 1) == 0x1F) {
            DWORD oldProt = 0;
            if (VirtualProtect(jzAddr, 1, PAGE_EXECUTE_READWRITE, &oldProt)) {
                *jzAddr = 0x74;
                DWORD tmp = 0;
                VirtualProtect(jzAddr, 1, oldProt, &tmp);
                FlushInstructionCache(GetCurrentProcess(), jzAddr, 1);
                g_HeadPatchActive = false;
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

bool IsOwnerNoSee(ue58::UObject* comp) {
    if (!comp) return false;
    uint8_t b = *reinterpret_cast<uint8_t*>(reinterpret_cast<uint8_t*>(comp) + ue58::OFF_PRIMITIVE_OWNER_NO_SEE_BYTE);
    return (b & ue58::MASK_OWNER_NO_SEE) != 0;
}

void CallSetOwnerNoSee(ue58::UObject* comp, bool newVal) {
    if (!comp || !g_FnSetOwnerNoSee) return;
    struct {
        bool bNewOwnerNoSee;
    } params{newVal};
    ue58::ProcessEvent(comp, g_FnSetOwnerNoSee, &params);
}

void ApplyPawnRotationMode(ue58::UObject* pawn, bool enableFreeOrient) {
    if (!pawn) return;
    auto* pBytes = reinterpret_cast<uint8_t*>(pawn);
    ue58::UObject* cmc = *reinterpret_cast<ue58::UObject**>(pBytes + ue58::OFF_CHARACTER_MOVEMENT);
    if (!cmc) return;
    auto* cBytes = reinterpret_cast<uint8_t*>(cmc);

    uint8_t& yawByte    = *(pBytes + ue58::OFF_PAWN_USE_CTRL_ROT_BYTE);
    uint8_t& orientByte = *(cBytes + ue58::OFF_CMC_ORIENT_ROT_BYTE);

    if (!g_SavedRotFlags) {
        g_OrigUseCtrlRotYaw = (yawByte & ue58::MASK_USE_CTRL_ROT_YAW) != 0;
        g_OrigOrientToMove  = (orientByte & ue58::MASK_ORIENT_ROT_TO_MOVEMENT) != 0;
        g_SavedRotFlags = true;
    }

    if (enableFreeOrient) {
        yawByte    &= ~ue58::MASK_USE_CTRL_ROT_YAW;
        orientByte |=  ue58::MASK_ORIENT_ROT_TO_MOVEMENT;
    } else {
        if (g_OrigUseCtrlRotYaw) yawByte |= ue58::MASK_USE_CTRL_ROT_YAW;
        else                     yawByte &= ~ue58::MASK_USE_CTRL_ROT_YAW;
        if (g_OrigOrientToMove)  orientByte |= ue58::MASK_ORIENT_ROT_TO_MOVEMENT;
        else                     orientByte &= ~ue58::MASK_ORIENT_ROT_TO_MOVEMENT;
    }
}

void ApplyPawnState(ue58::UObject* pawn, bool enableThirdPerson) {
    SetHeadVisible(pawn, enableThirdPerson);
    if (!pawn) return;

    SetCrewFPMaterialCutout(pawn, !enableThirdPerson);
    ApplyPawnRotationMode(pawn, enableThirdPerson);

    if (!g_FnSetOwnerNoSee) return;
    std::lock_guard<std::mutex> lock(g_VisMutex);

    if (enableThirdPerson) {
        ue58::ForEachObject([&](ue58::UObject* obj) {
            if (obj->OuterPrivate != pawn) return;
            if (!ue58::IsA(obj, "PrimitiveComponent")) return;
            if (IsOwnerNoSee(obj)) {
                g_HiddenByGameComps.insert(obj);
                CallSetOwnerNoSee(obj, false);
            }
        });
    } else {
        if (g_HiddenByGameComps.empty()) return;
        std::unordered_set<ue58::UObject*> liveSet;
        ue58::ForEachObject([&](ue58::UObject* obj) {
            if (g_HiddenByGameComps.count(obj)) liveSet.insert(obj);
        });
        for (ue58::UObject* comp : liveSet) {
            CallSetOwnerNoSee(comp, true);
        }
        g_HiddenByGameComps.clear();
    }
}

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

double ComputeCollisionFraction(ue58::UObject* pawn, const ue58::FVector& start, const ue58::FVector& end) {
    if (!g_FnLineTraceSingle || !g_KslDefaultObject || !pawn) return 1.0;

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

    ue58::ProcessEvent(g_KslDefaultObject, g_FnLineTraceSingle, &p);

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

void PollGameLanguage() {
    if (!g_KilDefaultObject || !g_FnGetCurrentLanguage) return;
    if (g_LangPollTick++ % 180 != 0) return;

    struct FStringRaw {
        wchar_t* Data;
        int32_t  Num;
        int32_t  Max;
    };
    struct {
        FStringRaw ReturnValue;
    } params{{nullptr, 0, 0}};

    ue58::ProcessEvent(g_KilDefaultObject, g_FnGetCurrentLanguage, &params);
    if (params.ReturnValue.Data && params.ReturnValue.Num > 1 && params.ReturnValue.Num < 64) {
        std::string code;
        for (int32_t i = 0; i < params.ReturnValue.Num - 1; ++i) {
            wchar_t c = params.ReturnValue.Data[i];
            if (c == 0) break;
            code.push_back((c < 128) ? static_cast<char>(c) : '?');
        }
        bool isZh = (code.size() >= 2 &&
                     (code[0] == 'z' || code[0] == 'Z') &&
                     (code[1] == 'h' || code[1] == 'H'));
        g_IsChinese = isZh;
        if (code != g_LastLangCode) {
            g_LastLangCode = code;
            Log("Game language detected: '%s' -> HUD=%s", code.c_str(), isZh ? "ZH" : "EN");
        }
    }
}

void SampleFlightTelemetry() {
    PollGameLanguage();
    // Re-locate live TJGameState / TJPlane periodically (every ~60 frames) or when null
    if (!g_CachedGameState || !g_CachedPlane || (++g_TelemetryScanTick >= 60)) {
        g_TelemetryScanTick = 0;
        ue58::UObject* foundGs    = nullptr;
        ue58::UObject* foundPlane = nullptr;
        ue58::ForEachObject([&](ue58::UObject* obj) {
            if (!obj->ClassPrivate) return;
            std::string cn = ue58::GetClassName(obj);
            if (cn == "TJGameState") {
                std::string n = ue58::GetObjectName(obj);
                if (n.rfind("Default__", 0) != 0) foundGs = obj;
            } else if (cn == "TJPlane") {
                std::string n = ue58::GetObjectName(obj);
                if (n.rfind("Default__", 0) != 0) foundPlane = obj;
            }
        });
        g_CachedGameState = foundGs;
        g_CachedPlane     = foundPlane;
    }

    mfd::FlightTelemetry t{};
    if (!g_CachedPlane) {
        t.Valid = false;
        t.CamMode      = g_CamMode.load(std::memory_order_relaxed);
    t.AutoRescueOn = g_AutoRescue.load(std::memory_order_relaxed);
    t.IsChinese    = g_IsChinese;
    if (g_LastUnstickSentMs != 0) {
        double elapsed = static_cast<double>(GetTickCount64() - g_LastUnstickSentMs) / 1000.0;
        t.RescueCooldownSec = (elapsed < kServerUnstickCooldownSec)
                            ? static_cast<float>(kServerUnstickCooldownSec - elapsed)
                            : 0.0f;
    } else {
        t.RescueCooldownSec = 0.0f;
    }

    mfd::TelemetryStore::Get().Update(t);
        return;
    }

    t.Valid = true;
    auto* pBytes = reinterpret_cast<const uint8_t*>(g_CachedPlane);
    const uint8_t* f = pBytes + ue58::OFF_TJPLANE_FLIGHT;

    auto rdF = [&](size_t off) -> float {
        float v = 0.0f;
        std::memcpy(&v, f + off, sizeof(float));
        return v;
    };

    t.X            = rdF(0x00);
    t.Y            = rdF(0x04);
    t.Alt          = rdF(0x08);
    t.Heading      = rdF(0x0C);
    t.APHeading    = rdF(0x10);
    t.APAltitude   = rdF(0x14);
    t.Pitch        = rdF(0x18);
    t.Roll         = rdF(0x1C);
    t.Speed        = rdF(0x20);
    t.VS           = rdF(0x24);
    t.Throttle     = rdF(0x28);
    t.Fuel         = rdF(0x2C);
    t.Hull         = rdF(0x30);
    t.Turb         = rdF(0x34);
    t.GLoad        = rdF(0x38);
    t.IceL         = rdF(0x40);
    t.IceR         = rdF(0x44);
    t.YokeX        = rdF(0x48);
    t.YokeY        = rdF(0x4C);
    t.DestX        = rdF(0x50);
    t.Weather      = f[0x54];
    t.WeatherPower = rdF(0x58);
    t.OffRoute     = rdF(0x5C);

    uint8_t b64 = f[0x64];
    uint8_t b65 = f[0x65];
    t.bAirborne = (b64 & 0x01) != 0;
    t.bGear     = (b64 & 0x02) != 0;
    t.bFlaps    = (b64 & 0x04) != 0;
    t.bAP       = (b64 & 0x08) != 0;
    t.bBelt     = (b64 & 0x10) != 0;
    t.bPower    = (b64 & 0x20) != 0;
    t.bEng0     = (b64 & 0x40) != 0;
    t.bEng1     = (b64 & 0x80) != 0;
    t.bStall    = (b65 & 0x01) != 0;
    t.bCrashed  = (b65 & 0x02) != 0;
    t.bLanded   = (b65 & 0x04) != 0;
    t.bDoorOpen = (b65 & 0x10) != 0;
    t.bBoost    = (b65 & 0x40) != 0;
    t.bGpws     = (b65 & 0x80) != 0;

    t.ThreatKind = *(pBytes + ue58::OFF_TJPLANE_THREAT_KIND);
    if (t.ThreatKind != 0) {
        auto* tp = reinterpret_cast<const ue58::FVector*>(pBytes + ue58::OFF_TJPLANE_THREAT_POS);
        t.ThreatPosX = tp->X;
        t.ThreatPosY = tp->Y;
        t.ThreatPosZ = tp->Z;
    }

    if (g_CachedGameState) {
        auto* gsBytes = reinterpret_cast<const uint8_t*>(g_CachedGameState);
        t.Phase = *(gsBytes + ue58::OFF_TJGS_PHASE);
        const uint8_t* act = gsBytes + ue58::OFF_TJGS_ACTIVE;
        std::memcpy(&t.DistanceKm, act + 0x04, sizeof(float));
        std::memcpy(&t.RidgeX,     act + 0x14, sizeof(float));
        std::memcpy(&t.RidgeAlt,   act + 0x18, sizeof(float));

        auto* cellsArr = reinterpret_cast<const TArrayRaw*>(act + 0x28);
        if (cellsArr->Data && cellsArr->Num > 0 && cellsArr->Num <= 64) {
            auto* raw = reinterpret_cast<const uint8_t*>(cellsArr->Data);
            t.Cells.reserve(cellsArr->Num);
            for (int32_t i = 0; i < cellsArr->Num; ++i) {
                mfd::WeatherCell c{};
                std::memcpy(&c.X,     raw + i * 20 + 0x00, 4);
                std::memcpy(&c.Y,     raw + i * 20 + 0x04, 4);
                std::memcpy(&c.R,     raw + i * 20 + 0x08, 4);
                c.Type = raw[i * 20 + 0x0C];
                std::memcpy(&c.Power, raw + i * 20 + 0x10, 4);
                t.Cells.push_back(c);
            }
        }

        auto* wayArr = reinterpret_cast<const TArrayRaw*>(act + 0x38);
        if (wayArr->Data && wayArr->Num > 0 && wayArr->Num <= 64) {
            auto* raw = reinterpret_cast<const double*>(wayArr->Data);
            t.Waypoints.reserve(wayArr->Num);
            for (int32_t i = 0; i < wayArr->Num; ++i) {
                t.Waypoints.push_back({ raw[i * 2], raw[i * 2 + 1] });
            }
        }
    }

    t.CamMode      = g_CamMode.load(std::memory_order_relaxed);
    t.AutoRescueOn = g_AutoRescue.load(std::memory_order_relaxed);
    t.IsChinese    = g_IsChinese;
    if (g_LastUnstickSentMs != 0) {
        double elapsed = static_cast<double>(GetTickCount64() - g_LastUnstickSentMs) / 1000.0;
        t.RescueCooldownSec = (elapsed < kServerUnstickCooldownSec)
                            ? static_cast<float>(kServerUnstickCooldownSec - elapsed)
                            : 0.0f;
    } else {
        t.RescueCooldownSec = 0.0f;
    }

    mfd::TelemetryStore::Get().Update(t);
}

bool IsPilotingPlane(ue58::UObject* pawn) {
    if (!pawn) return false;
    auto* pBytes = reinterpret_cast<const uint8_t*>(pawn);
    ue58::UObject* seat = *reinterpret_cast<ue58::UObject* const*>(pBytes + ue58::OFF_TJCREW_SEAT);
    if (!seat) return false;
    uint8_t kind = *(reinterpret_cast<const uint8_t*>(seat) + ue58::OFF_TJSTATION_KIND);
    return (kind == 1 || kind == 2); // 1 = Pilot seat, 2 = Co-Pilot seat
}

ue58::FVector GetPlaneCenter() {
    ue58::FVector center{0.0, 0.0, 160.0};
    if (g_CachedPlane) {
        auto* pBytes = reinterpret_cast<const uint8_t*>(g_CachedPlane);
        ue58::UObject* root = *reinterpret_cast<ue58::UObject* const*>(pBytes + ue58::OFF_ACTOR_ROOTCOMPONENT);
        if (root) {
            auto* loc = reinterpret_cast<const ue58::FVector*>(reinterpret_cast<const uint8_t*>(root) + ue58::OFF_SCENE_REL_LOCATION);
            center.X = loc->X;
            center.Y = loc->Y;
            center.Z = loc->Z + 160.0;
        }
    }
    return center;
}

// Client-safe overboard rescue: invokes native TJPlayerController::ServerUnstick RPC
// before the Host's overboard kill threshold (Z < -1560 or |X|/|Y| > 7500 for 0.6s).
// Works in both Client (remote RPC to Host, 29s server cooldown) and Host/Solo sessions.
void CheckAndTriggerClientRescue(ue58::UObject* pcm, ue58::UObject* crew) {
    if (!pcm || !crew || !g_FnServerUnstick) return;
    if (!g_AutoRescue.load(std::memory_order_relaxed)) return;

    auto* crewBytes = reinterpret_cast<const uint8_t*>(crew);
    bool bLost = (*(crewBytes + ue58::OFF_TJCREW_BLOST)) != 0;
    if (bLost) return;

    // Resolve local TJPlayerController from PlayerCameraManager::PCOwner (fallback: Pawn::Controller)
    ue58::UObject* pc = *reinterpret_cast<ue58::UObject* const*>(
        reinterpret_cast<const uint8_t*>(pcm) + ue58::OFF_PCM_PCOWNER);
    if (!pc) {
        pc = *reinterpret_cast<ue58::UObject* const*>(crewBytes + ue58::OFF_PAWN_CONTROLLER);
    }
    if (!pc || !ue58::IsA(pc, "TJPlayerController")) return;

    // Respect staging check (ServerUnstick_Implementation rejects while bStaging == true)
    if (g_CachedGameState) {
        bool bStaging = (*(reinterpret_cast<const uint8_t*>(g_CachedGameState) + ue58::OFF_TJGS_BSTAGING)) != 0;
        if (bStaging) return;
    }

    // Do not auto-trigger while seated or climbing a ladder
    if (*reinterpret_cast<ue58::UObject* const*>(crewBytes + ue58::OFF_TJCREW_SEAT) != nullptr) return;
    if (*reinterpret_cast<ue58::UObject* const*>(crewBytes + ue58::OFF_TJCREW_CLIMBLADDER) != nullptr) return;

    ue58::UObject* root = *reinterpret_cast<ue58::UObject* const*>(crewBytes + ue58::OFF_ACTOR_ROOTCOMPONENT);
    if (!root) return;
    const auto* loc = reinterpret_cast<const ue58::FVector*>(
        reinterpret_cast<const uint8_t*>(root) + ue58::OFF_SCENE_REL_LOCATION);

    bool airborne = false;
    if (g_CachedPlane) {
        uint8_t flags0 = *(reinterpret_cast<const uint8_t*>(g_CachedPlane) + ue58::OFF_TJPLANE_FLAGS0);
        airborne = (flags0 & 0x01) != 0;
    }

    // Trigger well outside the aircraft/wings yet safely before Host kill bounds (-1560 / 7500 + 0.6s)
    bool outOfBounds = false;
    if (airborne) {
        outOfBounds = (loc->Z < -650.0) || (std::abs(loc->X) > 4500.0) || (std::abs(loc->Y) > 4500.0);
    } else {
        outOfBounds = (loc->Z < -600.0);
    }
    if (!outOfBounds) return;

    // Respect the Host's hardcoded 29s ServerUnstick cooldown
    ULONGLONG now = GetTickCount64();
    if (g_LastUnstickSentMs != 0 &&
        static_cast<double>(now - g_LastUnstickSentMs) < kServerUnstickCooldownSec * 1000.0) {
        return;
    }
    g_LastUnstickSentMs = now;

    ue58::ProcessEvent(pc, g_FnServerUnstick, nullptr);
    Log("[Rescue] Auto ServerUnstick RPC sent! airborne=%d pos=(%.0f, %.0f, %.0f)",
        airborne ? 1 : 0, loc->X, loc->Y, loc->Z);
}

void __fastcall Hook_DoUpdateCamera(ue58::UObject* pcm, float deltaTime) {
    g_InFlightCalls.fetch_add(1, std::memory_order_acquire);

    if (pcm && g_HasAppliedVtOffset) {
        auto* baseBytes = reinterpret_cast<uint8_t*>(pcm);
        auto* vtPov = reinterpret_cast<ue58::FMinimalViewInfo*>(baseBytes + ue58::OFF_PCM_VIEWTARGET_POV);
        vtPov->Location.X -= g_LastVtDx;
        vtPov->Location.Y -= g_LastVtDy;
        vtPov->Location.Z -= g_LastVtDz;
        g_HasAppliedVtOffset = false;
    }

    g_OrigDoUpdateCamera(pcm, deltaTime);

    // Sample MFD flight telemetry safely on the UE GameThread
    if (g_MfdVisible.load(std::memory_order_relaxed) ||
        g_CamMode.load(std::memory_order_relaxed) != MODE_FIRST_PERSON ||
        g_AutoRescue.load(std::memory_order_relaxed)) {
        SampleFlightTelemetry();
    }

    if (pcm) {
        auto* baseBytes = reinterpret_cast<uint8_t*>(pcm);
        ue58::UObject* target = *reinterpret_cast<ue58::UObject**>(baseBytes + ue58::OFF_PCM_VIEWTARGET_TARGET);
        bool isCharacter = target && (ue58::IsA(target, "TJCrew") || ue58::IsA(target, "Character"));

        if (isCharacter) {
            static ue58::UObject* s_loggedTarget = nullptr;
            if (s_loggedTarget != target) {
                s_loggedTarget = target;
                Log("Active ViewTarget: %s [%s]",
                    ue58::GetObjectName(target).c_str(),
                    ue58::GetClassName(target).c_str());
            }

            // Client-safe overboard auto-rescue (ServerUnstick RPC before Host kill-Z)
            if (ue58::IsA(target, "TJCrew")) {
                CheckAndTriggerClientRescue(pcm, target);
            }

            int mode = g_CamMode.load(std::memory_order_relaxed);
            bool tp  = (mode != MODE_FIRST_PERSON);
            bool piloting = IsPilotingPlane(target);

            if (piloting != g_LastPiloting) {
                g_LastPiloting = piloting;
                g_CurrentArmFrac = 1.0;
                g_NeedStateRefresh.store(true, std::memory_order_relaxed);
                Log("Pilot seat state changed -> %s (3rdPerson=%s)",
                    piloting ? "PILOTING (Plane Camera)" : "ON FOOT (Character Camera)",
                    tp ? "ON" : "OFF");
            }

            if (target != g_LastPawn) {
                if (g_LastPawn) ApplyPawnState(g_LastPawn, false);
                g_LastPawn = target;
                g_SavedRotFlags = false;
                g_CurrentArmFrac = 1.0;
                if (tp) g_NeedStateRefresh.store(true, std::memory_order_relaxed);
            }

            if (g_NeedStateRefresh.exchange(false, std::memory_order_acq_rel)) {
                ApplyPawnState(target, tp);
            }

            // Unlock +/-125 deg seated yaw clamp ONLY while in Airplane 3rd-Person
            SetPilotYawUnlock(tp && piloting);

            if (tp) {
                if (!piloting) {
                    ApplyPawnRotationMode(target, true);
                }
                SetCrewFPMaterialCutout(target, false);

                auto* cachePov = reinterpret_cast<ue58::FMinimalViewInfo*>(baseBytes + ue58::OFF_PCM_CAMCACHE_POV);
                auto* vtPov    = reinterpret_cast<ue58::FMinimalViewInfo*>(baseBytes + ue58::OFF_PCM_VIEWTARGET_POV);

                // Always use vtPov->Location as the clean base (cachePov can still hold last frame's targetLoc!)
                const ue58::FVector origLoc = vtPov->Location;

                const double pitchRad = vtPov->Rotation.Pitch * (kPi / 180.0);
                const double yawRad   = vtPov->Rotation.Yaw   * (kPi / 180.0);

                const double cp = std::cos(pitchRad);
                const double sp = std::sin(pitchRad);
                const double cy = std::cos(yawRad);
                const double sy = std::sin(yawRad);

                double dx = 0.0, dy = 0.0, dz = 0.0;

                if (piloting) {
                    const double dist   = (mode == MODE_THIRD_NEAR) ? static_cast<double>(g_PlaneNearDistance) : static_cast<double>(g_PlaneFarDistance);
                    const double height = (mode == MODE_THIRD_NEAR) ? static_cast<double>(g_PlaneNearHeight)   : static_cast<double>(g_PlaneFarHeight);

                    ue58::FVector pivot = GetPlaneCenter();
                    ue58::FVector targetLoc{
                        pivot.X - (cp * cy) * dist,
                        pivot.Y - (cp * sy) * dist,
                        pivot.Z - (sp * dist) + height
                    };
                    dx = targetLoc.X - origLoc.X;
                    dy = targetLoc.Y - origLoc.Y;
                    dz = targetLoc.Z - origLoc.Z;
                } else {
                    const double dist   = (mode == MODE_THIRD_NEAR) ? static_cast<double>(g_NearDistance) : static_cast<double>(g_FarDistance);
                    const double height = (mode == MODE_THIRD_NEAR) ? static_cast<double>(g_NearHeight)   : static_cast<double>(g_FarHeight);

                    const double fullDx = -(cp * cy) * dist;
                    const double fullDy = -(cp * sy) * dist;
                    const double fullDz = (-sp * dist) + height;

                    ue58::FVector end{ origLoc.X + fullDx, origLoc.Y + fullDy, origLoc.Z + fullDz };
                    double targetFrac = ComputeCollisionFraction(target, origLoc, end);

                    if (targetFrac < g_CurrentArmFrac) {
                        g_CurrentArmFrac = targetFrac;
                    } else {
                        double dt = std::clamp(static_cast<double>(deltaTime), 0.001, 0.05);
                        double alpha = std::min(1.0, dt * 8.0);
                        g_CurrentArmFrac += (targetFrac - g_CurrentArmFrac) * alpha;
                    }

                    dx = fullDx * g_CurrentArmFrac;
                    dy = fullDy * g_CurrentArmFrac;
                    dz = fullDz * g_CurrentArmFrac;
                }

                ue58::FVector finalLoc{ origLoc.X + dx, origLoc.Y + dy, origLoc.Z + dz };
                vtPov->Location    = finalLoc;
                cachePov->Location = finalLoc;

                g_LastVtDx = dx;
                g_LastVtDy = dy;
                g_LastVtDz = dz;
                g_HasAppliedVtOffset = true;
            }
        }
    }

    g_InFlightCalls.fetch_sub(1, std::memory_order_release);
}

bool InstallVTableHook() {
    uintptr_t base = ue58::GetImageBase();
    void** vtable = reinterpret_cast<void**>(base + ue58::RVA_PCM_VTABLE);
    void** slot = &vtable[ue58::VTABLE_IDX_DOUPDATECAMERA];

    DWORD oldProtect = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &oldProtect)) {
        Log("ERROR: VirtualProtect failed (err=%lu)", GetLastError());
        return false;
    }

    g_OrigDoUpdateCamera = reinterpret_cast<FnDoUpdateCamera>(*slot);
    *slot = reinterpret_cast<void*>(&Hook_DoUpdateCamera);
    g_PcmVTableSlot = slot;

    DWORD tmp = 0;
    VirtualProtect(slot, sizeof(void*), oldProtect, &tmp);
    return true;
}

void RemoveVTableHook() {
    if (g_PcmVTableSlot && g_OrigDoUpdateCamera) {
        DWORD oldProtect = 0;
        if (VirtualProtect(g_PcmVTableSlot, sizeof(void*), PAGE_READWRITE, &oldProtect)) {
            *g_PcmVTableSlot = reinterpret_cast<void*>(g_OrigDoUpdateCamera);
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
    Log("=== APBUMod Injected! Base=0x%llX ===",
        static_cast<unsigned long long>(ue58::GetImageBase()));

    LoadConfig();

    g_FnSetOwnerNoSee      = ue58::FindFunction("PrimitiveComponent", "SetOwnerNoSee");
    g_FnLineTraceSingle    = ue58::FindFunction("KismetSystemLibrary", "LineTraceSingle");
    g_FnSetScalarParam     = ue58::FindFunction("MaterialInstanceDynamic", "SetScalarParameterValue");
    g_FnServerUnstick      = ue58::FindFunction("TJPlayerController", "ServerUnstick");
    g_FnGetCurrentLanguage = ue58::FindFunction("KismetInternationalizationLibrary", "GetCurrentLanguage");
    g_KslDefaultObject     = ue58::FindObjectByName("Default__KismetSystemLibrary");
    g_KilDefaultObject     = ue58::FindObjectByName("Default__KismetInternationalizationLibrary");
    Log("ServerUnstick=0x%p GetCurrentLanguage=0x%p (AutoRescue=%s)",
        g_FnServerUnstick, g_FnGetCurrentLanguage, g_AutoRescue.load() ? "ON" : "OFF");

    if (!InstallVTableHook()) {
        if (g_LogFile) { fclose(g_LogFile); g_LogFile = nullptr; }
        FreeLibraryAndExitThread(g_hModule, 0);
        return 0;
    }

    dx12_overlay::Initialize([]() {
        mfd::RenderOverlay(g_MfdVisible.load(std::memory_order_relaxed));
    }, &Log);

    HANDLE hUnloadEvent = CreateEventW(nullptr, TRUE, FALSE, kUnloadEventName);
    if (hUnloadEvent) ResetEvent(hUnloadEvent);

    // Lightweight dynamic XInput loader (no extra link library required)
    struct XInputGamepadRaw {
        uint16_t wButtons;
        uint8_t  bLeftTrigger;
        uint8_t  bRightTrigger;
        int16_t  sThumbLX;
        int16_t  sThumbLY;
        int16_t  sThumbRX;
        int16_t  sThumbRY;
    };
    struct XInputStateRaw {
        uint32_t         dwPacketNumber;
        XInputGamepadRaw Gamepad;
    };
    using FnXInputGetState = DWORD(WINAPI*)(DWORD, XInputStateRaw*);
    constexpr uint16_t kPadDpadUp   = 0x0001; // XINPUT_GAMEPAD_DPAD_UP   -> F1 (Camera)
    constexpr uint16_t kPadDpadDown = 0x0002; // XINPUT_GAMEPAD_DPAD_DOWN -> F6 (Auto-Rescue)

    HMODULE hXInput = LoadLibraryW(L"xinput1_4.dll");
    if (!hXInput) hXInput = LoadLibraryW(L"xinput1_3.dll");
    if (!hXInput) hXInput = LoadLibraryW(L"xinput9_1_0.dll");
    auto fnXInputGetState = hXInput
        ? reinterpret_cast<FnXInputGetState>(GetProcAddress(hXInput, "XInputGetState"))
        : nullptr;

    Log("Ready! [F1 / D-Pad Up]=Camera (1st/3rd) | [F6 / D-Pad Down]=Auto-Rescue (XInput=%s)",
        fnXInputGetState ? "OK" : "OFF");

    bool prevCamBtn    = false;
    bool prevRescueBtn = false;
    while (g_Running.load(std::memory_order_relaxed)) {
        if (hUnloadEvent && WaitForSingleObject(hUnloadEvent, 0) == WAIT_OBJECT_0) {
            Log("Unload signal received.");
            break;
        }

        bool padDpadUp   = false;
        bool padDpadDown = false;
        if (fnXInputGetState) {
            for (DWORD i = 0; i < 4; ++i) {
                XInputStateRaw st{};
                if (fnXInputGetState(i, &st) == ERROR_SUCCESS) {
                    if (st.Gamepad.wButtons & kPadDpadUp)   padDpadUp = true;
                    if (st.Gamepad.wButtons & kPadDpadDown) padDpadDown = true;
                }
            }
        }

        bool camBtn = ((GetAsyncKeyState(VK_F1) & 0x8000) != 0) || padDpadUp;
        if (camBtn && !prevCamBtn) {
            int nextMode = (g_CamMode.load() + 1) % 3;
            g_CamMode.store(nextMode);
            g_NeedStateRefresh.store(true);
            const char* label = (nextMode == MODE_THIRD_NEAR) ? "Third-Person (NEAR)"
                              : (nextMode == MODE_THIRD_FAR)  ? "Third-Person (FAR)"
                                                              : "First-Person";
            Log("%s -> %s", padDpadUp ? "Gamepad D-Pad Up" : "F1", label);
        }
        prevCamBtn = camBtn;

        bool rescueBtn = ((GetAsyncKeyState(VK_F6) & 0x8000) != 0) || padDpadDown;
        if (rescueBtn && !prevRescueBtn) {
            bool next = !g_AutoRescue.load();
            g_AutoRescue.store(next);
            Log("Auto-Rescue (%s): %s", padDpadDown ? "Gamepad D-Pad Down" : "F6", next ? "ON" : "OFF");
        }
        prevRescueBtn = rescueBtn;

        Sleep(16);
    }

    if (hXInput) {
        FreeLibrary(hXInput);
        hXInput = nullptr;
    }

    // Restore first-person state cleanly before unhooking
    if (g_CamMode.load() != MODE_FIRST_PERSON) {
        g_CamMode.store(MODE_FIRST_PERSON);
        g_NeedStateRefresh.store(true);
        Sleep(60);
    }
    SetPilotYawUnlock(false);
    SetHeadVisible(g_LastPawn, false);
    if (g_LastPawn) SetCrewFPMaterialCutout(g_LastPawn, true);

    dx12_overlay::Shutdown();
    RemoveVTableHook();

    if (hUnloadEvent) CloseHandle(hUnloadEvent);

    Log("=== APBUMod Unloaded Cleanly ===");
    if (g_LogFile) {
        fclose(g_LogFile);
        g_LogFile = nullptr;
    }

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
