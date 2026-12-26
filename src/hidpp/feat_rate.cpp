#include "hidpp/feat_rate.h"

#include "i18n/i18n.h"

#include <algorithm>
#include <cwchar>

namespace hidpp {

using i18n::tr;

namespace {

// 0x8061 knows no milliseconds, only indices into a fixed rate table.
constexpr uint16_t kExtRates[] = {125, 250, 500, 1000, 2000, 4000, 8000};
constexpr size_t   kExtRateCount = sizeof(kExtRates) / sizeof(kExtRates[0]);

bool read_rate_8060(Device& dev, RateCaps* out) {
    Reply list = dev.call(kFeatReportRate, 0);
    if (!list) return false;

    // Bitmap: bit i set -> an interval of (i+1) ms is supported.
    const uint8_t bitmap = list.param(0);
    for (int i = 0; i < 8; ++i) {
        if (!(bitmap & (1 << i))) continue;
        out->rates_hz.push_back(static_cast<uint16_t>(1000 / (i + 1)));
    }

    out->via_feature = kFeatReportRate;
    read_rate_current(dev, out);
    out->valid = !out->rates_hz.empty();
    return out->valid;
}

// 0x8061: fn0 getDeviceCapabilities(connection), fn1 getActualReportRateList, fn2
// getReportRate(connection), fn3 setReportRate for the connection in use.
bool read_rate_8061(Device& dev, bool wireless, RateCaps* out) {
    Reply caps = dev.call(kFeatExtReportRate, 1);
    if (!caps) return false;

    // Bit field over the rate table above; bit n -> kExtRates[n].
    const uint16_t bits = caps.param_u16(0);
    for (size_t i = 0; i < kExtRateCount; ++i)
        if (bits & (1u << i)) out->rates_hz.push_back(kExtRates[i]);

    out->via_feature = kFeatExtReportRate;
    out->connection  = wireless ? 1 : 0;
    read_rate_current(dev, out);
    out->valid = !out->rates_hz.empty();
    return out->valid;
}

} // namespace

bool RateCaps::supports(uint16_t hz) const {
    return std::find(rates_hz.begin(), rates_hz.end(), hz) != rates_hz.end();
}

std::wstring RateCaps::describe() const {
    if (!valid) return tr(L"no adjustable report rate");
    std::wstring s;
    wchar_t buf[24];
    for (size_t i = 0; i < rates_hz.size(); ++i) {
        swprintf(buf, 24, L"%u", rates_hz[i]);
        if (i) s += L", ";
        s += buf;
    }
    return s + L" Hz";
}

bool read_rate(Device& dev, bool wireless, RateCaps* out) {
    *out = RateCaps{};
    // 0x8061 takes precedence: devices that report both list the finer rates there.
    if (dev.has(kFeatExtReportRate) && read_rate_8061(dev, wireless, out)) return true;
    *out = RateCaps{};
    if (dev.has(kFeatReportRate)) return read_rate_8060(dev, out);
    return false;
}

bool read_rate_current(Device& dev, RateCaps* caps) {
    if (caps->via_feature == kFeatExtReportRate) {
        // Without the connection type the G309 answers for the cable: always 1000 Hz, no matter
        // what is active over the air.
        Reply cur = dev.call(kFeatExtReportRate, 2, {caps->connection});
        if (!cur || cur.param(0) >= kExtRateCount) return false;
        caps->current_hz = kExtRates[cur.param(0)];
        return true;
    }
    if (caps->via_feature == kFeatReportRate) {
        // The reply is the interval in milliseconds, not the frequency.
        Reply cur = dev.call(kFeatReportRate, 1);
        if (!cur || cur.param(0) == 0) return false;
        caps->current_hz = static_cast<uint16_t>(1000 / cur.param(0));
        return true;
    }
    return false;
}

bool write_rate(Device& dev, const RateCaps& caps, uint16_t hz, std::wstring* error_out,
                bool* refused) {
    if (refused) *refused = false;
    if (!caps.valid) {
        if (error_out) *error_out = tr(L"device has no adjustable report rate");
        return false;
    }
    if (!caps.supports(hz)) {
        if (error_out) *error_out = tr(L"report rate not offered by this device");
        return false;
    }

    Reply r;
    if (caps.via_feature == kFeatExtReportRate) {
        size_t idx = kExtRateCount;
        for (size_t i = 0; i < kExtRateCount; ++i) if (kExtRates[i] == hz) idx = i;
        if (idx == kExtRateCount) {
            if (error_out) *error_out = tr(L"report rate is not a valid 0x8061 index");
            return false;
        }
        r = dev.call(kFeatExtReportRate, 3, {static_cast<uint8_t>(idx)});
    } else {
        const int ms = 1000 / hz;
        if (ms < 1 || ms > 8) {
            if (error_out) *error_out = tr(L"report rate cannot be expressed with 0x8060");
            return false;
        }
        r = dev.call(kFeatReportRate, 2, {static_cast<uint8_t>(ms)});
    }
    if (!r) {
        if (refused) *refused = r.status == Status::DeviceError;
        if (error_out) *error_out = describe(r);
        return false;
    }
    return true;
}

} // namespace hidpp
