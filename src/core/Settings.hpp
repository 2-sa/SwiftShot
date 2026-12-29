#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace swiftshot {

enum class ImageFormat {
    Png,
    Jpg,
};

struct AppSettings {
    static constexpr uint32_t kModAlt = 0x0001u;
    static constexpr uint32_t kModCtrl = 0x0002u;
    static constexpr uint32_t kModShift = 0x0004u;
    static constexpr uint32_t kModSuper = 0x0008u;

#ifdef __APPLE__
    static constexpr uint32_t kDefaultHotkeyModifiers = kModSuper | kModShift; // Cmd+Shift (0x000Cu)
    static constexpr uint32_t kDefaultHotkeyVirtualKey = 0x07u;                // kVK_ANSI_X
    static constexpr uint32_t kMinHotkeyVirtualKey = 0x00u;                    // kVK_ANSI_A == 0
    static constexpr uint32_t kMaxHotkeyVirtualKey = 0x7Fu;
#else
    static constexpr uint32_t kDefaultHotkeyModifiers = 0u;
    static constexpr uint32_t kDefaultHotkeyVirtualKey = 0x2Cu;                // VK_SNAPSHOT (PrintScreen)
    static constexpr uint32_t kMinHotkeyVirtualKey = 0x01u;
    static constexpr uint32_t kMaxHotkeyVirtualKey = 0xFEu;
#endif

    uint32_t hotkeyModifiers = kDefaultHotkeyModifiers;
    uint32_t hotkeyVirtualKey = kDefaultHotkeyVirtualKey;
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
std::filesystem::path GetDefaultSettingsFilePath();

} // namespace swiftshot
