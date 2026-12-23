#pragma once

#include "core/Imaging.hpp"
#include "core/Settings.hpp"

#include <Windows.h>
#include <string>

namespace snapzero {

class ImageExportService {
public:
    static bool CopyToClipboard(HWND owner, const PixelBuffer& image);
    static bool SaveCleanImage(const PixelBuffer& image, const std::wstring& filePath, ImageFormat format);
    static std::wstring BuildDefaultFileName(ImageFormat format);
};

} // namespace snapzero
