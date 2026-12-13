// Exercise the actual Win32 property stores, not an imitation of Explorer.
#include "../../sources/update/win/WinShellIdentity.h"
#include <iostream>

using namespace MatterLeastUpdate;

static bool equals(IPropertyStore* store, const PROPERTYKEY& key, const std::wstring& expected)
{
    PROPVARIANT value {};
    const auto result = store->GetValue(key, &value);
    const bool equal = SUCCEEDED(result) && value.vt == VT_LPWSTR
        && value.pwszVal && expected == value.pwszVal;
    if (!equal) {
        std::wcerr << L"Property " << key.pid << L": HRESULT=0x"
                   << std::hex << result << L", vt=" << std::dec << value.vt
                   << L", expected=[" << expected << L"]";
        if (value.vt == VT_LPWSTR && value.pwszVal)
            std::wcerr << L", actual=[" << value.pwszVal << L"]";
        std::wcerr << std::endl;
    }
    PropVariantClear(&value);
    return equal;
}

int wmain(int argc, wchar_t** argv)
{
    if (argc != 3 && argc != 4) return 1;
    const std::wstring launcher = argv[1], shortcut = argv[2];
    ShellApartment apartment;
    if (!apartment.usable()) return 2;
    {
        IShellLinkW* raw = nullptr;
        if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&raw)))) return 3;
        const ComPtr<IShellLinkW> link(raw);
        IPersistFile* rawFile = nullptr;
        if (FAILED(link->QueryInterface(IID_PPV_ARGS(&rawFile)))) return 4;
        const ComPtr<IPersistFile> file(rawFile);
        if (FAILED(link->SetPath(launcher.c_str()))) return 5;
        if (argc == 4) {
            const auto args = L"--smoke-launch-marker " + quote(argv[3]);
            if (FAILED(link->SetArguments(args.c_str()))) return 5;
        }
        if (FAILED(file->Save(shortcut.c_str(), TRUE))) return 5;
    }
    const auto stamp = setShortcutShellIdentity(shortcut, launcher);
    if (FAILED(stamp)) {
        std::wcerr << L"Shortcut stamp failed: HRESULT=0x" << std::hex << stamp
                   << L", launcher=[" << launcher << L"], link=[" << shortcut << L"]\n";
        return 6;
    }
    // Do not reload into the ShellLink that originally created the file:
    // it may still retain its original property cache. Verify persistence
    // independently, as a new Shell consumer would.
    IShellLinkW* raw = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&raw)))) return 7;
    const ComPtr<IShellLinkW> link(raw);
    IPersistFile* rawFile = nullptr;
    if (FAILED(link->QueryInterface(IID_PPV_ARGS(&rawFile)))) return 7;
    const ComPtr<IPersistFile> file(rawFile);
    if (FAILED(file->Load(shortcut.c_str(), STGM_READ))) return 7;
    IPropertyStore* rawStore = nullptr;
    if (FAILED(link->QueryInterface(IID_PPV_ARGS(&rawStore)))) return 8;
    const ComPtr<IPropertyStore> store(rawStore);
    if (!equals(store.get(), PKEY_AppUserModel_ID, AppUserModelId)) return 9;
    wchar_t target[32768] {};
    if (FAILED(link->GetPath(target, int(std::size(target)), nullptr, 0))
        || !sameShellTarget(target, launcher)) {
        std::wcerr << L"Shortcut target mismatch: [" << target
                   << L"] vs [" << launcher << L"]\n";
        return 10;
    }
    // The short spelling, when available, must be accepted too. The link's
    // stored target is left untouched. A genuinely different target is rejected.
    wchar_t shortPath[32768] {};
    const auto shortLength = GetShortPathNameW(launcher.c_str(), shortPath,
                                               DWORD(std::size(shortPath)));
    if (shortLength && shortLength < std::size(shortPath)
        && FAILED(setShortcutShellIdentity(shortcut, shortPath))) return 15;
    if (SUCCEEDED(setShortcutShellIdentity(shortcut, launcher + L".other"))) return 11;

    if (FAILED(SetCurrentProcessExplicitAppUserModelID(AppUserModelId))) return 12;
    HWND window = CreateWindowExW(0, L"STATIC", L"MatterLeast test", WS_OVERLAPPEDWINDOW,
                                  0, 0, 100, 100, nullptr, nullptr, nullptr, nullptr);
    if (!window) return 13;
    const auto set = setWindowShellIdentity(window, launcher);
    IPropertyStore* rawWindow = nullptr;
    const auto get = SHGetPropertyStoreForWindow(window, IID_PPV_ARGS(&rawWindow));
    bool valid = false;
    if (SUCCEEDED(set) && SUCCEEDED(get)) {
        const ComPtr<IPropertyStore> windowStore(rawWindow);
        valid = equals(windowStore.get(), PKEY_AppUserModel_ID, AppUserModelId)
            && equals(windowStore.get(), PKEY_AppUserModel_RelaunchCommand, quote(launcher))
            && equals(windowStore.get(), PKEY_AppUserModel_RelaunchDisplayNameResource, L"MatterLeast")
            && equals(windowStore.get(), PKEY_AppUserModel_RelaunchIconResource, launcher + L",0");
    } else if (rawWindow) {
        rawWindow->Release();
    }
    DestroyWindow(window);
    if (!valid) return 14;
    std::cout << "PASS: ShellLink target and AppUserModelID, HWND relaunch properties\n";
    return 0;
}
