#pragma once

// Application-owned Win32 file chooser and file check. No platform types enter core APIs: Kumihimo describes
// the chooser with a FileDialogRequest, and this host opens the Common Item Dialog and reads the disk.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shobjidl.h>
#include <kumihimo/ui/authoring.hpp>
#include "../settings-starter/native_win32.hpp"
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace inspector_file_dialog {
inline std::vector<kumihimo::Diagnostic> error(std::string code, std::string message) {
    return {{std::move(code), kumihimo::Severity::error, "/file_dialog", std::move(message)}};
}
// Owns one COM reference.
template<class T> struct Com {
    T* pointer = nullptr;
    ~Com() {
        if (pointer) pointer->Release();
    }
    Com() = default;
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    T* operator->() const { return pointer; }
    T** put() { return &pointer; }
};
// The chooser needs a single-threaded apartment on the calling thread for the duration of the call.
struct Apartment {
    HRESULT result;
    Apartment() : result(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)) {}
    ~Apartment() {
        if (SUCCEEDED(result)) CoUninitialize();
    }
    Apartment(const Apartment&) = delete;
    Apartment& operator=(const Apartment&) = delete;
};
inline std::filesystem::path path(std::string_view utf8) {
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}
// Whether a UTF-8 path names an existing regular file; errors count as missing.
inline bool exists(std::string_view utf8) {
    std::error_code ignored;
    return !utf8.empty() && std::filesystem::is_regular_file(path(utf8), ignored);
}
// Opens the chooser the request describes, owned by `owner` and modal to it. Returns the chosen file system
// path as UTF-8, nullopt when the person cancels, or diagnostics when the chooser cannot open.
inline kumihimo::Result<std::optional<std::string>> choose(HWND owner,
                                                           const kumihimo::authoring::FileDialogRequest& request) {
    using Mode = kumihimo::authoring::FileDialogMode;
    const auto& options = request.options;
    Apartment apartment;
    if (FAILED(apartment.result))
        return {std::nullopt, error("file_dialog_com", "Cannot initialize COM for the file chooser.")};
    Com<IFileDialog> dialog;
    const auto created =
        options.mode == Mode::save_file
            ? CoCreateInstance(__uuidof(FileSaveDialog), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(dialog.put()))
            : CoCreateInstance(__uuidof(FileOpenDialog), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(dialog.put()));
    if (FAILED(created)) return {std::nullopt, error("file_dialog_create", "Cannot create the file chooser.")};
    FILEOPENDIALOGOPTIONS flags = 0;
    if (FAILED(dialog->GetOptions(&flags)))
        return {std::nullopt, error("file_dialog_options", "Cannot read the file chooser options.")};
    flags |= FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR;
    flags |= options.mode == Mode::choose_folder ? FOS_PICKFOLDERS | FOS_PATHMUSTEXIST
             : options.mode == Mode::open_file   ? FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST
                                                 : FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST;
    if (FAILED(dialog->SetOptions(flags)))
        return {std::nullopt, error("file_dialog_options", "Cannot set the file chooser options.")};
    if (!options.title.empty())
        if (auto title = settings_native::clipboard::encode(options.title)) dialog->SetTitle(title.value->c_str());
    // Filter names and "*.png;*.jpg" patterns; the specs point into these strings.
    std::vector<std::wstring> names, patterns;
    for (const auto& filter : options.filters) {
        auto name = settings_native::clipboard::encode(filter.label);
        if (!name) return {std::nullopt, std::move(name.diagnostics)};
        std::string pattern;
        for (const auto& extension : filter.extensions) pattern += (pattern.empty() ? "*." : ";*.") + extension;
        auto wide = settings_native::clipboard::encode(pattern.empty() ? "*.*" : pattern);
        if (!wide) return {std::nullopt, std::move(wide.diagnostics)};
        names.push_back(std::move(*name.value));
        patterns.push_back(std::move(*wide.value));
    }
    std::vector<COMDLG_FILTERSPEC> specs;
    for (std::size_t i = 0; i < names.size(); ++i) specs.push_back({names[i].c_str(), patterns[i].c_str()});
    if (!specs.empty() && FAILED(dialog->SetFileTypes(static_cast<UINT>(specs.size()), specs.data())))
        return {std::nullopt, error("file_dialog_options", "Cannot set the file chooser's file types.")};
    // Start beside the current path: in its folder with its name, or in the folder itself when choosing one.
    // A relative path is resolved against the working directory; a path that does not resolve is ignored.
    if (!request.initial_path.empty()) {
        std::error_code ignored;
        const auto initial = std::filesystem::absolute(path(request.initial_path), ignored);
        const auto folder = options.mode == Mode::choose_folder ? initial : initial.parent_path();
        Com<IShellItem> item;
        if (!ignored && SUCCEEDED(SHCreateItemFromParsingName(folder.c_str(), nullptr, IID_PPV_ARGS(item.put()))))
            dialog->SetFolder(item.pointer);
        if (options.mode != Mode::choose_folder && initial.has_filename())
            dialog->SetFileName(initial.filename().c_str());
    }
    const auto shown = dialog->Show(owner);
    if (shown == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {std::optional<std::string>{}, {}};
    if (FAILED(shown)) return {std::nullopt, error("file_dialog_show", "The file chooser could not open.")};
    Com<IShellItem> result;
    if (FAILED(dialog->GetResult(result.put())))
        return {std::nullopt, error("file_dialog_result", "The file chooser returned no item.")};
    PWSTR chosen = nullptr;
    if (FAILED(result->GetDisplayName(SIGDN_FILESYSPATH, &chosen)) || !chosen)
        return {std::nullopt, error("file_dialog_result", "The chosen item has no file system path.")};
    auto text = settings_native::clipboard::decode(chosen);
    CoTaskMemFree(chosen);
    if (!text) return {std::nullopt, std::move(text.diagnostics)};
    return {std::optional<std::string>(std::move(*text.value)), {}};
}
} // namespace inspector_file_dialog
