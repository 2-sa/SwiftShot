#pragma once

#include <string>

namespace snapzero {

class StartupRegistryService {
public:
    static bool SetEnabled(bool enabled, const std::wstring& exePath);
    static bool IsEnabled();
};

} // namespace snapzero
