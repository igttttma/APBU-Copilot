#pragma once

namespace core {

struct ModConfig {
    float NearDistance      = 150.0f;
    float NearHeight        = 20.0f;
    float FarDistance       = 260.0f;
    float FarHeight         = 35.0f;
    float PlaneNearDistance = 2400.0f;
    float PlaneNearHeight   = 360.0f;
    float PlaneFarDistance  = 3800.0f;
    float PlaneFarHeight    = 560.0f;
    bool  AutoRescue        = true;
};

ModConfig& GetConfig();
void LoadConfig();
void SaveConfig();

} // namespace core
