// G-keys: feature 0x8010 (GKEYS).
//
// Important for understanding: 0x8010 does not remap anything. It switches the G-keys to
// software mode, whereby their key events come in as HID++ reports instead of triggering the
// onboard assignment. What happens then is up to ghub-lite.
//
// Measured on the G815 (HID++ 4.2, GKeys v0 at feature index 10):
//   fn0 getCount              -> 5
//   fn1 getPhysicalLayout     -> 00 05
//   fn2 enableSoftwareControl -> echo of the value set
//   Report: 11 FF <featIdx> 00 <mask...>   (event 0, swId 0)
#pragma once

#include "hidpp/hidpp_root.h"

#include <cstdint>
#include <string>

namespace hidpp {

struct GKeyCaps {
    bool    valid = false;
    uint8_t count = 0;          // G1..Gn
    uint8_t feature_index = 0;  // to recognise the reports in the stream
};

bool read_gkeys(Device& dev, GKeyCaps* out);

// Switch software mode. Off means: the keyboard does its onboard thing again.
bool set_gkey_software_mode(Device& dev, bool on, std::wstring* error_out);

// Interpret an incoming report as G-key state.
// Returns false if the report does not come from this feature.
//
// The mask is a bit mask of the keys currently held down, bit 0 = G1. The caller derives
// edges by comparing it with the previous mask.
bool decode_gkey_event(const uint8_t* data, size_t len, uint8_t dev_index,
                       uint8_t feature_index, uint16_t* mask_out);

} // namespace hidpp
