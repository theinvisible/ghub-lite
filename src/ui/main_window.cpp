#include "ui/main_window.h"

#include "app/ipc.h"
#include "app/keystroke.h"
#include "i18n/i18n.h"
#include "ui/dpi_panel.h"
#include "version.h"

#include <windowsx.h>
#include <dbt.h>
#include <shellapi.h>

extern "C" {
#include <hidsdi.h>
}

#include <algorithm>
#include <cwchar>

namespace ui {

using i18n::tr;

namespace {

constexpr const wchar_t* kClassName = app::kWindowClass;
// With version number: that way one can see which version is running without the detour via the
// file properties. The window is found through its class, not its title.
constexpr wchar_t kWindowTitle[] = L"ghub-lite " GL_VERSION;

// Messages
constexpr UINT WM_APP_SNAPSHOT = WM_APP + 1;
constexpr UINT WM_APP_TRAY     = WM_APP + 2;
constexpr UINT WM_APP_GKEY     = WM_APP + 3;

// Control IDs
enum : int {
    IDC_COMBO      = 100,
    IDC_SLIDER     = 101,
    IDC_EDIT       = 102,
    IDC_AUTOSTART  = 103,
    IDC_TRAY       = 104,
    IDC_GKEYS_ON   = 105,
    IDC_PRESET     = 110,   // .. 117
    IDC_RATE       = 130,   // .. 137
    IDC_GKEY_SET   = 150,   // .. 157
    IDC_GKEY_CLR   = 160,   // .. 167
};

// Menu commands in the notification area
enum : int {
    IDM_SHOW = app::kCmdShow,   // also posted from outside, see app/ipc.h
    IDM_EXIT = app::kCmdExit,
    IDM_PRESET = 210,   // .. 217
    IDM_RATE   = 230,   // .. 237
    IDM_LANGUAGE = 240,   // automatic, then one per entry of i18n::languages()
};

// Window size in DIP. The height depends on which panel is visible -- see design_height().
constexpr int kWinW = 470;
constexpr int kWinHMouse = 382;
constexpr int kWinHBase  = 300;   // everything except the G-key rows
constexpr int kGKeyRowH  = 26;
constexpr int kGKeyGap   = 6;
constexpr int kRateRowH  = 26;
constexpr int kRateGap   = 4;
constexpr int kPad       = 16;

constexpr UINT_PTR kDeviceChangeTimer = 1;
constexpr UINT_PTR kTrayRetryTimer    = 2;

// At logon the notification area may still be missing when autostart kicks in. For this long
// the icon is retried, after that the user gets the window instead.
constexpr UINT kTrayRetryMs    = 2000;
constexpr int  kTrayRetryCount = 30;

HWND make_static(HWND parent, HINSTANCE inst, const wchar_t* text, DWORD extra = 0) {
    return CreateWindowExW(0, L"Static", text, WS_CHILD | WS_VISIBLE | extra,
                           0, 0, 10, 10, parent, nullptr, inst, nullptr);
}

// Only set texts on a real change: the snapshots arrive every few seconds, and SetWindowText
// redraws the control even if nothing has changed.
void set_text(HWND h, const std::wstring& text) {
    wchar_t current[256] = {};
    GetWindowTextW(h, current, 256);
    if (text != current) SetWindowTextW(h, text.c_str());
}

} // namespace

bool MainWindow::register_class(HINSTANCE inst) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &MainWindow::wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;   // we paint ourselves, otherwise it flashes on a theme change
    wc.lpszClassName = kClassName;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hIconSm = wc.hIcon;
    return RegisterClassExW(&wc) != 0;
}

bool MainWindow::create(HINSTANCE inst, bool start_hidden) {
    inst_ = inst;
    settings_.load();
    i18n::set_language(settings_.language());
    theme_.refresh();

    hwnd_ = CreateWindowExW(0, kClassName, kWindowTitle,
                            WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                            CW_USEDEFAULT, CW_USEDEFAULT, 100, 100,
                            nullptr, nullptr, inst, this);
    if (!hwnd_) return false;

    dpi_ = GetDpiForWindow(hwnd_);
    rebuild_fonts();
    build_controls();
    resize_to_design(nullptr);
    apply_theme();

    icon_ = static_cast<HICON>(LoadImageW(inst_, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                          GetSystemMetrics(SM_CXSMICON),
                                          GetSystemMetrics(SM_CYSMICON), 0));
    if (!icon_) icon_ = LoadIconW(nullptr, IDI_APPLICATION);
    // Without the icon, a ghub-lite started with --tray would be invisible and unusable.
    taskbar_created_ = RegisterWindowMessageW(L"TaskbarCreated");
    if (!tray_.add(hwnd_, WM_APP_TRAY, icon_, kWindowTitle))
        SetTimer(hwnd_, kTrayRetryTimer, kTrayRetryMs, nullptr);

    manager_.start(hwnd_, WM_APP_SNAPSHOT, WM_APP_GKEY);

    if (!start_hidden) {
        ShowWindow(hwnd_, SW_SHOW);
        UpdateWindow(hwnd_);
    }
    return true;
}

// The window has a fixed design size in DIP. The size is therefore always recomputed from
// dip(kWinW) and design_height() and never scaled from the old frame -- otherwise window size
// and layout drift apart as soon as the DPI changes.
void MainWindow::resize_to_design(const RECT* suggested) {
    RECT want{0, 0, dip(kWinW), dip(design_height())};
    AdjustWindowRectExForDpi(&want, static_cast<DWORD>(GetWindowLongPtrW(hwnd_, GWL_STYLE)),
                             FALSE, 0, dpi_);
    const int w = want.right - want.left;
    const int h = want.bottom - want.top;

    // Already fits: leave it alone. layout() runs on every snapshot, and a SetWindowPos with an
    // unchanged size still costs a repaint.
    RECT have{};
    GetWindowRect(hwnd_, &have);
    if (!suggested && (have.right - have.left) == w && (have.bottom - have.top) == h) return;

    UINT flags = SWP_NOZORDER | SWP_NOACTIVATE;
    int x = 0, y = 0;
    if (suggested) { x = suggested->left; y = suggested->top; }
    else flags |= SWP_NOMOVE;

    SetWindowPos(hwnd_, nullptr, x, y, w, h, flags);
    layout();
}

void MainWindow::rebuild_fonts() {
    if (font_) DeleteObject(font_);
    if (font_head_) DeleteObject(font_head_);

    LOGFONTW lf{};
    lf.lfHeight = -MulDiv(9, static_cast<int>(dpi_), 72);
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, L"Segoe UI");
    font_ = CreateFontIndirectW(&lf);

    lf.lfWeight = FW_SEMIBOLD;
    font_head_ = CreateFontIndirectW(&lf);
}

void MainWindow::build_controls() {
    combo_ = CreateWindowExW(0, L"ComboBox", nullptr,
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                             0, 0, 10, 200, hwnd_,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_COMBO)),
                             inst_, nullptr);
    detail_ = make_static(hwnd_, inst_, L"");

    head_dpi_ = make_static(hwnd_, inst_, L"");
    slider_ = CreateWindowExW(0, kSliderClass, nullptr, WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                              0, 0, 10, 10, hwnd_,
                              reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_SLIDER)),
                              inst_, nullptr);
    SendMessageW(slider_, SLM_SETTHEME, 0, reinterpret_cast<LPARAM>(&theme_));

    edit_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"Edit", L"",
                            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER | ES_RIGHT,
                            0, 0, 10, 10, hwnd_,
                            reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_EDIT)),
                            inst_, nullptr);
    SendMessageW(edit_, EM_SETLIMITTEXT, 5, 0);
    edit_unit_ = make_static(hwnd_, inst_, L"DPI");

    for (int i = 0; i < 8; ++i) {
        preset_[i] = CreateWindowExW(0, L"Button", L"",
                                     WS_CHILD | BS_PUSHBUTTON | WS_TABSTOP,
                                     0, 0, 10, 10, hwnd_,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_PRESET + i)),
                                     inst_, nullptr);
    }
    range_ = make_static(hwnd_, inst_, L"");

    head_rate_ = make_static(hwnd_, inst_, L"");
    rates_.create(hwnd_, inst_, IDC_RATE);

    head_gkeys_ = make_static(hwnd_, inst_, L"");
    gkeys_.create(hwnd_, inst_, IDC_GKEY_SET, IDC_GKEY_CLR);
    gkey_hint_ = make_static(hwnd_, inst_, L"", SS_ENDELLIPSIS);
    chk_gkeys_ = CreateWindowExW(0, L"Button", L"",
                                 WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX,
                                 0, 0, 10, 10, hwnd_,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_GKEYS_ON)),
                                 inst_, nullptr);

    chk_autostart_ = CreateWindowExW(0, L"Button", L"",
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                     0, 0, 10, 10, hwnd_,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_AUTOSTART)),
                                     inst_, nullptr);
    chk_tray_ = CreateWindowExW(0, L"Button", L"",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                0, 0, 10, 10, hwnd_,
                                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_TRAY)),
                                inst_, nullptr);
    Button_SetCheck(chk_autostart_, settings_.autostart() ? BST_CHECKED : BST_UNCHECKED);
    Button_SetCheck(chk_tray_, settings_.minimize_to_tray() ? BST_CHECKED : BST_UNCHECKED);

    status_ = make_static(hwnd_, inst_, tr(L"Searching for devices …"), SS_ENDELLIPSIS);
    set_control_texts();

    // Label the preset buttons from the INI.
    const auto& presets = settings_.presets();
    for (size_t i = 0; i < 8; ++i) {
        if (i < presets.size()) {
            wchar_t label[16];
            swprintf(label, 16, L"%u", presets[i]);
            SetWindowTextW(preset_[i], label);
            ShowWindow(preset_[i], SW_SHOW);
        } else {
            ShowWindow(preset_[i], SW_HIDE);
        }
    }

    apply_fonts();
}

// The fixed labels. Everything else is composed anew from the snapshot by update_device_view().
void MainWindow::set_control_texts() {
    SetWindowTextW(head_dpi_, tr(L"Resolution"));
    SetWindowTextW(head_rate_, tr(L"Report rate"));
    SetWindowTextW(head_gkeys_, tr(L"G-keys"));
    SetWindowTextW(chk_gkeys_, tr(L"Let ghub-lite handle the G-keys"));
    SetWindowTextW(chk_autostart_, tr(L"Start at sign-in"));
    SetWindowTextW(chk_tray_, tr(L"Close to the notification area"));
    gkeys_.retranslate();
}

void MainWindow::change_language(const std::wstring& language) {
    settings_.set_language(language);
    i18n::set_language(language);

    gkeys_.cancel_capture();   // its prompt is still in the previous language
    set_control_texts();
    update_tray_tip();
    if (snap_) {
        update_device_list(*snap_, true);
        update_device_view(*snap_);
        // The manager composed its last message in the previous language. Mark it as seen,
        // otherwise the next tick would bring it back.
        last_manager_status_ = snap_->status;
    }
    set_status(tr(L"Language: ") + std::wstring(i18n::active().name), false);
}

void MainWindow::apply_fonts() {
    HWND all[] = {combo_, detail_, head_dpi_, edit_, edit_unit_, range_, head_rate_,
                  head_gkeys_, gkey_hint_, chk_gkeys_, chk_autostart_, chk_tray_, status_};
    for (HWND h : all) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
    for (HWND h : preset_) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
    rates_.set_font(font_);
    gkeys_.set_font(font_);
    SendMessageW(head_dpi_, WM_SETFONT, reinterpret_cast<WPARAM>(font_head_), TRUE);
    SendMessageW(head_rate_, WM_SETFONT, reinterpret_cast<WPARAM>(font_head_), TRUE);
    SendMessageW(head_gkeys_, WM_SETFONT, reinterpret_cast<WPARAM>(font_head_), TRUE);
}

// Which panel is visible? The window height depends on it.
int MainWindow::design_height() const {
    const hidpp::DeviceState* m = current();
    if (m && m->kind == hidpp::DeviceKind::Keyboard)
        return kWinHBase + gkeys_.height(kGKeyRowH, kGKeyGap);
    // The base height includes one row of report rates.
    return kWinHMouse + rates_.height(kRateRowH, kRateGap) - kRateRowH;
}

void MainWindow::show_mouse_panel(bool on) {
    const int cmd = on ? SW_SHOW : SW_HIDE;
    for (HWND h : {head_dpi_, slider_, edit_, edit_unit_, range_, head_rate_}) ShowWindow(h, cmd);

    // The preset buttons additionally depend on the number in the INI -- unused ones stay
    // hidden even while the mouse panel is visible.
    const size_t count = settings_.presets().size();
    for (size_t i = 0; i < 8; ++i)
        ShowWindow(preset_[i], (on && i < count) ? SW_SHOW : SW_HIDE);

    if (!on) rates_.set_rates({}, 0);
}

void MainWindow::show_keyboard_panel(bool on) {
    const int cmd = on ? SW_SHOW : SW_HIDE;
    for (HWND h : {head_gkeys_, gkey_hint_, chk_gkeys_}) ShowWindow(h, cmd);
    gkeys_.show(on);
}

void MainWindow::layout() {
    // Pick up the actual DPI here: when the window is created it is not yet reliably known (the
    // window is not attached to any monitor at that point), and no WM_DPICHANGED arrives in that
    // case. Without this, window size and layout drift apart -- the window is sized for 96 dpi
    // but drawn for 120.
    if (!laying_out_) {
        const UINT real = GetDpiForWindow(hwnd_);
        if (real && real != dpi_) {
            dpi_ = real;
            rebuild_fonts();
            apply_fonts();
        }
        laying_out_ = true;
        resize_to_design(nullptr);
        laying_out_ = false;
    }

    const int pad = dip(kPad);
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const int w = rc.right - 2 * pad;
    const int line = dip(20);
    const int ctl = dip(26);

    int y = pad;
    MoveWindow(combo_, pad, y, w, dip(200), TRUE);
    y += ctl + dip(6);
    MoveWindow(detail_, pad, y, w, line, TRUE);
    y += line + dip(16);

    const hidpp::DeviceState* m = current();
    const bool keyboard = m && m->kind == hidpp::DeviceKind::Keyboard;

    if (keyboard) {
        MoveWindow(head_gkeys_, pad, y, w, line, TRUE);
        y += line + dip(8);
        gkeys_.layout(pad, y, w, dip(kGKeyRowH), dip(kGKeyGap));
        y += gkeys_.height(dip(kGKeyRowH), dip(kGKeyGap)) + dip(10);
        MoveWindow(gkey_hint_, pad, y, w, line, TRUE);
        y += line + dip(10);
        MoveWindow(chk_gkeys_, pad, y, w, dip(22), TRUE);
        y += dip(30);
    } else {
        MoveWindow(head_dpi_, pad, y, w, line, TRUE);
        y += line + dip(8);

        const int edit_w = dip(62);
        const int unit_w = dip(30);
        const int slider_w = w - edit_w - unit_w - dip(12);
        MoveWindow(slider_, pad, y - dip(2), slider_w, dip(28), TRUE);
        MoveWindow(edit_, pad + slider_w + dip(8), y, edit_w, dip(23), TRUE);
        MoveWindow(edit_unit_, pad + slider_w + dip(12) + edit_w, y + dip(3), unit_w, line, TRUE);
        y += dip(34);

        // Up to six presets at full width, more of them share the row.
        const int gap = dip(8);
        const int presets = std::max(1, static_cast<int>(settings_.presets().size()));
        const int pw = std::min(dip(62), (w - (presets - 1) * gap) / presets);
        for (int i = 0; i < 8; ++i) MoveWindow(preset_[i], pad + i * (pw + gap), y, pw, ctl, TRUE);
        y += ctl + dip(8);
        MoveWindow(range_, pad, y, w, line, TRUE);
        y += line + dip(16);

        MoveWindow(head_rate_, pad, y, w, line, TRUE);
        y += line + dip(8);
        rates_.layout(pad, y, dip(92), dip(kRateRowH), dip(kRateGap));
        y += rates_.height(dip(kRateRowH), dip(kRateGap)) + dip(18);
    }

    MoveWindow(chk_autostart_, pad, y, w, dip(22), TRUE);
    y += dip(26);
    MoveWindow(chk_tray_, pad, y, w, dip(22), TRUE);
    y += dip(30);
    MoveWindow(status_, pad, y, w, line, TRUE);

    InvalidateRect(hwnd_, nullptr, TRUE);
}

void MainWindow::apply_theme() {
    theme_.apply_frame(hwnd_);
    theme_.apply_controls(hwnd_);
    SendMessageW(slider_, SLM_SETTHEME, 0, reinterpret_cast<LPARAM>(&theme_));
    InvalidateRect(hwnd_, nullptr, TRUE);
}

const hidpp::DeviceState* MainWindow::current() const {
    if (!snap_ || current_key_.empty()) return nullptr;
    return snap_->find(current_key_);
}

void MainWindow::set_status(const std::wstring& text, bool error) {
    status_error_ = error;
    set_text(status_, text);
    InvalidateRect(status_, nullptr, TRUE);
}

void MainWindow::update_device_list(const hidpp::Snapshot& snap, bool force) {
    // Only rebuild if the list has really changed -- otherwise the combo box closes on every
    // tick.
    const int have = ComboBox_GetCount(combo_);
    bool same = have == static_cast<int>(snap.devices.size());
    if (same) {
        for (size_t i = 0; i < snap.devices.size(); ++i) {
            const auto* stored = reinterpret_cast<const wchar_t*>(
                ComboBox_GetItemData(combo_, static_cast<int>(i)));
            if (!stored || snap.devices[i].key != stored) { same = false; break; }
        }
    }
    if (same && !force) return;

    for (int i = 0; i < have; ++i)
        delete[] reinterpret_cast<wchar_t*>(ComboBox_GetItemData(combo_, i));
    ComboBox_ResetContent(combo_);

    for (const auto& m : snap.devices) {
        const std::wstring label = m.display_name();
        const int idx = ComboBox_AddString(combo_, label.c_str());
        auto* key = new wchar_t[m.key.size() + 1];
        wcscpy_s(key, m.key.size() + 1, m.key.c_str());
        ComboBox_SetItemData(combo_, idx, reinterpret_cast<LPARAM>(key));
    }

    int select = 0;
    for (size_t i = 0; i < snap.devices.size(); ++i)
        if (snap.devices[i].key == current_key_) select = static_cast<int>(i);
    if (!snap.devices.empty()) {
        ComboBox_SetCurSel(combo_, select);
        current_key_ = snap.devices[static_cast<size_t>(select)].key;
    } else {
        current_key_.clear();
    }
}

void MainWindow::update_device_view(const hidpp::Snapshot& snap) {
    const hidpp::DeviceState* m = current();
    updating_ = true;

    if (!m) {
        set_text(detail_, snap.ghub_running ? tr(L"No device — is G HUB still running?")
                                            : tr(L"No supported device found."));
        set_text(range_, L"");
        set_text(edit_, L"");
        EnableWindow(slider_, FALSE);
        EnableWindow(edit_, FALSE);
        for (HWND b : preset_) EnableWindow(b, FALSE);
        rates_.enable(false);
        show_keyboard_panel(false);
        show_mouse_panel(true);
        rates_.set_rates({}, 0);
        layout();   // the previous device may have had a different height
        updating_ = false;
        return;
    }

    const bool keyboard = m->kind == hidpp::DeviceKind::Keyboard;
    show_mouse_panel(!keyboard);
    show_keyboard_panel(keyboard);

    // Header line: connection, operating mode, battery.
    std::wstring detail = m->connected ? tr(L"connected")
                                       : tr(L"not connected");
    detail += L"  ·  ";
    detail += hidpp::onboard_mode_text(m->info.onboard);
    if (m->info.has_battery) {
        wchar_t buf[64];
        swprintf(buf, 64, tr(L"  ·  Battery %u%%"), m->info.battery_percent);
        detail += buf;
        // The charge state is only added if it says something -- "Battery 84% (battery)" would
        // just be noise.
        if (m->info.charge != hidpp::ChargeState::Discharging) {
            detail += L" (";
            detail += hidpp::charge_state_text(m->info.charge);
            detail += L")";
        }
    }
    set_text(detail_, detail);

    const bool live = m->connected;

    if (keyboard) {
        gkeys_.set_key_count(m->gkeys.count);
        gkeys_.set_enabled(live);
        load_gkey_bindings();

        const auto ds = settings_.device(m->key);
        Button_SetCheck(chk_gkeys_, ds.gkeys_active ? BST_CHECKED : BST_UNCHECKED);
        EnableWindow(chk_gkeys_, live ? TRUE : FALSE);

        set_text(gkey_hint_,
                 snap.ghub_running
                     ? tr(L"G HUB is running and uses the same keys — better exit it.")
                     : tr(L"The keys only work while ghub-lite is running."));

        gkeys_.show(true);
        layout();

        updating_ = false;
        return;
    }

    EnableWindow(slider_, live && m->dpi.valid);
    EnableWindow(edit_, live && m->dpi.valid);
    rates_.enable(live && m->rate.valid);

    if (m->dpi.valid) {
        SendMessageW(slider_, SLM_SETRANGE, m->dpi.min(), m->dpi.max());
        // Step size of the first range as the grid; the UI needs nothing finer.
        uint16_t step = 1;
        for (const auto& s : m->dpi.segments) if (s.step) { step = s.step; break; }
        SendMessageW(slider_, SLM_SETSTEP, step, 0);
        set_dpi_fields(m->dpi.current);

        std::wstring info = m->dpi.describe();
        if (m->dpi.dflt) {
            wchar_t buf[48];
            swprintf(buf, 48, tr(L"  ·  Default %u"), m->dpi.dflt);
            info += buf;
        }
        set_text(range_, info);
    } else {
        set_text(range_, tr(L"This device has no adjustable resolution."));
        SetWindowTextW(edit_, L"");
    }

    const auto& presets = settings_.presets();
    for (size_t i = 0; i < 8; ++i)
        EnableWindow(preset_[i], live && m->dpi.valid && i < presets.size());

    rates_.set_rates(m->rate.rates_hz, m->rate.current_hz);
    layout();

    updating_ = false;
}

// The selection also applies to the tray menu and tooltip, not just to the window. When
// started with --tray, update_device_list() does not run -- without this, current() would stay
// empty and the tray menu would lack its presets until the window is opened once.
void MainWindow::sync_current_key(const hidpp::Snapshot& snap) {
    if (snap.find(current_key_)) return;
    current_key_ = snap.devices.empty() ? std::wstring() : snap.devices.front().key;
}

void MainWindow::update_tray_tip() {
    const hidpp::DeviceState* m = current();
    if (!m) { tray_.set_tip(kWindowTitle); return; }

    wchar_t tip[128];
    if (m->kind == hidpp::DeviceKind::Keyboard)
        swprintf(tip, 128, tr(L"ghub-lite — %s\n%u G-keys"),
                 m->display_name().c_str(), m->gkeys.count);
    else
        swprintf(tip, 128, L"ghub-lite — %s\n%u DPI · %u Hz",
                 m->display_name().c_str(), m->dpi.current, m->rate.current_hz);
    tray_.set_tip(tip);
}

// Pass saved values to the manager as soon as a device shows up for the first time. Without
// this nothing would be restored at program start -- the settings would be loaded but never
// reach the device.
void MainWindow::prime_desired(const hidpp::Snapshot& snap) {
    for (const auto& d : snap.devices) {
        if (!d.connected || d.key.empty() || d.key[0] == L'?') continue;
        if (!primed_.insert(d.key).second) continue;

        const auto ds = settings_.device(d.key);
        if (!ds.dpi && !ds.rate_hz && !ds.gkeys_active && !ds.host_mode) continue;

        // Without looking at d.gkeys.valid: this runs only once per device, and the capability may
        // still be missing right after waking up. apply_desired() checks it and runs again once
        // the readout is complete.
        manager_.set_desired(d.key,
                             hidpp::Desired{ds.dpi, ds.rate_hz, ds.gkeys_active, ds.host_mode});
    }
}

// If the manager has switched to host mode on its own (because the device refuses the report
// rate otherwise), that has to go into the settings -- otherwise it would be forgotten after
// the next start and the rate would fail again.
void MainWindow::sync_host_mode(const hidpp::Snapshot& snap) {
    for (const auto& d : snap.devices) {
        // Deliberately without checking connected: this only saves a marker, and a wireless device
        // may count as disconnected between two ticks even though the command has just gone
        // through.
        //
        // Only write true: the manager never reverts host_mode on its own. A false in the snapshot
        // therefore only means that set_desired() from prime_desired() is still in the queue --
        // saving that would erase the marker until the next snapshot sets it again, and an exit in
        // between would lose it altogether.
        if (d.key.empty() || d.key[0] == L'?' || !d.host_mode_forced) continue;
        auto ds = settings_.device(d.key);
        if (ds.host_mode) continue;
        ds.host_mode = true;
        settings_.set_device(d.key, ds);
    }
}

void MainWindow::on_snapshot() {
    snap_ = manager_.snapshot();
    if (!snap_) return;

    // Desired values have to be passed on in the notification area as well -- that is the
    // restoration after a reconnect and does not depend on the window.
    prime_desired(*snap_);
    sync_host_mode(*snap_);
    sync_current_key(*snap_);
    update_tray_tip();

    // While ghub-lite sits in the tray nobody is looking: so no rebuilding of the device list, no
    // thirty MoveWindow calls. toggle_window() catches up when the window is shown again.
    if (!IsWindowVisible(hwnd_)) return;

    update_device_list(*snap_);
    update_device_view(*snap_);

    // Only take it over if the manager has something new to say. Otherwise every tick would set
    // the same old message again and, after a few seconds, wipe short-lived feedback such as
    // "G1 → Ctrl+Shift+F13".
    if (!snap_->status.empty() && snap_->status != last_manager_status_) {
        last_manager_status_ = snap_->status;
        set_status(snap_->status, snap_->status_is_error);
    }

    // Once per start of G HUB, on top of a plain "Ready." -- but never on top of an error or while
    // the search is still running. Later feedback replaces it like any other message.
    if (snap_->busy || snap_->status_is_error) return;
    if (snap_->ghub_running && !ghub_hint_shown_) {
        ghub_hint_shown_ = true;
        set_status(tr(L"Note: G HUB is running and may reset values."), true);
    } else if (!snap_->ghub_running && ghub_hint_shown_) {
        ghub_hint_shown_ = false;
        set_status(snap_->status, false);
    }
}

void MainWindow::set_dpi_fields(int value) {
    SendMessageW(slider_, SLM_SETVALUE, static_cast<WPARAM>(value), 0);
    wchar_t buf[16];
    swprintf(buf, 16, L"%d", value);
    SetWindowTextW(edit_, buf);
}

int MainWindow::read_dpi_field() const {
    wchar_t buf[16] = {};
    GetWindowTextW(edit_, buf, 16);
    return _wtoi(buf);
}

void MainWindow::commit_dpi(int value) {
    const hidpp::DeviceState* m = current();
    if (!m || !m->dpi.valid || value <= 0) return;
    const uint16_t snapped = m->dpi.snap(value);
    set_dpi_fields(snapped);

    // No set_desired here: the manager enters the value into the desired state itself. A
    // set_desired would replace the whole structure and overwrite things only the manager
    // knows -- such as a host mode that has just been forced. set_desired exists solely for
    // prime_desired() at startup.
    manager_.set_dpi(current_key_, snapped);
    auto ds = settings_.device(current_key_);
    ds.dpi = snapped;
    settings_.set_device(current_key_, ds);
}

// Only send from the number field on a real change. EN_KILLFOCUS also arrives on every
// Alt-Tab -- an unchanged value should neither be written nor overwrite the status line.
// Empty or equivalent field: reset to the current value.
void MainWindow::commit_dpi_field() {
    const hidpp::DeviceState* m = current();
    if (!m || !m->dpi.valid) return;
    const int value = read_dpi_field();
    if (value <= 0 || m->dpi.snap(value) == m->dpi.current) {
        set_dpi_fields(m->dpi.current);
        return;
    }
    commit_dpi(value);
}

void MainWindow::commit_rate(uint16_t hz) {
    if (!current() || hz == 0) return;
    manager_.set_rate(current_key_, hz);
    auto ds = settings_.device(current_key_);
    ds.rate_hz = hz;
    settings_.set_device(current_key_, ds);
}

void MainWindow::load_gkey_bindings() {
    const hidpp::DeviceState* m = current();
    if (!m) return;
    const auto ds = settings_.device(m->key);
    for (uint8_t g = 1; g <= m->gkeys.count && g <= app::kMaxGKeys; ++g) {
        app::Keystroke k;
        const std::wstring stored = ds.gkey(g - 1);
        gkeys_.set_binding(g, app::from_storage(stored, &k) ? app::to_display(k) : L"");
    }
}

// Comes from the manager's dispatcher thread through PostMessage -- here it runs on the UI
// thread, which is also where the assignment table lives.
void MainWindow::on_gkey_pressed(uint8_t gkey, uint32_t unit_id) {
    // Look it up by unit ID, not by the selection in the combo box: the keys should also work
    // while the mouse is selected or the window sits in the tray.
    wchar_t key[16];
    swprintf(key, 16, L"%08X", unit_id);

    const auto ds = settings_.device(key);
    if (!ds.gkeys_active) return;

    wchar_t msg[160];
    app::Keystroke k;
    if (!app::from_storage(ds.gkey(gkey - 1), &k)) {
        swprintf(msg, 160, tr(L"G%u is not assigned."), gkey);
        set_status(msg, false);
        return;
    }

    // Feedback in the status line: otherwise there is no telling whether the key did not arrive
    // or the combination has no effect at its target.
    const bool ok = app::send(k);
    swprintf(msg, 160, ok ? L"G%u → %s" : tr(L"G%u → %s (sending failed)"),
             gkey, app::to_display(k).c_str());
    set_status(msg, !ok);
}

void MainWindow::on_gkey_captured(uint8_t gkey) {
    const hidpp::DeviceState* m = current();
    if (!m || gkey == 0 || gkey > app::kMaxGKeys) return;

    auto ds = settings_.device(m->key);
    ds.gkeys.resize(app::kMaxGKeys);
    ds.gkeys[gkey - 1] = app::to_storage(gkeys_.captured());
    settings_.set_device(m->key, ds);

    wchar_t msg[128];
    if (ds.gkeys[gkey - 1].empty())
        swprintf(msg, 128, tr(L"G%u cleared."), gkey);
    else
        swprintf(msg, 128, tr(L"G%u assigned to %s."),
                 gkey, app::to_display(gkeys_.captured()).c_str());
    set_status(msg, false);

    // Without active software mode the fresh assignment would silently do nothing.
    if (!ds.gkeys_active && !ds.gkeys[gkey - 1].empty())
        set_status(std::wstring(msg) + tr(L" Not active yet — tick the box below."), true);
}

void MainWindow::toggle_window(bool show) {
    if (show) {
        ShowWindow(hwnd_, SW_SHOW);
        ShowWindow(hwnd_, SW_RESTORE);
        SetForegroundWindow(hwnd_);
        // While the window was in the tray, the display was not kept up to date -- catch up once
        // from the last snapshot now so that nothing stale is shown.
        if (snap_) {
            update_device_list(*snap_);
            update_device_view(*snap_);
        }
        // Only a tick, not a full scan: that empties the device list, and a mouse that happens to
        // be asleep would come back as a nameless placeholder. Plugging and unplugging is reported
        // by WM_DEVICECHANGE anyway. Full only if nothing has been found at all yet -- then opening
        // the window is the natural "search again" button.
        manager_.refresh(!snap_ || snap_->devices.empty());
    } else {
        gkeys_.cancel_capture();   // otherwise the hook swallows the next key in some other program
        ShowWindow(hwnd_, SW_HIDE);
    }
}

void MainWindow::show_tray_menu() {
    HMENU menu = CreatePopupMenu();
    const hidpp::DeviceState* m = current();

    if (m) {
        AppendMenuW(menu, MF_STRING | MF_DISABLED, 0, m->display_name().c_str());
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

        const auto& presets = settings_.presets();
        for (size_t i = 0; i < presets.size(); ++i) {
            wchar_t label[32];
            swprintf(label, 32, L"%u DPI", presets[i]);
            const UINT flags = MF_STRING |
                               (m->dpi.valid && m->dpi.current == presets[i] ? MF_CHECKED : 0) |
                               (m->connected && m->dpi.valid ? 0u : MF_GRAYED);
            AppendMenuW(menu, flags, static_cast<UINT_PTR>(IDM_PRESET + i), label);
        }

        if (!m->rate.rates_hz.empty()) {
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            auto sorted = m->rate.rates_hz;
            std::sort(sorted.begin(), sorted.end(), std::greater<uint16_t>());
            for (size_t i = 0; i < sorted.size() && i < 8; ++i) {
                wchar_t label[32];
                swprintf(label, 32, L"%u Hz", sorted[i]);
                const UINT flags = MF_STRING |
                                   (m->rate.current_hz == sorted[i] ? MF_CHECKED : 0) |
                                   (m->connected ? 0u : MF_GRAYED);
                AppendMenuW(menu, flags, static_cast<UINT_PTR>(IDM_RATE + i), label);
            }
        }
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }

    // Each language under its own name, so that one finds the way back from the wrong one.
    HMENU lang = CreatePopupMenu();
    AppendMenuW(lang, MF_STRING, IDM_LANGUAGE, tr(L"Automatic"));
    const auto languages = i18n::languages();
    UINT checked = IDM_LANGUAGE;
    for (size_t i = 0; i < languages.size(); ++i) {
        const UINT id = static_cast<UINT>(IDM_LANGUAGE + 1 + i);
        AppendMenuW(lang, MF_STRING, id, languages[i]->name);
        if (_wcsicmp(settings_.language().c_str(), languages[i]->code) == 0) checked = id;
    }
    CheckMenuRadioItem(lang, IDM_LANGUAGE, static_cast<UINT>(IDM_LANGUAGE + languages.size()),
                       checked, MF_BYCOMMAND);
    // DestroyMenu() below takes the submenu with it.
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(lang), tr(L"Language"));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(menu, MF_STRING, IDM_SHOW, tr(L"Show window"));
    AppendMenuW(menu, MF_STRING, IDM_EXIT, tr(L"Exit"));

    POINT pt{};
    GetCursorPos(&pt);
    // Without SetForegroundWindow the menu stays open when clicking next to it.
    SetForegroundWindow(hwnd_);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd_, nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

// Common exit for WM_DESTROY and WM_ENDSESSION. May be called more than once: the second time
// round all three steps do nothing any more.
void MainWindow::shutdown_devices() {
    gkeys_.cancel_capture();   // never leave the hook in place
    manager_.stop();
    tray_.remove();
}

void MainWindow::paint(HDC dc) {
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    FillRect(dc, &rc, theme_.bg_brush());

    // Separator lines between the sections: aligned to the headings.
    HPEN pen = CreatePen(PS_SOLID, 1, theme_.colors().border);
    HGDIOBJ old = SelectObject(dc, pen);
    const int pad = dip(kPad);
    // Only above visible headings: those of the other panel are still at their old position and
    // would otherwise draw a line right through the list.
    for (HWND head : {head_dpi_, head_rate_, head_gkeys_}) {
        if (!IsWindowVisible(head)) continue;
        RECT hr{};
        GetWindowRect(head, &hr);
        MapWindowPoints(nullptr, hwnd_, reinterpret_cast<POINT*>(&hr), 2);
        const int y = hr.top - dip(9);
        MoveToEx(dc, pad, y, nullptr);
        LineTo(dc, rc.right - pad, y);
    }
    SelectObject(dc, old);
    DeleteObject(pen);
}

LRESULT CALLBACK MainWindow::wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    MainWindow* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<MainWindow*>(cs->lpCreateParams);
        self->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    return self->handle(msg, wp, lp);
}

LRESULT MainWindow::handle(UINT msg, WPARAM wp, LPARAM lp) {
    // A registered message, hence no case label. Arrives after every restart of Explorer; without
    // re-adding it the icon would be gone and a window put into the tray unreachable.
    if (taskbar_created_ && msg == taskbar_created_) {
        KillTimer(hwnd_, kTrayRetryTimer);
        if (!tray_.restore()) {
            tray_retries_ = 0;
            SetTimer(hwnd_, kTrayRetryTimer, kTrayRetryMs, nullptr);
        }
        return 0;
    }

    switch (msg) {
        case WM_CREATE: {
            // Listen for HID devices being plugged in and unplugged.
            GUID hid_guid{};
            HidD_GetHidGuid(&hid_guid);
            DEV_BROADCAST_DEVICEINTERFACE_W filter{};
            filter.dbcc_size = sizeof(filter);
            filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
            filter.dbcc_classguid = hid_guid;
            RegisterDeviceNotificationW(hwnd_, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd_, &ps);
            paint(dc);
            EndPaint(hwnd_, &ps);
            return 0;
        }

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HDC dc = reinterpret_cast<HDC>(wp);
            const HWND ctl = reinterpret_cast<HWND>(lp);
            SetBkMode(dc, TRANSPARENT);
            if (ctl == status_)
                SetTextColor(dc, status_error_ ? theme_.colors().warning : theme_.colors().text_dim);
            else if (ctl == detail_ || ctl == range_ || ctl == edit_unit_)
                SetTextColor(dc, theme_.colors().text_dim);
            else
                SetTextColor(dc, theme_.colors().text);
            return reinterpret_cast<LRESULT>(theme_.bg_brush());
        }

        case WM_NOTIFY: {
            const auto* nm = reinterpret_cast<const NMHDR*>(lp);
            if (nm->code == NM_CUSTOMDRAW && rates_.owns(nm->hwndFrom))
                return rates_.custom_draw(*reinterpret_cast<const NMCUSTOMDRAW*>(lp), theme_);
            break;
        }

        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            HDC dc = reinterpret_cast<HDC>(wp);
            SetTextColor(dc, theme_.colors().text);
            SetBkColor(dc, theme_.colors().panel);
            return reinterpret_cast<LRESULT>(theme_.panel_brush());
        }

        case WM_SETTINGCHANGE:
            if (is_color_scheme_change(lp) && theme_.refresh()) apply_theme();
            return 0;

        case WM_DPICHANGED: {
            dpi_ = HIWORD(wp);
            rebuild_fonts();
            apply_fonts();
            // Only adopt the suggested position, we compute the size ourselves.
            resize_to_design(reinterpret_cast<const RECT*>(lp));
            return 0;
        }

        case WM_SIZE:
            if (wp != SIZE_MINIMIZED) layout();
            return 0;

        case WM_ACTIVATE:
            // The capture hook is system-wide: whoever switches to another window wants to type
            // there, not assign a G-key.
            if (LOWORD(wp) == WA_INACTIVE) gkeys_.cancel_capture();
            break;   // DefWindowProc sets the focus

        case WM_APP_SNAPSHOT:
            on_snapshot();
            return 0;

        case WM_APP_GKEY:
            // Only the rising edge triggers; the release is of no interest.
            if (HIWORD(wp) != 0)
                on_gkey_pressed(static_cast<uint8_t>(LOWORD(wp)), static_cast<uint32_t>(lp));
            return 0;

        case WM_GKEY_CAPTURED:
            on_gkey_captured(static_cast<uint8_t>(wp));
            return 0;

        case WM_SLIDER_CHANGED: {
            const int value = static_cast<int>(lp);
            const bool final_value = HIWORD(wp) != 0;
            if (updating_) return 0;
            wchar_t buf[16];
            swprintf(buf, 16, L"%d", value);
            SetWindowTextW(edit_, buf);
            if (final_value) commit_dpi(value);
            return 0;
        }

        case WM_APP_TRAY:
            switch (LOWORD(lp)) {
                case WM_LBUTTONDBLCLK:
                case NIN_SELECT:
                    toggle_window(!IsWindowVisible(hwnd_));
                    break;
                case WM_CONTEXTMENU:
                case WM_RBUTTONUP:
                    show_tray_menu();
                    break;
                default:
                    break;
            }
            return 0;

        case WM_DEVICECHANGE:
            if (wp == DBT_DEVICEARRIVAL || wp == DBT_DEVICEREMOVECOMPLETE) {
                // Events arrive in bursts; collect them once, trailing.
                SetTimer(hwnd_, kDeviceChangeTimer, 700, nullptr);
            }
            return TRUE;

        case WM_TIMER:
            if (wp == kDeviceChangeTimer) {
                KillTimer(hwnd_, kDeviceChangeTimer);
                manager_.refresh(true);
            } else if (wp == kTrayRetryTimer) {
                if (tray_.restore()) {
                    KillTimer(hwnd_, kTrayRetryTimer);
                } else if (++tray_retries_ >= kTrayRetryCount) {
                    // Give up -- but do not keep running invisibly.
                    KillTimer(hwnd_, kTrayRetryTimer);
                    if (!IsWindowVisible(hwnd_)) toggle_window(true);
                }
            }
            return 0;

        case WM_COMMAND: {
            const int id = LOWORD(wp);
            const int code = HIWORD(wp);

            if (id == IDC_COMBO && code == CBN_SELCHANGE) {
                const int sel = ComboBox_GetCurSel(combo_);
                if (const auto* key = reinterpret_cast<const wchar_t*>(ComboBox_GetItemData(combo_, sel)))
                    current_key_ = key;
                if (snap_) update_device_view(*snap_);
                update_tray_tip();
                return 0;
            }
            if (id == IDC_EDIT && code == EN_KILLFOCUS && !updating_) {
                commit_dpi_field();
                return 0;
            }
            // Enter: IsDialogMessage turns it into IDOK because there is no default button.
            if (id == IDOK) {
                if (GetFocus() == edit_) commit_dpi_field();
                return 0;
            }
            if (id >= IDC_PRESET && id < IDC_PRESET + 8 && code == BN_CLICKED) {
                const auto& p = settings_.presets();
                const size_t i = static_cast<size_t>(id - IDC_PRESET);
                if (i < p.size()) commit_dpi(p[i]);
                return 0;
            }
            if (id >= IDC_RATE && id <= rates_.last_id() && code == BN_CLICKED) {
                if (!updating_) commit_rate(rates_.rate_for_id(id));
                return 0;
            }
            if (id == IDC_AUTOSTART && code == BN_CLICKED) {
                const bool on = Button_GetCheck(chk_autostart_) == BST_CHECKED;
                settings_.set_autostart(on);
                Button_SetCheck(chk_autostart_, settings_.autostart() ? BST_CHECKED : BST_UNCHECKED);
                set_status(settings_.autostart() == on
                               ? (on ? tr(L"Autostart set up.")
                                     : tr(L"Autostart removed."))
                               : tr(L"Could not write the autostart entry."),
                           settings_.autostart() != on);
                return 0;
            }
            if (id == IDC_TRAY && code == BN_CLICKED) {
                settings_.set_minimize_to_tray(Button_GetCheck(chk_tray_) == BST_CHECKED);
                return 0;
            }
            if (id == IDC_GKEYS_ON && code == BN_CLICKED) {
                if (const auto* m = current()) {
                    const bool on = Button_GetCheck(chk_gkeys_) == BST_CHECKED;
                    auto ds = settings_.device(m->key);
                    ds.gkeys_active = on;
                    settings_.set_device(m->key, ds);
                    // set_gkey_active enters the desired value itself -- no set_desired, that would
                    // overwrite the rest of the desired state.
                    manager_.set_gkey_active(current_key_, on);
                }
                return 0;
            }
            if (gkeys_.on_command(id)) return 0;

            if (id == IDM_SHOW) { toggle_window(true); return 0; }
            if (id == IDM_EXIT) { quitting_ = true; DestroyWindow(hwnd_); return 0; }
            if (id >= IDM_PRESET && id < IDM_PRESET + 8) {
                const auto& p = settings_.presets();
                const size_t i = static_cast<size_t>(id - IDM_PRESET);
                if (i < p.size()) commit_dpi(p[i]);
                return 0;
            }
            if (id >= IDM_RATE && id < IDM_RATE + 8) {
                if (const auto* m = current()) {
                    auto sorted = m->rate.rates_hz;
                    std::sort(sorted.begin(), sorted.end(), std::greater<uint16_t>());
                    const size_t i = static_cast<size_t>(id - IDM_RATE);
                    if (i < sorted.size()) commit_rate(sorted[i]);
                }
                return 0;
            }
            if (id == IDM_LANGUAGE) { change_language(i18n::kAuto); return 0; }
            if (id > IDM_LANGUAGE) {
                const auto languages = i18n::languages();
                const size_t i = static_cast<size_t>(id - IDM_LANGUAGE - 1);
                if (i < languages.size()) change_language(languages[i]->code);
                return 0;
            }
            return 0;
        }

        case WM_CLOSE:
            if (!quitting_ && settings_.minimize_to_tray() && tray_.visible()) {
                toggle_window(false);
                return 0;
            }
            DestroyWindow(hwnd_);
            return 0;

        case WM_QUERYENDSESSION:
            return TRUE;

        case WM_ENDSESSION:
            // After this message Windows ends the process without WM_DESTROY ever arriving. Without
            // cleaning up here, host mode and G-key software mode would be left in place on every
            // logoff and shutdown -- as after Stop-Process -Force. No deadlock while waiting for
            // the worker: it and the dispatchers only post.
            if (wp) {
                ShutdownBlockReasonCreate(hwnd_, tr(L"ghub-lite is resetting the devices …"));
                shutdown_devices();
                ShutdownBlockReasonDestroy(hwnd_);
            }
            return 0;

        case WM_DESTROY: {
            shutdown_devices();
            const int n = ComboBox_GetCount(combo_);
            for (int i = 0; i < n; ++i)
                delete[] reinterpret_cast<wchar_t*>(ComboBox_GetItemData(combo_, i));
            if (font_) DeleteObject(font_);
            if (font_head_) DeleteObject(font_head_);
            font_ = font_head_ = nullptr;
            PostQuitMessage(0);
            return 0;
        }

        default:
            break;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

} // namespace ui
