#include <Windows.h>
#include <TlHelp32.h>
#include <dwmapi.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shellapi.h>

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
constexpr int            kAppIconResId    = 101;
constexpr int            kEmbeddedDllId   = 201;

// Verified target build fingerprint (++UE5+Release-5.8-CL-58210709)
constexpr DWORD     kExpectedPeTimestamp = 0xD8DCA62A;
constexpr ULONGLONG kExpectedFileSize    = 170912768ULL;

// ============================================================================
// Core Process & Module Loader Helpers
// ============================================================================

bool CheckGameVersionMatches(DWORD pid) {
    if (!pid) return true;
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return true;

    wchar_t exePath[MAX_PATH * 2]{};
    DWORD pathLen = static_cast<DWORD>(std::size(exePath));
    BOOL gotPath = QueryFullProcessImageNameW(hProc, 0, exePath, &pathLen);
    CloseHandle(hProc);
    if (!gotPath) return true;

    HANDLE hFile = CreateFileW(exePath, GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return true;

    LARGE_INTEGER fSize{};
    bool sizeOk = GetFileSizeEx(hFile, &fSize) &&
                  (static_cast<ULONGLONG>(fSize.QuadPart) == kExpectedFileSize);

    IMAGE_DOS_HEADER dos{};
    DWORD rd = 0;
    bool tsOk = false;
    if (ReadFile(hFile, &dos, sizeof(dos), &rd, nullptr) && rd == sizeof(dos) &&
        dos.e_magic == IMAGE_DOS_SIGNATURE) {
        if (SetFilePointer(hFile, dos.e_lfanew, nullptr, FILE_BEGIN) != INVALID_SET_FILE_POINTER) {
            DWORD sig = 0;
            IMAGE_FILE_HEADER fh{};
            if (ReadFile(hFile, &sig, sizeof(sig), &rd, nullptr) && sig == IMAGE_NT_SIGNATURE &&
                ReadFile(hFile, &fh, sizeof(fh), &rd, nullptr) && rd == sizeof(fh)) {
                tsOk = (fh.TimeDateStamp == kExpectedPeTimestamp);
            }
        }
    }
    CloseHandle(hFile);
    return sizeOk && tsOk;
}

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

std::wstring ExtractEmbeddedDll(std::wstring* outErr = nullptr) {
    HRSRC hRes = FindResourceW(nullptr, MAKEINTRESOURCEW(kEmbeddedDllId), RT_RCDATA);
    if (!hRes) {
        // Fallback: look for APBUMod.dll next to the executable
        wchar_t exePath[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        std::wstring dir(exePath);
        auto pos = dir.find_last_of(L"\\/");
        if (pos != std::wstring::npos) dir = dir.substr(0, pos + 1);
        return dir + kDllName;
    }

    HGLOBAL hMem = LoadResource(nullptr, hRes);
    const void* data = hMem ? LockResource(hMem) : nullptr;
    DWORD sz = SizeofResource(nullptr, hRes);
    if (!data || sz == 0) {
        if (outErr) *outErr = L"内置模块读取失败";
        return L"";
    }

    wchar_t tempBuf[MAX_PATH]{};
    DWORD n = GetTempPathW(MAX_PATH, tempBuf);
    std::wstring dir = (n > 0 && n < MAX_PATH) ? (std::wstring(tempBuf) + L"APBUCopilot") : L".";
    CreateDirectoryW(dir.c_str(), nullptr);
    std::wstring outPath = dir + L"\\" + kDllName;

    HANDLE hFile = CreateFileW(outPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                               nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        // If file already exists and is readable, reuse it; otherwise report error
        if (GetFileAttributesW(outPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
            return outPath;
        }
        if (outErr) *outErr = L"无法释放内置模块";
        return L"";
    }

    DWORD written = 0;
    WriteFile(hFile, data, sz, &written, nullptr);
    CloseHandle(hFile);
    return (written == sz) ? outPath : L"";
}

bool SignalUnload(DWORD pid, std::wstring* outMsg = nullptr) {
    if (!IsModuleLoaded(pid, kDllName)) {
        if (outMsg) *outMsg = L"MOD 未加载";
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
            if (outMsg) *outMsg = L"已安全卸载";
            return true;
        }
        Sleep(50);
    }
    if (outMsg) *outMsg = L"等待卸载超时";
    return false;
}

bool LoadModIntoProcess(DWORD pid, const std::wstring& dllPath, std::wstring* outMsg = nullptr) {
    if (IsModuleLoaded(pid, kDllName)) {
        if (outMsg) *outMsg = L"MOD 已在运行";
        return true;
    }
    if (GetFileAttributesW(dllPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        if (outMsg) *outMsg = L"未找到 APBUMod.dll";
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
        if (outMsg) *outMsg = L"加载失败";
        return false;
    }
    if (outMsg) *outMsg = L"加载成功";
    return true;
}

// ============================================================================
// CLI Mode (--load / --unload / --reload)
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

    std::wstring msg;
    int rc = 0;

    if (mode == L"--unload") {
        rc = SignalUnload(pid, &msg) ? 0 : 1;
        wprintf(L"[%c] %s\n", rc == 0 ? L'+' : L'!', msg.c_str());
    } else if (mode == L"--reload") {
        if (SignalUnload(pid, &msg)) {
            Sleep(150);
            std::wstring dllPath = ExtractEmbeddedDll(&msg);
            rc = (!dllPath.empty() && LoadModIntoProcess(pid, dllPath, &msg)) ? 0 : 1;
            wprintf(L"[%c] %s\n", rc == 0 ? L'+' : L'!', msg.c_str());
        } else {
            wprintf(L"[!] %s\n", msg.c_str());
            rc = 1;
        }
    } else {
        std::wstring dllPath = ExtractEmbeddedDll(&msg);
        rc = (!dllPath.empty() && LoadModIntoProcess(pid, dllPath, &msg)) ? 0 : 1;
        wprintf(L"[%c] %s\n", rc == 0 ? L'+' : L'!', msg.c_str());
    }

    if (fOut) fclose(fOut);
    return rc;
}

// ============================================================================
// Minimalist Flat Monochrome GUI (Black / White by OS Theme + Green Detected)
// ============================================================================

bool IsSystemDarkTheme() {
    DWORD val = 0;
    DWORD sz  = sizeof(val);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme",
                     RRF_RT_REG_DWORD, nullptr, &val, &sz) == ERROR_SUCCESS) {
        return val == 0;
    }
    return true;
}

struct GuiState {
    bool  DarkMode        = true;
    bool  LangZh          = true; // Default Chinese; toggleable via top-right slide switch
    DWORD Pid             = 0;
    bool  Loaded          = false;
    bool  VersionMismatch = false;
    bool  HoverMain       = false;
    bool  HoverUnload     = false;
    bool  HoverLang       = false;
    bool  PressMain       = false;
    bool  PressUnload     = false;

    RECT RectMainBtn{};
    RECT RectUnloadBtn{};
    RECT RectLangSwitch{};
};

GuiState g_Gui;

// Sharp flat vector D-Pad (no rounded corners, pure monochrome, DPI-scaled)
void DrawFlatDpad(Gdiplus::Graphics& g, float cx, float cy, float armLen, float armThick,
                  float S, Gdiplus::Color fg, Gdiplus::Color bg) {
    using namespace Gdiplus;

    const float halfT = armThick * 0.5f;
    SolidBrush fgBrush(fg);
    SolidBrush bgBrush(bg);
    Pen        fgPen(fg, 2.0f * S);

    // Horizontal bar: LEFT outline (inactive), RIGHT solid fg (active -> F8 Cash)
    g.DrawRectangle(&fgPen, cx - armLen, cy - halfT, armLen * 2.0f, armThick);
    g.FillRectangle(&fgBrush, cx + halfT, cy - halfT, armLen - halfT, armThick);

    // Vertical bar (filled solid fg -> UP & DOWN active)
    g.FillRectangle(&fgBrush, cx - halfT, cy - armLen, armThick, armLen * 2.0f);
    g.DrawRectangle(&fgPen,   cx - halfT, cy - armLen, armThick, armLen * 2.0f);

    // Center cutout square
    float inset = 2.0f * S;
    g.FillRectangle(&bgBrush, cx - halfT + inset, cy - halfT + inset, armThick - inset * 2.0f, armThick - inset * 2.0f);

    // UP arrow
    PointF upTri[3] = {
        { cx,             cy - armLen + 6.0f * S },
        { cx - 5.5f * S,  cy - armLen + 14.5f * S },
        { cx + 5.5f * S,  cy - armLen + 14.5f * S }
    };
    g.FillPolygon(&bgBrush, upTri, 3);

    // DOWN arrow
    PointF dnTri[3] = {
        { cx,             cy + armLen - 6.0f * S },
        { cx - 5.5f * S,  cy + armLen - 14.5f * S },
        { cx + 5.5f * S,  cy + armLen - 14.5f * S }
    };
    g.FillPolygon(&bgBrush, dnTri, 3);

    // RIGHT arrow
    PointF rtTri[3] = {
        { cx + armLen - 6.0f * S,  cy },
        { cx + armLen - 14.5f * S, cy - 5.5f * S },
        { cx + armLen - 14.5f * S, cy + 5.5f * S }
    };
    g.FillPolygon(&bgBrush, rtTri, 3);
}

float GetWindowDpiScale(HWND hwnd) {
    UINT dpi = 0;
    if (hwnd) {
        using FnGetDpiForWindow = UINT(WINAPI*)(HWND);
        static auto fn = reinterpret_cast<FnGetDpiForWindow>(
            GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
        if (fn) dpi = fn(hwnd);
    }
    if (dpi == 0) {
        using FnGetDpiForSystem = UINT(WINAPI*)();
        static auto fnSys = reinterpret_cast<FnGetDpiForSystem>(
            GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForSystem"));
        if (fnSys) dpi = fnSys();
    }
    if (dpi == 0) {
        HDC hdc = GetDC(nullptr);
        dpi = static_cast<UINT>(GetDeviceCaps(hdc, LOGPIXELSX));
        ReleaseDC(nullptr, hdc);
    }
    return (dpi > 0) ? (static_cast<float>(dpi) / 96.0f) : 1.0f;
}

void PaintGui(HWND hwnd) {
    using namespace Gdiplus;

    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);

    RECT rc{};
    GetClientRect(hwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    const float S = GetWindowDpiScale(hwnd);

    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP memBmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(memDC, memBmp);

    {
        Graphics g(memDC);
        g.SetSmoothingMode(SmoothingModeHighQuality);
        g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);

        const bool dark = g_Gui.DarkMode;
        const Color colBg    = dark ? Color(255, 24, 24, 27)    : Color(255, 250, 250, 250);
        const Color colFg    = dark ? Color(255, 228, 228, 231) : Color(255, 24, 24, 27);
        const Color colLine  = dark ? Color(255, 63, 63, 70)    : Color(255, 212, 212, 216);
        const Color colGreen = dark ? Color(255, 74, 222, 128)  : Color(255, 22, 163, 74);
        const Color colWarn  = dark ? Color(255, 251, 191, 36)  : Color(255, 180, 83, 9);

        SolidBrush bgBrush(colBg);
        SolidBrush fgBrush(colFg);
        SolidBrush greenBrush(colGreen);
        SolidBrush warnBrush(colWarn);
        Pen        fgPen(colFg, 1.5f * S);
        Pen        fgPenThick(colFg, 2.0f * S);
        Pen        linePen(colLine, 1.2f * S);
        Pen        greenPen(colGreen, 2.0f * S);

        g.FillRectangle(&bgBrush, 0, 0, w, h);

        FontFamily ff(L"Microsoft YaHei UI");
        Font fHeading(&ff, 13.5f * S, FontStyleBold, UnitPixel);
        Font fBody(&ff, 12.5f * S, FontStyleRegular, UnitPixel);
        Font fNote(&ff, 12.0f * S, FontStyleRegular, UnitPixel);
        Font fBtn(&ff, 16.0f * S, FontStyleBold, UnitPixel);
        Font fBtnSm(&ff, 13.5f * S, FontStyleBold, UnitPixel);

        StringFormat sfCenter;
        sfCenter.SetAlignment(StringAlignmentCenter);
        sfCenter.SetLineAlignment(StringAlignmentCenter);

        const float pad = 20.0f * S;
        const float cw  = static_cast<float>(w) - pad * 2.0f;
        const bool  zh  = g_Gui.LangZh;

        // 1. Process Detection Row (left) + Language Slide Toggle (top-right)
        const bool found = (g_Gui.Pid != 0);
        const float procY = 14.0f * S;

        if (found) {
            g.FillRectangle(&greenBrush, pad, procY + 3.0f * S, 10.0f * S, 10.0f * S);
            std::wstring pTxt = (zh ? L"游戏运行中  PID " : L"Game Running  PID ") + std::to_wstring(g_Gui.Pid) +
                                (g_Gui.Loaded ? (zh ? L"  [已加载]" : L"  [Active]")
                                              : (zh ? L"  [就绪]" : L"  [Ready]"));
            g.DrawString(pTxt.c_str(), -1, &fHeading, PointF(pad + 18.0f * S, procY), &greenBrush);
        } else {
            g.DrawRectangle(&fgPenThick, pad, procY + 3.0f * S, 10.0f * S, 10.0f * S);
            g.DrawString(zh ? L"等待游戏启动..." : L"Waiting for game...", -1, &fHeading,
                         PointF(pad + 18.0f * S, procY), &fgBrush);
        }

        // Top-right flat slide switch: [ 中 | EN ]
        {
            const float swW = 64.0f * S;
            const float swH = 22.0f * S;
            const float swX = pad + cw - swW;
            const float swY = procY - 2.0f * S;
            RectF rSw(swX, swY, swW, swH);
            g_Gui.RectLangSwitch = { (LONG)rSw.X, (LONG)rSw.Y, (LONG)(rSw.X + rSw.Width), (LONG)(rSw.Y + rSw.Height) };

            RectF rLeft(swX, swY, swW * 0.5f, swH);
            RectF rRight(swX + swW * 0.5f, swY, swW * 0.5f, swH);

            g.FillRectangle(&bgBrush, rSw);
            g.FillRectangle(&fgBrush, zh ? rLeft : rRight);
            g.DrawRectangle(g_Gui.HoverLang ? &fgPenThick : &fgPen, rSw);

            g.DrawString(L"中", -1, &fNote, rLeft,  &sfCenter, zh ? &bgBrush : &fgBrush);
            g.DrawString(L"EN", -1, &fNote, rRight, &sfCenter, zh ? &fgBrush : &bgBrush);
        }

        // Optional version notice (only shown if game exe updated/differs)
        float warnOff = 0.0f;
        if (found && g_Gui.VersionMismatch) {
            warnOff = 20.0f * S;
            g.DrawString(zh ? L"提示：检测到游戏更新，MOD 可能不可用"
                            : L"Notice: Game update detected, MOD may not work",
                         -1, &fNote, PointF(pad, procY + 22.0f * S), &warnBrush);
        }

        // 2. Compact Sharp Launch / Reload (+ Unload) Button
        const float btnY = 44.0f * S + warnOff;
        const float btnH = 44.0f * S;

        if (found && g_Gui.Loaded) {
            float unloadW = 86.0f * S;
            float gap     = 10.0f * S;
            float mainW   = cw - unloadW - gap;

            RectF rMain(pad, btnY, mainW, btnH);
            RectF rUnl(pad + mainW + gap, btnY, unloadW, btnH);
            g_Gui.RectMainBtn   = { (LONG)rMain.X, (LONG)rMain.Y, (LONG)(rMain.X + rMain.Width), (LONG)(rMain.Y + rMain.Height) };
            g_Gui.RectUnloadBtn = { (LONG)rUnl.X,  (LONG)rUnl.Y,  (LONG)(rUnl.X + rUnl.Width),   (LONG)(rUnl.Y + rUnl.Height) };

            bool invMain = g_Gui.HoverMain || g_Gui.PressMain;
            g.FillRectangle(invMain ? &fgBrush : &bgBrush, rMain);
            g.DrawRectangle(&fgPenThick, rMain);
            g.DrawString(zh ? L"重新加载" : L"Reload", -1, &fBtn, rMain, &sfCenter, invMain ? &bgBrush : &fgBrush);

            bool invUnl = g_Gui.HoverUnload || g_Gui.PressUnload;
            g.FillRectangle(invUnl ? &fgBrush : &bgBrush, rUnl);
            g.DrawRectangle(&fgPenThick, rUnl);
            g.DrawString(zh ? L"关闭" : L"Unload", -1, &fBtnSm, rUnl, &sfCenter, invUnl ? &bgBrush : &fgBrush);
        } else {
            RectF rMain(pad, btnY, cw, btnH);
            g_Gui.RectMainBtn   = { (LONG)rMain.X, (LONG)rMain.Y, (LONG)(rMain.X + rMain.Width), (LONG)(rMain.Y + rMain.Height) };
            g_Gui.RectUnloadBtn = { 0, 0, 0, 0 };

            if (found) {
                bool inv = g_Gui.HoverMain || g_Gui.PressMain;
                g.FillRectangle(inv ? &fgBrush : &greenBrush, rMain);
                g.DrawRectangle(inv ? &fgPenThick : &greenPen, rMain);
                g.DrawString(zh ? L"加载到游戏" : L"Load to Game", -1, &fBtn, rMain, &sfCenter, &bgBrush);
            } else {
                g.DrawRectangle(&fgPen, rMain);
                g.DrawString(zh ? L"请先启动游戏" : L"Launch Game First", -1, &fBtn, rMain, &sfCenter, &fgBrush);
            }
        }

        // Sharp horizontal divider
        const float divY = 102.0f * S + warnOff;
        g.DrawLine(&linePen, pad, divY, pad + cw, divY);

        // 3. Keybind Text (Left) + Gamepad D-Pad Diagram (Right)
        const float dpadCx = pad + cw - 46.0f * S;
        const float dpadCy = divY + 78.0f * S;
        DrawFlatDpad(g, dpadCx, dpadCy, 32.0f * S, 19.0f * S, S, colFg, colBg);

        RectF capRect(dpadCx - 46.0f * S, dpadCy + 38.0f * S, 92.0f * S, 20.0f * S);
        g.DrawString(zh ? L"手柄十字键" : L"D-Pad", -1, &fBody, capRect, &sfCenter, &fgBrush);

        // Row 1: Keyboard F1 / D-Pad Up
        g.DrawString(zh ? L"键盘 F1  /  十字键 ↑" : L"Key F1  /  D-Pad ↑",
                     -1, &fHeading, PointF(pad, divY + 12.0f * S), &fgBrush);
        g.DrawString(zh ? L"循环切换第一 / 第三人称视角" : L"Cycle 1st / 3rd Person Camera",
                     -1, &fBody, PointF(pad, divY + 32.0f * S), &fgBrush);

        // Row 2: Keyboard F6 / D-Pad Down
        g.DrawString(zh ? L"键盘 F6  /  十字键 ↓" : L"Key F6  /  D-Pad ↓",
                     -1, &fHeading, PointF(pad, divY + 62.0f * S), &fgBrush);
        g.DrawString(zh ? L"开关自动救援（若掉出舱外，会被自动拉回）" : L"Toggle Auto-Rescue (Saves Falls)",
                     -1, &fBody, PointF(pad, divY + 82.0f * S), &fgBrush);

        // Row 3: Keyboard F8 / D-Pad Right
        g.DrawString(zh ? L"键盘 F8  /  十字键 →" : L"Key F8  /  D-Pad →",
                     -1, &fHeading, PointF(pad, divY + 112.0f * S), &fgBrush);
        g.DrawString(zh ? L"手头现金 +1000（仅单人 / 房主可用）" : L"Add $1000 Cash (Solo / Host Only)",
                     -1, &fBody, PointF(pad, divY + 132.0f * S), &fgBrush);

        // Full-width single-line cooldown note at bottom
        g.DrawString(zh ? L"由于游戏机制限制，单次拉回后有30s冷却时间，过后自动救援可继续生效"
                        : L"Game enforces a 30s cooldown per rescue before auto-rescue triggers again.",
                     -1, &fNote, PointF(pad, divY + 164.0f * S), &fgBrush);
    }

    BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
    SelectObject(memDC, oldBmp);
    DeleteObject(memBmp);
    DeleteDC(memDC);
    EndPaint(hwnd, &ps);
}

void ApplyTitleBarTheme(HWND hwnd, bool dark) {
    BOOL d = dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &d, sizeof(d));
}

void RefreshState(HWND hwnd) {
    DWORD pid  = FindProcessId(kTargetProcess);
    bool  ld   = pid ? IsModuleLoaded(pid, kDllName) : false;
    bool  dark = IsSystemDarkTheme();
    if (dark != g_Gui.DarkMode) {
        g_Gui.DarkMode = dark;
        ApplyTitleBarTheme(hwnd, dark);
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    if (pid != g_Gui.Pid || ld != g_Gui.Loaded) {
        bool mismatch = pid ? !CheckGameVersionMatches(pid) : false;
        g_Gui.Pid             = pid;
        g_Gui.Loaded          = ld;
        g_Gui.VersionMismatch = mismatch;
        InvalidateRect(hwnd, nullptr, FALSE);
    }
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE:
        SetTimer(hwnd, kPollTimerId, 500, nullptr);
        RefreshState(hwnd);
        return 0;

    case WM_TIMER:
        if (wParam == kPollTimerId) RefreshState(hwnd);
        return 0;

    case WM_SETTINGCHANGE:
        RefreshState(hwnd);
        return 0;

    case WM_DPICHANGED: {
        const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
        if (suggested) {
            SetWindowPos(hwnd, nullptr,
                         suggested->left, suggested->top,
                         suggested->right - suggested->left,
                         suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_MOUSEMOVE: {
        POINT pt{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
        bool hm = (g_Gui.Pid != 0) && PtInRect(&g_Gui.RectMainBtn, pt);
        bool hu = (g_Gui.Pid != 0 && g_Gui.Loaded) && PtInRect(&g_Gui.RectUnloadBtn, pt);
        bool hl = PtInRect(&g_Gui.RectLangSwitch, pt) != 0;
        if (hm != g_Gui.HoverMain || hu != g_Gui.HoverUnload || hl != g_Gui.HoverLang) {
            g_Gui.HoverMain   = hm;
            g_Gui.HoverUnload = hu;
            g_Gui.HoverLang   = hl;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        SetCursor(LoadCursorW(nullptr, (hm || hu || hl) ? IDC_HAND : IDC_ARROW));
        return 0;
    }

    case WM_LBUTTONDOWN: {
        POINT pt{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
        if (PtInRect(&g_Gui.RectLangSwitch, pt)) {
            g_Gui.LangZh = !g_Gui.LangZh;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (g_Gui.Pid != 0 && PtInRect(&g_Gui.RectMainBtn, pt)) {
            g_Gui.PressMain = true;
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (g_Gui.Pid != 0 && g_Gui.Loaded && PtInRect(&g_Gui.RectUnloadBtn, pt)) {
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
            if (g_Gui.Loaded) {
                if (SignalUnload(g_Gui.Pid)) {
                    Sleep(150);
                    std::wstring dllPath = ExtractEmbeddedDll();
                    if (!dllPath.empty()) LoadModIntoProcess(g_Gui.Pid, dllPath);
                }
            } else {
                std::wstring dllPath = ExtractEmbeddedDll();
                if (!dllPath.empty()) LoadModIntoProcess(g_Gui.Pid, dllPath);
            }
            RefreshState(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (doUnload && g_Gui.Pid != 0) {
            SignalUnload(g_Gui.Pid);
            RefreshState(hwnd);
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

    using FnSetDpiCtx = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
    if (auto fnDpi = reinterpret_cast<FnSetDpiCtx>(
            GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext"))) {
        fnDpi(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    } else {
        SetProcessDPIAware();
    }
    g_Gui.DarkMode = IsSystemDarkTheme();

    Gdiplus::GdiplusStartupInput gdipIn;
    ULONG_PTR gdipToken = 0;
    Gdiplus::GdiplusStartup(&gdipToken, &gdipIn, nullptr);

    HICON hAppIcon = LoadIconW(hInst, MAKEINTRESOURCEW(kAppIconResId));
    HICON hAppIconSm = static_cast<HICON>(LoadImageW(
        hInst, MAKEINTRESOURCEW(kAppIconResId), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInst;
    wc.hIcon         = hAppIcon;
    wc.hIconSm       = hAppIconSm ? hAppIconSm : hAppIcon;
    wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"APBUCopilotLauncherWindow";
    RegisterClassExW(&wc);

    const float initScale = GetWindowDpiScale(nullptr);
    const int kWinW = static_cast<int>(436.0f * initScale + 0.5f);
    const int kWinH = static_cast<int>(298.0f * initScale + 0.5f);
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT wr{ 0, 0, kWinW, kWinH };
    AdjustWindowRect(&wr, style, FALSE);

    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    int ww = wr.right - wr.left;
    int wh = wr.bottom - wr.top;

    HWND hwnd = CreateWindowExW(
        0, wc.lpszClassName, L"APBU Copilot", style,
        (sw - ww) / 2, (sh - wh) / 2, ww, wh,
        nullptr, nullptr, hInst, nullptr);

    ApplyTitleBarTheme(hwnd, g_Gui.DarkMode);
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
