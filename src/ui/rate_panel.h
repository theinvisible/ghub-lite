// Report rate selection: a row of radio buttons whose labels come from the capabilities of the
// device. Standard controls with the DarkMode_Explorer theme -- except for the label: on
// *enabled* radio buttons the theme draws it in its own, almost black colour and ignores
// WM_CTLCOLOR*. When disabled it uses grey, which is why this only showed with a connected
// device. The check boxes are not affected. In dark mode custom_draw() therefore draws the
// label itself; the circle is still painted by the theme.
#pragma once

#include <windows.h>
#include <commctrl.h>

#include <cstdint>
#include <vector>

namespace ui {

class Theme;

class RatePanel {
public:
    // Creates the maximum possible number of buttons; unused ones stay hidden.
    void create(HWND parent, HINSTANCE inst, int first_id);

    // Takes over the rates reported by the device and marks the active one.
    void set_rates(const std::vector<uint16_t>& rates_hz, uint16_t current_hz);

    // Arranges the visible buttons in rows of kPerRow: devices with 0x8061 offer up to seven rates,
    // too many for one row.
    void layout(int x, int y, int button_w, int button_h, int gap);
    // Never less than one row, so that the window does not jump while no device is there.
    int  height(int button_h, int gap) const;

    void set_font(HFONT font);
    void enable(bool on);

    // 0 if the ID does not belong to any visible button.
    uint16_t rate_for_id(int id) const;

    // NM_CUSTOMDRAW of a button of this panel; the return value goes to Windows unchanged.
    bool owns(HWND h) const;
    LRESULT custom_draw(const NMCUSTOMDRAW& cd, const Theme& theme) const;

    int first_id() const { return first_id_; }
    int last_id() const { return first_id_ + static_cast<int>(buttons_.size()) - 1; }

private:
    static constexpr size_t kMaxButtons = 8;
    static constexpr int kPerRow = 4;
    std::vector<HWND> buttons_;
    std::vector<uint16_t> rates_;
    int first_id_ = 0;
};

} // namespace ui
