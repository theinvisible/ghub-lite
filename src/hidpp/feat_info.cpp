#include "hidpp/feat_info.h"

#include "i18n/i18n.h"

#include <cwchar>

namespace hidpp {

using i18n::tr;

std::wstring read_device_name(Device& dev) {
    Reply count = dev.call(kFeatDeviceName, 0);
    if (!count) return {};
    const uint8_t total = count.param(0);

    std::wstring name;
    // Each call returns up to 16 characters; the offset counts characters, not reports.
    for (uint8_t off = 0; off < total && name.size() < 64;) {
        Reply chunk = dev.call(kFeatDeviceName, 1, {off});
        if (!chunk) break;
        const size_t before = name.size();
        for (size_t i = 0; i < chunk.param_len() && name.size() < total; ++i) {
            const uint8_t c = chunk.param(i);
            if (c == 0) break;
            name += static_cast<wchar_t>(c);
        }
        if (name.size() == before) break;   // no progress: avoid an endless loop
        off = static_cast<uint8_t>(name.size());
    }
    return name;
}

bool read_device_info(Device& dev, DeviceInfo* out) {
    *out = DeviceInfo{};
    out->name = read_device_name(dev);

    // 0x0003 fn0: entityCnt(1), unitId(4), transport(2), modelId(6), ...
    // Measured on the G502 X PLUS: 0C C4 F5 15 BE 00 0C ... -> unitId C4F515BE
    if (Reply r = dev.call(kFeatDeviceInfo, 0)) {
        out->unit_id = (static_cast<uint32_t>(r.param(1)) << 24) |
                       (static_cast<uint32_t>(r.param(2)) << 16) |
                       (static_cast<uint32_t>(r.param(3)) << 8) |
                        static_cast<uint32_t>(r.param(4));
        for (size_t i = 0; i < 3; ++i) out->model_ids[i] = r.param_u16(7 + 2 * i);
    }

    // 0x1004 fn1: stateOfCharge(1), batteryLevel(1), chargingStatus(1), externalPower(1)
    if (dev.has(kFeatUnifiedBattery)) {
        if (Reply r = dev.call(kFeatUnifiedBattery, 1)) {
            out->has_battery = true;
            out->battery_percent = r.param(0);
            const uint8_t cs = r.param(2);
            out->charge = cs <= static_cast<uint8_t>(ChargeState::Error)
                              ? static_cast<ChargeState>(cs) : ChargeState::Discharging;
        }
    } else if (dev.has(kFeatBatteryStatus)) {
        // 0x1000 fn0: batteryDischargeLevel(1), batteryDischargeNextLevel(1), status(1)
        if (Reply r = dev.call(kFeatBatteryStatus, 0)) {
            out->has_battery = true;
            out->battery_percent = r.param(0);
            out->charge = r.param(2) == 0 ? ChargeState::Discharging : ChargeState::Charging;
        }
    }

    // 0x8100 fn2 getOnboardMode -- strictly read-only. fn1 would be setOnboardMode and
    // deliberately stays untouched as long as writing profiles is not implemented.
    if (dev.has(kFeatOnboardProfiles)) {
        if (Reply r = dev.call(kFeatOnboardProfiles, 2)) {
            const uint8_t m = r.param(0);
            out->onboard = (m == 1 || m == 2) ? static_cast<OnboardMode>(m) : OnboardMode::Unknown;
        }
    }

    return !out->name.empty() || out->unit_id != 0;
}

OnboardMode read_onboard_mode(Device& dev) {
    if (!dev.has(kFeatOnboardProfiles)) return OnboardMode::Unknown;
    Reply r = dev.call(kFeatOnboardProfiles, 2);
    if (!r) return OnboardMode::Unknown;
    const uint8_t m = r.param(0);
    return (m == 1 || m == 2) ? static_cast<OnboardMode>(m) : OnboardMode::Unknown;
}

bool set_onboard_mode(Device& dev, OnboardMode mode, std::wstring* error_out) {
    if (!dev.has(kFeatOnboardProfiles)) {
        if (error_out) *error_out = tr(L"device does not support onboard profiles");
        return false;
    }
    if (mode != OnboardMode::Onboard && mode != OnboardMode::Host) {
        if (error_out) *error_out = tr(L"invalid mode");
        return false;
    }

    Reply r = dev.call(kFeatOnboardProfiles, 1, {static_cast<uint8_t>(mode)});
    if (!r) {
        if (error_out) *error_out = describe(r);
        return false;
    }

    // Read back instead of trusting the reply: fn1 acknowledges even if the device then ignores
    // the request.
    if (read_onboard_mode(dev) != mode) {
        if (error_out) *error_out = tr(L"device did not adopt the mode");
        return false;
    }
    return true;
}

std::wstring DeviceInfo::unit_key() const {
    wchar_t buf[16];
    swprintf(buf, 16, L"%08X", unit_id);
    return buf;
}

const wchar_t* onboard_mode_text(OnboardMode m) {
    switch (m) {
        case OnboardMode::Onboard: return tr(L"onboard mode");
        case OnboardMode::Host:    return tr(L"host mode");
        default:                   return tr(L"mode unknown");
    }
}

const wchar_t* charge_state_text(ChargeState c) {
    switch (c) {
        case ChargeState::Charging:
        case ChargeState::ChargingSlow: return tr(L"charging");
        case ChargeState::Complete:     return tr(L"full");
        case ChargeState::Error:        return tr(L"charging error");
        default:                        return tr(L"battery");
    }
}

} // namespace hidpp
