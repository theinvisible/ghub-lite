// What other processes need to know about a running ghub-lite: the second instance when
// bringing it to the front, and the installer when shutting it down cleanly. Deliberately a
// header of its own without UI dependency, so that the setup can include it and the values do
// not drift apart.
#pragma once

namespace app {

inline constexpr wchar_t kWindowClass[] = L"GhubLiteMain";

// WM_COMMAND to the main window. Exiting goes through the normal cleanup path (back to
// onboard mode, G-key software mode off) -- unlike TerminateProcess.
inline constexpr int kCmdShow = 200;
inline constexpr int kCmdExit = 201;

} // namespace app
