#include "mods/economy_mod.h"
#include "mods/telemetry_mod.h"
#include "core/log.h"
#include "core/state_bus.h"
#include "core/ue58.h"

#include <algorithm>

namespace mods {

EconomyMod& EconomyMod::Get() {
    static EconomyMod inst;
    return inst;
}

void EconomyMod::RequestAddCash(int32_t amount, const char* sourceTag) {
    // Only queue if currently in gameplay as Host/Solo
    auto snap = core::ModStateBus::Get().Snapshot();
    if (!snap.Runtime.InGameplay || !snap.Runtime.IsHost) {
        return; // Silently ignore when not Host/Solo
    }
    m_PendingDelta.fetch_add(amount, std::memory_order_relaxed);
    core::Log("[Economy] Queued cash %+d (%s)", amount, sourceTag);
}

void EconomyMod::Tick() {
    ue58::UObject* gs = TelemetryMod::Get().GetCachedGameState();
    if (!gs) {
        m_PendingDelta.store(0, std::memory_order_relaxed);
        core::ModStateBus::Get().PublishEconomy(false, 0);
        return;
    }

    auto* gsBytes = reinterpret_cast<uint8_t*>(gs);
    // AActor::Role (ENetRole::ROLE_Authority == 3) is true only on Solo / ListenServer Host
    const uint8_t role   = *(gsBytes + ue58::O().OffActorRole);
    const bool    isHost = (role == ue58::O().RoleAuthority);
    auto*         moneyP = reinterpret_cast<int32_t*>(gsBytes + ue58::O().OffTjGsMoney);

    int32_t delta = m_PendingDelta.exchange(0, std::memory_order_acq_rel);
    if (delta != 0 && isHost) {
        int64_t next = static_cast<int64_t>(*moneyP) + delta;
        *moneyP = static_cast<int32_t>(std::clamp<int64_t>(next, 0, 999999999));
        core::Log("[Economy] Cash updated -> $%d (%+d)", *moneyP, delta);
    }

    core::ModStateBus::Get().PublishEconomy(isHost, *moneyP);
}

} // namespace mods
