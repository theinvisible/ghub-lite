// DPI: features 0x2201 (AdjustableDpi) and 0x2202 (ExtendedAdjustableDpi).
//
// Verified on the G502 X PLUS against 0x2201 v2. The 0x2202 path is implemented from the
// protocol but has not been cross-checked here for lack of a device -- see the comment in
// feat_dpi.cpp.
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
bool write_dpi(Device& dev, const DpiCaps& caps, uint16_t dpi, std::wstring* error_out);

} // namespace hidpp
