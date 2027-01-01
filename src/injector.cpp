#include <Windows.h>
#include <TlHelp32.h>
#include <cstdio>
#include <cwchar>
#include <string>

namespace {

constexpr const wchar_t* kTargetProcess   = L"TrashJet-Win64-Shipping.exe";
constexpr const wchar_t* kDllName         = L"APBUMod.dll";
constexpr const wchar_t* kUnloadEventName = L"Local\\APBUMod_UnloadEvent";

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

bool SignalUnload(DWORD pid) {
    if (!IsModuleLoaded(pid, kDllName)) {
        wprintf(L"[*] %s is not currently loaded.\n", kDllName);
        return true;
    }
    HANDLE hEv = OpenEventW(EVENT_MODIFY_STATE, FALSE, kUnloadEventName);
    if (!hEv) {
        wprintf(L"[!] Could not open unload event (err=%lu).\n", GetLastError());
        return false;
    }
    SetEvent(hEv);
    CloseHandle(hEv);

    wprintf(L"[*] Unload signal sent, waiting for %s to exit...\n", kDllName);
    for (int i = 0; i < 60; ++i) {
        if (!IsModuleLoaded(pid, kDllName)) {
            wprintf(L"[+] %s unloaded cleanly!\n", kDllName);
            return true;
        }
        Sleep(50);
    }
    wprintf(L"[!] Timed out waiting for %s to unload.\n", kDllName);
    return false;
}

bool InjectDll(DWORD pid, const std::wstring& dllPath) {
    if (IsModuleLoaded(pid, kDllName)) {
        wprintf(L"[!] %s is already loaded in PID %lu. Use --reload or --unload.\n", kDllName, pid);
        return true;
    }
    if (GetFileAttributesW(dllPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        wprintf(L"[!] DLL not found: %s\n", dllPath.c_str());
        return false;
    }

    HANDLE hProc = OpenProcess(
        PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
        PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
        FALSE, pid);
    if (!hProc) {
        wprintf(L"[!] OpenProcess failed (err=%lu).\n", GetLastError());
        return false;
    }

    size_t bytes = (dllPath.size() + 1) * sizeof(wchar_t);
    void* remoteMem = VirtualAllocEx(hProc, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remoteMem) {
        wprintf(L"[!] VirtualAllocEx failed (err=%lu).\n", GetLastError());
        CloseHandle(hProc);
        return false;
    }

    if (!WriteProcessMemory(hProc, remoteMem, dllPath.c_str(), bytes, nullptr)) {
        wprintf(L"[!] WriteProcessMemory failed (err=%lu).\n", GetLastError());
        VirtualFreeEx(hProc, remoteMem, 0, MEM_RELEASE);
        CloseHandle(hProc);
        return false;
    }

    auto loadLib = reinterpret_cast<LPTHREAD_START_ROUTINE>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));

    HANDLE hThread = CreateRemoteThread(hProc, nullptr, 0, loadLib, remoteMem, 0, nullptr);
    if (!hThread) {
        wprintf(L"[!] CreateRemoteThread failed (err=%lu).\n", GetLastError());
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

    if (IsModuleLoaded(pid, kDllName)) {
        wprintf(L"[+] Successfully injected %s into PID %lu!\n", kDllName, pid);
        return true;
    }
    wprintf(L"[!] LoadLibraryW finished (code=0x%lX) but module not found.\n", exitCode);
    return false;
}

} // namespace

int wmain(int argc, wchar_t* argv[]) {
    DWORD pid = FindProcessId(kTargetProcess);
    if (!pid) {
        wprintf(L"[!] Process %s is not running.\n", kTargetProcess);
        return 1;
    }
    wprintf(L"[*] Found %s (PID %lu)\n", kTargetProcess, pid);

    std::wstring mode = (argc > 1) ? argv[1] : L"--inject";
    std::wstring dllPath = GetDllFullPath();

    if (mode == L"--unload") {
        return SignalUnload(pid) ? 0 : 1;
    } else if (mode == L"--reload") {
        if (!SignalUnload(pid)) return 1;
        Sleep(100);
        return InjectDll(pid, dllPath) ? 0 : 1;
    } else {
        return InjectDll(pid, dllPath) ? 0 : 1;
    }
}
