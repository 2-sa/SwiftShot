#pragma once

#include "core/Settings.hpp"
#include "macos/ScreenCaptureMac.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace swiftshot {

class OverlaySessionMac {
public:
    OverlaySessionMac(
        std::vector<CapturedDisplayMac> displays,
        AppSettings settings,
        bool initialFullScreen,
        std::function<void(const std::string& colorHex)> onColorChanged,
        std::function<void(const std::string& titleUtf8, const std::string& bodyUtf8)> onNotify,
        std::function<void()> onClosed);
    ~OverlaySessionMac();

    OverlaySessionMac(const OverlaySessionMac&) = delete;
    OverlaySessionMac& operator=(const OverlaySessionMac&) = delete;

    bool Show();
    void CloseSafely();
    bool IsOpen() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

} // namespace swiftshot
