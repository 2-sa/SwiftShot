#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace swiftshot {

enum class ImageFormat {
    Png,
    Jpg,
};

struct AppSettings {
    uint32_t hotkeyModifiers = 0;
    uint32_t hotkeyVirtualKey = 0x2C; // VK_SNAPSHOT (PrintScreen)
    std::wstring saveDirectory;
    ImageFormat defaultFormat = ImageFormat::Png;
    bool startWithWindows = true;
    bool showNotifications = true;
    bool autoUpdateOnStartup = true;
    std::string defaultColorHex = "#FF2D2D";

    static AppSettings CreateDefault(std::wstring defaultSaveDirectory = {});
};

class SettingsStore {
public:
    explicit SettingsStore(std::filesystem::path filePath);

    AppSettings Load() const;
    bool Save(const AppSettings& settings) const;
    const std::filesystem::path& FilePath() const noexcept { return _filePath; }

private:
    std::filesystem::path _filePath;
};

std::string WideToUtf8(std::wstring_view wide);
std::wstring Utf8ToWide(std::string_view utf8);

} // namespace swiftshot
