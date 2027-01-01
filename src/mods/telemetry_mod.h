#pragma once

#include "core/ue58.h"

namespace mods {

class TelemetryMod {
public:
    static TelemetryMod& Get();

    void Init();
    // Called on UE GameThread every frame
    void Tick();
    // Clears cached world actors (call on level travel / ViewTarget swap)
    void InvalidateCache();

    ue58::UObject* GetCachedGameState() const { return m_CachedGameState; }
    ue58::UObject* GetCachedPlane() const     { return m_CachedPlane; }
    ue58::FVector  GetPlaneCenter() const;

private:
    TelemetryMod() = default;
    void PollLanguage();

    ue58::UObject* m_CachedGameState      = nullptr;
    ue58::UObject* m_CachedPlane          = nullptr;
    ue58::UObject* m_FnGetCurrentLanguage = nullptr;
    ue58::UObject* m_KilDefaultObject     = nullptr;
    int            m_ScanTick             = 0;
    int            m_LangTick             = 0;
    std::string    m_LastLangCode;
};

} // namespace mods
