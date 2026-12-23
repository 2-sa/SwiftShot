#include "app/GlobalHotkeyService.hpp"

namespace swiftshot {

GlobalHotkeyService::~GlobalHotkeyService() {
    Unregister();
}

bool GlobalHotkeyService::Register(HWND hwnd, uint32_t modifiers, uint32_t virtualKey) {
    Unregister();
    if (!hwnd || virtualKey == 0) {
        return false;
    }
    _hwnd = hwnd;
    _registered = RegisterHotKey(hwnd, HotkeyId, modifiers | MOD_NOREPEAT, virtualKey) != FALSE;
    return _registered;
}

void GlobalHotkeyService::Unregister() {
    if (_registered && _hwnd) {
        UnregisterHotKey(_hwnd, HotkeyId);
    }
    _registered = false;
    _hwnd = nullptr;
}

} // namespace swiftshot
