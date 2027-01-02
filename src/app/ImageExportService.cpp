#include "app/ImageExportService.hpp"

#include <Windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace swiftshot {

bool ImageExportService::CopyToClipboard(HWND owner, const PixelBufferView& image) {
    if (image.empty()) {
        return false;
    }

    const size_t dstRowBytes = static_cast<size_t>(image.width) * 4;
    const size_t imageBytes = dstRowBytes * static_cast<size_t>(image.height);
    const size_t totalBytes = sizeof(BITMAPINFOHEADER) + imageBytes;

    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, totalBytes);
    if (!hMem) {
        return false;
    }

    auto* ptr = static_cast<uint8_t*>(GlobalLock(hMem));
    if (!ptr) {
        GlobalFree(hMem);
        return false;
    }

    BITMAPINFOHEADER bih{};
    bih.biSize = sizeof(BITMAPINFOHEADER);
    bih.biWidth = image.width;
    bih.biHeight = image.height; // bottom-up for maximum CF_DIB compatibility
    bih.biPlanes = 1;
    bih.biBitCount = 32;
    bih.biCompression = BI_RGB;
    bih.biSizeImage = static_cast<DWORD>(imageBytes);
    std::memcpy(ptr, &bih, sizeof(bih));

    uint8_t* dst = ptr + sizeof(bih);
    for (int y = 0; y < image.height; ++y) {
        const uint8_t* srcRow = image.data
            + static_cast<size_t>(image.height - 1 - y) * static_cast<size_t>(image.stride);
        uint8_t* dstRow = dst + static_cast<size_t>(y) * dstRowBytes;
        std::memcpy(dstRow, srcRow, dstRowBytes);
    }

    GlobalUnlock(hMem);

    bool opened = false;
    for (int attempt = 0; attempt < 6; ++attempt) {
        if (OpenClipboard(owner)) {
            opened = true;
            break;
        }
        Sleep(15);
    }
    if (!opened) {
        GlobalFree(hMem);
        return false;
    }

    EmptyClipboard();
    HANDLE placed = SetClipboardData(CF_DIB, hMem);
    CloseClipboard();

    if (!placed) {
        GlobalFree(hMem);
        return false;
    }
    return true;
}

bool ImageExportService::CopyToClipboard(HWND owner, const PixelBuffer& image) {
    return CopyToClipboard(owner, image.View());
}

bool ImageExportService::SaveCleanImage(const PixelBufferView& image, const std::wstring& filePath, ImageFormat format) {
    if (image.empty() || filePath.empty()) {
        return false;
    }

    std::error_code ec;
    const auto parent = std::filesystem::path(filePath).parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
    }

    const std::wstring tmpPath = filePath + L".tmp";
    bool encodedOk = false;
    do {
        ComPtr<IWICImagingFactory> factory;
        HRESULT hr = CoCreateInstance(
            CLSID_WICImagingFactory,
            nullptr,
            CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&factory));
        if (FAILED(hr)) break;

        ComPtr<IWICStream> stream;
        hr = factory->CreateStream(&stream);
        if (FAILED(hr)) break;

        hr = stream->InitializeFromFilename(tmpPath.c_str(), GENERIC_WRITE);
        if (FAILED(hr)) break;

        const GUID containerGuid = (format == ImageFormat::Jpg)
            ? GUID_ContainerFormatJpeg
            : GUID_ContainerFormatPng;

        ComPtr<IWICBitmapEncoder> encoder;
        hr = factory->CreateEncoder(containerGuid, nullptr, &encoder);
        if (FAILED(hr)) break;

        hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
        if (FAILED(hr)) break;

        ComPtr<IWICBitmapFrameEncode> frame;
        ComPtr<IPropertyBag2> props;
        hr = encoder->CreateNewFrame(&frame, &props);
        if (FAILED(hr)) break;

        if (format == ImageFormat::Jpg && props) {
            PROPBAG2 option{};
            option.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
            VARIANT varValue{};
            VariantInit(&varValue);
            varValue.vt = VT_R4;
            varValue.fltVal = 0.92f;
            if (FAILED(props->Write(1, &option, &varValue))) {
                break;
            }
        } else if (format == ImageFormat::Png && props) {
            PROPBAG2 option{};
            option.pstrName = const_cast<LPOLESTR>(L"FilterOption");
            VARIANT varValue{};
            VariantInit(&varValue);
            varValue.vt = VT_UI1;
            varValue.bVal = static_cast<BYTE>(WICPngFilterSub);
            if (FAILED(props->Write(1, &option, &varValue))) {
                break;
            }
        }

        hr = frame->Initialize(props.Get());
        if (FAILED(hr)) break;

        hr = frame->SetSize(static_cast<UINT>(image.width), static_cast<UINT>(image.height));
        if (FAILED(hr)) break;

        const WICPixelFormatGUID desiredFormat = (format == ImageFormat::Jpg)
            ? GUID_WICPixelFormat24bppBGR
            : GUID_WICPixelFormat32bppBGRA;
        WICPixelFormatGUID actualFormat = desiredFormat;
        hr = frame->SetPixelFormat(&actualFormat);
        if (FAILED(hr) || !IsEqualGUID(actualFormat, desiredFormat)) {
            break;
        }

        if (format == ImageFormat::Jpg) {
            // Convert BGRA32 -> BGR24 in L2-resident 64-row strips for clean JPEG output with zero metadata.
            constexpr int kStripRows = 64;
            const UINT dstStride = static_cast<UINT>(image.width) * 3;
            const int stripRows = std::min(kStripRows, image.height);
            std::vector<uint8_t> strip(static_cast<size_t>(dstStride) * static_cast<size_t>(stripRows));
            hr = S_OK;
            for (int y0 = 0; y0 < image.height && SUCCEEDED(hr); y0 += stripRows) {
                const int rows = std::min(stripRows, image.height - y0);
                for (int r = 0; r < rows; ++r) {
                    const uint8_t* srcRow = image.data
                        + static_cast<size_t>(y0 + r) * static_cast<size_t>(image.stride);
                    uint8_t* dstRow = strip.data() + static_cast<size_t>(r) * static_cast<size_t>(dstStride);
                    for (int x = 0; x < image.width; ++x) {
                        dstRow[x * 3 + 0] = srcRow[x * 4 + 0];
                        dstRow[x * 3 + 1] = srcRow[x * 4 + 1];
                        dstRow[x * 3 + 2] = srcRow[x * 4 + 2];
                    }
                }
                hr = frame->WritePixels(
                    static_cast<UINT>(rows),
                    dstStride,
                    static_cast<UINT>(static_cast<size_t>(dstStride) * static_cast<size_t>(rows)),
                    strip.data());
            }
        } else {
            const UINT rowBytes = static_cast<UINT>(image.width) * 4;
            const UINT srcStride = static_cast<UINT>(image.stride);
            if (srcStride == rowBytes) {
                hr = frame->WritePixels(
                    static_cast<UINT>(image.height),
                    srcStride,
                    static_cast<UINT>(static_cast<size_t>(srcStride) * static_cast<size_t>(image.height)),
                    const_cast<BYTE*>(image.data));
            } else {
                // Strided sub-view: write first (height - 1) rows with parent stride, then the final
                // row with tight rowBytes so cbBufferSize never overstates the underlying allocation.
                hr = S_OK;
                if (image.height > 1) {
                    const UINT leadRows = static_cast<UINT>(image.height - 1);
                    hr = frame->WritePixels(
                        leadRows,
                        srcStride,
                        static_cast<UINT>(static_cast<size_t>(srcStride) * static_cast<size_t>(leadRows)),
                        const_cast<BYTE*>(image.data));
                }
                if (SUCCEEDED(hr)) {
                    const BYTE* lastRow = image.data
                        + static_cast<size_t>(image.height - 1) * static_cast<size_t>(image.stride);
                    hr = frame->WritePixels(1, rowBytes, rowBytes, const_cast<BYTE*>(lastRow));
                }
            }
        }
        if (SUCCEEDED(hr)) {
            hr = frame->Commit();
        }
        if (SUCCEEDED(hr)) {
            hr = encoder->Commit();
        }
        encodedOk = SUCCEEDED(hr);
    } while (false);

    if (!encodedOk) {
        std::filesystem::remove(tmpPath, ec);
        return false;
    }

    if (!MoveFileExW(tmpPath.c_str(), filePath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::filesystem::remove(tmpPath, ec);
        return false;
    }
    return true;
}

bool ImageExportService::SaveCleanImage(const PixelBuffer& image, const std::wstring& filePath, ImageFormat format) {
    return SaveCleanImage(image.View(), filePath, format);
}

std::wstring ImageExportService::BuildDefaultFileName(ImageFormat format) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t buf[64]{};
    const wchar_t* ext = (format == ImageFormat::Jpg) ? L"jpg" : L"png";
    std::swprintf(
        buf,
        sizeof(buf) / sizeof(buf[0]),
        L"SwiftShot_%04u-%02u-%02u_%02u-%02u-%02u.%s",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, ext);
    return buf;
}

} // namespace swiftshot
