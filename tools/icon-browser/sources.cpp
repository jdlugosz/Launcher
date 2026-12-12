// Launcher (Icon Browser) - tools/icon-browser/sources.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include "launcher/windows_pch.hpp"

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
import jmd.dialog;
#include "launcher/seenthemall.hh"
#endif

#include "sources.hpp"

#include "icon-browser-resource.h"
#include "../drop-target/entry.hpp"

namespace launcher::browser {
namespace {

using std::filesystem::path;

std::wstring read_field(HWND dialog, int id)
{
    const auto field = GetDlgItem(dialog, id);
    std::wstring text(static_cast<std::size_t>(GetWindowTextLengthW(field)) + 1, L'\0');
    text.resize(GetWindowTextW(field, text.data(), static_cast<int>(text.size())));
    const auto first = text.find_first_not_of(L" \t");
    return first == text.npos ? std::wstring{} : text.substr(first, text.find_last_not_of(L" \t") - first + 1);
}

struct SourceEdit final {
    std::span<const Source> sources;
    std::size_t selected;
    std::optional<Source> result;
    HWND active_dialog{};

    bool save(HWND dialog)
    {
        const auto& previous = sources[selected];
        auto label = read_field(dialog, IDC_SOURCE_NAME);
        const auto address = read_field(dialog, IDC_SOURCE_LOCATION);
        auto changed = address == previous.location.native() ? std::optional(previous) : source_from_address(address);
        if (!changed) {
            SetDlgItemTextW(dialog, IDC_SOURCE_ERROR, L"Enter an existing file, folder, or Windows Shell address.");
            SetFocus(GetDlgItem(dialog, IDC_SOURCE_LOCATION));
            return false;
        }
        for (std::size_t index = 0; index < sources.size(); ++index) {
            if (index != selected && same_source_location(sources[index], *changed)) {
                SetDlgItemTextW(dialog, IDC_SOURCE_ERROR, L"This location is already in Sources.");
                SetFocus(GetDlgItem(dialog, IDC_SOURCE_LOCATION));
                return false;
            }
        }
        if (!label.empty()) { changed->label = std::move(label); }
        result = std::move(changed);
        return true;
    }
};

INT_PTR CALLBACK edit_proc(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_INITDIALOG) {
        auto& edit = *reinterpret_cast<SourceEdit*>(lparam);
        SetWindowLongPtrW(dialog, DWLP_USER, lparam);
        edit.active_dialog = dialog;
        const auto& source = edit.sources[edit.selected];
        SetDlgItemTextW(dialog, IDC_SOURCE_NAME, source.label.c_str());
        SetDlgItemTextW(dialog, IDC_SOURCE_LOCATION, source.location.c_str());
        return TRUE;
    }
    if (message == WM_NCDESTROY) {
        if (auto* edit = reinterpret_cast<SourceEdit*>(GetWindowLongPtrW(dialog, DWLP_USER))) {
            edit->active_dialog = nullptr;
        }
        return FALSE;
    }
    if (message != WM_COMMAND) { return FALSE; }
    if (LOWORD(wparam) == IDCANCEL) {
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    }
    if (LOWORD(wparam) != IDOK) { return FALSE; }
    auto& edit = *reinterpret_cast<SourceEdit*>(GetWindowLongPtrW(dialog, DWLP_USER));
    try {
        if (edit.save(dialog)) { EndDialog(dialog, IDOK); }
    } catch (const std::exception&) {
        SetDlgItemTextW(dialog, IDC_SOURCE_ERROR, L"Could not edit this source.");
    }
    return TRUE;
}

} // namespace

std::optional<Source> source_from_item(IShellItem* item)
{
    std::wstring location;
    try { location = drop::shell_target(item); }
    catch (const std::exception&) { return std::nullopt; }
    path address(location);
    PWSTR caption = nullptr;
    item->GetDisplayName(SIGDN_NORMALDISPLAY, &caption);
    const drop::TaskString owned(caption);
    auto label = owned && *owned ? std::wstring(owned.get()) : address.filename().wstring();
    if (label.empty()) { label = location; }
    std::error_code error;
    const auto kind = address.is_absolute() ? (std::filesystem::is_directory(address, error) ? SourceKind::directory : SourceKind::file)
        : SourceKind::shell_item;
    return Source{std::move(label), kind, std::move(address), {}};
}

std::optional<Source> source_from_address(const std::wstring& address)
{
    if (address.empty()) { return std::nullopt; }
    Microsoft::WRL::ComPtr<IShellItem> item;
    if (FAILED(SHCreateItemFromParsingName(address.c_str(), nullptr, IID_PPV_ARGS(item.GetAddressOf())))) {
        return std::nullopt;
    }
    return source_from_item(item.Get());
}

bool same_source_location(const Source& a, const Source& b)
{
    if (a.location.is_absolute() && b.location.is_absolute()) {
        return CompareStringOrdinal(a.location.lexically_normal().c_str(), -1,
            b.location.lexically_normal().c_str(), -1, TRUE) == CSTR_EQUAL;
    }
    return a.location == b.location;
}

std::optional<Source> edit_source(HWND parent, std::span<const Source> sources, std::size_t selected)
{
    SourceEdit edit{sources, selected, std::nullopt};
#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
    const auto result = jmd::show_modal_dialog(parent, GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_EDIT_SOURCE),
        edit_proc, reinterpret_cast<LPARAM>(&edit), edit.active_dialog);
#else
    const auto result = DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_EDIT_SOURCE),
        parent, edit_proc, reinterpret_cast<LPARAM>(&edit));
#endif
    if (result == -1) { throw std::runtime_error("Cannot open the source editor."); }
    return std::move(edit.result);
}

} // namespace launcher::browser
