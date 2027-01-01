#pragma once

#include "core/state_bus.h"
#include <functional>
#include <vector>

struct ImDrawList;

namespace overlay {

// Unified layout & scaling context passed to every registered overlay layer/widget
struct RenderContext {
    ImDrawList* DrawList  = nullptr;
    float       ScreenW   = 0.0f;
    float       ScreenH   = 0.0f;
    float       Scale     = 1.0f; // 1.0 at 960p baseline
    float       SafeLeft  = 0.0f; // Center 16:9 ultrawide safe-zone left
    float       SafeRight = 0.0f; // Center 16:9 ultrawide safe-zone right
};

using WidgetRenderFn = std::function<void(const RenderContext& ctx, const core::FrameSnapshot& snap)>;

// Unified UI Overlay Manager: owns the DX12/ImGui lifecycle, single-snapshot fetch
// from ModStateBus, proportional scaling, and widget dispatch.
class OverlayManager {
public:
    static OverlayManager& Get();

    void RegisterWidget(WidgetRenderFn fn);
    bool Initialize();
    void Shutdown();

private:
    OverlayManager() = default;
    void RenderFrame();

    std::vector<WidgetRenderFn> m_Widgets;
};

} // namespace overlay
