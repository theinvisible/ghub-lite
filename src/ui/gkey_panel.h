// G-key assignment: one row per key with the current combination and two buttons.
//
// Capturing works through a WH_KEYBOARD_LL hook that is installed only during the capture and
// swallows the keys meanwhile. Without the hook, Win combinations and Print Screen could not
// be captured, and the captured combination would be triggered in the system on the side. The
// hook is removed again on every exit path -- if it stays in place, the keyboard hangs
// system-wide.
#pragma once

#include "app/keystroke.h"

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace ui {

// To the parent window when a capture is complete:
//   wParam = key number 1..n, lParam = 0
constexpr UINT WM_GKEY_CAPTURED = WM_APP + 11;

class GKeyPanel {
public:
    static constexpr size_t kMaxKeys = 8;

    void create(HWND parent, HINSTANCE inst, int id_change, int id_clear);
    void retranslate();   // label the buttons in the current language
    void set_key_count(uint8_t count);
    void set_binding(uint8_t gkey, const std::wstring& display);
    void set_enabled(bool on);
    void show(bool visible);

    void layout(int x, int y, int width, int row_h, int gap);
    int  height(int row_h, int gap) const;
    void set_font(HFONT font);

    // true if the ID belongs to this panel and was handled.
    bool on_command(int id);

    void cancel_capture();
    bool capturing() const { return capture_target_ != 0; }
    uint8_t capture_target() const { return capture_target_; }
    const app::Keystroke& captured() const { return captured_; }

    // Only for the hook.
    bool feed_key(uint16_t vk, bool down);

private:
    void begin_capture(uint8_t gkey);
    void refresh_capture_text();

    HWND parent_ = nullptr;
    int  id_change_ = 0;
    int  id_clear_ = 0;
    uint8_t count_ = 0;

    std::vector<HWND> label_;
    std::vector<HWND> value_;
    std::vector<HWND> change_;
    std::vector<HWND> clear_;
    std::vector<std::wstring> display_;

    uint8_t capture_target_ = 0;      // 0 = no capture in progress
    app::Keystroke pending_{};
    app::Keystroke captured_{};
};

} // namespace ui
