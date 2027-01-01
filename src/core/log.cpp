#include "core/log.h"

#include <Windows.h>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <share.h>
#include <string>

namespace core {

namespace {
std::mutex g_LogMutex;
FILE*      g_LogFile = nullptr;

std::string GetLogPath() {
    char buf[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableA("LOCALAPPDATA", buf, MAX_PATH);
    std::string dir = (n > 0 && n < MAX_PATH) ? (std::string(buf) + "\\APBUCopilot") : ".";
    CreateDirectoryA(dir.c_str(), nullptr);
    return dir + "\\apbu_copilot.log";
}
} // namespace

void Log(const char* fmt, ...) {
    std::lock_guard<std::mutex> lock(g_LogMutex);
    if (!g_LogFile) {
        std::string path = GetLogPath();
        g_LogFile = _fsopen(path.c_str(), "a", _SH_DENYNO);
    }
    if (!g_LogFile) return;

    SYSTEMTIME st;
    GetLocalTime(&st);
    fprintf(g_LogFile, "[%02d:%02d:%02d.%03d] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);

    va_list args;
    va_start(args, fmt);
    vfprintf(g_LogFile, fmt, args);
    va_end(args);

    fprintf(g_LogFile, "\n");
    fflush(g_LogFile);
}

void CloseLog() {
    std::lock_guard<std::mutex> lock(g_LogMutex);
    if (g_LogFile) {
        fclose(g_LogFile);
        g_LogFile = nullptr;
    }
}

} // namespace core
