// ghub-lite-setup -- per-user installer.
//
// Installs to %LOCALAPPDATA%\Programs\ghub-lite, creates a Start menu entry and an entry under
// "Apps & Features". Everything under HKCU and in the user profile, hence without admin
// rights -- in line with ghub-lite itself, which also runs asInvoker.
//
//   ghub-lite-setup.exe              wizard to install or update, see wizard.h
//   ghub-lite-setup.exe /quiet       without asking (after every build)
//   uninstall.exe /uninstall [/quiet]
//
// The wizard compares versions and warns before replacing a newer one. /quiet does not: whoever
// calls it from a script has chosen the version.
//
// A running instance is closed through its exit command beforehand, never forcibly: only then
// does it reset the devices (onboard mode, G-keys). See CLAUDE.md, pitfall 6.

#include "app/settings.h"
#include "i18n/i18n.h"
#include "setup/engine.h"
#include "setup/wizard.h"

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>

#include <cwchar>

namespace {

// Exit code for scripts: 0 = done, 1 = cancelled, 2 = error.
constexpr int kExitOk = 0, kExitCancel = 1, kExitError = 2;

bool has_flag(int argc, wchar_t** argv, const wchar_t* name) {
    for (int i = 1; i < argc; ++i) {
        const wchar_t* a = argv[i];
        while (*a == L'/' || *a == L'-') ++a;   // treat /quiet, -quiet and --quiet alike
        if (_wcsicmp(a, name) == 0) return true;
    }
    return false;
}

void show_error(const std::wstring& text) {
    MessageBoxW(nullptr, text.c_str(), setup::kTitle, MB_ICONERROR | MB_OK);
}

// Even /quiet reports errors in a message box: after a double click there is no console, and a
// script still gets the exit code.
int run_quiet(bool remove) {
    const setup::Progress ignore = [](int, const wchar_t*) {};

    // Autostart stays as it is -- it is merely redirected to the installed path. Otherwise it
    // might still point to the build directory today.
    const setup::Result r = remove ? setup::run_uninstall(ignore)
                                   : setup::run_install(app::read_autostart(), ignore);
    if (!r.message.empty()) show_error(r.message);
    if (!r.ok) return kExitError;

    // Only if one was running before -- and then the way it is started at logon.
    if (!remove && r.was_running) setup::launch_app(true);
    return kExitOk;
}

int run_wizard(bool remove) {
    switch (setup::run_wizard(remove)) {
        case setup::Outcome::Done:   return kExitOk;
        case setup::Outcome::Failed: return kExitError;
        default:                     return kExitCancel;
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int) {
    // The setup typically runs from the download folder, where anybody may have put a DLL. The
    // linker flag /DEPENDENTLOADFLAG in CMakeLists.txt does the same for the static imports.
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    i18n::set_language(i18n::kAuto);

    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const bool quiet = argv && has_flag(argc, argv, L"quiet");
    const bool remove = argv && has_flag(argc, argv, L"uninstall");
    if (argv) LocalFree(argv);

    // For IShellLink. The wizard's worker thread initialises COM for itself.
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int rc = quiet ? run_quiet(remove) : run_wizard(remove);

    if (remove && rc == kExitOk) {
        const setup::Result r = setup::remove_program_folder();
        if (!r.ok) { show_error(r.message); rc = kExitError; }
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return rc;
}
