#pragma once

// Optional application host. No Win32 types enter kumihimo::core.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <imm.h>
#include <kumihimo/input/caret_blink.hpp>
#include <kumihimo/input/event.hpp>
#include <kumihimo/input/text_edit.hpp>
#include <kumihimo/commands/commands.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#ifdef _MSC_VER
#pragma comment(lib, "imm32.lib")
#endif
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <exception>
#include <functional>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace settings_native {
// The user's double-click setting, for RuntimeOptions::double_click_time.
inline std::chrono::microseconds double_click_time() { return std::chrono::milliseconds(GetDoubleClickTime()); }
// The user's caret settings. A blink time of INFINITE, or one Windows cannot give, keeps the caret shown.
inline kumihimo::CaretBlinkOptions caret_blink() {
    const auto seconds = [](DWORD ms) { return ms == INFINITE ? INFINITY : ms / 1000.; };
    kumihimo::CaretBlinkOptions options{.interval = seconds(GetCaretBlinkTime())};
    if (DWORD timeout = 0; SystemParametersInfoW(SPI_GETCARETTIMEOUT, 0, &timeout, 0) != FALSE)
        options.timeout = seconds(timeout);
    return options;
}
// The Windows clipboard as RuntimeOptions::clipboard takes it: bounded Unicode text, LF line breaks in the application
// and CRLF on the clipboard. Failures return diagnostics.
namespace clipboard {
inline std::vector<kumihimo::Diagnostic> error(std::string code, std::string message) {
    return {{std::move(code), kumihimo::Severity::error, "/clipboard", std::move(message)}};
}
inline kumihimo::Result<std::string> decode(std::wstring_view text) {
    if (text.size() > kumihimo::max_text_edit_bytes)
        return {std::nullopt, error("text_too_long", "Clipboard text exceeds 4096 UTF-16 units.")};
    if (text.empty()) return {std::string{}, {}};
    const auto count = static_cast<int>(text.size());
    const int size =
        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), count, nullptr, 0, nullptr, nullptr);
    if (!size) return {std::nullopt, error("invalid_utf16", "Clipboard text has invalid UTF-16.")};
    if (size > kumihimo::max_text_edit_bytes)
        return {std::nullopt, error("text_too_long", "Clipboard text exceeds 4096 UTF-8 bytes.")};
    std::string result(size, '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), count, result.data(), size, nullptr, nullptr) !=
        size)
        return {std::nullopt, error("clipboard_conversion", "Cannot convert clipboard text to UTF-8.")};
    return {std::move(result), {}};
}
inline kumihimo::Result<std::wstring> encode(std::string_view text) {
    if (text.size() > kumihimo::max_text_edit_bytes)
        return {std::nullopt, error("text_too_long", "Copy exceeds 4096 UTF-8 bytes.")};
    if (text.find('\0') != std::string_view::npos)
        return {std::nullopt, error("clipboard_nul", "Copy contains an embedded NUL.")};
    if (text.empty()) return {std::wstring{}, {}};
    const auto count = static_cast<int>(text.size());
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), count, nullptr, 0);
    if (!size) return {std::nullopt, error("invalid_utf8", "Copy has invalid UTF-8.")};
    std::wstring result(size, L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), count, result.data(), size) != size)
        return {std::nullopt, error("clipboard_conversion", "Cannot convert copy to UTF-16.")};
    return {std::move(result), {}};
}
struct Access {
    bool opened = false;
    // Another application, such as a clipboard history, can hold the clipboard for a moment.
    explicit Access(HWND owner) {
        for (int attempt = 0; attempt < 10 && !opened; ++attempt) {
            if (attempt) Sleep(10);
            opened = OpenClipboard(owner) != FALSE;
        }
    }
    ~Access() {
        if (opened) CloseClipboard();
    }
    Access(const Access&) = delete;
    Access& operator=(const Access&) = delete;
};
struct Memory {
    HGLOBAL handle;
    ~Memory() {
        if (handle) GlobalFree(handle);
    }
};
struct Lock {
    HGLOBAL handle;
    void* data;
    explicit Lock(HGLOBAL memory) : handle(memory), data(GlobalLock(memory)) {}
    ~Lock() {
        if (data) GlobalUnlock(handle);
    }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
};
inline kumihimo::Result<std::string> read(HWND owner) {
    Access access(owner);
    if (!access.opened) return {std::nullopt, error("clipboard_unavailable", "Cannot open the Windows clipboard.")};
    const auto data = GetClipboardData(CF_UNICODETEXT);
    if (!data) return {std::nullopt, error("clipboard_format", "Clipboard has no Unicode text.")};
    const auto bytes = GlobalSize(data);
    Lock locked(data);
    const auto* text = static_cast<const wchar_t*>(locked.data);
    if (!text) return {std::nullopt, error("clipboard_unavailable", "Cannot lock clipboard text.")};
    // Bound the scan and allocation even when another application supplies malformed data.
    const auto capacity = std::min<std::size_t>(bytes / sizeof(wchar_t), kumihimo::max_text_edit_bytes + 1);
    const auto end = std::find(text, text + capacity, L'\0');
    return end == text + capacity
               ? kumihimo::Result<std::string>{std::nullopt, error("clipboard_bounds",
                                                                   "Clipboard text is oversized or unterminated.")}
               : decode({text, static_cast<std::size_t>(end - text)});
}
inline std::vector<kumihimo::Diagnostic> write(HWND owner, std::string_view text) {
    auto converted = encode(text);
    if (!converted) return std::move(converted.diagnostics);
    // Windows text uses CRLF line breaks; multiple-line notes copy with LF.
    std::wstring lines;
    lines.reserve(converted.value->size());
    for (const auto unit : *converted.value) {
        if (unit == L'\n') lines += L'\r';
        lines += unit;
    }
    *converted.value = std::move(lines);
    const auto bytes = (converted.value->size() + 1) * sizeof(wchar_t);
    Memory memory{GlobalAlloc(GMEM_MOVEABLE, bytes)};
    if (!memory.handle) return error("clipboard_memory", "Cannot allocate clipboard text.");
    {
        Lock locked(memory.handle);
        if (!locked.data) return error("clipboard_memory", "Cannot lock copy memory.");
        std::memcpy(locked.data, converted.value->c_str(), bytes);
    }
    Access access(owner);
    if (!access.opened) return error("clipboard_unavailable", "Cannot open the Windows clipboard.");
    if (!EmptyClipboard() || !SetClipboardData(CF_UNICODETEXT, memory.handle))
        return error("clipboard_write", "Cannot publish Unicode text to the Windows clipboard.");
    memory.handle = nullptr; // Successful SetClipboardData transfers ownership to Windows.
    return {};
}
} // namespace clipboard
inline void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
// A smoke that writes the Windows clipboard runs only in a window station of its own, which has a clipboard of its
// own, so it never replaces what the user copied.
inline void require_private_clipboard() {
    wchar_t name[64]{};
    DWORD bytes = 0;
    check(GetUserObjectInformationW(GetProcessWindowStation(), UOI_NAME, name, sizeof(name), &bytes) != FALSE &&
              std::wstring_view(name) != L"WinSta0",
          "Run --clipboard-smoke through kumihimo_clipboard_exchange, which keeps the user's clipboard out of it");
}

// The starter retains placeholder scalar metrics. GDI supplies readable fixed-cell
// coverage for those scalar IDs, rather than claiming a native shaping/IME service.
class Glyphs final : public kumihimo::GlyphRasterizer {
public:
    // Optional cells per scalar. Two-cell scalars use a CJK-capable face so an
    // application's wide placeholder cells show whole glyphs.
    std::function<unsigned(std::uint32_t)> cells;
    std::uint64_t face_revision(kumihimo::FontId font) const override { return font.value == 0 ? 1 : 0; }
    kumihimo::Result<kumihimo::GlyphBitmap> rasterize(const kumihimo::GlyphRasterRequest& request) override {
        const int size = static_cast<int>(std::lround(request.pixel_size_64 / 64.f));
        const bool wide = cells && cells(request.glyph) == 2;
        const int cell = std::max(1, static_cast<int>(std::ceil(size * .5f)));
        const int width = wide ? cell * 2 : cell;
        const int height = size + 4;
        HDC dc = CreateCompatibleDC(nullptr);
        check(dc != nullptr, "Cannot create glyph DC");
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB};
        void* bits = nullptr;
        HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        const wchar_t* face = !wide ? L"Consolas" : request.glyph >= 0x1f000 ? L"Segoe UI Emoji" : L"MS Gothic";
        HFONT font = CreateFontW(-size, wide ? 0 : cell, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, FIXED_PITCH, face);
        if (!bitmap || !font) {
            if (bitmap) DeleteObject(bitmap);
            if (font) DeleteObject(font);
            DeleteDC(dc);
            throw std::runtime_error("Cannot create glyph resources");
        }
        const auto old_bitmap = SelectObject(dc, bitmap);
        const auto old_font = SelectObject(dc, font);
        PatBlt(dc, 0, 0, width, height, BLACKNESS);
        SetTextColor(dc, RGB(255, 255, 255));
        SetBkMode(dc, TRANSPARENT);
        SetTextAlign(dc, TA_LEFT | TA_BASELINE);
        const int top = static_cast<int>(std::lround(size * .8f));
        wchar_t text[2]{static_cast<wchar_t>(request.glyph), 0};
        int count = 1;
        if (request.glyph > 0xffff) {
            text[0] = static_cast<wchar_t>(0xd800 + ((request.glyph - 0x10000) >> 10));
            text[1] = static_cast<wchar_t>(0xdc00 + ((request.glyph - 0x10000) & 0x3ff));
            count = 2;
        }
        const bool drawn = TextOutW(dc, 0, top, text, count) != FALSE;
        GdiFlush(); // DIB bytes are read only after GDI's batch completes.
        kumihimo::GlyphBitmap result{static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), 0, top,
                                     std::vector<std::uint8_t>(static_cast<std::size_t>(width) * height)};
        const auto* pixels = static_cast<const std::uint8_t*>(bits);
        for (std::size_t i = 0; i < result.coverage.size(); ++i) result.coverage[i] = pixels[i * 4];
        SelectObject(dc, old_font);
        SelectObject(dc, old_bitmap);
        DeleteObject(font);
        DeleteObject(bitmap);
        DeleteDC(dc);
        check(drawn, "Cannot rasterize glyph");
        return {std::move(result), {}};
    }
};

class Window {
public:
    std::function<void(kumihimo::InputEvent, kumihimo::CommandSource)> input;
    std::function<kumihimo::CapturedImage()> capture;
    std::function<std::optional<kumihimo::Rect>()> focused;
    std::function<bool()> editing;
    // Optional: whether the focused editor accepts IME composition; defaults to editing().
    // A numeric field can take committed WM_CHAR text while leaving the IME detached.
    std::function<bool()> ime_editing;
    std::function<void(kumihimo::Size)> resized;
    std::function<bool(kumihimo::Point)> resize_cursor;
    // Optional: whether the point shows the vertical (top/bottom) resize cursor; resize_cursor takes precedence.
    std::function<bool(kumihimo::Point)> vertical_resize_cursor;
    // Optional: whether the point shows the text I-beam; a resize cursor takes precedence.
    std::function<bool(kumihimo::Point)> text_cursor;
    // Optional: whether the presented frame is still changing with host time, checked after each presentation.
    // While it is, a frame timer repaints about every 16 ms; it stops when the application settles or the window
    // is minimized, and the next ordinary paint presents the frame for the time it runs.
    std::function<bool()> animating;
    // Optional: in how many seconds the presented frame changes by itself once, such as a blinking caret, checked
    // after each presentation. One timer repaints then, so the time between costs no frames.
    std::function<std::optional<double>()> changes_in;
    // Optional: called about every 100 ms while the window is open, such as to reload files the host watches; true
    // repaints the window.
    std::function<bool()> poll;
    // Optional: called when a Windows setting changed, such as "Animation effects"; repaints the window.
    std::function<void()> settings_changed;
    // Optional IME composition boundary. Without `composition`, Windows keeps its
    // default composition window and committed text arrives as WM_CHAR. With it,
    // the IME is attached only while editing(); the host hides the default
    // composition window and delivers one normalized UTF-8 session instead.
    enum class ImeKind : std::uint8_t { start, update, commit, cancel };
    struct ImeEvent {
        ImeKind kind = ImeKind::start;
        std::string text;                             // Update preedit or commit result.
        std::size_t caret = 0;                        // UTF-8 byte offset within an update's preedit.
        std::vector<kumihimo::PreeditClause> clauses; // Of an update's preedit, in UTF-8 bytes; empty when unknown.
    };
    std::function<void(ImeEvent)> composition;
    // Logical preedit caret rectangle for the composition window.
    std::function<std::optional<kumihimo::Rect>()> caret;
    // Optional: the logical rectangle the candidate window opens beside, such as the clause being converted;
    // defaults to caret().
    std::function<std::optional<kumihimo::Rect>()> candidate_anchor;
    // Platform IME access; smoke substitutes injected strings without an IME.
    std::function<std::optional<std::wstring>(DWORD)> ime_string; // GCS_COMPSTR or GCS_RESULTSTR.
    std::function<LONG()> ime_cursor;                             // GCS_CURSORPOS in UTF-16 units.
    std::function<std::vector<BYTE>(DWORD)> ime_bytes;            // GCS_COMPCLAUSE or GCS_COMPATTR.
    std::function<void(DWORD)> ime_notify;                        // CPS_COMPLETE or CPS_CANCEL.
    // Last physical client placement of the composition window's caret and of what the candidate window avoids.
    std::optional<RECT> ime_caret, ime_area;
    HWND handle = nullptr;
    unsigned presentations = 0;
    const wchar_t* title = L"Kumihimo Settings - drag boundary: resize, Tab: focus, wheel: scroll";
    kumihimo::Size size{960, 360}; // Initial client size in logical units.

    ~Window() {
        if (handle) DestroyWindow(handle);
    }
    int run(const std::function<void(Window&)>& smoke = {}) {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        WNDCLASSW type{};
        type.lpfnWndProc = procedure;
        type.hInstance = GetModuleHandleW(nullptr);
        type.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        type.lpszClassName = L"KumihimoSettingsStarter";
        check(RegisterClassW(&type) != 0, "Cannot register Settings window");
        const auto style = WS_OVERLAPPEDWINDOW;
        const UINT dpi = GetDpiForSystem();
        RECT bounds{0, 0, MulDiv(static_cast<int>(size.width), dpi, 96),
                    MulDiv(static_cast<int>(size.height), dpi, 96)};
        AdjustWindowRectExForDpi(&bounds, style, FALSE, 0, dpi);
        handle = CreateWindowExW(0, type.lpszClassName, title, style, CW_USEDEFAULT, CW_USEDEFAULT,
                                 bounds.right - bounds.left, bounds.bottom - bounds.top, nullptr, nullptr,
                                 type.hInstance, this);
        check(handle != nullptr, "Cannot create Settings window");
        sync_ime();
        if (poll) SetTimer(handle, poll_timer, 100, nullptr);
        ShowWindow(handle, smoke ? SW_SHOWNOACTIVATE : SW_SHOW);
        UpdateWindow(handle);
        if (smoke && !failure) {
            try {
                smoke(*this);
            } catch (...) {
                failure = std::current_exception();
            }
            SendMessageW(handle, WM_CLOSE, 0, 0);
        }
        MSG message{};
        int result;
        while ((result = GetMessageW(&message, nullptr, 0, 0)) > 0) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        check(result >= 0, "Settings message loop failed");
        if (failure) std::rethrow_exception(failure);
        return 0;
    }
    // Smoke uses the same window procedure and mapping as physical messages.
    void message(UINT type, WPARAM w = 0, LPARAM l = 0) {
        SendMessageW(handle, type, w, l);
        if (failure) std::rethrow_exception(failure);
        UpdateWindow(handle);
        if (failure) std::rethrow_exception(failure);
    }
    // A key with Control held, for a smoke; the thread's keyboard state returns to what it was.
    void control(WPARAM key, LPARAM flags = 1) {
        BYTE original[256]{}, modified[256]{};
        check(GetKeyboardState(original) != FALSE, "Cannot read smoke keyboard state");
        std::copy(std::begin(original), std::end(original), std::begin(modified));
        modified[VK_CONTROL] = 0x80;
        check(SetKeyboardState(modified) != FALSE, "Cannot inject smoke Control key");
        try {
            message(WM_KEYDOWN, key, flags);
        } catch (...) {
            SetKeyboardState(original);
            throw;
        }
        check(SetKeyboardState(original) != FALSE, "Cannot restore smoke keyboard state");
    }
    // From any thread while the window is open: calls `poll` soon instead of at its next interval.
    void wake() const { PostMessageW(handle, WM_TIMER, poll_timer, 0); }
    bool composing() const { return ime_session; }
    bool ime_attached() const { return ime_associated; }
    // Strict UTF-16 to UTF-8; malformed surrogates fail.
    static std::optional<std::string> utf8(std::wstring_view text) {
        if (text.empty()) return std::string{};
        const int size = static_cast<int>(text.size());
        const int bytes =
            WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), size, nullptr, 0, nullptr, nullptr);
        if (bytes <= 0) return std::nullopt;
        std::string result(static_cast<std::size_t>(bytes), '\0');
        if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), size, result.data(), bytes, nullptr,
                                nullptr) != bytes)
            return std::nullopt;
        return result;
    }
    // The clauses of a preedit from GCS_COMPCLAUSE, ascending UTF-16 offsets from 0 to its end, and GCS_COMPATTR, an
    // attribute for each UTF-16 unit. None when the IME gave something else or divides a character.
    static std::vector<kumihimo::PreeditClause>
    preedit_clauses(std::wstring_view preedit, std::span<const BYTE> offsets, std::span<const BYTE> attributes) {
        std::vector<DWORD> at(offsets.size() / sizeof(DWORD));
        if (!at.empty()) std::memcpy(at.data(), offsets.data(), at.size() * sizeof(DWORD));
        if (at.size() < 2 || at.front() != 0 || at.back() != preedit.size() || attributes.size() != preedit.size())
            return {};
        std::vector<kumihimo::PreeditClause> clauses;
        std::size_t begin = 0;
        bool targeted = false;
        for (std::size_t i = 0; i + 1 < at.size(); ++i) {
            if (at[i + 1] <= at[i] || at[i + 1] > preedit.size()) return {};
            const auto text = utf8(preedit.substr(at[i], at[i + 1] - at[i]));
            if (!text) return {};
            const auto attribute = attributes[at[i]];
            const bool target =
                !targeted && (attribute == ATTR_TARGET_CONVERTED || attribute == ATTR_TARGET_NOTCONVERTED);
            targeted = targeted || target;
            clauses.push_back({begin, begin + text->size(), target});
            begin += text->size();
        }
        return clauses;
    }
    POINT physical(kumihimo::Point point) const {
        const auto view = mapping();
        return {static_cast<LONG>(std::lround(view.x + point.x * view.scale)),
                static_cast<LONG>(std::lround(view.y + point.y * view.scale))};
    }

private:
    struct Mapping {
        float x, y, scale;
    };
    std::exception_ptr failure;
    wchar_t high_surrogate = 0;
    bool ime_session = false;   // Between an accepted WM_IME_STARTCOMPOSITION and its end.
    bool ime_open = false;      // A start was delivered without its commit/cancel.
    bool ime_associated = true; // The window's default input context is attached.
    Mapping mapping() const {
        const float scale = static_cast<float>(GetDpiForWindow(handle)) / 96;
        return {0, 0, scale};
    }
    kumihimo::Point logical(POINT point) const {
        const auto view = mapping();
        return {(point.x - view.x) / view.scale, (point.y - view.y) / view.scale};
    }
    static kumihimo::Modifiers modifiers() {
        return {.shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0,
                .control = (GetKeyState(VK_CONTROL) & 0x8000) != 0,
                .alt = (GetKeyState(VK_MENU) & 0x8000) != 0,
                .super = (GetKeyState(VK_LWIN) & 0x8000) != 0 || (GetKeyState(VK_RWIN) & 0x8000) != 0};
    }
    template<class T> void send(T event, kumihimo::CommandSource source = kumihimo::CommandSource::keyboard) {
        input(
            {std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()),
             std::move(event)},
            source);
        InvalidateRect(handle, nullptr, FALSE);
        sync_ime();
    }
    std::optional<std::wstring> read_ime(DWORD kind) {
        if (ime_string) return ime_string(kind);
        const HIMC context = ImmGetContext(handle);
        if (!context) return std::nullopt;
        std::optional<std::wstring> result;
        const LONG bytes = ImmGetCompositionStringW(context, kind, nullptr, 0);
        if (bytes >= 0) {
            std::wstring text(static_cast<std::size_t>(bytes) / sizeof(wchar_t), L'\0');
            if (bytes == 0 || ImmGetCompositionStringW(context, kind, text.data(), bytes) == bytes)
                result = std::move(text);
        }
        ImmReleaseContext(handle, context);
        return result;
    }
    LONG read_cursor() {
        if (ime_cursor) return ime_cursor();
        const HIMC context = ImmGetContext(handle);
        if (!context) return 0;
        const LONG cursor = ImmGetCompositionStringW(context, GCS_CURSORPOS, nullptr, 0);
        ImmReleaseContext(handle, context);
        return std::max<LONG>(0, cursor & 0xffff);
    }
    std::vector<BYTE> read_bytes(DWORD kind) {
        if (ime_bytes) return ime_bytes(kind);
        if (ime_string) return {}; // Injected strings come without clauses.
        const HIMC context = ImmGetContext(handle);
        if (!context) return {};
        const LONG size = ImmGetCompositionStringW(context, kind, nullptr, 0);
        std::vector<BYTE> result(static_cast<std::size_t>(std::max<LONG>(0, size)));
        if (size > 0 && ImmGetCompositionStringW(context, kind, result.data(), static_cast<DWORD>(size)) != size)
            result.clear();
        ImmReleaseContext(handle, context);
        return result;
    }
    void notify_ime(DWORD action) {
        if (ime_notify) return ime_notify(action);
        if (const HIMC context = ImmGetContext(handle)) {
            ImmNotifyIME(context, NI_COMPOSITIONSTR, action, 0);
            ImmReleaseContext(handle, context);
        }
    }
    void deliver(ImeEvent event) {
        if (event.kind == ImeKind::start) ime_open = true;
        if (event.kind == ImeKind::commit || event.kind == ImeKind::cancel) ime_open = false;
        composition(std::move(event));
        InvalidateRect(handle, nullptr, FALSE);
    }
    // End the platform session and tell the application once; never commits preedit.
    void abandon_ime() {
        if (!ime_session) return;
        ime_session = false;
        if (ime_open) deliver({ImeKind::cancel});
        notify_ime(CPS_CANCEL);
    }
    // Attach the IME only to the focused editor and end a session whose editor lost focus.
    void sync_ime() {
        if (!composition || !handle) return;
        const bool wanted = ime_editing ? ime_editing() : editing();
        if (!wanted) abandon_ime();
        if (wanted != ime_associated) {
            ImmAssociateContextEx(handle, nullptr, wanted ? IACE_DEFAULT : 0);
            ime_associated = wanted;
        }
    }
    RECT physical_area(kumihimo::Rect rect) const {
        const auto a = physical(rect.origin);
        const auto b = physical({rect.origin.x + rect.size.width, rect.origin.y + rect.size.height});
        return {a.x, a.y, b.x, b.y};
    }
    // Puts the IME's windows where the preedit is now. Every paint asks, since scrolling, a new size or another DPI
    // moves it; the platform is told when it moved, or when `again`, as an opening candidate window needs it.
    void place_ime(bool again) {
        if (!caret) return;
        const auto at = caret();
        if (!at) return;
        const auto beside = candidate_anchor ? candidate_anchor() : at;
        const RECT shown = physical_area(*at), area = physical_area(beside ? *beside : *at);
        if (!again && ime_caret && ime_area && EqualRect(&*ime_caret, &shown) && EqualRect(&*ime_area, &area)) return;
        ime_caret = shown;
        ime_area = area;
        const HIMC context = ImmGetContext(handle);
        if (!context) return;
        COMPOSITIONFORM form{CFS_POINT, {shown.left, shown.top}, {}};
        ImmSetCompositionWindow(context, &form);
        CANDIDATEFORM candidate{0, CFS_EXCLUDE, {area.left, area.bottom}, area};
        ImmSetCandidateWindow(context, &candidate);
        ImmReleaseContext(handle, context);
    }
    void compose(LPARAM flags) {
        if (flags & GCS_RESULTSTR) {
            const auto result = read_ime(GCS_RESULTSTR);
            const auto text = result ? utf8(*result) : std::nullopt;
            if (!ime_open) deliver({ImeKind::start});
            // Malformed platform UTF-16 cancels rather than committing altered bytes.
            deliver(text ? ImeEvent{ImeKind::commit, *text} : ImeEvent{ImeKind::cancel});
        }
        if (flags & GCS_COMPSTR) {
            const auto preedit = read_ime(GCS_COMPSTR);
            const auto text = preedit ? utf8(*preedit) : std::nullopt;
            if (text && (ime_open || !text->empty())) {
                auto cursor = std::min<std::size_t>(static_cast<std::size_t>(read_cursor()), preedit->size());
                if (cursor > 0 && cursor < preedit->size() && (*preedit)[cursor] >= 0xdc00 &&
                    (*preedit)[cursor] <= 0xdfff)
                    --cursor; // Never split a supplementary character.
                const auto offset = utf8(std::wstring_view(*preedit).substr(0, cursor));
                if (!ime_open) deliver({ImeKind::start});
                deliver({ImeKind::update, *text, offset ? offset->size() : text->size(),
                         preedit_clauses(*preedit, read_bytes(GCS_COMPCLAUSE), read_bytes(GCS_COMPATTR))});
            } else if (!text && ime_open) {
                deliver({ImeKind::cancel});
            }
        } else if (!(flags & GCS_RESULTSTR) && ime_open) {
            deliver({ImeKind::update}); // The IME cleared its composition string.
        }
        sync_ime();
        if (ime_session) place_ime(true);
    }
    void cancel_pointer() {
        high_surrogate = 0;
        send(kumihimo::PointerCancel{{1}}, kumihimo::CommandSource::pointer);
        if (GetCapture() == handle) ReleaseCapture();
    }
    void character(wchar_t unit) {
        if (unit >= 0xd800 && unit <= 0xdbff) {
            high_surrogate = unit;
            return;
        }
        wchar_t text[2]{unit, 0};
        int count = 1;
        if (unit >= 0xdc00 && unit <= 0xdfff) {
            if (!high_surrogate) return;
            text[0] = high_surrogate;
            text[1] = unit;
            count = 2;
        }
        high_surrogate = 0;
        if (unit < 0x20 || unit == 0x7f || ime_session || !editing()) return;
        const auto mods = modifiers();
        if ((mods.control || mods.alt || mods.super) && !(mods.control && mods.alt && !mods.super)) return;
        std::string utf8(8, '\0');
        const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, count, utf8.data(),
                                              static_cast<int>(utf8.size()), nullptr, nullptr);
        if (bytes > 0) {
            utf8.resize(bytes);
            send(kumihimo::TextInput{std::move(utf8)});
        }
    }
    // The punctuation key that types this character without modifiers in the active layout, numeric pad included.
    static std::optional<kumihimo::Key> punctuation(WPARAM key) {
        switch (MapVirtualKeyW(static_cast<UINT>(key), MAPVK_VK_TO_CHAR) & 0x7fffffffu) { // The top bit: a dead key.
            case '-':
                return kumihimo::Key::minus;
            case '=':
                return kumihimo::Key::equal;
            case '+':
                return kumihimo::Key::plus;
            case ',':
                return kumihimo::Key::comma;
            case '.':
                return kumihimo::Key::period;
            case '/':
                return kumihimo::Key::slash;
            case '\\':
                return kumihimo::Key::backslash;
            case ';':
                return kumihimo::Key::semicolon;
            case '\'':
                return kumihimo::Key::apostrophe;
            case '`':
                return kumihimo::Key::grave;
            case '[':
                return kumihimo::Key::left_bracket;
            case ']':
                return kumihimo::Key::right_bracket;
            default:
                return std::nullopt;
        }
    }
    bool keyboard(WPARAM key, LPARAM flags) {
        if (ime_session) return false; // The IME owns keys until its session ends.
        const auto mods = modifiers();
        const bool repeat = (flags & (LPARAM{1} << 30)) != 0;
        if (!mods.control && !mods.alt && !mods.super) {
            if (key == VK_TAB) {
                high_surrogate = 0;
                if (mods.shift)
                    send(kumihimo::FocusPrevious{});
                else
                    send(kumihimo::FocusNext{});
                return true;
            }
            if ((key == VK_RETURN || key == VK_SPACE) && !mods.shift && !editing()) {
                if (!repeat) send(kumihimo::Activate{});
                return true;
            }
        }
        std::optional<kumihimo::Key> mapped;
        switch (key) {
            case 'A':
                mapped = kumihimo::Key::a;
                break;
            case 'C':
                mapped = kumihimo::Key::c;
                break;
            case 'F':
                mapped = kumihimo::Key::f;
                break;
            case 'P':
                mapped = kumihimo::Key::p;
                break;
            case 'V':
                mapped = kumihimo::Key::v;
                break;
            case 'X':
                mapped = kumihimo::Key::x;
                break;
            case 'Y':
                mapped = kumihimo::Key::y;
                break;
            case 'Z':
                mapped = kumihimo::Key::z;
                break;
            case VK_LEFT:
                mapped = kumihimo::Key::left;
                break;
            case VK_RIGHT:
                mapped = kumihimo::Key::right;
                break;
            case VK_UP:
                mapped = kumihimo::Key::up;
                break;
            case VK_DOWN:
                mapped = kumihimo::Key::down;
                break;
            case VK_HOME:
                mapped = kumihimo::Key::home;
                break;
            case VK_END:
                mapped = kumihimo::Key::end;
                break;
            case VK_BACK:
                mapped = kumihimo::Key::backspace;
                break;
            case VK_DELETE:
                mapped = kumihimo::Key::delete_key;
                break;
            case VK_ESCAPE:
                mapped = kumihimo::Key::escape;
                break;
            case VK_RETURN: // Unshifted Return outside an editor became Activate above.
                mapped = kumihimo::Key::enter;
                break;
            case VK_SPACE: // Control+Space and Shift+Space outside an editor; editors keep the character.
                if (!editing() && (mods.control || mods.shift)) mapped = kumihimo::Key::space;
                break;
            case VK_F1:
                mapped = kumihimo::Key::f1;
                break;
            case VK_F10:
                mapped = kumihimo::Key::f10;
                break;
            default:
                mapped = punctuation(key);
                break;
        }
        if (!mapped) return false;
        send(kumihimo::KeyDown{*mapped, mods, repeat});
        return true;
    }
    static constexpr UINT_PTR frame_timer = 1;
    static constexpr UINT_PTR poll_timer = 2;
    static constexpr UINT_PTR change_timer = 3;
    bool changing() const { return animating && animating() && !IsIconic(handle); }
    void schedule_frame() {
        if (changing())
            SetTimer(handle, frame_timer, 16, nullptr);
        else
            KillTimer(handle, frame_timer);
        const auto wait = changes_in && !IsIconic(handle) ? changes_in() : std::nullopt;
        if (wait)
            SetTimer(handle, change_timer, static_cast<UINT>(std::clamp(std::ceil(*wait * 1000), 1., 60'000.)),
                     nullptr);
        else
            KillTimer(handle, change_timer);
    }
    void paint() {
        PAINTSTRUCT state{};
        const auto dc = BeginPaint(handle, &state);
        try {
            auto image = capture();
            // Capture RGB contains the linear source-over result on transparent
            // black, encoded as sRGB. Composite white in linear light, then use BGRX.
            for (std::size_t i = 0; i < image.pixels.size(); i += 4) {
                const unsigned alpha = image.pixels[i + 3];
                if (alpha < 255)
                    for (unsigned c = 0; c < 3; ++c) {
                        const double value = image.pixels[i + c] / 255.0;
                        const double linear = value <= .04045 ? value / 12.92 : std::pow((value + .055) / 1.055, 2.4);
                        const double opaque = std::min(1.0, linear + (255 - alpha) / 255.0);
                        const double encoded =
                            opaque <= .0031308 ? opaque * 12.92 : 1.055 * std::pow(opaque, 1 / 2.4) - .055;
                        image.pixels[i + c] = static_cast<std::uint8_t>(std::lround(encoded * 255));
                    }
                std::swap(image.pixels[i], image.pixels[i + 2]);
            }
            RECT client{};
            GetClientRect(handle, &client);
            FillRect(dc, &client, reinterpret_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
            BITMAPINFO info{};
            info.bmiHeader = {sizeof(BITMAPINFOHEADER),
                              static_cast<LONG>(image.extent.width),
                              -static_cast<LONG>(image.extent.height),
                              1,
                              32,
                              BI_RGB};
            const auto view = mapping();
            SetStretchBltMode(dc, COLORONCOLOR);
            const auto rows =
                StretchDIBits(dc, static_cast<int>(std::lround(view.x)), static_cast<int>(std::lround(view.y)),
                              static_cast<int>(std::lround(image.extent.width * view.scale)),
                              static_cast<int>(std::lround(image.extent.height * view.scale)), 0, 0, image.extent.width,
                              image.extent.height, image.pixels.data(), &info, DIB_RGB_COLORS, SRCCOPY);
            check(rows != 0 && rows != GDI_ERROR, "Cannot present Settings frame");
            if (const auto rect = focused()) {
                const auto a = physical(rect->origin);
                const auto b = physical({rect->origin.x + rect->size.width, rect->origin.y + rect->size.height});
                RECT ring{a.x, a.y, b.x, b.y};
                DrawFocusRect(dc, &ring);
            }
            ++presentations;
            schedule_frame();
            if (ime_session) place_ime(false);
        } catch (...) {
            EndPaint(handle, &state);
            throw;
        }
        EndPaint(handle, &state);
    }
    LRESULT dispatch(UINT type, WPARAM w, LPARAM l) {
        switch (type) {
            case WM_SETCURSOR: {
                if (LOWORD(l) != HTCLIENT) break;
                POINT point{};
                GetCursorPos(&point);
                ScreenToClient(handle, &point);
                const auto at = logical(point);
                const int cursor = resize_cursor(at)                                      ? 32644
                                   : vertical_resize_cursor && vertical_resize_cursor(at) ? 32645
                                   : text_cursor && text_cursor(at)                       ? 32513
                                                                                          : 32512;
                SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(cursor)));
                return TRUE;
            }
            case WM_PAINT:
                paint();
                return 0;
            case WM_ERASEBKGND:
                return 1;
            case WM_MOUSEMOVE:
                send(kumihimo::PointerMove{{1}, logical({GET_X_LPARAM(l), GET_Y_LPARAM(l)}), modifiers()},
                     kumihimo::CommandSource::pointer);
                return 0;
            case WM_LBUTTONDOWN:
            case WM_RBUTTONDOWN:
                // Ask the IME to finish first; its result commits before the press can move focus.
                if (ime_session) notify_ime(CPS_COMPLETE);
                high_surrogate = 0;
                SetFocus(handle);
                SetCapture(handle);
                send(kumihimo::PointerDown{{1},
                                           logical({GET_X_LPARAM(l), GET_Y_LPARAM(l)}),
                                           type == WM_LBUTTONDOWN ? kumihimo::PointerButton::primary
                                                                  : kumihimo::PointerButton::secondary,
                                           modifiers()},
                     kumihimo::CommandSource::pointer);
                return 0;
            case WM_LBUTTONUP:
            case WM_RBUTTONUP:
                send(kumihimo::PointerUp{{1},
                                         logical({GET_X_LPARAM(l), GET_Y_LPARAM(l)}),
                                         type == WM_LBUTTONUP ? kumihimo::PointerButton::primary
                                                              : kumihimo::PointerButton::secondary,
                                         modifiers()},
                     kumihimo::CommandSource::pointer);
                if ((w & (MK_LBUTTON | MK_RBUTTON)) == 0 && GetCapture() == handle) ReleaseCapture();
                return 0;
            case WM_MOUSEWHEEL:
            case WM_MOUSEHWHEEL: {
                POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                ScreenToClient(handle, &point);
                const float delta = static_cast<float>(GET_WHEEL_DELTA_WPARAM(w)) / WHEEL_DELTA * 48;
                send(kumihimo::Scroll{logical(point),
                                      type == WM_MOUSEWHEEL ? kumihimo::Point{0, -delta} : kumihimo::Point{delta, 0},
                                      modifiers()},
                     kumihimo::CommandSource::pointer);
                return 0;
            }
            case WM_KEYDOWN:
                if (keyboard(w, l)) return 0;
                break;
            case WM_SYSKEYDOWN:
                if (w == VK_F10 && keyboard(w, l)) return 0;
                break;
            case WM_CHAR:
                character(static_cast<wchar_t>(w));
                return 0;
            case WM_IME_SETCONTEXT:
                if (composition && w) l &= ~static_cast<LPARAM>(ISC_SHOWUICOMPOSITIONWINDOW);
                break;
            case WM_IME_STARTCOMPOSITION:
                if (!composition || !(ime_editing ? ime_editing() : editing())) break;
                ime_session = true;
                ime_open = false;
                place_ime(true);
                return 0;
            case WM_IME_COMPOSITION:
                if (!ime_session) break;
                compose(l);
                return 0;
            case WM_IME_ENDCOMPOSITION:
                if (!ime_session) break;
                ime_session = false;
                if (ime_open) deliver({ImeKind::cancel});
                return 0;
            case WM_IME_NOTIFY:
                if (ime_session && w == IMN_OPENCANDIDATE) place_ime(true);
                break;
            case WM_IME_CHAR:
                if (ime_session) return 0;
                break;
            case WM_CAPTURECHANGED:
                send(kumihimo::PointerCancel{{1}}, kumihimo::CommandSource::pointer);
                return 0;
            case WM_KILLFOCUS:
                abandon_ime();
                cancel_pointer();
                return 0;
            case WM_CANCELMODE:
                cancel_pointer();
                return 0;
            case WM_SIZE: {
                cancel_pointer();
                RECT client{};
                GetClientRect(handle, &client);
                if (client.right > 0 && client.bottom > 0) {
                    const auto scale = mapping().scale;
                    resized({client.right / scale, client.bottom / scale});
                }
                InvalidateRect(handle, nullptr, FALSE);
                return 0;
            }
            case WM_DPICHANGED: {
                const auto* rect = reinterpret_cast<const RECT*>(l);
                SetWindowPos(handle, nullptr, rect->left, rect->top, rect->right - rect->left, rect->bottom - rect->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
                return 0;
            }
            case WM_SETTINGCHANGE:
                if (settings_changed) {
                    settings_changed();
                    InvalidateRect(handle, nullptr, FALSE);
                }
                break;
            case WM_TIMER:
                if (w == poll_timer) {
                    if (poll && poll()) InvalidateRect(handle, nullptr, FALSE);
                    return 0;
                }
                if (w == change_timer) {
                    KillTimer(handle, change_timer);
                    InvalidateRect(handle, nullptr, FALSE);
                    return 0;
                }
                if (w != frame_timer) break;
                if (changing())
                    InvalidateRect(handle, nullptr, FALSE);
                else
                    KillTimer(handle, frame_timer);
                return 0;
            case WM_CLOSE:
                DestroyWindow(handle);
                return 0;
            case WM_DESTROY:
                PostQuitMessage(0);
                return 0;
            case WM_NCDESTROY: {
                const auto window = handle;
                SetWindowLongPtrW(window, GWLP_USERDATA, 0);
                handle = nullptr;
                return DefWindowProcW(window, type, w, l);
            }
        }
        return DefWindowProcW(handle, type, w, l);
    }
    static LRESULT CALLBACK procedure(HWND window, UINT type, WPARAM w, LPARAM l) noexcept {
        auto* self = reinterpret_cast<Window*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (type == WM_NCCREATE) {
            self = static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            self->handle = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(window, type, w, l);
        try {
            return self->dispatch(type, w, l);
        } catch (...) {
            if (!self->failure) self->failure = std::current_exception();
            PostMessageW(window, WM_CLOSE, 0, 0);
            return 0;
        }
    }
};
} // namespace settings_native
