// Main window.
//
// Structure: device selection, DPI (custom-drawn slider + number field + presets), report rate
// (radio buttons), two options, status line.
//
// On displaying the DPI: HID++ 0x2201 knows exactly one active resolution value. The five steps
// G HUB shows live in the device's onboard profile, and ghub-lite deliberately does not write
// that. The preset buttons here are therefore our own values from settings.ini, not device
// state.
#pragma once

#include "app/settings.h"
#include "hidpp/device_manager.h"
#include "ui/gkey_panel.h"
#include "ui/rate_panel.h"
#include "ui/theme.h"
#include "ui/tray.h"

#include <windows.h>

#include <memory>
#include <set>
#include <string>

namespace ui {

class MainWindow {
public:
    // start_hidden: invoked with --tray at logon.
    bool create(HINSTANCE inst, bool start_hidden);
    HWND hwnd() const { return hwnd_; }

    static bool register_class(HINSTANCE inst);

private:
    static LRESULT CALLBACK wnd_proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT handle(UINT msg, WPARAM wp, LPARAM lp);

    void build_controls();
    void set_control_texts();
    void change_language(const std::wstring& language);
    void layout();
    void resize_to_design(const RECT* suggested);
    void rebuild_fonts();
    void apply_fonts();
    void apply_theme();

    void on_snapshot();
    void prime_desired(const hidpp::Snapshot& snap);
    void sync_host_mode(const hidpp::Snapshot& snap);
    void sync_current_key(const hidpp::Snapshot& snap);
    void update_tray_tip();
    // force: rebuild even if the devices are the same, e.g. because the language has changed.
    void update_device_list(const hidpp::Snapshot& snap, bool force = false);
    void update_device_view(const hidpp::Snapshot& snap);
    void set_status(const std::wstring& text, bool error);

    const hidpp::DeviceState* current() const;
    void commit_dpi(int value);
    void commit_dpi_field();
    void commit_rate(uint16_t hz);
    void set_dpi_fields(int value);
    int  read_dpi_field() const;

    // Design height of the window -- depends on which panel is currently visible.
    int  design_height() const;
    void show_mouse_panel(bool on);
    void show_keyboard_panel(bool on);
    void load_gkey_bindings();
    void on_gkey_pressed(uint8_t gkey, uint32_t unit_id);
    void on_gkey_captured(uint8_t gkey);

    void show_tray_menu();
    void toggle_window(bool show);
    void shutdown_devices();
    void paint(HDC dc);

    int dip(int v) const { return MulDiv(v, dpi_, 96); }

    HINSTANCE inst_ = nullptr;
    HWND hwnd_ = nullptr;
    UINT dpi_ = 96;

    HFONT font_ = nullptr;
    HFONT font_head_ = nullptr;

    HWND combo_ = nullptr;
    HWND detail_ = nullptr;
    HWND head_dpi_ = nullptr;
    HWND slider_ = nullptr;
    HWND edit_ = nullptr;
    HWND edit_unit_ = nullptr;
    HWND range_ = nullptr;
    HWND head_rate_ = nullptr;
    HWND head_gkeys_ = nullptr;
    HWND gkey_hint_ = nullptr;
    HWND chk_gkeys_ = nullptr;
    HWND chk_autostart_ = nullptr;
    HWND chk_tray_ = nullptr;
    HWND status_ = nullptr;
    HWND preset_[8] = {};

    RatePanel rates_;
    GKeyPanel gkeys_;
    Theme theme_;
    Tray tray_;
    app::Settings settings_;
    hidpp::Manager manager_;

    std::shared_ptr<const hidpp::Snapshot> snap_;
    std::wstring current_key_;
    std::set<std::wstring> primed_;   // devices whose saved values were already passed on
    std::wstring last_manager_status_;   // last message taken over from the manager
    bool updating_ = false;     // suppresses feedback while setting the controls
    bool laying_out_ = false;   // prevents recursion between layout() and WM_SIZE
    bool status_error_ = false;
    bool ghub_hint_shown_ = false;   // the note about a running G HUB was already in the status line
    bool quitting_ = false;
    HICON icon_ = nullptr;
    UINT taskbar_created_ = 0;   // RegisterWindowMessage("TaskbarCreated")
    int  tray_retries_ = 0;
};

} // namespace ui
