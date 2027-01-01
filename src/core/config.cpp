#include "core/config.h"
#include "core/log.h"

#include <Windows.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <share.h>
#include <string>

namespace core {

namespace {
ModConfig g_Config;

std::string GetConfigPath() {
    char buf[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableA("LOCALAPPDATA", buf, MAX_PATH);
    std::string dir = (n > 0 && n < MAX_PATH) ? (std::string(buf) + "\\APBUCopilot") : ".";
    CreateDirectoryA(dir.c_str(), nullptr);
    return dir + "\\config.ini";
}
} // namespace

ModConfig& GetConfig() {
    return g_Config;
}

void SaveConfig() {
    std::string path = GetConfigPath();
    FILE* f = _fsopen(path.c_str(), "w", _SH_DENYNO);
    if (!f) return;
    fprintf(f, "[Presets]\n");
    fprintf(f, "NearDistance=%.1f\n",      g_Config.NearDistance);
    fprintf(f, "NearHeight=%.1f\n",        g_Config.NearHeight);
    fprintf(f, "FarDistance=%.1f\n",       g_Config.FarDistance);
    fprintf(f, "FarHeight=%.1f\n",         g_Config.FarHeight);
    fprintf(f, "PlaneNearDistance=%.1f\n", g_Config.PlaneNearDistance);
    fprintf(f, "PlaneNearHeight=%.1f\n",   g_Config.PlaneNearHeight);
    fprintf(f, "PlaneFarDistance=%.1f\n",  g_Config.PlaneFarDistance);
    fprintf(f, "PlaneFarHeight=%.1f\n",    g_Config.PlaneFarHeight);
    fprintf(f, "AutoRescue=%d\n",          g_Config.AutoRescue ? 1 : 0);
    fclose(f);
}

void LoadConfig() {
    std::string path = GetConfigPath();
    FILE* f = _fsopen(path.c_str(), "r", _SH_DENYNO);
    if (!f) {
        SaveConfig();
        Log("Created default config at %s", path.c_str());
        return;
    }
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        std::string key(line);
        std::string val(eq + 1);
        auto trim = [](std::string& s) {
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
            size_t i = 0;
            while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
            s.erase(0, i);
        };
        trim(key);
        trim(val);
        if (key == "NearDistance")           g_Config.NearDistance      = std::clamp(static_cast<float>(atof(val.c_str())), 60.0f, 600.0f);
        else if (key == "NearHeight")        g_Config.NearHeight        = std::clamp(static_cast<float>(atof(val.c_str())), -80.0f, 160.0f);
        else if (key == "FarDistance")       g_Config.FarDistance       = std::clamp(static_cast<float>(atof(val.c_str())), 60.0f, 600.0f);
        else if (key == "FarHeight")         g_Config.FarHeight         = std::clamp(static_cast<float>(atof(val.c_str())), -80.0f, 160.0f);
        else if (key == "PlaneNearDistance") g_Config.PlaneNearDistance = std::clamp(static_cast<float>(atof(val.c_str())), 800.0f, 8000.0f);
        else if (key == "PlaneNearHeight")   g_Config.PlaneNearHeight   = std::clamp(static_cast<float>(atof(val.c_str())), -500.0f, 2000.0f);
        else if (key == "PlaneFarDistance")  g_Config.PlaneFarDistance  = std::clamp(static_cast<float>(atof(val.c_str())), 800.0f, 10000.0f);
        else if (key == "PlaneFarHeight")    g_Config.PlaneFarHeight    = std::clamp(static_cast<float>(atof(val.c_str())), -500.0f, 2500.0f);
        else if (key == "AutoRescue")        g_Config.AutoRescue        = (atoi(val.c_str()) != 0);
    }
    fclose(f);
    Log("Loaded presets: Char=(%.0f/%.0f) Plane=(%.0f/%.0f) AutoRescue=%d",
        g_Config.NearDistance, g_Config.FarDistance,
        g_Config.PlaneNearDistance, g_Config.PlaneFarDistance,
        g_Config.AutoRescue ? 1 : 0);
}

} // namespace core
