// Custom-drawn slider.
//
// The comctl32 trackbar cannot be recoloured convincingly in dark mode (track and thumb stay
// light), hence a control of our own here. It is deliberately lean: one track, one thumb,
// keyboard operation, snapping to a step size.
#pragma once

#include <windows.h>

namespace ui {

class Theme;

inline constexpr wchar_t kSliderClass[] = L"GhubSlider";

// To the parent window: wParam = MAKEWPARAM(ctrlId, final), lParam = value.
// final == 0 while dragging, 1 on release or on keyboard operation.
inline constexpr UINT WM_SLIDER_CHANGED = WM_APP + 10;

enum SliderMessage : UINT {
    SLM_SETRANGE = WM_USER + 1,   // wParam = min, lParam = max
    SLM_SETSTEP  = WM_USER + 2,   // wParam = step size
    SLM_SETVALUE = WM_USER + 3,   // wParam = value
    SLM_GETVALUE = WM_USER + 4,
    SLM_SETTHEME = WM_USER + 5,   // lParam = const Theme*
};

bool register_slider_class(HINSTANCE inst);

} // namespace ui
