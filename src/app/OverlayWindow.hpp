#pragma once

#include "core/Annotations.hpp"
#include "core/Geometry.hpp"
#include "core/Imaging.hpp"
#include "core/Settings.hpp"

#include <Windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace swiftshot {

class OverlayWindow {
public:
    OverlayWindow(
        IntRect virtualBounds,
        PixelBuffer capture,
        AppSettings settings,
        std::function<void()> onClosed,
        std::function<void(const std::wstring&, const std::wstring&)> onNotify,
        bool initialFullScreen = false);
    ~OverlayWindow();

    bool Show();
    void CloseSafely();
    bool IsOpen() const noexcept { return _hwnd != nullptr; }

private:
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    bool CreateDeviceResources();
    void DiscardDeviceResources();
    void Render(const RECT* dirtyRect = nullptr);
    void RenderToolbarVertical(const IntRect& rect);
    void RenderToolbarHorizontal(const IntRect& rect);
    void RenderColorPopover();
    void EnsureColorPickerResources();
    void SetActiveColor(ColorRgba c);
    void InvalidateIntRect(const IntRect& r, int inflatePx = 2) const;
    void UpdateColorFromSv(int x, int y);
    void UpdateColorFromHue(int y);
    void RenderAnnotation(
        ID2D1RenderTarget* rt,
        ID2D1SolidColorBrush* brush,
        const AnnotationItem& item,
        float offsetX,
        float offsetY,
        const IntRect& clipBounds);
    void DrawToolGlyph(ID2D1RenderTarget* rt, int index, const D2D1_RECT_F& btnRect, bool active);
    void DrawActionGlyph(ID2D1RenderTarget* rt, int index, const D2D1_RECT_F& btnRect, bool enabled);
    void EnsureAnnotationTextFormat(float fontSize);
    void UpdateInlineTextDirection();
    const PixelBuffer& ActiveBuffer() const noexcept { return _workingBuffer.empty() ? _capture : _workingBuffer; }
    bool EnsureWorkingBuffer();
    int Scaled(int logical) const noexcept;
    float ScaledF(float logical) const noexcept;

    void OnLButtonDown(int x, int y);
    void OnMouseMove(int x, int y);
    void OnLButtonUp(int x, int y);
    void OnKeyDown(WPARAM vk);
    void UpdateCursor(int x, int y);

    void CommitInlineText();
    void BeginInlineText(int x, int y);
    void CancelInlineText();

    bool HitTestVerticalBar(int x, int y, int& outIndex) const;
    bool HitTestHorizontalBar(int x, int y, int& outIndex) const;
    bool HitTestColorPopover(int x, int y, int& outIndex) const;
    int HitTestResizeHandle(int x, int y) const;
    void UpdateToolbarRects();

    void ExecuteCopy();
    void ExecuteSave();
    void ExecuteUndo();
    void ExecuteRedo();
    void SelectFullScreen(bool toggleAllMonitors);
    PixelBuffer ComposeSelection();
    void RebuildCaptureBitmap();
    void ReleaseHeavyResources();

    static LRESULT CALLBACK TextEditSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static D2D1_COLOR_F ToD2D(ColorRgba c, float alphaScale = 1.0f);
    static HCURSOR CreatePenCursor();

    IntRect _virtualBounds{};
    PixelBuffer _capture{};
    PixelBuffer _workingBuffer{};
    AppSettings _settings{};
    std::function<void()> _onClosed;
    std::function<void(const std::wstring&, const std::wstring&)> _onNotify;

    HWND _hwnd = nullptr;
    HWND _textEdit = nullptr;
    WNDPROC _origTextEditProc = nullptr;
    HFONT _textEditFont = nullptr;
    HBRUSH _textEditBg = nullptr;
    HBRUSH _textEditLightBg = nullptr;
    HCURSOR _penCursor = nullptr;
    HCURSOR _cursorArrow = nullptr;
    HCURSOR _cursorCross = nullptr;
    HCURSOR _cursorIbeam = nullptr;
    HCURSOR _cursorSizeAll = nullptr;
    HCURSOR _cursorSizeNwSe = nullptr;
    HCURSOR _cursorSizeNeSw = nullptr;
    HCURSOR _cursorSizeNs = nullptr;
    HCURSOR _cursorSizeWe = nullptr;
    HCURSOR _lastCursor = nullptr;

    Microsoft::WRL::ComPtr<ID2D1Factory> _d2dFactory;
    Microsoft::WRL::ComPtr<IDWriteFactory> _dwriteFactory;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> _rt;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> _captureBitmap;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> _svHueBrush;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> _svBlackBrush;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> _hueBitmap;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> _brush;
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> _dashedStroke;
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> _roundStroke;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> _penGlyphGeom;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> _hlBodyGeom;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> _hlTipGeom;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _badgeFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _annotationTextFormat;
    float _annotationTextFormatSize = 0.0f;
    float _uiScale = 1.0f;
    float _textEditFontScale = 0.0f;
    bool _captureBitmapFailed = false;
    bool _hasPresentedFullFrame = false;
    bool _trackingMouseLeave = false;
    HMONITOR _cachedMonitor = nullptr;
    IntRect _cachedMonitorLocal{};

    bool _initialFullScreen = false;
    bool _hasSelection = false;
    bool _isSelecting = false;
    bool _pendingReselect = false;
    bool _isDrawing = false;
    bool _isMovingSelection = false;
    int _activeResizeHandle = -1;
    POINT _dragStart{};
    POINT _lastMouse{};
    IntRect _selection{};
    IntRect _dragInitialSelection{};

    std::optional<ToolKind> _activeTool;
    ColorRgba _activeColor{};
    std::wstring _activeColorHexW;
    float _pickerHue = 0.0f;
    float _pickerSat = 1.0f;
    float _pickerVal = 1.0f;
    float _svBrushHue = -1.0f;
    bool _draggingSv = false;
    bool _draggingHue = false;
    bool _colorPopoverOpen = false;
    IntRect _verticalBarRect{};
    IntRect _horizontalBarRect{};
    IntRect _colorPopoverRect{};
    int _hoverVIndex = -1;
    int _hoverHIndex = -1;
    int _hoverColorIndex = -1;

    UndoRedoStack _undoStack;
    std::optional<AnnotationItem> _activeItem;
    POINT _inlineTextPos{};
    int _inlineTextWidth = 220;
    bool _inlineTextRtl = false;
    bool _modalDialogOpen = false;
    bool _closing = false;
    std::shared_ptr<bool> _alive = std::make_shared<bool>(true);
};

} // namespace swiftshot
