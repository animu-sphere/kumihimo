#pragma once

// Win32 observations a host uses to stop presenting frames nobody can see. They are cautious: a window that might
// show through counts as visible, so an uncertain answer costs frames rather than a stale picture.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>

namespace window_visibility {

// GUID_SESSION_DISPLAY_STATUS, spelled out so that no import library has to define it. Register it with
// RegisterPowerSettingNotification; Windows reports the current state at once, then every change.
inline constexpr GUID session_display_status{
    0x2b84c20e, 0xad23, 0x4ddf, {0x93, 0xdb, 0x05, 0xff, 0xbd, 0x7e, 0xfc, 0xa5}};

// Whether a WM_POWERBROADCAST message reports that the session's display turned off (true) or on or dimmed (false).
// Other messages leave `off` unchanged and return false.
inline bool display_change(WPARAM type, LPARAM data, bool& off) {
    if (type != PBT_POWERSETTINGCHANGE || !data) return false;
    const auto& setting = *reinterpret_cast<const POWERBROADCAST_SETTING*>(data);
    if (!IsEqualGUID(setting.PowerSetting, session_display_status) || setting.DataLength != sizeof(DWORD)) return false;
    DWORD state = 0;
    CopyMemory(&state, setting.Data, sizeof(state));
    off = state == 0; // 1 is on and 2 dimmed; a dimmed display still shows the window.
    return true;
}

// Whether DWM keeps the window off screen, for example on another virtual desktop or cloaked by its application.
inline bool cloaked(HWND window) {
    DWORD value = 0;
    return SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &value, sizeof(value))) && value != 0;
}

// The screen rectangle that `other` paints opaquely, or false when it may let windows below show through:
// hidden, minimized or cloaked windows, layered, click-through or composition-only windows, and shaped windows.
inline bool opaque_bounds(HWND other, RECT& bounds) {
    if (!IsWindowVisible(other) || IsIconic(other) || cloaked(other)) return false;
    const auto extended = GetWindowLongPtrW(other, GWL_EXSTYLE);
    if (extended & (WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOREDIRECTIONBITMAP)) return false;
    RECT shape{};
    if (GetWindowRgnBox(other, &shape) != ERROR) return false;
    // The extended frame excludes the invisible resize borders that GetWindowRect includes.
    return SUCCEEDED(DwmGetWindowAttribute(other, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds))) &&
           !IsRectEmpty(&bounds);
}

// Whether no pixel of the window's client area can reach a display: the area lies outside every monitor or under
// opaque top-level windows above the window in z-order. Rounded corners of covering windows are ignored.
inline bool covered(HWND window) {
    RECT client{};
    if (!GetClientRect(window, &client)) return false;
    MapWindowPoints(window, nullptr, reinterpret_cast<POINT*>(&client), 2);
    if (IsRectEmpty(&client)) return true;
    HRGN remaining = CreateRectRgnIndirect(&client);
    HRGN monitors = CreateRectRgn(0, 0, 0, 0);
    HRGN piece = CreateRectRgn(0, 0, 0, 0);
    if (!remaining || !monitors || !piece) {
        for (HRGN region : {remaining, monitors, piece})
            if (region) DeleteObject(region);
        return false;
    }
    struct Monitors {
        HRGN all, piece;
    } gather{monitors, piece};
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR, HDC, LPRECT rect, LPARAM data) -> BOOL {
            auto& state = *reinterpret_cast<Monitors*>(data);
            SetRectRgn(state.piece, rect->left, rect->top, rect->right, rect->bottom);
            CombineRgn(state.all, state.all, state.piece, RGN_OR);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&gather));
    int kind = CombineRgn(remaining, remaining, monitors, RGN_AND);
    // Bounded walk: a z-order that changes underneath can only end it early, which reports the window visible.
    int steps = 0;
    for (HWND above = GetWindow(window, GW_HWNDPREV); above && kind != NULLREGION && kind != ERROR && steps < 4096;
         above = GetWindow(above, GW_HWNDPREV), ++steps) {
        RECT bounds{};
        if (!opaque_bounds(above, bounds)) continue;
        SetRectRgn(piece, bounds.left, bounds.top, bounds.right, bounds.bottom);
        kind = CombineRgn(remaining, remaining, piece, RGN_DIFF);
    }
    DeleteObject(piece);
    DeleteObject(monitors);
    DeleteObject(remaining);
    return kind == NULLREGION;
}

} // namespace window_visibility
