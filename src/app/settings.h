// Settings in %APPDATA%\ghub-lite\settings.ini.
//
// Deliberately an INI rather than JSON: the Win32 profile API handles it without a single
// additional dependency, and the file stays editable by hand.
//
// The key per device is the unit ID from HID++ 0x0003, not the name -- that way several
// identical mice remain distinguishable.
#pragma once

#include "i18n/i18n.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace app {

// No device that matters here has more G-keys (G815: 5).
inline constexpr size_t kMaxGKeys = 8;

struct DeviceSettings {
    uint16_t dpi     = 0;   // 0 = nothing saved
    uint16_t rate_hz = 0;

    // G-key assignment, index 0 = G1. Empty entry = not assigned. What gets stored is the
    // language-neutral notation from app::to_storage().
    std::vector<std::wstring> gkeys;
    bool gkeys_active = false;

    // Re-establish host mode (0x8100) at startup -- without it the device refuses the report
    // rate. Only set if ghub-lite needed it itself.
    bool host_mode = false;

    std::wstring gkey(size_t index) const {
        return index < gkeys.size() ? gkeys[index] : std::wstring();
    }
};

class Settings {
public:
    void load();

    const std::wstring& path() const { return path_; }

    bool autostart() const { return autostart_; }
    void set_autostart(bool on);

    bool minimize_to_tray() const { return minimize_to_tray_; }
    void set_minimize_to_tray(bool on);

    // i18n::kAuto or the code of a language, see i18n::set_language().
    const std::wstring& language() const { return language_; }
    void set_language(const std::wstring& language);

    const std::vector<uint16_t>& presets() const { return presets_; }

    DeviceSettings device(const std::wstring& key) const;
    void set_device(const std::wstring& key, DeviceSettings s);

private:
    void write_int(const wchar_t* section, const wchar_t* name, int value) const;

    std::wstring path_;
    bool autostart_ = false;
    bool minimize_to_tray_ = true;
    std::wstring language_ = i18n::kAuto;
    std::vector<uint16_t> presets_{800, 1600, 3200, 6400};
};

// Autostart works through HKCU\...\CurrentVersion\Run -- it is only written on explicit
// request, never in passing at startup.
bool read_autostart();

// exe: which program starts at logon. The installer passes the installed path instead of its
// own; that keeps the name and format of the entry in one place.
std::wstring exe_path();
bool write_autostart(bool on, const std::wstring& exe = exe_path());

} // namespace app
