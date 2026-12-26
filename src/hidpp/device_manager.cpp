#include "hidpp/device_manager.h"

#include "i18n/i18n.h"
#include "hidpp/hid_enum.h"
#include "hidpp/hidpp_device.h"

#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <thread>

namespace hidpp {

using i18n::tr;

std::wstring DeviceState::display_name() const {
    if (!info.name.empty()) return info.name;
    if (!key.empty() && key[0] == L'?') return tr(L"Device (asleep)");
    return tr(L"Logitech mouse");
}

const DeviceState* Snapshot::find(const std::wstring& k) const {
    for (const auto& m : devices) if (m.key == k) return &m;
    return nullptr;
}

bool ghub_processes_running() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    bool found = false;
    if (Process32FirstW(snap, &pe)) {
        do {
            // lghub.exe, lghub_agent.exe, lghub_system_tray.exe, lghub_updater.exe
            if (_wcsnicmp(pe.szExeFile, L"lghub", 5) == 0) { found = true; break; }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}

namespace {

// How long to wait for a ping. A connected device answers within a few milliseconds; the
// value mainly limits how much an empty slot costs.
constexpr unsigned kPingTimeoutMs = 400;
constexpr unsigned kTickMs = 4000;

struct Command {
    enum class Kind { Refresh, FullScan, SetDpi, SetRate, SetGKeys, SetDesired, Quit };
    Kind kind = Kind::Refresh;
    std::wstring key;
    uint16_t value = 0;
    Desired desired{};
};

// What the dispatcher thread needs to interpret a G-key report. Deliberately a small struct
// of its own: the dispatcher does not run on the worker thread and therefore must not touch
// the device list.
struct GKeyWatch {
    uint8_t  dev_index = 0;
    uint8_t  feature_index = 0;
    uint32_t unit_id = 0;
    uint16_t last_mask = 0;
};

// An open receiver or a directly attached device, together with the HID++ devices found on
// it. The Device objects hold the feature cache -- that is why they stay alive across
// ticks.
struct EndpointCtx {
    HidppEndpoint ep;
    std::unique_ptr<Channel> channel;
    std::map<uint8_t, std::unique_ptr<Device>> slots;
    bool talks = false;   // something answered during the last full scan
};

} // namespace

struct Manager::Impl {
    HWND notify_hwnd = nullptr;
    UINT notify_msg  = 0;
    UINT gkey_msg    = 0;

    // Read and written by the dispatcher thread, maintained by the worker.
    std::mutex gkey_mtx;
    std::map<std::wstring, std::vector<GKeyWatch>> gkey_watches;   // by endpoint

    // Runs on the channel's dispatcher thread, not on the worker.
    void on_notification(const std::wstring& endpoint_key, const uint8_t* data, size_t len) {
        std::vector<std::pair<uint8_t, bool>> edges;   // (key 1..n, pressed)
        uint32_t unit_id = 0;
        {
            std::lock_guard<std::mutex> lock(gkey_mtx);
            auto it = gkey_watches.find(endpoint_key);
            if (it == gkey_watches.end()) return;

            for (auto& w : it->second) {
                uint16_t mask = 0;
                if (!decode_gkey_event(data, len, w.dev_index, w.feature_index, &mask)) continue;

                // The keyboard sends the complete state on every change. Edges only emerge from the
                // comparison with the previous mask.
                const uint16_t changed = static_cast<uint16_t>(mask ^ w.last_mask);
                w.last_mask = mask;
                unit_id = w.unit_id;
                for (int bit = 0; bit < 16; ++bit) {
                    if (!(changed & (1u << bit))) continue;
                    edges.emplace_back(static_cast<uint8_t>(bit + 1), (mask & (1u << bit)) != 0);
                }
                break;
            }
        }

        if (!notify_hwnd || !gkey_msg) return;
        for (const auto& [gkey, pressed] : edges) {
            PostMessageW(notify_hwnd, gkey_msg,
                         MAKEWPARAM(gkey, pressed ? 1 : 0), static_cast<LPARAM>(unit_id));
        }
    }

    std::thread worker;
    std::atomic<bool> running{false};
    std::atomic<bool> quit_requested{false};

    std::mutex mtx;
    std::condition_variable cv;
    std::deque<Command> queue;

    mutable std::mutex snap_mtx;
    std::shared_ptr<const Snapshot> snap = std::make_shared<Snapshot>();

    std::map<std::wstring, EndpointCtx> endpoints;   // by parent_id
    std::map<std::wstring, Desired> desired;         // by unit key
    std::vector<DeviceState> devices;

    void push(Command c) {
        {
            std::lock_guard<std::mutex> lock(mtx);
            queue.push_back(std::move(c));
        }
        cv.notify_one();
    }

    // For Quit: the clock is ticking during logoff, queued-up commands must not delay
    // resetting the devices.
    void push_front(Command c) {
        {
            std::lock_guard<std::mutex> lock(mtx);
            queue.push_front(std::move(c));
        }
        cv.notify_one();
    }

    bool any_channel_dead() const {
        return std::any_of(endpoints.begin(), endpoints.end(),
                           [](const auto& e) { return !e.second.channel->healthy(); });
    }

    std::wstring last_status;
    bool last_status_error = false;

    // An empty text means "nothing new to report" -- the last message then stays in place
    // instead of being wiped by the next idle tick.
    void publish(std::wstring status, bool is_error, bool busy) {
        if (status.empty()) {
            status = last_status;
            is_error = last_status_error;
        } else {
            last_status = status;
            last_status_error = is_error;
        }

        // Pass the forced host mode along so that the UI can save it.
        for (auto& d : devices) {
            auto it = desired.find(d.key);
            d.host_mode_forced = it != desired.end() && it->second.host_mode;
        }

        auto s = std::make_shared<Snapshot>();
        s->devices = devices;
        s->status = std::move(status);
        s->status_is_error = is_error;
        s->busy = busy;
        s->ghub_running = ghub_running_cached();
        {
            std::lock_guard<std::mutex> lock(snap_mtx);
            snap = s;
        }
        if (notify_hwnd) PostMessageW(notify_hwnd, notify_msg, 0, 0);
    }

    // ghub_processes_running() takes a snapshot of *all* system processes. Doing that on every
    // publish is the single most expensive item when idle -- and G HUB does not start and stop
    // every second.
    ULONGLONG ghub_checked_at = 0;
    bool ghub_running_flag = false;

    bool ghub_running_cached() {
        const ULONGLONG now = GetTickCount64();
        if (ghub_checked_at == 0 || now - ghub_checked_at >= 30000) {
            ghub_running_flag = ghub_processes_running();
            ghub_checked_at = now;
        }
        return ghub_running_flag;
    }

    // Why was nothing found? Passed through to the status line so that one can tell "no
    // receiver present" from "channel cannot be opened".
    size_t last_endpoint_count = 0;
    std::wstring last_open_error;

    // Reconcile endpoints with reality: open new ones, drop those that have vanished.
    void sync_endpoints() {
        auto found = find_endpoints(kVendorLogitech);
        last_endpoint_count = found.size();
        last_open_error.clear();

        std::map<std::wstring, HidppEndpoint> by_key;
        for (auto& ep : found) by_key[ep.long_col.parent_id] = ep;

        // Also drop a channel with the same key if it is dead: on the same USB port the
        // parent_id stays the same after replugging. If unplugging and plugging in fall into
        // the same WM_DEVICECHANGE collection window, the comparison would otherwise only
        // see "unchanged" and keep the dead handles. The loop below reopens it -- with a
        // fresh feature cache, which is the right thing after replugging anyway.
        for (auto it = endpoints.begin(); it != endpoints.end();) {
            const auto found_it = by_key.find(it->first);
            const bool gone  = found_it == by_key.end();
            const bool stale = !gone && (!it->second.channel->healthy() ||
                                         it->second.ep.long_col.path != found_it->second.long_col.path);
            if (gone || stale) it = endpoints.erase(it);
            else ++it;
        }

        for (auto& [key, ep] : by_key) {
            if (endpoints.count(key)) continue;
            EndpointCtx ctx;
            ctx.ep = ep;
            ctx.channel = std::make_unique<Channel>();
            std::wstring err;
            if (!ctx.channel->open(ep, &err)) {   // e.g. opened exclusively by someone else
                last_open_error = err;
                continue;
            }
            const std::wstring ep_key = key;
            ctx.channel->set_notification_handler(
                [this, ep_key](const uint8_t* d, size_t n) { on_notification(ep_key, d, n); });
            endpoints.emplace(key, std::move(ctx));
        }
    }

    std::wstring scan_failure_reason() const {
        if (last_endpoint_count == 0)
            return tr(L"No Logitech HID++ endpoint found (receiver plugged in?).");
        if (endpoints.empty())
            return std::wstring(tr(L"Could not open the HID++ channel: ")) +
                   (last_open_error.empty() ? tr(L"unknown reason")
                                            : last_open_error.c_str());
        return tr(L"Receiver reachable, but no paired device with DPI or report rate.");
    }

    // Full probing of all slots. Expensive, hence only at startup, on WM_DEVICECHANGE and on
    // explicit request.
    void full_scan() {
        sync_endpoints();
        devices.clear();

        for (auto& [key, ctx] : endpoints) {
            // Probe all slots first. The receiver promptly acknowledges an empty slot with 0x08 --
            // so a timeout does not mean "empty" but "there is something that is not transmitting
            // right now". That only holds as long as the receiver answers at all, though;
            // otherwise we would end up with nothing but phantom devices.
            std::map<uint8_t, Device::SlotState> states;
            bool receiver_talks = false;
            for (int slot = 0; slot <= kMaxPairedSlot; ++slot) {
                const uint8_t index = (slot == 0) ? kIndexDirect : static_cast<uint8_t>(slot);
                auto& slot_dev = ctx.slots[index];
                if (!slot_dev) slot_dev = std::make_unique<Device>(ctx.channel.get(), index);
                const auto state = slot_dev->probe(kPingTimeoutMs);
                states[index] = state;
                if (state != Device::SlotState::NoAnswer) receiver_talks = true;
            }
            ctx.talks = receiver_talks;

            for (const auto& [index, state] : states) {
                if (state == Device::SlotState::NoAnswer && !receiver_talks) continue;
                add_device(key, ctx, index, state);
            }
        }
        rebuild_gkey_watches();
    }

    // Puts the device behind a freshly probed slot into the list. false if there is none, or none
    // that is of interest to us.
    bool add_device(const std::wstring& endpoint_key, EndpointCtx& ctx, uint8_t index,
                    Device::SlotState state) {
        if (state == Device::SlotState::Empty) return false;

        DeviceState st;
        st.index = index;
        st.wireless = (index != kIndexDirect);
        st.endpoint_key = endpoint_key;
        // Provisional: only an awake device reveals its unit ID.
        st.key = L"?" + std::to_wstring(index);

        // Paired but currently unreachable: list it as a known, disconnected device instead of
        // hiding it. As soon as it wakes up, tick() fills in the data and applies the desired
        // values.
        st.connected = state == Device::SlotState::Awake;

        // Partial goes into the list as well: the device answered the ping but not all of the
        // queries, for example because it is just waking up. tick() only repeats the readout for
        // devices in the list -- dropped here, it would be gone until the next full scan.
        if (st.connected && load_details(*ctx.slots[index], st) == Loaded::Nothing) return false;
        devices.push_back(std::move(st));
        return true;
    }

    // "Empty" is no final verdict: the receiver of the G309 (PID C547) reports a mouse that is
    // switched off exactly like a slot without pairing. Switching it on triggers no
    // WM_DEVICECHANGE, because the receiver was there all along -- so without asking again the
    // mouse would stay unknown and its saved values unset until the next full scan.
    //
    // Cheap enough for every tick: the receiver answers for an empty slot by itself, nothing goes
    // over the air. One that was silent during the scan is left out: there every slot would cost a
    // full timeout.
    bool recheck_empty_slots() {
        bool added = false;
        for (auto& [key, ctx] : endpoints) {
            if (!ctx.talks) continue;
            for (uint8_t index = 1; index <= kMaxPairedSlot; ++index) {
                const bool listed = std::any_of(
                    devices.begin(), devices.end(), [&, &ep = key](const DeviceState& d) {
                        return d.endpoint_key == ep && d.index == index;
                    });
                if (listed) continue;
                auto& slot_dev = ctx.slots[index];
                if (!slot_dev) slot_dev = std::make_unique<Device>(ctx.channel.get(), index);
                const auto state = slot_dev->probe(kPingTimeoutMs);
                // Unlike in the full scan, silence is no reason to list something: we ask again
                // anyway, and a single lost reply would leave a phantom device behind.
                if (state == Device::SlotState::NoAnswer) continue;
                if (!add_device(key, ctx, index, state)) continue;
                added = true;
                if (devices.back().connected) apply_desired(*slot_dev, devices.back());
            }
        }
        return added;
    }

    enum class Loaded {
        Nothing,    // the device has said that it has none of the capabilities we care about
        Partial,    // something went unanswered, repeat it
        Complete,
    };

    // Read everything from the awake device -- name, ranges, capabilities. Only call this on
    // connect: it costs about a dozen HID++ round trips, and none of it changes during
    // operation.
    Loaded load_details(Device& dev, DeviceState& st) {
        // First clear up what the device can do. has() is also false if the query went unanswered,
        // and a capability would then be missing unnoticed. Stop at the first silence: every
        // further query would run into the timeout as well and hold up the worker for seconds.
        st.details_complete = false;
        bool any = false;
        for (uint16_t id : {kFeatAdjustableDpi, kFeatExtAdjustableDpi, kFeatReportRate,
                            kFeatExtReportRate, kFeatGKeys}) {
            if (!dev.feature_known(id)) return Loaded::Partial;
            any = dev.has(id) || any;
        }
        if (!any) return Loaded::Nothing;

        read_device_info(dev, &st.info);
        st.key = st.info.unit_key();
        read_dpi(dev, &st.dpi);
        read_rate(dev, st.wireless, &st.rate);
        read_gkeys(dev, &st.gkeys);

        // The device type follows from what the device can do, not from its name.
        if (st.dpi.valid)        st.kind = DeviceKind::Mouse;
        else if (st.gkeys.valid) st.kind = DeviceKind::Keyboard;

        // Did everything work that the device should support according to its feature table?
        // Only then may the tick skip reading it again. dev.has() goes through the feature
        // cache and costs nothing after the first time.
        // Name plus at least one capability: if a query breaks off while the device is waking
        // up, usually both are missing, and the next tick catches up.
        // The unit ID is part of it: without it the device is called "00000000", and settings
        // as well as the desired state would run under the wrong key until the next connect.
        bool complete = !st.info.name.empty() && st.info.unit_id != 0 &&
                        (st.dpi.valid || st.rate.valid || st.gkeys.valid);
        if (dev.has(kFeatAdjustableDpi) || dev.has(kFeatExtAdjustableDpi))
            complete = complete && st.dpi.valid;
        if (dev.has(kFeatReportRate) || dev.has(kFeatExtReportRate))
            complete = complete && st.rate.valid;
        if (dev.has(kFeatGKeys))
            complete = complete && st.gkeys.valid;
        st.details_complete = complete;
        return complete ? Loaded::Complete : Loaded::Partial;
    }

    // The cheap part: only what can actually change. DPI and rate have to stay because the
    // DPI button on the mouse and G HUB change them from outside. Battery and onboard mode
    // change slowly -- they only get their turn every few ticks.
    void refresh_dynamic(Device& dev, DeviceState& st, bool slow_turn) {
        if (st.dpi.valid)  read_dpi_current(dev, &st.dpi);
        if (st.rate.valid) read_rate_current(dev, &st.rate);
        if (!slow_turn) return;

        if (st.info.has_battery && dev.has(kFeatUnifiedBattery)) {
            if (Reply r = dev.call(kFeatUnifiedBattery, 1)) {
                st.info.battery_percent = r.param(0);
                const uint8_t cs = r.param(2);
                st.info.charge = cs <= static_cast<uint8_t>(ChargeState::Error)
                                     ? static_cast<ChargeState>(cs) : ChargeState::Discharging;
            }
        }
        if (dev.has(kFeatOnboardProfiles)) {
            if (Reply r = dev.call(kFeatOnboardProfiles, 2)) {
                const uint8_t m = r.param(0);
                st.info.onboard = (m == 1 || m == 2) ? static_cast<OnboardMode>(m)
                                                     : OnboardMode::Unknown;
            }
        }
    }

    // Cheap signature over everything the UI shows. If it does not change, nobody needs a new
    // snapshot.
    uint64_t view_signature() {
        uint64_t h = 1469598103934665603ull;
        auto mix = [&h](uint64_t v) { h = (h ^ v) * 1099511628211ull; };
        for (const auto& d : devices) {
            mix(d.connected ? 1 : 0);
            mix(d.dpi.current);
            mix(d.rate.current_hz);
            mix(d.info.battery_percent);
            mix(static_cast<uint64_t>(d.info.onboard));
            mix(static_cast<uint64_t>(d.info.charge));
            mix(std::hash<std::wstring>{}(d.key));
            // The capabilities themselves, too: when a rate list gets filled in later, the UI
            // has to notice.
            mix(d.rate.rates_hz.size());
            mix(d.dpi.segments.size());
            mix(d.gkeys.count);
        }
        mix(std::hash<std::wstring>{}(last_status));
        mix(ghub_running_cached() ? 1 : 0);   // otherwise its start and exit would go unnoticed
        return h;
    }

    // Rebuild the dispatcher thread's watch list. It only contains connected devices with
    // G-keys.
    void rebuild_gkey_watches() {
        std::map<std::wstring, std::vector<GKeyWatch>> fresh;
        for (const auto& st : devices) {
            if (!st.connected || !st.gkeys.valid) continue;
            GKeyWatch w;
            w.dev_index = st.index;
            w.feature_index = st.gkeys.feature_index;
            w.unit_id = st.info.unit_id;
            fresh[st.endpoint_key].push_back(w);
        }
        std::lock_guard<std::mutex> lock(gkey_mtx);
        gkey_watches.swap(fresh);
    }

    // Overall verdict on the current set of devices, for the status line.
    std::wstring current_status(bool* is_error) const {
        if (devices.empty()) { *is_error = true; return scan_failure_reason(); }
        const bool any_awake = std::any_of(devices.begin(), devices.end(),
                                           [](const DeviceState& m) { return m.connected; });
        *is_error = !any_awake;
        return any_awake ? tr(L"Ready.")
                         : tr(L"Device found but asleep — move it or press a key.");
    }

    // Cheap pass: ping known devices, refresh the values that can change and look for devices in
    // slots that were empty so far. Returns true if the connection state has changed.
    unsigned tick_count = 0;
    uint64_t last_signature = 0;

    bool tick() {
        bool changed = false;
        // Battery and onboard mode only about once a minute -- a percentage that twitches every
        // four seconds is window dressing anyway.
        const bool slow_turn = (tick_count++ % 15) == 0;
        std::vector<std::pair<std::wstring, uint8_t>> useless;   // (endpoint, index)
        for (auto& st : devices) {
            auto ep_it = endpoints.find(st.endpoint_key);
            if (ep_it == endpoints.end()) { st.connected = false; continue; }

            auto& slot_dev = ep_it->second.slots[st.index];
            if (!slot_dev) slot_dev = std::make_unique<Device>(ep_it->second.channel.get(), st.index);

            const bool was = st.connected;
            st.connected = slot_dev->probe(kPingTimeoutMs) == Device::SlotState::Awake;
            if (was != st.connected) changed = true;
            if (!st.connected) continue;

            if (!was) {
                // Freshly connected: read everything once, then apply the desired values.
                // This is the substitute for writing to the onboard profile.
                if (load_details(*slot_dev, st) == Loaded::Nothing) {
                    useless.emplace_back(st.endpoint_key, st.index);
                    continue;
                }
                apply_desired(*slot_dev, st);
            } else if (!st.details_complete) {
                // Something slipped through on connect -- catch up until it sticks. Then apply
                // the desired state again: the capability was missing on connect, so
                // apply_desired() skipped it, and the saved DPI or rate would otherwise not
                // arrive before the next wake-up.
                const Loaded loaded = load_details(*slot_dev, st);
                if (loaded == Loaded::Nothing) {
                    useless.emplace_back(st.endpoint_key, st.index);
                } else if (loaded == Loaded::Complete) {
                    apply_desired(*slot_dev, st);
                    changed = true;
                }
            } else {
                refresh_dynamic(*slot_dev, st, slow_turn);
                // On every tick, not just on a detected wake-up: a short sleep between two ticks
                // goes unnoticed but does erase the mapping.
                ensure_host_buttons(*slot_dev, st);
            }
        }
        // Listed on suspicion, asleep or silent during the scan -- now they have answered, and there
        // is nothing to set on them.
        for (const auto& [endpoint, index] : useless) {
            std::erase_if(devices, [&](const DeviceState& d) {
                return d.endpoint_key == endpoint && d.index == index;
            });
            changed = true;
        }
        if (recheck_empty_slots()) changed = true;
        if (changed) rebuild_gkey_watches();
        return changed;
    }

    // In a host mode held by ghub-lite itself, put the thumb buttons on HID 4/5. Otherwise e.g.
    // Forward on the G502 X PLUS is dead while ghub-lite is running -- it sits at position 6,
    // and the firmware resets the mapping to the identity after every wake-up. We only write on
    // a mismatch; the normal case costs two read calls.
    // We do not touch G HUB's host mode: there G HUB manages the buttons itself.
    void ensure_host_buttons(Device& dev, const DeviceState& st) {
        auto it = desired.find(st.key);
        if (it == desired.end() || !it->second.host_mode) return;
        if (st.info.onboard != OnboardMode::Host) return;
        const ButtonLayout* layout = find_button_layout(st.info);
        if (!layout || !dev.has(kFeatMouseButtonSpy)) return;

        std::vector<uint8_t> current;
        if (!read_button_mapping(dev, &current)) return;
        const auto want = host_button_mapping(current, *layout);
        if (want != current) write_button_mapping(dev, want, nullptr);
    }

    void apply_desired(Device& dev, DeviceState& st) {
        auto it = desired.find(st.key);
        if (it == desired.end()) return;

        // The mode first: in onboard mode the device rejects setReportRate, so the order is not
        // arbitrary.
        if (it->second.host_mode && st.info.onboard != OnboardMode::Host) {
            if (set_onboard_mode(dev, OnboardMode::Host, nullptr))
                st.info.onboard = OnboardMode::Host;
        }
        ensure_host_buttons(dev, st);

        // After writing, only read back the current value, not the full capabilities: a timeout
        // during the full read would set valid to false, and since details_complete stays true,
        // the capability would not come back until the next connect. The device has
        // acknowledged the write -- if reading back fails, the written value holds.
        if (it->second.dpi && st.dpi.valid && st.dpi.current != it->second.dpi) {
            if (write_dpi(dev, st.dpi, it->second.dpi, nullptr) && !read_dpi_current(dev, &st.dpi))
                st.dpi.current = st.dpi.snap(it->second.dpi);
        }
        if (it->second.rate_hz && st.rate.valid && st.rate.current_hz != it->second.rate_hz) {
            if (write_rate(dev, st.rate, it->second.rate_hz, nullptr) && !read_rate_current(dev, &st.rate))
                st.rate.current_hz = it->second.rate_hz;
        }
        // The software mode does not survive power-cycling the keyboard -- set it again after
        // every return, otherwise the G-keys silently fall back to their onboard assignment.
        if (it->second.gkeys_active && st.gkeys.valid)
            set_gkey_software_mode(dev, true, nullptr);
    }

    // Runs write(&err, &refused). If the device refuses while in onboard mode, switch to host mode once and
    // try again -- a pure mode change, not a write to the profile memory. What onboard mode
    // refuses differs per model: the G502 X PLUS and G815 only the report rate (0x02), the G309
    // the DPI as well (0x05). Hence try first instead of switching up front. A timeout is no
    // refusal: a mouse that is just waking up must not end up in host mode because of it.
    template <typename Write>
    bool write_or_switch_to_host(Device& dev, DeviceState& st, std::wstring* err, bool* switched,
                                 Write write) {
        *switched = false;
        bool refused = false;
        if (write(err, &refused)) return true;
        if (!refused || st.info.onboard != OnboardMode::Onboard) return false;

        std::wstring mode_err;
        if (!set_onboard_mode(dev, OnboardMode::Host, &mode_err)) {
            *err += tr(L" — switching to host mode failed: ") + mode_err;
            return false;
        }
        st.info.onboard = OnboardMode::Host;
        err->clear();
        if (!write(err, &refused)) {
            // Switched for nothing -- so switch back as well.
            set_onboard_mode(dev, OnboardMode::Onboard, nullptr);
            st.info.onboard = OnboardMode::Onboard;
            return false;
        }
        *switched = true;
        desired[st.key].host_mode = true;
        ensure_host_buttons(dev, st);   // otherwise Forward could be dead from now on
        return true;
    }

    Device* device_for(const DeviceState& st) {
        auto ep_it = endpoints.find(st.endpoint_key);
        if (ep_it == endpoints.end()) return nullptr;
        auto& slot_dev = ep_it->second.slots[st.index];
        if (!slot_dev) slot_dev = std::make_unique<Device>(ep_it->second.channel.get(), st.index);
        return slot_dev.get();
    }

    DeviceState* device_by_key(const std::wstring& key) {
        for (auto& m : devices) if (m.key == key) return &m;
        return nullptr;
    }

    void handle(const Command& c) {
        switch (c.kind) {
            case Command::Kind::FullScan: {
                publish(tr(L"Searching for devices …"), false, true);
                full_scan();
                for (auto& st : devices) {
                    if (!st.connected) continue;
                    if (Device* d = device_for(st)) apply_desired(*d, st);
                }

                bool err = false;
                const std::wstring msg = current_status(&err);
                publish(msg, err, false);
                break;
            }

            case Command::Kind::Refresh: {
                // Only set a new message if reachability has changed -- otherwise a tick would
                // wipe the last feedback ("... set").
                const bool changed = tick();
                bool err = false;
                publish(changed ? current_status(&err) : std::wstring(), err, false);
                break;
            }

            case Command::Kind::SetDesired: {
                desired[c.key] = c.desired;
                // Do not just remember it, establish it right away: otherwise the desired
                // state would only take effect after the next reconnect, and restarting the
                // program would have silently ignored the saved values.
                DeviceState* st = device_by_key(c.key);
                if (!st || !st->connected) break;
                if (Device* dev = device_for(*st)) {
                    apply_desired(*dev, *st);
                    rebuild_gkey_watches();
                    publish(L"", false, false);
                }
                break;
            }

            case Command::Kind::SetDpi: {
                DeviceState* st = device_by_key(c.key);
                Device* dev = st ? device_for(*st) : nullptr;
                if (!st || !dev) { publish(tr(L"Device not reachable."), true, false); break; }

                std::wstring err;
                bool switched = false;
                if (!write_or_switch_to_host(*dev, *st, &err, &switched, [&](std::wstring* e, bool* refused) {
                        return write_dpi(*dev, st->dpi, c.value, e, refused);
                    })) {
                    publish(tr(L"Setting the DPI failed: ") + err, true, false);
                    break;
                }
                // Only read back the value, see apply_desired().
                if (!read_dpi_current(*dev, &st->dpi)) st->dpi.current = st->dpi.snap(c.value);
                desired[c.key].dpi = st->dpi.current;
                wchar_t msg[200];
                if (switched)
                    swprintf(msg, 200, tr(L"Resolution set to %u DPI — switched to host mode for "
                                          L"this, reverted on exit."),
                             st->dpi.current);
                else
                    swprintf(msg, 200, tr(L"Resolution set to %u DPI."), st->dpi.current);
                publish(msg, false, false);
                break;
            }

            case Command::Kind::SetRate: {
                DeviceState* st = device_by_key(c.key);
                Device* dev = st ? device_for(*st) : nullptr;
                if (!st || !dev) { publish(tr(L"Device not reachable."), true, false); break; }

                std::wstring err;
                bool switched = false;
                if (!write_or_switch_to_host(*dev, *st, &err, &switched, [&](std::wstring* e, bool* refused) {
                        return write_rate(*dev, st->rate, c.value, e, refused);
                    })) {
                    publish(tr(L"Setting the report rate failed: ") + err, true, false);
                    break;
                }
                // Only read back the value, see apply_desired(). write_rate() has checked
                // supports(), so the fallback is a rate the device offers.
                if (!read_rate_current(*dev, &st->rate)) st->rate.current_hz = c.value;
                desired[c.key].rate_hz = st->rate.current_hz;

                wchar_t msg[200];
                if (switched)
                    swprintf(msg, 200, tr(L"Report rate set to %u Hz — switched to host mode for "
                                          L"this, reverted on exit."),
                             st->rate.current_hz);
                else
                    swprintf(msg, 200, tr(L"Report rate set to %u Hz."), st->rate.current_hz);
                publish(msg, false, false);
                break;
            }

            case Command::Kind::SetGKeys: {
                DeviceState* st = device_by_key(c.key);
                Device* dev = st ? device_for(*st) : nullptr;
                if (!st || !dev || !st->gkeys.valid) {
                    publish(tr(L"Keyboard not reachable."), true, false);
                    break;
                }

                const bool on = c.value != 0;
                std::wstring err;
                if (!set_gkey_software_mode(*dev, on, &err)) {
                    publish(tr(L"Switching the G-keys failed: ") + err, true, false);
                    break;
                }
                desired[c.key].gkeys_active = on;
                rebuild_gkey_watches();
                publish(on ? tr(L"G-keys are handled by ghub-lite.")
                           : tr(L"G-keys are back on their onboard assignment."), false, false);
                break;
            }

            case Command::Kind::Quit:
                for (auto& st : devices) {
                    // Only revert host mode where we set it ourselves: without ghub-lite the
                    // device should use its own profile again.
                    auto it = desired.find(st.key);
                    const bool host = it != desired.end() && it->second.host_mode;
                    if (!st.gkeys.valid && !host) continue;

                    Device* d = device_for(st);
                    if (!d) continue;

                    // Ping afresh instead of trusting st.connected: that is up to one tick old, in
                    // either direction. A sleeping mouse accepts no command and stays in host mode
                    // -- acceptable, because the marker is in the INI and the next start
                    // establishes the same state again.
                    if (d->probe(kPingTimeoutMs) != Device::SlotState::Awake) continue;

                    // Software mode off, otherwise the G-keys would be left dead.
                    if (st.gkeys.valid) set_gkey_software_mode(*d, false, nullptr);
                    if (host) set_onboard_mode(*d, OnboardMode::Onboard, nullptr);
                }
                break;
        }
    }

    void run() {
        push(Command{Command::Kind::FullScan});

        while (running) {
            std::deque<Command> batch;
            {
                std::unique_lock<std::mutex> lock(mtx);
                if (queue.empty())
                    cv.wait_for(lock, std::chrono::milliseconds(kTickMs));
                if (!running) break;
                batch.swap(queue);
            }

            if (batch.empty()) {
                // A channel has died (device unplugged) without WM_DEVICECHANGE having triggered a
                // scan that replaces it -- for instance because unplugging and plugging fell into
                // the same collection window. Then reconcile on our own; the scan drops the dead
                // channel, so it remains a single scan.
                if (any_channel_dead()) {
                    handle(Command{Command::Kind::FullScan});
                    continue;
                }

                // Idle tick: maintain the connection state. We only publish if something the UI
                // shows has really changed -- otherwise every tick costs a copy of the device
                // list, a message and a complete rebuild of the window, for nothing.
                const bool changed = tick();
                bool err = false;
                const std::wstring status = changed ? current_status(&err) : std::wstring();

                const uint64_t sig = view_signature();
                if (changed || sig != last_signature) {
                    last_signature = sig;
                    publish(status, err, false);
                }
                continue;
            }

            for (const auto& c : batch) {
                // Quit has to go through handle(): that is where the G-keys' software mode is
                // switched off while the channels are still open.
                handle(c);
                if (c.kind == Command::Kind::Quit) { running = false; break; }
                // Quit is waiting at the front of the queue: drop the rest of this batch so that
                // it costs no more time during logoff.
                if (quit_requested) break;
            }
        }
    }
};

Manager::Manager() : impl_(std::make_unique<Impl>()) {}

Manager::~Manager() { stop(); }

void Manager::start(void* notify_hwnd, unsigned notify_msg, unsigned gkey_msg) {
    if (impl_->running) return;
    impl_->notify_hwnd = static_cast<HWND>(notify_hwnd);
    impl_->notify_msg  = notify_msg;
    impl_->gkey_msg    = gkey_msg;
    impl_->running = true;
    impl_->worker = std::thread([this] { impl_->run(); });
}

void Manager::stop() {
    if (!impl_->running) return;
    // Let the worker itself reset running: it is still supposed to process Quit and cleanly
    // switch off the G-keys' software mode while doing so. Queue it at the front: during logoff
    // Windows only grants a few seconds.
    impl_->quit_requested = true;
    impl_->push_front(Command{Command::Kind::Quit});
    if (impl_->worker.joinable()) impl_->worker.join();
    impl_->running = false;
    impl_->endpoints.clear();
}

void Manager::refresh(bool full) {
    impl_->push(Command{full ? Command::Kind::FullScan : Command::Kind::Refresh});
}

void Manager::set_dpi(const std::wstring& key, uint16_t dpi) {
    Command c{Command::Kind::SetDpi};
    c.key = key;
    c.value = dpi;
    impl_->push(std::move(c));
}

void Manager::set_rate(const std::wstring& key, uint16_t hz) {
    Command c{Command::Kind::SetRate};
    c.key = key;
    c.value = hz;
    impl_->push(std::move(c));
}

void Manager::set_gkey_active(const std::wstring& key, bool on) {
    Command c{Command::Kind::SetGKeys};
    c.key = key;
    c.value = on ? 1 : 0;
    impl_->push(std::move(c));
}

void Manager::set_desired(const std::wstring& key, Desired d) {
    Command c{Command::Kind::SetDesired};
    c.key = key;
    c.desired = d;
    impl_->push(std::move(c));
}

std::shared_ptr<const Snapshot> Manager::snapshot() const {
    std::lock_guard<std::mutex> lock(impl_->snap_mtx);
    return impl_->snap;
}

} // namespace hidpp
