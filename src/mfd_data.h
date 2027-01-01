#pragma once

#include <cstdint>
#include <mutex>
#include <vector>

namespace mfd {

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
    float X          = 0.0f;
    float Y          = 0.0f;
    float Alt        = 0.0f;
    float Heading    = 0.0f;
    float APHeading  = 0.0f;
    float APAltitude = 0.0f;
    float Pitch      = 0.0f;
    float Roll       = 0.0f;
    float Speed      = 0.0f;
    float VS         = 0.0f;
    float Throttle   = 0.0f;
    float Fuel       = 1.0f;
    float Hull       = 100.0f;
    float Turb       = 0.0f;
    float GLoad      = 1.0f;
    float IceL       = 0.0f;
    float IceR       = 0.0f;
    float YokeX      = 0.0f;
    float YokeY      = 0.0f;
    float DestX      = 20000.0f;
    uint8_t Weather  = 0;
    float WeatherPower = 0.0f;
    float OffRoute   = 0.0f;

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

    // From TJPlane threat radar
    uint8_t ThreatKind = 0;
    double  ThreatPosX = 0.0;
    double  ThreatPosY = 0.0;
    double  ThreatPosZ = 0.0;

    // From TJGameState->Active (FTJContract)
    float DistanceKm = 20.0f;
    float RidgeX     = 0.0f;
    float RidgeAlt   = 0.0f;
    std::vector<WeatherCell> Cells;
    std::vector<Waypoint>    Waypoints;

    // Client Auto-Rescue & HUD status (F1 camera, F6 auto-rescue, auto-detected language)
    int   CamMode           = 0;     // 0=1st, 1=3rd Near, 2=3rd Far
    bool  AutoRescueOn      = true;
    float RescueCooldownSec = 0.0f;
    bool  IsChinese         = false;
};

class TelemetryStore {
public:
    static TelemetryStore& Get() {
        static TelemetryStore inst;
        return inst;
    }

    void Update(const FlightTelemetry& snap) {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Data = snap;
    }

    FlightTelemetry Snapshot() const {
        std::lock_guard<std::mutex> lock(m_Mutex);
        return m_Data;
    }

private:
    mutable std::mutex m_Mutex;
    FlightTelemetry    m_Data;
};

} // namespace mfd
