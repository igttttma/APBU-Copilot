#pragma once

#include <Windows.h>
#include <cstdint>
#include <functional>

namespace mods {

struct InputCallbacks {
    std::function<void(const char* source)> OnCameraCycle;
    std::function<void(const char* source)> OnRescueToggle;
    std::function<void(const char* source)> OnAddCash;
};

class InputManager {
public:
    void Init();
    void Poll(const InputCallbacks& cb);
    void Shutdown();

private:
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

    HMODULE          m_XInputMod     = nullptr;
    FnXInputGetState m_XInputGetState = nullptr;
    bool             m_PrevCamBtn    = false;
    bool             m_PrevRescueBtn = false;
    bool             m_PrevCashBtn   = false;
};

} // namespace mods
