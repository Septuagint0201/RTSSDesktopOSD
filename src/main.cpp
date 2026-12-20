#include <objbase.h>
#include <shellapi.h>

#include "App.h"

namespace {

// "--dump <file>": render one frame to a raw BGRA file and exit (diagnostics).
std::wstring DumpArgument() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring path;
    for (int i = 1; argv && i + 1 < argc; ++i)
        if (lstrcmpiW(argv[i], L"--dump") == 0) path = argv[i + 1];
    if (argv) LocalFree(argv);
    return path;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    // Per-monitor DPI awareness also comes from the manifest; this covers builds without it.
    using SetDpiCtxFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
    if (auto fn = LoadProc<SetDpiCtxFn>(L"user32.dll", "SetProcessDpiAwarenessContext"))
        fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    const std::wstring dump = DumpArgument();
    if (!dump.empty()) {
        App app;
        return app.Init(inst, dump) ? 0 : 1;
    }

    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\RTSSDesktopOSD.Instance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        // Ask the running instance to show itself. Its control window handle is published in
        // a named mapping (FindWindow is not reliable across all launch contexts).
        HWND other = nullptr;
        if (HANDLE m = OpenFileMappingW(FILE_MAP_READ, FALSE, App::kInstanceMapping)) {
            if (const auto* p = static_cast<const uint64_t*>(MapViewOfFile(m, FILE_MAP_READ, 0, 0, sizeof(uint64_t)))) {
                other = reinterpret_cast<HWND>(static_cast<uintptr_t>(*p));
                UnmapViewOfFile(p);
            }
            CloseHandle(m);
        }
        if (!other) other = FindWindowW(App::kCtrlClass, nullptr);
        if (other) PostMessageW(other, App::kMsgShowInstance, 0, 0);
        if (mutex) CloseHandle(mutex);
        return 0;
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);  // for ShellExecute / dialogs
    int code = 1;
    {
        App app;
        if (app.Init(inst)) {
            MSG msg;
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            code = static_cast<int>(msg.wParam);
        } else {
            MessageBoxW(nullptr, L"RTSS Desktop OSD failed to initialise (Direct2D/DirectWrite unavailable?).",
                        L"RTSS Desktop OSD", MB_ICONERROR);
        }
    }
    CoUninitialize();
    if (mutex) CloseHandle(mutex);
    return code;
}
