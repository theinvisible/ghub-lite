// Key combination: capture, store, send.
//
// The INI holds the combination in a language-neutral form ("Ctrl+Shift+F13"), it is displayed
// in the language of the UI ("Strg+Umschalt+F13" in German). The INI should remain readable on
// another system with a different language.
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>

namespace app {

struct Keystroke {
    uint16_t vk    = 0;   // virtual key code of the main key, 0 = nothing assigned
    bool     ctrl  = false;
    bool     alt   = false;
    bool     shift = false;
    bool     win   = false;

    bool empty() const { return vk == 0; }
    bool operator==(const Keystroke& o) const {
        return vk == o.vk && ctrl == o.ctrl && alt == o.alt && shift == o.shift && win == o.win;
    }
};

// Triggers the combination: press the modifiers, press the key, release everything in reverse
// order. Nothing may be left stuck.
bool send(const Keystroke& k);

// "Ctrl+Shift+F13" -- for the INI.
std::wstring to_storage(const Keystroke& k);
bool from_storage(const std::wstring& text, Keystroke* out);

// "Strg+Umschalt+F13" or "Ctrl+Shift+F13" -- for display, depending on the language.
std::wstring to_display(const Keystroke& k);

// Only the modifiers, "Strg+Umschalt+" -- the preview while a combination is being captured.
std::wstring modifiers_to_display(const Keystroke& k);

// Name of a single key the way Windows calls it (uses the keyboard layout).
std::wstring key_name(uint16_t vk);

// true for Ctrl/Alt/Shift/Windows in all variants -- such keys are no good as the main key of
// a combination.
bool is_modifier(uint16_t vk);

} // namespace app
