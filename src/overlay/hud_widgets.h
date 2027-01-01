#pragma once

#include "overlay/overlay_manager.h"

namespace overlay {

// Registers the Flight MFD cluster (bottom-left ND/IAS/Attitude/ALT-VS + bottom-right THR/Systems)
// and the Mod Status Bars ([F1] Camera + [F6] Auto-Rescue cooldown).
void RegisterDefaultHudWidgets(OverlayManager& mgr);

} // namespace overlay
