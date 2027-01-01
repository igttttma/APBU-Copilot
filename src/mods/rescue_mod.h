#pragma once

#include "core/ue58.h"
#include <atomic>

namespace mods {

class RescueMod {
public:
    static RescueMod& Get();

    void Init();
    void Toggle(const char* sourceTag);
    bool IsEnabled() const { return m_Enabled.load(std::memory_order_relaxed); }

    // Called on UE GameThread every frame
    void Tick(ue58::UObject* pcm, ue58::UObject* crew);

private:
    RescueMod() = default;
    float ComputeCooldownSec() const;

    std::atomic<bool> m_Enabled{true};
    ue58::UObject*    m_FnServerUnstick   = nullptr;
    ULONGLONG         m_LastUnstickSentMs = 0;
};

} // namespace mods
