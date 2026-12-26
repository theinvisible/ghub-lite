// Feature resolution: IRoot (0x0000) and IFeatureSet (0x0001).
//
// Feature indices depend on the device and must never be hard-coded. The only exception is
// IRoot itself, which is at index 0 by definition; everything else is looked up through its
// getFeature() and cached afterwards.
#pragma once

#include "hidpp/hidpp_device.h"

#include <cstdint>
#include <map>
#include <optional>
#include <vector>

namespace hidpp {

// Feature IDs used by this project.
enum FeatureId : uint16_t {
    kFeatRoot            = 0x0000,
    kFeatFeatureSet      = 0x0001,
    kFeatDeviceInfo      = 0x0003,
    kFeatDeviceName      = 0x0005,
    kFeatBatteryStatus   = 0x1000,
    kFeatBatteryVoltage  = 0x1001,
    kFeatUnifiedBattery  = 0x1004,
    kFeatAdjustableDpi   = 0x2201,
    kFeatExtAdjustableDpi = 0x2202,
    kFeatReportRate      = 0x8060,
    kFeatExtReportRate   = 0x8061,
    kFeatGKeys           = 0x8010,
    kFeatMKeys           = 0x8020,
    kFeatOnboardProfiles = 0x8100,
    kFeatMouseButtonSpy  = 0x8110,
};

const wchar_t* feature_name(uint16_t id);

struct FeatureInfo {
    uint16_t id      = 0;
    uint8_t  index   = 0;
    uint8_t  type    = 0;   // bit 7 obsolete, bit 6 hidden, bit 5 engineering
    uint8_t  version = 0;

    bool obsolete()    const { return (type & 0x80) != 0; }
    bool hidden()      const { return (type & 0x40) != 0; }
    bool engineering() const { return (type & 0x20) != 0; }
};

// An addressable HID++ device: channel plus device index plus feature cache.
class Device {
public:
    Device(Channel* channel, uint8_t index) : ch_(channel), index_(index) {}

    Channel* channel() const { return ch_; }
    uint8_t index() const { return index_; }

    // IRoot fn1: ping. Returns the protocol version if the device is reachable.
    struct Ping { uint8_t major = 0; uint8_t minor = 0; };
    std::optional<Ping> ping(unsigned timeout_ms = 400);

    // Like ping(), but with the distinction that matters on a receiver: a sleeping device is
    // something other than an empty slot.
    enum class SlotState {
        Awake,      // answers, HID++ 2.0 usable
        Asleep,     // paired but currently unreachable (receiver reports 0x09)
        Empty,      // nothing paired at this index, or switched off (0x08)
        NoAnswer,   // timeout or unexpected reply
    };
    SlotState probe(unsigned timeout_ms = 300);

    // IRoot fn0: feature ID -> index. The result is cached, including a negative one.
    std::optional<FeatureInfo> feature(uint16_t feature_id);
    bool has(uint16_t feature_id) { return feature(feature_id).has_value(); }

    // Has the device answered whether it has this feature? has() alone cannot tell "no" from "no
    // reply" -- both are false.
    bool feature_known(uint16_t feature_id);

    // IFeatureSet: the device's complete feature table, for the probe.
    std::vector<FeatureInfo> enumerate_features();

    // Call of a feature function with automatic index resolution.
    Reply call(uint16_t feature_id, uint8_t func_id,
               std::initializer_list<uint8_t> params = {}, unsigned timeout_ms = 600);

private:
    Channel* ch_ = nullptr;
    uint8_t index_ = 0;
    std::map<uint16_t, std::optional<FeatureInfo>> cache_;
};

} // namespace hidpp
