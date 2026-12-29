#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace swiftshot {

class GlobalHotkeyMac {
public:
    GlobalHotkeyMac() = default;
    ~GlobalHotkeyMac();

    GlobalHotkeyMac(const GlobalHotkeyMac&) = delete;
    GlobalHotkeyMac& operator=(const GlobalHotkeyMac&) = delete;

    bool Register(uint32_t modifiers, uint32_t keyCode, std::function<void()> onTriggered);
    void Unregister();
    bool IsRegistered() const noexcept;

    static std::string FormatHotkeyUtf8(uint32_t modifiers, uint32_t keyCode);
    static bool IsValidHotkey(uint32_t modifiers, uint32_t keyCode) noexcept;

private:
    struct Impl;
    std::shared_ptr<Impl> _impl;
};

} // namespace swiftshot
