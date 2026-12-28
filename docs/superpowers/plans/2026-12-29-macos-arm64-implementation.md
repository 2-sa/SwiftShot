# SwiftShot macOS (Apple Silicon `arm64`) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add a native, zero-dependency macOS Apple Silicon (`arm64`) version of SwiftShot inside `2-sa/SwiftShot`, sharing `swiftshot_core` and unified CI/Release packaging (`SwiftShot-macOS-arm64.dmg` + unified `SHA256SUMS.txt`) with zero Windows regressions.

**Architecture:** Make `src/core/Settings.{hpp,cpp}` cross-platform and add an Objective-C++20 (`-std=c++20`, `-fobjc-arc`) AppKit + ScreenCaptureKit + Carbon Hotkey + ImageIO + CommonCrypto + NSURLSession frontend under `src/macos/`, compiled via the unified `CMakeLists.txt` into `SwiftShot.app` (`arm64` only, macOS 14.0+). Per-display borderless overlay windows avoid macOS Separate Spaces clipping and preserve native Retina DPI.

**Tech Stack:** C++20, Objective-C++20 (ARC), CMake 3.20+, AppKit, CoreGraphics, CoreText, ScreenCaptureKit, Carbon (`HIToolbox`), ImageIO, UniformTypeIdentifiers, UserNotifications, CommonCrypto, Security, Foundation (`NSURLSession`), GitHub Actions (`windows-latest` + `macos-latest`).

**Spec:** [docs/superpowers/specs/2026-12-29-macos-arm64-design.md](../specs/2026-12-29-macos-arm64-design.md)

## Global Constraints

- **Target platform:** macOS 14.0+ (`CMAKE_OSX_DEPLOYMENT_TARGET=14.0`), Apple Silicon (`arm64`) ONLY — no `x86_64` / Universal2.
- **No obsoleted macOS 15 SDK APIs:** Never call `CGDisplayCreateImage` or `CGWindowListCreateImage`; use `ScreenCaptureKit` (`SCShareableContent` + `SCScreenshotManager`).
- **Zero Windows regressions:** `src/app/`, `src/installer/`, `tools/`, and the Windows branch of `CMakeLists.txt` must remain functionally intact.
- **Permission minimalism:** Use Carbon `RegisterEventHotKey` (never `CGEventTap` or global `NSEvent` keyboard monitors); only Screen Recording permission may ever be requested.
- **Strict network & privacy isolation:** Zero telemetry; `winhttp` allowed ONLY in `src/app/UpdateService.cpp`; `NSURLSession`/`CFNetwork` allowed ONLY in `src/macos/UpdateServiceMac.mm`; `curl`/`libcurl`/`wininet`/`winsock`/`ws2_32`/`urldownloadtofile`/`snapzero` forbidden everywhere in `src/`, `tools/`, `CMakeLists.txt`. Every HTTP request and redirect hop must pass `GitHubReleaseParser::IsAllowedGitHubHost()` over TLS 1.2+.
- **macOS ad-hoc updater policy:** Startup check (gated strictly on `autoUpdateOnStartup`) is **notify-only** (never silently replaces `.app` in background); 1-click manual install verifies SHA-256 fail-closed against `SHA256SUMS.txt` (`SwiftShot-macOS-arm64.dmg`), reminds the user about Screen Recording re-granting, and performs injection-free `posix_spawn` atomic swap + relaunch.
- **UI & Branding:** Discord flat dark palette (`#1E1F22`, `#2B2D31`, `#313338`, `#5865F2`, `#57F287`, `#DA373C`/`#F23F43`, `#F2F3F5`, `#949BA4`), Pixel-Feather transparent icon (`assets/SwiftShot.png` → `SwiftShot.icns`), authentic Arabic RTL copy (`/arabic-ui`), BiDi LTR isolates (`\u2066...\u2069`) on shortcuts and paths.
- **Release & push gating:** Keep version at `1.1.14`, do NOT push any branch, tag, or create a GitHub Release until the user explicitly asks. All commits stay local.

## Review Focus

1. **`kVK_ANSI_A == 0` keycode validation on macOS:** `SettingsStore::Load()` on Windows rejects `vk == 0`, which would silently drop `⌘ + Shift + A` on macOS — must accept `[0, 0x7F]` on `__APPLE__` and `[1, 0xFE]` on `_WIN32`. (Pinned in Task 1 tests.)
2. **UTF-32 `std::wstring` ↔ UTF-8 Arabic & supplementary-plane paths on macOS:** `wchar_t` is 32-bit on macOS; `WideToUtf8`/`Utf8ToWide` must round-trip Arabic directory paths and multi-byte text without `<codecvt>` or locale assumptions, and `SettingsStore::Save()` must replace atomically via POSIX `rename`. (Pinned in Task 1 tests.)
3. **Cross-platform privacy & redirect enforcement:** `PrivacyAuditTests.cpp` must scan `.m`/`.mm` files, reject `NSURLSession` outside `UpdateServiceMac.mm`, and assert `willPerformHTTPRedirection` + `IsAllowedGitHubHost` in `UpdateServiceMac.mm`. (Pinned in Task 1 & Task 6.)
4. **Ad-hoc TCC Screen Recording breakage recovery:** If `CGPreflightScreenCaptureAccess()` is false OR `SCShareableContent` fails due to authorization (stale entry toggled ON after an update), `ScreenCaptureMac` must show explicit remove-(`-`)-and-re-add recovery guidance and a button opening Screen Recording System Settings. (Pinned in Task 3 & Task 7.)
5. **Modal panel re-entrancy & idle memory cleanup:** Closing an overlay or Settings window while `NSSavePanel`/`NSOpenPanel` is open must not cause use-after-free (`std::shared_ptr<bool> alive` + `_modalDialogOpen`), and closing the overlay must call `PixelBuffer::Clear()` on all display buffers and drop cached `CGImageRef`s immediately. (Pinned in Task 4 & Task 5.)

---

### Task 1: Cross-Platform Core (`Settings`), Brand Icon Asset (`SwiftShot.png`), and Cross-Platform Tests

**Files:**
- Create: `assets/SwiftShot.png` (256×256 transparent PNG extracted verbatim from entry `[6]` of `assets/SwiftShot.ico`)
- Modify: `src/core/Settings.hpp`
- Modify: `src/core/Settings.cpp`
- Modify: `tests/AnnotationsAndSettingsTests.cpp`
- Modify: `tests/PrivacyAuditTests.cpp`

**Interfaces:**
- Produces (`src/core/Settings.hpp`):
  - `AppSettings::kModAlt = 0x0001u`, `kModCtrl = 0x0002u`, `kModShift = 0x0004u`, `kModSuper = 0x0008u`
  - `AppSettings::kDefaultHotkeyModifiers` (`0u` on `_WIN32`, `kModSuper | kModShift` on `__APPLE__`)
  - `AppSettings::kDefaultHotkeyVirtualKey` (`0x2Cu` on `_WIN32`, `0x07u` [`kVK_ANSI_X`] on `__APPLE__`)
  - `AppSettings::kMinHotkeyVirtualKey` (`1u` on `_WIN32`, `0u` on `__APPLE__`)
  - `AppSettings::kMaxHotkeyVirtualKey` (`0xFEu` on `_WIN32`, `0x7Fu` on `__APPLE__`)
  - `std::string WideToUtf8(std::wstring_view wide)` / `std::wstring Utf8ToWide(std::string_view utf8)` (portable UTF-16 on `_WIN32`, UTF-32 on non-Windows)
  - `std::filesystem::path GetDefaultSettingsFilePath()` (returns `%APPDATA%\SwiftShot\settings.ini` on `_WIN32` or `~/Library/Application Support/SwiftShot/settings.ini` on `__APPLE__`)

- [ ] **Step 1: Extract `assets/SwiftShot.png` from `assets/SwiftShot.ico`**

Run PowerShell to slice the exact 256×256 PNG payload (entry `[6]`) out of `assets/SwiftShot.ico` into `assets/SwiftShot.png`, and verify the PNG signature (`89 50 4E 47`) and `256×256` IHDR dimensions.

- [ ] **Step 2: Update `tests/AnnotationsAndSettingsTests.cpp` & `tests/PrivacyAuditTests.cpp` with cross-platform assertions**

Add/update tests:
- `SettingsStore_RoundTripsArabicPathsAndHandlesCorruptFile`: assert `def.hotkeyVirtualKey == AppSettings::kDefaultHotkeyVirtualKey` and `def.hotkeyModifiers == AppSettings::kDefaultHotkeyModifiers`.
- `SettingsStore_AllowsPlatformMinHotkeyVirtualKey`: verify `hotkeyVirtualKey=0` persists as `0` (`kVK_ANSI_A`) on `__APPLE__` and falls back to default on `_WIN32`, and `hotkeyVirtualKey=999` falls back to `AppSettings::kDefaultHotkeyVirtualKey` on both.
- `WideUtf8_RoundTripsArabicAndEmoji`: verify `Utf8ToWide(WideToUtf8(s)) == s` for Arabic path `L"/Users/اختبار/Pictures/SwiftShot"` and ASCII/symbols.
- `PrivacyAudit_NoForbiddenNetworkingOrTelemetryOutsideUpdateService`:
  - Include `.m` and `.mm` in scanned extensions.
  - Add `"libcurl"`, `"curl/curl.h"` to `kGloballyForbidden` and `"snapzero"` to `CMakeLists.txt` forbidden tokens.
  - Restrict `"nsurlsession"` and `"cfnetwork"` strictly to `src/macos/UpdateServiceMac.mm`.
  - When `src/macos/UpdateServiceMac.mm` exists, assert it contains `api.github.com`, `/repos/2-sa/SwiftShot/releases/latest`, `IsAllowedGitHubHost`, and `willPerformHTTPRedirection`.

- [ ] **Step 3: Implement cross-platform `src/core/Settings.hpp` and `src/core/Settings.cpp`**

- Add the portable modifier & default-hotkey constants in `AppSettings`.
- Keep the existing `_WIN32` path intact inside `#ifdef _WIN32`.
- Implement `#else` branch in `Settings.cpp` using `<pwd.h>`, `<unistd.h>`, `<cstdio>`, `<cstdlib>`:
  - Pure C++20 UTF-8 ↔ UTF-32 `WideToUtf8` / `Utf8ToWide` (handling 1–4 byte UTF-8 and replacing malformed sequences with U+FFFD).
  - `GetDefaultPicturesSwiftShot()` resolving `$HOME/Pictures/SwiftShot` (fallback `getpwuid`, then `/tmp/SwiftShot`).
  - `GetDefaultSettingsFilePath()` returning `$HOME/Library/Application Support/SwiftShot/settings.ini` on `__APPLE__`.
  - `SettingsStore::Load()` validating `[kMinHotkeyVirtualKey, kMaxHotkeyVirtualKey]`.
  - `SettingsStore::Save()` writing `<path>.tmp`, checking `out.good()`, and calling `::rename(tmpPath.c_str(), _filePath.c_str()) == 0` with cleanup on failure.

- [ ] **Step 4: Verify file integrity and commit**

Inspect `git diff` on `src/core/Settings.{hpp,cpp}`, `tests/`, and verify `assets/SwiftShot.png` is valid PNG.
```bash
git add assets/SwiftShot.png src/core/Settings.hpp src/core/Settings.cpp tests/AnnotationsAndSettingsTests.cpp tests/PrivacyAuditTests.cpp
git commit -m "feat(core): make Settings cross-platform and add macOS privacy audit & brand PNG"
```

---

### Task 2: macOS System Services — Bundle `Info.plist.in`, Carbon Global Hotkey, and LaunchAgent Login Item

**Files:**
- Create: `src/macos/Info.plist.in`
- Create: `src/macos/GlobalHotkeyMac.hpp`
- Create: `src/macos/GlobalHotkeyMac.mm`
- Create: `src/macos/LoginItemMac.hpp`
- Create: `src/macos/LoginItemMac.mm`

**Interfaces:**
- Consumes: `AppSettings::kModAlt/kModCtrl/kModShift/kModSuper` from `core/Settings.hpp`
- Produces:
  - `src/macos/Info.plist.in`: `CFBundleIdentifier = io.github.2-sa.SwiftShot`, `CFBundleIconFile = SwiftShot.icns`, `CFBundleShortVersionString = @PROJECT_VERSION@`, `LSMinimumSystemVersion = 14.0`, `LSUIElement = true`, `NSHighResolutionCapable = true`, `NSScreenCaptureUsageDescription` (Arabic explanation).
  - `swiftshot::GlobalHotkeyMac`:
    - `bool Register(uint32_t modifiers, uint32_t keyCode, std::function<void()> onTriggered)`
    - `void Unregister()`
    - `bool IsRegistered() const noexcept`
    - `static std::string FormatHotkeyUtf8(uint32_t modifiers, uint32_t keyCode)` (returns LTR-isolated `\u2066...\u2069`, e.g. `\u2066⇧ + ⌘ + X\u2069` or `\u2066⌘ + Shift + X\u2069`)
    - `static bool IsValidHotkey(uint32_t modifiers, uint32_t keyCode) noexcept` (requires modifier != 0 OR function key `F1–F12`; rejects `kVK_Escape` / `kVK_Return`)
  - `swiftshot::LoginItemMac`:
    - `static bool SetEnabled(bool enabled)` (manages `~/Library/LaunchAgents/io.github.2-sa.SwiftShot.plist` atomically with XML-escaped executable path)
    - `static bool IsEnabled()`

- [ ] **Step 1: Create `src/macos/Info.plist.in`**

Configure bundle keys (`CFBundleExecutable`, `CFBundleIdentifier`, `CFBundleName=SwiftShot`, `CFBundleDisplayName=SwiftShot`, `CFBundleIconFile=SwiftShot.icns`, `LSUIElement=<true/>`, `LSMinimumSystemVersion=14.0`, `NSHighResolutionCapable=<true/>`, `NSScreenCaptureUsageDescription`).

- [ ] **Step 2: Implement `src/macos/GlobalHotkeyMac.{hpp,mm}`**

- Use `<Carbon/Carbon.h>` `InstallApplicationEventHandler` (installed once, removed in destructor) and `RegisterEventHotKey` with signature `'SWSH'` and id `1`.
- Map `kModAlt` → `optionKey`, `kModCtrl` → `controlKey`, `kModShift` → `shiftKey`, `kModSuper` → `cmdKey`.
- Ensure `onTriggered` dispatches safely on the main queue (`dispatch_async(dispatch_get_main_queue(), ...)`) if not already on main thread, and guard against invocation after `Unregister()`.
- Implement full ANSI keycode-to-label table (`kVK_ANSI_A`..`Z`, `0`..`9`, `F1`..`F12`, `Space`, `Tab`, `Delete`, `ForwardDelete`, `Home`, `End`, `PageUp`, `PageDown`, arrows, `-`, `=`, `[`, `]`, `;`, `'`, `,`, `.`, `/`, `\`, `` ` ``).

- [ ] **Step 3: Implement `src/macos/LoginItemMac.{hpp,mm}`**

- Resolve `~/Library/LaunchAgents/io.github.2-sa.SwiftShot.plist` and `[[NSBundle mainBundle] executablePath]`.
- XML-escape `&`, `<`, `>`, `"`, `'` in the executable path before writing the LaunchAgent plist via `.tmp` + `rename` (`0644` permissions). On `enabled == false`, `unlink` if present and return `true`.

- [ ] **Step 4: Commit**

```bash
git add src/macos/Info.plist.in src/macos/GlobalHotkeyMac.hpp src/macos/GlobalHotkeyMac.mm src/macos/LoginItemMac.hpp src/macos/LoginItemMac.mm
git commit -m "feat(macos): add Info.plist, Carbon global hotkey, and LaunchAgent login item"
```

---

### Task 3: Multi-Display Retina Screen Capture (`ScreenCaptureMac`) & EXIF-Free Image Export (`ImageExportMac`)

**Files:**
- Create: `src/macos/ScreenCaptureMac.hpp`
- Create: `src/macos/ScreenCaptureMac.mm`
- Create: `src/macos/ImageExportMac.hpp`
- Create: `src/macos/ImageExportMac.mm`

**Interfaces:**
- Consumes: `IntRect` (`core/Geometry.hpp`), `PixelBuffer` (`core/Imaging.hpp`), `AnnotationItem` (`core/Annotations.hpp`), `ImageFormat` (`core/Settings.hpp`)
- Produces:
  - `swiftshot::CapturedDisplayMac`:
    ```cpp
    struct CapturedDisplayMac {
        uint32_t displayId = 0;
        IntRect cgBoundsPoints{};   // Top-left origin in logical points
        double appKitFrameX = 0.0;  // Bottom-left origin in logical points
        double appKitFrameY = 0.0;
        double appKitFrameW = 0.0;
        double appKitFrameH = 0.0;
        double backingScale = 1.0;
        PixelBuffer pixels;         // Top-down BGRA32 at full Retina pixel dims
    };
    ```
  - `swiftshot::ScreenCaptureMac`:
    - `static bool HasPermission() noexcept`
    - `static void ShowPermissionRecoveryAlert(bool isPostUpdateLikely = false)` (Arabic alert with first-time + remove-`(-)`-and-re-add recovery steps + button opening `x-apple.systempreferences:com.apple.preference.security?Privacy_ScreenCapture`)
    - `static void CaptureAllDisplaysAsync(std::function<void(std::vector<CapturedDisplayMac>, bool permissionDenied)> completion)` (invokes `completion` on main queue)
  - `swiftshot::ImageExportMac`:
    - `static void DrawAnnotationCG(CGContextRef ctx, const AnnotationItem& item, float offsetX, float offsetY, float scale, const IntRect& clipBoundsPoints)` (shared CoreGraphics + CoreText renderer for both live overlay and export!)
    - `static bool IsArabicRtlText(std::wstring_view text) noexcept` (same Unicode range check as Windows `OverlayWindow`)
    - `static CGImageRef CreateCGImageFromPixelBuffer(const PixelBuffer& buf)` (caller releases with `CGImageRelease`)
    - `static CGImageRef ComposeSingleDisplay(const CapturedDisplayMac& display, const PixelBuffer& activePixels, const IntRect& selectionPoints, const std::vector<AnnotationItem>& annotations)` (caller releases)
    - `static CGImageRef ComposeAllDisplays(const std::vector<CapturedDisplayMac>& displays, const std::vector<const PixelBuffer*>& activeBuffers, const std::vector<std::vector<AnnotationItem>>& perDisplayAnnotations, bool opaqueBackground)` (stitches at `maxScale`; transparent gaps when `opaqueBackground == false`, black gaps when `true`; caller releases)
    - `static bool CopyImageToClipboard(CGImageRef image)` (EXIF-free PNG to `NSPasteboard`)
    - `static bool SaveImageAtomic(CGImageRef image, const std::filesystem::path& filePath, ImageFormat format)` (EXIF-free PNG or JPG 0.92 via `ImageIO`, `.tmp` + `rename`)

- [ ] **Step 1: Implement `src/macos/ScreenCaptureMac.{hpp,mm}`**

- Check `CGPreflightScreenCaptureAccess()`; if false, call `CGRequestScreenCaptureAccess()` and invoke `completion({}, true)` on main queue.
- Call `[SCShareableContent getShareableContentExcludingDesktopWindows:NO onScreenWindowsOnly:YES completionHandler:...]`. If `error != nil` (including `SCStreamErrorUserDeclined` / TCC authorization failure after ad-hoc update), dispatch `completion({}, true)` on main queue.
- Match each `SCDisplay` to its `NSScreen` (`[[screen.deviceDescription objectForKey:@"NSScreenNumber"] unsignedIntValue] == display.displayID`) to read `backingScaleFactor` and `screen.frame`.
- Build `SCContentFilter` excluding the `SCRunningApplication` whose `processID == getpid()` so SwiftShot's own Settings window never appears in captures.
- Capture each display via `[SCScreenshotManager captureImageWithFilter:configuration:completionHandler:]` with `dispatch_group_t`, copying each `CGImageRef` into a top-down BGRA32 `PixelBuffer` via `CGBitmapContextCreate` (sRGB, `kCGBitmapByteOrder32Little | kCGImageAlphaPremultipliedFirst`, flipped Y to top-down).

- [ ] **Step 2: Implement `src/macos/ImageExportMac.{hpp,mm}`**

- Implement `DrawAnnotationCG` in a flipped (top-left origin) CoreGraphics coordinate system for Pen, Line, Arrow (filled arrowhead polygon matching Windows geometry), Rectangle, Highlighter (`alpha = 0.38`, round caps), and Text (CoreText `CTFramesetter` with dynamic Arabic RTL paragraph alignment & word-wrap, flipping text matrix locally so glyphs render right-side-up in flipped contexts).
- Implement `ComposeSingleDisplay` (crops `activePixels` at `selectionPoints * backingScale`, renders non-Pixelate annotations into an sRGB `CGBitmapContext` at `backingScale`) and `ComposeAllDisplays` (computes virtual bounding box in CG points, allocates canvas at `maxScale = max(d.backingScale)` with `PixelBuffer`-equivalent safety limit `<= 16384×16384`, draws each display + its annotations at `(d.cgBoundsPoints - unionOrigin) * maxScale`).
- Implement `CopyImageToClipboard` and `SaveImageAtomic` using `CGImageDestinationCreateWithData` (`UTTypePNG` / `UTTypeJPEG` quality `0.92`, zero metadata properties) and atomic `.tmp` + `rename`.

- [ ] **Step 3: Commit**

```bash
git add src/macos/ScreenCaptureMac.hpp src/macos/ScreenCaptureMac.mm src/macos/ImageExportMac.hpp src/macos/ImageExportMac.mm
git commit -m "feat(macos): add ScreenCaptureKit Retina capture and EXIF-free ImageIO exporter"
```

---

### Task 4: Multi-Display Capture Overlay & Annotation Engine (`OverlayWindowMac`)

**Files:**
- Create: `src/macos/OverlayWindowMac.hpp`
- Create: `src/macos/OverlayWindowMac.mm`

**Interfaces:**
- Consumes: `CapturedDisplayMac` (`macos/ScreenCaptureMac.hpp`), `ImageExportMac` (`macos/ImageExportMac.hpp`), `ToolbarPositioner` (`core/ToolbarPositioner.hpp`), `UndoRedoStack`, `ColorRgba`, `ToolKind` (`core/Annotations.hpp`), `PixelateFilter` (`core/Imaging.hpp`), `AppSettings` (`core/Settings.hpp`)
- Produces:
  - `swiftshot::OverlaySessionMac`:
    ```cpp
    class OverlaySessionMac {
    public:
        OverlaySessionMac(
            std::vector<CapturedDisplayMac> displays,
            AppSettings settings,
            bool initialFullScreen,
            std::function<void(const std::string& colorHex)> onColorChanged,
            std::function<void(const std::string& title, const std::string& body)> onNotify,
            std::function<void()> onClosed);
        ~OverlaySessionMac();

        bool Show();
        void CloseSafely();
        bool IsOpen() const noexcept;
    };
    ```

- [ ] **Step 1: Define `OverlayWindowMac.hpp` and multi-display `OverlaySessionMac` state**

- Each `CapturedDisplayMac` gets one borderless `NSWindow` (`NSScreenSaverWindowLevel`, `NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary | NSWindowCollectionBehaviorStationary`, `canBecomeKeyWindow = YES`, `canBecomeMainWindow = YES`) hosting a flipped `NSView` (`isFlipped == YES`).
- Track per-display lazy `_workingBuffer` (`PixelBuffer`, allocated only on first Pixelate op), cached `CGImageRef`, and `UndoRedoStack` (O(1) Undo/Redo when not Pixelate; rebuilds `_workingBuffer` only when Pixelate is affected).
- Include `bool _modalDialogOpen = false`, `bool _closing = false`, and `std::shared_ptr<bool> _alive = std::make_shared<bool>(true)` to guard `NSSavePanel` re-entrancy identically to Windows.

- [ ] **Step 2: Implement selection, resize, move, reselect, and `⛶` full-screen cycle**

- Drag-to-select on any display activates that display (`_activeDisplayIndex`), normalizes `IntRect`, renders `rgba(0,0,0,0.48)` dim outside selection, crisp border + 8 handles + clamped `W × H` pixel dimension badge.
- Expanded resize grab zone: `14 pt` outward on corners, `10 pt` outward on edges (with dynamic inward cap for tiny selections).
- Clicking outside selection dismisses open color popover without drawing; otherwise arms `_pendingReselect` (ignores `< 4×4 pt` click, starts new selection on real drag).
- `⛶` button cycle: 1st press selects full current display; 2nd press (if `displays.size() > 1`) enables `_allDisplaysMode` (undims all windows, shows total stitched pixel badge, keeps per-display drawing local); 3rd press (or 2nd on single display) clears selection back to fresh drag.

- [ ] **Step 3: Implement toolbars, 7 tools, HSV color picker popover, RTL inline text, Copy/Save, and resource release**

- Position vertical tool bar (8 buttons: Pen, Line, Arrow, Rectangle, Highlighter, Text, Pixelate, Color Swatch) and horizontal action bar (6 buttons: Undo, Redo, Full-Screen, Copy, Save, Cancel) via `ToolbarPositioner::Compute(...)`.
- Render crisp CoreGraphics vector glyphs matching Windows Direct2D icons in Discord flat dark colors (`#2B2D31` bar, `#5865F2` active, `#383A40` hover, `#DA373C` close hover).
- Implement Pen/Highlighter point decimation (`>= 1.5 pt`, cap `8192`), inline `NSTextField` with live Arabic RTL detection (`ImageExportMac::IsArabicRtlText`) and luminance-aware subtle background tint, and HSV color picker popover (SV square + Hue strip + 8 presets + live hex persistence callback).
- Wire keyboard shortcuts: `⌘C` Copy, `⌘S` Save, `⌘Z` Undo, `⌘⇧Z` / `⌘Y` Redo, `Esc` (cancel inline text → close color popover → close overlay).
- On Copy/Save failure, keep overlay open and show an Arabic `NSAlert` (`تعذّر النسخ إلى الحافظة` / `تعذّر حفظ الصورة`).
- On `CloseSafely()`, cancel modal guards cleanly, release all `CGImageRef`s, call `PixelBuffer::Clear()` on every display's capture and working buffer, close all overlay `NSWindow`s, null `_onClosed` before destructor fallback, and fire `_onClosed()` once.

- [ ] **Step 4: Commit**

```bash
git add src/macos/OverlayWindowMac.hpp src/macos/OverlayWindowMac.mm
git commit -m "feat(macos): add multi-display Retina overlay, 7 annotation tools, and HSV color picker"
```

---

### Task 5: Compact 4-Tab Arabic RTL Settings Window (`SettingsWindowMac`)

**Files:**
- Create: `src/macos/SettingsWindowMac.hpp`
- Create: `src/macos/SettingsWindowMac.mm`

**Interfaces:**
- Consumes: `AppSettings`, `WideToUtf8`, `Utf8ToWide` (`core/Settings.hpp`), `UpdateReleaseInfo` (`core/UpdateManifest.hpp`), `GlobalHotkeyMac::FormatHotkeyUtf8` / `IsValidHotkey` (`macos/GlobalHotkeyMac.hpp`)
- Produces:
  - `swiftshot::UpdateCheckResultMac`:
    ```cpp
    enum class UpdateCheckStatusMac { UpToDate, UpdateAvailable, Error };
    struct UpdateCheckResultMac {
        UpdateCheckStatusMac status = UpdateCheckStatusMac::Error;
        std::optional<UpdateReleaseInfo> release;
        std::string errorMessageUtf8;
    };
    ```
  - `swiftshot::SettingsWindowMac`:
    ```cpp
    class SettingsWindowMac {
    public:
        SettingsWindowMac(
            const AppSettings& currentSettings,
            std::string currentVersionLabelUtf8,
            std::optional<UpdateReleaseInfo> initialAvailableUpdate,
            std::function<void(std::function<void(UpdateCheckResultMac)>)> onCheckUpdateAsync,
            std::function<void(const UpdateReleaseInfo&, std::function<void(int)>, std::function<void(bool, std::string)>)> onInstallUpdateAsync,
            std::function<void(bool)> onHotkeyListeningChanged,
            std::function<void(const AppSettings&)> onSaved,
            std::function<void()> onClosed);
        ~SettingsWindowMac();

        void Show();
        void FocusIfOpen();
        void SetAvailableUpdate(std::optional<UpdateReleaseInfo> release);
        bool IsOpen() const noexcept;
    };
    ```

- [ ] **Step 1: Implement `src/macos/SettingsWindowMac.{hpp,mm}`**

- Non-resizable `460 × 310 pt` Discord-dark Arabic RTL `NSWindow` (`#1E1F22` background, `#2B2D31` cards/tabs, `#5865F2` active tab & `حفظ` button, `NSAppearanceNameDarkAqua`, `NSUserInterfaceLayoutDirectionRightToLeft`, title `إعدادات SwiftShot`).
- 4 top tabs: `عام`, `الاختصارات`, `الصيغة`, `التحديث`:
  - `عام`: save directory field (LTR path) + `استعراض` (`NSOpenPanel` directories-only, guarded by `_modalDialogOpen` + `alive` token), `التشغيل تلقائياً مع macOS` switch, `إظهار الإشعارات` switch.
  - `الاختصارات`: LTR-isolated current hotkey display, `تغيير الاختصار` toggle button (captures keyDown via local `NSEvent` monitor while listening, validates via `GlobalHotkeyMac::IsValidHotkey`, cancels on `Esc` or `windowDidResignKey`), `استعادة الافتراضي` (`⌘ + Shift + X`).
  - `الصيغة`: `PNG (جودة كاملة بدون فقد)` vs `JPG (حجم أصغر)`.
  - `التحديث`: `الإصدار vX.Y.Z`, `التحقق تلقائياً من التحديثات عند التشغيل` switch, status text, `التحقق من التحديثات` / `تثبيت التحديث` button with `%` download progress, and concise inline note explaining Screen Recording permission re-granting after ad-hoc updates.
- Footer buttons: `حفظ` and `إلغاء`. Unregister local event monitor & notify `onHotkeyListeningChanged(false)` on close/destroy.

- [ ] **Step 2: Commit**

```bash
git add src/macos/SettingsWindowMac.hpp src/macos/SettingsWindowMac.mm
git commit -m "feat(macos): add 4-tab Discord-dark Arabic RTL Settings window"
```

---

### Task 6: Isolated Fail-Closed macOS Updater (`UpdateServiceMac`)

**Files:**
- Create: `src/macos/UpdateServiceMac.hpp`
- Create: `src/macos/UpdateServiceMac.mm`

**Interfaces:**
- Consumes: `SemVer`, `UpdateReleaseInfo`, `GitHubReleaseParser` (`core/UpdateManifest.hpp`), `UpdateCheckResultMac` (`macos/SettingsWindowMac.hpp`)
- Produces:
  - `swiftshot::UpdateServiceMac`:
    - `static constexpr const char* LatestReleaseApiUrl = "https://api.github.com/repos/2-sa/SwiftShot/releases/latest";`
    - `static constexpr const char* DmgAssetName = "SwiftShot-macOS-arm64.dmg";`
    - `static constexpr const char* ChecksumsAssetName = "SHA256SUMS.txt";`
    - `const SemVer& CurrentVersion() const noexcept`
    - `std::string CurrentVersionLabelUtf8() const`
    - `void CheckForUpdateAsync(std::function<void(UpdateCheckResultMac)> completion) const`
    - `void DownloadVerifyAndInstallAsync(const UpdateReleaseInfo& release, std::function<void(int)> onProgress, std::function<void(bool willRelaunch, std::string messageUtf8)> onDone) const`
    - `static bool VerifyFileSha256(const std::filesystem::path& filePath, const std::string& expectedHexLower)`

- [ ] **Step 1: Implement `src/macos/UpdateServiceMac.{hpp,mm}` with strict redirect & SHA-256 enforcement**

- Use `[NSURLSessionConfiguration ephemeralSessionConfiguration]` with `TLSMinimumSupportedProtocolVersion = tls_protocol_version_TLSv12`, timeouts (`15s` request / `120s` resource).
- Implement `SwiftShotUpdateSessionDelegate` conforming to `NSURLSessionTaskDelegate` & `NSURLSessionDownloadDelegate`:
  - `willPerformHTTPRedirection`: validate `newRequest.URL.absoluteString` via `GitHubReleaseParser::IsAllowedGitHubHost`; if rejected, pass `nil` to cancel the redirect immediately!
- Enforce response size caps (`2 MB` JSON, `256 KB` `SHA256SUMS.txt`, `100 MB` `.dmg`).
- Stream downloaded `.dmg` through `CC_SHA256_Init/Update/Final` (`<CommonCrypto/CommonDigest.h>`) and verify exact lowercase match with `GitHubReleaseParser::TryFindExpectedSha256(sums, DmgAssetName, expectedHex)`. Delete temp dir on mismatch (fail-closed).
- Implement safe installation:
  - Check if current bundle path ends with `/SwiftShot.app` and `access(parentDir, W_OK) == 0`.
  - If writable: re-verify SHA-256, run `/usr/bin/hdiutil attach -nobrowse -readonly -noautoopen -mountpoint <mountDir> <dmgPath>` via `posix_spawn`, check `<mountDir>/SwiftShot.app/Contents/MacOS/SwiftShot` exists as a regular file (`lstat`, non-symlink), run `/usr/bin/ditto` into `<parent>/.SwiftShot.app.new.<pid>`, detach `<mountDir>`, and spawn detached `/bin/sh -c '<static script using "$1" "$2" "$3" "$4">' -- <pid> <targetApp> <stagedApp> <tempDir>` via `posix_spawn` (zero shell interpolation!) to wait for PID exit, swap `.app` atomically, clean up, and `/usr/bin/open -a "$2"`. Report `willRelaunch = true`.
  - If not writable: open the verified `.dmg` in Finder via `[[NSWorkspace sharedWorkspace] openURL:...]` and report `willRelaunch = false` with an Arabic guidance message.

- [ ] **Step 2: Commit**

```bash
git add src/macos/UpdateServiceMac.hpp src/macos/UpdateServiceMac.mm
git commit -m "feat(macos): add isolated fail-closed NSURLSession updater with atomic app swap"
```

---

### Task 7: macOS Entrypoint, Menu Bar & Lifecycle Wiring (`main.mm`, `AppDelegate`)

**Files:**
- Create: `src/macos/AppDelegate.hpp`
- Create: `src/macos/AppDelegate.mm`
- Create: `src/macos/main.mm`

**Interfaces:**
- Consumes: `SettingsStore`, `GetDefaultSettingsFilePath` (`core/Settings.hpp`), `GlobalHotkeyMac`, `LoginItemMac`, `ScreenCaptureMac`, `OverlaySessionMac`, `SettingsWindowMac`, `UpdateServiceMac`
- Produces: Complete macOS application entrypoint and lifecycle wiring (`SwiftShot.app`).

- [ ] **Step 1: Implement `src/macos/AppDelegate.{hpp,mm}`**

- Load `AppSettings` from `GetDefaultSettingsFilePath()`, sync `LoginItemMac::SetEnabled(settings.startWithWindows)`.
- Create `NSStatusItem` with `SwiftShot.png` (`18×18 pt`, `template = NO`), dynamic Arabic tooltip with LTR-isolated hotkey, and dark Arabic RTL `NSMenu`:
  - `التقاط` (90 ms deferred capture)
  - `التقاط كامل الشاشة` (90 ms deferred full-screen capture)
  - Separator
  - `الإعدادات`
  - `التحقق من التحديثات` (updates to `تحديث متاح (vX.Y.Z)` when found)
  - Separator
  - `خروج`
- Register `GlobalHotkeyMac` (fall back cleanly with alert if shortcut conflicts with another app).
- Startup update check: ONLY if `settings.autoUpdateOnStartup == true`, schedule 3-second `dispatch_after` calling `updater.CheckForUpdateAsync` (**notify-only**, never auto-downloads or auto-replaces `.app`).
- Manual update install (from Settings or Menu Bar `تحديث متاح`): show concise Arabic confirmation reminding that Screen Recording permission may need re-enabling after updating (`إعدادات النظام ← الخصوصية والأمان ← تسجيل الشاشة`), then run `DownloadVerifyAndInstallAsync`, terminating `[NSApp terminate:nil]` only when `willRelaunch == true`.
- `ShowNotification(title, body)`: gated strictly on `settings.showNotifications` and valid bundle identifier via `UNUserNotificationCenter` (silent on startup!).

- [ ] **Step 2: Implement `src/macos/main.mm`**

- Create `~/Library/Application Support/SwiftShot` if needed and acquire non-blocking `flock(LOCK_EX | LOCK_NB)` on `SwiftShot.lock` (exit `0` cleanly if already running).
- Bootstrap `NSApplication` with `NSApplicationActivationPolicyAccessory`, attach `SwiftShotAppDelegate`, and call `[app run]`.

- [ ] **Step 3: Commit**

```bash
git add src/macos/AppDelegate.hpp src/macos/AppDelegate.mm src/macos/main.mm
git commit -m "feat(macos): wire single-instance entrypoint, Menu Bar UI, and notify-only startup updater"
```

---

### Task 8: Unified `CMakeLists.txt`, GitHub Actions `ci-release.yml`, and `README.md`

**Files:**
- Modify: `CMakeLists.txt`
- Modify: `.github/workflows/ci-release.yml`
- Modify: `README.md`

**Interfaces:**
- Consumes: All files from Tasks 1–7.
- Produces:
  - Cross-platform CMake build (`SwiftShot` + `SwiftShot-Setup` + `swiftshot_tests` on Windows; `SwiftShot.app` `arm64` + `SwiftShot.icns` + `swiftshot_tests` on macOS).
  - Dual-platform GitHub Actions CI (`build-test-windows` + `build-test-macos` + unified `release` with `SwiftShot-Setup.exe`, `SwiftShot-macOS-arm64.dmg`, and unified `SHA256SUMS.txt`).

- [ ] **Step 1: Update `CMakeLists.txt`**

- Keep `project(SwiftShot VERSION 1.1.14 LANGUAGES CXX)` (do NOT bump version!), and enable `OBJCXX` under `if(APPLE)`.
- Apply `NOMINMAX`/`UNICODE`/`WIN32_LEAN_AND_MEAN` and `shell32 ole32` strictly under `if(WIN32)`.
- Keep all existing Windows targets (`SwiftShot`, `PackPayload`, `SwiftShotPayload`, `SwiftShot-Setup`) unchanged inside `if(WIN32)`.
- Under `elseif(APPLE)`:
  - Set `CMAKE_OSX_ARCHITECTURES "arm64"` (if not overridden) and `CMAKE_OSX_DEPLOYMENT_TARGET "14.0"` (if not overridden).
  - Add custom command generating `${CMAKE_BINARY_DIR}/generated/SwiftShot.icns` from `assets/SwiftShot.png` via `sips` + `iconutil -c icns` (16/32/128/256/512 + `@2x` variants).
  - Configure `src/macos/Info.plist.in` into `${CMAKE_BINARY_DIR}/generated/Info.plist`.
  - Define `add_executable(SwiftShot MACOSX_BUNDLE ...)` with all `src/macos/*.mm` sources, `SwiftShot.icns`, and `assets/SwiftShot.png` marked `MACOSX_PACKAGE_LOCATION Resources`.
  - Set `-fobjc-arc -Wall -Wextra` on `.mm` files and link `swiftshot_core` plus `-framework AppKit`, `Foundation`, `CoreGraphics`, `CoreText`, `ScreenCaptureKit`, `Carbon`, `ImageIO`, `UniformTypeIdentifiers`, `UserNotifications`, `Security`.
- Keep `swiftshot_tests` outside platform `if/else` so CTest runs identically on both Windows and macOS.

- [ ] **Step 2: Update `.github/workflows/ci-release.yml`**

- Rename/structure `build-test-windows` (`windows-latest`) to write `publish/SHA256SUMS.win.txt` and upload `swiftshot-win-x64`.
- Add `build-test-macos` (`macos-latest`):
  - `cmake -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0`
  - `cmake --build build --parallel`
  - `ctest --test-dir build --output-on-failure`
  - `codesign --force --deep --sign - build/SwiftShot.app`
  - Stage `SwiftShot.app` + `/Applications` symlink and create `publish/SwiftShot-macOS-arm64.dmg` with `hdiutil create -volname "SwiftShot" -srcfolder dmg_stage -ov -format UDZO`.
  - Compute `shasum -a 256` -> `publish/SHA256SUMS.macos.txt`, upload `swiftshot-macos-arm64`.
- Update `release` (`needs: [build-test-windows, build-test-macos]`, `permissions: contents: write`, `if: startsWith(github.ref, 'refs/tags/v')`):
  - Download both artifacts, merge `SHA256SUMS.win.txt` + `SHA256SUMS.macos.txt` into `publish/SHA256SUMS.txt`, and upload `SwiftShot-Setup.exe`, `SwiftShot-macOS-arm64.dmg`, and `SHA256SUMS.txt`.

- [ ] **Step 3: Update `README.md`**

- Document macOS Apple Silicon (`arm64`, macOS 14.0+) installation (`SwiftShot-macOS-arm64.dmg`), default shortcut (`⌘ + Shift + X`), one-time Screen Recording permission, unsigned first-launch ("Open Anyway"), and post-update permission recovery note.

- [ ] **Step 4: Final local verification & commit**

- Verify `git status`, inspect `CMakeLists.txt` and `.github/workflows/ci-release.yml` carefully for YAML/CMake syntax errors, verify zero forbidden tokens (`snapzero`, `CGDisplayCreateImage`, `CGWindowListCreateImage`, `NSURLSession` outside `UpdateServiceMac.mm`, `winhttp` outside `UpdateService.cpp`).
```bash
git add CMakeLists.txt .github/workflows/ci-release.yml README.md
git commit -m "build(macos): add arm64 CMake bundle target, DMG CI workflow, and README docs"
```

---

## Self-Review Checklist (Completed)

- **Spec coverage:** Every section of `2026-12-29-macos-arm64-design.md` (§5.1–§5.11, including user's notify-only ad-hoc updater decision and TCC recovery UX) maps directly to Tasks 1–8.
- **Type & interface consistency:** `AppSettings` constants, `CapturedDisplayMac`, `ImageExportMac::DrawAnnotationCG`, `UpdateCheckResultMac`, `OverlaySessionMac`, `SettingsWindowMac`, `UpdateServiceMac`, `GlobalHotkeyMac`, and `LoginItemMac` signatures match across producer/consumer tasks.
- **Review Focus coverage:** All 5 edge cases are explicitly pinned in Tasks 1, 3, 4, 5, 6, and 7.
- **No premature release:** Version remains `1.1.14`, zero tags/pushes occur during plan execution.
