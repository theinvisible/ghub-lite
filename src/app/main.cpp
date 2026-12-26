// ghub-lite -- lean alternative to Logitech G HUB for DPI and report rate.
//
// Single binary: static CRT, no external dependencies, system DLLs only.

#include "app/ipc.h"
#include "i18n/i18n.h"
#include "ui/dpi_panel.h"
#include "ui/main_window.h"
#include "ui/theme.h"

#include <windows.h>
#include <commctrl.h>

namespace {

using i18n::tr;

bool has_flag(const wchar_t* cmdline, const wchar_t* flag) {
    return cmdline && wcsstr(cmdline, flag) != nullptr;
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR cmdline, int) {
    // Until the settings are loaded; MainWindow::create() then applies the saved choice.
    i18n::set_language(i18n::kAuto);

    // Only one instance: a second one would compete for the same HID++ channel.
    HANDLE once = CreateMutexW(nullptr, TRUE, L"Local\\ghub-lite-single-instance");
    if (once && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND existing = FindWindowW(app::kWindowClass, nullptr)) {
            // Ask it to show itself instead of calling ShowWindow from here: in the notification
            // area it does not keep its window up to date and catches up in toggle_window(). Only
            // the process started last may hand over the foreground.
            DWORD pid = 0;
            GetWindowThreadProcessId(existing, &pid);
            AllowSetForegroundWindow(pid);
            PostMessageW(existing, WM_COMMAND, app::kCmdShow, 0);
        }
        return 0;
    }

    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ui::Theme::init_process();

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&icc);

    if (!ui::register_slider_class(inst)) return 1;
    if (!ui::MainWindow::register_class(inst)) return 1;

    ui::MainWindow window;
    if (!window.create(inst, has_flag(cmdline, L"--tray"))) {
        MessageBoxW(nullptr, tr(L"The window could not be created."), L"ghub-lite",
                    MB_ICONERROR | MB_OK);
        return 1;
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(window.hwnd(), &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (once) CloseHandle(once);
    return static_cast<int>(msg.wParam);
}
