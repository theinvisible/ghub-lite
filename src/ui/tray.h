// Icon in the notification area. Only holds the icon itself -- the context menu is built by the
// main window, because that is where the device list and the preset values live.
#pragma once

#include <windows.h>
#include <shellapi.h>

#include <string>

namespace ui {

class Tray {
public:
    ~Tray();

    bool add(HWND owner, UINT callback_msg, HICON icon, const std::wstring& tip);

    // Re-add the icon with the data from add(): after a restart of Explorer (TaskbarCreated) or
    // if add() came too early at logon.
    bool restore();
    void set_tip(const std::wstring& tip);
    void remove();
    bool visible() const { return added_; }

    // Balloon notification, e.g. when minimising to the tray.
    void notify(const std::wstring& title, const std::wstring& text);

private:
    NOTIFYICONDATAW nid_{};
    bool added_ = false;
};

} // namespace ui
