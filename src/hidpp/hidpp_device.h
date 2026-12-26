// HID++ 2.0 transport over a pair of collections.
//
// Frame format:
//   short (ID 0x10,  7 bytes): 10 | devIdx | featIdx | funcId<<4|swId | p0 p1 p2
//   long  (ID 0x11, 20 bytes): 11 | devIdx | featIdx | funcId<<4|swId | p0 ... p15
//
// We only ever send long -- HID++ 2.0 devices answer every function through the long channel
// as well. We listen on both collections because some devices deliver short replies on the
// short collection.
#pragma once

#include "hidpp/hid_enum.h"

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace hidpp {

inline constexpr uint8_t kReportShort    = 0x10;
inline constexpr uint8_t kReportLong     = 0x11;
inline constexpr uint8_t kReportVeryLong = 0x12;

// swId 0 is reserved for unsolicited reports; software picks freely from 1..15. Each request
// gets a different ID in turn: with a fixed swId a late reply would be delivered to the next
// request of the same kind (getFeature for another feature, say), and its wrong index would
// end up in the feature cache. 1 stays free because other software likes to use it.
inline constexpr uint8_t kSwIdFirst = 0x02;
inline constexpr uint8_t kSwIdLast  = 0x0F;

// 0xFF addresses the receiver itself or a directly attached device.
// 1..6 are the devices paired with the receiver.
inline constexpr uint8_t kIndexDirect   = 0xFF;
inline constexpr uint8_t kMaxPairedSlot = 6;

// Feature 0x0000 (IRoot) is always at index 0 by definition.
inline constexpr uint8_t kRootIndex = 0x00;

enum class Status : uint8_t {
    Ok,
    Timeout,        // device did not answer (common: wireless device asleep)
    IoError,
    DeviceError,    // device sent an error reply, see error_code
    NotOpen,
};

struct Reply {
    Status  status      = Status::NotOpen;
    uint8_t error_code  = 0;      // only for DeviceError
    bool    legacy_error = false; // error reply in HID++ 1.0 format (0x8F)
    std::array<uint8_t, 20> raw{};
    size_t  raw_len = 0;

    const uint8_t* params() const { return raw.data() + 4; }
    size_t param_len() const { return raw_len > 4 ? raw_len - 4 : 0; }
    uint8_t param(size_t i) const { return i < param_len() ? raw[4 + i] : 0; }
    uint16_t param_u16(size_t i) const {
        return static_cast<uint16_t>((param(i) << 8) | param(i + 1));
    }
    explicit operator bool() const { return status == Status::Ok; }
};

const wchar_t* status_text(Status s);
const wchar_t* error_text(uint8_t code, bool legacy);
std::wstring describe(const Reply& r);
std::wstring hex_dump(const uint8_t* data, size_t len);

// An open HID++ channel.
//
// A dedicated dispatcher thread permanently reads from all open collections and sorts every
// incoming report: if it matches a waiting request, the waiter gets it, otherwise it goes to
// the notification handler. Without this continuous operation unsolicited reports -- G-key
// presses, battery level -- would be lost, because nobody reads between two requests.
//
// The distinction is reliable: replies carry the swId of their request (2..15), unsolicited
// reports carry swId 0.
class Channel {
public:
    // Called on the dispatcher thread, not on the caller's.
    using NotificationHandler = std::function<void(const uint8_t* data, size_t len)>;

    Channel() = default;
    ~Channel();
    Channel(const Channel&) = delete;
    Channel& operator=(const Channel&) = delete;

    bool open(const HidppEndpoint& ep, std::wstring* error_out = nullptr);
    void close();
    bool is_open() const { return long_h_ != nullptr; }

    // false once the dispatcher thread has given up -- typically because the device was
    // unplugged. The handles are dead then, even if is_open() still says true; such a channel has
    // to be reopened.
    bool healthy() const { return is_open() && alive_; }

    const HidppEndpoint& endpoint() const { return ep_; }

    void set_notification_handler(NotificationHandler fn);

    // Send a request and wait for the matching reply.
    Reply call(uint8_t dev_index, uint8_t feat_index, uint8_t func_id,
               const uint8_t* params, size_t nparams, unsigned timeout_ms = 600);

    Reply call(uint8_t dev_index, uint8_t feat_index, uint8_t func_id,
               std::initializer_list<uint8_t> params, unsigned timeout_ms = 600) {
        return call(dev_index, feat_index, func_id, params.begin(), params.size(), timeout_ms);
    }

private:
    struct Waiter;
    void dispatch_loop();
    bool deliver(const uint8_t* data, size_t len);   // true if delivered to a waiter

    HidppEndpoint ep_{};
    void* long_h_      = nullptr;   // HANDLE
    void* short_h_     = nullptr;   // HANDLE, optional
    void* very_long_h_ = nullptr;   // HANDLE, optional
    void* stop_event_  = nullptr;   // HANDLE

    std::thread dispatcher_;
    std::atomic<bool> alive_{false};
    std::mutex mtx_;
    std::condition_variable cv_;
    std::vector<Waiter*> waiters_;
    uint8_t next_swid_ = kSwIdFirst;   // guarded by mtx_
    NotificationHandler on_notification_;
};

} // namespace hidpp
