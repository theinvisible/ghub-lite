// Dark mode support for Win32.
//
// Three building blocks are needed because Windows has no single switch for it:
//   1. Title bar    -> DwmSetWindowAttribute(DWMWA_USE_IMMERSIVE_DARK_MODE)
//   2. System menus -> undocumented uxtheme ordinals (stable since 1809 but unsupported; every
//                      export is checked, if one is missing the UI stays light)
//   3. Controls     -> SetWindowTheme(DarkMode_Explorer / DarkMode_CFD) plus WM_CTLCOLOR*
#pragma once

#include <windows.h>

namespace ui {

struct Palette {
    COLORREF bg;          // window background
    COLORREF panel;       // raised surface
    COLORREF text;
    COLORREF text_dim;
    COLORREF accent;
    COLORREF border;
    COLORREF track;       // slider track
    COLORREF warning;     // error message in the status line
    COLORREF disabled;
};

class Theme {
public:
    // Once at program start: load the uxtheme ordinals and register the app mode.
    static void init_process();

    // Re-reads the system state. true if something has changed.
    bool refresh();

    bool dark() const { return dark_; }
    const Palette& colors() const { return pal_; }

    HBRUSH bg_brush() const { return bg_brush_; }
    HBRUSH panel_brush() const { return panel_brush_; }

    // Recolour the window's title bar.
    void apply_frame(HWND hwnd) const;
    // Theme all child windows accordingly (recursively).
    void apply_controls(HWND parent) const;

    ~Theme();

private:
    void rebuild_brushes();

    bool dark_ = false;
    Palette pal_{};
    HBRUSH bg_brush_ = nullptr;
    HBRUSH panel_brush_ = nullptr;
};

// true if Windows is currently set to dark app appearance.
bool system_prefers_dark();

// Helper for WM_SETTINGCHANGE.
bool is_color_scheme_change(LPARAM lparam);

} // namespace ui
