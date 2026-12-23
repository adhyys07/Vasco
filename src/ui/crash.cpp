#include "ui/crash.h"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <ctime>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace {

char g_exe[1024] = {0};
bool g_recovered = false;
std::time_t g_started = 0;
volatile std::sig_atomic_t g_handling = 0;

void relaunch() {
    if (g_handling) return;
    g_handling = 1;
    if (!g_exe[0] || (g_recovered && std::time(nullptr) - g_started < 30)) return;
#ifdef _WIN32
    char command[1200];
    std::snprintf(command, sizeof(command), "\"%s\" --recovered", g_exe);
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (CreateProcessA(nullptr, command, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
#else
    pid_t pid = fork();
    if (pid == 0) {
        execl(g_exe, g_exe, "--recovered", (char*)nullptr);
        _exit(127);
    }
#endif
}

void on_signal(int sig) {
    std::fprintf(stderr, "Vasco crashed (signal %d), restarting\n", sig);
    relaunch();
    std::_Exit(3);
}

#ifdef _WIN32
LONG WINAPI on_exception(EXCEPTION_POINTERS* info) {
    std::fprintf(stderr, "Vasco crashed (exception 0x%08lX), restarting\n",
                 info && info->ExceptionRecord ? (unsigned long)info->ExceptionRecord->ExceptionCode : 0ul);
    relaunch();
    return EXCEPTION_EXECUTE_HANDLER;
}
#endif

}  // namespace

void install_crash_handler(const std::string& exe, bool recovered) {
    std::snprintf(g_exe, sizeof(g_exe), "%s", exe.c_str());
    g_recovered = recovered;
    g_started = std::time(nullptr);
#ifdef _WIN32
    SetUnhandledExceptionFilter(on_exception);
#else
    std::signal(SIGSEGV, on_signal);
    std::signal(SIGBUS, on_signal);
    std::signal(SIGILL, on_signal);
    std::signal(SIGFPE, on_signal);
#endif
    std::signal(SIGABRT, on_signal);
}
