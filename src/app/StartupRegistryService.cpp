#include "app/StartupRegistryService.hpp"

#include <Windows.h>

namespace snapzero {

namespace {
constexpr wchar_t kRunKeyPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kValueName[] = L"SwiftShot";
constexpr wchar_t kLegacyValueName[] = L"SnapZero";
} // namespace

bool StartupRegistryService::SetEnabled(bool enabled, const std::wstring& exePath) {
    HKEY key = nullptr;
    LONG rc = RegCreateKeyExW(
        HKEY_CURRENT_USER, kRunKeyPath, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
    if (rc != ERROR_SUCCESS || !key) {
        return false;
    }

    // Clean up legacy SnapZero startup entry to avoid duplicate launches.
    RegDeleteValueW(key, kLegacyValueName);

    bool ok = false;
    if (enabled && !exePath.empty()) {
        std::wstring quoted = L"\"" + exePath + L"\"";
        const DWORD bytes = static_cast<DWORD>((quoted.size() + 1) * sizeof(wchar_t));
        ok = RegSetValueExW(
            key, kValueName, 0, REG_SZ, reinterpret_cast<const BYTE*>(quoted.c_str()), bytes) == ERROR_SUCCESS;
    } else {
        const LONG delRc = RegDeleteValueW(key, kValueName);
        ok = (delRc == ERROR_SUCCESS || delRc == ERROR_FILE_NOT_FOUND);
    }

    RegCloseKey(key);
    return ok;
}

bool StartupRegistryService::IsEnabled() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS || !key) {
        return false;
    }
    DWORD type = 0;
    DWORD size = 0;
    const bool exists = RegQueryValueExW(key, kValueName, nullptr, &type, nullptr, &size) == ERROR_SUCCESS
        && type == REG_SZ && size > sizeof(wchar_t);
    RegCloseKey(key);
    return exists;
}

} // namespace snapzero
