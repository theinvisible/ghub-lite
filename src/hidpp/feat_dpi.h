// DPI: features 0x2201 (AdjustableDpi) and 0x2202 (ExtendedAdjustableDpi).
//
// Verified on the G502 X PLUS (0x2201 v2) and the G309 LIGHTSPEED (0x2202 v0). Separate Y values
// and the lift-off distance follow the protocol only: the G309 offers neither.
#pragma once

#include "hidpp/hidpp_root.h"

#include <cstdint>
#include <string>
#include <vector>

namespace hidpp {

// One section of the DPI list. step == 0 means a single fixed value (to == from).
struct DpiSegment {
    uint16_t from = 0;
    uint16_t to   = 0;
    uint16_t step = 0;
};

struct DpiCaps {
    bool     valid        = false;
    uint16_t via_feature  = 0;     // 0x2201 or 0x2202
    uint8_t  sensor_count = 0;
    uint16_t current      = 0;
    uint16_t dflt         = 0;
    bool     has_y        = false; // 0x2202 only: Y can be set separately
    bool     has_lod      = false; // 0x2202 only: lift-off distance can be set
    uint8_t  lod          = 0;     // passed along unchanged when writing
    std::vector<DpiSegment> segments;

    uint16_t min() const;
    uint16_t max() const;
    // Nearest valid value for a desired value (snapped to the step size).
    uint16_t snap(int wanted) const;
    // Enumeration of all steps -- only use it if the number is manageable.
    std::vector<uint16_t> enumerate(size_t limit = 4096) const;
    std::wstring describe() const;
};

bool read_dpi(Device& dev, DpiCaps* out);

// Only re-read the active value, through the feature that read_dpi() found. On failure caps
// stays unchanged -- a timeout must not wipe the known capabilities.
bool read_dpi_current(Device& dev, DpiCaps* caps);
// refused: the device answered with an error, as opposed to not answering at all.
bool write_dpi(Device& dev, const DpiCaps& caps, uint16_t dpi, std::wstring* error_out,
               bool* refused = nullptr);

} // namespace hidpp
