#include "mods/input_manager.h"
#include "core/log.h"

namespace mods {

namespace {
constexpr uint16_t kPadDpadUp   = 0x0001; // XINPUT_GAMEPAD_DPAD_UP   -> F1 (Camera)
constexpr uint16_t kPadDpadDown = 0x0002; // XINPUT_GAMEPAD_DPAD_DOWN -> F6 (Auto-Rescue)
} // namespace

void InputManager::Init() {
    m_XInputMod = LoadLibraryW(L"xinput1_4.dll");
    if (!m_XInputMod) m_XInputMod = LoadLibraryW(L"xinput1_3.dll");
    if (!m_XInputMod) m_XInputMod = LoadLibraryW(L"xinput9_1_0.dll");
    m_XInputGetState = m_XInputMod
        ? reinterpret_cast<FnXInputGetState>(GetProcAddress(m_XInputMod, "XInputGetState"))
        : nullptr;
    core::Log("[Input] Ready: [F1 / D-Pad Up]=Camera | [F6 / D-Pad Down]=Auto-Rescue (XInput=%s)",
              m_XInputGetState ? "OK" : "OFF");
}

void InputManager::Poll(const InputCallbacks& cb) {
    bool padDpadUp   = false;
    bool padDpadDown = false;

    if (m_XInputGetState) {
        for (DWORD i = 0; i < 4; ++i) {
            XInputStateRaw st{};
            if (m_XInputGetState(i, &st) == ERROR_SUCCESS) {
                if (st.Gamepad.wButtons & kPadDpadUp)   padDpadUp = true;
                if (st.Gamepad.wButtons & kPadDpadDown) padDpadDown = true;
            }
        }
    }

    bool camBtn = ((GetAsyncKeyState(VK_F1) & 0x8000) != 0) || padDpadUp;
    if (camBtn && !m_PrevCamBtn && cb.OnCameraCycle) {
        cb.OnCameraCycle(padDpadUp ? "Gamepad D-Pad Up" : "F1");
    }
    m_PrevCamBtn = camBtn;

    bool rescueBtn = ((GetAsyncKeyState(VK_F6) & 0x8000) != 0) || padDpadDown;
    if (rescueBtn && !m_PrevRescueBtn && cb.OnRescueToggle) {
        cb.OnRescueToggle(padDpadDown ? "Gamepad D-Pad Down" : "F6");
    }
    m_PrevRescueBtn = rescueBtn;
}

void InputManager::Shutdown() {
    if (m_XInputMod) {
        FreeLibrary(m_XInputMod);
        m_XInputMod = nullptr;
    }
    m_XInputGetState = nullptr;
}

} // namespace mods
