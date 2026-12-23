#pragma once

#include <Windows.h>
#include <cstdint>

namespace swiftshot {

class GlobalHotkeyService {
public:
    static constexpr int HotkeyId = 0x5A01;

    ~GlobalHotkeyService();

    bool Register(HWND hwnd, uint32_t modifiers, uint32_t virtualKey);
    void Unregister();
    bool IsRegistered() const noexcept { return _registered; }

private:
    HWND _hwnd = nullptr;
    bool _registered = false;
};

} // namespace swiftshot
