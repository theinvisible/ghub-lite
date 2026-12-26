// HID interface enumeration through SetupAPI.
//
// For HID++ only the vendor-defined collections are of interest. On Windows the actual mouse
// collection (usage page 0x01) carries the identifier HID_DEVICE_SYSTEM_MOUSE and cannot be
// opened with write access -- the vendor collections can, without admin rights. The whole
// project rests on that.
//
// Which vendor page is used depends on the device (measured on this hardware):
//   G502 X PLUS mouse on a LIGHTSPEED receiver : 0xFF00, usage 0x0001 / 0x0002
//   G815 keyboard                              : 0xFF43, usage 0x0602 / 0x0604
// So the usage numbers do not carry over, but the report lengths do. That is why we classify
// by length instead of by usage.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace hidpp {

inline constexpr uint16_t kVendorLogitech = 0x046D;

// Vendor-defined usage pages start at 0xFF00.
inline constexpr uint16_t kUsagePageVendorFirst = 0xFF00;

// Report lengths including the leading report ID byte.
inline constexpr uint16_t kLenShort    = 7;    // report ID 0x10
inline constexpr uint16_t kLenLong     = 20;   // report ID 0x11
inline constexpr uint16_t kLenVeryLong = 64;   // report ID 0x12

struct HidInterface {
    std::wstring path;          // \?\hid#vid_046d&pid_c53a&mi_02&col02#...
    std::wstring parent_id;     // instance ID of the USB interface node (groups collections)
    std::wstring product;       // HidD_GetProductString, often empty for vendor collections
    uint16_t vendor_id  = 0;
    uint16_t product_id = 0;
    uint16_t usage_page = 0;
    uint16_t usage      = 0;
    uint16_t input_len  = 0;    // including the leading report ID byte
    uint16_t output_len = 0;
};

// Lists all HID interfaces present. vid_filter == 0 means "all".
std::vector<HidInterface> enumerate(uint16_t vid_filter = 0);

// The vendor collections of a USB interface. Not every device has all three: the G502 on the
// receiver comes with short+long, the G815 with long+very long.
struct HidppEndpoint {
    HidInterface short_col;
    HidInterface long_col;
    HidInterface very_long_col;

    bool has_short() const { return !short_col.path.empty(); }
    bool has_very_long() const { return !very_long_col.path.empty(); }
};

// Groups the vendor collections by parent_id and returns one endpoint for each. Endpoints
// without a long collection are discarded -- HID++ 2.0 does not work without it.
std::vector<HidppEndpoint> find_endpoints(uint16_t vid_filter = kVendorLogitech);

} // namespace hidpp
