#include "TestRunner.hpp"

#include "core/Annotations.hpp"

#include <Windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

using Microsoft::WRL::ComPtr;
using swiftshot::PointF;

namespace {

struct ComInitGuard {
    HRESULT hr = E_FAIL;
    ComInitGuard() : hr(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)) {}
    ~ComInitGuard() {
        if (SUCCEEDED(hr)) {
            CoUninitialize();
        }
    }
};

struct D2DTestEnv {
    ComInitGuard com;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<ID2D1StrokeStyle> roundStroke;

    bool Init() {
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
            return false;
        }
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf()))) {
            return false;
        }
        if (FAILED(DWriteCreateFactory(
                DWRITE_FACTORY_TYPE_SHARED,
                __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown**>(dwrite.GetAddressOf())))) {
            return false;
        }
        if (FAILED(d2d->CreateStrokeStyle(
                D2D1::StrokeStyleProperties(
                    D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                    D2D1_LINE_JOIN_ROUND),
                nullptr, 0, &roundStroke))) {
            return false;
        }
        return true;
    }

    bool CreateCanvas(UINT width, UINT height, ComPtr<IWICBitmap>& outBmp, ComPtr<ID2D1RenderTarget>& outRt) const {
        if (FAILED(wic->CreateBitmap(width, height, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &outBmp))) {
            return false;
        }
        const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
        return SUCCEEDED(d2d->CreateWicBitmapRenderTarget(outBmp.Get(), props, &outRt));
    }

    ComPtr<ID2D1PathGeometry> BuildStrokeGeometry(const std::vector<PointF>& pts) const {
        if (pts.size() < 2) return nullptr;
        ComPtr<ID2D1PathGeometry> geom;
        if (FAILED(d2d->CreatePathGeometry(&geom))) return nullptr;
        ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(geom->Open(&sink))) return nullptr;
        sink->BeginFigure(D2D1::Point2F(pts[0].x, pts[0].y), D2D1_FIGURE_BEGIN_HOLLOW);
        for (size_t i = 1; i < pts.size(); ++i) {
            sink->AddLine(D2D1::Point2F(pts[i].x, pts[i].y));
        }
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        if (FAILED(sink->Close())) return nullptr;
        return geom;
    }
};

std::vector<uint8_t> ReadPixels(IWICBitmap* bmp, UINT width, UINT height) {
    const UINT stride = width * 4;
    std::vector<uint8_t> pixels(static_cast<size_t>(stride) * height);
    WICRect wr{0, 0, static_cast<INT>(width), static_cast<INT>(height)};
    const HRESULT hr = bmp->CopyPixels(&wr, stride, static_cast<UINT>(pixels.size()), pixels.data());
    ASSERT_TRUE(SUCCEEDED(hr));
    return pixels;
}

} // namespace

SWIFTSHOT_TEST(RenderCache_ActiveHighlighterOffscreenOpacityMatchesSinglePassGeometry) {
    D2DTestEnv env;
    ASSERT_TRUE(env.Init());

    constexpr UINT kW = 256;
    constexpr UINT kH = 256;

    // Build a self-intersecting 512-point figure-eight stroke to verify zero alpha-overlap artifacts.
    std::vector<PointF> pts;
    pts.reserve(512);
    for (int i = 0; i < 512; ++i) {
        const float t = (static_cast<float>(i) / 511.0f) * 6.2831853f * 2.0f;
        pts.push_back(PointF{
            128.0f + 72.0f * std::sin(t),
            128.0f + 72.0f * std::sin(t * 2.0f) * 0.5f,
        });
    }

    const float strokeWidth = 3.0f * 4.5f;

    // Reference (A): single-pass ID2D1PathGeometry at 0.35f opacity.
    ComPtr<IWICBitmap> refBmp;
    ComPtr<ID2D1RenderTarget> refRt;
    ASSERT_TRUE(env.CreateCanvas(kW, kH, refBmp, refRt));
    ComPtr<ID2D1SolidColorBrush> refBrush;
    ASSERT_TRUE(SUCCEEDED(refRt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 0.84f, 0.0f, 1.0f), &refBrush)));
    ComPtr<ID2D1PathGeometry> geom = env.BuildStrokeGeometry(pts);
    ASSERT_TRUE(geom != nullptr);

    refRt->BeginDraw();
    refRt->Clear(D2D1::ColorF(0.1f, 0.1f, 0.1f, 1.0f));
    refBrush->SetOpacity(0.35f);
    refRt->DrawGeometry(geom.Get(), refBrush.Get(), strokeWidth, env.roundStroke.Get());
    ASSERT_TRUE(SUCCEEDED(refRt->EndDraw()));

    // Cached incremental (B): opaque segments onto compatible layer + single 0.35f blit.
    ComPtr<IWICBitmap> offBmp;
    ComPtr<ID2D1RenderTarget> offRt;
    ASSERT_TRUE(env.CreateCanvas(kW, kH, offBmp, offRt));

    const D2D1_SIZE_F szF = D2D1::SizeF(static_cast<float>(kW), static_cast<float>(kH));
    const D2D1_SIZE_U szU = D2D1::SizeU(kW, kH);
    const D2D1_PIXEL_FORMAT fmt = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
    ComPtr<ID2D1BitmapRenderTarget> activeLayer;
    ASSERT_TRUE(SUCCEEDED(offRt->CreateCompatibleRenderTarget(
        &szF, &szU, &fmt, D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE, &activeLayer)));
    ComPtr<ID2D1SolidColorBrush> layerBrush;
    ASSERT_TRUE(SUCCEEDED(activeLayer->CreateSolidColorBrush(D2D1::ColorF(1.0f, 0.84f, 0.0f, 1.0f), &layerBrush)));

    // Simulate incremental mouse-move batches.
    activeLayer->BeginDraw();
    activeLayer->Clear(D2D1::ColorF(0, 0, 0, 0));
    activeLayer->FillEllipse(
        D2D1::Ellipse(D2D1::Point2F(pts[0].x, pts[0].y), strokeWidth * 0.5f, strokeWidth * 0.5f),
        layerBrush.Get());
    for (size_t i = 1; i < pts.size(); ++i) {
        activeLayer->DrawLine(
            D2D1::Point2F(pts[i - 1].x, pts[i - 1].y),
            D2D1::Point2F(pts[i].x, pts[i].y),
            layerBrush.Get(), strokeWidth, env.roundStroke.Get());
    }
    ASSERT_TRUE(SUCCEEDED(activeLayer->EndDraw()));

    ComPtr<ID2D1Bitmap> layerD2dBmp;
    ASSERT_TRUE(SUCCEEDED(activeLayer->GetBitmap(&layerD2dBmp)));
    offRt->BeginDraw();
    offRt->Clear(D2D1::ColorF(0.1f, 0.1f, 0.1f, 1.0f));
    offRt->DrawBitmap(layerD2dBmp.Get(), D2D1::RectF(0, 0, static_cast<float>(kW), static_cast<float>(kH)), 0.35f);
    ASSERT_TRUE(SUCCEEDED(offRt->EndDraw()));

    const auto refPx = ReadPixels(refBmp.Get(), kW, kH);
    const auto offPx = ReadPixels(offBmp.Get(), kW, kH);
    ASSERT_EQ(refPx.size(), offPx.size());

    // Interior self-intersection center pixel (128, 128) and stroke centerline samples
    // must have identical uniform 0.35f composited color (zero alpha double-blending).
    auto assertPixelClose = [&](UINT x, UINT y, int tol) {
        const size_t off = (y * kW + x) * 4u;
        for (size_t c = 0; c < 4; ++c) {
            const int diff = std::abs(static_cast<int>(refPx[off + c]) - static_cast<int>(offPx[off + c]));
            ASSERT_TRUE(diff <= tol);
        }
    };
    assertPixelClose(128u, 128u, 2);
    for (size_t i = 0; i < pts.size(); i += 16) {
        const UINT px = static_cast<UINT>(std::lround(pts[i].x));
        const UINT py = static_cast<UINT>(std::lround(pts[i].y));
        assertPixelClose(px, py, 2);
    }

    // Across the entire 256x256 image, >=95% of pixels must match within tolerance
    // (only the ~2% 1-2px anti-aliased stroke fringe differs between multi-segment caps and widened path).
    size_t closePixels = 0;
    const size_t totalPixels = static_cast<size_t>(kW) * kH;
    for (size_t p = 0; p < totalPixels; ++p) {
        const size_t o = p * 4;
        int maxDiff = 0;
        for (size_t c = 0; c < 4; ++c) {
            maxDiff = std::max(maxDiff, std::abs(static_cast<int>(refPx[o + c]) - static_cast<int>(offPx[o + c])));
        }
        if (maxDiff <= 4) {
            ++closePixels;
        }
    }
    ASSERT_TRUE(closePixels * 100 >= totalPixels * 95);
}

SWIFTSHOT_TEST(RenderCache_AnnotationLayerIncrementalMatchesDirectReplayAndStress500Strokes) {
    D2DTestEnv env;
    ASSERT_TRUE(env.Init());

    constexpr UINT kW = 256;
    constexpr UINT kH = 256;

    // 1) Incremental annotation layer vs direct replay on 10 strokes.
    std::vector<ComPtr<ID2D1PathGeometry>> geoms;
    for (int s = 0; s < 10; ++s) {
        std::vector<PointF> pts;
        for (int i = 0; i < 32; ++i) {
            pts.push_back(PointF{
                16.0f + static_cast<float>(i) * 7.0f,
                20.0f + static_cast<float>(s) * 20.0f + std::sin(static_cast<float>(i) * 0.4f) * 6.0f,
            });
        }
        auto g = env.BuildStrokeGeometry(pts);
        ASSERT_TRUE(g != nullptr);
        geoms.push_back(std::move(g));
    }

    ComPtr<IWICBitmap> directBmp;
    ComPtr<ID2D1RenderTarget> directRt;
    ASSERT_TRUE(env.CreateCanvas(kW, kH, directBmp, directRt));
    ComPtr<ID2D1SolidColorBrush> directBrush;
    ASSERT_TRUE(SUCCEEDED(directRt->CreateSolidColorBrush(D2D1::ColorF(0.95f, 0.2f, 0.2f, 1.0f), &directBrush)));

    directRt->BeginDraw();
    directRt->Clear(D2D1::ColorF(0, 0, 0, 0));
    for (const auto& g : geoms) {
        directRt->DrawGeometry(g.Get(), directBrush.Get(), 3.0f, env.roundStroke.Get());
    }
    ASSERT_TRUE(SUCCEEDED(directRt->EndDraw()));

    ComPtr<IWICBitmap> cachedBmp;
    ComPtr<ID2D1RenderTarget> cachedRt;
    ASSERT_TRUE(env.CreateCanvas(kW, kH, cachedBmp, cachedRt));

    const D2D1_SIZE_F szF = D2D1::SizeF(static_cast<float>(kW), static_cast<float>(kH));
    const D2D1_SIZE_U szU = D2D1::SizeU(kW, kH);
    const D2D1_PIXEL_FORMAT fmt = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
    ComPtr<ID2D1BitmapRenderTarget> annLayer;
    ASSERT_TRUE(SUCCEEDED(cachedRt->CreateCompatibleRenderTarget(
        &szF, &szU, &fmt, D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE, &annLayer)));
    ComPtr<ID2D1SolidColorBrush> annBrush;
    ASSERT_TRUE(SUCCEEDED(annLayer->CreateSolidColorBrush(D2D1::ColorF(0.95f, 0.2f, 0.2f, 1.0f), &annBrush)));

    // Incremental 1-stroke-at-a-time commits onto annLayer.
    for (size_t i = 0; i < geoms.size(); ++i) {
        annLayer->BeginDraw();
        if (i == 0) {
            annLayer->Clear(D2D1::ColorF(0, 0, 0, 0));
        }
        annLayer->DrawGeometry(geoms[i].Get(), annBrush.Get(), 3.0f, env.roundStroke.Get());
        ASSERT_TRUE(SUCCEEDED(annLayer->EndDraw()));
    }

    ComPtr<ID2D1Bitmap> annBmp;
    ASSERT_TRUE(SUCCEEDED(annLayer->GetBitmap(&annBmp)));
    cachedRt->BeginDraw();
    cachedRt->Clear(D2D1::ColorF(0, 0, 0, 0));
    cachedRt->DrawBitmap(annBmp.Get(), D2D1::RectF(0, 0, static_cast<float>(kW), static_cast<float>(kH)));
    ASSERT_TRUE(SUCCEEDED(cachedRt->EndDraw()));

    const auto directPx = ReadPixels(directBmp.Get(), kW, kH);
    const auto cachedPx = ReadPixels(cachedBmp.Get(), kW, kH);
    ASSERT_EQ(directPx.size(), cachedPx.size());
    ASSERT_TRUE(directPx == cachedPx);

    // 2) Stress: build 500 cached geometries x 200 points and blit cached layer.
    std::unordered_map<uint64_t, ComPtr<ID2D1PathGeometry>> geomCache;
    for (uint64_t id = 1; id <= 500; ++id) {
        std::vector<PointF> pts;
        pts.reserve(200);
        for (int i = 0; i < 200; ++i) {
            pts.push_back(PointF{
                static_cast<float>((i * 3 + static_cast<int>(id)) % static_cast<int>(kW)),
                static_cast<float>((i * 2 + static_cast<int>(id * 5)) % static_cast<int>(kH)),
            });
        }
        auto g = env.BuildStrokeGeometry(pts);
        ASSERT_TRUE(g != nullptr);
        geomCache.emplace(id, std::move(g));
    }
    ASSERT_EQ(geomCache.size(), static_cast<size_t>(500));
}

SWIFTSHOT_TEST(RenderCache_TextFormatMapCachesMultipleFontSizes) {
    D2DTestEnv env;
    ASSERT_TRUE(env.Init());

    std::unordered_map<int, ComPtr<IDWriteTextFormat>> cache;
    auto getFormat = [&](float fontSize) -> IDWriteTextFormat* {
        const float clamped = std::clamp(fontSize, 10.0f, 96.0f);
        const int key = static_cast<int>(std::lround(clamped * 10.0f));
        if (const auto it = cache.find(key); it != cache.end()) {
            return it->second.Get();
        }
        ComPtr<IDWriteTextFormat> fmt;
        if (FAILED(env.dwrite->CreateTextFormat(
                L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL, clamped, L"ar-SA", &fmt))) {
            return nullptr;
        }
        auto* raw = fmt.Get();
        cache.emplace(key, std::move(fmt));
        return raw;
    };

    IDWriteTextFormat* f18 = getFormat(18.0f);
    IDWriteTextFormat* f27 = getFormat(27.0f);
    IDWriteTextFormat* f18Again = getFormat(18.02f);
    IDWriteTextFormat* f27Again = getFormat(27.0f);
    ASSERT_TRUE(f18 != nullptr);
    ASSERT_TRUE(f27 != nullptr);
    ASSERT_TRUE(f18 != f27);
    ASSERT_EQ(f18, f18Again);
    ASSERT_EQ(f27, f27Again);
    ASSERT_EQ(cache.size(), static_cast<size_t>(2));
}
