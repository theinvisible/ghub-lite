#include "hidpp/feat_dpi.h"

#include "i18n/i18n.h"

#include <algorithm>
#include <cwchar>

namespace hidpp {

using i18n::tr;

namespace {

// The DPI list of 0x2201 fn1 and 0x2202 fn2 is a sequence of u16, terminated by 0x0000.
// A value with mask 0xE000 set is not a DPI value but a step size: it sits between the start
// and the end of a range. The end can be the start of the next range at the same time.
//
// Measured:
//   G502 X PLUS  0064 | E032 | 6400 | 0000                 ->  100..25600 in steps of 50
//   G309         0064 | E032 | 3200 | E064 | 6400 | 0000   ->  100..12800 in steps of 50,
//                                                              12800..25600 in steps of 100
constexpr uint16_t kStepMask = 0xE000;

std::vector<DpiSegment> parse_dpi_list(const uint8_t* p, size_t len) {
    std::vector<uint16_t> values;
    for (size_t i = 0; i + 1 < len; i += 2) {
        const uint16_t v = static_cast<uint16_t>((p[i] << 8) | p[i + 1]);
        if (v == 0) break;
        values.push_back(v);
    }

    std::vector<DpiSegment> segs;
    for (size_t i = 0; i < values.size(); ++i) {
        const auto is_step = [&](size_t k) {
            return k < values.size() && (values[k] & kStepMask) == kStepMask;
        };
        if (is_step(i)) {
            // Without a value on both sides it is not a range.
            if (i == 0 || i + 1 >= values.size() || is_step(i - 1) || is_step(i + 1)) continue;
            DpiSegment s;
            s.from = values[i - 1];
            s.step = static_cast<uint16_t>(values[i] & ~kStepMask);
            s.to   = values[i + 1];
            if (s.step == 0) s.step = 1;
            if (s.to < s.from) std::swap(s.from, s.to);
            segs.push_back(s);
        } else if (!is_step(i + 1) && (i == 0 || !is_step(i - 1))) {
            segs.push_back(DpiSegment{values[i], values[i], 0});
        }
    }
    return segs;
}

bool read_dpi_2201(Device& dev, DpiCaps* out) {
    Reply count = dev.call(kFeatAdjustableDpi, 0);
    if (!count) return false;
    out->sensor_count = count.param(0) ? count.param(0) : 1;

    Reply list = dev.call(kFeatAdjustableDpi, 1, {0});
    if (!list) return false;
    // param[0] mirrors the sensor index, the u16 sequence starts at param[1].
    out->segments = parse_dpi_list(list.params() + 1, list.param_len() - 1);

    out->via_feature = kFeatAdjustableDpi;
    if (!read_dpi_current(dev, out)) return false;

    out->valid = !out->segments.empty();
    return out->valid;
}

// Verified on the G309 LIGHTSPEED (0x2202 v0). Unlike 0x2201 the list comes in pages, and X and
// Y are separate directions.
bool read_dpi_2202(Device& dev, DpiCaps* out) {
    Reply count = dev.call(kFeatExtAdjustableDpi, 0);
    if (!count) return false;
    out->sensor_count = count.param(0) ? count.param(0) : 1;

    // fn1 getSensorCapabilities: param[2] bit 0 = Y can be set separately, bit 1 = lift-off
    // distance can be set.
    Reply caps = dev.call(kFeatExtAdjustableDpi, 1, {0});
    if (!caps) return false;
    out->has_y   = (caps.param(2) & 0x01) != 0;
    out->has_lod = (caps.param(2) & 0x02) != 0;

    // fn2 getSensorDpiRanges(sensorIdx, direction, page). The reply mirrors all three, so the
    // list starts at param[3]. That leaves an odd 13 bytes per page: a u16 can straddle two
    // pages, hence collect the bytes first and parse afterwards.
    constexpr size_t kHeader = 3;
    std::vector<uint8_t> bytes;
    bool terminated = false;
    for (uint8_t page = 0; page < 8 && !terminated; ++page) {
        Reply r = dev.call(kFeatExtAdjustableDpi, 2, {0, 0, page});
        // Half a list must not pass for the whole one -- the next tick tries again.
        if (!r || r.param_len() <= kHeader) return false;
        bytes.insert(bytes.end(), r.params() + kHeader, r.params() + r.param_len());
        for (size_t i = 0; i + 1 < bytes.size() && !terminated; i += 2)
            terminated = bytes[i] == 0 && bytes[i + 1] == 0;
    }
    out->segments = parse_dpi_list(bytes.data(), bytes.size());

    out->via_feature = kFeatExtAdjustableDpi;
    if (!read_dpi_current(dev, out)) return false;

    out->valid = !out->segments.empty();
    return out->valid;
}

} // namespace

uint16_t DpiCaps::min() const {
    uint16_t m = 0;
    for (const auto& s : segments) if (m == 0 || s.from < m) m = s.from;
    return m;
}

uint16_t DpiCaps::max() const {
    uint16_t m = 0;
    for (const auto& s : segments) if (s.to > m) m = s.to;
    return m;
}

uint16_t DpiCaps::snap(int wanted) const {
    if (segments.empty()) return 0;
    if (wanted < min()) return min();
    if (wanted > max()) return max();

    uint16_t best = min();
    int best_delta = 0x7FFFFFFF;
    for (const auto& s : segments) {
        uint16_t candidate;
        if (s.step == 0) {
            candidate = s.from;
        } else {
            const int clamped = std::clamp(wanted, static_cast<int>(s.from), static_cast<int>(s.to));
            const int steps = (clamped - s.from + s.step / 2) / s.step;
            candidate = static_cast<uint16_t>(std::min<int>(s.from + steps * s.step, s.to));
        }
        const int delta = std::abs(static_cast<int>(candidate) - wanted);
        if (delta < best_delta) { best_delta = delta; best = candidate; }
    }
    return best;
}

std::vector<uint16_t> DpiCaps::enumerate(size_t limit) const {
    std::vector<uint16_t> out;
    for (const auto& s : segments) {
        if (s.step == 0) {
            out.push_back(s.from);
            continue;
        }
        for (int v = s.from; v <= s.to && out.size() < limit; v += s.step)
            out.push_back(static_cast<uint16_t>(v));
        if (out.size() >= limit) break;
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::wstring DpiCaps::describe() const {
    if (!valid) return tr(L"no DPI feature");
    std::wstring s;
    wchar_t buf[96];
    for (size_t i = 0; i < segments.size(); ++i) {
        const auto& g = segments[i];
        if (g.step == 0) swprintf(buf, 96, L"%u", g.from);
        else             swprintf(buf, 96, tr(L"%u–%u (step %u)"), g.from, g.to, g.step);
        if (i) s += L", ";
        s += buf;
    }
    return s;
}

bool read_dpi(Device& dev, DpiCaps* out) {
    *out = DpiCaps{};
    if (dev.has(kFeatExtAdjustableDpi)) return read_dpi_2202(dev, out);
    if (dev.has(kFeatAdjustableDpi))    return read_dpi_2201(dev, out);
    return false;
}

bool read_dpi_current(Device& dev, DpiCaps* caps) {
    // 0x2201 fn2 getSensorDpi and 0x2202 fn5 getSensorDpiParameters start with the same layout:
    // param[0]=sensorIdx, then the current value and the default value as u16. 0x2202 continues
    // with the same pair for Y and the lift-off distance.
    Reply cur;
    if (caps->via_feature == kFeatExtAdjustableDpi)
        cur = dev.call(kFeatExtAdjustableDpi, 5, {0});
    else if (caps->via_feature == kFeatAdjustableDpi)
        cur = dev.call(kFeatAdjustableDpi, 2, {0});
    if (!cur) return false;

    caps->current = cur.param_u16(1);
    caps->dflt    = cur.param_u16(3);
    if (caps->via_feature == kFeatExtAdjustableDpi) caps->lod = cur.param(9);
    return true;
}

bool write_dpi(Device& dev, const DpiCaps& caps, uint16_t dpi, std::wstring* error_out,
               bool* refused) {
    if (refused) *refused = false;
    if (!caps.valid) {
        if (error_out) *error_out = tr(L"device has no adjustable resolution");
        return false;
    }
    const uint16_t value = caps.snap(dpi);
    const uint8_t hi = static_cast<uint8_t>(value >> 8);
    const uint8_t lo = static_cast<uint8_t>(value & 0xFF);

    Reply r;
    if (caps.via_feature == kFeatExtAdjustableDpi) {
        // fn6 setSensorDpiParameters(sensor, dpiX, dpiY, lod). What the device cannot set stays
        // 0. The lift-off distance has to go along unchanged: 0 is not "keep" but "low".
        const uint8_t y_hi = caps.has_y ? hi : uint8_t{0};
        const uint8_t y_lo = caps.has_y ? lo : uint8_t{0};
        const uint8_t lod  = caps.has_lod ? caps.lod : uint8_t{0};
        r = dev.call(kFeatExtAdjustableDpi, 6, {0, hi, lo, y_hi, y_lo, lod});
    } else {
        r = dev.call(kFeatAdjustableDpi, 3, {0, hi, lo});
    }
    if (!r) {
        if (refused) *refused = r.status == Status::DeviceError;
        if (error_out) *error_out = describe(r);
        return false;
    }
    return true;
}

} // namespace hidpp
