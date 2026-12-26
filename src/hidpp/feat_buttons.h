// Button mapping in host mode: feature 0x8110 (MouseButtonSpy).
//
// In onboard mode the profile in the device assigns a function to every physical button. In
// host mode the mapping of 0x8110 applies instead, and after waking up that is the identity:
// physical position n goes out as HID button n. For mice, Windows only evaluates HID buttons
// 1..5 -- if a thumb button sits at position 6 or higher, it is dead in host mode. Measured
// on the G502 X PLUS: Forward at position 6.
//
// Assignment according to cvuchener/hidpp (IMouseButtonSpy), confirmed on the G502 X PLUS:
//   fn0 getMouseButtonCount   -> count (G502 X PLUS: 11)
//   fn1 startMouseButtonSpy / fn2 stopMouseButtonSpy
//   fn3 getMouseButtonMapping -> one byte per position, 0 = disabled for HID, 1..16
//   fn4 setMouseButtonMapping -- according to invisible-ptt only honoured in host mode, and
//                                lost when the device falls asleep
//   Report (event 0): 11 <idx> <feat> 00 <state BE16>, bit n = position n+1
#pragma once

#include "hidpp/feat_info.h"
#include "hidpp/hidpp_root.h"

#include <cstdint>
#include <string>
#include <vector>

namespace hidpp {

// Where a model's thumb buttons physically sit (1-based positions in 0x8110).
struct ButtonLayout {
    uint16_t model_id;    // one of the modelIds from 0x0003
    uint8_t  back;        // to become HID button 4
    uint8_t  forward;     // to become HID button 5
};

// nullptr if nothing has been measured for this model -- the mapping then stays untouched.
const ButtonLayout* find_button_layout(const DeviceInfo& info);

// fn0 + fn3. Returns exactly as many entries as the device reports buttons.
bool read_button_mapping(Device& dev, std::vector<uint8_t>* out);
bool write_button_mapping(Device& dev, const std::vector<uint8_t>& mapping, std::wstring* error_out);

// The mapping that should apply in host mode: starting from the current one, Back and Forward
// are put on HID 4 and 5. Whoever held these codes before gets the freed ones in exchange --
// that way no button is lost, at worst it ends up on a HID number that Windows ignores
// anyway.
std::vector<uint8_t> host_button_mapping(std::vector<uint8_t> current, const ButtonLayout& layout);

} // namespace hidpp
