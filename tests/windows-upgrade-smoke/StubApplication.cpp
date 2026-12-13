// Small Win32 replacement for the user-facing UI, enabling automated
// launcher/rollback checks without starting a chat client or logging in.
#include <windows.h>
#include <shellapi.h>
#include <string>
#include "../../sources/update/win/WinUpdateHelpers.h"

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
#ifdef FAIL_STARTUP
    return 19;
#else
    const auto install = MatterLeastUpdate::versionedInstall();
    const int redirect = MatterLeastUpdate::redirectStaleVersion(install);
    if (redirect >= 0) return redirect;
    int argc = 0;
    LPWSTR* args = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!args) return 20;
    std::wstring probe, launchMarker;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::wstring(args[i]) == L"--matterleast-update-probe-file")
            probe = args[i + 1];
        if (std::wstring(args[i]) == L"--smoke-launch-marker")
            launchMarker = args[i + 1];
    }
    LocalFree(args);
    if (!launchMarker.empty()) {
        HANDLE file = CreateFileW(launchMarker.c_str(), GENERIC_WRITE, 0, nullptr,
                                  CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return 25;
        const auto& id = install.identity;
        DWORD written = 0;
        const DWORD size = DWORD(id.size() * sizeof(wchar_t));
        const BOOL success = WriteFile(file, id.data(), size, &written, nullptr);
        CloseHandle(file);
        if (!success || written != size) return 26;
    }
    if (!probe.empty()) {
        HANDLE file = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr,
                                  CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return 21;
        DWORD written = 0;
        const BOOL success = WriteFile(file, "ok", 2, &written, nullptr);
        CloseHandle(file);
        if (!success || written != 2) return 22;
    }
    return 0;
#endif
}
