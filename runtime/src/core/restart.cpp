#include "core/restart.h"

#include <string>

#include "core/fatal.h"
#include "core/log.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace tox2 {

#if defined(_WIN32)

namespace {
// Holds the process id of the run to wait for.
constexpr const wchar_t* kAfterProcess = L"TOX2_AFTER_PROCESS";
}  // namespace

bool restartProgram() {
    const std::wstring program = executablePath().wstring();
    std::wstring command = GetCommandLineW();
    SetEnvironmentVariableW(kAfterProcess, std::to_wstring(GetCurrentProcessId()).c_str());
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION started{};
    const bool ok = CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                                   &startup, &started) != 0;
    SetEnvironmentVariableW(kAfterProcess, nullptr);
    if (!ok) {
        logWarn("tox2: restart: the program could not be started again (error {})", GetLastError());
        return false;
    }
    // Windows lets only the program in front hand that place on.
    AllowSetForegroundWindow(started.dwProcessId);
    CloseHandle(started.hThread);
    CloseHandle(started.hProcess);
    stopProcess(ExitCode::ProcessExit, "tox2: stop: restart");
}

void waitForEarlierRun() {
    std::wstring value(16, L'\0');
    const DWORD length = GetEnvironmentVariableW(kAfterProcess, value.data(), static_cast<DWORD>(value.size()));
    if (length == 0 || length >= value.size()) return;
    value.resize(length);
    SetEnvironmentVariableW(kAfterProcess, nullptr);
    const DWORD id = std::wcstoul(value.c_str(), nullptr, 10);
    const HANDLE earlier = OpenProcess(SYNCHRONIZE, FALSE, id);
    if (earlier == nullptr) return;  // already gone
    constexpr DWORD kLongestMs = 30000;
    WaitForSingleObject(earlier, kLongestMs);
    CloseHandle(earlier);
}

#else

bool restartProgram() { return false; }
void waitForEarlierRun() {}

#endif

}  // namespace tox2
