#include "app/OverlayWindow.hpp"

#include "app/ImageExportService.hpp"
#include "core/ToolbarPositioner.hpp"

#include <ShObjIdl.h>
#include <dwmapi.h>
#include <wincodec.h>
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>

using Microsoft::WRL::ComPtr;

namespace swiftshot {

namespace {

constexpr wchar_t kOverlayClassName[] = L"SwiftShotOverlayWindow";
constexpr int kBtnSize = 32;
constexpr int kBarPad = 3;
constexpr int kVertBarW = kBtnSize + kBarPad * 2;        // 38
constexpr int kVertBarH = kBtnSize * 9 + kBarPad * 2 + 8; // 7 tools + color + undo
constexpr int kHorizBarW = kBtnSize * 4 + kBarPad * 2 + 8; // Copy, Save, Fullscreen, Close
constexpr int kHorizBarH = kBtnSize + kBarPad * 2;        // 38
constexpr int kHandleSize = 6;
constexpr UINT kInlineEditId = 4001;

constexpr int kPickerW = 236;
constexpr int kPickerH = 258;
constexpr int kSvX = 12;
constexpr int kSvY = 12;
constexpr int kSvW = 184;
constexpr int kSvH = 140;
constexpr int kHueX = 204;
constexpr int kHueY = 12;
constexpr int kHueW = 20;
constexpr int kHueH = 140;
constexpr int kSwatchStartX = 12;
constexpr int kSwatchStartY = 162;
constexpr int kSwatchW = 24;
constexpr int kSwatchH = 20;
constexpr int kSwatchGap = 3;
constexpr int kOkBtnX = 156;
constexpr int kOkBtnY = 216;
constexpr int kOkBtnW = 68;
constexpr int kOkBtnH = 28;

constexpr std::array<ColorRgba, 16> kPalette = {
    // Row 1
    ColorRgba{0xFF, 0x2D, 0x2D, 0xFF}, // Red
    ColorRgba{0xFF, 0x7A, 0x00, 0xFF}, // Orange
    ColorRgba{0xFF, 0xD6, 0x00, 0xFF}, // Yellow
    ColorRgba{0x22, 0xC5, 0x5E, 0xFF}, // Green
    ColorRgba{0x06, 0xB6, 0xD4, 0xFF}, // Cyan
    ColorRgba{0x3B, 0x82, 0xF6, 0xFF}, // Blue
    ColorRgba{0x58, 0x65, 0xF2, 0xFF}, // Blurple
    ColorRgba{0xA8, 0x55, 0xF7, 0xFF}, // Purple
    // Row 2
    ColorRgba{0xEC, 0x48, 0x99, 0xFF}, // Pink
    ColorRgba{0x99, 0x1B, 0x1B, 0xFF}, // Dark Red
    ColorRgba{0x15, 0x80, 0x3D, 0xFF}, // Dark Green
    ColorRgba{0x1D, 0x4E, 0xD8, 0xFF}, // Dark Blue
    ColorRgba{0xFF, 0xFF, 0xFF, 0xFF}, // White
    ColorRgba{0x94, 0x9B, 0xA4, 0xFF}, // Gray
    ColorRgba{0x31, 0x33, 0x38, 0xFF}, // Slate
    ColorRgba{0x00, 0x00, 0x00, 0xFF}, // Black
};

bool ContainsArabic(const std::wstring& s) {
    for (wchar_t ch : s) {
        if ((ch >= 0x0600 && ch <= 0x06FF) || (ch >= 0x0750 && ch <= 0x077F) || (ch >= 0xFB50 && ch <= 0xFEFF)) {
            return true;
        }
    }
    return false;
}

D2D1_RECT_F ToRectF(const IntRect& r) {
    return D2D1::RectF(
        static_cast<float>(r.x),
        static_cast<float>(r.y),
        static_cast<float>(r.right()),
        static_cast<float>(r.bottom()));
}

D2D1_COLOR_F HexColor(uint32_t rgb, float a = 1.0f) {
    return D2D1::ColorF(
        static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
        static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
        static_cast<float>(rgb & 0xFF) / 255.0f,
        a);
}

void DrawRoundedFilled(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const D2D1_RECT_F& rect, float radius, D2D1_COLOR_F color) {
    brush->SetColor(color);
    rt->FillRoundedRectangle(D2D1::RoundedRect(rect, radius, radius), brush);
}

void DrawRoundedBorder(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const D2D1_RECT_F& rect, float radius, D2D1_COLOR_F color, float width = 1.0f) {
    brush->SetColor(color);
    rt->DrawRoundedRectangle(D2D1::RoundedRect(rect, radius, radius), brush, width);
}

float QueryMonitorScale(HMONITOR hMon) {
    if (hMon) {
        using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
        static GetDpiForMonitorFn s_getDpi = []() -> GetDpiForMonitorFn {
            HMODULE mod = LoadLibraryExW(L"Shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            return mod ? reinterpret_cast<GetDpiForMonitorFn>(GetProcAddress(mod, "GetDpiForMonitor")) : nullptr;
        }();
        if (s_getDpi) {
            UINT dpiX = 96;
            UINT dpiY = 96;
            if (SUCCEEDED(s_getDpi(hMon, 0 /* MDT_EFFECTIVE_DPI */, &dpiX, &dpiY)) && dpiX > 0) {
                return std::clamp(static_cast<float>(dpiX) / 96.0f, 1.0f, 3.0f);
            }
        }
    }
    const UINT sysDpi = GetDpiForSystem();
    return (sysDpi > 0) ? std::clamp(static_cast<float>(sysDpi) / 96.0f, 1.0f, 3.0f) : 1.0f;
}

} // namespace

OverlayWindow::OverlayWindow(
    IntRect virtualBounds,
    PixelBuffer capture,
    AppSettings settings,
    std::function<void()> onClosed,
    std::function<void(const std::wstring&, const std::wstring&)> onNotify,
    bool initialFullScreen)
    : _virtualBounds(virtualBounds)
    , _capture(std::move(capture))
    , _settings(std::move(settings))
    , _onClosed(std::move(onClosed))
    , _onNotify(std::move(onNotify))
    , _activeColor(ColorRgba::FromHex(_settings.defaultColorHex))
    , _initialFullScreen(initialFullScreen) {
    const auto hsv = _activeColor.ToHsv();
    _pickerHue = hsv.h;
    _pickerSat = hsv.s;
    _pickerVal = hsv.v;
    _penCursor = CreatePenCursor();
    POINT cursor{};
    GetCursorPos(&cursor);
    _uiScale = QueryMonitorScale(MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY));
}

OverlayWindow::~OverlayWindow() {
    _onClosed = nullptr; // Do not re-enter owner cleanup/callbacks during destructor.
    CloseSafely();
    _penCursor = nullptr;
    if (_textEditFont) {
        DeleteObject(_textEditFont);
        _textEditFont = nullptr;
    }
    if (_textEditBg) {
        DeleteObject(_textEditBg);
        _textEditBg = nullptr;
    }
    if (_textEditLightBg) {
        DeleteObject(_textEditLightBg);
        _textEditLightBg = nullptr;
    }
}

int OverlayWindow::Scaled(int logical) const noexcept {
    return std::max(1, static_cast<int>(std::lround(static_cast<float>(logical) * _uiScale)));
}

float OverlayWindow::ScaledF(float logical) const noexcept {
    return logical * _uiScale;
}

bool OverlayWindow::EnsureWorkingBuffer() {
    if (!_workingBuffer.empty()) {
        return true;
    }
    _workingBuffer = _capture.DeepCopy();
    return !_workingBuffer.empty();
}

IDWriteTextFormat* OverlayWindow::GetAnnotationTextFormat(float fontSize) {
    const float clamped = std::clamp(fontSize, 10.0f, 96.0f);
    const int key = static_cast<int>(std::lround(clamped * 10.0f));
    if (const auto it = _annotationTextFormats.find(key); it != _annotationTextFormats.end()) {
        return it->second.Get();
    }
    if (!_dwriteFactory) {
        return nullptr;
    }
    if (_annotationTextFormats.size() >= 32) {
        _annotationTextFormats.clear();
    }
    ComPtr<IDWriteTextFormat> fmt;
    if (FAILED(_dwriteFactory->CreateTextFormat(
            L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, clamped, L"ar-SA", &fmt))) {
        return nullptr;
    }
    auto* raw = fmt.Get();
    _annotationTextFormats.emplace(key, std::move(fmt));
    return raw;
}

void OverlayWindow::ResetActiveStrokeState() noexcept {
    _activeStrokeDrawnPoints = 0;
    _activeStrokeHasContent = false;
}

void OverlayWindow::ClearAnnotations() {
    _undoStack.Clear();
    _strokeGeometries.clear();
    _annotationLayerDirty = true;
    _annotationLayerHasContent = false;
    _cachedAnnotationCount = 0;
}

void OverlayWindow::InvalidateAnnotationLayerIfHasText() {
    const bool hasText = std::any_of(
        _undoStack.Items().begin(), _undoStack.Items().end(),
        [](const AnnotationItem& item) { return item.tool == ToolKind::Text; });
    if (hasText) {
        _annotationLayerDirty = true;
        _cachedAnnotationCount = 0;
    }
}

ComPtr<ID2D1PathGeometry> OverlayWindow::BuildStrokeGeometry(const std::vector<PointF>& points) const {
    if (!_d2dFactory || points.size() < 2) {
        return nullptr;
    }
    ComPtr<ID2D1PathGeometry> geom;
    if (FAILED(_d2dFactory->CreatePathGeometry(&geom))) {
        return nullptr;
    }
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geom->Open(&sink))) {
        return nullptr;
    }
    sink->BeginFigure(D2D1::Point2F(points[0].x, points[0].y), D2D1_FIGURE_BEGIN_HOLLOW);
    for (size_t i = 1; i < points.size(); ++i) {
        sink->AddLine(D2D1::Point2F(points[i].x, points[i].y));
    }
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    if (FAILED(sink->Close())) {
        return nullptr;
    }
    return geom;
}

ComPtr<ID2D1PathGeometry> OverlayWindow::GetOrCreateStrokeGeometry(const AnnotationItem& item) {
    if (item.points.size() < 2) {
        return nullptr;
    }
    if (item.id != 0) {
        if (const auto it = _strokeGeometries.find(item.id); it != _strokeGeometries.end()) {
            return it->second;
        }
    }
    ComPtr<ID2D1PathGeometry> geom = BuildStrokeGeometry(item.points);
    if (geom && item.id != 0) {
        if (_strokeGeometries.size() > _undoStack.Items().size() + 64) {
            _strokeGeometries.clear();
        }
        _strokeGeometries.emplace(item.id, geom);
    }
    return geom;
}

bool OverlayWindow::EnsureAnnotationLayer() {
    if (_annotationLayer && _annotationLayerBrush) {
        return true;
    }
    if (!_rt || _virtualBounds.width <= 0 || _virtualBounds.height <= 0) {
        return false;
    }
    const D2D1_SIZE_F desiredSize = D2D1::SizeF(
        static_cast<float>(_virtualBounds.width),
        static_cast<float>(_virtualBounds.height));
    const D2D1_SIZE_U desiredPixelSize = D2D1::SizeU(
        static_cast<UINT32>(_virtualBounds.width),
        static_cast<UINT32>(_virtualBounds.height));
    const D2D1_PIXEL_FORMAT desiredFormat = D2D1::PixelFormat(
        DXGI_FORMAT_B8G8R8A8_UNORM,
        D2D1_ALPHA_MODE_PREMULTIPLIED);
    ComPtr<ID2D1BitmapRenderTarget> layer;
    if (FAILED(_rt->CreateCompatibleRenderTarget(
            &desiredSize, &desiredPixelSize, &desiredFormat,
            D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE, &layer))) {
        return false;
    }
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(layer->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &brush))) {
        return false;
    }
    _annotationLayer = std::move(layer);
    _annotationLayerBrush = std::move(brush);
    _annotationLayerDirty = true;
    _annotationLayerHasContent = false;
    _cachedAnnotationCount = 0;
    return true;
}

bool OverlayWindow::SyncAnnotationLayer() {
    const auto& items = _undoStack.Items();
    bool hasRenderable = false;
    for (const auto& item : items) {
        if (item.tool != ToolKind::Pixelate) {
            hasRenderable = true;
            break;
        }
    }
    if (!hasRenderable) {
        _annotationLayerDirty = false;
        _annotationLayerHasContent = false;
        _cachedAnnotationCount = items.size();
        return true;
    }

    if (!EnsureAnnotationLayer()) {
        return false;
    }

    const bool fullRebuild = _annotationLayerDirty || !_annotationLayerHasContent || (_cachedAnnotationCount > items.size());
    if (!fullRebuild && _cachedAnnotationCount == items.size()) {
        return true;
    }

    const size_t startIdx = fullRebuild ? 0 : _cachedAnnotationCount;
    if (!fullRebuild) {
        bool hasNewRenderable = false;
        for (size_t i = startIdx; i < items.size(); ++i) {
            if (items[i].tool != ToolKind::Pixelate) {
                hasNewRenderable = true;
                break;
            }
        }
        if (!hasNewRenderable) {
            _cachedAnnotationCount = items.size();
            return true;
        }
    }
    _annotationLayer->BeginDraw();
    _annotationLayer->SetTransform(D2D1::Matrix3x2F::Identity());
    if (fullRebuild) {
        _annotationLayer->Clear(D2D1::ColorF(0, 0, 0, 0));
    }
    for (size_t i = startIdx; i < items.size(); ++i) {
        if (items[i].tool != ToolKind::Pixelate) {
            RenderAnnotation(_annotationLayer.Get(), _annotationLayerBrush.Get(), items[i], 0.0f, 0.0f, _selection);
        }
    }
    const HRESULT hr = _annotationLayer->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        DiscardDeviceResources();
        if (_hwnd) {
            InvalidateRect(_hwnd, nullptr, FALSE);
        }
        return false;
    }
    if (FAILED(hr)) {
        _annotationLayerDirty = true;
        return false;
    }

    _annotationLayerDirty = false;
    _annotationLayerHasContent = true;
    _cachedAnnotationCount = items.size();
    return true;
}

bool OverlayWindow::EnsureActiveStrokeLayer() {
    if (_activeStrokeLayer && _activeStrokeBrush) {
        return true;
    }
    if (!_rt || _virtualBounds.width <= 0 || _virtualBounds.height <= 0) {
        return false;
    }
    const D2D1_SIZE_F desiredSize = D2D1::SizeF(
        static_cast<float>(_virtualBounds.width),
        static_cast<float>(_virtualBounds.height));
    const D2D1_SIZE_U desiredPixelSize = D2D1::SizeU(
        static_cast<UINT32>(_virtualBounds.width),
        static_cast<UINT32>(_virtualBounds.height));
    const D2D1_PIXEL_FORMAT desiredFormat = D2D1::PixelFormat(
        DXGI_FORMAT_B8G8R8A8_UNORM,
        D2D1_ALPHA_MODE_PREMULTIPLIED);
    ComPtr<ID2D1BitmapRenderTarget> layer;
    if (FAILED(_rt->CreateCompatibleRenderTarget(
            &desiredSize, &desiredPixelSize, &desiredFormat,
            D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE, &layer))) {
        return false;
    }
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(layer->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &brush))) {
        return false;
    }
    _activeStrokeLayer = std::move(layer);
    _activeStrokeBrush = std::move(brush);
    ResetActiveStrokeState();
    return true;
}

bool OverlayWindow::SyncActiveStrokeLayer() {
    if (!_activeItem ||
        (_activeItem->tool != ToolKind::Pen && _activeItem->tool != ToolKind::Highlighter)) {
        return false;
    }
    const auto& pts = _activeItem->points;
    if (pts.empty()) {
        return false;
    }
    if (!EnsureActiveStrokeLayer()) {
        return false;
    }
    if (_activeStrokeDrawnPoints > pts.size()) {
        ResetActiveStrokeState();
    }
    if (_activeStrokeDrawnPoints == pts.size() && _activeStrokeHasContent) {
        return true;
    }

    const bool isHighlighter = (_activeItem->tool == ToolKind::Highlighter);
    const float strokeWidth = isHighlighter ? (_activeItem->strokeWidth * 4.5f) : _activeItem->strokeWidth;
    const ColorRgba c = _activeItem->color;

    _activeStrokeLayer->BeginDraw();
    _activeStrokeLayer->SetTransform(D2D1::Matrix3x2F::Identity());
    if (_activeStrokeDrawnPoints == 0) {
        _activeStrokeLayer->Clear(D2D1::ColorF(0, 0, 0, 0));
    }
    // Draw opaque RGB onto the offscreen layer; final alpha (0.35f for Highlighter) is applied on blit.
    _activeStrokeBrush->SetColor(D2D1::ColorF(
        static_cast<float>(c.r) / 255.0f,
        static_cast<float>(c.g) / 255.0f,
        static_cast<float>(c.b) / 255.0f,
        1.0f));
    _activeStrokeBrush->SetOpacity(1.0f);

    if (_activeStrokeDrawnPoints == 0) {
        const float r = strokeWidth * 0.5f;
        _activeStrokeLayer->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(pts[0].x, pts[0].y), r, r),
            _activeStrokeBrush.Get());
    }
    const size_t startIdx = std::max<size_t>(1, _activeStrokeDrawnPoints);
    for (size_t i = startIdx; i < pts.size(); ++i) {
        _activeStrokeLayer->DrawLine(
            D2D1::Point2F(pts[i - 1].x, pts[i - 1].y),
            D2D1::Point2F(pts[i].x, pts[i].y),
            _activeStrokeBrush.Get(),
            strokeWidth,
            _roundStroke.Get());
    }

    const HRESULT hr = _activeStrokeLayer->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        DiscardDeviceResources();
        if (_hwnd) {
            InvalidateRect(_hwnd, nullptr, FALSE);
        }
        return false;
    }
    if (FAILED(hr)) {
        ResetActiveStrokeState();
        return false;
    }

    _activeStrokeDrawnPoints = pts.size();
    _activeStrokeHasContent = true;
    return true;
}

void OverlayWindow::UpdateInlineTextDirection() {
    if (!_textEdit) return;
    const int len = GetWindowTextLengthW(_textEdit);
    bool wantRtl = false;
    if (len > 0) {
        std::wstring text(static_cast<size_t>(len), L'\0');
        GetWindowTextW(_textEdit, text.data(), len + 1);
        wantRtl = ContainsArabic(text);
    }
    if (wantRtl == _inlineTextRtl) return;
    _inlineTextRtl = wantRtl;
    LONG_PTR ex = GetWindowLongPtrW(_textEdit, GWL_EXSTYLE);
    if (wantRtl) {
        ex |= (WS_EX_RTLREADING | WS_EX_RIGHT);
    } else {
        ex &= ~(WS_EX_RTLREADING | WS_EX_RIGHT);
    }
    SetWindowLongPtrW(_textEdit, GWL_EXSTYLE, ex);
    SetWindowPos(_textEdit, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    InvalidateRect(_textEdit, nullptr, TRUE);
}

HCURSOR OverlayWindow::CreatePenCursor() {
    // Use Windows' native top-left DPI-aware pen cursor (aero_pen / OCR_PEN).
    HCURSOR hPen = static_cast<HCURSOR>(LoadImageW(
        nullptr, MAKEINTRESOURCEW(32631), IMAGE_CURSOR, 0, 0, LR_SHARED | LR_DEFAULTSIZE));
    return hPen ? hPen : LoadCursorW(nullptr, IDC_ARROW);
}

D2D1_COLOR_F OverlayWindow::ToD2D(ColorRgba c, float alphaScale) {
    return D2D1::ColorF(
        static_cast<float>(c.r) / 255.0f,
        static_cast<float>(c.g) / 255.0f,
        static_cast<float>(c.b) / 255.0f,
        (static_cast<float>(c.a) / 255.0f) * alphaScale);
}

bool OverlayWindow::Show() {
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WindowProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_CROSS);
        wc.lpszClassName = kOverlayClassName;
        if (!RegisterClassExW(&wc)) {
            return false;
        }
        registered = true;
    }

    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, _d2dFactory.GetAddressOf()))) {
        return false;
    }
    if (FAILED(DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED,
            __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(_dwriteFactory.GetAddressOf())))) {
        return false;
    }

    const float dashes[] = {4.0f, 3.0f};
    _d2dFactory->CreateStrokeStyle(
        D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT,
            D2D1_LINE_JOIN_MITER, 10.0f, D2D1_DASH_STYLE_CUSTOM),
        dashes, 2, &_dashedStroke);

    _d2dFactory->CreateStrokeStyle(
        D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
            D2D1_LINE_JOIN_ROUND),
        nullptr, 0, &_roundStroke);

    _dwriteFactory->CreateTextFormat(
        L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, 11.5f, L"en-us", &_badgeFormat);

    (void)GetAnnotationTextFormat(18.0f * _uiScale);

    // Pre-build static vector icon geometries centered at (0,0) so WM_PAINT allocates zero COM objects.
    if (SUCCEEDED(_d2dFactory->CreatePathGeometry(&_penGlyphGeom))) {
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(_penGlyphGeom->Open(&sink))) {
            sink->BeginFigure(D2D1::Point2F(-6.0f, 6.0f), D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddLine(D2D1::Point2F(-4.5f, 2.2f));
            sink->AddLine(D2D1::Point2F(3.0f, -5.3f));
            sink->AddLine(D2D1::Point2F(5.3f, -3.0f));
            sink->AddLine(D2D1::Point2F(-2.2f, 4.5f));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (FAILED(sink->Close())) _penGlyphGeom.Reset();
        } else {
            _penGlyphGeom.Reset();
        }
    }
    if (SUCCEEDED(_d2dFactory->CreatePathGeometry(&_hlBodyGeom)) &&
        SUCCEEDED(_d2dFactory->CreatePathGeometry(&_hlTipGeom))) {
        ComPtr<ID2D1GeometrySink> bs;
        ComPtr<ID2D1GeometrySink> ts;
        if (SUCCEEDED(_hlBodyGeom->Open(&bs)) && SUCCEEDED(_hlTipGeom->Open(&ts))) {
            bs->BeginFigure(D2D1::Point2F(-3.5f, 2.5f), D2D1_FIGURE_BEGIN_HOLLOW);
            bs->AddLine(D2D1::Point2F(2.5f, -5.5f));
            bs->AddLine(D2D1::Point2F(6.0f, -2.0f));
            bs->AddLine(D2D1::Point2F(0.0f, 6.0f));
            bs->EndFigure(D2D1_FIGURE_END_CLOSED);

            ts->BeginFigure(D2D1::Point2F(-3.5f, 2.5f), D2D1_FIGURE_BEGIN_HOLLOW);
            ts->AddLine(D2D1::Point2F(-6.0f, 5.5f));
            ts->AddLine(D2D1::Point2F(-3.0f, 6.0f));
            ts->AddLine(D2D1::Point2F(0.0f, 6.0f));
            ts->EndFigure(D2D1_FIGURE_END_CLOSED);

            if (FAILED(bs->Close()) || FAILED(ts->Close())) {
                _hlBodyGeom.Reset();
                _hlTipGeom.Reset();
            }
        } else {
            _hlBodyGeom.Reset();
            _hlTipGeom.Reset();
        }
    }

    _hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kOverlayClassName,
        L"SwiftShot Overlay",
        WS_POPUP,
        _virtualBounds.x,
        _virtualBounds.y,
        _virtualBounds.width,
        _virtualBounds.height,
        nullptr,
        nullptr,
        hInst,
        this);

    if (!_hwnd) {
        return false;
    }

    if (_initialFullScreen) {
        SelectFullScreen(false);
    }
    Render();
    if (_captureBitmapFailed) {
        if (_onNotify) {
            _onNotify(L"SwiftShot", L"دقة الشاشات تتجاوز الحد الأقصى لكرت الشاشة.");
        }
        _onClosed = nullptr; // Caller owns destruction when Show() returns false.
        CloseSafely();
        return false;
    }
    SetWindowPos(
        _hwnd, HWND_TOPMOST,
        _virtualBounds.x, _virtualBounds.y, _virtualBounds.width, _virtualBounds.height,
        SWP_SHOWWINDOW);
    UpdateWindow(_hwnd);
    SetForegroundWindow(_hwnd);
    SetFocus(_hwnd);
    return true;
}

void OverlayWindow::CloseSafely() {
    if (_closing || !_hwnd) {
        return;
    }
    _closing = true;
    CancelInlineText();
    HWND h = _hwnd;
    DestroyWindow(h);
}

bool OverlayWindow::CreateDeviceResources() {
    if (_rt) {
        return true;
    }
    if (!_hwnd || !_d2dFactory) {
        return false;
    }
    RECT rc{};
    GetClientRect(_hwnd, &rc);
    const D2D1_SIZE_U size = D2D1::SizeU(
        static_cast<UINT32>(std::max<LONG>(1, rc.right - rc.left)),
        static_cast<UINT32>(std::max<LONG>(1, rc.bottom - rc.top)));

    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);

    HRESULT hr = _d2dFactory->CreateHwndRenderTarget(
        props,
        D2D1::HwndRenderTargetProperties(_hwnd, size),
        &_rt);
    if (FAILED(hr)) {
        return false;
    }

    _rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &_brush);
    RebuildCaptureBitmap();
    return true;
}

void OverlayWindow::RebuildCaptureBitmap() {
    _captureBitmap.Reset();
    _captureBitmapFailed = false;
    const PixelBuffer& src = ActiveBuffer();
    if (!_rt || src.empty()) {
        return;
    }
    const UINT32 maxDim = _rt->GetMaximumBitmapSize();
    if (static_cast<UINT32>(src.width) > maxDim || static_cast<UINT32>(src.height) > maxDim) {
        _captureBitmapFailed = true;
        return;
    }
    D2D1_BITMAP_PROPERTIES bmpProps = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        96.0f, 96.0f);
    const HRESULT hr = _rt->CreateBitmap(
        D2D1::SizeU(static_cast<UINT32>(src.width), static_cast<UINT32>(src.height)),
        src.pixels.data(),
        static_cast<UINT32>(src.stride),
        bmpProps,
        &_captureBitmap);
    if (FAILED(hr) || !_captureBitmap) {
        _captureBitmapFailed = true;
    }
}

void OverlayWindow::DiscardDeviceResources() {
    _svBitmap.Reset();
    _hueBitmap.Reset();
    _svBitmapHue = -1.0f;
    _captureBitmap.Reset();
    _annotationLayerBrush.Reset();
    _annotationLayer.Reset();
    _annotationLayerDirty = true;
    _annotationLayerHasContent = false;
    _cachedAnnotationCount = 0;
    _activeStrokeBrush.Reset();
    _activeStrokeLayer.Reset();
    ResetActiveStrokeState();
    _strokeGeometries.clear();
    _brush.Reset();
    _rt.Reset();
}

void OverlayWindow::ReleaseHeavyResources() {
    DiscardDeviceResources();
    _penGlyphGeom.Reset();
    _hlBodyGeom.Reset();
    _hlTipGeom.Reset();
    _dashedStroke.Reset();
    _roundStroke.Reset();
    _badgeFormat.Reset();
    _annotationTextFormats.clear();
    _dwriteFactory.Reset();
    _d2dFactory.Reset();
    _workingBuffer.Clear();
    _capture.Clear();
    _undoStack.Clear();
}

LRESULT CALLBACK OverlayWindow::WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    OverlayWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<OverlayWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->_hwnd = hwnd;
    } else {
        self = reinterpret_cast<OverlayWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self) {
        return self->HandleMessage(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT OverlayWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(_hwnd, &ps);
            Render();
            EndPaint(_hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_DPICHANGED: {
            const auto* suggested = reinterpret_cast<const RECT*>(lParam);
            if (suggested) {
                SetWindowPos(
                    _hwnd, HWND_TOPMOST,
                    _virtualBounds.x, _virtualBounds.y, _virtualBounds.width, _virtualBounds.height,
                    SWP_NOACTIVATE);
            }
            return 0;
        }
        case WM_LBUTTONDOWN:
            OnLButtonDown(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            return 0;
        case WM_MOUSEMOVE:
            OnMouseMove(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            return 0;
        case WM_MOUSELEAVE:
            if (_hoverVIndex != -1 || _hoverHIndex != -1 || _hoverColorIndex != -1) {
                _hoverVIndex = -1;
                _hoverHIndex = -1;
                _hoverColorIndex = -1;
                InvalidateRect(_hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONUP:
            OnLButtonUp(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            return 0;
        case WM_RBUTTONDOWN:
            if (_modalDialogOpen) {
                return 0;
            }
            if (_colorPopoverOpen) {
                _colorPopoverOpen = false;
                _draggingSv = false;
                _draggingHue = false;
                if (GetCapture() == _hwnd) {
                    ReleaseCapture();
                }
                InvalidateRect(_hwnd, nullptr, FALSE);
            } else {
                CloseSafely();
            }
            return 0;
        case WM_KEYDOWN:
            OnKeyDown(wParam);
            return 0;
        case WM_CAPTURECHANGED:
            _draggingSv = false;
            _draggingHue = false;
            _isSelecting = false;
            _pendingReselect = false;
            _isMovingSelection = false;
            _activeResizeHandle = -1;
            if (_isDrawing) {
                _isDrawing = false;
                _activeItem.reset();
                ResetActiveStrokeState();
            }
            InvalidateRect(_hwnd, nullptr, FALSE);
            return 0;
        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT) {
                POINT pt{};
                GetCursorPos(&pt);
                ScreenToClient(_hwnd, &pt);
                UpdateCursor(pt.x, pt.y);
                return TRUE;
            }
            break;
        case WM_CTLCOLOREDIT: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetTextColor(hdc, RGB(_activeColor.r, _activeColor.g, _activeColor.b));
            // Switch to a light background when typing in black/dark ink so text remains legible.
            const int luma = 299 * _activeColor.r + 587 * _activeColor.g + 114 * _activeColor.b;
            if (luma < 70000) {
                SetBkColor(hdc, RGB(0xF2, 0xF3, 0xF5));
                if (!_textEditLightBg) {
                    _textEditLightBg = CreateSolidBrush(RGB(0xF2, 0xF3, 0xF5));
                }
                return reinterpret_cast<LRESULT>(_textEditLightBg);
            }
            SetBkColor(hdc, RGB(0x1E, 0x1F, 0x22));
            if (!_textEditBg) {
                _textEditBg = CreateSolidBrush(RGB(0x1E, 0x1F, 0x22));
            }
            return reinterpret_cast<LRESULT>(_textEditBg);
        }
        case WM_COMMAND:
            if (HIWORD(wParam) == EN_CHANGE && LOWORD(wParam) == kInlineEditId) {
                UpdateInlineTextDirection();
                return 0;
            }
            break;
        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE) {
                if (!_modalDialogOpen && !_textEdit && !_hasSelection) {
                    CloseSafely();
                    return 0;
                }
                if (_hwnd && GetCapture() == _hwnd) {
                    ReleaseCapture();
                }
            }
            break;
        case WM_CLOSE:
            if (_modalDialogOpen) {
                return 0;
            }
            CloseSafely();
            return 0;
        case WM_NCDESTROY: {
            if (_alive) {
                *_alive = false;
            }
            SetWindowLongPtrW(_hwnd, GWLP_USERDATA, 0);
            _hwnd = nullptr;
            ReleaseHeavyResources();
            auto cb = std::move(_onClosed);
            if (cb) {
                cb();
            }
            return 0;
        }
        default:
            break;
    }
    return DefWindowProcW(_hwnd, msg, wParam, lParam);
}

void OverlayWindow::UpdateToolbarRects() {
    if (!_hasSelection || _selection.empty()) {
        _verticalBarRect = IntRect{};
        _horizontalBarRect = IntRect{};
        _colorPopoverRect = IntRect{};
        return;
    }

    const POINT centerPt{
        _virtualBounds.x + _selection.x + _selection.width / 2,
        _virtualBounds.y + _selection.y + _selection.height / 2,
    };
    IntRect monitorLocal{0, 0, _virtualBounds.width, _virtualBounds.height};
    HMONITOR hMon = MonitorFromPoint(centerPt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (hMon && GetMonitorInfoW(hMon, &mi)) {
        monitorLocal = IntRect{
            mi.rcMonitor.left - _virtualBounds.x,
            mi.rcMonitor.top - _virtualBounds.y,
            mi.rcMonitor.right - mi.rcMonitor.left,
            mi.rcMonitor.bottom - mi.rcMonitor.top,
        }.Intersect(IntRect{0, 0, _virtualBounds.width, _virtualBounds.height});
    }
    _uiScale = QueryMonitorScale(hMon);

    const int hW = Scaled(kHorizBarW);
    const int hH = Scaled(kHorizBarH);
    const int vW = Scaled(kVertBarW);
    const int vH = Scaled(kVertBarH);
    const auto layout = ToolbarPositioner::Compute(_selection, monitorLocal, hW, hH, vW, vH);
    _horizontalBarRect = layout.horizontalRect;
    _verticalBarRect = layout.verticalRect;

    const int pW = Scaled(kPickerW);
    const int pH = Scaled(kPickerH);
    const int gap = Scaled(6);
    int px = _verticalBarRect.x - pW - gap;
    if (px < monitorLocal.x + gap) {
        px = _verticalBarRect.right() + gap;
    }
    px = std::clamp(px, monitorLocal.x + gap, std::max(monitorLocal.x + gap, monitorLocal.right() - pW - gap));
    int py = _verticalBarRect.y + Scaled(kBarPad + 7 * kBtnSize - 40);
    py = std::clamp(py, monitorLocal.y + gap, std::max(monitorLocal.y + gap, monitorLocal.bottom() - pH - gap));
    _colorPopoverRect = IntRect{px, py, pW, pH};
}

void OverlayWindow::Render() {
    if (!CreateDeviceResources() || !_rt || !_brush) {
        return;
    }

    bool useAnnotationCache = false;
    bool useActiveStrokeCache = false;
    if (_hasSelection && !_selection.empty()) {
        useAnnotationCache = SyncAnnotationLayer();
        if (!_rt || !_brush) {
            return;
        }
        if (_activeItem &&
            (_activeItem->tool == ToolKind::Pen || _activeItem->tool == ToolKind::Highlighter)) {
            useActiveStrokeCache = SyncActiveStrokeLayer();
            if (!_rt || !_brush) {
                return;
            }
        }
    }

    _rt->BeginDraw();
    _rt->SetTransform(D2D1::Matrix3x2F::Identity());
    _rt->Clear(D2D1::ColorF(0, 0, 0, 1));

    const float fullW = static_cast<float>(_virtualBounds.width);
    const float fullH = static_cast<float>(_virtualBounds.height);

    if (_captureBitmap) {
        _rt->DrawBitmap(_captureBitmap.Get(), D2D1::RectF(0, 0, fullW, fullH));
    }

    // Dim outside selection.
    const D2D1_COLOR_F scrim = D2D1::ColorF(0, 0, 0, 0.45f);
    _brush->SetColor(scrim);
    if (!_hasSelection || _selection.empty()) {
        _rt->FillRectangle(D2D1::RectF(0, 0, fullW, fullH), _brush.Get());
    } else {
        const float sx1 = static_cast<float>(_selection.x);
        const float sy1 = static_cast<float>(_selection.y);
        const float sx2 = static_cast<float>(_selection.right());
        const float sy2 = static_cast<float>(_selection.bottom());
        _rt->FillRectangle(D2D1::RectF(0, 0, fullW, sy1), _brush.Get());
        _rt->FillRectangle(D2D1::RectF(0, sy2, fullW, fullH), _brush.Get());
        _rt->FillRectangle(D2D1::RectF(0, sy1, sx1, sy2), _brush.Get());
        _rt->FillRectangle(D2D1::RectF(sx2, sy1, fullW, sy2), _brush.Get());

        // Clip and render annotations inside selection.
        const D2D1_RECT_F selF = ToRectF(_selection);
        _rt->PushAxisAlignedClip(selF, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        if (useAnnotationCache) {
            if (_annotationLayerHasContent && _annotationLayer) {
                ComPtr<ID2D1Bitmap> layerBmp;
                if (SUCCEEDED(_annotationLayer->GetBitmap(&layerBmp)) && layerBmp) {
                    _rt->DrawBitmap(layerBmp.Get(), D2D1::RectF(0, 0, fullW, fullH));
                }
            }
        } else {
            for (const auto& item : _undoStack.Items()) {
                if (item.tool != ToolKind::Pixelate) {
                    RenderAnnotation(_rt.Get(), _brush.Get(), item, 0.0f, 0.0f, _selection);
                }
            }
        }
        if (_activeItem) {
            if (_activeItem->tool == ToolKind::Pixelate) {
                const IntRect pr = IntRect::FromPoints(
                    static_cast<int>(_activeItem->start.x),
                    static_cast<int>(_activeItem->start.y),
                    static_cast<int>(_activeItem->end.x),
                    static_cast<int>(_activeItem->end.y));
                _brush->SetColor(D2D1::ColorF(0x58 / 255.0f, 0x65 / 255.0f, 0xF2 / 255.0f, 0.25f));
                _rt->FillRectangle(ToRectF(pr), _brush.Get());
                _brush->SetColor(HexColor(0x5865F2, 0.9f));
                _rt->DrawRectangle(ToRectF(pr), _brush.Get(), 1.5f, _dashedStroke.Get());
            } else if (useActiveStrokeCache && _activeStrokeHasContent && _activeStrokeLayer) {
                ComPtr<ID2D1Bitmap> activeBmp;
                if (SUCCEEDED(_activeStrokeLayer->GetBitmap(&activeBmp)) && activeBmp) {
                    const float alpha = (static_cast<float>(_activeItem->color.a) / 255.0f) *
                        (_activeItem->tool == ToolKind::Highlighter ? 0.35f : 1.0f);
                    _rt->DrawBitmap(activeBmp.Get(), D2D1::RectF(0, 0, fullW, fullH), alpha);
                }
            } else {
                RenderAnnotation(_rt.Get(), _brush.Get(), *_activeItem, 0.0f, 0.0f, _selection);
            }
        }
        _rt->PopAxisAlignedClip();

        // Dashed selection border.
        _brush->SetColor(D2D1::ColorF(1, 1, 1, 0.95f));
        _rt->DrawRectangle(selF, _brush.Get(), std::max(1.2f, ScaledF(1.2f)), _dashedStroke.Get());

        // 8 resize handles (DPI-scaled).
        const float mx = (sx1 + sx2) * 0.5f;
        const float my = (sy1 + sy2) * 0.5f;
        const std::array<D2D1_POINT_2F, 8> handles = {{
            {sx1, sy1}, {mx, sy1}, {sx2, sy1},
            {sx2, my},
            {sx2, sy2}, {mx, sy2}, {sx1, sy2},
            {sx1, my},
        }};
        const float half = ScaledF(static_cast<float>(kHandleSize) * 0.5f);
        for (const auto& h : handles) {
            const D2D1_RECT_F hr = D2D1::RectF(h.x - half, h.y - half, h.x + half, h.y + half);
            _brush->SetColor(D2D1::ColorF(1, 1, 1, 1));
            _rt->FillRectangle(hr, _brush.Get());
            _brush->SetColor(HexColor(0x1E1F22, 1.0f));
            _rt->DrawRectangle(hr, _brush.Get(), 1.0f);
        }

        // Dimension badge (DPI-scaled & clamped inside screen so 4K & right-edge selections never clip).
        wchar_t dimBuf[48]{};
        std::swprintf(dimBuf, 48, L"%d × %d", _selection.width, _selection.height);
        constexpr float kBadgeLogW = 86.0f;
        constexpr float kBadgeLogH = 22.0f;
        const float badgePhysW = ScaledF(kBadgeLogW);
        const float badgePhysH = ScaledF(kBadgeLogH);
        const float margin = ScaledF(4.0f);
        const float bx = std::clamp(sx1, margin, std::max(margin, fullW - badgePhysW - margin));
        float by = sy1 - badgePhysH - ScaledF(5.0f);
        if (by < margin) by = sy1 + ScaledF(5.0f);
        _rt->SetTransform(
            D2D1::Matrix3x2F::Scale(_uiScale, _uiScale) *
            D2D1::Matrix3x2F::Translation(bx, by));
        const D2D1_RECT_F badgeRect = D2D1::RectF(0.0f, 0.0f, kBadgeLogW, kBadgeLogH);
        DrawRoundedFilled(_rt.Get(), _brush.Get(), badgeRect, 5.0f, HexColor(0x1E1F22, 0.9f));
        _brush->SetColor(HexColor(0xF2F3F5));
        if (_badgeFormat) {
            _badgeFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            _badgeFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            _rt->DrawTextW(dimBuf, static_cast<UINT32>(wcslen(dimBuf)), _badgeFormat.Get(), badgeRect, _brush.Get());
        }
        _rt->SetTransform(D2D1::Matrix3x2F::Identity());

        // Toolbars (when not actively dragging the selection rectangle).
        if (!_isSelecting && !_verticalBarRect.empty() && !_horizontalBarRect.empty()) {
            RenderToolbarVertical(_verticalBarRect);
            RenderToolbarHorizontal(_horizontalBarRect);
            if (_colorPopoverOpen) {
                RenderColorPopover();
            }
        }
    }

    const HRESULT hr = _rt->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        DiscardDeviceResources();
    }
}

void OverlayWindow::RenderToolbarVertical(const IntRect& rect) {
    _rt->SetTransform(
        D2D1::Matrix3x2F::Scale(_uiScale, _uiScale) *
        D2D1::Matrix3x2F::Translation(static_cast<float>(rect.x), static_cast<float>(rect.y)));

    const D2D1_RECT_F bar = D2D1::RectF(0.0f, 0.0f, static_cast<float>(kVertBarW), static_cast<float>(kVertBarH));
    DrawRoundedFilled(_rt.Get(), _brush.Get(), bar, 8.0f, HexColor(0x1E1F22, 0.95f));
    DrawRoundedBorder(_rt.Get(), _brush.Get(), bar, 8.0f, HexColor(0x313338, 1.0f), 1.0f);

    // 7 tools (0..6), separator, Color (7), Undo (8) BELOW Color.
    for (int i = 0; i < 9; ++i) {
        float y = static_cast<float>(kBarPad + i * kBtnSize);
        if (i >= 7) {
            y += 8.0f;
        }
        const D2D1_RECT_F btn = D2D1::RectF(
            static_cast<float>(kBarPad),
            y,
            static_cast<float>(kBarPad + kBtnSize),
            y + static_cast<float>(kBtnSize));

        if (i == 7) {
            // Separator above color button.
            _brush->SetColor(HexColor(0x313338));
            _rt->DrawLine(
                D2D1::Point2F(btn.left + 5, btn.top - 4),
                D2D1::Point2F(btn.right - 5, btn.top - 4),
                _brush.Get(), 1.0f);
        }

        const bool isActive = (i < 7 && _activeTool.has_value() && static_cast<int>(*_activeTool) == i);
        const bool isHover = (_hoverVIndex == i);
        if (isActive) {
            DrawRoundedFilled(_rt.Get(), _brush.Get(), D2D1::RectF(btn.left + 2, btn.top + 2, btn.right - 2, btn.bottom - 2), 6.0f, HexColor(0x5865F2, 0.30f));
        } else if (isHover) {
            DrawRoundedFilled(_rt.Get(), _brush.Get(), D2D1::RectF(btn.left + 2, btn.top + 2, btn.right - 2, btn.bottom - 2), 6.0f, HexColor(0x35373C, 1.0f));
        }

        if (i < 7) {
            DrawToolGlyph(_rt.Get(), i, btn, isActive);
        } else if (i == 7) {
            // Color swatch.
            const D2D1_RECT_F swatch = D2D1::RectF(btn.left + 8, btn.top + 8, btn.right - 8, btn.bottom - 8);
            DrawRoundedFilled(_rt.Get(), _brush.Get(), swatch, 3.0f, ToD2D(_activeColor));
            DrawRoundedBorder(_rt.Get(), _brush.Get(), swatch, 3.0f, HexColor(0xF2F3F5), 1.4f);
        } else {
            // Undo button (index 8, directly BELOW color swatch).
            DrawActionGlyph(_rt.Get(), 4, btn, _undoStack.CanUndo());
        }
    }
    _rt->SetTransform(D2D1::Matrix3x2F::Identity());
}

void OverlayWindow::RenderToolbarHorizontal(const IntRect& rect) {
    _rt->SetTransform(
        D2D1::Matrix3x2F::Scale(_uiScale, _uiScale) *
        D2D1::Matrix3x2F::Translation(static_cast<float>(rect.x), static_cast<float>(rect.y)));

    const D2D1_RECT_F bar = D2D1::RectF(0.0f, 0.0f, static_cast<float>(kHorizBarW), static_cast<float>(kHorizBarH));
    DrawRoundedFilled(_rt.Get(), _brush.Get(), bar, 8.0f, HexColor(0x1E1F22, 0.95f));
    DrawRoundedBorder(_rt.Get(), _brush.Get(), bar, 8.0f, HexColor(0x313338, 1.0f), 1.0f);

    // 0: Copy, 1: Save, 2: Fullscreen, separator, 3: Close
    for (int i = 0; i < 4; ++i) {
        float x = static_cast<float>(kBarPad + i * kBtnSize);
        if (i == 3) {
            x += 8.0f;
            _brush->SetColor(HexColor(0x313338));
            _rt->DrawLine(
                D2D1::Point2F(x - 4, 7.0f),
                D2D1::Point2F(x - 4, static_cast<float>(kHorizBarH) - 7.0f),
                _brush.Get(), 1.0f);
        }
        const D2D1_RECT_F btn = D2D1::RectF(
            x,
            static_cast<float>(kBarPad),
            x + static_cast<float>(kBtnSize),
            static_cast<float>(kBarPad + kBtnSize));
        if (_hoverHIndex == i) {
            DrawRoundedFilled(_rt.Get(), _brush.Get(), D2D1::RectF(btn.left + 2, btn.top + 2, btn.right - 2, btn.bottom - 2), 6.0f,
                i == 3 ? HexColor(0xDA373C, 0.25f) : HexColor(0x35373C, 1.0f));
        }
        DrawActionGlyph(_rt.Get(), i, btn, true);
    }
    _rt->SetTransform(D2D1::Matrix3x2F::Identity());
}

void OverlayWindow::EnsureColorPickerBitmaps() {
    if (!_rt) return;

    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        96.0f, 96.0f);

    if (!_hueBitmap) {
        constexpr UINT32 h = kHueH;
        std::array<uint8_t, h * 4> pixels{};
        for (UINT32 y = 0; y < h; ++y) {
            const float hue = (static_cast<float>(y) / static_cast<float>(h - 1)) * 359.99f;
            const ColorRgba c = ColorRgba::FromHsv(hue, 1.0f, 1.0f);
            pixels[y * 4 + 0] = c.b;
            pixels[y * 4 + 1] = c.g;
            pixels[y * 4 + 2] = c.r;
            pixels[y * 4 + 3] = 0xFF;
        }
        _rt->CreateBitmap(D2D1::SizeU(1, h), pixels.data(), 4, props, &_hueBitmap);
    }

    if (!_svBitmap || std::fabs(_svBitmapHue - _pickerHue) > 0.01f) {
        constexpr UINT32 size = 64;
        std::vector<uint8_t> pixels(size * size * 4);
        for (UINT32 y = 0; y < size; ++y) {
            const float v = 1.0f - (static_cast<float>(y) / static_cast<float>(size - 1));
            for (UINT32 x = 0; x < size; ++x) {
                const float s = static_cast<float>(x) / static_cast<float>(size - 1);
                const ColorRgba c = ColorRgba::FromHsv(_pickerHue, s, v);
                const size_t off = (y * size + x) * 4;
                pixels[off + 0] = c.b;
                pixels[off + 1] = c.g;
                pixels[off + 2] = c.r;
                pixels[off + 3] = 0xFF;
            }
        }
        _svBitmap.Reset();
        if (SUCCEEDED(_rt->CreateBitmap(D2D1::SizeU(size, size), pixels.data(), size * 4, props, &_svBitmap))) {
            _svBitmapHue = _pickerHue;
        }
    }
}

void OverlayWindow::UpdateColorFromSv(int x, int y) {
    const float lx = static_cast<float>(x - _colorPopoverRect.x) / _uiScale;
    const float ly = static_cast<float>(y - _colorPopoverRect.y) / _uiScale;
    _pickerSat = std::clamp((lx - static_cast<float>(kSvX)) / static_cast<float>(kSvW), 0.0f, 1.0f);
    _pickerVal = 1.0f - std::clamp((ly - static_cast<float>(kSvY)) / static_cast<float>(kSvH), 0.0f, 1.0f);
    _activeColor = ColorRgba::FromHsv(_pickerHue, _pickerSat, _pickerVal);
    if (_hwnd) {
        InvalidateRect(_hwnd, nullptr, FALSE);
    }
}

void OverlayWindow::UpdateColorFromHue(int y) {
    const float ly = static_cast<float>(y - _colorPopoverRect.y) / _uiScale;
    const float t = std::clamp((ly - static_cast<float>(kHueY)) / static_cast<float>(kHueH), 0.0f, 1.0f);
    _pickerHue = t * 359.99f;
    _activeColor = ColorRgba::FromHsv(_pickerHue, _pickerSat, _pickerVal);
    if (_hwnd) {
        InvalidateRect(_hwnd, nullptr, FALSE);
    }
}

void OverlayWindow::RenderColorPopover() {
    EnsureColorPickerBitmaps();
    _rt->SetTransform(
        D2D1::Matrix3x2F::Scale(_uiScale, _uiScale) *
        D2D1::Matrix3x2F::Translation(static_cast<float>(_colorPopoverRect.x), static_cast<float>(_colorPopoverRect.y)));

    const D2D1_RECT_F pop = D2D1::RectF(0.0f, 0.0f, static_cast<float>(kPickerW), static_cast<float>(kPickerH));
    DrawRoundedFilled(_rt.Get(), _brush.Get(), pop, 10.0f, HexColor(0x1E1F22, 0.98f));
    DrawRoundedBorder(_rt.Get(), _brush.Get(), pop, 10.0f, HexColor(0x313338), 1.0f);

    // 2D Saturation / Value gradient square.
    const D2D1_RECT_F svRect = D2D1::RectF(
        static_cast<float>(kSvX), static_cast<float>(kSvY),
        static_cast<float>(kSvX + kSvW), static_cast<float>(kSvY + kSvH));
    if (_svBitmap) {
        _rt->DrawBitmap(_svBitmap.Get(), svRect, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }
    _brush->SetColor(HexColor(0x313338));
    _rt->DrawRectangle(svRect, _brush.Get(), 1.0f);

    const float rx = svRect.left + _pickerSat * static_cast<float>(kSvW);
    const float ry = svRect.top + (1.0f - _pickerVal) * static_cast<float>(kSvH);
    _brush->SetColor(HexColor(0x000000, 0.75f));
    _rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(rx, ry), 6.0f, 6.0f), _brush.Get(), 2.0f);
    _brush->SetColor(HexColor(0xFFFFFF));
    _rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(rx, ry), 5.0f, 5.0f), _brush.Get(), 1.6f);

    // Vertical Hue rainbow bar.
    const D2D1_RECT_F hueRect = D2D1::RectF(
        static_cast<float>(kHueX), static_cast<float>(kHueY),
        static_cast<float>(kHueX + kHueW), static_cast<float>(kHueY + kHueH));
    if (_hueBitmap) {
        _rt->DrawBitmap(_hueBitmap.Get(), hueRect, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }
    _brush->SetColor(HexColor(0x313338));
    _rt->DrawRectangle(hueRect, _brush.Get(), 1.0f);

    const float hy = hueRect.top + (_pickerHue / 360.0f) * static_cast<float>(kHueH);
    const D2D1_RECT_F hueBar = D2D1::RectF(hueRect.left - 2.0f, hy - 2.5f, hueRect.right + 2.0f, hy + 2.5f);
    DrawRoundedBorder(_rt.Get(), _brush.Get(), hueBar, 2.0f, HexColor(0xFFFFFF), 1.8f);

    // 16 quick swatches (2 rows x 8 cols).
    for (size_t i = 0; i < kPalette.size(); ++i) {
        const int col = static_cast<int>(i % 8);
        const int row = static_cast<int>(i / 8);
        const float x = static_cast<float>(kSwatchStartX + col * (kSwatchW + kSwatchGap));
        const float y = static_cast<float>(kSwatchStartY + row * (kSwatchH + kSwatchGap));
        const D2D1_RECT_F sw = D2D1::RectF(x, y, x + static_cast<float>(kSwatchW), y + static_cast<float>(kSwatchH));
        DrawRoundedFilled(_rt.Get(), _brush.Get(), sw, 3.0f, ToD2D(kPalette[i]));
        if (kPalette[i] == _activeColor || _hoverColorIndex == static_cast<int>(i)) {
            DrawRoundedBorder(_rt.Get(), _brush.Get(), sw, 3.0f, HexColor(0xF2F3F5), 1.6f);
        } else {
            DrawRoundedBorder(_rt.Get(), _brush.Get(), sw, 3.0f, HexColor(0x313338), 1.0f);
        }
    }

    // Footer: selected color preview + live #RRGGBB + OK button.
    const D2D1_RECT_F preview = D2D1::RectF(12.0f, 216.0f, 42.0f, 244.0f);
    DrawRoundedFilled(_rt.Get(), _brush.Get(), preview, 6.0f, ToD2D(_activeColor));
    DrawRoundedBorder(_rt.Get(), _brush.Get(), preview, 6.0f, HexColor(0xF2F3F5), 1.2f);

    if (_badgeFormat) {
        const auto oldAlign = _badgeFormat->GetTextAlignment();
        const auto oldPara = _badgeFormat->GetParagraphAlignment();
        const auto oldDir = _badgeFormat->GetReadingDirection();

        const std::string hexStr = _activeColor.ToHex();
        const std::wstring hexW(hexStr.begin(), hexStr.end());
        _badgeFormat->SetReadingDirection(DWRITE_READING_DIRECTION_LEFT_TO_RIGHT);
        _badgeFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        _badgeFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        _brush->SetColor(HexColor(0xF2F3F5));
        _rt->DrawTextW(
            hexW.c_str(), static_cast<UINT32>(hexW.size()), _badgeFormat.Get(),
            D2D1::RectF(50.0f, 216.0f, 146.0f, 244.0f), _brush.Get());

        const D2D1_RECT_F okBtn = D2D1::RectF(
            static_cast<float>(kOkBtnX), static_cast<float>(kOkBtnY),
            static_cast<float>(kOkBtnX + kOkBtnW), static_cast<float>(kOkBtnY + kOkBtnH));
        DrawRoundedFilled(_rt.Get(), _brush.Get(), okBtn, 6.0f, HexColor(0x5865F2));
        _badgeFormat->SetReadingDirection(DWRITE_READING_DIRECTION_RIGHT_TO_LEFT);
        _badgeFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        _badgeFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        _brush->SetColor(HexColor(0xFFFFFF));
        _rt->DrawTextW(L"موافق", 5, _badgeFormat.Get(), okBtn, _brush.Get());

        _badgeFormat->SetReadingDirection(oldDir);
        _badgeFormat->SetTextAlignment(oldAlign);
        _badgeFormat->SetParagraphAlignment(oldPara);
    } else {
        const D2D1_RECT_F okBtn = D2D1::RectF(
            static_cast<float>(kOkBtnX), static_cast<float>(kOkBtnY),
            static_cast<float>(kOkBtnX + kOkBtnW), static_cast<float>(kOkBtnY + kOkBtnH));
        DrawRoundedFilled(_rt.Get(), _brush.Get(), okBtn, 6.0f, HexColor(0x5865F2));
    }
    _rt->SetTransform(D2D1::Matrix3x2F::Identity());
}

void OverlayWindow::DrawToolGlyph(ID2D1RenderTarget* rt, int index, const D2D1_RECT_F& b, bool active) {
    const float cx = (b.left + b.right) * 0.5f;
    const float cy = (b.top + b.bottom) * 0.5f;
    _brush->SetColor(active ? HexColor(0xFFFFFF) : HexColor(0xDBDEE1));
    switch (index) {
        case 0: { // Pen (cached vector pencil outline — zero per-frame COM allocations)
            if (_penGlyphGeom) {
                D2D1::Matrix3x2F saved{};
                rt->GetTransform(&saved);
                rt->SetTransform(D2D1::Matrix3x2F::Translation(cx, cy) * saved);
                rt->DrawGeometry(_penGlyphGeom.Get(), _brush.Get(), 1.5f, _roundStroke.Get());
                rt->DrawLine(D2D1::Point2F(1.3f, -3.6f), D2D1::Point2F(3.6f, -1.3f), _brush.Get(), 1.3f, _roundStroke.Get());
                rt->SetTransform(saved);
            } else {
                rt->DrawLine(D2D1::Point2F(cx - 6, cy + 6), D2D1::Point2F(cx + 5, cy - 5), _brush.Get(), 2.0f, _roundStroke.Get());
            }
            break;
        }
        case 1: // Line
            rt->DrawLine(D2D1::Point2F(cx - 6, cy + 6), D2D1::Point2F(cx + 6, cy - 6), _brush.Get(), 1.8f, _roundStroke.Get());
            break;
        case 2: // Arrow
            rt->DrawLine(D2D1::Point2F(cx - 6, cy + 6), D2D1::Point2F(cx + 6, cy - 6), _brush.Get(), 1.8f, _roundStroke.Get());
            rt->DrawLine(D2D1::Point2F(cx + 1, cy - 6), D2D1::Point2F(cx + 6, cy - 6), _brush.Get(), 1.8f, _roundStroke.Get());
            rt->DrawLine(D2D1::Point2F(cx + 6, cy - 1), D2D1::Point2F(cx + 6, cy - 6), _brush.Get(), 1.8f, _roundStroke.Get());
            break;
        case 3: // Rectangle
            rt->DrawRectangle(D2D1::RectF(cx - 6, cy - 5, cx + 6, cy + 5), _brush.Get(), 1.8f);
            break;
        case 4: { // Highlighter (cached vector chisel-tip marker)
            if (_hlBodyGeom && _hlTipGeom) {
                D2D1::Matrix3x2F saved{};
                rt->GetTransform(&saved);
                rt->SetTransform(D2D1::Matrix3x2F::Translation(cx, cy) * saved);
                rt->DrawGeometry(_hlBodyGeom.Get(), _brush.Get(), 1.4f, _roundStroke.Get());
                rt->DrawGeometry(_hlTipGeom.Get(), _brush.Get(), 1.4f, _roundStroke.Get());
                rt->DrawLine(D2D1::Point2F(-6.5f, 7.0f), D2D1::Point2F(3.5f, 7.0f), _brush.Get(), 1.3f, _roundStroke.Get());
                rt->SetTransform(saved);
            } else {
                rt->DrawLine(D2D1::Point2F(cx - 6, cy + 4), D2D1::Point2F(cx + 6, cy - 4), _brush.Get(), 5.0f, _roundStroke.Get());
            }
            break;
        }
        case 5: // Text
            rt->DrawLine(D2D1::Point2F(cx - 5, cy - 6), D2D1::Point2F(cx + 5, cy - 6), _brush.Get(), 1.8f);
            rt->DrawLine(D2D1::Point2F(cx, cy - 6), D2D1::Point2F(cx, cy + 6), _brush.Get(), 1.8f);
            rt->DrawLine(D2D1::Point2F(cx - 3, cy + 6), D2D1::Point2F(cx + 3, cy + 6), _brush.Get(), 1.4f);
            break;
        case 6: // Pixelate (checkerboard)
            rt->FillRectangle(D2D1::RectF(cx - 6, cy - 6, cx - 2, cy - 2), _brush.Get());
            rt->FillRectangle(D2D1::RectF(cx + 2, cy - 6, cx + 6, cy - 2), _brush.Get());
            rt->FillRectangle(D2D1::RectF(cx - 2, cy - 2, cx + 2, cy + 2), _brush.Get());
            rt->FillRectangle(D2D1::RectF(cx - 6, cy + 2, cx - 2, cy + 6), _brush.Get());
            rt->FillRectangle(D2D1::RectF(cx + 2, cy + 2, cx + 6, cy + 6), _brush.Get());
            break;
        default:
            break;
    }
}

void OverlayWindow::DrawActionGlyph(ID2D1RenderTarget* rt, int index, const D2D1_RECT_F& b, bool enabled) {
    const float cx = (b.left + b.right) * 0.5f;
    const float cy = (b.top + b.bottom) * 0.5f;
    if (index == 3) {
        _brush->SetColor(HexColor(0xF23F43)); // Close X
    } else {
        _brush->SetColor(enabled ? HexColor(0xDBDEE1) : HexColor(0x6D6F78));
    }

    switch (index) {
        case 0: // Copy
            rt->DrawRectangle(D2D1::RectF(cx - 6, cy - 3, cx + 2, cy + 6), _brush.Get(), 1.6f);
            rt->DrawRectangle(D2D1::RectF(cx - 2, cy - 6, cx + 6, cy + 2), _brush.Get(), 1.6f);
            break;
        case 1: // Save
            rt->DrawRectangle(D2D1::RectF(cx - 6, cy - 6, cx + 6, cy + 6), _brush.Get(), 1.6f);
            rt->DrawRectangle(D2D1::RectF(cx - 3, cy - 6, cx + 3, cy - 2), _brush.Get(), 1.4f);
            rt->DrawRectangle(D2D1::RectF(cx - 3, cy + 1, cx + 3, cy + 6), _brush.Get(), 1.4f);
            break;
        case 2: // Fullscreen (4 corner brackets)
            rt->DrawLine(D2D1::Point2F(cx - 6, cy - 2), D2D1::Point2F(cx - 6, cy - 6), _brush.Get(), 1.7f, _roundStroke.Get());
            rt->DrawLine(D2D1::Point2F(cx - 6, cy - 6), D2D1::Point2F(cx - 2, cy - 6), _brush.Get(), 1.7f, _roundStroke.Get());
            rt->DrawLine(D2D1::Point2F(cx + 2, cy - 6), D2D1::Point2F(cx + 6, cy - 6), _brush.Get(), 1.7f, _roundStroke.Get());
            rt->DrawLine(D2D1::Point2F(cx + 6, cy - 6), D2D1::Point2F(cx + 6, cy - 2), _brush.Get(), 1.7f, _roundStroke.Get());
            rt->DrawLine(D2D1::Point2F(cx - 6, cy + 2), D2D1::Point2F(cx - 6, cy + 6), _brush.Get(), 1.7f, _roundStroke.Get());
            rt->DrawLine(D2D1::Point2F(cx - 6, cy + 6), D2D1::Point2F(cx - 2, cy + 6), _brush.Get(), 1.7f, _roundStroke.Get());
            rt->DrawLine(D2D1::Point2F(cx + 2, cy + 6), D2D1::Point2F(cx + 6, cy + 6), _brush.Get(), 1.7f, _roundStroke.Get());
            rt->DrawLine(D2D1::Point2F(cx + 6, cy + 6), D2D1::Point2F(cx + 6, cy + 2), _brush.Get(), 1.7f, _roundStroke.Get());
            break;
        case 3: // Close
            rt->DrawLine(D2D1::Point2F(cx - 5, cy - 5), D2D1::Point2F(cx + 5, cy + 5), _brush.Get(), 1.8f, _roundStroke.Get());
            rt->DrawLine(D2D1::Point2F(cx + 5, cy - 5), D2D1::Point2F(cx - 5, cy + 5), _brush.Get(), 1.8f, _roundStroke.Get());
            break;
        case 4: // Undo
            rt->DrawLine(D2D1::Point2F(cx - 5, cy - 2), D2D1::Point2F(cx - 1, cy - 6), _brush.Get(), 1.7f, _roundStroke.Get());
            rt->DrawLine(D2D1::Point2F(cx - 5, cy - 2), D2D1::Point2F(cx - 1, cy + 2), _brush.Get(), 1.7f, _roundStroke.Get());
            rt->DrawLine(D2D1::Point2F(cx - 5, cy - 2), D2D1::Point2F(cx + 4, cy - 2), _brush.Get(), 1.7f, _roundStroke.Get());
            rt->DrawLine(D2D1::Point2F(cx + 4, cy - 2), D2D1::Point2F(cx + 4, cy + 5), _brush.Get(), 1.7f, _roundStroke.Get());
            rt->DrawLine(D2D1::Point2F(cx + 4, cy + 5), D2D1::Point2F(cx - 2, cy + 5), _brush.Get(), 1.7f, _roundStroke.Get());
            break;
        default:
            break;
    }
}

void OverlayWindow::RenderAnnotation(
    ID2D1RenderTarget* rt,
    ID2D1SolidColorBrush* brush,
    const AnnotationItem& item,
    float offsetX,
    float offsetY,
    const IntRect& clipBounds) {
    if (!brush) {
        return;
    }
    brush->SetColor(ToD2D(item.color));
    brush->SetOpacity(1.0f);

    auto pt = [&](PointF p) { return D2D1::Point2F(p.x - offsetX, p.y - offsetY); };

    switch (item.tool) {
        case ToolKind::Pen:
            if (item.points.size() == 1) {
                const auto p = pt(item.points[0]);
                const float r = item.strokeWidth * 0.5f;
                rt->FillEllipse(D2D1::Ellipse(p, r, r), brush);
            } else if (item.points.size() >= 2) {
                if (auto geom = GetOrCreateStrokeGeometry(item)) {
                    if (offsetX != 0.0f || offsetY != 0.0f) {
                        D2D1::Matrix3x2F saved{};
                        rt->GetTransform(&saved);
                        rt->SetTransform(D2D1::Matrix3x2F::Translation(-offsetX, -offsetY) * saved);
                        rt->DrawGeometry(geom.Get(), brush, item.strokeWidth, _roundStroke.Get());
                        rt->SetTransform(saved);
                    } else {
                        rt->DrawGeometry(geom.Get(), brush, item.strokeWidth, _roundStroke.Get());
                    }
                } else {
                    for (size_t i = 1; i < item.points.size(); ++i) {
                        rt->DrawLine(pt(item.points[i - 1]), pt(item.points[i]), brush, item.strokeWidth, _roundStroke.Get());
                    }
                }
            }
            break;
        case ToolKind::Highlighter: {
            brush->SetOpacity(0.35f);
            if (item.points.size() == 1) {
                const auto p = pt(item.points[0]);
                const float r = item.strokeWidth * 2.25f;
                rt->FillEllipse(D2D1::Ellipse(p, r, r), brush);
            } else if (item.points.size() >= 2) {
                if (auto geom = GetOrCreateStrokeGeometry(item)) {
                    if (offsetX != 0.0f || offsetY != 0.0f) {
                        D2D1::Matrix3x2F saved{};
                        rt->GetTransform(&saved);
                        rt->SetTransform(D2D1::Matrix3x2F::Translation(-offsetX, -offsetY) * saved);
                        rt->DrawGeometry(geom.Get(), brush, item.strokeWidth * 4.5f, _roundStroke.Get());
                        rt->SetTransform(saved);
                    } else {
                        rt->DrawGeometry(geom.Get(), brush, item.strokeWidth * 4.5f, _roundStroke.Get());
                    }
                }
            }
            brush->SetOpacity(1.0f);
            break;
        }
        case ToolKind::Line:
            rt->DrawLine(pt(item.start), pt(item.end), brush, item.strokeWidth, _roundStroke.Get());
            break;
        case ToolKind::Arrow: {
            const auto p1 = pt(item.start);
            const auto p2 = pt(item.end);
            rt->DrawLine(p1, p2, brush, item.strokeWidth, _roundStroke.Get());
            const float dx = p2.x - p1.x;
            const float dy = p2.y - p1.y;
            if ((dx * dx + dy * dy) >= 4.0f) {
                const float angle = std::atan2(dy, dx);
                const float headLen = 14.0f;
                const float spread = 0.45f;
                rt->DrawLine(
                    p2,
                    D2D1::Point2F(p2.x - headLen * std::cos(angle - spread), p2.y - headLen * std::sin(angle - spread)),
                    brush, item.strokeWidth, _roundStroke.Get());
                rt->DrawLine(
                    p2,
                    D2D1::Point2F(p2.x - headLen * std::cos(angle + spread), p2.y - headLen * std::sin(angle + spread)),
                    brush, item.strokeWidth, _roundStroke.Get());
            }
            break;
        }
        case ToolKind::Rectangle: {
            const float l = std::min(item.start.x, item.end.x) - offsetX;
            const float t = std::min(item.start.y, item.end.y) - offsetY;
            const float r = std::max(item.start.x, item.end.x) - offsetX;
            const float b = std::max(item.start.y, item.end.y) - offsetY;
            rt->DrawRectangle(D2D1::RectF(l, t, r, b), brush, item.strokeWidth);
            break;
        }
        case ToolKind::Text: {
            if (!item.text.empty()) {
                if (IDWriteTextFormat* textFmt = GetAnnotationTextFormat(item.fontSize > 0.0f ? item.fontSize : 18.0f)) {
                    const bool rtl = ContainsArabic(item.text);
                    textFmt->SetReadingDirection(
                        rtl ? DWRITE_READING_DIRECTION_RIGHT_TO_LEFT : DWRITE_READING_DIRECTION_LEFT_TO_RIGHT);
                    // LEADING aligns to box.right in RTL (matching WS_EX_RIGHT edit box & multi-line wrapping)
                    // and to box.left in LTR, bounded inside the selection so text wraps without clipping off-screen.
                    textFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                    const auto origin = pt(item.start);
                    const float clipL = static_cast<float>(clipBounds.x);
                    const float clipR = static_cast<float>(clipBounds.right());
                    const float clipB = std::max(origin.y + 40.0f, static_cast<float>(clipBounds.bottom()));
                    D2D1_RECT_F box{};
                    if (rtl) {
                        const float anchorR = (item.end.x > item.start.x)
                            ? (item.end.x - offsetX)
                            : (origin.x + 220.0f);
                        const float boxR = std::clamp(anchorR, clipL + 40.0f, std::max(clipL + 40.0f, clipR));
                        box = D2D1::RectF(clipL, origin.y, boxR, clipB);
                    } else {
                        const float boxR = std::max(origin.x + 60.0f, clipR);
                        box = D2D1::RectF(origin.x, origin.y, boxR, clipB);
                    }
                    rt->DrawTextW(
                        item.text.c_str(),
                        static_cast<UINT32>(item.text.size()),
                        textFmt,
                        box,
                        brush);
                }
            }
            break;
        }
        case ToolKind::Pixelate:
            break;
    }
}

bool OverlayWindow::HitTestVerticalBar(int x, int y, int& outIndex) const {
    if (!_verticalBarRect.Contains(x, y)) return false;
    const float ly = static_cast<float>(y - _verticalBarRect.y) / _uiScale;
    for (int i = 0; i < 9; ++i) {
        float by = static_cast<float>(kBarPad + i * kBtnSize);
        if (i >= 7) by += 8.0f;
        if (ly >= by && ly < by + static_cast<float>(kBtnSize)) {
            outIndex = i;
            return true;
        }
    }
    return false;
}

bool OverlayWindow::HitTestHorizontalBar(int x, int y, int& outIndex) const {
    if (!_horizontalBarRect.Contains(x, y)) return false;
    const float lx = static_cast<float>(x - _horizontalBarRect.x) / _uiScale;
    for (int i = 0; i < 4; ++i) {
        float bx = static_cast<float>(kBarPad + i * kBtnSize);
        if (i == 3) bx += 8.0f;
        if (lx >= bx && lx < bx + static_cast<float>(kBtnSize)) {
            outIndex = i;
            return true;
        }
    }
    return false;
}

bool OverlayWindow::HitTestColorPopover(int x, int y, int& outIndex) const {
    outIndex = -1;
    if (!_colorPopoverOpen || !_colorPopoverRect.Contains(x, y)) return false;
    const int lx = static_cast<int>(static_cast<float>(x - _colorPopoverRect.x) / _uiScale) - kSwatchStartX;
    const int ly = static_cast<int>(static_cast<float>(y - _colorPopoverRect.y) / _uiScale) - kSwatchStartY;
    if (lx < 0 || ly < 0) return false;
    const int strideX = kSwatchW + kSwatchGap;
    const int strideY = kSwatchH + kSwatchGap;
    const int col = lx / strideX;
    const int row = ly / strideY;
    if (col < 0 || col >= 8 || row < 0 || row >= 2) return false;
    if ((lx % strideX) >= kSwatchW || (ly % strideY) >= kSwatchH) return false;
    outIndex = row * 8 + col;
    return outIndex >= 0 && outIndex < static_cast<int>(kPalette.size());
}

int OverlayWindow::HitTestResizeHandle(int x, int y) const {
    if (!_hasSelection || _selection.empty()) return -1;
    const int l = _selection.x;
    const int t = _selection.y;
    const int r = _selection.right();
    const int b = _selection.bottom();

    // DPI-scaled generous outward grab zone so resizing never misses into an outside click,
    // while capping inward reach so small selections stay movable/drawable.
    const int kCornerOut = Scaled(14);
    const int kEdgeOut = Scaled(10);
    const int cornerInX = std::min(Scaled(8), _selection.width / 3);
    const int cornerInY = std::min(Scaled(8), _selection.height / 3);
    const int edgeInX = std::min(Scaled(6), _selection.width / 4);
    const int edgeInY = std::min(Scaled(6), _selection.height / 4);

    // 1) Check 4 corners first so corners always win over edges.
    if (x >= l - kCornerOut && x <= l + cornerInX && y >= t - kCornerOut && y <= t + cornerInY) return 0; // Top-Left
    if (x >= r - cornerInX && x <= r + kCornerOut && y >= t - kCornerOut && y <= t + cornerInY) return 2; // Top-Right
    if (x >= r - cornerInX && x <= r + kCornerOut && y >= b - cornerInY && y <= b + kCornerOut) return 4; // Bottom-Right
    if (x >= l - kCornerOut && x <= l + cornerInX && y >= b - cornerInY && y <= b + kCornerOut) return 6; // Bottom-Left

    // 2) Check full length of all 4 border edges.
    if (x >= l && x <= r && y >= t - kEdgeOut && y <= t + edgeInY) return 1; // Top
    if (y >= t && y <= b && x >= r - edgeInX && x <= r + kEdgeOut) return 3; // Right
    if (x >= l && x <= r && y >= b - edgeInY && y <= b + kEdgeOut) return 5; // Bottom
    if (y >= t && y <= b && x >= l - kEdgeOut && x <= l + edgeInX) return 7; // Left
    return -1;
}

LRESULT CALLBACK OverlayWindow::TextEditSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<OverlayWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) {
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (msg == WM_KEYDOWN) {
        if (wParam == VK_RETURN) {
            self->CommitInlineText();
            return 0;
        }
        if (wParam == VK_ESCAPE) {
            self->CancelInlineText();
            SetFocus(self->_hwnd);
            return 0;
        }
    }
    if (msg == WM_CHAR && (wParam == '\r' || wParam == 0x1B)) {
        return 0; // Suppress beep.
    }
    return CallWindowProcW(self->_origTextEditProc, hwnd, msg, wParam, lParam);
}

void OverlayWindow::BeginInlineText(int x, int y) {
    CommitInlineText();
    const int boxW = std::min(Scaled(220), std::max(Scaled(60), _selection.width));
    const int boxH = Scaled(30);
    const int maxX = std::min(_selection.right() - boxW, _virtualBounds.width - boxW);
    const int maxY = std::min(_selection.bottom() - boxH, _virtualBounds.height - boxH);
    const int clampedX = std::clamp(x, std::max(0, _selection.x), std::max(std::max(0, _selection.x), maxX));
    const int clampedY = std::clamp(y, std::max(0, _selection.y), std::max(std::max(0, _selection.y), maxY));
    _inlineTextPos = POINT{clampedX, clampedY};
    _inlineTextWidth = boxW;
    _inlineTextRtl = false;
    if (!_textEditFont || std::fabs(_textEditFontScale - _uiScale) > 0.01f) {
        if (_textEditFont) {
            DeleteObject(_textEditFont);
        }
        _textEditFont = CreateFontW(
            -Scaled(18), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        _textEditFontScale = _uiScale;
    }
    _textEdit = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
        clampedX, clampedY, boxW, boxH,
        _hwnd, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kInlineEditId)),
        GetModuleHandleW(nullptr), nullptr);
    if (_textEdit) {
        SetWindowLongPtrW(_textEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        _origTextEditProc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(_textEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(TextEditSubclassProc)));
        SendMessageW(_textEdit, WM_SETFONT, reinterpret_cast<WPARAM>(_textEditFont), TRUE);
        SetFocus(_textEdit);
    }
}

void OverlayWindow::CommitInlineText() {
    if (!_textEdit) return;
    const int len = GetWindowTextLengthW(_textEdit);
    if (len > 0) {
        std::wstring text(static_cast<size_t>(len), L'\0');
        GetWindowTextW(_textEdit, text.data(), len + 1);
        AnnotationItem item;
        item.tool = ToolKind::Text;
        item.color = _activeColor;
        item.fontSize = 18.0f * _uiScale;
        item.start = PointF{static_cast<float>(_inlineTextPos.x), static_cast<float>(_inlineTextPos.y)};
        item.end = PointF{static_cast<float>(_inlineTextPos.x + _inlineTextWidth), static_cast<float>(_inlineTextPos.y)};
        item.text = std::move(text);
        _undoStack.Push(std::move(item));
    }
    DestroyWindow(_textEdit);
    _textEdit = nullptr;
    _inlineTextRtl = false;
    SetFocus(_hwnd);
    InvalidateRect(_hwnd, nullptr, FALSE);
}

void OverlayWindow::CancelInlineText() {
    if (!_textEdit) return;
    DestroyWindow(_textEdit);
    _textEdit = nullptr;
    _inlineTextRtl = false;
}

void OverlayWindow::OnLButtonDown(int x, int y) {
    SetFocus(_hwnd);
    _dragStart = POINT{x, y};
    _lastMouse = POINT{x, y};

    int idx = -1;
    if (_colorPopoverOpen && _colorPopoverRect.Contains(x, y)) {
        const int lx = static_cast<int>(static_cast<float>(x - _colorPopoverRect.x) / _uiScale);
        const int ly = static_cast<int>(static_cast<float>(y - _colorPopoverRect.y) / _uiScale);
        const IntRect svRect{kSvX, kSvY, kSvW, kSvH};
        const IntRect hueRect{kHueX, kHueY, kHueW, kHueH};
        const IntRect okRect{kOkBtnX, kOkBtnY, kOkBtnW, kOkBtnH};

        if (svRect.Contains(lx, ly)) {
            _draggingSv = true;
            SetCapture(_hwnd);
            UpdateColorFromSv(x, y);
        } else if (hueRect.Contains(lx, ly)) {
            _draggingHue = true;
            SetCapture(_hwnd);
            UpdateColorFromHue(y);
        } else if (HitTestColorPopover(x, y, idx)) {
            _activeColor = kPalette[static_cast<size_t>(idx)];
            const auto hsv = _activeColor.ToHsv();
            _pickerHue = hsv.h;
            _pickerSat = hsv.s;
            _pickerVal = hsv.v;
            _colorPopoverOpen = false;
            InvalidateRect(_hwnd, nullptr, FALSE);
        } else if (okRect.Contains(lx, ly)) {
            _colorPopoverOpen = false;
            InvalidateRect(_hwnd, nullptr, FALSE);
        }
        return; // Always consume clicks inside the color picker.
    }
    if (_colorPopoverOpen) {
        _colorPopoverOpen = false;
        InvalidateRect(_hwnd, nullptr, FALSE);
        return; // Dismissing the color picker should not accidentally draw or trigger reselect.
    }

    if (_hasSelection && _verticalBarRect.Contains(x, y)) {
        if (HitTestVerticalBar(x, y, idx)) {
            CommitInlineText();
            if (idx < 7) {
                const auto clicked = static_cast<ToolKind>(idx);
                if (_activeTool == clicked) {
                    _activeTool.reset();
                } else {
                    _activeTool = clicked;
                }
            } else if (idx == 7) {
                _colorPopoverOpen = !_colorPopoverOpen;
            } else if (idx == 8) {
                ExecuteUndo();
            }
            InvalidateRect(_hwnd, nullptr, FALSE);
        }
        return; // Always consume clicks inside bar padding/separators.
    }

    if (_hasSelection && _horizontalBarRect.Contains(x, y)) {
        if (HitTestHorizontalBar(x, y, idx)) {
            CommitInlineText();
            if (idx == 0) ExecuteCopy();
            else if (idx == 1) ExecuteSave();
            else if (idx == 2) SelectFullScreen(true);
            else if (idx == 3) CloseSafely();
        }
        return; // Always consume clicks inside bar padding/separators.
    }

    if (_textEdit) {
        CommitInlineText();
    }

    if (!_hasSelection) {
        _isSelecting = true;
        _selection = IntRect{x, y, 0, 0};
        SetCapture(_hwnd);
        return;
    }

    // Resize handles/edges always take priority over active drawing tool.
    const int handle = HitTestResizeHandle(x, y);
    if (handle >= 0) {
        _activeResizeHandle = handle;
        _dragInitialSelection = _selection;
        SetCapture(_hwnd);
        return;
    }

    if (_activeTool.has_value() && _selection.Contains(x, y)) {
        if (*_activeTool == ToolKind::Text) {
            BeginInlineText(x, y);
            return;
        }
        _isDrawing = true;
        AnnotationItem item;
        item.tool = *_activeTool;
        item.color = _activeColor;
        item.strokeWidth = 3.0f;
        item.start = PointF{static_cast<float>(x), static_cast<float>(y)};
        item.end = item.start;
        if (item.tool == ToolKind::Pen || item.tool == ToolKind::Highlighter) {
            item.points.push_back(item.start);
        }
        _activeItem = std::move(item);
        ResetActiveStrokeState();
        SetCapture(_hwnd);
        return;
    }

    if (_selection.Contains(x, y)) {
        _isMovingSelection = true;
        _dragInitialSelection = _selection;
        SetCapture(_hwnd);
        return;
    }

    // Defer re-selection until the user actually drags (>= 4×4 px), so a stray click never wipes drawings.
    _pendingReselect = true;
    SetCapture(_hwnd);
}

void OverlayWindow::OnMouseMove(int x, int y) {
    _lastMouse = POINT{x, y};

    if (_draggingSv) {
        UpdateColorFromSv(x, y);
        return;
    }
    if (_draggingHue) {
        UpdateColorFromHue(y);
        return;
    }

    if (_pendingReselect) {
        const int cx = std::clamp(x, 0, _virtualBounds.width);
        const int cy = std::clamp(y, 0, _virtualBounds.height);
        const int dx = std::abs(cx - _dragStart.x);
        const int dy = std::abs(cy - _dragStart.y);
        if (dx < 4 || dy < 4) {
            return;
        }
        _pendingReselect = false;
        _isSelecting = true;
        CancelInlineText();
        const bool hadWorking = !_workingBuffer.empty();
        ClearAnnotations();
        if (hadWorking) {
            _workingBuffer.Clear();
            RebuildCaptureBitmap();
        }
        _selection = IntRect::FromPoints(_dragStart.x, _dragStart.y, cx, cy);
        _hasSelection = !_selection.empty();
        UpdateToolbarRects();
        InvalidateRect(_hwnd, nullptr, FALSE);
        return;
    }

    if (_isSelecting) {
        const int cx = std::clamp(x, 0, _virtualBounds.width);
        const int cy = std::clamp(y, 0, _virtualBounds.height);
        _selection = IntRect::FromPoints(_dragStart.x, _dragStart.y, cx, cy);
        _hasSelection = !_selection.empty();
        UpdateToolbarRects();
        InvalidateRect(_hwnd, nullptr, FALSE);
        return;
    }

    if (_activeResizeHandle >= 0) {
        const int cx = std::clamp(x, 0, _virtualBounds.width);
        const int cy = std::clamp(y, 0, _virtualBounds.height);
        int l = _dragInitialSelection.x;
        int t = _dragInitialSelection.y;
        int r = _dragInitialSelection.right();
        int b = _dragInitialSelection.bottom();
        switch (_activeResizeHandle) {
            case 0: l = cx; t = cy; break;
            case 1: t = cy; break;
            case 2: r = cx; t = cy; break;
            case 3: r = cx; break;
            case 4: r = cx; b = cy; break;
            case 5: b = cy; break;
            case 6: l = cx; b = cy; break;
            case 7: l = cx; break;
            default: break;
        }
        const IntRect next = IntRect::FromPoints(l, t, r, b);
        if (next.width >= 4 && next.height >= 4) {
            _selection = next;
            InvalidateAnnotationLayerIfHasText();
            UpdateToolbarRects();
            InvalidateRect(_hwnd, nullptr, FALSE);
        }
        return;
    }

    if (_isMovingSelection) {
        const int dx = x - _dragStart.x;
        const int dy = y - _dragStart.y;
        int nx = std::clamp(_dragInitialSelection.x + dx, 0, std::max(0, _virtualBounds.width - _dragInitialSelection.width));
        int ny = std::clamp(_dragInitialSelection.y + dy, 0, std::max(0, _virtualBounds.height - _dragInitialSelection.height));
        _selection.x = nx;
        _selection.y = ny;
        InvalidateAnnotationLayerIfHasText();
        UpdateToolbarRects();
        InvalidateRect(_hwnd, nullptr, FALSE);
        return;
    }

    if (_isDrawing && _activeItem) {
        const float cx = static_cast<float>(std::clamp(x, _selection.x, _selection.right()));
        const float cy = static_cast<float>(std::clamp(y, _selection.y, _selection.bottom()));
        const PointF p{cx, cy};
        _activeItem->end = p;
        if (_activeItem->tool == ToolKind::Pen || _activeItem->tool == ToolKind::Highlighter) {
            constexpr size_t kMaxStrokePoints = 8192;
            if (_activeItem->points.empty()) {
                _activeItem->points.push_back(p);
            } else if (_activeItem->points.size() < kMaxStrokePoints) {
                const PointF& last = _activeItem->points.back();
                const float dx = p.x - last.x;
                const float dy = p.y - last.y;
                if ((dx * dx + dy * dy) >= 2.25f) {
                    _activeItem->points.push_back(p);
                }
            }
        }
        InvalidateRect(_hwnd, nullptr, FALSE);
        return;
    }

    // Hover states.
    int newV = -1, newH = -1, newC = -1;
    HitTestVerticalBar(x, y, newV);
    HitTestHorizontalBar(x, y, newH);
    HitTestColorPopover(x, y, newC);
    if (newV != _hoverVIndex || newH != _hoverHIndex || newC != _hoverColorIndex) {
        _hoverVIndex = newV;
        _hoverHIndex = newH;
        _hoverColorIndex = newC;
        if (newV != -1 || newH != -1 || newC != -1) {
            TRACKMOUSEEVENT tme{};
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = _hwnd;
            TrackMouseEvent(&tme);
        }
        InvalidateRect(_hwnd, nullptr, FALSE);
    }
}

void OverlayWindow::OnLButtonUp(int x, int y) {
    (void)x;
    (void)y;
    // Release capture AFTER committing state so WM_CAPTURECHANGED never cancels the finished stroke/selection.
    struct CaptureReleaser {
        HWND hwnd;
        ~CaptureReleaser() {
            if (hwnd && GetCapture() == hwnd) {
                ReleaseCapture();
            }
        }
    } releaseGuard{_hwnd};

    if (_draggingSv || _draggingHue) {
        _draggingSv = false;
        _draggingHue = false;
        return;
    }

    if (_pendingReselect) {
        _pendingReselect = false;
        return;
    }

    if (_isSelecting) {
        _isSelecting = false;
        _hasSelection = (_selection.width >= 4 && _selection.height >= 4);
        if (!_hasSelection) {
            _selection = IntRect{};
        }
        UpdateToolbarRects();
        InvalidateRect(_hwnd, nullptr, FALSE);
        return;
    }

    if (_activeResizeHandle >= 0) {
        _activeResizeHandle = -1;
        UpdateToolbarRects();
        InvalidateRect(_hwnd, nullptr, FALSE);
        return;
    }

    if (_isMovingSelection) {
        _isMovingSelection = false;
        UpdateToolbarRects();
        InvalidateRect(_hwnd, nullptr, FALSE);
        return;
    }

    if (_isDrawing && _activeItem) {
        _isDrawing = false;
        if (_activeItem->tool == ToolKind::Pixelate) {
            const IntRect region = IntRect::FromPoints(
                static_cast<int>(_activeItem->start.x),
                static_cast<int>(_activeItem->start.y),
                static_cast<int>(_activeItem->end.x),
                static_cast<int>(_activeItem->end.y)).Intersect(_selection);
            if (!region.empty() && EnsureWorkingBuffer()) {
                // Store clipped bounds so Undo replay never pixelates outside the selection.
                _activeItem->start = PointF{static_cast<float>(region.x), static_cast<float>(region.y)};
                _activeItem->end = PointF{static_cast<float>(region.right()), static_cast<float>(region.bottom())};
                PixelateFilter::ApplyInPlace(_workingBuffer, region, _activeItem->pixelBlockSize);
                RebuildCaptureBitmap();
                _undoStack.Push(std::move(*_activeItem));
            }
        } else if (_activeItem->tool == ToolKind::Line || _activeItem->tool == ToolKind::Arrow || _activeItem->tool == ToolKind::Rectangle) {
            const float dx = _activeItem->end.x - _activeItem->start.x;
            const float dy = _activeItem->end.y - _activeItem->start.y;
            if ((dx * dx + dy * dy) >= 4.0f) {
                _undoStack.Push(std::move(*_activeItem));
            }
        } else {
            _undoStack.Push(std::move(*_activeItem));
        }
        _activeItem.reset();
        ResetActiveStrokeState();
        InvalidateRect(_hwnd, nullptr, FALSE);
    }
}

void OverlayWindow::ExecuteUndo() {
    if (!_undoStack.CanUndo()) {
        return;
    }
    const bool wasPixelate = (_undoStack.Items().back().tool == ToolKind::Pixelate);
    if (!_undoStack.Undo()) {
        return;
    }
    if (wasPixelate) {
        _cachedAnnotationCount = std::min(_cachedAnnotationCount, _undoStack.Items().size());
        const bool anyPixelateLeft = std::any_of(
            _undoStack.Items().begin(), _undoStack.Items().end(),
            [](const AnnotationItem& item) { return item.tool == ToolKind::Pixelate; });
        if (!anyPixelateLeft) {
            _workingBuffer.Clear();
        } else {
            _workingBuffer = _capture.DeepCopy();
            if (!_workingBuffer.empty()) {
                for (const auto& item : _undoStack.Items()) {
                    if (item.tool == ToolKind::Pixelate) {
                        const IntRect region = IntRect::FromPoints(
                            static_cast<int>(item.start.x),
                            static_cast<int>(item.start.y),
                            static_cast<int>(item.end.x),
                            static_cast<int>(item.end.y));
                        PixelateFilter::ApplyInPlace(_workingBuffer, region, item.pixelBlockSize);
                    }
                }
            }
        }
        RebuildCaptureBitmap();
    } else {
        _annotationLayerDirty = true;
        _cachedAnnotationCount = 0;
    }
    InvalidateRect(_hwnd, nullptr, FALSE);
}

void OverlayWindow::ExecuteRedo() {
    if (!_undoStack.Redo()) {
        return;
    }
    if (!_undoStack.Items().empty() && _undoStack.Items().back().tool == ToolKind::Pixelate && EnsureWorkingBuffer()) {
        const auto& item = _undoStack.Items().back();
        const IntRect region = IntRect::FromPoints(
            static_cast<int>(item.start.x),
            static_cast<int>(item.start.y),
            static_cast<int>(item.end.x),
            static_cast<int>(item.end.y));
        PixelateFilter::ApplyInPlace(_workingBuffer, region, item.pixelBlockSize);
        RebuildCaptureBitmap();
    }
    InvalidateRect(_hwnd, nullptr, FALSE);
}

void OverlayWindow::SelectFullScreen(bool cycleClear) {
    if (_hwnd && GetCapture() == _hwnd) {
        ReleaseCapture();
    }
    _isSelecting = false;
    _pendingReselect = false;
    _isMovingSelection = false;
    _activeResizeHandle = -1;
    if (_isDrawing) {
        _isDrawing = false;
        _activeItem.reset();
        ResetActiveStrokeState();
    }

    const IntRect fullVirtual{0, 0, _virtualBounds.width, _virtualBounds.height};
    POINT refPt{};
    if (_hasSelection && !_selection.empty() && !(_selection == fullVirtual)) {
        refPt.x = _virtualBounds.x + _selection.x + _selection.width / 2;
        refPt.y = _virtualBounds.y + _selection.y + _selection.height / 2;
    } else {
        GetCursorPos(&refPt);
    }

    HMONITOR hMon = MonitorFromPoint(refPt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    IntRect monitorRect = fullVirtual;
    if (hMon && GetMonitorInfoW(hMon, &mi)) {
        monitorRect = IntRect{
            mi.rcMonitor.left - _virtualBounds.x,
            mi.rcMonitor.top - _virtualBounds.y,
            mi.rcMonitor.right - mi.rcMonitor.left,
            mi.rcMonitor.bottom - mi.rcMonitor.top,
        }.Intersect(fullVirtual);
    }

    const bool hasMultiMonitor = !(monitorRect == fullVirtual);
    auto clearToReselect = [&]() {
        CancelInlineText();
        const bool hadWorking = !_workingBuffer.empty();
        _hasSelection = false;
        _selection = IntRect{};
        _activeTool.reset();
        _colorPopoverOpen = false;
        ClearAnnotations();
        if (hadWorking) {
            _workingBuffer.Clear();
            RebuildCaptureBitmap();
        }
    };

    if (cycleClear && _hasSelection && _selection == fullVirtual) {
        clearToReselect();
    } else if (cycleClear && _hasSelection && _selection == monitorRect) {
        if (hasMultiMonitor) {
            _selection = fullVirtual;
            _hasSelection = true;
            InvalidateAnnotationLayerIfHasText();
        } else {
            clearToReselect();
        }
    } else {
        _selection = monitorRect;
        _hasSelection = !_selection.empty();
        InvalidateAnnotationLayerIfHasText();
    }

    UpdateToolbarRects();
    if (_hwnd) {
        InvalidateRect(_hwnd, nullptr, FALSE);
    }
}

void OverlayWindow::OnKeyDown(WPARAM vk) {
    if (_modalDialogOpen) {
        return;
    }
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    if (vk == VK_ESCAPE) {
        if (_colorPopoverOpen) {
            _colorPopoverOpen = false;
            _draggingSv = false;
            _draggingHue = false;
            if (_hwnd && GetCapture() == _hwnd) {
                ReleaseCapture();
            }
            InvalidateRect(_hwnd, nullptr, FALSE);
        } else if (_textEdit) {
            CancelInlineText();
        } else {
            CloseSafely();
        }
    } else if (vk == VK_RETURN && _colorPopoverOpen) {
        _colorPopoverOpen = false;
        _draggingSv = false;
        _draggingHue = false;
        if (_hwnd && GetCapture() == _hwnd) {
            ReleaseCapture();
        }
        InvalidateRect(_hwnd, nullptr, FALSE);
    } else if (ctrl && vk == 'A') {
        SelectFullScreen(true);
    } else if (ctrl && vk == 'Z') {
        ExecuteUndo();
    } else if (ctrl && vk == 'Y') {
        ExecuteRedo();
    } else if (ctrl && vk == 'C') {
        ExecuteCopy();
    } else if (ctrl && vk == 'S') {
        ExecuteSave();
    }
}

void OverlayWindow::UpdateCursor(int x, int y) {
    if (_hasSelection && (_verticalBarRect.Contains(x, y) || _horizontalBarRect.Contains(x, y) || (_colorPopoverOpen && _colorPopoverRect.Contains(x, y)))) {
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        return;
    }

    if (_hasSelection) {
        const int handle = HitTestResizeHandle(x, y);
        if (handle >= 0) {
            LPCWSTR cursorId = IDC_ARROW;
            switch (handle) {
                case 0: case 4: cursorId = IDC_SIZENWSE; break;
                case 2: case 6: cursorId = IDC_SIZENESW; break;
                case 1: case 5: cursorId = IDC_SIZENS; break;
                case 3: case 7: cursorId = IDC_SIZEWE; break;
                default: break;
            }
            SetCursor(LoadCursorW(nullptr, cursorId));
            return;
        }
    }

    if (_hasSelection && _activeTool.has_value() && _selection.Contains(x, y)) {
        switch (*_activeTool) {
            case ToolKind::Text:
                SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
                return;
            case ToolKind::Pen:
            case ToolKind::Highlighter:
                SetCursor(_penCursor ? _penCursor : LoadCursorW(nullptr, IDC_ARROW));
                return;
            default:
                SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                return;
        }
    }

    if (_hasSelection && _selection.Contains(x, y)) {
        SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
        return;
    }

    SetCursor(LoadCursorW(nullptr, IDC_CROSS));
}

PixelBuffer OverlayWindow::ComposeSelection() {
    CommitInlineText();
    if (!_hasSelection || _selection.empty()) {
        return PixelBuffer{};
    }

    PixelBuffer crop = ActiveBuffer().Crop(_selection);
    if (crop.empty()) {
        return PixelBuffer{};
    }

    // Render vector & text annotations onto the cropped bitmap via WIC + Direct2D.
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
        return crop;
    }

    ComPtr<IWICBitmap> wicBmp;
    if (FAILED(wic->CreateBitmapFromMemory(
            static_cast<UINT>(crop.width),
            static_cast<UINT>(crop.height),
            GUID_WICPixelFormat32bppPBGRA,
            static_cast<UINT>(crop.stride),
            static_cast<UINT>(crop.pixels.size()),
            crop.pixels.data(),
            &wicBmp))) {
        return crop;
    }

    ComPtr<ID2D1RenderTarget> rt;
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);
    if (FAILED(_d2dFactory->CreateWicBitmapRenderTarget(wicBmp.Get(), props, &rt))) {
        return crop;
    }

    ComPtr<ID2D1SolidColorBrush> exportBrush;
    if (SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &exportBrush))) {
        const IntRect exportBounds{0, 0, crop.width, crop.height};
        rt->BeginDraw();
        for (const auto& item : _undoStack.Items()) {
            if (item.tool != ToolKind::Pixelate) {
                RenderAnnotation(
                    rt.Get(), exportBrush.Get(), item,
                    static_cast<float>(_selection.x), static_cast<float>(_selection.y), exportBounds);
            }
        }
        rt->EndDraw();
    }

    WICRect wr{0, 0, crop.width, crop.height};
    wicBmp->CopyPixels(&wr, static_cast<UINT>(crop.stride), static_cast<UINT>(crop.pixels.size()), crop.pixels.data());
    for (size_t i = 3; i < crop.pixels.size(); i += 4) {
        crop.pixels[i] = 0xFF;
    }
    return crop;
}

void OverlayWindow::ExecuteCopy() {
    if (_modalDialogOpen || !_hasSelection || _selection.empty()) {
        return;
    }
    PixelBuffer finalImg = ComposeSelection();
    if (!finalImg.empty() && ImageExportService::CopyToClipboard(_hwnd, finalImg)) {
        if (_onNotify) {
            _onNotify(L"SwiftShot", L"نُسخت الصورة إلى الحافظة.");
        }
        CloseSafely();
    } else {
        if (_onNotify) {
            _onNotify(L"SwiftShot", L"تعذّر نسخ الصورة إلى الحافظة.");
        }
    }
}

void OverlayWindow::ExecuteSave() {
    if (_modalDialogOpen || !_hasSelection || _selection.empty()) {
        return;
    }
    PixelBuffer finalImg = ComposeSelection();
    if (finalImg.empty()) {
        if (_onNotify) {
            _onNotify(L"SwiftShot", L"تعذّر تجهيز الصورة للحفظ.");
        }
        return;
    }

    std::error_code ec;
    std::filesystem::create_directories(_settings.saveDirectory, ec);

    ComPtr<IFileSaveDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
        if (_onNotify) {
            _onNotify(L"SwiftShot", L"تعذّر فتح نافذة الحفظ.");
        }
        return;
    }

    const COMDLG_FILTERSPEC filters[] = {
        {L"PNG Image (*.png)", L"*.png"},
        {L"JPEG Image (*.jpg)", L"*.jpg"},
    };
    dlg->SetFileTypes(2, filters);
    dlg->SetFileTypeIndex(_settings.defaultFormat == ImageFormat::Jpg ? 2u : 1u);
    dlg->SetDefaultExtension(_settings.defaultFormat == ImageFormat::Jpg ? L"jpg" : L"png");
    const std::wstring defaultName = ImageExportService::BuildDefaultFileName(_settings.defaultFormat);
    dlg->SetFileName(defaultName.c_str());

    ComPtr<IShellItem> folderItem;
    if (SUCCEEDED(SHCreateItemFromParsingName(_settings.saveDirectory.c_str(), nullptr, IID_PPV_ARGS(&folderItem)))) {
        dlg->SetFolder(folderItem.Get());
        dlg->SetDefaultFolder(folderItem.Get());
    }

    bool saved = false;
    std::shared_ptr<bool> alive = _alive;
    _modalDialogOpen = true;
    const HRESULT showHr = dlg->Show(_hwnd);
    if (!*alive) {
        return;
    }
    _modalDialogOpen = false;

    if (SUCCEEDED(showHr)) {
        ComPtr<IShellItem> resultItem;
        if (SUCCEEDED(dlg->GetResult(&resultItem))) {
            PWSTR rawPath = nullptr;
            if (SUCCEEDED(resultItem->GetDisplayName(SIGDN_FILESYSPATH, &rawPath)) && rawPath) {
                std::wstring savePath(rawPath);
                CoTaskMemFree(rawPath);

                ImageFormat fmt = _settings.defaultFormat;
                const std::wstring ext = std::filesystem::path(savePath).extension().wstring();
                if (_wcsicmp(ext.c_str(), L".jpg") == 0 || _wcsicmp(ext.c_str(), L".jpeg") == 0) {
                    fmt = ImageFormat::Jpg;
                } else if (_wcsicmp(ext.c_str(), L".png") == 0) {
                    fmt = ImageFormat::Png;
                } else {
                    UINT typeIndex = 0;
                    if (SUCCEEDED(dlg->GetFileTypeIndex(&typeIndex))) {
                        fmt = (typeIndex == 2) ? ImageFormat::Jpg : ImageFormat::Png;
                    }
                }

                if (ImageExportService::SaveCleanImage(finalImg, savePath, fmt)) {
                    saved = true;
                    if (_onNotify) {
                        _onNotify(L"SwiftShot", L"حُفظت الصورة بنجاح.");
                    }
                } else if (_onNotify) {
                    _onNotify(L"SwiftShot", L"تعذّر حفظ الصورة.");
                }
            }
        }
    }

    if (saved) {
        CloseSafely();
    } else if (_hwnd) {
        SetFocus(_hwnd);
        InvalidateRect(_hwnd, nullptr, FALSE);
    }
}

} // namespace swiftshot
