// Report rate: features 0x8060 (ReportRate) and 0x8061 (ExtendedAdjustableReportRate).
//
// Verified on the G502 X PLUS against 0x8060 v0: bitmap 0x8B = bits 0,1,3,7
// -> 1/2/4/8 ms -> 1000/500/250/125 Hz. 0x8061 is verified on the G309
// LIGHTSPEED (v0, up to 1000 Hz); rates above that have not been seen on a device yet.
#pragma once

#include "hidpp/hidpp_root.h"

#include <cstdint>
#include <string>
#include <vector>

namespace hidpp {

struct RateCaps {
    bool     valid       = false;
    uint16_t via_feature = 0;      // 0x8060 or 0x8061
    uint16_t current_hz  = 0;
    uint8_t  connection  = 0;      // 0x8061 only: 0 = cable, 1 = wireless
    std::vector<uint16_t> rates_hz;   // sorted in ascending order

    bool supports(uint16_t hz) const;
    std::wstring describe() const;
};

// wireless == true if the device is attached to a receiver (relevant for 0x8061, which keeps
// its rate per connection type).
bool read_rate(Device& dev, bool wireless, RateCaps* out);

// Only re-read the active rate, through the feature that read_rate() found. On failure caps
// stays unchanged -- a timeout must not wipe the rate list.
bool read_rate_current(Device& dev, RateCaps* caps);
// refused: the device answered with an error, as opposed to not answering at all.
bool write_rate(Device& dev, const RateCaps& caps, uint16_t hz, std::wstring* error_out,
                bool* refused = nullptr);

} // namespace hidpp
