#include "mods/telemetry_mod.h"
#include "core/log.h"
#include "core/state_bus.h"

#include <cstring>

namespace mods {

namespace {
struct TArrayRaw {
    void*   Data;
    int32_t Num;
    int32_t Max;
};
} // namespace

TelemetryMod& TelemetryMod::Get() {
    static TelemetryMod inst;
    return inst;
}

void TelemetryMod::Init() {
    m_FnGetCurrentLanguage = ue58::FindFunction("KismetInternationalizationLibrary", "GetCurrentLanguage");
    m_KilDefaultObject     = ue58::FindObjectByName("Default__KismetInternationalizationLibrary");
    core::Log("[Telemetry] GetCurrentLanguage=0x%p", m_FnGetCurrentLanguage);
}

void TelemetryMod::InvalidateCache() {
    m_CachedGameState = nullptr;
    m_CachedPlane     = nullptr;
    m_ScanTick        = 30;
}

void TelemetryMod::PollLanguage() {
    if (!m_KilDefaultObject || !m_FnGetCurrentLanguage) return;
    if (m_LangTick++ % 180 != 0) return;

    struct FStringRaw {
        wchar_t* Data;
        int32_t  Num;
        int32_t  Max;
    };
    struct {
        FStringRaw ReturnValue;
    } params{{nullptr, 0, 0}};

    ue58::ProcessEvent(m_KilDefaultObject, m_FnGetCurrentLanguage, &params);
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
        core::ModStateBus::Get().PublishLanguage(isZh);
        if (code != m_LastLangCode) {
            m_LastLangCode = code;
            core::Log("[Telemetry] Game language '%s' -> HUD=%s", code.c_str(), isZh ? "ZH" : "EN");
        }
    }
}

void TelemetryMod::Tick() {
    PollLanguage();

    if (!m_CachedGameState || !m_CachedPlane || (++m_ScanTick >= 30)) {
        m_ScanTick = 0;
        ue58::UObject* foundGs = nullptr;
        ue58::ForEachObject([&](ue58::UObject* obj) {
            if (!obj->ClassPrivate) return;
            if ((obj->ObjectFlags & 0x00C00000) != 0) return;
            if (ue58::GetClassName(obj) == "TJGameState") {
                std::string n = ue58::GetObjectName(obj);
                if (n.rfind("Default__", 0) != 0) foundGs = obj;
            }
        });
        m_CachedGameState = foundGs;
        ue58::UObject* gsPlane = nullptr;
        if (foundGs) {
            gsPlane = *reinterpret_cast<ue58::UObject**>(
                reinterpret_cast<uint8_t*>(foundGs) + ue58::O().OffTjGsPlane);
            if (gsPlane && !ue58::IsObjectAlive(gsPlane)) {
                gsPlane = nullptr;
            }
        }
        m_CachedPlane = gsPlane;
    }

    core::FlightTelemetry t{};
    // Only valid when inside an actual gameplay session (TJGameState + its Plane exist; ignores Main Menu's MenuPlane)
    if (!m_CachedGameState || !m_CachedPlane ||
        (m_CachedGameState->ObjectFlags & 0x00C00000) != 0 ||
        (m_CachedPlane->ObjectFlags & 0x00C00000) != 0) {
        m_CachedGameState = nullptr;
        m_CachedPlane     = nullptr;
        core::ModStateBus::Get().PublishTelemetry(t);
        return;
    }

    t.Valid = true;
    const uint8_t* pBytes = reinterpret_cast<const uint8_t*>(m_CachedPlane);
    const uint8_t* f      = pBytes + ue58::O().OffTjPlaneFlight;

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

    t.ThreatKind = *(pBytes + ue58::O().OffTjPlaneThreatKind);
    if (t.ThreatKind != 0) {
        auto* tp = reinterpret_cast<const ue58::FVector*>(pBytes + ue58::O().OffTjPlaneThreatPos);
        t.ThreatPosX = tp->X;
        t.ThreatPosY = tp->Y;
        t.ThreatPosZ = tp->Z;
    }

    if (m_CachedGameState) {
        const uint8_t* gsBytes = reinterpret_cast<const uint8_t*>(m_CachedGameState);
        t.Phase = *(gsBytes + ue58::O().OffTjGsPhase);
        const uint8_t* act = gsBytes + ue58::O().OffTjGsActive;
        std::memcpy(&t.DistanceKm, act + 0x04, sizeof(float));
        std::memcpy(&t.RidgeX,     act + 0x14, sizeof(float));
        std::memcpy(&t.RidgeAlt,   act + 0x18, sizeof(float));

        auto* cellsArr = reinterpret_cast<const TArrayRaw*>(act + 0x28);
        if (cellsArr->Data && cellsArr->Num > 0 && cellsArr->Num <= 64) {
            auto* raw = reinterpret_cast<const uint8_t*>(cellsArr->Data);
            t.Cells.reserve(cellsArr->Num);
            for (int32_t i = 0; i < cellsArr->Num; ++i) {
                core::WeatherCell c{};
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

    core::ModStateBus::Get().PublishTelemetry(t);
}

ue58::FVector TelemetryMod::GetPlaneCenter() const {
    ue58::FVector center{0.0, 0.0, 160.0};
    if (m_CachedPlane) {
        auto* pBytes = reinterpret_cast<const uint8_t*>(m_CachedPlane);
        ue58::UObject* root = *reinterpret_cast<ue58::UObject* const*>(pBytes + ue58::O().OffActorRootComponent);
        if (root) {
            auto* loc = reinterpret_cast<const ue58::FVector*>(
                reinterpret_cast<const uint8_t*>(root) + ue58::O().OffSceneRelLocation);
            center.X = loc->X;
            center.Y = loc->Y;
            center.Z = loc->Z + 160.0;
        }
    }
    return center;
}

} // namespace mods
