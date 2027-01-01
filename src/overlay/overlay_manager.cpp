#include "overlay/overlay_manager.h"
#include "overlay/dx12_overlay.h"
#include "core/log.h"

#include <algorithm>
#include "imgui.h"

namespace overlay {

namespace {
constexpr float kRefHeight = 960.0f;
} // namespace

OverlayManager& OverlayManager::Get() {
    static OverlayManager inst;
    return inst;
}

void OverlayManager::RegisterWidget(WidgetRenderFn fn) {
    m_Widgets.push_back(std::move(fn));
}

bool OverlayManager::Initialize() {
    return dx12_overlay::Initialize([this]() {
        RenderFrame();
    }, &core::Log);
}

void OverlayManager::Shutdown() {
    dx12_overlay::Shutdown();
    m_Widgets.clear();
}

void OverlayManager::RenderFrame() {
    const core::FrameSnapshot snap = core::ModStateBus::Get().Snapshot();
    if (!snap.Runtime.InGameplay || !snap.Telemetry.Valid) return;

    ImGuiIO& io = ImGui::GetIO();
    const float screenW = io.DisplaySize.x;
    const float screenH = io.DisplaySize.y;
    if (screenW < 400.0f || screenH < 300.0f) return;

    const float S         = std::clamp(screenH / kRefHeight, 0.55f, 2.5f);
    const float safeW     = std::min(screenW, screenH * (16.0f / 9.0f));
    const float safeLeft  = (screenW - safeW) * 0.5f;
    const float safeRight = safeLeft + safeW;

    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(screenW, screenH), ImGuiCond_Always);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration |
                             ImGuiWindowFlags_NoInputs |
                             ImGuiWindowFlags_NoBackground |
                             ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoFocusOnAppearing;

    if (ImGui::Begin("##APBU_UNIFIED_OVERLAY", nullptr, flags)) {
        // Dynamic crisp rasterization at calibrated native prompt size (21px @ 960p)
        ImGui::PushFont(nullptr, 21.0f * S);

        RenderContext ctx{};
        ctx.DrawList  = ImGui::GetWindowDrawList();
        ctx.ScreenW   = screenW;
        ctx.ScreenH   = screenH;
        ctx.Scale     = S;
        ctx.SafeLeft  = safeLeft;
        ctx.SafeRight = safeRight;

        for (const auto& widget : m_Widgets) {
            widget(ctx, snap);
        }

        ImGui::PopFont();
    }
    ImGui::End();
}

} // namespace overlay
