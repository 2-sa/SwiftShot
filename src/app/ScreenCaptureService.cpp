#include "app/ScreenCaptureService.hpp"

#include <Windows.h>

namespace swiftshot {

bool ScreenCaptureService::CaptureVirtualScreen(IntRect& outBounds, PixelBuffer& outBuffer) {
    outBounds = IntRect{};
    outBuffer.Clear();

    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (vw <= 0 || vh <= 0) {
        return false;
    }

    HDC screenDc = GetDC(nullptr);
    if (!screenDc) {
        return false;
    }

    HDC memDc = CreateCompatibleDC(screenDc);
    HBITMAP bitmap = CreateCompatibleBitmap(screenDc, vw, vh);
    if (!memDc || !bitmap) {
        if (bitmap) DeleteObject(bitmap);
        if (memDc) DeleteDC(memDc);
        ReleaseDC(nullptr, screenDc);
        return false;
    }

    HGDIOBJ oldObj = SelectObject(memDc, bitmap);
    const BOOL bltOk = BitBlt(memDc, 0, 0, vw, vh, screenDc, vx, vy, SRCCOPY | CAPTUREBLT);
    SelectObject(memDc, oldObj);

    if (!bltOk) {
        DeleteObject(bitmap);
        DeleteDC(memDc);
        ReleaseDC(nullptr, screenDc);
        return false;
    }

    PixelBuffer buf = PixelBuffer::Create(vw, vh);
    if (buf.empty()) {
        DeleteObject(bitmap);
        DeleteDC(memDc);
        ReleaseDC(nullptr, screenDc);
        return false;
    }
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = vw;
    bmi.bmiHeader.biHeight = -vh; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    const int rows = GetDIBits(memDc, bitmap, 0, static_cast<UINT>(vh), buf.pixels.data(), &bmi, DIB_RGB_COLORS);

    DeleteObject(bitmap);
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);

    if (rows != vh) {
        return false;
    }

    // Normalize undefined/zero BI_RGB alpha bytes to 0xFF so Direct2D renders opaque pixels.
    const size_t pixelCount = buf.pixels.size() / 4;
    auto* px32 = reinterpret_cast<uint32_t*>(buf.pixels.data());
    for (size_t i = 0; i < pixelCount; ++i) {
        px32[i] |= 0xFF000000u;
    }

    outBounds = IntRect{vx, vy, vw, vh};
    outBuffer = std::move(buf);
    return true;
}

} // namespace swiftshot
