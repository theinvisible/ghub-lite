#include "hidpp/feat_buttons.h"

#include "i18n/i18n.h"

#include <algorithm>
#include <utility>

namespace hidpp {

using i18n::tr;

namespace {

constexpr uint8_t kHidBack    = 4;
constexpr uint8_t kHidForward = 5;

// Only measured models. Every line comes from hidpp_dump --spy on the real device.
constexpr ButtonLayout kLayouts[] = {
    {0x4099, 4, 6},   // G502 X PLUS, LIGHTSPEED
    {0xC095, 4, 6},   // G502 X PLUS, cable
};

// Puts code at pos and gives the previous holder of code the code that was at pos.
void place(std::vector<uint8_t>& map, uint8_t pos, uint8_t code) {
    if (pos == 0 || pos > map.size()) return;
    const auto it = std::find(map.begin(), map.end(), code);
    if (it != map.end()) std::swap(*it, map[pos - 1u]);
    else map[pos - 1u] = code;
}

} // namespace

const ButtonLayout* find_button_layout(const DeviceInfo& info) {
    for (const auto& l : kLayouts)
        for (uint16_t id : info.model_ids)
            if (id != 0 && id == l.model_id) return &l;
    return nullptr;
}

bool read_button_mapping(Device& dev, std::vector<uint8_t>* out) {
    Reply count = dev.call(kFeatMouseButtonSpy, 0);
    if (!count) return false;
    Reply map = dev.call(kFeatMouseButtonSpy, 3);
    if (!map) return false;

    const size_t n = std::min<size_t>(count.param(0), map.param_len());
    out->assign(map.params(), map.params() + n);
    return !out->empty();
}

bool write_button_mapping(Device& dev, const std::vector<uint8_t>& mapping, std::wstring* error_out) {
    // An empty or too short mapping would fill the remaining positions with 0 -- that is, switch
    // buttons off. Only write complete tables.
    if (mapping.empty() || mapping.size() > 16) {
        if (error_out) *error_out = tr(L"invalid button mapping");
        return false;
    }
    // Device::call only takes an initializer_list; here, however, the length is only known at
    // run time -- hence straight through the channel.
    auto fi = dev.feature(kFeatMouseButtonSpy);
    if (!fi || !dev.channel()) {
        if (error_out) *error_out = tr(L"device does not support 0x8110");
        return false;
    }
    Reply w = dev.channel()->call(dev.index(), fi->index, 4, mapping.data(), mapping.size());
    if (!w) {
        if (error_out) *error_out = describe(w);
        return false;
    }
    return true;
}

std::vector<uint8_t> host_button_mapping(std::vector<uint8_t> current, const ButtonLayout& layout) {
    place(current, layout.back, kHidBack);
    place(current, layout.forward, kHidForward);
    return current;
}

} // namespace hidpp
