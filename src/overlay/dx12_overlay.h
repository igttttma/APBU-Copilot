#pragma once

#include <functional>

namespace dx12_overlay {

using RenderCallback = std::function<void()>;
using LogCallback    = void(*)(const char* fmt, ...);

bool Initialize(RenderCallback renderCb, LogCallback logCb);
void Shutdown();

} // namespace dx12_overlay
