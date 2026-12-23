#include "app/ImageExportService.hpp"

#include <Windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace swiftshot {

bool ImageExportService::CopyToClipboard(HWND owner, const PixelBuffer& image) {
    if (image.empty()) {
        return false;
    }

    const size_t imageBytes = static_cast<size_t>(image.stride) * static_cast<size_t>(image.height);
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
        const uint8_t* srcRow = image.pixels.data()
            + static_cast<size_t>(image.height - 1 - y) * static_cast<size_t>(image.stride);
        uint8_t* dstRow = dst + static_cast<size_t>(y) * static_cast<size_t>(image.stride);
        std::memcpy(dstRow, srcRow, static_cast<size_t>(image.stride));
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

bool ImageExportService::SaveCleanImage(const PixelBuffer& image, const std::wstring& filePath, ImageFormat format) {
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
    {
        ComPtr<IWICImagingFactory> factory;
        HRESULT hr = CoCreateInstance(
            CLSID_WICImagingFactory,
            nullptr,
            CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&factory));
        if (FAILED(hr)) {
            return false;
        }

        ComPtr<IWICStream> stream;
        hr = factory->CreateStream(&stream);
        if (FAILED(hr)) return false;

        hr = stream->InitializeFromFilename(tmpPath.c_str(), GENERIC_WRITE);
        if (FAILED(hr)) return false;

        const GUID containerGuid = (format == ImageFormat::Jpg)
            ? GUID_ContainerFormatJpeg
            : GUID_ContainerFormatPng;

        ComPtr<IWICBitmapEncoder> encoder;
        hr = factory->CreateEncoder(containerGuid, nullptr, &encoder);
        if (FAILED(hr)) return false;

        hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
        if (FAILED(hr)) return false;

        ComPtr<IWICBitmapFrameEncode> frame;
        ComPtr<IPropertyBag2> props;
        hr = encoder->CreateNewFrame(&frame, &props);
        if (FAILED(hr)) return false;

        if (format == ImageFormat::Jpg && props) {
            PROPBAG2 option{};
            option.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
            VARIANT varValue{};
            VariantInit(&varValue);
            varValue.vt = VT_R4;
            varValue.fltVal = 0.92f;
            if (FAILED(props->Write(1, &option, &varValue))) {
                std::filesystem::remove(tmpPath, ec);
                return false;
            }
        }

        hr = frame->Initialize(props.Get());
        if (FAILED(hr)) return false;

        hr = frame->SetSize(static_cast<UINT>(image.width), static_cast<UINT>(image.height));
        if (FAILED(hr)) return false;

        const WICPixelFormatGUID desiredFormat = (format == ImageFormat::Jpg)
            ? GUID_WICPixelFormat24bppBGR
            : GUID_WICPixelFormat32bppBGRA;
        WICPixelFormatGUID actualFormat = desiredFormat;
        hr = frame->SetPixelFormat(&actualFormat);
        if (FAILED(hr) || !IsEqualGUID(actualFormat, desiredFormat)) {
            std::filesystem::remove(tmpPath, ec);
            return false;
        }

        if (format == ImageFormat::Jpg) {
            // Convert BGRA32 -> BGR24 explicitly for clean JPEG output with zero metadata.
            const UINT dstStride = static_cast<UINT>(image.width) * 3;
            std::vector<uint8_t> bgr(static_cast<size_t>(dstStride) * static_cast<size_t>(image.height));
            for (int y = 0; y < image.height; ++y) {
                const uint8_t* srcRow = image.pixels.data() + static_cast<size_t>(y) * static_cast<size_t>(image.stride);
                uint8_t* dstRow = bgr.data() + static_cast<size_t>(y) * static_cast<size_t>(dstStride);
                for (int x = 0; x < image.width; ++x) {
                    dstRow[x * 3 + 0] = srcRow[x * 4 + 0];
                    dstRow[x * 3 + 1] = srcRow[x * 4 + 1];
                    dstRow[x * 3 + 2] = srcRow[x * 4 + 2];
                }
            }
            hr = frame->WritePixels(
                static_cast<UINT>(image.height),
                dstStride,
                static_cast<UINT>(bgr.size()),
                bgr.data());
        } else {
            hr = frame->WritePixels(
                static_cast<UINT>(image.height),
                static_cast<UINT>(image.stride),
                static_cast<UINT>(image.pixels.size()),
                const_cast<BYTE*>(image.pixels.data()));
        }
        if (SUCCEEDED(hr)) {
            hr = frame->Commit();
        }
        if (SUCCEEDED(hr)) {
            hr = encoder->Commit();
        }
        encodedOk = SUCCEEDED(hr);
    }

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
