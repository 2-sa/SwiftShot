#pragma once

#include <filesystem>

namespace swiftshot {

class LoginItemMac {
public:
    static constexpr const char* LaunchAgentLabel = "io.github.2-sa.SwiftShot";

    static bool SetEnabled(bool enabled);
    static bool IsEnabled();
    static std::filesystem::path PlistPath();
};

} // namespace swiftshot
