// Device management on a thread of its own.
//
// The UI owns no device handles and never makes a blocking call: a sleeping wireless device
// runs into the timeout, and that must not freeze the window. Commands go in through a queue,
// results come back as a snapshot, announced via PostMessage.
#pragma once

#include "hidpp/feat_buttons.h"
#include "hidpp/feat_dpi.h"
#include "hidpp/feat_gkeys.h"
#include "hidpp/feat_info.h"
#include "hidpp/feat_rate.h"
#include "hidpp/hidpp_root.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace hidpp {

enum class DeviceKind : uint8_t { Unknown, Mouse, Keyboard };

// A device that was found, with the capabilities it actually reports. Which blocks are valid
// is up to the device -- a mouse has no gkeys, a keyboard has no dpi.
struct DeviceState {
    std::wstring key;              // unit ID as hex, key for the settings
    std::wstring endpoint_key;     // instance ID of the USB interface
    uint8_t  index     = 0;        // HID++ device index
    bool     wireless  = false;    // attached to a receiver
    bool     connected = false;
    DeviceKind kind    = DeviceKind::Unknown;
    DeviceInfo info;
    DpiCaps  dpi;
    RateCaps rate;
    GKeyCaps gkeys;

    // true if ghub-lite itself has set host mode. The UI writes this to the settings so that it
    // survives a restart.
    bool host_mode_forced = false;

    // false if something went wrong during the one-time readout. A wireless device that has just
    // woken up may let a query from the first block go unanswered; a capability is then missing
    // for good, because the cheap tick does not read it again. The manager repeats the readout
    // as long as this is false -- otherwise the rate list, for example, would stay empty
    // forever.
    bool details_complete = false;

    // The name for display. Placeholders are only made up here rather than stored in info.name,
    // so that they follow a change of language.
    std::wstring display_name() const;
};

struct Snapshot {
    std::vector<DeviceState> devices;
    std::wstring status;           // last message for the status line
    bool status_is_error = false;
    bool ghub_running = false;
    bool busy = false;

    const DeviceState* find(const std::wstring& key) const;
};

// Desired state that is re-established after a reconnect or program start.
struct Desired {
    uint16_t dpi          = 0;      // 0 = do not enforce
    uint16_t rate_hz      = 0;
    bool     gkeys_active = false;  // keep the G-keys in software mode

    // Force host mode (0x8100). Only set if the device refused a report rate or DPI in
    // onboard mode -- there they belong to the device profile. On exit the manager switches back to onboard so
    // that the mouse uses its own profile again without ghub-lite.
    bool     host_mode    = false;
};

// Are G HUB processes running right now? They compete for the same HID++ channel.
bool ghub_processes_running();

class Manager {
public:
    Manager();
    ~Manager();
    Manager(const Manager&) = delete;
    Manager& operator=(const Manager&) = delete;

    // notify_msg is posted to notify_hwnd after every change (without payload -- the receiver
    // fetches snapshot() itself).
    //
    // gkey_msg reports a G-key press, immediately rather than through the snapshot:
    //     wParam = MAKEWPARAM(key 1..n, pressed 0/1)
    //     lParam = unit ID of the device
    // The action is deliberately executed on the UI thread: that is where the assignment table
    // lives, and PostMessage costs far less than a millisecond when idle.
    void start(void* notify_hwnd, unsigned notify_msg, unsigned gkey_msg);
    void stop();

    void refresh(bool full_scan);
    void set_dpi(const std::wstring& key, uint16_t dpi);
    void set_rate(const std::wstring& key, uint16_t hz);
    void set_gkey_active(const std::wstring& key, bool on);
    void set_desired(const std::wstring& key, Desired d);

    std::shared_ptr<const Snapshot> snapshot() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace hidpp
