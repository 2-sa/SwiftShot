#include "macos/GlobalHotkeyMac.hpp"
#include "core/Settings.hpp"

#include <cstdio>
#include <mutex>
#include <utility>

#import <Foundation/Foundation.h>
#import <Carbon/Carbon.h>
#include <dispatch/dispatch.h>

namespace {

constexpr OSType kHotKeySignature = static_cast<OSType>(0x53575348u); // 'SWSH'
constexpr UInt32 kHotKeyId = 1u;

struct HotKeyCallbackState {
    std::mutex mutex;
    bool alive = true;
    uint64_t generation = 0;
    std::function<void()> callback;
};

struct HotKeyHandlerContext {
    std::shared_ptr<HotKeyCallbackState> state;
};

bool IsFunctionKey(uint32_t keyCode) noexcept {
    switch (keyCode) {
        case kVK_F1:
        case kVK_F2:
        case kVK_F3:
        case kVK_F4:
        case kVK_F5:
        case kVK_F6:
        case kVK_F7:
        case kVK_F8:
        case kVK_F9:
        case kVK_F10:
        case kVK_F11:
        case kVK_F12:
            return true;
        default:
            return false;
    }
}

UInt32 MapToCarbonModifiers(uint32_t modifiers) noexcept {
    UInt32 carbonMods = 0u;
    if ((modifiers & swiftshot::AppSettings::kModCtrl) != 0u) {
        carbonMods |= static_cast<UInt32>(controlKey);
    }
    if ((modifiers & swiftshot::AppSettings::kModAlt) != 0u) {
        carbonMods |= static_cast<UInt32>(optionKey);
    }
    if ((modifiers & swiftshot::AppSettings::kModShift) != 0u) {
        carbonMods |= static_cast<UInt32>(shiftKey);
    }
    if ((modifiers & swiftshot::AppSettings::kModSuper) != 0u) {
        carbonMods |= static_cast<UInt32>(cmdKey);
    }
    return carbonMods;
}

std::string KeyCodeToLabel(uint32_t keyCode) {
    switch (keyCode) {
        // Letters A-Z
        case kVK_ANSI_A: return "A";
        case kVK_ANSI_B: return "B";
        case kVK_ANSI_C: return "C";
        case kVK_ANSI_D: return "D";
        case kVK_ANSI_E: return "E";
        case kVK_ANSI_F: return "F";
        case kVK_ANSI_G: return "G";
        case kVK_ANSI_H: return "H";
        case kVK_ANSI_I: return "I";
        case kVK_ANSI_J: return "J";
        case kVK_ANSI_K: return "K";
        case kVK_ANSI_L: return "L";
        case kVK_ANSI_M: return "M";
        case kVK_ANSI_N: return "N";
        case kVK_ANSI_O: return "O";
        case kVK_ANSI_P: return "P";
        case kVK_ANSI_Q: return "Q";
        case kVK_ANSI_R: return "R";
        case kVK_ANSI_S: return "S";
        case kVK_ANSI_T: return "T";
        case kVK_ANSI_U: return "U";
        case kVK_ANSI_V: return "V";
        case kVK_ANSI_W: return "W";
        case kVK_ANSI_X: return "X";
        case kVK_ANSI_Y: return "Y";
        case kVK_ANSI_Z: return "Z";

        // Digits 0-9
        case kVK_ANSI_0: return "0";
        case kVK_ANSI_1: return "1";
        case kVK_ANSI_2: return "2";
        case kVK_ANSI_3: return "3";
        case kVK_ANSI_4: return "4";
        case kVK_ANSI_5: return "5";
        case kVK_ANSI_6: return "6";
        case kVK_ANSI_7: return "7";
        case kVK_ANSI_8: return "8";
        case kVK_ANSI_9: return "9";

        // Function keys F1-F12
        case kVK_F1:  return "F1";
        case kVK_F2:  return "F2";
        case kVK_F3:  return "F3";
        case kVK_F4:  return "F4";
        case kVK_F5:  return "F5";
        case kVK_F6:  return "F6";
        case kVK_F7:  return "F7";
        case kVK_F8:  return "F8";
        case kVK_F9:  return "F9";
        case kVK_F10: return "F10";
        case kVK_F11: return "F11";
        case kVK_F12: return "F12";

        // Special & navigation keys
        case kVK_Space:         return "Space";
        case kVK_Tab:           return "Tab";
        case kVK_Return:        return "Return";
        case kVK_Delete:        return "Delete";
        case kVK_ForwardDelete: return "ForwardDelete";
        case kVK_Escape:        return "Escape";
        case kVK_Home:          return "Home";
        case kVK_End:           return "End";
        case kVK_PageUp:        return "PageUp";
        case kVK_PageDown:      return "PageDown";
        case kVK_LeftArrow:     return "Left";
        case kVK_RightArrow:    return "Right";
        case kVK_UpArrow:       return "Up";
        case kVK_DownArrow:     return "Down";

        // Punctuation
        case kVK_ANSI_Minus:        return "-";
        case kVK_ANSI_Equal:        return "=";
        case kVK_ANSI_LeftBracket:  return "[";
        case kVK_ANSI_RightBracket: return "]";
        case kVK_ANSI_Semicolon:    return ";";
        case kVK_ANSI_Quote:        return "'";
        case kVK_ANSI_Comma:        return ",";
        case kVK_ANSI_Period:       return ".";
        case kVK_ANSI_Slash:        return "/";
        case kVK_ANSI_Backslash:    return "\\";
        case kVK_ANSI_Grave:        return "`";

        default: {
            char buf[24]{};
            std::snprintf(buf, sizeof(buf), "Key 0x%02X", static_cast<unsigned int>(keyCode));
            return std::string(buf);
        }
    }
}

} // namespace

extern "C" {

static OSStatus SwiftShotHotKeyEventHandler(
    EventHandlerCallRef,
    EventRef event,
    void* userData) {
    if (event == nullptr || userData == nullptr) {
        return eventNotHandledErr;
    }

    EventHotKeyID hotKeyId{};
    const OSStatus status = GetEventParameter(
        event,
        kEventParamDirectObject,
        typeEventHotKeyID,
        nullptr,
        sizeof(hotKeyId),
        nullptr,
        &hotKeyId);
    if (status != noErr) {
        return status;
    }

    if (hotKeyId.signature != kHotKeySignature || hotKeyId.id != kHotKeyId) {
        return eventNotHandledErr;
    }

    auto* context = static_cast<HotKeyHandlerContext*>(userData);
    std::shared_ptr<HotKeyCallbackState> state = context->state;
    if (!state) {
        return noErr;
    }

    const bool onMainThread = [NSThread isMainThread];
    uint64_t expectedGeneration = 0;
    std::function<void()> immediateCallback;
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        if (!state->alive || !state->callback) {
            return noErr;
        }
        expectedGeneration = state->generation;
        if (onMainThread) {
            immediateCallback = state->callback;
        }
    }

    if (onMainThread) {
        if (immediateCallback) {
            immediateCallback();
        }
        return noErr;
    }

    dispatch_async(dispatch_get_main_queue(), ^{
        std::function<void()> deferredCallback;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            if (!state->alive || state->generation != expectedGeneration || !state->callback) {
                return;
            }
            deferredCallback = state->callback;
        }
        if (deferredCallback) {
            deferredCallback();
        }
    });

    return noErr;
}

} // extern "C"

namespace swiftshot {

struct GlobalHotkeyMac::Impl {
    EventHandlerRef handlerRef = nullptr;
    EventHotKeyRef hotKeyRef = nullptr;
    bool registered = false;
    HotKeyHandlerContext handlerContext{std::make_shared<HotKeyCallbackState>()};
};

GlobalHotkeyMac::~GlobalHotkeyMac() {
    if (!_impl) {
        return;
    }

    Unregister();

    if (_impl->handlerContext.state) {
        std::lock_guard<std::mutex> lock(_impl->handlerContext.state->mutex);
        _impl->handlerContext.state->alive = false;
        ++_impl->handlerContext.state->generation;
        _impl->handlerContext.state->callback = nullptr;
    }

    if (_impl->handlerRef != nullptr) {
        RemoveEventHandler(_impl->handlerRef);
        _impl->handlerRef = nullptr;
    }
}

bool GlobalHotkeyMac::Register(uint32_t modifiers, uint32_t keyCode, std::function<void()> onTriggered) {
    Unregister();

    if (!IsValidHotkey(modifiers, keyCode)) {
        return false;
    }

    if (!_impl) {
        _impl = std::make_shared<Impl>();
    }

    if (_impl->handlerRef == nullptr) {
        EventTypeSpec eventType{};
        eventType.eventClass = kEventClassKeyboard;
        eventType.eventKind = kEventHotKeyPressed;

        const OSStatus installStatus = InstallApplicationEventHandler(
            &SwiftShotHotKeyEventHandler,
            1,
            &eventType,
            static_cast<void*>(&_impl->handlerContext),
            &_impl->handlerRef);
        if (installStatus != noErr || _impl->handlerRef == nullptr) {
            _impl->handlerRef = nullptr;
            return false;
        }
    }

    {
        std::lock_guard<std::mutex> lock(_impl->handlerContext.state->mutex);
        ++_impl->handlerContext.state->generation;
        _impl->handlerContext.state->callback = std::move(onTriggered);
    }

    EventHotKeyID hotKeyId{};
    hotKeyId.signature = kHotKeySignature;
    hotKeyId.id = kHotKeyId;

    const UInt32 carbonMods = MapToCarbonModifiers(modifiers);
    const OSStatus regStatus = RegisterEventHotKey(
        static_cast<UInt32>(keyCode),
        carbonMods,
        hotKeyId,
        GetApplicationEventTarget(),
        0u,
        &_impl->hotKeyRef);
    if (regStatus != noErr || _impl->hotKeyRef == nullptr) {
        _impl->hotKeyRef = nullptr;
        _impl->registered = false;
        std::lock_guard<std::mutex> lock(_impl->handlerContext.state->mutex);
        ++_impl->handlerContext.state->generation;
        _impl->handlerContext.state->callback = nullptr;
        return false;
    }

    _impl->registered = true;
    return true;
}

void GlobalHotkeyMac::Unregister() {
    if (!_impl) {
        return;
    }

    if (_impl->handlerContext.state) {
        std::lock_guard<std::mutex> lock(_impl->handlerContext.state->mutex);
        ++_impl->handlerContext.state->generation;
        _impl->handlerContext.state->callback = nullptr;
    }

    if (_impl->hotKeyRef != nullptr) {
        UnregisterEventHotKey(_impl->hotKeyRef);
        _impl->hotKeyRef = nullptr;
    }

    _impl->registered = false;
}

bool GlobalHotkeyMac::IsRegistered() const noexcept {
    return _impl != nullptr && _impl->registered;
}

bool GlobalHotkeyMac::IsValidHotkey(uint32_t modifiers, uint32_t keyCode) noexcept {
    if (keyCode > AppSettings::kMaxHotkeyVirtualKey) {
        return false;
    }

    switch (keyCode) {
        case kVK_Escape:
        case kVK_Return:
        case kVK_ANSI_KeypadEnter:
        case kVK_Command:
        case kVK_Shift:
        case kVK_CapsLock:
        case kVK_Option:
        case kVK_Control:
        case kVK_RightCommand:
        case kVK_RightShift:
        case kVK_RightOption:
        case kVK_RightControl:
        case kVK_Function:
            return false;
        default:
            break;
    }

    constexpr uint32_t kValidModMask =
        AppSettings::kModAlt | AppSettings::kModCtrl | AppSettings::kModShift | AppSettings::kModSuper;
    if ((modifiers & kValidModMask) != 0u) {
        return true;
    }

    return IsFunctionKey(keyCode);
}

std::string GlobalHotkeyMac::FormatHotkeyUtf8(uint32_t modifiers, uint32_t keyCode) {
    // Wrap formatted shortcut in Unicode LTR isolate (U+2066 ... U+2069) for clean Arabic RTL embedding.
    std::string out = "\xE2\x81\xA6";
    auto appendPart = [&out](const char* token) {
        if (out.size() > 3u) {
            out += " + ";
        }
        out += token;
    };

    if ((modifiers & AppSettings::kModCtrl) != 0u) {
        appendPart("\xE2\x8C\x83"); // ⌃
    }
    if ((modifiers & AppSettings::kModAlt) != 0u) {
        appendPart("\xE2\x8C\xA5"); // ⌥
    }
    if ((modifiers & AppSettings::kModShift) != 0u) {
        appendPart("\xE2\x87\xA7"); // ⇧
    }
    if ((modifiers & AppSettings::kModSuper) != 0u) {
        appendPart("\xE2\x8C\x98"); // ⌘
    }

    const std::string keyLabel = KeyCodeToLabel(keyCode);
    appendPart(keyLabel.c_str());
    out += "\xE2\x81\xA9";
    return out;
}

} // namespace swiftshot
