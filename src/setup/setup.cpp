// ghub-lite-setup -- per-user installer.
//
// Installs to %LOCALAPPDATA%\Programs\ghub-lite, creates a Start menu entry and an entry under
// "Apps & Features". Everything under HKCU and in the user profile, hence without admin
// rights -- in line with ghub-lite itself, which also runs asInvoker.
//
//   ghub-lite-setup.exe              install or update after asking
//   ghub-lite-setup.exe /quiet       without asking (after every build)
//   uninstall.exe /uninstall [/quiet]
//
// The dialog compares versions and warns before replacing a newer one. /quiet does not: whoever
// calls it from a script has chosen the version.
//
// A running instance is closed through its exit command beforehand, never forcibly: only then
// does it reset the devices (onboard mode, G-keys). See CLAUDE.md, pitfall 6.

#include "app/ipc.h"
#include "app/settings.h"
#include "i18n/i18n.h"
#include "version.h"

#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <array>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>

namespace {

using i18n::tr;

constexpr wchar_t kTitle[]        = L"ghub-lite Setup";
constexpr wchar_t kVersion[]      = L"" GL_VERSION;
constexpr wchar_t kUninstallKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\ghub-lite";
constexpr wchar_t kAppExe[]       = L"ghub-lite.exe";
constexpr wchar_t kUninstallExe[] = L"uninstall.exe";
constexpr wchar_t kShortcut[]     = L"ghub-lite.lnk";
constexpr wchar_t kDirSuffix[]    = L"\\Programs\\ghub-lite";

// Exit code for scripts: 0 = done, 1 = cancelled, 2 = error.
constexpr int kExitOk = 0, kExitCancel = 1, kExitError = 2;

std::wstring known_folder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_CREATE, nullptr, &p))) out = p;
    CoTaskMemFree(p);
    return out;
}

// Always built afresh, never read from the registry: the uninstaller deletes this directory
// recursively, a planted path would be fatal.
std::wstring install_dir() {
    const std::wstring base = known_folder(FOLDERID_LocalAppData);
    return base.empty() ? std::wstring() : base + kDirSuffix;
}

std::wstring shortcut_path() {
    const std::wstring programs = known_folder(FOLDERID_Programs);
    return programs.empty() ? std::wstring() : programs + L"\\" + kShortcut;
}

std::wstring error_text(DWORD code) {
    wchar_t* buf = nullptr;
    const DWORD n = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, code, 0, reinterpret_cast<wchar_t*>(&buf), 0, nullptr);
    std::wstring msg = (n && buf) ? std::wstring(buf, n)
                                  : std::wstring(tr(L"unknown error"));
    if (buf) LocalFree(buf);
    while (!msg.empty() && (msg.back() == L'\r' || msg.back() == L'\n')) msg.pop_back();
    return msg + L" [" + std::to_wstring(code) + L"]";
}

void show_error(const std::wstring& text) {
    MessageBoxW(nullptr, text.c_str(), kTitle, MB_ICONERROR | MB_OK);
}

bool has_flag(int argc, wchar_t** argv, const wchar_t* name) {
    for (int i = 1; i < argc; ++i) {
        const wchar_t* a = argv[i];
        while (*a == L'/' || *a == L'-') ++a;   // treat /quiet, -quiet and --quiet alike
        if (_wcsicmp(a, name) == 0) return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Running instance
// ---------------------------------------------------------------------------

enum class CloseResult { NotRunning, Closed, Timeout };

CloseResult close_running_instance() {
    HWND wnd = FindWindowW(app::kWindowClass, nullptr);
    if (!wnd) return CloseResult::NotRunning;

    DWORD pid = 0;
    GetWindowThreadProcessId(wnd, &pid);
    HANDLE proc = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;

    PostMessageW(wnd, WM_COMMAND, app::kCmdExit, 0);

    // Wait for the process, not for the window: the window is gone before the cleanup path has
    // reset the devices and released the exe.
    if (proc) {
        const DWORD w = WaitForSingleObject(proc, 15000);
        CloseHandle(proc);
        return w == WAIT_OBJECT_0 ? CloseResult::Closed : CloseResult::Timeout;
    }
    for (int i = 0; i < 150 && IsWindow(wnd); ++i) Sleep(100);
    return IsWindow(wnd) ? CloseResult::Timeout : CloseResult::Closed;
}

bool close_or_complain(CloseResult* result = nullptr) {
    const CloseResult r = close_running_instance();
    if (result) *result = r;
    if (r != CloseResult::Timeout) return true;
    show_error(tr(L"ghub-lite is still running and did not exit within 15 seconds.\n\n"
                  L"Please exit it through its notification area icon and start the setup again."));
    return false;
}

void launch(const std::wstring& exe, const std::wstring& dir, bool tray) {
    ShellExecuteW(nullptr, L"open", exe.c_str(), tray ? L"--tray" : nullptr, dir.c_str(),
                  SW_SHOWNORMAL);
}

// ---------------------------------------------------------------------------
// Install
// ---------------------------------------------------------------------------

bool write_payload(const std::wstring& target, std::wstring* err) {
    HRSRC res = FindResourceW(nullptr, L"PAYLOAD", RT_RCDATA);
    HGLOBAL mem = res ? LoadResource(nullptr, res) : nullptr;
    const void* data = mem ? LockResource(mem) : nullptr;
    const DWORD size = res ? SizeofResource(nullptr, res) : 0;
    if (!data || size == 0) {
        *err = tr(L"The setup does not contain a program file.");
        return false;
    }

    // Write next to it first, then replace: that way an interrupted write does not leave half a
    // ghub-lite.exe behind.
    const std::wstring tmp = target + L".new";
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        *err = tr(L"Could not create the file: ") + error_text(GetLastError());
        return false;
    }
    DWORD written = 0;
    const BOOL ok = WriteFile(f, data, size, &written, nullptr);
    const DWORD code = GetLastError();
    CloseHandle(f);
    if (!ok || written != size) {
        DeleteFileW(tmp.c_str());
        *err = tr(L"Could not write the file: ") + error_text(code);
        return false;
    }
    if (!MoveFileExW(tmp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        const DWORD mcode = GetLastError();
        DeleteFileW(tmp.c_str());
        *err = tr(L"Could not replace ghub-lite.exe: ") + error_text(mcode);
        return false;
    }
    return true;
}

bool create_shortcut(const std::wstring& lnk, const std::wstring& target, const std::wstring& dir) {
    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))))
        return false;
    link->SetPath(target.c_str());
    link->SetWorkingDirectory(dir.c_str());
    link->SetIconLocation(target.c_str(), 0);
    link->SetDescription(tr(L"DPI, report rate and G-keys for Logitech devices"));

    IPersistFile* file = nullptr;
    HRESULT hr = link->QueryInterface(IID_PPV_ARGS(&file));
    if (SUCCEEDED(hr)) {
        hr = file->Save(lnk.c_str(), TRUE);
        file->Release();
    }
    link->Release();
    return SUCCEEDED(hr);
}

DWORD file_size_kb(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) return 0;
    return static_cast<DWORD>((fa.nFileSizeLow + 1023) / 1024);
}

bool write_uninstall_entry(const std::wstring& dir) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kUninstallKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr,
                        &key, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    bool ok = true;
    auto sz = [&](const wchar_t* name, const std::wstring& value) {
        ok &= RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                             static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
    };
    auto dword = [&](const wchar_t* name, DWORD value) {
        ok &= RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value),
                             sizeof(value)) == ERROR_SUCCESS;
    };

    const std::wstring app = dir + L"\\" + kAppExe;
    const std::wstring uninstall = L"\"" + dir + L"\\" + kUninstallExe + L"\" /uninstall";
    sz(L"DisplayName", L"ghub-lite");
    sz(L"DisplayVersion", kVersion);
    sz(L"DisplayIcon", app);
    sz(L"InstallLocation", dir);
    sz(L"UninstallString", uninstall);
    sz(L"QuietUninstallString", uninstall + L" /quiet");
    dword(L"NoModify", 1);
    dword(L"NoRepair", 1);
    dword(L"EstimatedSize", file_size_kb(app) + file_size_kb(dir + L"\\" + kUninstallExe));
    RegCloseKey(key);
    return ok;
}

// What installing this setup's version amounts to, given what is already there.
enum class Action { Install, Update, Reinstall, Downgrade };

struct Existing {
    Action action = Action::Install;
    std::wstring version;   // empty if the installed exe does not carry one
};

// The numeric version from an exe's version resource, all zero if it has none. Read by hand
// instead of through version.dll: that one is not a KnownDLL, so Windows would load it from the
// folder the setup was downloaded to if somebody had put one there.
std::array<unsigned, 3> exe_version(const std::wstring& path) {
    std::array<unsigned, 3> v{};
    HMODULE mod = LoadLibraryExW(path.c_str(), nullptr,
                                 LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!mod) return v;

    HRSRC res = FindResourceW(mod, MAKEINTRESOURCEW(VS_VERSION_INFO), RT_VERSION);
    HGLOBAL mem = res ? LoadResource(mod, res) : nullptr;
    const auto* data = mem ? static_cast<const BYTE*>(LockResource(mem)) : nullptr;

    // VS_VERSIONINFO: three WORDs, the key L"VS_VERSION_INFO" and padding, then the fixed part.
    constexpr DWORD kFixedOffset = 40;
    VS_FIXEDFILEINFO info{};
    if (data && SizeofResource(mod, res) >= kFixedOffset + sizeof(info)) {
        memcpy(&info, data + kFixedOffset, sizeof(info));
        if (info.dwSignature == VS_FFI_SIGNATURE)
            v = {HIWORD(info.dwFileVersionMS), LOWORD(info.dwFileVersionMS),
                 HIWORD(info.dwFileVersionLS)};
    }
    FreeLibrary(mod);   // otherwise the file could not be replaced
    return v;
}

// Asks the exe itself rather than the registry: the entry there may be stale or missing, and it
// is the exe that gets replaced.
Existing find_existing(const std::wstring& app) {
    Existing e;
    if (GetFileAttributesW(app.c_str()) == INVALID_FILE_ATTRIBUTES) return e;
    e.action = Action::Update;

    const auto have = exe_version(app);
    if (have == std::array<unsigned, 3>{}) return e;
    e.version = std::to_wstring(have[0]) + L"." + std::to_wstring(have[1]) + L"." +
                std::to_wstring(have[2]);

    const std::array<unsigned, 3> ours{GL_VERSION_MAJOR, GL_VERSION_MINOR, GL_VERSION_PATCH};
    if (have == ours) e.action = Action::Reinstall;
    else if (have > ours) e.action = Action::Downgrade;
    return e;
}

// Returns false = cancelled. autostart is input and output (check box in the dialog).
bool ask_install(const std::wstring& dir, const Existing& existing, bool* autostart) {
    wchar_t instruction[128];
    const wchar_t* button = nullptr;
    const wchar_t* old = existing.version.c_str();
    switch (existing.action) {
        case Action::Install:
            swprintf(instruction, 128, tr(L"Install ghub-lite %s"), kVersion);
            button = tr(L"Install");
            break;
        case Action::Update:
            if (existing.version.empty())
                swprintf(instruction, 128, tr(L"Update ghub-lite to %s"), kVersion);
            else
                swprintf(instruction, 128, tr(L"Update ghub-lite from %s to %s"), old, kVersion);
            button = tr(L"Update");
            break;
        case Action::Reinstall:
            swprintf(instruction, 128, tr(L"Reinstall ghub-lite %s"), kVersion);
            button = tr(L"Reinstall");
            break;
        case Action::Downgrade:
            swprintf(instruction, 128, tr(L"Replace ghub-lite %s with the older version %s?"),
                     old, kVersion);
            button = tr(L"Install older version");
            break;
    }
    const bool downgrade = existing.action == Action::Downgrade;
    const std::wstring content = tr(L"Target: ") + dir +
        tr(L"\n\nNo admin rights are needed. A running ghub-lite is closed cleanly beforehand and "
           L"restarted afterwards. The settings are kept.");

    const TASKDIALOG_BUTTON buttons[] = {{IDOK, button}};

    TASKDIALOGCONFIG tdc{};
    tdc.cbSize = sizeof(tdc);
    tdc.hInstance = GetModuleHandleW(nullptr);
    tdc.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | (*autostart ? TDF_VERIFICATION_FLAG_CHECKED : 0);
    tdc.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    tdc.pszWindowTitle = kTitle;
    tdc.pszMainIcon = downgrade ? TD_WARNING_ICON : MAKEINTRESOURCEW(1);
    tdc.pszMainInstruction = instruction;
    tdc.pszContent = content.c_str();
    tdc.pButtons = buttons;
    tdc.cButtons = 1;
    tdc.nDefaultButton = downgrade ? IDCANCEL : IDOK;
    tdc.pszVerificationText = tr(L"Start at sign-in");

    int pressed = 0;
    BOOL checked = FALSE;
    if (FAILED(TaskDialogIndirect(&tdc, &pressed, nullptr, &checked))) return false;
    *autostart = checked != FALSE;
    return pressed == IDOK;
}

int install(bool quiet) {
    const std::wstring dir = install_dir();
    if (dir.empty()) {
        show_error(tr(L"Could not determine the %LOCALAPPDATA% folder."));
        return kExitError;
    }
    const std::wstring app = dir + L"\\" + kAppExe;

    // In quiet mode autostart stays as it is -- it is merely redirected to the installed path.
    // Otherwise it might still point to the build directory today.
    bool autostart = app::read_autostart();
    if (!quiet && !ask_install(dir, find_existing(app), &autostart)) return kExitCancel;

    CloseResult closed = CloseResult::NotRunning;
    if (!close_or_complain(&closed)) return kExitError;

    if (SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr) != ERROR_SUCCESS &&
        GetFileAttributesW(dir.c_str()) == INVALID_FILE_ATTRIBUTES) {
        show_error(tr(L"Could not create the target folder:\n") + dir);
        return kExitError;
    }

    std::wstring err;
    if (!write_payload(app, &err)) { show_error(err); return kExitError; }

    // Put ourselves next to it as the uninstaller. If the setup is already running from there
    // (reinstalling out of uninstall.exe), there is nothing to copy.
    const std::wstring self = app::exe_path();
    const std::wstring uninstaller = dir + L"\\" + kUninstallExe;
    if (_wcsicmp(self.c_str(), uninstaller.c_str()) != 0 &&
        !CopyFileW(self.c_str(), uninstaller.c_str(), FALSE)) {
        show_error(tr(L"Could not store the uninstaller: ") + error_text(GetLastError()));
        return kExitError;
    }

    // The following steps are convenience: if they fail, ghub-lite is still usable.
    std::wstring warnings;
    const std::wstring lnk = shortcut_path();
    if (lnk.empty() || !create_shortcut(lnk, app, dir))
        warnings += tr(L"\n• Start menu entry");
    if (!write_uninstall_entry(dir))
        warnings += tr(L"\n• Entry under “Apps & Features”");
    if (!app::write_autostart(autostart, app)) warnings += L"\n• Autostart";
    if (!warnings.empty())
        show_error(
            tr(L"ghub-lite is installed, but the following could not be set up:") + warnings);

    // Interactively with a window as visible confirmation; quietly only if one was running
    // before -- and then the way it is started at logon.
    if (!quiet) launch(app, dir, false);
    else if (closed == CloseResult::Closed) launch(app, dir, true);
    return kExitOk;
}

// ---------------------------------------------------------------------------
// Uninstall
// ---------------------------------------------------------------------------

// The running uninstall.exe cannot delete itself. A hidden cmd waits briefly until this
// process has ended and then clears the folder away.
bool schedule_dir_removal(const std::wstring& dir) {
    // Last safeguard before rmdir /s: only exactly our folder, and nothing that could break open
    // the command line.
    const size_t suffix_len = wcslen(kDirSuffix);
    if (dir.size() <= suffix_len ||
        _wcsicmp(dir.c_str() + dir.size() - suffix_len, kDirSuffix) != 0 ||
        dir.find_first_of(L"\"%&|<>^") != std::wstring::npos) {
        return false;
    }

    wchar_t sys[MAX_PATH] = {};
    if (!GetSystemDirectoryW(sys, MAX_PATH)) return false;
    const std::wstring cmd_exe = std::wstring(sys) + L"\\cmd.exe";
    std::wstring cmdline = L"\"" + cmd_exe + L"\" /d /c ping -n 3 127.0.0.1 >nul & rmdir /s /q \"" + dir + L"\"";

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    // Working directory deliberately outside the folder, otherwise cmd itself keeps it in use.
    if (!CreateProcessW(cmd_exe.c_str(), cmdline.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, sys, &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

int uninstall(bool quiet) {
    const std::wstring dir = install_dir();
    if (dir.empty()) {
        show_error(tr(L"Could not determine the %LOCALAPPDATA% folder."));
        return kExitError;
    }

    if (!quiet &&
        MessageBoxW(nullptr,
                    tr(L"Remove ghub-lite?\n\nThe settings in %APPDATA%\\ghub-lite are kept and "
                       L"will be used again if you reinstall it."),
                    kTitle, MB_ICONQUESTION | MB_OKCANCEL | MB_DEFBUTTON2) != IDOK) {
        return kExitCancel;
    }

    if (!close_or_complain()) return kExitError;

    app::write_autostart(false);
    if (const std::wstring lnk = shortcut_path(); !lnk.empty()) DeleteFileW(lnk.c_str());
    RegDeleteKeyW(HKEY_CURRENT_USER, kUninstallKey);

    // Show the final message before cleaning up: as long as it is open, this exe is still running
    // from the folder, and rmdir would not get past it.
    if (!quiet) MessageBoxW(nullptr, tr(L"ghub-lite has been removed."),
                    kTitle, MB_ICONINFORMATION | MB_OK);

    if (GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES && !schedule_dir_removal(dir)) {
        show_error(tr(L"Could not remove the program folder:\n") + dir);
        return kExitError;
    }
    return kExitOk;
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int) {
    i18n::set_language(i18n::kAuto);

    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const bool quiet = argv && has_flag(argc, argv, L"quiet");
    const bool remove = argv && has_flag(argc, argv, L"uninstall");
    if (argv) LocalFree(argv);

    // For IShellLink; the TaskDialog does without.
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const int rc = remove ? uninstall(quiet) : install(quiet);
    if (SUCCEEDED(com)) CoUninitialize();
    return rc;
}
