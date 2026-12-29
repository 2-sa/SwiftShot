#include "core/Settings.hpp"

#ifdef _WIN32
#include <Windows.h>
#include <ShlObj.h>
#else
#include <cstdio>
#include <cstdlib>
#include <pwd.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <fstream>
#include <sstream>

namespace swiftshot {

#ifdef _WIN32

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

#else

std::string WideToUtf8(std::wstring_view wide) {
    if (wide.empty()) {
        return {};
    }
    std::string out;
    out.reserve(wide.size());

    auto appendCodePoint = [&out](uint32_t cp) {
        if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
            cp = 0xFFFDu;
        }
        if (cp <= 0x7Fu) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FFu) {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0xFFFFu) {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else {
            out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    };

    for (size_t i = 0; i < wide.size(); ++i) {
        const uint32_t cp = static_cast<uint32_t>(wide[i]);
        appendCodePoint(cp);
    }
    return out;
}

std::wstring Utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    std::wstring out;
    out.reserve(utf8.size());

    constexpr wchar_t kReplacement = static_cast<wchar_t>(0xFFFDu);
    const size_t n = utf8.size();
    size_t i = 0;
    while (i < n) {
        const unsigned char b0 = static_cast<unsigned char>(utf8[i]);
        if (b0 < 0x80u) {
            out.push_back(static_cast<wchar_t>(b0));
            ++i;
            continue;
        }
        if (b0 >= 0xC2u && b0 <= 0xDFu) {
            if (i + 1 < n) {
                const unsigned char b1 = static_cast<unsigned char>(utf8[i + 1]);
                if ((b1 & 0xC0u) == 0x80u) {
                    const uint32_t cp = (static_cast<uint32_t>(b0 & 0x1Fu) << 6)
                                      | static_cast<uint32_t>(b1 & 0x3Fu);
                    out.push_back(static_cast<wchar_t>(cp));
                    i += 2;
                    continue;
                }
            }
            out.push_back(kReplacement);
            ++i;
            continue;
        }
        if (b0 >= 0xE0u && b0 <= 0xEFu) {
            if (i + 2 < n) {
                const unsigned char b1 = static_cast<unsigned char>(utf8[i + 1]);
                const unsigned char b2 = static_cast<unsigned char>(utf8[i + 2]);
                const bool validB1 = (b0 == 0xE0u) ? (b1 >= 0xA0u && b1 <= 0xBFu)
                                   : (b0 == 0xEDu) ? (b1 >= 0x80u && b1 <= 0x9Fu)
                                   : ((b1 & 0xC0u) == 0x80u);
                if (validB1 && (b2 & 0xC0u) == 0x80u) {
                    const uint32_t cp = (static_cast<uint32_t>(b0 & 0x0Fu) << 12)
                                      | (static_cast<uint32_t>(b1 & 0x3Fu) << 6)
                                      | static_cast<uint32_t>(b2 & 0x3Fu);
                    out.push_back(static_cast<wchar_t>(cp));
                    i += 3;
                    continue;
                }
            }
            out.push_back(kReplacement);
            ++i;
            continue;
        }
        if (b0 >= 0xF0u && b0 <= 0xF4u) {
            if (i + 3 < n) {
                const unsigned char b1 = static_cast<unsigned char>(utf8[i + 1]);
                const unsigned char b2 = static_cast<unsigned char>(utf8[i + 2]);
                const unsigned char b3 = static_cast<unsigned char>(utf8[i + 3]);
                const bool validB1 = (b0 == 0xF0u) ? (b1 >= 0x90u && b1 <= 0xBFu)
                                   : (b0 == 0xF4u) ? (b1 >= 0x80u && b1 <= 0x8Fu)
                                   : ((b1 & 0xC0u) == 0x80u);
                if (validB1 && (b2 & 0xC0u) == 0x80u && (b3 & 0xC0u) == 0x80u) {
                    const uint32_t cp = (static_cast<uint32_t>(b0 & 0x07u) << 18)
                                      | (static_cast<uint32_t>(b1 & 0x3Fu) << 12)
                                      | (static_cast<uint32_t>(b2 & 0x3Fu) << 6)
                                      | static_cast<uint32_t>(b3 & 0x3Fu);
                    out.push_back(static_cast<wchar_t>(cp));
                    i += 4;
                    continue;
                }
            }
            out.push_back(kReplacement);
            ++i;
            continue;
        }
        out.push_back(kReplacement);
        ++i;
    }
    return out;
}

#endif

namespace {

#ifndef _WIN32
std::string ResolveHomeDirectoryUtf8() {
    if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') {
        return std::string(home);
    }
    if (const struct passwd* pw = ::getpwuid(::getuid());
        pw != nullptr && pw->pw_dir != nullptr && *pw->pw_dir != '\0') {
        return std::string(pw->pw_dir);
    }
    return {};
}
#endif

std::wstring GetDefaultPicturesSwiftShot() {
#ifdef _WIN32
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
#else
    const std::string home = ResolveHomeDirectoryUtf8();
    if (!home.empty()) {
        return Utf8ToWide((std::filesystem::path(home) / "Pictures" / "SwiftShot").string());
    }
    return L"/tmp/SwiftShot";
#endif
}

constexpr bool IsValidHotkeyVirtualKey(unsigned long vk) noexcept {
    if constexpr (AppSettings::kMinHotkeyVirtualKey > 0u) {
        if (vk < AppSettings::kMinHotkeyVirtualKey) {
            return false;
        }
    }
    return vk <= AppSettings::kMaxHotkeyVirtualKey;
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

std::filesystem::path GetDefaultSettingsFilePath() {
#ifdef _WIN32
    PWSTR rawPath = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &rawPath)) && rawPath != nullptr) {
        std::filesystem::path result = std::filesystem::path(rawPath) / L"SwiftShot" / L"settings.ini";
        CoTaskMemFree(rawPath);
        return result;
    }
    wchar_t envBuf[MAX_PATH]{};
    const DWORD len = GetEnvironmentVariableW(L"APPDATA", envBuf, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        return std::filesystem::path(std::wstring(envBuf, len)) / L"SwiftShot" / L"settings.ini";
    }
    return std::filesystem::path(L"settings.ini");
#elif defined(__APPLE__)
    const std::string home = ResolveHomeDirectoryUtf8();
    if (!home.empty()) {
        return std::filesystem::path(home) / "Library" / "Application Support" / "SwiftShot" / "settings.ini";
    }
    return std::filesystem::path("/tmp/SwiftShot/settings.ini");
#else
    const std::string home = ResolveHomeDirectoryUtf8();
    if (!home.empty()) {
        return std::filesystem::path(home) / ".config" / "SwiftShot" / "settings.ini";
    }
    return std::filesystem::path("/tmp/SwiftShot/settings.ini");
#endif
}

AppSettings AppSettings::CreateDefault(std::wstring defaultSaveDirectory) {
    AppSettings s;
    s.hotkeyModifiers = kDefaultHotkeyModifiers;
    s.hotkeyVirtualKey = kDefaultHotkeyVirtualKey;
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
    AppSettings settings = AppSettings::CreateDefault();
    std::ifstream in(_filePath, std::ios::binary);
    if (!in.is_open()) {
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
                constexpr uint32_t kValidModMask =
                    AppSettings::kModAlt | AppSettings::kModCtrl | AppSettings::kModShift | AppSettings::kModSuper;
                settings.hotkeyModifiers = static_cast<uint32_t>(std::stoul(val)) & kValidModMask;
            } else if (key == "hotkeyVirtualKey") {
                size_t endPos = 0;
                const unsigned long vk = std::stoul(val, &endPos);
                if (endPos == val.size() && IsValidHotkeyVirtualKey(vk)) {
                    settings.hotkeyVirtualKey = static_cast<uint32_t>(vk);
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

    std::filesystem::path tmpPath = _filePath;
    tmpPath += ".tmp";

    bool wroteOk = false;
    {
        std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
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
            const bool flushed = out.good();
            out.close();
            wroteOk = flushed && !out.fail();
        }
    }
    if (!wroteOk) {
        std::filesystem::remove(tmpPath, ec);
        return false;
    }

#ifdef _WIN32
    const BOOL moved = MoveFileExW(
        tmpPath.c_str(),
        _filePath.c_str(),
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!moved) {
        std::filesystem::remove(tmpPath, ec);
        return false;
    }
#else
    if (::rename(tmpPath.c_str(), _filePath.c_str()) != 0) {
        std::filesystem::remove(tmpPath, ec);
        return false;
    }
#endif
    return true;
}

} // namespace swiftshot
