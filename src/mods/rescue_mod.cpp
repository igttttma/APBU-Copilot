#include "mods/rescue_mod.h"
#include "mods/telemetry_mod.h"
#include "core/config.h"
#include "core/log.h"
#include "core/state_bus.h"

#include <cmath>

namespace mods {

namespace {
constexpr double kServerUnstickCooldownSec = 29.0;
} // namespace

RescueMod& RescueMod::Get() {
    static RescueMod inst;
    return inst;
}

void RescueMod::Init() {
    m_Enabled.store(core::GetConfig().AutoRescue, std::memory_order_relaxed);
    m_FnServerUnstick = ue58::FindFunction("TJPlayerController", "ServerUnstick");
    core::ModStateBus::Get().PublishRescue(m_Enabled.load(), 0.0f);
    core::Log("[Rescue] ServerUnstick=0x%p (AutoRescue=%s)",
              m_FnServerUnstick, m_Enabled.load() ? "ON" : "OFF");
}

void RescueMod::Toggle(const char* sourceTag) {
    bool next = !m_Enabled.load(std::memory_order_relaxed);
    m_Enabled.store(next, std::memory_order_relaxed);
    core::ModStateBus::Get().PublishRescue(next, ComputeCooldownSec());
    core::Log("[Rescue] Auto-Rescue (%s): %s", sourceTag, next ? "ON" : "OFF");
}

float RescueMod::ComputeCooldownSec() const {
    if (m_LastUnstickSentMs == 0) return 0.0f;
    double elapsed = static_cast<double>(GetTickCount64() - m_LastUnstickSentMs) / 1000.0;
    return (elapsed < kServerUnstickCooldownSec)
         ? static_cast<float>(kServerUnstickCooldownSec - elapsed)
         : 0.0f;
}

void RescueMod::Tick(ue58::UObject* pcm, ue58::UObject* crew) {
    const bool enabled = m_Enabled.load(std::memory_order_relaxed);
    const float cdSec  = ComputeCooldownSec();
    core::ModStateBus::Get().PublishRescue(enabled, cdSec);

    if (!enabled || !pcm || !crew || !m_FnServerUnstick) return;
    if (!ue58::IsA(crew, "TJCrew")) return;

    auto* crewBytes = reinterpret_cast<const uint8_t*>(crew);
    if ((*(crewBytes + ue58::OFF_TJCREW_BLOST)) != 0) return;

    ue58::UObject* pc = *reinterpret_cast<ue58::UObject* const*>(
        reinterpret_cast<const uint8_t*>(pcm) + ue58::OFF_PCM_PCOWNER);
    if (!pc) {
        pc = *reinterpret_cast<ue58::UObject* const*>(crewBytes + ue58::OFF_PAWN_CONTROLLER);
    }
    if (!pc || !ue58::IsA(pc, "TJPlayerController")) return;

    ue58::UObject* gs = TelemetryMod::Get().GetCachedGameState();
    if (gs) {
        bool bStaging = (*(reinterpret_cast<const uint8_t*>(gs) + ue58::OFF_TJGS_BSTAGING)) != 0;
        if (bStaging) return;
    }

    // Never auto-trigger while seated or climbing a ladder
    if (*reinterpret_cast<ue58::UObject* const*>(crewBytes + ue58::OFF_TJCREW_SEAT) != nullptr) return;
    if (*reinterpret_cast<ue58::UObject* const*>(crewBytes + ue58::OFF_TJCREW_CLIMBLADDER) != nullptr) return;

    ue58::UObject* root = *reinterpret_cast<ue58::UObject* const*>(crewBytes + ue58::OFF_ACTOR_ROOTCOMPONENT);
    if (!root) return;
    const auto* loc = reinterpret_cast<const ue58::FVector*>(
        reinterpret_cast<const uint8_t*>(root) + ue58::OFF_SCENE_REL_LOCATION);

    bool airborne = false;
    ue58::UObject* plane = TelemetryMod::Get().GetCachedPlane();
    if (plane) {
        uint8_t flags0 = *(reinterpret_cast<const uint8_t*>(plane) + ue58::OFF_TJPLANE_FLAGS0);
        airborne = (flags0 & 0x01) != 0;
    }

    bool outOfBounds = airborne
        ? ((loc->Z < -650.0) || (std::abs(loc->X) > 4500.0) || (std::abs(loc->Y) > 4500.0))
        : (loc->Z < -600.0);
    if (!outOfBounds) return;

    if (cdSec > 0.0f) return;

    m_LastUnstickSentMs = GetTickCount64();
    ue58::ProcessEvent(pc, m_FnServerUnstick, nullptr);
    core::ModStateBus::Get().PublishRescue(enabled, static_cast<float>(kServerUnstickCooldownSec));
    core::Log("[Rescue] Auto ServerUnstick RPC sent! airborne=%d pos=(%.0f, %.0f, %.0f)",
              airborne ? 1 : 0, loc->X, loc->Y, loc->Z);
}

} // namespace mods
