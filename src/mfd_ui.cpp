#include "mfd_ui.h"
#include "mfd_data.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include "imgui.h"

namespace mfd {

namespace {

constexpr float kPi        = 3.14159265358979323846f;
constexpr float kRefHeight = 960.0f; // 1:1 visual baseline

inline ImU32 Col(int r, int g, int b, int a = 255) {
    return IM_COL32(r, g, b, a);
}

void DrawShadowText(ImDrawList* dl, ImVec2 pos, ImU32 color, const char* text, float S) {
    float off = std::max(1.0f, 1.2f * S);
    dl->AddText(ImVec2(pos.x + off, pos.y + off), Col(0, 0, 0, 210), text);
    dl->AddText(pos, color, text);
}

void DrawCenteredShadowText(ImDrawList* dl, ImVec2 center, ImU32 color, const char* text, float S) {
    ImVec2 sz = ImGui::CalcTextSize(text);
    DrawShadowText(dl, ImVec2(center.x - sz.x * 0.5f, center.y - sz.y * 0.5f), color, text, S);
}

// Smooth anti-aliased MSFS arc gauge
void DrawArcGauge(ImDrawList* dl, ImVec2 center, float radius, float frac,
                  const char* label, const char* valueStr, const char* unitStr,
                  ImU32 arcCol, float S, ImU32 warnCol = 0, float warnStart = 0.85f) {
    frac = std::clamp(frac, 0.0f, 1.0f);

    const float aStart = 150.0f * (kPi / 180.0f);
    const float aSpan  = 240.0f * (kPi / 180.0f);
    const float aEnd   = aStart + aSpan;

    dl->AddCircleFilled(center, radius + 5.0f * S, Col(8, 12, 20, 175), 48);
    dl->AddCircle(center, radius + 5.0f * S, Col(140, 180, 225, 85), 48, 1.0f * S);

    dl->PathArcTo(center, radius, aStart, aEnd, 36);
    dl->PathStroke(Col(255, 255, 255, 70), 0, 5.5f * S);

    if (warnCol != 0 && warnStart < 1.0f) {
        dl->PathArcTo(center, radius, aStart + aSpan * warnStart, aEnd, 12);
        dl->PathStroke(warnCol, 0, 5.5f * S);
    }

    if (frac > 0.005f) {
        dl->PathArcTo(center, radius, aStart, aStart + aSpan * frac, 32);
        dl->PathStroke(arcCol, 0, 6.0f * S);
    }

    for (int i = 0; i <= 8; ++i) {
        float t = static_cast<float>(i) / 8.0f;
        float ang = aStart + aSpan * t;
        float rIn  = radius - ((i % 2 == 0) ? 8.5f : 5.5f) * S;
        float rOut = radius - 2.5f * S;
        dl->AddLine(
            ImVec2(center.x + std::cos(ang) * rIn,  center.y + std::sin(ang) * rIn),
            ImVec2(center.x + std::cos(ang) * rOut, center.y + std::sin(ang) * rOut),
            Col(235, 244, 255, (i % 2 == 0) ? 210 : 120), 1.2f * S);
    }

    float nAng = aStart + aSpan * frac;
    dl->AddLine(
        ImVec2(center.x + std::cos(nAng) * (radius - 13.0f * S), center.y + std::sin(nAng) * (radius - 13.0f * S)),
        ImVec2(center.x + std::cos(nAng) * (radius + 3.0f * S),  center.y + std::sin(nAng) * (radius + 3.0f * S)),
        Col(255, 255, 255, 255), 2.2f * S);

    DrawCenteredShadowText(dl, ImVec2(center.x, center.y - 8.0f * S),  Col(250, 252, 255, 255), valueStr, S);
    if (unitStr && unitStr[0]) {
        DrawCenteredShadowText(dl, ImVec2(center.x, center.y + 11.0f * S), Col(175, 200, 225, 235), unitStr, S);
    }
    DrawCenteredShadowText(dl, ImVec2(center.x, center.y + radius - 4.0f * S), Col(200, 225, 250, 245), label, S);
}

// Truly CIRCULAR Artificial Horizon
void DrawCircularAttitude(ImDrawList* dl, ImVec2 center, float radius, const FlightTelemetry& t, float S) {
    dl->AddCircleFilled(center, radius + 4.0f * S, Col(8, 12, 20, 185), 48);

    const float rollRad = -t.Roll * (kPi / 180.0f);
    const float pitchPx = std::clamp(t.Pitch, -45.0f, 45.0f) * 1.05f * S;
    const float cr = std::cos(rollRad);
    const float sr = std::sin(rollRad);

    auto localToScreen = [&](float lx, float ly) -> ImVec2 {
        return ImVec2(center.x + lx * cr - ly * sr, center.y + lx * sr + ly * cr);
    };

    const float hY = std::clamp(pitchPx, -radius + 0.5f, radius - 0.5f);
    const float halfChord = std::sqrt(std::max(0.0f, radius * radius - hY * hY));

    const float angRight = std::atan2(hY,  halfChord);
    const float angLeft  = std::atan2(hY, -halfChord);

    float aL_ground = angLeft;
    if (aL_ground < angRight) aL_ground += 2.0f * kPi;

    // Ground circular segment
    {
        const int segs = 32;
        std::vector<ImVec2> pts;
        pts.reserve(segs + 1);
        for (int i = 0; i <= segs; ++i) {
            float a = angRight + (aL_ground - angRight) * (static_cast<float>(i) / segs);
            pts.push_back(localToScreen(std::cos(a) * radius, std::sin(a) * radius));
        }
        if (pts.size() >= 3) {
            dl->AddConvexPolyFilled(pts.data(), static_cast<int>(pts.size()), Col(118, 76, 40, 215));
        }
    }

    // Sky circular segment
    {
        const int segs = 32;
        float aEnd = angRight + 2.0f * kPi;
        std::vector<ImVec2> pts;
        pts.reserve(segs + 1);
        for (int i = 0; i <= segs; ++i) {
            float a = aL_ground + (aEnd - aL_ground) * (static_cast<float>(i) / segs);
            pts.push_back(localToScreen(std::cos(a) * radius, std::sin(a) * radius));
        }
        if (pts.size() >= 3) {
            dl->AddConvexPolyFilled(pts.data(), static_cast<int>(pts.size()), Col(26, 108, 188, 215));
        }
    }

    dl->AddLine(localToScreen(-halfChord, hY), localToScreen(halfChord, hY), Col(245, 250, 255, 235), 1.6f * S);

    for (int deg : {-15, 15}) {
        float ly = hY - deg * 1.05f * S;
        if (std::abs(ly) < radius - 4.0f * S) {
            float maxX = std::sqrt(std::max(0.0f, (radius - 3.0f * S) * (radius - 3.0f * S) - ly * ly));
            float tickW = std::min(15.0f * S, maxX);
            dl->AddLine(localToScreen(-tickW, ly), localToScreen(tickW, ly), Col(240, 248, 255, 195), 1.1f * S);
        }
    }

    ImU32 wCol = Col(255, 205, 45, 255);
    dl->AddLine(ImVec2(center.x - 18.0f * S, center.y), ImVec2(center.x - 5.0f * S, center.y), wCol, 2.2f * S);
    dl->AddLine(ImVec2(center.x - 5.0f * S, center.y),  ImVec2(center.x - 5.0f * S, center.y + 4.5f * S), wCol, 2.2f * S);
    dl->AddLine(ImVec2(center.x + 5.0f * S, center.y),  ImVec2(center.x + 18.0f * S, center.y), wCol, 2.2f * S);
    dl->AddLine(ImVec2(center.x + 5.0f * S, center.y),  ImVec2(center.x + 5.0f * S, center.y + 4.5f * S), wCol, 2.2f * S);
    dl->AddCircleFilled(center, 2.2f * S, wCol);

    dl->AddTriangleFilled(
        ImVec2(center.x, center.y - radius + 7.5f * S),
        ImVec2(center.x - 4.0f * S, center.y - radius + 1.5f * S),
        ImVec2(center.x + 4.0f * S, center.y - radius + 1.5f * S),
        wCol);

    dl->AddCircle(center, radius, Col(215, 232, 255, 190), 48, 1.6f * S);

    float hdg = std::fmod(t.Heading, 360.0f);
    if (hdg < 0.0f) hdg += 360.0f;
    char buf[32];
    snprintf(buf, sizeof(buf), t.IsChinese ? "航向 %03.0f" : "HDG %03.0f", hdg);
    DrawCenteredShadowText(dl, ImVec2(center.x, center.y + radius + 15.0f * S), Col(245, 250, 255, 255), buf, S);
}

// 16:9 Heading-Up ND + sleek VSD Route/Terrain Profile Strip
void DrawHeadingUpND(ImDrawList* dl, ImVec2 pos, float mapW, float mapH, float vsdH, const FlightTelemetry& t, float S) {
    ImVec2 mMin = pos;
    ImVec2 mMax(pos.x + mapW, pos.y + mapH);
    float mW = mapW;
    float mH = mapH;

    dl->AddRectFilled(mMin, mMax, Col(8, 13, 22, 180), 6.0f * S);
    dl->PushClipRect(mMin, mMax, true);

    const ImVec2 acPos(mMin.x + mW * 0.5f, mMax.y - 16.0f * S);
    const float maxR = std::min(mW * 0.45f, (acPos.y - mMin.y) - 20.0f * S);

    const float maxX = (t.DestX > 500.0f) ? t.DestX : std::max(1000.0f, t.DistanceKm * 1000.0f);
    const float viewRange = std::clamp(maxX * 0.55f, 4000.0f, 15000.0f);
    const float pxPerMeter = maxR / viewRange;

    const float hRad = t.Heading * (kPi / 180.0f);
    const float ch = std::cos(hRad);
    const float sh = std::sin(hRad);

    auto worldToND = [&](float wx, float wy) -> ImVec2 {
        float dx = wx - t.X;
        float dy = wy - t.Y;
        float fwd   =  dx * ch + dy * sh;
        float right = -dx * sh + dy * ch;
        return ImVec2(acPos.x + right * pxPerMeter, acPos.y - fwd * pxPerMeter);
    };

    // 3 concentric forward semicircles, 100% inside the 16:9 scope
    for (float frac : {0.333f, 0.666f, 1.0f}) {
        float r = maxR * frac;
        dl->PathArcTo(acPos, r, -kPi, 0.0f, 36);
        dl->PathStroke(Col(130, 180, 225, (frac > 0.9f) ? 105 : 65), 0, 1.0f * S);
    }
    dl->AddLine(ImVec2(acPos.x - maxR, acPos.y), ImVec2(acPos.x + maxR, acPos.y), Col(130, 180, 225, 60), 1.0f * S);
    for (float deg : {-45.0f, 0.0f, 45.0f}) {
        float rad = (-90.0f + deg) * (kPi / 180.0f);
        dl->AddLine(acPos, ImVec2(acPos.x + std::cos(rad) * maxR, acPos.y + std::sin(rad) * maxR),
                    Col(125, 211, 252, (deg == 0.0f) ? 95 : 45), 1.0f * S);
    }

    // Weather cells
    for (const auto& cell : t.Cells) {
        ImVec2 cPos = worldToND(cell.X, cell.Y);
        float rPx = std::clamp(cell.R * pxPerMeter, 5.0f * S, 38.0f * S);
        ImU32 fillCol = Col(34, 197, 94, 110);
        ImU32 rimCol  = Col(74, 222, 128, 215);
        if (cell.Power > 0.65f) {
            fillCol = Col(239, 68, 68, 135);
            rimCol  = Col(248, 113, 113, 240);
        } else if (cell.Power > 0.35f) {
            fillCol = Col(245, 158, 11, 120);
            rimCol  = Col(251, 191, 36, 225);
        }
        dl->AddCircleFilled(cPos, rPx, fillCol, 24);
        dl->AddCircle(cPos, rPx, rimCol, 24, 1.1f * S);
    }

    // Route & Waypoints
    ImVec2 pOrig = worldToND(0.0f, 0.0f);
    ImVec2 pDest = worldToND(maxX, 0.0f);
    if (!t.Waypoints.empty()) {
        ImVec2 prev = pOrig;
        for (const auto& wp : t.Waypoints) {
            ImVec2 p = worldToND(static_cast<float>(wp.X), static_cast<float>(wp.Y));
            dl->AddLine(prev, p, Col(232, 121, 249, 215), 1.6f * S);
            float ds = 3.5f * S;
            ImVec2 d[4] = { {p.x, p.y - ds}, {p.x + ds, p.y}, {p.x, p.y + ds}, {p.x - ds, p.y} };
            dl->AddConvexPolyFilled(d, 4, Col(232, 121, 249, 250));
            prev = p;
        }
        dl->AddLine(prev, pDest, Col(232, 121, 249, 215), 1.6f * S);
    } else {
        dl->AddLine(pOrig, pDest, Col(56, 189, 248, 165), 1.4f * S);
    }

    dl->AddCircleFilled(pOrig, 3.0f * S, Col(203, 213, 225, 220));
    ImVec2 destDraw = pDest;
    destDraw.x = std::clamp(destDraw.x, mMin.x + 7.0f * S, mMax.x - 7.0f * S);
    destDraw.y = std::clamp(destDraw.y, mMin.y + 7.0f * S, mMax.y - 7.0f * S);
    dl->AddRectFilled(ImVec2(destDraw.x - 4.0f * S, destDraw.y - 4.0f * S),
                      ImVec2(destDraw.x + 4.0f * S, destDraw.y + 4.0f * S), Col(52, 211, 153, 255));

    if (t.ThreatKind != 0) {
        ImVec2 tp = worldToND(static_cast<float>(t.ThreatPosX), static_cast<float>(t.ThreatPosY));
        dl->AddTriangleFilled(
            ImVec2(tp.x, tp.y - 5.0f * S), ImVec2(tp.x + 4.5f * S, tp.y + 4.0f * S), ImVec2(tp.x - 4.5f * S, tp.y + 4.0f * S),
            Col(248, 113, 113, 255));
    }

    // Fixed Aircraft Icon pointing STRAIGHT UP
    ImVec2 tri[3] = {
        ImVec2(acPos.x,            acPos.y - 8.5f * S),
        ImVec2(acPos.x - 5.5f * S, acPos.y + 5.5f * S),
        ImVec2(acPos.x + 5.5f * S, acPos.y + 5.5f * S)
    };
    dl->AddTriangleFilled(tri[0], tri[1], tri[2], Col(255, 255, 255, 255));
    dl->AddTriangle(tri[0], tri[1], tri[2], Col(56, 189, 248, 255), 1.3f * S);

    float remKm = std::max(0.0f, (maxX - t.X) / 1000.0f);
    char buf[48];
    snprintf(buf, sizeof(buf), t.IsChinese ? "导航  %.1f km" : "NAV  %.1f km", remKm);
    DrawShadowText(dl, ImVec2(mMin.x + 6.0f * S, mMin.y + 3.0f * S), Col(224, 242, 254, 250), buf, S);

    if (std::abs(t.OffRoute) > 50.0f) {
        snprintf(buf, sizeof(buf), t.IsChinese ? "偏航 %.0f" : "XTK %.0f", t.OffRoute);
        ImVec2 xtkSz = ImGui::CalcTextSize(buf);
        DrawShadowText(dl, ImVec2(mMax.x - xtkSz.x - 8.0f * S, mMin.y + 3.0f * S), Col(251, 191, 36, 250), buf, S);
    }

    dl->PopClipRect();
    dl->AddRect(mMin, mMax, Col(140, 185, 230, 120), 6.0f * S, 0, 1.1f * S);

    // =========================================================================
    // Clean, sleek 1D Flight Progress Bar underneath ND
    // =========================================================================
    ImVec2 vMin(pos.x, mMax.y + 6.0f * S);
    ImVec2 vMax(pos.x + mapW, mMax.y + 6.0f * S + vsdH);
    float vW = vMax.x - vMin.x;
    float prog = std::clamp(t.X / maxX, 0.0f, 1.0f);

    // Subtle glass pill backing
    dl->AddRectFilled(vMin, vMax, Col(8, 13, 22, 180), 5.0f * S);
    dl->AddRect(vMin, vMax, Col(140, 185, 230, 105), 5.0f * S, 0, 1.0f * S);

    // Left track bar + right percentage text
    snprintf(buf, sizeof(buf), "%3.0f%%", prog * 100.0f);
    ImVec2 ps = ImGui::CalcTextSize(buf);
    float padX   = 8.0f * S;
    float barH   = 6.0f * S;
    float barW   = vW - padX * 2.0f - ps.x - 8.0f * S;
    float barY   = vMin.y + (vsdH - barH) * 0.5f;

    ImVec2 bMin(vMin.x + padX, barY);
    ImVec2 bMax(bMin.x + barW, barY + barH);
    dl->AddRectFilled(bMin, bMax, Col(255, 255, 255, 45), 3.0f * S);
    if (prog > 0.005f) {
        dl->AddRectFilled(bMin, ImVec2(bMin.x + barW * prog, bMax.y), Col(56, 189, 248, 240), 3.0f * S);
    }

    DrawShadowText(dl, ImVec2(vMax.x - padX - ps.x, vMin.y + (vsdH - ps.y) * 0.5f),
                   Col(224, 242, 254, 245), buf, S);
}

void DrawSlimIndicatorBar(ImDrawList* dl, ImVec2 pos, float w, float h, float frac,
                          const char* label, const char* valStr, ImU32 fillCol, float S) {
    frac = std::clamp(frac, 0.0f, 1.0f);
    DrawShadowText(dl, pos, Col(205, 222, 240, 245), label, S);
    ImVec2 vs = ImGui::CalcTextSize(valStr);
    DrawShadowText(dl, ImVec2(pos.x + w - vs.x, pos.y), Col(250, 252, 255, 255), valStr, S);

    ImVec2 bMin(pos.x, pos.y + 22.0f * S);
    ImVec2 bMax(pos.x + w, pos.y + 22.0f * S + h);
    dl->AddRectFilled(bMin, bMax, Col(10, 16, 26, 185), 3.0f * S);
    if (frac > 0.005f) {
        dl->AddRectFilled(bMin, ImVec2(bMin.x + w * frac, bMax.y), fillCol, 3.0f * S);
    }
    dl->AddRect(bMin, bMax, Col(140, 175, 215, 95), 3.0f * S, 0, 1.0f * S);
}

void DrawStatusTag(ImDrawList* dl, ImVec2 pos, ImVec2 sz, const char* text, bool active,
                   ImU32 activeFill, ImU32 activeBorder, float S) {
    ImVec2 pMax(pos.x + sz.x, pos.y + sz.y);
    dl->AddRectFilled(pos, pMax, active ? activeFill : Col(10, 16, 26, 175), 4.0f * S);
    dl->AddRect(pos, pMax, active ? activeBorder : Col(140, 175, 215, 100), 4.0f * S, 0, 1.1f * S);
    DrawCenteredShadowText(dl, ImVec2(pos.x + sz.x * 0.5f, pos.y + sz.y * 0.5f),
                           active ? Col(255, 255, 255, 255) : Col(185, 200, 220, 225), text, S);
}

} // namespace

void RenderOverlay(bool visible) {
    if (!visible) return;

    FlightTelemetry t = TelemetryStore::Get().Snapshot();
    if (!t.Valid) return;

    ImGuiIO& io = ImGui::GetIO();
    const float screenW = io.DisplaySize.x;
    const float screenH = io.DisplaySize.y;
    if (screenW < 400.0f || screenH < 300.0f) return;

    // Multi-resolution proportional scale (1.0 at 960p baseline)
    const float S = std::clamp(screenH / kRefHeight, 0.55f, 2.5f);

    // Ultrawide safe-zone: constrain horizontal anchors to center 16:9 region when aspect > 16:9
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

    if (ImGui::Begin("##APBU_MSFS_HUD", nullptr, flags)) {
        // Dynamic crisp rasterization at calibrated native prompt size (21px @ 960p -> ~12.6px cap-height @ 1200p)
        ImGui::PushFont(nullptr, 21.0f * S);
        ImDrawList* dl = ImGui::GetWindowDrawList();

        const float marginX = 28.0f * S;
        const float marginY = 24.0f * S;
        const float dialR   = 50.0f * S;
        char buf[48];

        // =====================================================================
        // BOTTOM-LEFT CLUSTER (anchored to safeLeft)
        // =====================================================================
        const float blLeft  = safeLeft + marginX;
        const float blBaseY = screenH - marginY - dialR - 18.0f * S;

        const bool zh = t.IsChinese;

        // 1. IAS Airspeed Arc Gauge
        ImVec2 iasCtr(blLeft + dialR + 4.0f * S, blBaseY);
        snprintf(buf, sizeof(buf), "%.0f", t.Speed);
        float iasFrac = std::clamp(t.Speed / 300.0f, 0.0f, 1.0f);
        ImU32 iasCol = t.bStall ? Col(248, 113, 113, 255) : Col(56, 189, 248, 250);
        DrawArcGauge(dl, iasCtr, dialR, iasFrac, zh ? "空速" : "IAS", buf, "KT", iasCol, S, Col(239, 68, 68, 195), 0.85f);

        // 2. Circular Attitude + HDG
        ImVec2 attCtr(iasCtr.x + dialR * 2.0f + 22.0f * S, blBaseY);
        DrawCircularAttitude(dl, attCtr, dialR - 2.0f * S, t, S);

        // 3. Digital ALT / VS (+ AP when engaged) pill
        float altX = attCtr.x + dialR + 16.0f * S;
        float pillH = t.bAP ? 82.0f * S : 58.0f * S;
        float altY = blBaseY - pillH * 0.5f + 6.0f * S;
        dl->AddRectFilled(ImVec2(altX - 8.0f * S, altY - 6.0f * S), ImVec2(altX + 116.0f * S, altY - 6.0f * S + pillH), Col(8, 12, 20, 165), 6.0f * S);
        dl->AddRect(ImVec2(altX - 8.0f * S, altY - 6.0f * S), ImVec2(altX + 116.0f * S, altY - 6.0f * S + pillH), Col(140, 180, 225, 85), 6.0f * S, 0, 1.0f * S);

        DrawShadowText(dl, ImVec2(altX, altY), Col(175, 208, 238, 235), zh ? "高度" : "ALT", S);
        snprintf(buf, sizeof(buf), "%.0f", t.Alt);
        DrawShadowText(dl, ImVec2(altX + 46.0f * S, altY), Col(250, 252, 255, 255), buf, S);

        DrawShadowText(dl, ImVec2(altX, altY + 24.0f * S), Col(175, 208, 238, 235), zh ? "垂速" : "VS", S);
        snprintf(buf, sizeof(buf), "%+.0f", t.VS);
        DrawShadowText(dl, ImVec2(altX + 46.0f * S, altY + 24.0f * S),
                       (t.VS >= -0.5f) ? Col(110, 231, 183, 255) : Col(251, 146, 60, 255), buf, S);

        if (t.bAP) {
            snprintf(buf, sizeof(buf), zh ? "自驾 %.0f" : "AP %.0f", t.APAltitude);
            DrawShadowText(dl, ImVec2(altX, altY + 48.0f * S), Col(232, 121, 249, 255), buf, S);
        }

        // 4. 16:9 Heading-Up ND (256x144) + sleek 26px progress bar aligned to blLeft
        const float ndW  = 256.0f * S;
        const float ndH  = 144.0f * S;
        const float vsdH = 26.0f * S;
        ImVec2 ndPos(blLeft, blBaseY - dialR - (ndH + 6.0f * S + vsdH) - 14.0f * S);
        DrawHeadingUpND(dl, ndPos, ndW, ndH, vsdH, t, S);

        // =====================================================================
        // BOTTOM-RIGHT CLUSTER (anchored to safeRight)
        // =====================================================================
        const float brRight = safeRight - marginX;
        const float brBaseY = screenH - marginY - dialR - 18.0f * S;

        // 1. Throttle Arc Gauge
        ImVec2 thrCtr(brRight - dialR - 4.0f * S, brBaseY);
        float thrFrac = std::clamp(t.Throttle, 0.0f, 1.0f);
        snprintf(buf, sizeof(buf), "%.0f", thrFrac * 100.0f);
        ImU32 thrCol = t.bBoost ? Col(232, 121, 249, 255)
                     : (thrFrac > 0.85f ? Col(251, 191, 36, 255) : Col(56, 189, 248, 250));
        DrawArcGauge(dl, thrCtr, dialR, thrFrac, zh ? "推力" : "THR", buf, "%", thrCol, S, Col(245, 158, 11, 195), 0.85f);

        ImVec2 e1Pos(thrCtr.x - 24.0f * S, thrCtr.y + dialR + 15.0f * S);
        ImVec2 e2Pos(thrCtr.x + 24.0f * S, thrCtr.y + dialR + 15.0f * S);
        DrawCenteredShadowText(dl, e1Pos, t.bEng0 ? Col(74, 222, 128, 255) : Col(248, 113, 113, 255), zh ? "左发" : "E1", S);
        DrawCenteredShadowText(dl, e2Pos, t.bEng1 ? Col(74, 222, 128, 255) : Col(248, 113, 113, 255), zh ? "右发" : "E2", S);

        // 2. GEAR / FLAPS / FUEL / HULL + F1 Camera & F6 Auto-Rescue Status Bars
        const float sysW = 204.0f * S;
        const float sysX = thrCtr.x - dialR - 18.0f * S - sysW;
        float sysY = brBaseY - dialR - 4.0f * S;
        const float rightClusterW = sysW + 18.0f * S + dialR * 2.0f;
        const float barH = 28.0f * S;
        const float padX = 10.0f * S;

        // [F6] AUTO RESCUE status & 29s cooldown bar
        {
            ImVec2 rMin(sysX, sysY - 34.0f * S);
            ImVec2 rMax(sysX + rightClusterW, rMin.y + barH);

            const bool on      = t.AutoRescueOn;
            const bool cooling = (t.RescueCooldownSec > 0.05f);
            ImU32 bgCol     = on ? (cooling ? Col(48, 30, 12, 195) : Col(10, 26, 22, 190)) : Col(10, 16, 26, 175);
            ImU32 borderCol = on ? (cooling ? Col(251, 191, 36, 220) : Col(74, 222, 128, 210)) : Col(140, 175, 215, 95);

            dl->AddRectFilled(rMin, rMax, bgCol, 5.0f * S);

            if (on && cooling) {
                float frac = std::clamp(t.RescueCooldownSec / 29.0f, 0.0f, 1.0f);
                float progH = 3.0f * S;
                dl->AddRectFilled(
                    ImVec2(rMin.x + 2.0f * S, rMax.y - progH - 1.0f * S),
                    ImVec2(rMin.x + 2.0f * S + (rightClusterW - 4.0f * S) * frac, rMax.y - 1.0f * S),
                    Col(251, 191, 36, 235), 2.0f * S);
            }
            dl->AddRect(rMin, rMax, borderCol, 5.0f * S, 0, 1.1f * S);

            const float midY = rMin.y + barH * 0.5f;

            const char* keyTxt = zh ? "[F6] 自动回舱 " : "[F6] AUTO RESCUE ";
            ImVec2 keySz = ImGui::CalcTextSize(keyTxt);
            DrawShadowText(dl, ImVec2(rMin.x + padX, midY - keySz.y * 0.5f),
                           Col(205, 225, 245, 245), keyTxt, S);

            const char* stateTxt = on ? (zh ? "开" : "ON") : (zh ? "关" : "OFF");
            ImU32 stateCol = on ? Col(74, 222, 128, 255) : Col(160, 175, 195, 210);
            ImVec2 stSz = ImGui::CalcTextSize(stateTxt);
            DrawShadowText(dl, ImVec2(rMin.x + padX + keySz.x, midY - stSz.y * 0.5f),
                           stateCol, stateTxt, S);

            if (on) {
                if (cooling) {
                    snprintf(buf, sizeof(buf), zh ? "冷却 %2.0fs" : "CD %2.0fs", std::ceil(t.RescueCooldownSec));
                    ImVec2 cdSz = ImGui::CalcTextSize(buf);
                    DrawShadowText(dl, ImVec2(rMax.x - padX - cdSz.x, midY - cdSz.y * 0.5f),
                                   Col(251, 191, 36, 255), buf, S);
                } else {
                    const char* rdyTxt = zh ? "就绪" : "READY";
                    ImVec2 rdySz = ImGui::CalcTextSize(rdyTxt);
                    DrawShadowText(dl, ImVec2(rMax.x - padX - rdySz.x, midY - rdySz.y * 0.5f),
                                   Col(56, 189, 248, 255), rdyTxt, S);
                }
            }
        }

        // [F1] Camera mode cycle bar (above [F6] bar)
        {
            ImVec2 cMin(sysX, sysY - 68.0f * S);
            ImVec2 cMax(sysX + rightClusterW, cMin.y + barH);

            const bool is3rd = (t.CamMode != 0);
            ImU32 bgCol     = is3rd ? Col(12, 24, 38, 190) : Col(10, 16, 26, 175);
            ImU32 borderCol = is3rd ? Col(56, 189, 248, 210) : Col(140, 175, 215, 95);
            dl->AddRectFilled(cMin, cMax, bgCol, 5.0f * S);
            dl->AddRect(cMin, cMax, borderCol, 5.0f * S, 0, 1.1f * S);

            const float midY = cMin.y + barH * 0.5f;
            const char* camKey = zh ? "[F1] 视角切换" : "[F1] CAMERA";
            ImVec2 ckSz = ImGui::CalcTextSize(camKey);
            DrawShadowText(dl, ImVec2(cMin.x + padX, midY - ckSz.y * 0.5f),
                           Col(205, 225, 245, 245), camKey, S);

            const char* modeTxt = (t.CamMode == 1) ? (zh ? "第三人称·近" : "3RD NEAR")
                                : (t.CamMode == 2) ? (zh ? "第三人称·远" : "3RD FAR")
                                                   : (zh ? "第一人称" : "1ST");
            ImU32 modeCol = is3rd ? Col(56, 189, 248, 255) : Col(195, 210, 230, 230);
            ImVec2 mtSz = ImGui::CalcTextSize(modeTxt);
            DrawShadowText(dl, ImVec2(cMax.x - padX - mtSz.x, midY - mtSz.y * 0.5f),
                           modeCol, modeTxt, S);
        }

        if (t.bStall || t.bGpws) {
            const char* wTxt = (t.bStall && t.bGpws) ? (zh ? "失速 / 拉起" : "STALL / PULL UP")
                             : (t.bStall ? (zh ? "失速" : "STALL") : (zh ? "拉起" : "PULL UP"));
            DrawStatusTag(dl, ImVec2(sysX, sysY - 102.0f * S), ImVec2(rightClusterW, barH),
                          wTxt, true, Col(185, 28, 28, 240), Col(252, 165, 165, 255), S);
        }

        float halfW = (sysW - 8.0f * S) * 0.5f;
        DrawStatusTag(dl, ImVec2(sysX, sysY), ImVec2(halfW, 28.0f * S),
                      t.bGear ? (zh ? "起落架放" : "GEAR DN") : (zh ? "起落架收" : "GEAR UP"),
                      t.bGear, Col(16, 110, 72, 225), Col(74, 222, 128, 250), S);
        DrawStatusTag(dl, ImVec2(sysX + halfW + 8.0f * S, sysY), ImVec2(halfW, 28.0f * S),
                      t.bFlaps ? (zh ? "襟翼放" : "FLAPS DN") : (zh ? "襟翼收" : "FLAPS UP"),
                      t.bFlaps, Col(14, 90, 138, 225), Col(56, 189, 248, 250), S);

        // 3-Green landing gear dots
        ImU32 gearDotCol = t.bGear ? Col(74, 222, 128, 255) : Col(148, 163, 184, 120);
        float gDotY = sysY + 39.0f * S;
        float gMidX = sysX + halfW * 0.5f;
        dl->AddCircleFilled(ImVec2(gMidX - 13.0f * S, gDotY), 3.0f * S, gearDotCol);
        dl->AddCircleFilled(ImVec2(gMidX,             gDotY), 3.0f * S, gearDotCol);
        dl->AddCircleFilled(ImVec2(gMidX + 13.0f * S, gDotY), 3.0f * S, gearDotCol);

        bool icing = (t.IceL > 0.05f || t.IceR > 0.05f);
        const char* subTag = icing ? (zh ? "结冰" : "ICE")
                           : (t.bDoorOpen ? (zh ? "舱门开" : "DOOR")
                           : (t.bAP ? (zh ? "自驾" : "AP ON")
                           : (t.bBelt ? (zh ? "安全带" : "BELT") : (zh ? "正常" : "NORM"))));
        ImU32 subCol = icing ? Col(56, 189, 248, 255)
                     : (t.bDoorOpen ? Col(251, 191, 36, 255)
                     : (t.bAP ? Col(232, 121, 249, 255)
                     : (t.bBelt ? Col(125, 211, 252, 245) : Col(185, 200, 220, 210))));
        DrawCenteredShadowText(dl, ImVec2(sysX + halfW + 8.0f * S + halfW * 0.5f, gDotY), subCol, subTag, S);

        sysY += 51.0f * S;
        float fuelFrac = std::clamp(t.Fuel, 0.0f, 1.0f);
        snprintf(buf, sizeof(buf), "%.0f%%", fuelFrac * 100.0f);
        ImU32 fuelCol = (fuelFrac < 0.15f) ? Col(248, 113, 113, 250)
                      : (fuelFrac < 0.30f ? Col(251, 191, 36, 250) : Col(74, 222, 128, 245));
        DrawSlimIndicatorBar(dl, ImVec2(sysX, sysY), sysW, 7.0f * S, fuelFrac, zh ? "燃油" : "FUEL", buf, fuelCol, S);

        sysY += 36.0f * S;
        float hullFrac = std::clamp(t.Hull / 100.0f, 0.0f, 1.0f);
        snprintf(buf, sizeof(buf), "%.0f%%", t.Hull);
        ImU32 hullCol = (hullFrac < 0.30f) ? Col(248, 113, 113, 250)
                      : (hullFrac < 0.60f ? Col(251, 191, 36, 250) : Col(148, 197, 255, 240));
        DrawSlimIndicatorBar(dl, ImVec2(sysX, sysY), sysW, 7.0f * S, hullFrac, zh ? "机身" : "HULL", buf, hullCol, S);

        ImGui::PopFont();
    }
    ImGui::End();
}

} // namespace mfd
