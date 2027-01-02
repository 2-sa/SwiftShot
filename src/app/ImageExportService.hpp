#pragma once

#include "core/Imaging.hpp"
#include "core/Settings.hpp"

#include <Windows.h>
#include <string>

namespace swiftshot {

class ImageExportService {
public:
    static bool CopyToClipboard(HWND owner, const PixelBufferView& image);
    static bool CopyToClipboard(HWND owner, const PixelBuffer& image);
    static bool SaveCleanImage(const PixelBufferView& image, const std::wstring& filePath, ImageFormat format);
    static bool SaveCleanImage(const PixelBuffer& image, const std::wstring& filePath, ImageFormat format);
    static std::wstring BuildDefaultFileName(ImageFormat format);
};

} // namespace swiftshot
