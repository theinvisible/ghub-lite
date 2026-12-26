// Device information: name (0x0005), unit ID (0x0003), battery (0x1004/0x1000),
// onboard mode (0x8100, read-only).
#pragma once

#include "hidpp/hidpp_root.h"

#include <cstdint>
#include <string>

namespace hidpp {

enum class OnboardMode : uint8_t {
    Unknown = 0,
    Onboard = 1,   // device works from its own profile memory
    Host    = 2,   // software is in control; G HUB switches to this
};

enum class ChargeState : uint8_t {
    Discharging = 0,
    Charging    = 1,
    ChargingSlow = 2,
    Complete    = 3,
    Error       = 4,
};

struct DeviceInfo {
    std::wstring name;
    uint32_t unit_id = 0;        // stable key for the settings file
    // modelId from 0x0003: up to three product IDs, one per connection type (wireless, USB, ...).
    // Measured on the G502 X PLUS: 4099 (LIGHTSPEED), C095 (cable), 0000.
    uint16_t model_ids[3] = {};
    bool     has_battery = false;
    uint8_t  battery_percent = 0;
    ChargeState charge = ChargeState::Discharging;
    OnboardMode onboard = OnboardMode::Unknown;

    std::wstring unit_key() const;   // "C4F515BE"
};

// 0x0005: the name arrives in chunks of ASCII.
std::wstring read_device_name(Device& dev);

bool read_device_info(Device& dev, DeviceInfo* out);

// 0x8100 fn1 setOnboardMode. The only place that writes to 0x8100 -- and a pure mode change,
// not a write to the profile memory.
//
// Background: in onboard mode the report rate belongs to the profile in the device, and
// setReportRate is rejected with HID++ error 0x02. It can only be set in host mode. Reads the
// mode back afterwards and only reports success if it really is in place.
bool set_onboard_mode(Device& dev, OnboardMode mode, std::wstring* error_out);

// 0x8100 fn2 on its own -- to check after a mode change.
OnboardMode read_onboard_mode(Device& dev);

const wchar_t* onboard_mode_text(OnboardMode m);
const wchar_t* charge_state_text(ChargeState c);

} // namespace hidpp
