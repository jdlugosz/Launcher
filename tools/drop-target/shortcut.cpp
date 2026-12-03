// Launcher (Drop) - tools/drop-target/shortcut.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#include <windows.h>
#include <shlobj.h>
#include <wrl/client.h>

#if LAUNCHER_USE_STD_MODULE && !defined(__INTELLISENSE__)
#include "launcher/std_header_macros.hh"
import std;
#include "launcher/seenthemall.hh"
#endif

#include "entry.hpp"

#include <optional>

namespace launcher::drop {
namespace {

using Microsoft::WRL::ComPtr;

template <typename Read>
std::optional<std::wstring> link_text(Read read) {
    // StringData uses a 16-bit character count. Leave room for its terminator.
    std::wstring buffer(65536, L'\0');
    if (FAILED(read(buffer.data(), static_cast<int>(buffer.size()))) || buffer.back() != L'\0') {
        return std::nullopt;
    }
    buffer.resize(std::char_traits<wchar_t>::length(buffer.c_str()));
    return buffer;
}

std::wstring link_target(IShellLinkW* link, bool environment_path) {
    const auto path = link_text([&](wchar_t* text, int size) {
        return link->GetPath(text, size, nullptr, environment_path ? SLGP_RAWPATH : 0);
    });
    if (path && (std::filesystem::path(*path).is_absolute() ||
        (environment_path && path->find(L'%') != path->npos))) {
        return *path;
    }

    // Shell links can refer to folders or other items with only a PIDL.
    struct Pidl {
        PIDLIST_ABSOLUTE value = nullptr;
        ~Pidl() { CoTaskMemFree(value); }
    } id;
    ComPtr<IShellItem> item;
    if (SUCCEEDED(link->GetIDList(&id.value)) && id.value &&
        SUCCEEDED(SHCreateItemFromIDList(id.value, IID_PPV_ARGS(&item)))) {
        try { return shell_target(item.Get()); }
        catch (const std::runtime_error&) { /* No reusable target name. */ }
    }
    return {};
}

void append_warning(std::wstring& warnings, std::wstring_view message) {
    warnings += L"    # Warning: ";
    warnings += message;
    warnings += L"\r\n";
}

void append_icon(IShellLinkW* link, DWORD flags, bool known_flags, std::wstring& direct, std::wstring& warnings) {
    const bool custom = (flags & (SLDF_HAS_ICONLOCATION | SLDF_HAS_EXP_ICON_SZ)) != 0;
    if (known_flags && !custom) { return; }
    const bool expand = (flags & SLDF_HAS_EXP_ICON_SZ) != 0;
    int index = 0;
    const auto icon = link_text([&](wchar_t* text, int size) { return link->GetIconLocation(text, size, &index); });
    if (!icon || icon->empty()) {
        if (custom) {
            append_warning(warnings, L"The shortcut's custom icon location could not be read.");
        }
        return;
    }
    if (index < -65535) {
        append_warning(warnings, L"The custom icon's resource ID is outside Launcher's supported range.");
        return;
    }
    const std::filesystem::path path(*icon);
    if (!path.is_absolute() && !(expand && icon->find(L'%') != icon->npos)) {
        append_warning(warnings, L"The custom icon uses a relative path. Launcher will use its own icon search paths.");
    }
    const auto file = quoted_value(*icon, true, expand);
    if (_wcsicmp(path.extension().c_str(), L".ico") == 0) {
        direct += L", icon = " + file;
    } else {
        direct += L", icon = { file = " + file;
        direct += index < 0 ? L", id = " + std::to_wstring(-index) : L", index = " + std::to_wstring(index);
        direct += L" }";
    }
}

bool has_console_settings(IShellLinkDataList* data) {
    void* block = nullptr;
    if ((data->CopyDataBlock(NT_CONSOLE_PROPS_SIG, &block) == S_OK && block) ||
        (data->CopyDataBlock(NT_FE_CONSOLE_PROPS_SIG, &block) == S_OK && block)) {
        LocalFree(block);
        return true;
    }
    return false;
}

bool has_taskbar_identity(IShellLinkW* link) {
    ComPtr<IPropertyStore> properties;
    if (FAILED(link->QueryInterface(IID_PPV_ARGS(&properties)))) { return false; }
    PROPVARIANT id{};
    const bool present = SUCCEEDED(properties->GetValue(PKEY_AppUserModel_ID, &id)) &&
        id.vt == VT_LPWSTR && id.pwszVal && *id.pwszVal;
    PropVariantClear(&id);
    return present;
}

} // namespace

std::wstring shortcut_entry(const std::wstring& path) {
    std::wstring output = L"    # The shortcut itself\r\n" + format_entry(path) +
        L"    # What the shortcut referred to\r\n";
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> persisted;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
        FAILED(link.As(&persisted)) || FAILED(persisted->Load(path.c_str(), STGM_READ))) {
        append_warning(output, L"Windows could not read this shortcut. Only the shortcut entry was generated.");
        return output;
    }

    std::wstring warnings;
    ComPtr<IShellLinkDataList> data;
    DWORD flags = 0;
    const bool known_flags = SUCCEEDED(link.As(&data)) && SUCCEEDED(data->GetFlags(&flags));
    if (!known_flags) {
        append_warning(warnings, L"Shortcut flags could not be read. The direct entry may omit launch settings.");
    }
    if (flags & SLDF_RUNAS_USER) {
        append_warning(warnings, L"The shortcut's Run as administrator setting cannot be carried over.");
    }
    if (flags & SLDF_RUN_WITH_SHIMLAYER) {
        append_warning(warnings, L"The shortcut's embedded compatibility shim cannot be carried over.");
    }
    if (flags & SLDF_RUN_IN_SEPARATE) {
        append_warning(warnings, L"The shortcut's separate 16-bit process setting cannot be carried over.");
    }
    if (flags & SLDF_HAS_DARWINID) {
        append_warning(warnings, L"The shortcut's Windows Installer activation cannot be carried over.");
    }
    if (data && has_console_settings(data.Get())) {
        append_warning(warnings, L"The shortcut's console settings cannot be carried over.");
    }
    WORD hotkey = 0;
    if (SUCCEEDED(link->GetHotkey(&hotkey)) && hotkey != 0) {
        append_warning(warnings, L"The shortcut key cannot be carried over.");
    }

    const bool expand_target = (flags & SLDF_HAS_EXP_SZ) && !(flags & SLDF_DISABLE_LINK_PATH_TRACKING);
    const auto target = link_target(link.Get(), expand_target);
    if (target.empty()) {
        append_warning(warnings, L"No reusable direct target could be read. Only the shortcut entry was generated.");
        return output + warnings;
    }
    if (!target.starts_with(L"shell:AppsFolder\\") && has_taskbar_identity(link.Get())) {
        append_warning(warnings, L"The shortcut's explicit taskbar application identity cannot be carried over.");
    }

    auto direct = L"    { target = " + quoted_value(target, true, expand_target);
    const auto arguments = link_text([&](wchar_t* text, int size) { return link->GetArguments(text, size); });
    if (arguments && !arguments->empty()) {
        direct += L", arguments = " + quoted_value(*arguments, true);
    } else if (!arguments && (flags & SLDF_HAS_ARGS)) {
        append_warning(warnings, L"The shortcut's arguments could not be read.");
    }
    const auto directory = link_text([&](wchar_t* text, int size) { return link->GetWorkingDirectory(text, size); });
    if (directory && !directory->empty()) {
        if (!std::filesystem::path(*directory).is_absolute() && directory->find(L'%') == directory->npos) {
            append_warning(warnings, L"The shortcut's Start in directory is relative. Launcher will resolve it from the configuration directory.");
        }
        direct += L", working_directory = " + quoted_value(*directory, true, true);
    } else if (!directory && (flags & SLDF_HAS_WORKINGDIR)) {
        append_warning(warnings, L"The shortcut's Start in directory could not be read.");
    }
    int show = SW_SHOWNORMAL;
    if (FAILED(link->GetShowCmd(&show))) {
        append_warning(warnings, L"The shortcut's window show setting could not be read.");
    } else {
        switch (show) {
        case SW_SHOWNORMAL: break;
        case SW_HIDE: direct += L", show = 'hidden'"; break;
        case SW_SHOWMINNOACTIVE:
            append_warning(warnings, L"Launcher can start minimized, but cannot request that the window stay inactive.");
            [[fallthrough]];
        case SW_SHOWMINIMIZED: direct += L", show = 'minimized'"; break;
        case SW_SHOWMAXIMIZED: append_warning(warnings, L"Launcher TOML cannot request a maximized window."); break;
        default: append_warning(warnings, L"The shortcut's window show setting cannot be carried over."); break;
        }
    }
    const auto description = link_text([&](wchar_t* text, int size) { return link->GetDescription(text, size); });
    if (description && !description->empty()) { direct += L", label = " + quoted_value(*description, false); }
    append_icon(link.Get(), flags, known_flags, direct, warnings);
    return output + direct + L" },\r\n" + warnings;
}

} // namespace launcher::drop
