#pragma once

#include <atomic>
#include <cstdint>

namespace mods {

class EconomyMod {
public:
    static EconomyMod& Get();

    // Thread-safe request from InputManager (F8 / D-Pad Right)
    void RequestAddCash(int32_t amount, const char* sourceTag);

    // Called on UE GameThread every frame while in gameplay
    void Tick();

private:
    EconomyMod() = default;

    std::atomic<int32_t> m_PendingDelta{0};
};

} // namespace mods
