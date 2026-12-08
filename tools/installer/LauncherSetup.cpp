// Launcher (Setup) - tools/installer/LauncherSetup.cpp
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

#define WIN32_LEAN_AND_MEAN
#define CRYPT_VERIFY_MESSAGE_PARA_HAS_EXTRA_FIELDS
#include <windows.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wincrypt.h>
#include "setup_manifest_policy.h"

namespace {

constexpr DWORD capacity = 32768;
constexpr wchar_t manifest_name[] = L"Launcher.payload.sha256";
#ifdef LAUNCHER_MANIFEST_SIGNER_SHA256
constexpr wchar_t signature_name[] = L"Launcher.payload.p7s";
#endif
constexpr char manifest_header[] = "Launcher Setup payload v1\n";
constexpr wchar_t folder_icons_file[] = L"examples\\Icons\\folder-icons.ico";
constexpr const wchar_t* required_files[] = {
    L"Worker.ps1", L"Maintenance.ps1", L"Discovery.ps1", L"Deployment.ps1", L"Lifecycle.ps1",
    L"Registration.ps1", L"Processes.ps1", L"WindowTextQuery.cs", L"Install.ps1", L"Install.cmd",
    L"Uninstall.cmd", L"Presentation.ps1", L"PortableProfile.ps1", L"examples\\demo_many_colors.cmd",
    L"LauncherDrop.exe", L"LauncherSvgExtractor.exe", L"LauncherIconBrowser.exe",
    L"examples\\Icons\\many-colors.svg", L"examples\\Icons\\desktop.ini", folder_icons_file,
};
constexpr const wchar_t* archive_files[] = {
    L"ArchiveRecovery.ps1", L"ArchiveSigner.cer", L"Launcher.archive.json", L"ArchiveRestoreJournal.ps1",
};
constexpr DWORD package_metadata_index = ARRAYSIZE(required_files) + ARRAYSIZE(archive_files);
constexpr DWORD max_payload_files = package_metadata_index + 2;
constexpr DWORD name_capacity = 80;
static_assert(max_payload_files < 32);

struct Setup {
    wchar_t package[capacity];
    wchar_t path[capacity];
    wchar_t powershell[capacity];
    wchar_t command[capacity];
    wchar_t launcher[name_capacity];
    BYTE buffer[16384];
    BYTE manifest[16384];
#ifdef LAUNCHER_MANIFEST_SIGNER_SHA256
    BYTE signature[65536];
#endif
    HANDLE files[max_payload_files + 2];
    HANDLE directories[capacity / 2];
    DWORD file_count;
    DWORD directory_count;
    bool archive;
    decltype(&BCryptCreateHash) create_hash;
    decltype(&BCryptHashData) hash_data;
    decltype(&BCryptFinishHash) finish_hash;
    decltype(&BCryptDestroyHash) destroy_hash;
};

bool append(wchar_t* target, const wchar_t* suffix)
{
    const int length = lstrlenW(target);
    if (length + lstrlenW(suffix) >= capacity) return false;
    lstrcpyW(target + length, suffix);
    return true;
}

bool file_path(Setup& setup, const wchar_t* name)
{
    lstrcpyW(setup.path, setup.package);
    return append(setup.path, L"\\") && append(setup.path, name);
}

bool exact_name(const wchar_t* first, const wchar_t* second)
{
    return CompareStringOrdinal(first, -1, second, -1, FALSE) == CSTR_EQUAL;
}

bool digit(wchar_t ch)
{
    return ch >= L'0' && ch <= L'9';
}

bool versioned_name(const wchar_t* name, const wchar_t* suffix)
{
    for (const auto* prefix = L"Launcher-R"; *prefix; ++prefix)
        if (*name++ != *prefix) return false;
    for (DWORD component = 1; component <= 4; ++component) {
        if (!digit(*name) || (*name == L'0' && digit(name[1]))) return false;
        DWORD number = 0;
        do {
            number = number * 10 + (*name++ - L'0');
            if (number > 65535) return false;
        } while (digit(*name));
        if (component >= 2 && exact_name(name, suffix)) return true;
        if (*name++ != L'.') return false;
    }
    return false;
}

// Keep the directory entries and the verified files stable until the worker exits.
bool lock_directories(Setup& setup, const wchar_t* directory)
{
    const int length = lstrlenW(directory);
    if (length < 3 || length >= capacity || directory[1] != L':' || directory[2] != L'\\') return false;
    if (directory != setup.path) lstrcpyW(setup.path, directory);
    for (auto* end = setup.path + 3;; ++end) {
        if (*end != L'\\' && *end != L'\0') continue;
        const wchar_t separator = *end;
        *end = L'\0';
        const HANDLE handle = CreateFileW(setup.path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        *end = separator;
        if (handle == INVALID_HANDLE_VALUE) return false;
        if (setup.directory_count == ARRAYSIZE(setup.directories)) { CloseHandle(handle); return false; }
        setup.directories[setup.directory_count++] = handle;
        FILE_ATTRIBUTE_TAG_INFO info;
        if (!GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &info, sizeof info) ||
            (info.FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != FILE_ATTRIBUTE_DIRECTORY)
            return false;
        if (!separator) return true;
    }
}

bool lock_request(Setup& setup, const wchar_t* request, const wchar_t* result)
{
    const int length = lstrlenW(request);
    const int result_length = lstrlenW(result);
    if (length >= capacity || length < 3 || result_length >= capacity) return false;
    lstrcpyW(setup.path, request);
    auto* name = setup.path + length;
    while (name > setup.path && name[-1] != L'\\') --name;
    if (name < setup.path + 4 || lstrcmpiW(name, L"request.json")) return false;
    *name = L'\0';
    const int prefix = lstrlenW(setup.path);
    if (result_length <= prefix || CompareStringOrdinal(setup.path, prefix, result, prefix, TRUE) != CSTR_EQUAL ||
        lstrcmpiW(result + prefix, L"result.json")) return false;
    name[-1] = L'\0';
    if (!lock_directories(setup, setup.path)) return false;
    const HANDLE file = CreateFileW(request, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    // This handle lives until the worker exits and the OS closes Setup's handles.
    FILE_ATTRIBUTE_TAG_INFO info;
    return GetFileInformationByHandleEx(file, FileAttributeTagInfo, &info, sizeof info) &&
        !(info.FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
}

HANDLE lock_file(Setup& setup, const wchar_t* name)
{
    if (setup.file_count == ARRAYSIZE(setup.files) || !file_path(setup, name)) return INVALID_HANDLE_VALUE;
    const HANDLE file = CreateFileW(setup.path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    FILE_ATTRIBUTE_TAG_INFO info;
    if (file == INVALID_HANDLE_VALUE) return file;
    if (!GetFileInformationByHandleEx(file, FileAttributeTagInfo, &info, sizeof info) ||
        (info.FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
        CloseHandle(file);
        return INVALID_HANDLE_VALUE;
    }
    setup.files[setup.file_count++] = file;
    return file;
}

bool read_evidence(Setup& setup, const wchar_t* name, BYTE* bytes, DWORD limit, DWORD& size)
{
    const HANDLE file = lock_file(setup, name);
    LARGE_INTEGER length;
    return file != INVALID_HANDLE_VALUE && GetFileSizeEx(file, &length) && length.QuadPart > 0 &&
        length.QuadPart <= limit && ReadFile(file, bytes, static_cast<DWORD>(length.QuadPart), &size, nullptr) &&
        size == length.QuadPart;
}

template<typename Char>
bool decode_digest(const Char* hex, BYTE (&digest)[32])
{
    for (DWORD i = 0; i < 64; ++i) {
        const auto ch = hex[i];
        if (!(ch >= '0' && ch <= '9') && !(ch >= 'a' && ch <= 'f')) return false;
        const BYTE value = static_cast<BYTE>(ch >= 'a' ? ch - 'a' + 10 : ch - '0');
        if (i % 2 == 0) digest[i / 2] = static_cast<BYTE>(value << 4);
        else digest[i / 2] |= value;
    }
    return true;
}

bool same_digest(const BYTE (&first)[32], const BYTE (&second)[32])
{
    for (DWORD i = 0; i < ARRAYSIZE(first); ++i)
        if (first[i] != second[i]) return false;
    return true;
}

bool check_file(Setup& setup, const wchar_t* name, const BYTE (&expected)[32], BCRYPT_ALG_HANDLE algorithm)
{
    const HANDLE file = lock_file(setup, name);
    if (file == INVALID_HANDLE_VALUE) return false;

    BCRYPT_HASH_HANDLE hash = nullptr;
    if (setup.create_hash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) < 0) return false;
    BYTE digest[32];
    bool ok = false;
    DWORD size;
    while (ReadFile(file, setup.buffer, sizeof setup.buffer, &size, nullptr)) {
        if (!size) {
            ok = setup.finish_hash(hash, digest, sizeof digest, 0) >= 0;
            break;
        }
        if (setup.hash_data(hash, setup.buffer, size, 0) < 0) break;
    }
    setup.destroy_hash(hash);
    return ok && same_digest(expected, digest);
}

#ifdef LAUNCHER_MANIFEST_SIGNER_SHA256
bool authenticate_manifest(Setup& setup, DWORD size, BCRYPT_ALG_HANDLE)
{
    DWORD signature_size;
    if (!read_evidence(setup, signature_name, setup.signature, sizeof setup.signature, signature_size)) return false;
    const HMODULE crypt32 = LoadLibraryExW(L"crypt32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!crypt32) return false;
    const auto verify = reinterpret_cast<decltype(&CryptVerifyDetachedMessageSignature)>(
        GetProcAddress(crypt32, "CryptVerifyDetachedMessageSignature"));
    const auto certificate_hash = reinterpret_cast<decltype(&CertGetCertificateContextProperty)>(
        GetProcAddress(crypt32, "CertGetCertificateContextProperty"));
    const auto free_certificate = reinterpret_cast<decltype(&CertFreeCertificateContext)>(
        GetProcAddress(crypt32, "CertFreeCertificateContext"));
    if (!verify || !certificate_hash || !free_certificate) {
        FreeLibrary(crypt32);
        return false;
    }
    CERT_STRONG_SIGN_PARA strong{};
    strong.cbSize = sizeof strong;
    strong.dwInfoChoice = CERT_STRONG_SIGN_OID_INFO_CHOICE;
    strong.pszOID = const_cast<char*>(szOID_CERT_STRONG_SIGN_OS_CURRENT);
    CRYPT_VERIFY_MESSAGE_PARA parameters{};
    parameters.cbSize = sizeof parameters;
    parameters.dwMsgAndCertEncodingType = X509_ASN_ENCODING | PKCS_7_ASN_ENCODING;
    parameters.pStrongSignPara = &strong;
    const BYTE* contents = setup.manifest;
    PCCERT_CONTEXT certificate = nullptr;
    BYTE expected[32], actual[32];
    DWORD actual_size = sizeof actual;
    const bool trusted = decode_digest(LAUNCHER_MANIFEST_SIGNER_SHA256, expected) &&
        verify(&parameters, 0, setup.signature, signature_size, 1, &contents, &size, &certificate) && certificate &&
        certificate_hash(certificate, CERT_SHA256_HASH_PROP_ID, actual, &actual_size) && actual_size == sizeof actual &&
        same_digest(expected, actual);
    if (certificate) free_certificate(certificate);
    FreeLibrary(crypt32);
    return trusted;
}
#else
bool authenticate_manifest(Setup& setup, DWORD size, BCRYPT_ALG_HANDLE algorithm)
{
    BYTE expected[32], actual[32];
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (!decode_digest(LAUNCHER_MANIFEST_SHA256, expected) ||
        setup.create_hash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) < 0) return false;
    const bool trusted = setup.hash_data(hash, setup.manifest, size, 0) >= 0 &&
        setup.finish_hash(hash, actual, sizeof actual, 0) >= 0 && same_digest(expected, actual);
    setup.destroy_hash(hash);
    return trusted;
}
#endif

DWORD payload_index(const wchar_t* name)
{
    // Older authenticated packing lists use the same slot under its former name.
    if (exact_name(name, L"examples\\Icons\\folder.ico")) name = folder_icons_file;
    for (DWORD i = 0; i < ARRAYSIZE(required_files); ++i)
        if (exact_name(name, required_files[i])) return i;
    for (DWORD i = 0; i < ARRAYSIZE(archive_files); ++i)
        if (exact_name(name, archive_files[i])) return ARRAYSIZE(required_files) + i;
    if (exact_name(name, L"Launcher.package.json")) return package_metadata_index;
    if (exact_name(name, L"Launcher.exe") || versioned_name(name, L".exe")) return max_payload_files - 1;
    return max_payload_files;
}

bool check_manifest(Setup& setup, BCRYPT_ALG_HANDLE algorithm)
{
    // Read and authenticate the exact bytes before interpreting any path.
    DWORD size;
    if (!read_evidence(setup, manifest_name, setup.manifest, sizeof setup.manifest, size) ||
        !authenticate_manifest(setup, size, algorithm) || size < sizeof manifest_header - 1) return false;
    for (DWORD i = 0; i < sizeof manifest_header - 1; ++i)
        if (setup.manifest[i] != manifest_header[i]) return false;

    // Pin the bundle's fixed subdirectories while their files are verified and used.
    if (!file_path(setup, L"examples\\Icons") || !lock_directories(setup, setup.path)) return false;

    DWORD seen = 0;
    for (DWORD pos = sizeof manifest_header - 1; pos < size;) {
        BYTE expected[32];
        if (size - pos < 68 || setup.manifest[pos + 64] != ' ' || setup.manifest[pos + 65] != '*' ||
            !decode_digest(setup.manifest + pos, expected)) return false;
        pos += 66;

        wchar_t name[name_capacity];
        DWORD length = 0;
        while (pos < size && setup.manifest[pos] != '\n') {
            const BYTE next = setup.manifest[pos++];
            if (next < ' ' || next > '~' || length + 1 >= ARRAYSIZE(name)) return false;
            name[length++] = static_cast<wchar_t>(next);
        }
        if (!length || pos == size) return false;
        name[length] = L'\0';
        ++pos;
        const DWORD index = payload_index(name);
        if (index == max_payload_files || (seen & (1UL << index)) || !check_file(setup, name, expected, algorithm)) return false;
        seen |= 1UL << index;
        if (index == max_payload_files - 1) lstrcpyW(setup.launcher, name);
    }
    constexpr DWORD required = ((1UL << ARRAYSIZE(required_files)) - 1) | (1UL << (max_payload_files - 1));
    constexpr DWORD archive = ((1UL << ARRAYSIZE(archive_files)) - 1) << ARRAYSIZE(required_files);
    setup.archive = (seen & archive) == archive;
    return (seen & required) == required && (!(seen & archive) || setup.archive);
}

bool check_payload(Setup& setup)
{
    const HMODULE bcrypt = LoadLibraryExW(L"bcrypt.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!bcrypt) return false;
    const auto open_algorithm = reinterpret_cast<decltype(&BCryptOpenAlgorithmProvider)>(GetProcAddress(bcrypt, "BCryptOpenAlgorithmProvider"));
    const auto close_algorithm = reinterpret_cast<decltype(&BCryptCloseAlgorithmProvider)>(GetProcAddress(bcrypt, "BCryptCloseAlgorithmProvider"));
    setup.create_hash = reinterpret_cast<decltype(setup.create_hash)>(GetProcAddress(bcrypt, "BCryptCreateHash"));
    setup.hash_data = reinterpret_cast<decltype(setup.hash_data)>(GetProcAddress(bcrypt, "BCryptHashData"));
    setup.finish_hash = reinterpret_cast<decltype(setup.finish_hash)>(GetProcAddress(bcrypt, "BCryptFinishHash"));
    setup.destroy_hash = reinterpret_cast<decltype(setup.destroy_hash)>(GetProcAddress(bcrypt, "BCryptDestroyHash"));
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    if (!open_algorithm || !close_algorithm || !setup.create_hash || !setup.hash_data || !setup.finish_hash || !setup.destroy_hash ||
        !lock_directories(setup, setup.package) || open_algorithm(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
        return false;
    const bool ok = check_manifest(setup, algorithm);
    close_algorithm(algorithm, 0);
    FreeLibrary(bcrypt);
    return ok;
}

bool quoted(wchar_t* command, const wchar_t* value)
{
    for (const auto* p = value; *p; ++p)
        if (*p == L'"') return false;
    const int length = lstrlenW(value);
    if (length && value[length - 1] == L'\\') return false;
    return append(command, *command ? L" \"" : L"\"") && append(command, value) && append(command, L"\"");
}

bool begin_command(Setup& setup, const wchar_t* script)
{
    if (!file_path(setup, script) || GetFileAttributesW(setup.path) == INVALID_FILE_ATTRIBUTES) return false;
    lstrcpyW(setup.command, L"");
    return quoted(setup.command, setup.powershell) &&
        append(setup.command, L" -NoLogo -NoProfile -STA -ExecutionPolicy Bypass -File") &&
        quoted(setup.command, setup.path);
}

bool append_number(wchar_t* command, ULONG_PTR value)
{
    wchar_t buffer[21];
    auto* digits = buffer + ARRAYSIZE(buffer) - 1;
    *digits = L'\0';
    do {
        *--digits = static_cast<wchar_t>(L'0' + value % 10);
        value /= 10;
    } while (value);
    return append(command, digits);
}

DWORD launch(Setup& setup, bool wait)
{
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(setup.powershell, setup.command, nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
        nullptr, nullptr, &startup, &process)) return 2;
    CloseHandle(process.hThread);
    DWORD result = 2;
    if (!wait) result = 0;
    else if (WaitForSingleObject(process.hProcess, INFINITE) == WAIT_OBJECT_0)
        GetExitCodeProcess(process.hProcess, &result);
    CloseHandle(process.hProcess);
    return result;
}

bool restrict_powershell(Setup& setup)
{
    lstrcpyW(setup.path, setup.powershell);
    auto* end = setup.path + lstrlenW(setup.path);
    while (end > setup.path && end[-1] != L'\\') --end;
    end[-1] = L'\0';
    return SetCurrentDirectoryW(setup.path) && append(setup.path, L"\\Modules") &&
        SetEnvironmentVariableW(L"PSModulePath", setup.path);
}

bool installed_for_all_users(Setup& setup)
{
    wchar_t expected[MAX_PATH];
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_PROGRAM_FILES, nullptr, SHGFP_TYPE_CURRENT, expected))) return false;
    constexpr wchar_t suffix[] = L"\\D\u0142ugosz\\Launcher";
    if (lstrlenW(expected) + ARRAYSIZE(suffix) > MAX_PATH) return false;
    lstrcatW(expected, suffix);
    return !lstrcmpiW(expected, setup.package);
}

bool find_nested_package(Setup& setup)
{
    if (!file_path(setup, L"Launcher-R*-windows-x64")) return false;
    WIN32_FIND_DATAW entry;
    const HANDLE finder = FindFirstFileW(setup.path, &entry);
    if (finder == INVALID_HANDLE_VALUE) return false;
    wchar_t candidate[MAX_PATH];
    candidate[0] = L'\0';
    bool unique = true;
    do {
        if ((entry.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != FILE_ATTRIBUTE_DIRECTORY ||
            !versioned_name(entry.cFileName, L"-windows-x64") || !file_path(setup, entry.cFileName) ||
            !append(setup.path, L"\\Install.ps1")) continue;
        const DWORD flags = GetFileAttributesW(setup.path);
        if (flags == INVALID_FILE_ATTRIBUTES || (flags & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) continue;
        if (*candidate) {
            unique = false;
            break;
        }
        lstrcpyW(candidate, entry.cFileName);
    } while (FindNextFileW(finder, &entry));
    unique = unique && GetLastError() == ERROR_NO_MORE_FILES;
    FindClose(finder);
    return unique && *candidate && append(setup.package, L"\\") && append(setup.package, candidate);
}

DWORD run(Setup& setup, int count, wchar_t** args)
{
    const DWORD windows = GetSystemWindowsDirectoryW(setup.powershell, capacity);
    if (!windows || windows >= capacity ||
        !append(setup.powershell, L"\\System32\\WindowsPowerShell\\v1.0\\powershell.exe")) return 2;
    SetEnvironmentVariableW(L"PSModulePath", nullptr);

    const DWORD length = GetModuleFileNameW(nullptr, setup.package, capacity);
    if (!length || length >= capacity) return 2;
    auto* slash = setup.package + length;
    while (slash > setup.package && slash[-1] != L'\\') --slash;
    if (slash == setup.package) return 2;
    const bool canonical_setup = exact_name(slash, L"Launcher Setup.exe");
    slash[-1] = L'\0';

    if (count == 4 && !lstrcmpW(args[1], L"--worker")) {
        if (!canonical_setup || !restrict_powershell(setup) || !check_payload(setup) || !lock_request(setup, args[2], args[3]) ||
            !file_path(setup, L"Launcher Setup.exe")) return 2;
        // Keep the installer copy that will be deployed from being swapped during the worker run.
        const HANDLE image = CreateFileW(setup.path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        FILE_ATTRIBUTE_TAG_INFO info;
        if (image == INVALID_HANDLE_VALUE ||
            !GetFileInformationByHandleEx(image, FileAttributeTagInfo, &info, sizeof info) ||
            (info.FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
            !begin_command(setup, L"Worker.ps1") ||
            !append(setup.command, L" -RequestPath") || !quoted(setup.command, args[2]) ||
            !append(setup.command, L" -ResultPath") || !quoted(setup.command, args[3]) ||
            !append(setup.command, L" -VerifiedLauncherExecutable") || !quoted(setup.command, setup.launcher)) return 2;
        if (!setup.archive && !append(setup.command, L" -DisableLauncherArchiveSupport")) return 2;
        return launch(setup, true);
    }

    if (count == 3 && !lstrcmpW(args[1], L"--uninstall")) {
        const bool machine = !lstrcmpW(args[2], L"AllUsers");
        if (machine ? !installed_for_all_users(setup) : lstrcmpW(args[2], L"CurrentUser") != 0) return 2;
        if (!begin_command(setup, L"Maintenance.ps1") || !append(setup.command, L" -Action Uninstall -InstallDirectory") ||
            !quoted(setup.command, setup.package) || !append(setup.command, L" -Interactive")) return 2;
        if (!append(setup.command, machine ? L" -Scope AllUsers" : L" -Scope CurrentUser")) return 2;
        // The script waits for this image to exit before deleting it.
        if (!append(setup.command, L" -SetupProcessId ") ||
            !append_number(setup.command, GetCurrentProcessId())) return 2;
        return launch(setup, false);
    }

    if (count != 1) return 2;
    if (!begin_command(setup, L"Install.ps1")) {
        if (!find_nested_package(setup) || !begin_command(setup, L"Install.ps1")) return 2;
    }
    return launch(setup, true);
}

} // namespace

extern "C" void launcher_setup_entry()
{
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto* setup = static_cast<Setup*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(Setup)));
    int count;
    auto** args = CommandLineToArgvW(GetCommandLineW(), &count);
    const DWORD result = setup && args ? run(*setup, count, args) : 2;
    if (result == 2 && !(args && count > 1 && !lstrcmpW(args[1], L"--worker")))
        MessageBoxW(nullptr, L"Launcher Setup could not start. Extract the complete download again, or repair the installation before retrying.",
            L"Launcher Setup", MB_OK | MB_ICONERROR);
    ExitProcess(result);
}
