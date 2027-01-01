#include <Windows.h>
#include <TlHelp32.h>
#include <dwmapi.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <string>

#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "dwmapi.lib")

namespace {

constexpr const wchar_t* kTargetProcess   = L"TrashJet-Win64-Shipping.exe";
constexpr const wchar_t* kDllName         = L"APBUMod.dll";
constexpr const wchar_t* kUnloadEventName = L"Local\\APBUMod_UnloadEvent";
constexpr UINT_PTR       kPollTimerId     = 1;

// ============================================================================
// Core Process & Injection Helpers
// ============================================================================

DWORD FindProcessId(const wchar_t* procName) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    DWORD pid = 0;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, procName) == 0) {
                pid = pe.th32ProcessID;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return pid;
}

bool IsModuleLoaded(DWORD pid, const wchar_t* modName) {
    if (!pid) return false;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE) return false;
    MODULEENTRY32W me{};
    me.dwSize = sizeof(me);
    bool found = false;
    if (Module32FirstW(snap, &me)) {
        do {
            if (_wcsicmp(me.szModule, modName) == 0) {
                found = true;
                break;
            }
        } while (Module32NextW(snap, &me));
    }
    CloseHandle(snap);
    return found;
}

std::wstring GetDllFullPath() {
    wchar_t exePath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring dir(exePath);
    auto pos = dir.find_last_of(L"\\/");
    if (pos != std::wstring::npos) dir = dir.substr(0, pos + 1);
    return dir + kDllName;
}

bool SignalUnload(DWORD pid, std::wstring* outMsg = nullptr) {
    if (!IsModuleLoaded(pid, kDllName)) {
        if (outMsg) *outMsg = L"MOD 当前未注入";
        return true;
    }
    HANDLE hEv = OpenEventW(EVENT_MODIFY_STATE, FALSE, kUnloadEventName);
    if (!hEv) {
        if (outMsg) *outMsg = L"无法打开卸载信号 (err=" + std::to_wstring(GetLastError()) + L")";
        return false;
    }
    SetEvent(hEv);
    CloseHandle(hEv);

    for (int i = 0; i < 60; ++i) {
        if (!IsModuleLoaded(pid, kDllName)) {
            if (outMsg) *outMsg = L"已安全卸载 APBUMod.dll";
            return true;
        }
        Sleep(50);
    }
    if (outMsg) *outMsg = L"等待卸载超时";
    return false;
}

bool InjectDll(DWORD pid, const std::wstring& dllPath, std::wstring* outMsg = nullptr) {
    if (IsModuleLoaded(pid, kDllName)) {
        if (outMsg) *outMsg = L"MOD 已在运行中";
        return true;
    }
    if (GetFileAttributesW(dllPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        if (outMsg) *outMsg = L"未找到 APBUMod.dll（需与注入器同目录）";
        return false;
    }

    HANDLE hProc = OpenProcess(
        PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
        PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
        FALSE, pid);
    if (!hProc) {
        if (outMsg) *outMsg = L"OpenProcess 失败 (err=" + std::to_wstring(GetLastError()) + L")";
        return false;
    }

    size_t bytes = (dllPath.size() + 1) * sizeof(wchar_t);
    void* remoteMem = VirtualAllocEx(hProc, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remoteMem) {
        if (outMsg) *outMsg = L"VirtualAllocEx 失败 (err=" + std::to_wstring(GetLastError()) + L")";
        CloseHandle(hProc);
        return false;
    }

    if (!WriteProcessMemory(hProc, remoteMem, dllPath.c_str(), bytes, nullptr)) {
        if (outMsg) *outMsg = L"WriteProcessMemory 失败 (err=" + std::to_wstring(GetLastError()) + L")";
        VirtualFreeEx(hProc, remoteMem, 0, MEM_RELEASE);
        CloseHandle(hProc);
        return false;
    }

    auto loadLib = reinterpret_cast<LPTHREAD_START_ROUTINE>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));

    HANDLE hThread = CreateRemoteThread(hProc, nullptr, 0, loadLib, remoteMem, 0, nullptr);
    if (!hThread) {
        if (outMsg) *outMsg = L"CreateRemoteThread 失败 (err=" + std::to_wstring(GetLastError()) + L")";
        VirtualFreeEx(hProc, remoteMem, 0, MEM_RELEASE);
        CloseHandle(hProc);
        return false;
    }

    WaitForSingleObject(hThread, 5000);
    DWORD exitCode = 0;
    GetExitCodeThread(hThread, &exitCode);
    CloseHandle(hThread);
    VirtualFreeEx(hProc, remoteMem, 0, MEM_RELEASE);
    CloseHandle(hProc);

    if (exitCode == 0) {
        if (outMsg) *outMsg = L"远程 LoadLibraryW 失败";
        return false;
    }
    if (outMsg) *outMsg = L"注入成功！切回游戏即可使用";
    return true;
}

// ============================================================================
// CLI Mode (for automated --inject / --unload / --reload)
// ============================================================================

int RunCliMode(int argc, wchar_t** argv) {
    bool attached = (AttachConsole(ATTACH_PARENT_PROCESS) != 0);
    FILE* fOut = nullptr;
    if (attached) {
        freopen_s(&fOut, "CONOUT$", "w", stdout);
    }

    std::wstring mode = argv[1];
    DWORD pid = FindProcessId(kTargetProcess);
    if (!pid) {
        wprintf(L"[!] %s is not running.\n", kTargetProcess);
        return 1;
    }
    wprintf(L"[*] Found %s (PID %lu)\n", kTargetProcess, pid);

    std::wstring dllPath = GetDllFullPath();
    std::wstring msg;
    int rc = 0;

    if (mode == L"--unload") {
        rc = SignalUnload(pid, &msg) ? 0 : 1;
        wprintf(L"[%c] %s\n", rc == 0 ? L'+' : L'!', msg.c_str());
    } else if (mode == L"--reload") {
        if (SignalUnload(pid, &msg)) {
            Sleep(150);
            rc = InjectDll(pid, dllPath, &msg) ? 0 : 1;
            wprintf(L"[%c] %s\n", rc == 0 ? L'+' : L'!', msg.c_str());
        } else {
            wprintf(L"[!] %s\n", msg.c_str());
            rc = 1;
        }
    } else {
        rc = InjectDll(pid, dllPath, &msg) ? 0 : 1;
        wprintf(L"[%c] %s\n", rc == 0 ? L'+' : L'!', msg.c_str());
    }

    if (fOut) fclose(fOut);
    return rc;
}

// ============================================================================
// Modern Dark-Theme Win32 + GDI+ GUI
// ============================================================================

struct GuiState {
    DWORD        Pid         = 0;
    bool         Injected    = false;
    bool         HoverMain   = false;
    bool         HoverUnload = false;
    bool         PressMain   = false;
    bool         PressUnload = false;
    std::wstring StatusText  = L"就绪";
    bool         StatusError = false;

    RECT RectMainBtn{};
    RECT RectUnloadBtn{};
};

GuiState g_Gui;

void AddRoundedRect(Gdiplus::GraphicsPath& path, Gdiplus::RectF r, float radius) {
    float d = radius * 2.0f;
    path.AddArc(r.X, r.Y, d, d, 180.0f, 90.0f);
    path.AddArc(r.X + r.Width - d, r.Y, d, d, 270.0f, 90.0f);
    path.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0.0f, 90.0f);
    path.AddArc(r.X, r.Y + r.Height - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

void FillRoundRect(Gdiplus::Graphics& g, Gdiplus::RectF r, float radius, Gdiplus::Color fill) {
    Gdiplus::GraphicsPath p;
    AddRoundedRect(p, r, radius);
    Gdiplus::SolidBrush b(fill);
    g.FillPath(&b, &p);
}

void DrawRoundRect(Gdiplus::Graphics& g, Gdiplus::RectF r, float radius, Gdiplus::Color stroke, float width = 1.2f) {
    Gdiplus::GraphicsPath p;
    AddRoundedRect(p, r, radius);
    Gdiplus::Pen pen(stroke, width);
    g.DrawPath(&pen, &p);
}

void DrawGamepadDpad(Gdiplus::Graphics& g, float cx, float cy, float armLen, float armThick) {
    using namespace Gdiplus;

    // Subtle circular gamepad D-pad housing
    float baseR = armLen + 14.0f;
    SolidBrush housingBrush(Color(255, 18, 25, 38));
    Pen housingPen(Color(160, 72, 96, 130), 1.5f);
    g.FillEllipse(&housingBrush, cx - baseR, cy - baseR, baseR * 2.0f, baseR * 2.0f);
    g.DrawEllipse(&housingPen,   cx - baseR, cy - baseR, baseR * 2.0f, baseR * 2.0f);

    float halfT = armThick * 0.5f;

    // Center pivot
    SolidBrush midBrush(Color(255, 34, 45, 64));
    g.FillRectangle(&midBrush, cx - halfT, cy - halfT, armThick, armThick);

    // Left arm (inactive)
    RectF rLeft(cx - armLen, cy - halfT, armLen - halfT + 2.0f, armThick);
    FillRoundRect(g, rLeft, 5.0f, Color(255, 32, 42, 60));
    DrawRoundRect(g, rLeft, 5.0f, Color(140, 75, 95, 125), 1.0f);

    // Right arm (inactive)
    RectF rRight(cx + halfT - 2.0f, cy - halfT, armLen - halfT + 2.0f, armThick);
    FillRoundRect(g, rRight, 5.0f, Color(255, 32, 42, 60));
    DrawRoundRect(g, rRight, 5.0f, Color(140, 75, 95, 125), 1.0f);

    // UP arm (highlighted CYAN -> F1 Camera)
    RectF rUp(cx - halfT, cy - armLen, armThick, armLen - halfT + 2.0f);
    FillRoundRect(g, rUp, 5.0f, Color(255, 14, 116, 165));
    DrawRoundRect(g, rUp, 5.0f, Color(255, 56, 189, 248), 1.8f);
    PointF upTri[3] = {
        { cx,         cy - armLen + 7.0f },
        { cx - 6.5f,  cy - armLen + 17.0f },
        { cx + 6.5f,  cy - armLen + 17.0f }
    };
    SolidBrush whiteBrush(Color(255, 245, 250, 255));
    g.FillPolygon(&whiteBrush, upTri, 3);

    // DOWN arm (highlighted GREEN -> F6 Auto-Rescue)
    RectF rDown(cx - halfT, cy + halfT - 2.0f, armThick, armLen - halfT + 2.0f);
    FillRoundRect(g, rDown, 5.0f, Color(255, 16, 118, 72));
    DrawRoundRect(g, rDown, 5.0f, Color(255, 74, 222, 128), 1.8f);
    PointF dnTri[3] = {
        { cx,         cy + armLen - 7.0f },
        { cx - 6.5f,  cy + armLen - 17.0f },
        { cx + 6.5f,  cy + armLen - 17.0f }
    };
    g.FillPolygon(&whiteBrush, dnTri, 3);

    // Subtle center dimple
    SolidBrush dimple(Color(255, 20, 28, 42));
    g.FillEllipse(&dimple, cx - 5.0f, cy - 5.0f, 10.0f, 10.0f);
}

void PaintGui(HWND hwnd) {
    using namespace Gdiplus;

    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);

    RECT rc{};
    GetClientRect(hwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;

    // Double-buffered offscreen bitmap for zero flicker
    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP memBmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(memDC, memBmp);

    {
        Graphics g(memDC);
        g.SetSmoothingMode(SmoothingModeHighQuality);
        g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);

        // Background
        LinearGradientBrush bgBrush(Point(0, 0), Point(0, h),
                                    Color(255, 13, 18, 28), Color(255, 9, 13, 21));
        g.FillRectangle(&bgBrush, 0, 0, w, h);

        FontFamily ff(L"Microsoft YaHei UI");
        Font fTitle(&ff, 18.0f, FontStyleBold, UnitPoint);
        Font fSub(&ff, 9.0f, FontStyleRegular, UnitPoint);
        Font fCardTitle(&ff, 10.5f, FontStyleBold, UnitPoint);
        Font fBody(&ff, 9.5f, FontStyleRegular, UnitPoint);
        Font fBtn(&ff, 15.0f, FontStyleBold, UnitPoint);
        Font fBtnSm(&ff, 11.5f, FontStyleBold, UnitPoint);
        Font fBadge(&ff, 9.0f, FontStyleBold, UnitPoint);

        SolidBrush textPrimary(Color(255, 240, 246, 255));
        SolidBrush textMuted(Color(255, 148, 163, 184));
        SolidBrush textCyan(Color(255, 56, 189, 248));
        SolidBrush textGreen(Color(255, 74, 222, 128));
        SolidBrush textAmber(Color(255, 251, 191, 36));
        SolidBrush textRed(Color(255, 248, 113, 113));

        const float pad = 24.0f;
        const float cw  = static_cast<float>(w) - pad * 2.0f;

        // 1. Header
        g.DrawString(L"APBU MOD 注入器", -1, &fTitle, PointF(pad, 18.0f), &textPrimary);
        g.DrawString(L"All Passengers Buckle Up · 视角 / MFD 仪表 / 自动回舱", -1, &fSub, PointF(pad, 48.0f), &textMuted);

        // 2. Game Process Detection Card
        RectF procCard(pad, 78.0f, cw, 62.0f);
        bool found = (g_Gui.Pid != 0);
        FillRoundRect(g, procCard, 10.0f, found ? Color(255, 14, 32, 26) : Color(255, 22, 28, 40));
        DrawRoundRect(g, procCard, 10.0f, found ? Color(220, 34, 197, 94) : Color(140, 100, 116, 139), 1.4f);

        // Status Dot
        float dotX = procCard.X + 18.0f;
        float dotY = procCard.Y + procCard.Height * 0.5f;
        if (found) {
            SolidBrush glow(Color(65, 34, 197, 94));
            g.FillEllipse(&glow, dotX - 10.0f, dotY - 10.0f, 20.0f, 20.0f);
            SolidBrush dot(Color(255, 34, 197, 94));
            g.FillEllipse(&dot, dotX - 5.5f, dotY - 5.5f, 11.0f, 11.0f);

            std::wstring pTxt = L"已检测到游戏进程  PID " + std::to_wstring(g_Gui.Pid);
            g.DrawString(pTxt.c_str(), -1, &fCardTitle, PointF(dotX + 18.0f, procCard.Y + 12.0f), &textGreen);
            g.DrawString(kTargetProcess, -1, &fSub, PointF(dotX + 18.0f, procCard.Y + 35.0f), &textMuted);
        } else {
            SolidBrush dot(Color(255, 245, 158, 11));
            g.FillEllipse(&dot, dotX - 5.5f, dotY - 5.5f, 11.0f, 11.0f);

            g.DrawString(L"等待游戏启动...", -1, &fCardTitle, PointF(dotX + 18.0f, procCard.Y + 12.0f), &textAmber);
            g.DrawString(kTargetProcess, -1, &fSub, PointF(dotX + 18.0f, procCard.Y + 35.0f), &textMuted);
        }

        // Right-side status badge
        if (found) {
            RectF badge(procCard.X + procCard.Width - 78.0f, procCard.Y + 18.0f, 64.0f, 26.0f);
            FillRoundRect(g, badge, 6.0f, g_Gui.Injected ? Color(255, 16, 110, 68) : Color(255, 55, 42, 18));
            DrawRoundRect(g, badge, 6.0f, g_Gui.Injected ? Color(255, 74, 222, 128) : Color(255, 251, 191, 36), 1.0f);
            StringFormat sfCenter;
            sfCenter.SetAlignment(StringAlignmentCenter);
            sfCenter.SetLineAlignment(StringAlignmentCenter);
            g.DrawString(g_Gui.Injected ? L"已注入" : L"未注入", -1, &fBadge, badge, &sfCenter,
                         g_Gui.Injected ? &textGreen : &textAmber);
        }

        // 3. Big Prominent Inject / Reload (+ Unload) Button
        float btnY = 156.0f;
        float btnH = 66.0f;
        StringFormat sfCenter;
        sfCenter.SetAlignment(StringAlignmentCenter);
        sfCenter.SetLineAlignment(StringAlignmentCenter);

        if (found && g_Gui.Injected) {
            float unloadW = 112.0f;
            float gap     = 12.0f;
            float mainW   = cw - unloadW - gap;

            RectF rMain(pad, btnY, mainW, btnH);
            RectF rUnl(pad + mainW + gap, btnY, unloadW, btnH);

            g_Gui.RectMainBtn   = { (LONG)rMain.X, (LONG)rMain.Y, (LONG)(rMain.X + rMain.Width), (LONG)(rMain.Y + rMain.Height) };
            g_Gui.RectUnloadBtn = { (LONG)rUnl.X,  (LONG)rUnl.Y,  (LONG)(rUnl.X + rUnl.Width),   (LONG)(rUnl.Y + rUnl.Height) };

            Color mainFill = g_Gui.PressMain ? Color(255, 12, 95, 145)
                           : (g_Gui.HoverMain ? Color(255, 22, 142, 205) : Color(255, 14, 116, 175));
            FillRoundRect(g, rMain, 12.0f, mainFill);
            DrawRoundRect(g, rMain, 12.0f, Color(255, 56, 189, 248), 1.6f);
            g.DrawString(L"重新加载  MOD", -1, &fBtn, rMain, &sfCenter, &textPrimary);

            Color unlFill = g_Gui.PressUnload ? Color(255, 110, 26, 30)
                          : (g_Gui.HoverUnload ? Color(255, 165, 38, 44) : Color(255, 130, 30, 36));
            FillRoundRect(g, rUnl, 12.0f, unlFill);
            DrawRoundRect(g, rUnl, 12.0f, Color(255, 248, 113, 113), 1.4f);
            g.DrawString(L"卸 载", -1, &fBtnSm, rUnl, &sfCenter, &textPrimary);
        } else {
            RectF rMain(pad, btnY, cw, btnH);
            g_Gui.RectMainBtn   = { (LONG)rMain.X, (LONG)rMain.Y, (LONG)(rMain.X + rMain.Width), (LONG)(rMain.Y + rMain.Height) };
            g_Gui.RectUnloadBtn = { 0, 0, 0, 0 };

            if (found) {
                Color mainFill = g_Gui.PressMain ? Color(255, 16, 115, 62)
                               : (g_Gui.HoverMain ? Color(255, 28, 175, 92) : Color(255, 22, 150, 78));
                FillRoundRect(g, rMain, 12.0f, mainFill);
                DrawRoundRect(g, rMain, 12.0f, Color(255, 74, 222, 128), 1.8f);
                g.DrawString(L"注 入  MOD", -1, &fBtn, rMain, &sfCenter, &textPrimary);
            } else {
                FillRoundRect(g, rMain, 12.0f, Color(255, 28, 35, 48));
                DrawRoundRect(g, rMain, 12.0f, Color(120, 100, 116, 139), 1.2f);
                g.DrawString(L"请先启动游戏", -1, &fBtn, rMain, &sfCenter, &textMuted);
            }
        }

        // Status line
        RectF statusRect(pad, btnY + btnH + 8.0f, cw, 22.0f);
        g.DrawString(g_Gui.StatusText.c_str(), -1, &fSub, statusRect, &sfCenter,
                     g_Gui.StatusError ? &textRed : &textMuted);

        // 4. Keybind & Gamepad Visual Diagram Card
        RectF guideCard(pad, 260.0f, cw, static_cast<float>(h) - 260.0f - 20.0f);
        FillRoundRect(g, guideCard, 12.0f, Color(255, 17, 23, 35));
        DrawRoundRect(g, guideCard, 12.0f, Color(130, 82, 108, 145), 1.2f);

        g.DrawString(L"按键与手柄操作示意", -1, &fCardTitle,
                     PointF(guideCard.X + 16.0f, guideCard.Y + 14.0f), &textPrimary);

        // Left: Vector Gamepad D-Pad Diagram
        float dpadCx = guideCard.X + 82.0f;
        float dpadCy = guideCard.Y + 118.0f;
        DrawGamepadDpad(g, dpadCx, dpadCy, 46.0f, 26.0f);

        RectF dpadCap(guideCard.X + 14.0f, dpadCy + 64.0f, 136.0f, 22.0f);
        g.DrawString(L"手柄十字键 (D-Pad)", -1, &fSub, dpadCap, &sfCenter, &textMuted);

        // Right: Two callout boxes linked visually to UP and DOWN
        float rx = guideCard.X + 164.0f;
        float rw = guideCard.Width - 180.0f;

        // Callout 1: F1 / D-Pad Up -> Camera Cycle
        RectF row1(rx, guideCard.Y + 52.0f, rw, 72.0f);
        FillRoundRect(g, row1, 8.0f, Color(255, 14, 30, 46));
        DrawRoundRect(g, row1, 8.0f, Color(190, 56, 189, 248), 1.2f);

        // Connecting line from D-Pad UP to Row 1
        Pen linkCyan(Color(160, 56, 189, 248), 1.4f);
        g.DrawLine(&linkCyan, dpadCx + 15.0f, dpadCy - 32.0f, row1.X, row1.Y + 36.0f);

        g.DrawString(L"[F1]  /  十字键 ↑", -1, &fCardTitle, PointF(row1.X + 12.0f, row1.Y + 10.0f), &textCyan);
        g.DrawString(L"循环切换视角", -1, &fBody, PointF(row1.X + 12.0f, row1.Y + 33.0f), &textPrimary);
        g.DrawString(L"第一人称 → 第三人称·近 → 远", -1, &fSub, PointF(row1.X + 12.0f, row1.Y + 52.0f), &textMuted);

        // Callout 2: F6 / D-Pad Down -> Auto-Rescue
        RectF row2(rx, guideCard.Y + 136.0f, rw, 72.0f);
        FillRoundRect(g, row2, 8.0f, Color(255, 14, 34, 28));
        DrawRoundRect(g, row2, 8.0f, Color(190, 74, 222, 128), 1.2f);

        // Connecting line from D-Pad DOWN to Row 2
        Pen linkGreen(Color(160, 74, 222, 128), 1.4f);
        g.DrawLine(&linkGreen, dpadCx + 15.0f, dpadCy + 32.0f, row2.X, row2.Y + 36.0f);

        g.DrawString(L"[F6]  /  十字键 ↓", -1, &fCardTitle, PointF(row2.X + 12.0f, row2.Y + 10.0f), &textGreen);
        g.DrawString(L"开关自动回舱 (AUTO RESCUE)", -1, &fBody, PointF(row2.X + 12.0f, row2.Y + 33.0f), &textPrimary);
        g.DrawString(L"飞出舱外自动拉回 · 冷却 29s", -1, &fSub, PointF(row2.X + 12.0f, row2.Y + 52.0f), &textMuted);
    }

    BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, oldBmp);
    DeleteObject(memBmp);
    DeleteDC(memDC);
    EndPaint(hwnd, &ps);
}

void RefreshProcessState(HWND hwnd) {
    DWORD pid = FindProcessId(kTargetProcess);
    bool inj  = pid ? IsModuleLoaded(pid, kDllName) : false;
    if (pid != g_Gui.Pid || inj != g_Gui.Injected) {
        g_Gui.Pid      = pid;
        g_Gui.Injected = inj;
        InvalidateRect(hwnd, nullptr, FALSE);
    }
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE:
        SetTimer(hwnd, kPollTimerId, 500, nullptr);
        RefreshProcessState(hwnd);
        return 0;

    case WM_TIMER:
        if (wParam == kPollTimerId) RefreshProcessState(hwnd);
        return 0;

    case WM_MOUSEMOVE: {
        POINT pt{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
        bool hm = (g_Gui.Pid != 0) && PtInRect(&g_Gui.RectMainBtn, pt);
        bool hu = (g_Gui.Pid != 0 && g_Gui.Injected) && PtInRect(&g_Gui.RectUnloadBtn, pt);
        if (hm != g_Gui.HoverMain || hu != g_Gui.HoverUnload) {
            g_Gui.HoverMain   = hm;
            g_Gui.HoverUnload = hu;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        SetCursor(LoadCursorW(nullptr, (hm || hu) ? IDC_HAND : IDC_ARROW));
        return 0;
    }

    case WM_LBUTTONDOWN: {
        POINT pt{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
        if (g_Gui.Pid != 0 && PtInRect(&g_Gui.RectMainBtn, pt)) {
            g_Gui.PressMain = true;
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (g_Gui.Pid != 0 && g_Gui.Injected && PtInRect(&g_Gui.RectUnloadBtn, pt)) {
            g_Gui.PressUnload = true;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        POINT pt{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
        bool doMain   = g_Gui.PressMain   && PtInRect(&g_Gui.RectMainBtn, pt);
        bool doUnload = g_Gui.PressUnload && PtInRect(&g_Gui.RectUnloadBtn, pt);
        g_Gui.PressMain = g_Gui.PressUnload = false;

        if (doMain && g_Gui.Pid != 0) {
            std::wstring msgOut;
            bool ok = false;
            if (g_Gui.Injected) {
                if (SignalUnload(g_Gui.Pid, &msgOut)) {
                    Sleep(150);
                    ok = InjectDll(g_Gui.Pid, GetDllFullPath(), &msgOut);
                    if (ok) msgOut = L"重新加载成功！";
                }
            } else {
                ok = InjectDll(g_Gui.Pid, GetDllFullPath(), &msgOut);
            }
            g_Gui.StatusText  = msgOut;
            g_Gui.StatusError = !ok;
            RefreshProcessState(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (doUnload && g_Gui.Pid != 0) {
            std::wstring msgOut;
            bool ok = SignalUnload(g_Gui.Pid, &msgOut);
            g_Gui.StatusText  = msgOut;
            g_Gui.StatusError = !ok;
            RefreshProcessState(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
        } else {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_PAINT:
        PaintGui(hwnd);
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_DESTROY:
        KillTimer(hwnd, kPollTimerId);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int nCmdShow) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc >= 2) {
        int rc = RunCliMode(argc, argv);
        LocalFree(argv);
        return rc;
    }
    if (argv) LocalFree(argv);

    SetProcessDPIAware();

    Gdiplus::GdiplusStartupInput gdipIn;
    ULONG_PTR gdipToken = 0;
    Gdiplus::GdiplusStartup(&gdipToken, &gdipIn, nullptr);

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInst;
    wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"APBUModInjectorWindow";
    RegisterClassExW(&wc);

    constexpr int kWinW = 500;
    constexpr int kWinH = 516;
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT wr{ 0, 0, kWinW, kWinH };
    AdjustWindowRect(&wr, style, FALSE);

    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    int ww = wr.right - wr.left;
    int wh = wr.bottom - wr.top;

    HWND hwnd = CreateWindowExW(
        0, wc.lpszClassName, L"APBU MOD 注入器", style,
        (sw - ww) / 2, (sh - wh) / 2, ww, wh,
        nullptr, nullptr, hInst, nullptr);

    // Enable Windows 10/11 dark title bar
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    Gdiplus::GdiplusShutdown(gdipToken);
    return 0;
}
