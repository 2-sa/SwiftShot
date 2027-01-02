#include "core/Settings.hpp"

#include <Windows.h>
#include <ShlObj.h>

#include <algorithm>
#include <fstream>
#include <sstream>

namespace swiftshot {

std::string WideToUtf8(std::wstring_view wide) {
    if (wide.empty()) {
        return {};
    }
    const int size = WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), size, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int size = MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (size <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), size);
    return out;
}

namespace {
std::wstring GetDefaultPicturesSwiftShot() {
    PWSTR rawPath = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures, 0, nullptr, &rawPath)) && rawPath != nullptr) {
        std::wstring result = std::wstring(rawPath) + L"\\SwiftShot";
        CoTaskMemFree(rawPath);
        return result;
    }
    wchar_t envBuf[MAX_PATH]{};
    const DWORD len = GetEnvironmentVariableW(L"USERPROFILE", envBuf, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        return std::wstring(envBuf, len) + L"\\Pictures\\SwiftShot";
    }
    return L"C:\\Pictures\\SwiftShot";
}

std::string StripLineBreaks(std::string s) {
    s.erase(std::remove_if(s.begin(), s.end(), [](char c) {
        return c == '\r' || c == '\n';
    }), s.end());
    return s;
}

std::string Trim(std::string_view sv) {
    size_t start = 0;
    while (start < sv.size() && (sv[start] == ' ' || sv[start] == '\t' || sv[start] == '\r' || sv[start] == '\n')) {
        ++start;
    }
    size_t end = sv.size();
    while (end > start && (sv[end - 1] == ' ' || sv[end - 1] == '\t' || sv[end - 1] == '\r' || sv[end - 1] == '\n')) {
        --end;
    }
    return std::string(sv.substr(start, end - start));
}
} // namespace

AppSettings AppSettings::CreateDefault(std::wstring defaultSaveDirectory) {
    AppSettings s;
    s.hotkeyModifiers = 0;
    s.hotkeyVirtualKey = 0x2C; // VK_SNAPSHOT
    s.saveDirectory = defaultSaveDirectory.empty()
        ? GetDefaultPicturesSwiftShot()
        : std::move(defaultSaveDirectory);
    s.defaultFormat = ImageFormat::Png;
    s.startWithWindows = true;
    s.showNotifications = true;
    s.autoUpdateOnStartup = true;
    s.defaultColorHex = "#FF2D2D";
    return s;
}

SettingsStore::SettingsStore(std::filesystem::path filePath)
    : _filePath(std::move(filePath)) {}

AppSettings SettingsStore::Load() const {
    AppSettings settings;
    std::ifstream in(_filePath, std::ios::binary);
    if (!in.is_open()) {
        settings.saveDirectory = GetDefaultPicturesSwiftShot();
        return settings;
    }

    std::string line;
    bool firstLine = true;
    while (std::getline(in, line)) {
        if (firstLine) {
            firstLine = false;
            if (line.size() >= 3
                && static_cast<unsigned char>(line[0]) == 0xEF
                && static_cast<unsigned char>(line[1]) == 0xBB
                && static_cast<unsigned char>(line[2]) == 0xBF) {
                line.erase(0, 3);
            }
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        const std::string key = Trim(std::string_view(line).substr(0, eq));
        const std::string val = Trim(std::string_view(line).substr(eq + 1));

        try {
            if (key == "hotkeyModifiers") {
                constexpr uint32_t kValidModMask = 0x0001u | 0x0002u | 0x0004u | 0x0008u; // ALT|CTRL|SHIFT|WIN
                settings.hotkeyModifiers = static_cast<uint32_t>(std::stoul(val)) & kValidModMask;
            } else if (key == "hotkeyVirtualKey") {
                const uint32_t vk = static_cast<uint32_t>(std::stoul(val));
                if (vk > 0 && vk <= 0xFEu) {
                    settings.hotkeyVirtualKey = vk;
                }
            } else if (key == "saveDirectory" && !val.empty()) {
                settings.saveDirectory = Utf8ToWide(val);
            } else if (key == "defaultFormat") {
                settings.defaultFormat = (val == "JPG" || val == "jpg" || val == "1")
                    ? ImageFormat::Jpg
                    : ImageFormat::Png;
            } else if (key == "startWithWindows") {
                settings.startWithWindows = (val == "1" || val == "true");
            } else if (key == "showNotifications") {
                settings.showNotifications = (val == "1" || val == "true");
            } else if (key == "autoUpdateOnStartup") {
                settings.autoUpdateOnStartup = (val == "1" || val == "true");
            } else if (key == "defaultColorHex" && !val.empty()) {
                settings.defaultColorHex = val;
            }
        } catch (...) {
            // Keep safe defaults for malformed fields.
        }
    }
    if (settings.saveDirectory.empty()) {
        settings.saveDirectory = GetDefaultPicturesSwiftShot();
    }
    return settings;
}

bool SettingsStore::Save(const AppSettings& settings) const {
    std::error_code ec;
    const auto parent = _filePath.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            return false;
        }
    }

    const auto tmpPath = _filePath.wstring() + L".tmp";
    bool wroteOk = false;
    {
        std::ofstream out(std::filesystem::path(tmpPath), std::ios::binary | std::ios::trunc);
        if (out.is_open()) {
            out << "hotkeyModifiers=" << settings.hotkeyModifiers << "\n";
            out << "hotkeyVirtualKey=" << settings.hotkeyVirtualKey << "\n";
            out << "saveDirectory=" << StripLineBreaks(WideToUtf8(settings.saveDirectory)) << "\n";
            out << "defaultFormat=" << (settings.defaultFormat == ImageFormat::Jpg ? "JPG" : "PNG") << "\n";
            out << "startWithWindows=" << (settings.startWithWindows ? "1" : "0") << "\n";
            out << "showNotifications=" << (settings.showNotifications ? "1" : "0") << "\n";
            out << "autoUpdateOnStartup=" << (settings.autoUpdateOnStartup ? "1" : "0") << "\n";
            out << "defaultColorHex=" << StripLineBreaks(settings.defaultColorHex) << "\n";
            out.flush();
            wroteOk = out.good();
        }
    }
    if (!wroteOk) {
        std::filesystem::remove(tmpPath, ec);
        return false;
    }

    const BOOL moved = MoveFileExW(
        tmpPath.c_str(),
        _filePath.c_str(),
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!moved) {
        std::filesystem::remove(tmpPath, ec);
        return false;
    }
    return true;
}

} // namespace swiftshot
