#include "setup/wizard.h"

#include "app/settings.h"
#include "i18n/i18n.h"
#include "setup/engine.h"
#include "ui/theme.h"

#include <windows.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <objbase.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <thread>

namespace setup {
namespace {

using i18n::tr;

constexpr wchar_t kClassName[] = L"GhubLiteSetup";

constexpr UINT WM_APP_PROGRESS = WM_APP + 1;   // wParam = percent, lParam = static text
constexpr UINT WM_APP_FINISHED = WM_APP + 2;   // result_ is filled in

constexpr UINT_PTR kAnimationTimer = 1;

// The buttons use IDOK and IDCANCEL: that is what IsDialogMessage sends for Enter and Escape.
enum : int { IDC_AUTOSTART = 100, IDC_LAUNCH = 101 };

// Design size in DIP.
constexpr int kWinW = 620, kWinH = 400;
constexpr int kSideW = 184;
constexpr int kFooterH = 60;
constexpr int kPad = 28;

// The side bar keeps its colours in light mode too: the blue icon needs the dark background.
constexpr COLORREF kSideTop = RGB(16, 26, 46), kSideBottom = RGB(24, 62, 122);
constexpr COLORREF kSideText = RGB(240, 244, 250), kSideDim = RGB(142, 162, 194);
constexpr COLORREF kSideAccent = RGB(76, 154, 255);

// Glyphs in "Segoe MDL2 Assets", part of Windows since version 10.
constexpr wchar_t kGlyphCheck[] = L"\xE73E", kGlyphWarning[] = L"\xE7BA";

enum class Page { Overview, Working, Finished, Error };

COLORREF mix(COLORREF a, COLORREF b, int percent_b) {
    auto ch = [&](int x, int y) { return (x * (100 - percent_b) + y * percent_b) / 100; };
    return RGB(ch(GetRValue(a), GetRValue(b)), ch(GetGValue(a), GetGValue(b)),
               ch(GetBValue(a), GetBValue(b)));
}

// Off-screen bitmap with direct access to the pixels. Needed for smooth curves: GDI draws text
// with antialiasing, but not RoundRect and Ellipse.
class Canvas {
public:
    Canvas(HDC target, const RECT& area)
        : target_(target), area_(area), w_(area.right - area.left), h_(area.bottom - area.top) {
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = w_;
        bi.bmiHeader.biHeight = -h_;   // top-down
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        dc_ = CreateCompatibleDC(target);
        void* bits = nullptr;
        bmp_ = CreateDIBSection(target, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        px_ = static_cast<DWORD*>(bits);
        if (bmp_) old_ = SelectObject(dc_, bmp_);
        SetBkMode(dc_, TRANSPARENT);
    }
    ~Canvas() {
        if (bmp_) {
            BitBlt(target_, area_.left, area_.top, w_, h_, dc_, 0, 0, SRCCOPY);
            SelectObject(dc_, old_);
            DeleteObject(bmp_);
        }
        DeleteDC(dc_);
    }
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;

    HDC dc() const { return dc_; }

    void fill(const RECT& r, COLORREF c) {
        SetDCBrushColor(dc_, c);
        FillRect(dc_, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    }

    void gradient(const RECT& r, COLORREF top, COLORREF bottom) {
        for (int y = r.top; y < r.bottom; ++y)
            fill({r.left, y, r.right, y + 1},
                 mix(top, bottom, MulDiv(100, y - r.top, std::max(1L, r.bottom - r.top))));
    }

    // Per pixel, the distance to the outline decides how much of it is covered.
    void round_rect(const RECT& r, float radius, COLORREF c) {
        if (!px_) return;
        GdiFlush();
        const float cx = (r.left + r.right) / 2.0f, cy = (r.top + r.bottom) / 2.0f;
        const float hw = (r.right - r.left) / 2.0f, hh = (r.bottom - r.top) / 2.0f;
        radius = std::min({radius, hw, hh});
        for (int y = std::max(0L, r.top); y < std::min<long>(h_, r.bottom); ++y) {
            for (int x = std::max(0L, r.left); x < std::min<long>(w_, r.right); ++x) {
                const float dx = std::fabs(x + 0.5f - cx) - (hw - radius);
                const float dy = std::fabs(y + 0.5f - cy) - (hh - radius);
                const float outside = std::hypot(std::max(dx, 0.0f), std::max(dy, 0.0f));
                const float dist = outside + std::min(std::max(dx, dy), 0.0f) - radius;
                const float cover = std::clamp(0.5f - dist, 0.0f, 1.0f);
                if (cover > 0.0f) blend(px_[y * w_ + x], c, cover);
            }
        }
    }

    void text(const RECT& r, HFONT font, COLORREF c, const wchar_t* s, UINT format) {
        HGDIOBJ old = SelectObject(dc_, font);
        SetTextColor(dc_, c);
        RECT rc = r;
        DrawTextW(dc_, s, -1, &rc, format | DT_NOPREFIX);
        SelectObject(dc_, old);
    }

private:
    static void blend(DWORD& px, COLORREF c, float cover) {
        auto ch = [&](DWORD below, BYTE above) {
            return static_cast<DWORD>(below + (above - static_cast<float>(below)) * cover + 0.5f);
        };
        px = ch(px & 0xFF, GetBValue(c)) | ch((px >> 8) & 0xFF, GetGValue(c)) << 8 |
             ch((px >> 16) & 0xFF, GetRValue(c)) << 16;
    }

    HDC target_;
    RECT area_;
    int w_, h_;
    HDC dc_ = nullptr;
    HBITMAP bmp_ = nullptr;
    HGDIOBJ old_ = nullptr;
    DWORD* px_ = nullptr;
};

class Wizard {
public:
    explicit Wizard(bool uninstall) : uninstall_(uninstall) {}
    ~Wizard();

    Outcome run();

private:
    static LRESULT CALLBACK wnd_proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT handle(UINT msg, WPARAM wp, LPARAM lp);

    bool create();
    void rebuild_fonts();
    void apply_theme();
    void show_page(Page page);
    void layout();
    void start_work();
    void animate();
    void on_command(int id);

    void paint(HDC dc);
    void paint_side(Canvas& c, const RECT& client);
    LRESULT draw_button(const NMCUSTOMDRAW& cd);

    std::wstring overview_title() const;
    int measure(HWND h, HFONT font, int width) const;
    int dip(int v) const { return MulDiv(v, static_cast<int>(dpi_), 96); }

    const bool uninstall_;
    Existing existing_;

    HWND hwnd_ = nullptr;
    HWND title_ = nullptr;
    HWND body_ = nullptr;
    HWND target_head_ = nullptr;
    HWND target_ = nullptr;
    HWND chk_autostart_ = nullptr;
    HWND chk_launch_ = nullptr;
    HWND primary_ = nullptr;
    HWND secondary_ = nullptr;

    UINT dpi_ = 96;
    HFONT font_ = nullptr;
    HFONT font_bold_ = nullptr;
    HFONT font_title_ = nullptr;
    HFONT font_name_ = nullptr;
    HFONT font_glyph_ = nullptr;
    HFONT font_glyph_big_ = nullptr;
    HICON icon_ = nullptr;
    ui::Theme theme_;

    Page page_ = Page::Overview;
    int default_id_ = IDOK;   // which button Enter triggers, drawn in the accent colour
    RECT card_{};
    RECT bar_{};
    RECT badge_{};

    std::thread worker_;
    Result result_;           // written by the worker before WM_APP_FINISHED
    bool worker_done_ = false;
    int target_percent_ = 0;
    float shown_percent_ = 0;
};

Wizard::~Wizard() {
    if (worker_.joinable()) worker_.join();
    for (HFONT f : {font_, font_bold_, font_title_, font_name_, font_glyph_, font_glyph_big_})
        if (f) DeleteObject(f);
    if (icon_) DestroyIcon(icon_);
}

bool Wizard::create() {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &Wizard::wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.lpszClassName = kClassName;
    if (!RegisterClassExW(&wc)) return false;

    if (!uninstall_) existing_ = find_existing();

    theme_.refresh();
    hwnd_ = CreateWindowExW(0, kClassName, kTitle,
                            WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
                            CW_USEDEFAULT, CW_USEDEFAULT, 100, 100, nullptr, nullptr, inst, this);
    if (!hwnd_) return false;
    dpi_ = GetDpiForWindow(hwnd_);

    auto control = [&](const wchar_t* cls, DWORD style, int id) {
        return CreateWindowExW(0, cls, L"", WS_CHILD | style, 0, 0, 10, 10, hwnd_,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), inst, nullptr);
    };
    title_       = control(L"Static", SS_NOPREFIX | WS_VISIBLE, 0);
    body_        = control(L"Static", SS_NOPREFIX | WS_VISIBLE, 0);
    target_head_ = control(L"Static", SS_NOPREFIX, 0);
    target_      = control(L"Static", SS_NOPREFIX | SS_PATHELLIPSIS, 0);
    chk_autostart_ = control(L"Button", BS_AUTOCHECKBOX | WS_TABSTOP, IDC_AUTOSTART);
    chk_launch_    = control(L"Button", BS_AUTOCHECKBOX | WS_TABSTOP, IDC_LAUNCH);
    primary_       = control(L"Button", BS_PUSHBUTTON | WS_TABSTOP, IDOK);
    secondary_     = control(L"Button", BS_PUSHBUTTON | WS_TABSTOP, IDCANCEL);

    SetWindowTextW(target_head_, tr(L"Target folder"));
    SetWindowTextW(target_, install_dir().c_str());
    SetWindowTextW(chk_autostart_, tr(L"Start at sign-in"));
    SetWindowTextW(chk_launch_, tr(L"Launch ghub-lite now"));
    Button_SetCheck(chk_autostart_, app::read_autostart() ? BST_CHECKED : BST_UNCHECKED);
    Button_SetCheck(chk_launch_, BST_CHECKED);

    rebuild_fonts();
    apply_theme();

    // Centred on the monitor Windows has picked for the window.
    RECT size{0, 0, dip(kWinW), dip(kWinH)};
    AdjustWindowRectExForDpi(&size, static_cast<DWORD>(GetWindowLongPtrW(hwnd_, GWL_STYLE)), FALSE,
                             0, dpi_);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi);
    const int w = size.right - size.left, h = size.bottom - size.top;
    SetWindowPos(hwnd_, nullptr, (mi.rcWork.left + mi.rcWork.right - w) / 2,
                 (mi.rcWork.top + mi.rcWork.bottom - h) / 2, w, h, SWP_NOZORDER | SWP_NOACTIVATE);

    show_page(Page::Overview);
    ShowWindow(hwnd_, SW_SHOWNORMAL);
    SetForegroundWindow(hwnd_);
    return true;
}

void Wizard::rebuild_fonts() {
    auto make = [&](HFONT& slot, const wchar_t* face, int points, int weight) {
        if (slot) DeleteObject(slot);
        slot = CreateFontW(-MulDiv(points, static_cast<int>(dpi_), 72), 0, 0, 0, weight, FALSE,
                           FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
    };
    make(font_, L"Segoe UI", 9, FW_NORMAL);
    make(font_bold_, L"Segoe UI", 9, FW_SEMIBOLD);
    make(font_title_, L"Segoe UI", 15, FW_SEMIBOLD);
    make(font_name_, L"Segoe UI", 14, FW_SEMIBOLD);
    make(font_glyph_, L"Segoe MDL2 Assets", 7, FW_NORMAL);
    make(font_glyph_big_, L"Segoe MDL2 Assets", 15, FW_NORMAL);

    for (HWND h : {body_, target_, target_head_, chk_autostart_, chk_launch_, primary_, secondary_})
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font_), FALSE);
    SendMessageW(title_, WM_SETFONT, reinterpret_cast<WPARAM>(font_title_), FALSE);

    if (icon_) DestroyIcon(icon_);
    icon_ = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON,
                                          dip(64), dip(64), 0));
}

void Wizard::apply_theme() {
    theme_.apply_frame(hwnd_);
    theme_.apply_controls(hwnd_);
    // Title bar in the colour of the page. Only since Windows 11; before that the call fails
    // and the title bar simply keeps its default colour.
    const COLORREF caption = theme_.colors().bg;
    DwmSetWindowAttribute(hwnd_, DWMWA_CAPTION_COLOR, &caption, sizeof(caption));
    InvalidateRect(hwnd_, nullptr, TRUE);
}

std::wstring Wizard::overview_title() const {
    if (uninstall_) return tr(L"Remove ghub-lite?");

    wchar_t buf[128] = {};
    const wchar_t* old = existing_.version.c_str();
    switch (existing_.action) {
        case Action::Install:
            swprintf(buf, 128, tr(L"Install ghub-lite %s"), kVersion);
            break;
        case Action::Update:
            if (existing_.version.empty())
                swprintf(buf, 128, tr(L"Update ghub-lite to %s"), kVersion);
            else
                swprintf(buf, 128, tr(L"Update ghub-lite from %s to %s"), old, kVersion);
            break;
        case Action::Reinstall:
            swprintf(buf, 128, tr(L"Reinstall ghub-lite %s"), kVersion);
            break;
        case Action::Downgrade:
            swprintf(buf, 128, tr(L"Replace ghub-lite %s with the older version %s?"), old, kVersion);
            break;
    }
    return buf;
}

void Wizard::show_page(Page page) {
    page_ = page;
    std::wstring title, body;
    const wchar_t* primary = nullptr;     // nullptr = no such button on this page
    const wchar_t* secondary = nullptr;
    default_id_ = IDOK;

    switch (page) {
        case Page::Overview:
            title = overview_title();
            secondary = tr(L"Cancel");
            if (uninstall_) {
                body = tr(L"The settings in %APPDATA%\\ghub-lite are kept and will be used again "
                          L"if you reinstall it.");
                primary = tr(L"Remove");
                default_id_ = IDCANCEL;
                break;
            }
            body = tr(L"DPI, report rate and G-keys for Logitech devices");
            body += L".\n\n";
            body += tr(L"No admin rights are needed. A running ghub-lite is closed cleanly "
                       L"beforehand. The settings are kept.");
            switch (existing_.action) {
                case Action::Install:   primary = tr(L"Install"); break;
                case Action::Update:    primary = tr(L"Update"); break;
                case Action::Reinstall: primary = tr(L"Reinstall"); break;
                case Action::Downgrade:
                    primary = tr(L"Install older version");
                    default_id_ = IDCANCEL;
                    break;
            }
            break;

        case Page::Working:
            title = uninstall_ ? tr(L"Removing ghub-lite …") : tr(L"Installing ghub-lite …");
            break;

        case Page::Finished:
            title = uninstall_ ? tr(L"ghub-lite has been removed.") : tr(L"ghub-lite is ready");
            if (!uninstall_)
                body = result_.message.empty()
                           ? tr(L"You will find it in the Start menu and, while it is running, in "
                                L"the notification area.")
                           : result_.message.c_str();
            primary = tr(L"Finish");
            break;

        case Page::Error:
            title = tr(L"That did not work");
            body = result_.message;
            primary = tr(L"Try again");
            secondary = tr(L"Close");
            break;
    }

    SetWindowTextW(title_, title.c_str());
    SetWindowTextW(body_, body.c_str());

    auto show = [](HWND h, bool on) { ShowWindow(h, on ? SW_SHOWNA : SW_HIDE); };
    const bool install_overview = page == Page::Overview && !uninstall_;
    for (HWND h : {target_head_, target_, chk_autostart_}) show(h, install_overview);
    show(chk_launch_, page == Page::Finished && !uninstall_);
    if (primary) SetWindowTextW(primary_, primary);
    if (secondary) SetWindowTextW(secondary_, secondary);
    show(primary_, primary != nullptr);
    show(secondary_, secondary != nullptr);

    // Closing the window half-way through would leave a half-finished installation behind.
    EnableMenuItem(GetSystemMenu(hwnd_, FALSE), SC_CLOSE,
                   MF_BYCOMMAND | (page == Page::Working ? MF_GRAYED : MF_ENABLED));

    layout();
    SetFocus(page == Page::Working ? hwnd_ : default_id_ == IDOK ? primary_ : secondary_);
    InvalidateRect(hwnd_, nullptr, TRUE);
}

int Wizard::measure(HWND h, HFONT font, int width) const {
    const int len = GetWindowTextLengthW(h);
    if (len == 0) return 0;
    std::wstring s(static_cast<size_t>(len) + 1, L'\0');
    GetWindowTextW(h, s.data(), len + 1);
    HDC dc = GetDC(hwnd_);
    HGDIOBJ old = SelectObject(dc, font);
    RECT r{0, 0, width, 0};
    DrawTextW(dc, s.c_str(), len, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, old);
    ReleaseDC(hwnd_, dc);
    return r.bottom;
}

void Wizard::layout() {
    RECT client{};
    GetClientRect(hwnd_, &client);
    const int x = dip(kSideW + kPad);
    const int w = client.right - x - dip(kPad);
    int y = dip(kPad);

    badge_ = card_ = bar_ = {};
    const bool badge = page_ == Page::Finished || page_ == Page::Error;
    if (badge) {
        badge_ = {x, y, x + dip(44), y + dip(44)};
        y = badge_.bottom + dip(16);
    }

    const int title_h = measure(title_, font_title_, w);
    MoveWindow(title_, x, y, w, title_h, TRUE);
    y += title_h + dip(12);

    const int body_h = measure(body_, font_, w);
    // On the progress page the text of the current step goes here, one line.
    MoveWindow(body_, x, y, w, page_ == Page::Working ? dip(18) : body_h, TRUE);
    y += (page_ == Page::Working ? dip(18) : body_h) + dip(20);

    if (page_ == Page::Working) bar_ = {x, y, x + w, y + dip(6)};

    if (page_ == Page::Overview && !uninstall_) {
        const int inner = dip(14);
        card_ = {x, y, x + w, y + dip(60)};
        MoveWindow(target_head_, x + inner, y + dip(11), w - 2 * inner, dip(18), TRUE);
        MoveWindow(target_, x + inner, y + dip(31), w - 2 * inner, dip(18), TRUE);
        y = card_.bottom + dip(18);
        MoveWindow(chk_autostart_, x, y, w, dip(22), TRUE);
    }
    if (page_ == Page::Finished) MoveWindow(chk_launch_, x, y, w, dip(22), TRUE);

    // Buttons from the right: the way out is always at the same place.
    int right = client.right - dip(kPad);
    const int by = client.bottom - dip(kFooterH) + (dip(kFooterH) - dip(32)) / 2;
    for (HWND b : {secondary_, primary_}) {
        if (!(GetWindowLongPtrW(b, GWL_STYLE) & WS_VISIBLE)) continue;
        SIZE ideal{};
        wchar_t text[64] = {};
        const int len = GetWindowTextW(b, text, 64);
        HDC dc = GetDC(b);
        HGDIOBJ old = SelectObject(dc, font_);
        GetTextExtentPoint32W(dc, text, len, &ideal);
        SelectObject(dc, old);
        ReleaseDC(b, dc);
        const int bw = std::max<int>(dip(100), ideal.cx + dip(36));
        MoveWindow(b, right - bw, by, bw, dip(32), TRUE);
        right -= bw + dip(10);
    }
}

void Wizard::start_work() {
    if (worker_.joinable()) worker_.join();
    worker_done_ = false;
    target_percent_ = 0;
    shown_percent_ = 0;
    const bool autostart = Button_GetCheck(chk_autostart_) == BST_CHECKED;
    show_page(Page::Working);
    SetTimer(hwnd_, kAnimationTimer, 15, nullptr);

    worker_ = std::thread([this, autostart] {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);   // IShellLink
        const Progress report = [this](int percent, const wchar_t* text) {
            PostMessageW(hwnd_, WM_APP_PROGRESS, static_cast<WPARAM>(percent),
                         reinterpret_cast<LPARAM>(text));
        };
        result_ = uninstall_ ? run_uninstall(report) : run_install(autostart, report);
        if (SUCCEEDED(com)) CoUninitialize();
        PostMessageW(hwnd_, WM_APP_FINISHED, 0, 0);
    });
}

// The work itself is usually done in a fraction of a second. The bar glides after it instead of
// jumping, and the result only appears once it has arrived -- otherwise the page would merely
// flash up.
void Wizard::animate() {
    const float distance = static_cast<float>(target_percent_) - shown_percent_;
    if (distance > 0) {
        shown_percent_ = std::min(static_cast<float>(target_percent_),
                                  shown_percent_ + std::max(0.8f, distance * 0.08f));
        InvalidateRect(hwnd_, &bar_, FALSE);
    }
    if (worker_done_ && (!result_.ok || shown_percent_ >= 100.0f)) {
        KillTimer(hwnd_, kAnimationTimer);
        show_page(result_.ok ? Page::Finished : Page::Error);
    }
}

void Wizard::on_command(int id) {
    if (page_ == Page::Working) return;
    if (id == IDCANCEL) { DestroyWindow(hwnd_); return; }
    if (id != IDOK) return;
    if (page_ == Page::Finished) DestroyWindow(hwnd_);
    else start_work();
}

void Wizard::paint_side(Canvas& c, const RECT& client) {
    const RECT side{0, 0, dip(kSideW), client.bottom};
    c.gradient(side, kSideTop, kSideBottom);

    const int x = dip(24);
    if (icon_) DrawIconEx(c.dc(), x - dip(4), dip(26), icon_, dip(64), dip(64), 0, nullptr, DI_NORMAL);
    c.text({x, dip(98), side.right, dip(126)}, font_name_, kSideText, L"ghub-lite",
           DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    wchar_t version[48];
    swprintf(version, 48, tr(L"Version %s"), kVersion);
    c.text({x, dip(126), side.right, dip(146)}, font_, kSideDim, version,
           DT_LEFT | DT_SINGLELINE | DT_VCENTER);

    const wchar_t* steps[] = {tr(L"Overview"), uninstall_ ? tr(L"Removal") : tr(L"Installation"),
                              tr(L"Finished")};
    const int current = page_ == Page::Overview ? 0 : page_ == Page::Finished ? 2 : 1;
    const int dot = dip(18);
    for (int i = 0; i < 3; ++i) {
        const int y = dip(196) + i * dip(34);
        const RECT r{x, y, x + dot, y + dot};
        const bool done = i < current || page_ == Page::Finished;
        const bool active = i == current;
        if (i < 2) {
            const int mid = x + dot / 2;
            c.fill({mid, y + dot + dip(3), mid + std::max(1, dip(1)), y + dip(34) - dip(3)},
                   mix(kSideBottom, kSideDim, 45));
        }
        if (done || active) {
            c.round_rect(r, dot / 2.0f, kSideAccent);
        } else {
            c.round_rect(r, dot / 2.0f, mix(kSideBottom, kSideDim, 60));
            const int b = std::max(1, dip(1));
            c.round_rect({r.left + b, r.top + b, r.right - b, r.bottom - b}, dot / 2.0f,
                         mix(kSideTop, kSideBottom, 70));
        }
        if (done) {
            c.text(r, font_glyph_, RGB(255, 255, 255), kGlyphCheck,
                   DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        } else if (active) {
            const int in = dip(6);
            c.round_rect({r.left + in, r.top + in, r.right - in, r.bottom - in}, dot / 2.0f,
                         RGB(255, 255, 255));
        }
        c.text({x + dot + dip(10), y, side.right, y + dot}, active ? font_bold_ : font_,
               active ? kSideText : kSideDim, steps[i], DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    }
}

void Wizard::paint(HDC dc) {
    RECT client{};
    GetClientRect(hwnd_, &client);
    Canvas c(dc, client);
    const ui::Palette& pal = theme_.colors();

    c.fill(client, pal.bg);
    const int footer = client.bottom - dip(kFooterH);
    c.fill({0, footer, client.right, client.bottom}, pal.panel);
    c.fill({0, footer, client.right, footer + 1}, pal.border);
    paint_side(c, client);

    if (!IsRectEmpty(&card_)) {
        const int b = std::max(1, dip(1));
        c.round_rect(card_, static_cast<float>(dip(6)), pal.border);
        c.round_rect({card_.left + b, card_.top + b, card_.right - b, card_.bottom - b},
                     static_cast<float>(dip(6) - b), pal.panel);
    }
    if (!IsRectEmpty(&bar_)) {
        const float radius = (bar_.bottom - bar_.top) / 2.0f;
        c.round_rect(bar_, radius, pal.track);
        RECT done = bar_;
        done.right = done.left + static_cast<LONG>((bar_.right - bar_.left) * shown_percent_ / 100);
        if (done.right - done.left > 2) c.round_rect(done, radius, pal.accent);
    }
    if (!IsRectEmpty(&badge_)) {
        const bool good = page_ == Page::Finished && result_.message.empty();
        c.round_rect(badge_, (badge_.right - badge_.left) / 2.0f, good ? pal.accent : pal.warning);
        c.text(badge_, font_glyph_big_, theme_.dark() ? RGB(16, 16, 16) : RGB(255, 255, 255),
               good ? kGlyphCheck : kGlyphWarning, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
}

LRESULT Wizard::draw_button(const NMCUSTOMDRAW& cd) {
    if (cd.dwDrawStage != CDDS_PREPAINT) return CDRF_DODEFAULT;
    const ui::Palette& pal = theme_.colors();
    HWND b = cd.hdr.hwndFrom;
    const bool accent = GetDlgCtrlID(b) == default_id_;
    const bool hot = (cd.uItemState & CDIS_HOT) != 0;
    const bool pressed = (cd.uItemState & CDIS_SELECTED) != 0;

    const COLORREF face = accent ? pal.accent : mix(pal.panel, pal.text, theme_.dark() ? 8 : 2);
    const COLORREF ink = !accent ? pal.text : theme_.dark() ? RGB(16, 16, 16) : RGB(255, 255, 255);
    // Hover and press move the face towards the background, as Windows 11 does.
    const COLORREF fill = mix(face, accent ? pal.panel : pal.text, pressed ? 20 : hot ? 10 : 0);

    Canvas c(cd.hdc, cd.rc);
    const RECT r{0, 0, cd.rc.right - cd.rc.left, cd.rc.bottom - cd.rc.top};
    const int px = std::max(1, dip(1));
    const float radius = static_cast<float>(dip(5));
    c.fill(r, pal.panel);

    // Focus ring only while Windows shows keyboard cues, like the standard buttons.
    const auto ui_state = static_cast<UINT>(SendMessageW(b, WM_QUERYUISTATE, 0, 0));
    const bool ring = (cd.uItemState & CDIS_FOCUS) && !(ui_state & UISF_HIDEFOCUS);
    c.round_rect(r, radius, ring ? pal.text : accent ? fill : pal.border);
    const int edge = ring ? 2 * px : px;
    if (ring || !accent)
        c.round_rect({edge, edge, r.right - edge, r.bottom - edge}, radius - edge, fill);

    wchar_t text[64] = {};
    GetWindowTextW(b, text, 64);
    c.text(r, font_, ink, text, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    return CDRF_SKIPDEFAULT;
}

LRESULT CALLBACK Wizard::wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<Wizard*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        self = static_cast<Wizard*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    return self ? self->handle(msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT Wizard::handle(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;   // everything goes through WM_PAINT

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd_, &ps);
            paint(dc);
            EndPaint(hwnd_, &ps);
            return 0;
        }

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HDC dc = reinterpret_cast<HDC>(wp);
            const HWND ctl = reinterpret_cast<HWND>(lp);
            const ui::Palette& pal = theme_.colors();
            SetBkMode(dc, TRANSPARENT);
            const bool warn = ctl == title_ && page_ == Page::Overview &&
                              existing_.action == Action::Downgrade;
            const bool dim = ctl == target_head_ || (ctl == body_ && page_ != Page::Error);
            SetTextColor(dc, warn ? pal.warning : dim ? pal.text_dim : pal.text);
            const bool on_card = ctl == target_ || ctl == target_head_;
            return reinterpret_cast<LRESULT>(on_card ? theme_.panel_brush() : theme_.bg_brush());
        }

        case WM_NOTIFY: {
            const auto* nm = reinterpret_cast<const NMHDR*>(lp);
            if (nm->code == NM_CUSTOMDRAW && (nm->hwndFrom == primary_ || nm->hwndFrom == secondary_))
                return draw_button(*reinterpret_cast<const NMCUSTOMDRAW*>(lp));
            break;
        }

        // Asked by IsDialogMessage on Enter. A focused button counts, whatever the default is:
        // Enter on "Cancel" must never install.
        case DM_GETDEFID: {
            const HWND focus = GetFocus();
            const int id = focus == primary_ ? IDOK : focus == secondary_ ? IDCANCEL : default_id_;
            return MAKELRESULT(id, DC_HASDEFID);
        }

        case WM_COMMAND:
            on_command(LOWORD(wp));
            return 0;

        case WM_TIMER:
            if (wp == kAnimationTimer) animate();
            return 0;

        case WM_APP_PROGRESS:
            target_percent_ = static_cast<int>(wp);
            SetWindowTextW(body_, reinterpret_cast<const wchar_t*>(lp));
            return 0;

        case WM_APP_FINISHED:
            worker_.join();
            worker_done_ = true;
            if (result_.ok) target_percent_ = 100;
            return 0;

        case WM_SETTINGCHANGE:
            if (ui::is_color_scheme_change(lp) && theme_.refresh()) apply_theme();
            return 0;

        case WM_DPICHANGED: {
            dpi_ = HIWORD(wp);
            rebuild_fonts();
            const auto* r = reinterpret_cast<const RECT*>(lp);
            SetWindowPos(hwnd_, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            layout();
            InvalidateRect(hwnd_, nullptr, TRUE);
            return 0;
        }

        case WM_CLOSE:
            on_command(IDCANCEL);
            return 0;

        case WM_DESTROY:
            // Here and not in on_command(): the check box also counts if the window is closed
            // through its title bar.
            if (page_ == Page::Finished && !uninstall_ && Button_GetCheck(chk_launch_) == BST_CHECKED)
                launch_app(false);
            PostQuitMessage(0);
            return 0;

        default:
            break;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

Outcome Wizard::run() {
    if (!create()) return Outcome::Failed;
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(hwnd_, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return page_ == Page::Finished ? Outcome::Done
         : page_ == Page::Error    ? Outcome::Failed
                                   : Outcome::Cancelled;
}

} // namespace

Outcome run_wizard(bool uninstall) {
    ui::Theme::init_process();
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    return Wizard(uninstall).run();
}

} // namespace setup
