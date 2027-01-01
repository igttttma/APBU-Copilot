#pragma once

#include <cstdint>
#include <mutex>
#include <vector>

namespace core {

enum class CamMode : int {
    FirstPerson = 0,
    ThirdNear   = 1,
    ThirdFar    = 2,
};

struct WeatherCell {
    float   X;
    float   Y;
    float   R;
    uint8_t Type;
    float   Power;
};

struct Waypoint {
    double X;
    double Y;
};

struct FlightTelemetry {
    bool    Valid = false;
    uint8_t Phase = 0;

    // From TJPlane->F (FTJFlight, 104 bytes)
    float   X            = 0.0f;
    float   Y            = 0.0f;
    float   Alt          = 0.0f;
    float   Heading      = 0.0f;
    float   APHeading    = 0.0f;
    float   APAltitude   = 0.0f;
    float   Pitch        = 0.0f;
    float   Roll         = 0.0f;
    float   Speed        = 0.0f;
    float   VS           = 0.0f;
    float   Throttle     = 0.0f;
    float   Fuel         = 1.0f;
    float   Hull         = 100.0f;
    float   Turb         = 0.0f;
    float   GLoad        = 0.0f;
    float   IceL         = 0.0f;
    float   IceR         = 0.0f;
    float   YokeX        = 0.0f;
    float   YokeY        = 0.0f;
    float   DestX        = 20000.0f;
    uint8_t Weather      = 0;
    float   WeatherPower = 0.0f;
    float   OffRoute     = 0.0f;

    bool bAirborne = false;
    bool bGear     = true;
    bool bFlaps    = false;
    bool bAP       = false;
    bool bBelt     = false;
    bool bPower    = true;
    bool bEng0     = true;
    bool bEng1     = true;
    bool bStall    = false;
    bool bCrashed  = false;
    bool bLanded   = false;
    bool bDoorOpen = false;
    bool bBoost    = false;
    bool bGpws     = false;

    // Threat radar
    uint8_t ThreatKind = 0;
    double  ThreatPosX = 0.0;
    double  ThreatPosY = 0.0;
    double  ThreatPosZ = 0.0;

    // Contract route & weather
    float DistanceKm = 20.0f;
    float RidgeX     = 0.0f;
    float RidgeAlt   = 0.0f;
    std::vector<WeatherCell> Cells;
    std::vector<Waypoint>    Waypoints;
};

struct ModRuntimeState {
    bool    InGameplay        = false;
    bool    IsHost            = false;
    int32_t Money             = 0;
    CamMode CameraMode        = CamMode::FirstPerson;
    bool    IsPiloting        = false;
    bool    AutoRescueOn      = true;
    float   RescueCooldownSec = 0.0f;
    bool    IsChinese         = false;
};

// Unified GameThread -> RenderThread state snapshot
struct FrameSnapshot {
    FlightTelemetry Telemetry;
    ModRuntimeState Runtime;
};

// Single thread-safe communication bus between mod subsystems (GameThread)
// and the overlay renderer (D3D12 RenderThread).
class ModStateBus {
public:
    static ModStateBus& Get() {
        static ModStateBus inst;
        return inst;
    }

    void PublishTelemetry(const FlightTelemetry& telemetry) {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Snapshot.Telemetry = telemetry;
    }

    void PublishInGameplay(bool inGameplay) {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Snapshot.Runtime.InGameplay = inGameplay;
    }

    void PublishLanguage(bool isChinese) {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Snapshot.Runtime.IsChinese = isChinese;
    }

    void PublishCamera(CamMode mode, bool isPiloting) {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Snapshot.Runtime.CameraMode = mode;
        m_Snapshot.Runtime.IsPiloting = isPiloting;
    }

    void PublishRescue(bool enabled, float cooldownSec) {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Snapshot.Runtime.AutoRescueOn      = enabled;
        m_Snapshot.Runtime.RescueCooldownSec = cooldownSec;
    }

    void PublishEconomy(bool isHost, int32_t money) {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Snapshot.Runtime.IsHost = isHost;
        m_Snapshot.Runtime.Money  = money;
    }

    FrameSnapshot Snapshot() const {
        std::lock_guard<std::mutex> lock(m_Mutex);
        return m_Snapshot;
    }

private:
    mutable std::mutex m_Mutex;
    FrameSnapshot      m_Snapshot;
};

} // namespace core
