// Exchanges text with a window of another process through the Windows clipboard: copies a text, runs
// `<application> --clipboard-smoke`, which pastes it, adds "!" and copies the whole, and reads that back.
// Both run in a window station other than the user's. Each station has a clipboard of its own, so what the user copied
// stays, and no desktop session is needed.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(std::string(message) + " (Windows error " + std::to_string(GetLastError()) + ")");
}
void copy(HWND owner, std::wstring_view text) {
    const auto memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, (text.size() + 1) * sizeof(wchar_t));
    check(memory != nullptr, "Cannot allocate the copied text");
    std::memcpy(GlobalLock(memory), text.data(), text.size() * sizeof(wchar_t));
    GlobalUnlock(memory);
    check(OpenClipboard(owner) && EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory), "Cannot copy a text");
    CloseClipboard();
}
std::wstring pasted(HWND owner) {
    check(OpenClipboard(owner) != FALSE, "Cannot open the clipboard");
    const auto memory = GetClipboardData(CF_UNICODETEXT);
    check(memory != nullptr, "The application copied no text");
    const std::wstring text = static_cast<const wchar_t*>(GlobalLock(memory));
    GlobalUnlock(memory);
    CloseClipboard();
    return text;
}
std::wstring wide(const char* argument) {
    std::wstring text(MultiByteToWideChar(CP_ACP, 0, argument, -1, nullptr, 0), L'\0');
    MultiByteToWideChar(CP_ACP, 0, argument, -1, text.data(), static_cast<int>(text.size()));
    text.pop_back();
    return text;
}
int run(std::string_view kind, const char* application) {
    // Windows gives the processes of one logon the same unnamed station, so one check at a time uses its clipboard.
    const auto turn = CreateMutexW(nullptr, FALSE, L"Local\\kumihimo_clipboard_exchange");
    check(turn != nullptr, "Cannot make the check's lock");
    const auto waited = WaitForSingleObject(turn, 50'000); // Released when this process ends.
    if (waited != WAIT_OBJECT_0 && waited != WAIT_ABANDONED) throw std::runtime_error("Another check did not end");
    const auto station = CreateWindowStationW(nullptr, 0, WINSTA_ALL_ACCESS, nullptr);
    check(station != nullptr && SetProcessWindowStation(station), "Cannot open another window station");
    const auto desktop = CreateDesktopW(L"clipboard", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    check(desktop != nullptr && SetThreadDesktop(desktop), "Cannot make a desktop");
    wchar_t name[256]{};
    DWORD bytes = 0;
    check(GetUserObjectInformationW(station, UOI_NAME, name, sizeof(name), &bytes) != FALSE &&
              std::wstring_view(name) != L"WinSta0",
          "The window station must not be the user's");
    const auto owner = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    check(owner != nullptr, "Cannot make the clipboard's owner");

    // Japanese, an emoji outside the first plane and, for a multiple-line field, a Windows line break.
    const std::wstring text =
        kind == "lines" ? L"\x4e00\x884c\x76ee\r\n\x65e5\x672c\xd83d\xde00" : L"\x65e5\x672c\xd83d\xde00";
    copy(owner, text);

    auto place = std::wstring(name) + L"\\clipboard";
    auto command = L"\"" + wide(application) + L"\" --clipboard-smoke";
    STARTUPINFOW startup{sizeof(startup)};
    startup.lpDesktop = place.data();
    PROCESS_INFORMATION process{};
    check(CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup, &process) !=
              FALSE,
          "Cannot start the application");
    CloseHandle(process.hThread);
    DWORD status = 1;
    if (WaitForSingleObject(process.hProcess, 45'000) != WAIT_OBJECT_0) TerminateProcess(process.hProcess, 1);
    WaitForSingleObject(process.hProcess, 5'000);
    GetExitCodeProcess(process.hProcess, &status);
    CloseHandle(process.hProcess);
    if (status != 0) throw std::runtime_error("The application failed with status " + std::to_string(status));

    const auto expected = (kind == "lines" ? L"" : L"Ada") + text + L"!";
    if (pasted(owner) != expected) throw std::runtime_error("The application copied another text");
    DestroyWindow(owner);
    std::cout << "Clipboard exchange with another process passed.\n";
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 3) throw std::runtime_error("Usage: kumihimo_clipboard_exchange <line | lines> <application>");
        return run(argv[1], argv[2]);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
