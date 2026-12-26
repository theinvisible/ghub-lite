#include "hidpp/hidpp_device.h"

#include "i18n/i18n.h"

#include <windows.h>

extern "C" {
#include <hidsdi.h>
}

#include <algorithm>
#include <chrono>
#include <cwchar>
#include <utility>
#include <vector>

namespace hidpp {

using i18n::tr;

namespace {

std::wstring last_error_text() {
    const DWORD code = GetLastError();
    wchar_t* buf = nullptr;
    const DWORD n = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, code, 0, reinterpret_cast<wchar_t*>(&buf), 0, nullptr);
    std::wstring msg = (n && buf) ? std::wstring(buf, n)
                                  : std::wstring(tr(L"unknown error"));
    if (buf) LocalFree(buf);
    while (!msg.empty() && (msg.back() == L'\r' || msg.back() == L'\n')) msg.pop_back();
    wchar_t prefix[32];
    swprintf(prefix, 32, L"[%lu] ", code);
    return prefix + msg;
}

// A read channel with overlapped ReadFile. The HID class driver buffers incoming reports per
// handle, so nothing gets lost as long as the handle is open -- the buffer is drained in the
// wait loop below.
class Reader {
public:
    bool init(HANDLE h, uint16_t report_len) {
        h_ = h;
        buf_.resize(report_len ? report_len : 20);
        ev_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        return ev_ != nullptr;
    }

    ~Reader() {
        cancel();
        if (ev_) CloseHandle(ev_);
    }

    Reader() = default;
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;

    HANDLE event() const { return ev_; }
    bool valid() const { return h_ != nullptr && h_ != INVALID_HANDLE_VALUE && ev_ != nullptr; }

    // Makes sure that a read is in progress. false = handle unusable.
    bool arm() {
        if (!valid()) return false;
        if (pending_) return true;
        ResetEvent(ev_);
        ZeroMemory(&ov_, sizeof(ov_));
        ov_.hEvent = ev_;
        DWORD read = 0;
        if (ReadFile(h_, buf_.data(), static_cast<DWORD>(buf_.size()), &read, &ov_)) {
            pending_ = true;   // completed synchronously, the event is set nonetheless
            return true;
        }
        if (GetLastError() == ERROR_IO_PENDING) {
            pending_ = true;
            return true;
        }
        return false;
    }

    // Picks up the result of a completed read.
    bool take(const uint8_t** data, size_t* len) {
        if (!pending_) return false;
        DWORD read = 0;
        const BOOL ok = GetOverlappedResult(h_, &ov_, &read, FALSE);
        if (!ok) {
            if (GetLastError() == ERROR_IO_INCOMPLETE) return false;
            pending_ = false;
            return false;
        }
        pending_ = false;
        *data = buf_.data();
        *len = read;
        return read > 0;
    }

    void cancel() {
        if (!pending_ || !valid()) { pending_ = false; return; }
        CancelIoEx(h_, &ov_);
        DWORD read = 0;
        GetOverlappedResult(h_, &ov_, &read, TRUE);   // wait for it, otherwise ov_ dangles
        pending_ = false;
    }

private:
    HANDLE h_ = nullptr;
    HANDLE ev_ = nullptr;
    OVERLAPPED ov_{};
    std::vector<uint8_t> buf_;
    bool pending_ = false;
};

HANDLE open_collection(const std::wstring& path, std::wstring* error_out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        if (error_out) *error_out = last_error_text();
        return nullptr;
    }
    // Generous input buffer: unsolicited reports should not push a reply out of the ring
    // while we are still waiting for it.
    HidD_SetNumInputBuffers(h, 64);
    return h;
}

} // namespace

const wchar_t* status_text(Status s) {
    switch (s) {
        case Status::Ok:          return L"OK";
        case Status::Timeout:     return tr(L"no reply (timeout)");
        case Status::IoError:     return tr(L"I/O error");
        case Status::DeviceError: return tr(L"device error");
        case Status::NotOpen:     return tr(L"channel not open");
    }
    return L"?";
}

const wchar_t* error_text(uint8_t code, bool legacy) {
    if (legacy) {
        switch (code) {
            case 0x01: return tr(L"unknown subfunction");
            case 0x02: return tr(L"invalid address");
            case 0x03: return tr(L"invalid value");
            case 0x04: return tr(L"connection failed");
            case 0x05: return tr(L"too many devices");
            case 0x06: return tr(L"already exists");
            case 0x07: return tr(L"busy");
            case 0x08: return tr(L"unknown device");
            case 0x09: return tr(L"resource error");
            case 0x0A: return tr(L"request not allowed");
            case 0x0B: return tr(L"invalid parameter");
            case 0x0C: return tr(L"wrong PIN");
            default:   return tr(L"unknown 1.0 error");
        }
    }
    switch (code) {
        case 0x00: return tr(L"no error");
        case 0x01: return tr(L"unknown");
        case 0x02: return tr(L"invalid argument");
        case 0x03: return tr(L"value out of range");
        case 0x04: return tr(L"hardware error");
        case 0x05: return tr(L"Logitech internal");
        case 0x06: return tr(L"invalid feature index");
        case 0x07: return tr(L"invalid function ID");
        case 0x08: return tr(L"busy");
        case 0x09: return tr(L"not allowed");
        case 0x0A: return tr(L"unsupported");
        default:   return tr(L"unknown 2.0 error");
    }
}

std::wstring describe(const Reply& r) {
    if (r.status == Status::DeviceError) {
        wchar_t buf[160];
        swprintf(buf, 160, L"%s 0x%02X (%s)",
                 r.legacy_error ? tr(L"HID++ 1.0 error")
                                : tr(L"HID++ 2.0 error"),
                 r.error_code, error_text(r.error_code, r.legacy_error));
        return buf;
    }
    return status_text(r.status);
}

std::wstring hex_dump(const uint8_t* data, size_t len) {
    std::wstring out;
    out.reserve(len * 3);
    wchar_t buf[4];
    for (size_t i = 0; i < len; ++i) {
        swprintf(buf, 4, L"%02X ", data[i]);
        out += buf;
    }
    if (!out.empty()) out.pop_back();
    return out;
}

// A waiting request. The dispatcher thread fills in the reply and wakes the caller, which is
// blocked in call() on the condition variable.
struct Channel::Waiter {
    uint8_t dev_index = 0;
    uint8_t feat_index = 0;
    uint8_t address = 0;
    Reply reply;
    bool done = false;
};

Channel::~Channel() { close(); }

bool Channel::open(const HidppEndpoint& ep, std::wstring* error_out) {
    close();
    ep_ = ep;

    long_h_ = open_collection(ep.long_col.path, error_out);
    if (!long_h_) return false;

    // Short and very long are optional -- the G502 on the receiver has short+long, the G815
    // long+very long. We listen on everything that can be opened so that no report is lost on an
    // unwatched collection.
    if (ep.has_short())     short_h_     = open_collection(ep.short_col.path, nullptr);
    if (ep.has_very_long()) very_long_h_ = open_collection(ep.very_long_col.path, nullptr);

    stop_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    alive_ = true;
    dispatcher_ = std::thread([this] { dispatch_loop(); });
    return true;
}

void Channel::close() {
    if (stop_event_) SetEvent(static_cast<HANDLE>(stop_event_));
    if (dispatcher_.joinable()) dispatcher_.join();
    alive_ = false;
    if (stop_event_) { CloseHandle(static_cast<HANDLE>(stop_event_)); stop_event_ = nullptr; }

    // Only close after the thread has ended, otherwise the dispatcher reads from dead handles.
    if (long_h_)      { CloseHandle(static_cast<HANDLE>(long_h_));      long_h_ = nullptr; }
    if (short_h_)     { CloseHandle(static_cast<HANDLE>(short_h_));     short_h_ = nullptr; }
    if (very_long_h_) { CloseHandle(static_cast<HANDLE>(very_long_h_)); very_long_h_ = nullptr; }

    // Whoever is still waiting gets an abort instead of a hanging timeout.
    {
        std::lock_guard<std::mutex> lock(mtx_);
        for (Waiter* w : waiters_) {
            w->reply.status = Status::NotOpen;
            w->done = true;
        }
        waiters_.clear();
    }
    cv_.notify_all();
}

void Channel::set_notification_handler(NotificationHandler fn) {
    std::lock_guard<std::mutex> lock(mtx_);
    on_notification_ = std::move(fn);
}

// Matches an incoming report to a waiter. Returns false = unsolicited.
bool Channel::deliver(const uint8_t* data, size_t len) {
    if (len < 4) return false;

    std::unique_lock<std::mutex> lock(mtx_);
    for (Waiter* w : waiters_) {
        if (w->done || data[1] != w->dev_index) continue;

        const bool match = data[2] == w->feat_index && data[3] == w->address;
        const bool err20 = data[2] == 0xFF;
        const bool err10 = data[2] == 0x8F;
        const bool match_err = (err20 || err10) && len >= 6 &&
                               data[3] == w->feat_index && data[4] == w->address;
        if (!match && !match_err) continue;

        if (match_err) {
            w->reply.status = Status::DeviceError;
            w->reply.error_code = data[5];
            w->reply.legacy_error = err10;
        } else {
            w->reply.status = Status::Ok;
        }
        w->reply.raw_len = len < w->reply.raw.size() ? len : w->reply.raw.size();
        for (size_t i = 0; i < w->reply.raw_len; ++i) w->reply.raw[i] = data[i];
        w->done = true;
        lock.unlock();
        cv_.notify_all();
        return true;
    }

    NotificationHandler handler = on_notification_;
    lock.unlock();
    if (handler) handler(data, len);
    return false;
}

void Channel::dispatch_loop() {
    Reader readers[3];
    HANDLE handles[3] = {static_cast<HANDLE>(long_h_), static_cast<HANDLE>(short_h_),
                         static_cast<HANDLE>(very_long_h_)};
    const uint16_t lens[3] = {ep_.long_col.input_len, ep_.short_col.input_len,
                              ep_.very_long_col.input_len};

    int active = 0;
    Reader* live[3] = {};
    for (int i = 0; i < 3; ++i) {
        if (!handles[i]) continue;
        if (!readers[i].init(handles[i], lens[i])) continue;
        if (!readers[i].arm()) continue;
        live[active++] = &readers[i];
    }

    // Without the long collection the channel is useless -- so report it dead right away instead
    // of letting requests run into the timeout.
    if (active == 0 || live[0] != &readers[0]) {
        alive_ = false;
        return;
    }

    for (;;) {
        HANDLE waits[4];
        DWORD n = 0;
        waits[n++] = static_cast<HANDLE>(stop_event_);
        for (int i = 0; i < active; ++i) waits[n++] = live[i]->event();

        const DWORD w = WaitForMultipleObjects(n, waits, FALSE, INFINITE);
        if (w == WAIT_OBJECT_0) break;                       // close() has stopped us
        if (w < WAIT_OBJECT_0 || w >= WAIT_OBJECT_0 + n) break;

        const DWORD slot = w - WAIT_OBJECT_0 - 1;
        Reader* r = live[slot];
        const uint8_t* data = nullptr;
        size_t len = 0;
        if (r->take(&data, &len)) deliver(data, len);
        if (r->arm()) continue;

        // Handle unusable. If only a secondary collection fails, keep listening on the others
        // -- otherwise a single broken side channel would declare the whole channel dead and
        // have it reopened on every scan.
        if (r == &readers[0]) break;
        for (int i = static_cast<int>(slot); i + 1 < active; ++i) live[i] = live[i + 1];
        --active;
    }

    // Not only when stopping: if the long reader breaks off (device unplugged), healthy() reports
    // it so that the manager reopens the channel.
    alive_ = false;
}

Reply Channel::call(uint8_t dev_index, uint8_t feat_index, uint8_t func_id,
                    const uint8_t* params, size_t nparams, unsigned timeout_ms) {
    Reply reply;
    if (!is_open()) return reply;
    if (!alive_) { reply.status = Status::IoError; return reply; }   // nobody is reading any more

    // Register first, then send: the dispatcher thread is already reading, the reply may arrive
    // before WriteFile returns. The swId is assigned in the same step. A mix-up only becomes
    // possible again if a reply arrives more than 13 requests late.
    Waiter waiter;
    waiter.dev_index = dev_index;
    waiter.feat_index = feat_index;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        const uint8_t sw = next_swid_;
        next_swid_ = (sw >= kSwIdLast) ? kSwIdFirst : static_cast<uint8_t>(sw + 1);
        waiter.address = static_cast<uint8_t>((func_id << 4) | sw);
        waiters_.push_back(&waiter);
    }

    const size_t out_len = ep_.long_col.output_len ? ep_.long_col.output_len : 20;
    std::vector<uint8_t> out(out_len, 0);
    out[0] = kReportLong;
    out[1] = dev_index;
    out[2] = feat_index;
    out[3] = waiter.address;
    for (size_t i = 0; i < nparams && 4 + i < out.size(); ++i) out[4 + i] = params[i];

    // Always deregister on leaving -- otherwise the dispatcher points to a waiter that no longer
    // exists.
    struct Unregister {
        Channel* ch;
        Waiter* w;
        ~Unregister() {
            std::lock_guard<std::mutex> lock(ch->mtx_);
            ch->waiters_.erase(std::remove(ch->waiters_.begin(), ch->waiters_.end(), w),
                               ch->waiters_.end());
        }
    } unreg{this, &waiter};

    OVERLAPPED wov{};
    wov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    DWORD written = 0;
    BOOL wok = WriteFile(static_cast<HANDLE>(long_h_), out.data(),
                         static_cast<DWORD>(out.size()), &written, &wov);
    if (!wok && GetLastError() == ERROR_IO_PENDING) {
        wok = GetOverlappedResult(static_cast<HANDLE>(long_h_), &wov, &written, TRUE);
    }
    if (!wok) {
        // Some devices do not accept the interrupt OUT; SET_REPORT through the control endpoint
        // is the usual way out.
        wok = HidD_SetOutputReport(static_cast<HANDLE>(long_h_), out.data(),
                                   static_cast<ULONG>(out.size()));
    }
    if (wov.hEvent) CloseHandle(wov.hEvent);
    if (!wok) { reply.status = Status::IoError; return reply; }

    // Wait until the dispatcher has filled in the reply.
    std::unique_lock<std::mutex> lock(mtx_);
    const bool got = cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                                  [&waiter] { return waiter.done; });
    reply = waiter.reply;
    if (!got && reply.status == Status::NotOpen) reply.status = Status::Timeout;
    return reply;
}

} // namespace hidpp
