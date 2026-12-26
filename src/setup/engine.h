// What the setup does, without any UI: used by the wizard and by /quiet alike.
//
// The run_* functions block -- closing a running ghub-lite alone may take seconds. The wizard
// therefore calls them on a thread of its own; COM has to be initialised on it.
#pragma once

#include <functional>
#include <string>

namespace setup {

inline constexpr wchar_t kTitle[] = L"ghub-lite Setup";

// The version this setup installs.
extern const wchar_t* const kVersion;

// What installing this setup's version amounts to, given what is already there.
enum class Action { Install, Update, Reinstall, Downgrade };

struct Existing {
    Action action = Action::Install;
    std::wstring version;   // empty if the installed exe does not carry one
};

// percent: how far the work is once the step named by text begins. text is static.
using Progress = std::function<void(int percent, const wchar_t* text)>;

struct Result {
    bool ok = false;
    std::wstring message;       // the error, or what could not be set up despite ok
    bool was_running = false;   // a running ghub-lite had to be closed
};

// Empty if the folder cannot be determined. The run_* functions report that as an error.
std::wstring install_dir();

Existing find_existing();

Result run_install(bool autostart, const Progress& progress);

// Leaves the program folder itself alone: uninstall.exe is still running from it.
Result run_uninstall(const Progress& progress);

// The last step of uninstalling, right before this process ends.
Result remove_program_folder();

void launch_app(bool tray);

} // namespace setup
