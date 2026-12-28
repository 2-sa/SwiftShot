# SwiftShot macOS (Apple Silicon `arm64`) Design Specification

- **Date:** 2026-12-29
- **Repository:** `2-sa/SwiftShot` (unified Windows + macOS repository)
- **Target Platform:** macOS 14.0+ (Sonoma / Sequoia), Apple Silicon (`arm64`) only
- **Status:** Ready for User Approval (Builder Check Complete)

---

## 1. Intent & Why

SwiftShot on Windows (`v1.1.14`) proved that a zero-dependency, native screenshot and quick-annotation tool can sit idle at `< 1 MB` RAM with `0%` CPU, instant Lightshot-style region selection, Discord flat dark UI, authentic Arabic RTL microcopy, strict offline-by-default privacy, and fail-closed SHA-256 auto-updates.

The user wants the same SwiftShot experience on **Apple Silicon (`arm64`) Macs** inside the **same repository** (`2-sa/SwiftShot`), publishing a native `.dmg` alongside the Windows installer in unified GitHub Releases, without Intel (`x86_64`) bloat and without compromising Windows stability or SwiftShot's privacy guarantees.

---

## 2. Goals, Non-Goals & Anti-Goals

### Goals
1. **Native Apple Silicon (`arm64`) Menu Bar App (`SwiftShot.app`):**
   - Pure native Objective-C++20 (`-std=c++20`, ARC enabled via `-fobjc-arc`) + AppKit + CoreGraphics + CoreText + ScreenCaptureKit + Carbon Hotkey + ImageIO + CommonCrypto + NSURLSession.
   - Zero third-party runtime dependencies, zero Electron/WebView/Qt/SwiftPM overhead.
   - Reuses `swiftshot_core` C++20 static library directly (`Geometry`, `Imaging`, `Annotations`, `ToolbarPositioner`, `Settings`, `UpdateManifest`).
2. **Feature Parity with Windows SwiftShot (`v1.1.14`):**
   - Global customizable capture shortcut (default: `⌘ + Shift + X`, avoiding macOS built-in `⌘ + Shift + 3/4/5`).
   - Multi-monitor & Retina (1x/2x mixed-DPI) crisp capture via `ScreenCaptureKit` (`SCScreenshotManager`), excluding SwiftShot's own windows.
   - Instant borderless capture overlay across all connected displays (Separate Spaces safe): drag-to-select, expanded grab-zone resize handles (`14pt` corners / `10pt` edges), move selection, drag-to-reselect outside selection (ignoring `< 4×4` clicks), and full-screen cycle button (`⛶`: current display → all displays → reset selection).
   - All 7 annotation tools: Pen (`القلم`), Line (`الخط`), Arrow (`السهم`), Rectangle (`المربع`), Highlighter (`التمييز`), Inline Text (`النص` with Arabic RTL detection & auto-direction), Pixelate (`التمويه` with lazy `_workingBuffer` copy).
   - Full HSV color picker popover (SV square + Hue bar + 8 quick swatches + `defaultColorHex` persistence).
   - Undo (`⌘Z`) / Redo (`⌘⇧Z` or `⌘Y`), Copy (`⌘C`) to `NSPasteboard` as lossless PNG, Save (`⌘S`) via `NSSavePanel` as EXIF-free PNG/JPG.
   - Compact 4-tab Discord-dark Arabic RTL Settings window (`عام`, `الاختصارات`, `الصيغة`, `التحديث`), `LaunchAgents` login item (default enabled), silent-on-startup notifications option.
   - Fail-closed SHA-256 GitHub Releases updater (`SwiftShot-macOS-arm64.dmg` verified against unified `SHA256SUMS.txt`): on macOS ad-hoc builds, checks automatically on startup (when enabled) and **notifies only** (Menu Bar item + Settings badge, no silent background replacement so macOS TCC Screen Recording permission is never unexpectedly invalidated); 1-click manual install updates `SwiftShot.app` atomically and warns about re-granting Screen Recording permission if needed.
3. **Unified Repository, Tests & CI/CD:**
   - Single `CMakeLists.txt` supporting both Windows (`x64`) and macOS (`arm64`).
   - Full `swiftshot_tests` CTest suite runs on BOTH `windows-latest` and `macos-latest`, including cross-platform privacy & branding audits.
   - GitHub Actions builds `SwiftShot-Setup.exe` (Windows) and `SwiftShot-macOS-arm64.dmg` (macOS `arm64`), merges both hashes into a single `SHA256SUMS.txt`, and publishes all 3 assets on tag release (`v*`).

### Non-Goals
- Intel (`x86_64`) or Universal2 binaries (user explicitly requested Apple Silicon `arm64` only).
- macOS versions older than 14.0 Sonoma (`SCScreenshotManager` is native on macOS 14.0+; older `CGDisplayCreateImage` / `CGWindowListCreateImage` APIs are obsoleted in macOS 15 SDK).
- Paid Apple Developer ID code-signing / notarization (app builds ad-hoc signed `codesign --force --deep --sign -` by default; optional signing hooks can be added later without redesign).
- Cloud uploads, account systems, telemetry, or new annotation tools beyond Windows parity.

### Anti-Goals (Failure Modes to Prevent)
- **Windows regressions:** Any change to `CMakeLists.txt`, `src/core/`, `tests/`, or CI that breaks Windows build, tests, or behavior is unacceptable.
- **Permission bloat:** Never require Accessibility or Input Monitoring permissions (use Carbon `RegisterEventHotKey`, NOT `CGEventTap` / global `NSEvent` key monitors). Only one-time Screen Recording permission is acceptable.
- **Privacy leakage:** No networking outside `src/app/UpdateService.cpp` (Windows) and `src/macos/UpdateServiceMac.mm` (macOS). Every network request must use HTTPS port 443 to `IsAllowedGitHubHost()` including every HTTP redirect, and startup network calls must remain strictly gated by `autoUpdateOnStartup`.
- **Command injection or unsafe self-update:** Never interpolate paths into shell strings or delete arbitrary paths during macOS `.app` swap.
- **High idle memory / CPU:** No polling timers in idle state; release all capture `PixelBuffer`s and `CGImage`s immediately on overlay close.

---

## 3. Approaches Considered

| Approach | Description | Trade-offs | Decision |
|---|---|---|---|
| **A. Objective-C++20 + AppKit + ScreenCaptureKit inside unified CMake (Picked)** | Native `.mm` platform layer under `src/macos/` linking directly against `swiftshot_core` in `CMakeLists.txt`. | Zero FFI/bridging glue; direct access to `AppSettings`, `PixelBuffer`, `Annotations`, `ToolbarPositioner`, `GitHubReleaseParser`; tiny binary; single CMake + CTest pipeline; ultra-low idle RAM. Slightly more verbose AppKit boilerplate than SwiftUI. | **Selected & approved by user** |
| **B. Swift / SwiftUI + C ABI wrapper over `swiftshot_core`** | Separate Xcode/SwiftPM project wrapping C++ core through an `extern "C"` bridge. | Modern Swift syntax, but forces duplicate build system (SwiftPM + CMake), marshaling boilerplate for `AnnotationItem`/`PixelBuffer`/`UpdateReleaseInfo`, higher SwiftUI runtime footprint, and harder CTest integration. | Rejected |
| **C. Cross-platform UI toolkit (Qt / SDL / Electron)** | Single UI codebase across Windows and macOS. | Destroys SwiftShot's sub-megabyte binary and `< 1 MB` idle RAM identity; breaks native Windows Direct2D/Win32 investment already shipped. | Rejected |

---

## 4. Constraints

1. **No local macOS compiler on developer workstation:** All macOS compilation, CTest execution, and DMG packaging are verified on GitHub Actions `macos-latest` (`arm64`, Xcode 16 / macOS 15 SDK). Code must therefore be written with strict `-Wall -Wextra` cleanliness, explicit Apple framework imports, and zero deprecated/obsoleted macOS 15 SDK APIs. *(Our call: keep all commits strictly local during implementation without pushing any branch; ask the user after local completion + code review whether they want to push a test branch or `main` to run `macos-latest` CI.)*
2. **Release gating:** Never bump `CMakeLists.txt` project version, tag, push, or publish a GitHub Release without explicit user approval.
3. **Brand & Arabic UI consistency:**
   - Exact Discord flat dark palette: `#1E1F22` (canvas/window base), `#2B2D31` (surfaces/cards/toolbars), `#313338` (inputs/hover), `#5865F2` (Blurple primary accent), `#57F287` (green), `#F23F43`/`#DA373C` (danger), `#F2F3F5` (primary text), `#949BA4` (secondary text).
   - Identical transparent Pixel-Feather brand icon extracted from `assets/SwiftShot.ico` (`256×256` PNG committed as `assets/SwiftShot.png`), converted to `SwiftShot.icns` via `sips` + `iconutil` during macOS CMake build.
   - Authentic Arabic RTL microcopy following `/arabic-ui` (verbal noun المصدر on buttons, direct phrasing, zero translationese, BiDi LTR isolation `\u2066...\u2069` around hotkey badges and paths).
   - Zero `SnapZero` tokens anywhere in `src/`, `tools/`, `CMakeLists.txt`.

---

## 5. Architecture & Detailed Technical Design

### 5.1 Repository Layout

```text
SwiftShot/
├── CMakeLists.txt                   # Unified Windows + macOS (arm64) build & CTest
├── assets/
│   ├── app.manifest                 # Windows only
│   ├── SwiftShot.ico                # Windows icon (unchanged)
│   └── SwiftShot.png                # 256×256 transparent Pixel-Feather PNG (extracted from .ico)
├── src/
│   ├── core/                        # Shared pure C++20 static library (swiftshot_core)
│   │   ├── Geometry.{hpp,cpp}
│   │   ├── Imaging.{hpp,cpp}
│   │   ├── Annotations.{hpp,cpp}
│   │   ├── ToolbarPositioner.{hpp,cpp}
│   │   ├── Settings.{hpp,cpp}       # Made cross-platform (#ifdef _WIN32 / #else)
│   │   └── UpdateManifest.{hpp,cpp}
│   ├── app/                         # Windows Win32/D2D1 app (unchanged)
│   ├── installer/                   # Windows zero-click installer (unchanged)
│   └── macos/                       # NEW: macOS arm64 Objective-C++20 AppKit app
│       ├── Info.plist.in
│       ├── main.mm                  # Entry point, single-instance flock, NSApplication bootstrap
│       ├── AppDelegate.{hpp,mm}     # NSStatusItem menu bar, hotkey wiring, update lifecycle, notifications
│       ├── GlobalHotkeyMac.{hpp,mm} # Carbon RegisterEventHotKey + macOS key formatting
│       ├── LoginItemMac.{hpp,mm}    # ~/Library/LaunchAgents plist enable/disable
│       ├── ScreenCaptureMac.{hpp,mm}# ScreenCaptureKit multi-display Retina capture & permission check
│       ├── ImageExportMac.{hpp,mm}  # ImageIO EXIF-free PNG/JPG encode, atomic save, NSPasteboard PNG copy
│       ├── OverlayWindowMac.{hpp,mm}# Multi-display borderless overlay, 7 tools, HSV picker, RTL text, resize/reselect
│       ├── SettingsWindowMac.{hpp,mm}# 4-tab Discord-dark Arabic RTL Settings window
│       └── UpdateServiceMac.{hpp,mm}# Isolated NSURLSession HTTPS/443 + CommonCrypto SHA-256 + safe DMG/.app update
├── tests/
│   ├── CoreGeometryAndImagingTests.cpp
│   ├── AnnotationsAndSettingsTests.cpp # Uses portable default hotkey constants
│   ├── UpdateManifestTests.cpp
│   ├── PrivacyAuditTests.cpp        # Extended to cover .m/.mm & macOS NSURLSession isolation
│   └── StressAndHardeningTests.cpp
└── .github/workflows/ci-release.yml # build-test-windows + build-test-macos + unified release
```

### 5.2 Cross-Platform Core Updates (`src/core/`)

Only `src/core/Settings.{hpp,cpp}` requires platform conditionals; the other 5 core files are already 100% portable C++20.

1. **Portable Modifier Bitmask & Platform Default Hotkey Constants (`Settings.hpp`):**
   - Keep the exact 4-bit `hotkeyModifiers` mask on both platforms:
     - `kModAlt = 0x0001u` (Alt on Windows / Option `⌥` on macOS)
     - `kModCtrl = 0x0002u` (Ctrl on Windows / Control `⌃` on macOS)
     - `kModShift = 0x0004u` (Shift on Windows / Shift `⇧` on macOS)
     - `kModSuper = 0x0008u` (Win on Windows / Command `⌘` on macOS)
   - Platform default constants (in `swiftshot::AppSettings`):
     - Windows (`_WIN32`): `kDefaultHotkeyModifiers = 0`, `kDefaultHotkeyVirtualKey = 0x2C` (`VK_SNAPSHOT`), valid range `[1, 0xFE]`.
     - macOS (`__APPLE__`): `kDefaultHotkeyModifiers = kModSuper | kModShift` (`0x000C` = `⌘ + Shift`), `kDefaultHotkeyVirtualKey = 0x07` (`kVK_ANSI_X`), valid range `[0, 0x7F]` (critically allowing `0x00` = `kVK_ANSI_A`!).
2. **UTF-8 ↔ `std::wstring` Conversion (`Settings.cpp`):**
   - Keep `WideCharToMultiByte` / `MultiByteToWideChar` on `_WIN32`.
   - On non-Windows (`sizeof(wchar_t) == 4`, UTF-32): implement pure C++20 UTF-8 ↔ UTF-32 encoder/decoder handling ASCII, 2-byte/3-byte BMP (Arabic), and 4-byte supplementary planes, replacing invalid sequences safely with U+FFFD (zero locale dependency, zero deprecated `<codecvt>`).
3. **Default Directories & Atomic Save (`Settings.cpp`):**
   - On macOS: default save directory is `$HOME/Pictures/SwiftShot` (resolved via `getenv("HOME")` with fallback `getpwuid(getuid())->pw_dir`, then `/tmp/SwiftShot` if both fail).
   - Settings file path on macOS: `~/Library/Application Support/SwiftShot/settings.ini` (same key=value format as Windows so `SettingsStore` stays 100% shared).
   - Atomic `SettingsStore::Save()` on POSIX/macOS: write to `<filePath>.tmp`, `flush()` + `close()`, verify `out.good()`, then `::rename(tmpPath.c_str(), _filePath.c_str()) == 0`; remove `.tmp` on any failure.
   - `startWithWindows` field name is retained in `AppSettings` and persisted key `startWithWindows=1/0` so `SettingsStore` and tests remain identical across platforms (UI displays `"التشغيل تلقائياً مع macOS"` on macOS).

### 5.3 macOS App Lifecycle & Menu Bar (`main.mm`, `AppDelegate.{hpp,mm}`)

- **Single-Instance Guard:** Open & non-blocking `flock(fd, LOCK_EX | LOCK_NB)` on `~/Library/Application Support/SwiftShot/SwiftShot.lock` (keep FD open for process lifetime). If locked, terminate cleanly immediately with exit code `0`.
- **Activation Policy:** `LSUIElement = YES` in `Info.plist` + `[NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory]`. No Dock icon, no app menu bar takeover unless Settings is focused.
- **Menu Bar Item (`NSStatusItem`):**
  - Renders `SwiftShot.png` from bundle Resources sized to `18×18 pt` (`setTemplate:NO` so the signature purple/blurple feather renders faithfully).
  - Dynamic tooltip updated whenever hotkey changes: `"SwiftShot — اضغط \u2066⌘ + Shift + X\u2069 للالتقاط"`.
  - Dark Arabic `NSMenu` (forced `NSAppearanceNameDarkAqua`, `userInterfaceLayoutDirection = NSUserInterfaceLayoutDirectionRightToLeft`):
    1. `التقاط` (Capture)
    2. `التقاط كامل الشاشة` (Full-Screen Capture)
    3. Separator
    4. `الإعدادات` (Settings)
    5. `التحقق من التحديثات` (Check for Updates — shows `تحديث متاح (vX.Y.Z)` if an update was detected)
    6. Separator
    7. `خروج` (Quit)
- **Capture Scheduling:** Just like Windows (`kTimerDeferredCapture`), clicking `التقاط` or `التقاط كامل الشاشة` from the Menu Bar waits `90 ms` (`dispatch_after`) so the menu fades out completely before `ScreenCaptureKit` captures the screens (zero ghost menu in screenshots).
- **Notifications:** Uses `UserNotifications` (`UNUserNotificationCenter`) only when `settings.showNotifications == true`. Never posts a startup toast on boot/launch (matching user preference). Note: gracefully no-ops if running outside a `.app` bundle.

### 5.4 Global Hotkey (`GlobalHotkeyMac.{hpp,mm}`)

- Uses Carbon `RegisterEventHotKey` + `InstallApplicationEventHandler` for `kEventClassKeyboard` / `kEventHotKeyPressed`.
- Zero Accessibility / Input Monitoring permissions required.
- Maps portable `AppSettings::hotkeyModifiers` (`0x01/0x02/0x04/0x08`) to Carbon `optionKey | controlKey | shiftKey | cmdKey`.
- Temporarily unregisters while Settings is actively listening for a new shortcut (`onHotkeyListeningChanged(true)`), and re-registers on cancel or save.
- `FormatHotkeyMac(uint32_t mods, uint32_t keyCode)` formats human-readable shortcuts wrapped in LTR BiDi isolate (`\u2066...\u2069`) with macOS glyphs in standard order: `⌃`, `⌥`, `⇧`, `⌘`, plus key name (`A–Z`, `0–9`, `F1–F12`, `Space`, `Tab`, `Return`, `Delete`, `Escape`, arrows, punctuation).

### 5.5 Launch at Login (`LoginItemMac.{hpp,mm}`)

- Manages `~/Library/LaunchAgents/io.github.2-sa.SwiftShot.plist`:
  - `Label`: `io.github.2-sa.SwiftShot`
  - `ProgramArguments`: `[ <current bundle executable path> ]` (XML-escaped)
  - `RunAtLoad`: `<true/>`
  - `ProcessType`: `Interactive`
- Atomic write via temp file + `rename` when enabled; `unlink` when disabled.
- Synchronized on startup according to `settings.startWithWindows` (enabled by default on first run; preserves user opt-out on upgrades).

### 5.6 Multi-Display Retina Screen Capture (`ScreenCaptureMac.{hpp,mm}`)

- **Permission Check:** Calls `CGPreflightScreenCaptureAccess()`. If denied:
  - Calls `CGRequestScreenCaptureAccess()` on first trigger and shows a clear Arabic alert explaining how to enable Screen Recording in `إعدادات النظام ← الخصوصية والأمان ← تسجيل الشاشة` with a button to open `x-apple.systempreferences:com.apple.preference.security?Privacy_ScreenCapture`.
- **Capture Engine (`ScreenCaptureKit` — macOS 14.0+):**
  - Uses `[SCShareableContent getShareableContentExcludingDesktopWindows:NO onScreenWindowsOnly:YES completionHandler:...]`.
  - For each `SCDisplay`:
    - Builds `SCContentFilter` excluding `NSRunningApplication.currentApplication` (so SwiftShot's own Settings window never obstructs a screenshot).
    - Finds matching `NSScreen` by `CGDirectDisplayID` (`NSScreenNumber`) to obtain exact `backingScaleFactor` (`1.0` or `2.0`).
    - Configures `SCStreamConfiguration` with `width = lround(frame.size.width * scale)`, `height = lround(frame.size.height * scale)`, `showsCursor = NO`, `capturesAudio = NO`, `pixelFormat = kCVPixelFormatType_32BGRA`.
    - Captures via `[SCScreenshotManager captureImageWithFilter:configuration:completionHandler:]` concurrently across all displays (`dispatch_group_t`).
    - Converts each `CGImageRef` into a top-down BGRA32 `swiftshot::PixelBuffer` (using `CGBitmapContextCreate` with `kCGBitmapByteOrder32Little | kCGImageAlphaPremultipliedFirst`, sRGB color space) so `PixelateFilter::ApplyInPlace` and `PixelBuffer::Crop` work identically to Windows!
- **Captured Display Descriptor:**
  ```cpp
  struct CapturedDisplayMac {
      uint32_t displayId = 0;
      IntRect cgBoundsPoints{};   // Top-left origin in logical points (CG coordinates)
      double appKitFrameX = 0;    // Bottom-left origin in logical points (NSWindow coordinates)
      double appKitFrameY = 0;
      double appKitFrameW = 0;
      double appKitFrameH = 0;
      double backingScale = 1.0;  // 1.0 or 2.0 (Retina)
      PixelBuffer pixels;         // BGRA32 at full Retina pixel dimensions
  };
  ```

### 5.7 Capture Overlay & Annotation Engine (`OverlayWindowMac.{hpp,mm}`)

- **Multi-Display Architecture (Separate Spaces Safe):**
  - `OverlaySessionMac` spawns one borderless `NSWindow` (`NSWindowStyleMaskBorderless`, `level = NSScreenSaverWindowLevel`, `collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary | NSWindowCollectionBehaviorStationary`, `opaque = YES`, `hasShadow = NO`) per `CapturedDisplayMac`, matching each `NSScreen.frame`.
  - Clicking/dragging on any display establishes that display as the active selection canvas; the other displays stay dimmed (`rgba(0,0,0,0.48)`) until either the user starts dragging on them (reselecting on that display) or triggers All-Displays full-screen mode.
- **Interaction Parity (matching `v1.1.14` Windows behavior):**
  - **Drag-to-Select:** Dragging on an unselected overlay creates a crisp normalized selection with dashed white/blue border, 8 resize handles, and top-left `W × H` pixel dimension badge (clamped inside screen bounds).
  - **Expanded Resize Grab Zone:** Outward `14pt` on corners and `10pt` on edges (with inward cap so small selections remain draggable to move).
  - **Drag-to-Reselect Outside:** Clicking outside the selection arms `_pendingReselect`; stray clicks (`< 4×4 pt`) do nothing, while dragging starts a fresh selection cleanly (and dismisses open color popover first without drawing underneath).
  - **Full-Screen Button (`⛶`) Cycle:**
    - 1st click: selects full current display.
    - 2nd click (if `displays.size() > 1`): enters All-Displays mode (undims all displays, displays unified bounding dimensions, and composes a stitched multi-display export on Copy/Save). *(Our call: in All-Displays mode, annotations remain scoped to the individual display where the user starts drawing so every overlay window stays self-contained in local display coordinates without cross-window mouse routing or split pixelation complexity.)*
    - 3rd click (or 2nd click on single-display Mac): clears selection back to fresh drag-to-select.
  - **Toolbars:** Uses `swiftshot::ToolbarPositioner::Compute(...)` in top-left logical points (`FlippedView` with `isFlipped == YES` so Y increases downward just like Windows Direct2D!).
    - Vertical tool bar (8 buttons): Pen, Line, Arrow, Rectangle, Highlighter, Text, Pixelate, Color Swatch (`activeColor`).
    - Horizontal action bar (6 buttons): Undo, Redo, Full-Screen (`⛶`), Copy, Save, Cancel (`×`).
    - Discord dark rounded container (`#2B2D31`, border `#1E1F22`, active button `#5865F2`, hover `#383A40`, close danger hover `#DA373C`).
  - **7 Drawing Tools & Rendering (CoreGraphics + CoreText):**
    - Pen & Highlighter: point decimation (`>= 1.5 pt`, cap `8192` points), smooth round caps/joins; Highlighter drawn at `0.38` alpha with wide stroke.
    - Line, Arrow (filled arrowhead geometry), Rectangle (crisp stroke).
    - Pixelate: **lazy `_workingBuffer`** allocated only on first Pixelate annotation (`PixelateFilter::ApplyInPlace` in full Retina pixel coordinates); Undo/Redo stays O(1) zero-copy when no Pixelate item is affected, and rebuilds `_workingBuffer` only when undoing/redoing a Pixelate item.
    - Inline Text: `NSTextField` (borderless, transparent/contrasting subtle backdrop—light tint when ink luminance `< 0.18`, dark tint otherwise), dynamic Arabic RTL detection (`NSWritingDirectionRightToLeft` + `NSTextAlignmentRight` if text contains Arabic codepoints `U+0600–U+06FF`/`U+0750–U+077F`/`U+08A0–U+08FF`/`U+FB50–U+FDFF`/`U+FE70–U+FEFF`), Enter commits, `Shift+Enter` newline, `Esc` cancels, rendered into export via CoreText (`CTFramesetter`) with matching RTL alignment and wrapping.
  - **HSV Color Picker Popover:**
    - Identical Lightshot-style popover anchored next to the vertical toolbar: `SV` gradient square (`140×120 pt`), vertical Hue strip (`18×120 pt`), 8 quick preset swatches, live hex preview. Persists picked color to `settings.defaultColorHex` on save/copy (or immediately via `SettingsStore`).
  - **Keyboard Shortcuts inside Overlay:**
    - `⌘C` Copy, `⌘S` Save, `⌘Z` Undo, `⌘⇧Z` / `⌘Y` Redo, `Esc` Cancel (closes inline text first if editing, else closes color popover if open, else closes overlay).
  - **Memory Cleanup:** Closing overlay immediately calls `PixelBuffer::Clear()` on all display buffers and `_workingBuffer`, drops `CGImageRef` caches, and closes/releases all overlay `NSWindow`s so idle RAM returns to baseline.

### 5.8 EXIF-Free Image Export & Clipboard (`ImageExportMac.{hpp,mm}`)

- **Composition:** Crops the selected region at full Retina pixel resolution from the active display's `PixelBuffer` (or in All-Displays mode, stitches all displays onto a single canvas at `maxScale` across connected displays—preserving Retina sharpness while upscaling 1x displays cleanly; non-rectangular gaps between misaligned displays are transparent `alpha = 0` in PNG and solid black `#000000` in JPG, *(our call)*), replays non-Pixelate annotations via the shared CoreGraphics/CoreText renderer at exact `backingScale` transform, and extracts a clean `CGImageRef`.
- **EXIF-Free Encoding (`ImageIO`):**
  - Encodes via `CGImageDestinationCreateWithData` (`UTTypePNG` or `UTTypeJPEG` with `kCGImageDestinationLossyCompressionQuality = 0.92`, zero EXIF/TIFF/GPS metadata).
- **Clipboard Copy:** Writes PNG bytes to `NSPasteboard.generalPasteboard` (`NSPasteboardTypePNG`). On failure, keeps overlay open and displays an Arabic alert (`تعذّر النسخ إلى الحافظة`).
- **Save Panel:** Opens `NSSavePanel` with modal re-entrancy guard (`_modalDialogOpen` + `std::shared_ptr<bool> alive`), default directory from `settings.saveDirectory`, filename `SwiftShot_YYYYMMDD_HHMMSS.{png|jpg}`. Writes atomically (`.tmp` + `rename`). On failure, keeps overlay open and alerts (`تعذّر حفظ الصورة`).

### 5.9 Settings Window (`SettingsWindowMac.{hpp,mm}`)

- Compact dark Discord-themed Arabic RTL `NSWindow` (`460 × 310 pt`, `NSAppearanceNameDarkAqua`, `NSUserInterfaceLayoutDirectionRightToLeft`, titled `إعدادات SwiftShot`, non-resizable).
- 4 top tabs matching Windows (`عام`, `الاختصارات`, `الصيغة`, `التحديث`):
  1. **عام (General):**
     - Save directory text field (LTR BiDi path display) + `استعراض` (`NSOpenPanel` folder picker with modal guard).
     - Toggle: `التشغيل تلقائياً مع macOS` (`startWithWindows` -> `LoginItemMac`).
     - Toggle: `إظهار الإشعارات` (`showNotifications`).
  2. **الاختصارات (Shortcuts):**
     - Current capture shortcut display (LTR isolated, e.g. `\u2066⌘ + Shift + X\u2069`) + `تغيير الاختصار` button.
     - Listening state captures next `NSEvent` keyDown (requiring at least one modifier OR function key `F1–F12`, rejecting bare `Esc`/`Return`, and canceling listening cleanly on `Esc` or window blur/focus loss).
     - `استعادة الافتراضي` resets to `⌘ + Shift + X`.
  3. **الصيغة (Format):**
     - Segmented/radio choice between `PNG (جودة كاملة بدون فقد)` and `JPG (حجم أصغر)`.
  4. **التحديث (Updates):**
     - Current version label (`الإصدار v1.1.14`).
     - Toggle: `التحقق تلقائياً من التحديثات عند التشغيل` (`autoUpdateOnStartup` — notify-only on macOS ad-hoc builds; never silently replaces `.app` in background).
     - Status line + `التحقق من التحديثات` / `تثبيت التحديث` button with live download percentage.
     - Clear inline note on ad-hoc builds before/after manual install explaining how to re-grant Screen Recording permission (`حذف SwiftShot بـ (-) وإضافته مجدداً في إعدادات الخصوصية`) if macOS invalidates TCC after update.
- Footer buttons: `حفظ` (Blurple `#5865F2`) and `إلغاء` (`#313338`).
- Opening Settings while Settings is already open simply focuses it; capturing while Settings is open works cleanly (Settings is excluded by `SCContentFilter` and hidden/unobstructive).

### 5.10 Isolated Fail-Closed macOS Auto-Updater (`UpdateServiceMac.{hpp,mm}`)

- **Strict Network Isolation:** The ONLY macOS file allowed to reference `NSURLSession` or perform network I/O.
- **API & Redirect Security:**
  - Queries `https://api.github.com/repos/2-sa/SwiftShot/releases/latest` with `User-Agent: SwiftShot/<version> (macOS; arm64)` and `Accept: application/vnd.github+json`.
  - Custom `NSURLSessionTaskDelegate` implements `URLSession:task:willPerformHTTPRedirection:newRequest:completionHandler:` and validates EVERY redirect target URL with `GitHubReleaseParser::IsAllowedGitHubHost(...)` (rejecting non-HTTPS, non-443, userinfo tricks, and non-GitHub hosts).
  - Enforces TLS 1.2+ (`configuration.TLSMinimumSupportedProtocolVersion = tls_protocol_version_TLSv12`) and ephemeral session (`ephemeralSessionConfiguration` — zero disk cache, zero cookies).
  - Caps JSON response at `2 MB`, `SHA256SUMS.txt` at `256 KB`, and `.dmg` download at `100 MB`.
- **Fail-Closed SHA-256 Verification:**
  - Downloads `SHA256SUMS.txt` and `SwiftShot-macOS-arm64.dmg` into a private `mkdtemp` directory under `NSTemporaryDirectory()`.
  - Parses expected SHA-256 via `GitHubReleaseParser::TryFindExpectedSha256(sums, "SwiftShot-macOS-arm64.dmg", expectedHex)`.
  - Streams `.dmg` through `CC_SHA256_Init/Update/Final` and compares constant-time / exact lowercase hex. If missing or mismatched, deletes temp files immediately and fails closed.
- **Safe Atomic `.app` Self-Update (or Manual DMG Fallback):**
  - Verifies whether current executable resides inside `<parent>/SwiftShot.app/Contents/MacOS/SwiftShot` and `access(<parent>, W_OK) == 0` (standard `/Applications/SwiftShot.app` install).
  - **Atomic self-update path:**
    1. Re-verifies SHA-256 of the downloaded `.dmg` right before applying (eliminating deferred TOCTOU window, exact parity with Windows).
    2. Runs `/usr/bin/hdiutil attach -nobrowse -readonly -noautoopen -mountpoint <mountDir> <dmgPath>` via `posix_spawn` (no shell!).
    3. Validates `<mountDir>/SwiftShot.app/Contents/MacOS/SwiftShot` exists and is a regular file (not symlink).
    4. Copies via `/usr/bin/ditto <mountDir>/SwiftShot.app <parent>/.SwiftShot.app.new.<pid>` via `posix_spawn`, then detaches `<mountDir>` via `/usr/bin/hdiutil detach -force <mountDir>`.
    5. Spawns detached `/bin/sh -c '<static script using "$1" "$2" "$3" "$4">' -- <pid> <targetApp> <stagedApp> <tempDir>` via `posix_spawn` (zero string interpolation into shell code!). The static script waits for `<pid>` to exit (up to 15s), atomically moves `<targetApp>` → `<targetApp>.old`, `<stagedApp>` → `<targetApp>`, cleans `<targetApp>.old` and `<tempDir>`, and runs `/usr/bin/open -a "$targetApp"`.
    6. Calls `[NSApp terminate:nil]`.
  - **Fallback path (non-writable location, e.g., running directly out of a read-only DMG):** Opens the verified `.dmg` via `NSWorkspace` and alerts the user to drag `SwiftShot` to `Applications`.
- **Startup Update Check (Notify-Only on Ad-Hoc Builds — Decided by User):**
  - Strictly gated on `settings.autoUpdateOnStartup == true`.
  - Triggered 3 seconds after launch on a background queue; queries GitHub Releases API only (no automatic DMG download or silent background replacement on ad-hoc builds, preventing surprise TCC `kTCCServiceScreenCapture` permission breakage).
  - If a newer version is found, updates the Menu Bar item to `تحديث متاح (vX.Y.Z)` and updates the Settings Update tab (plus optional notification if `showNotifications == true`).
  - When the user clicks **تثبيت التحديث** (from Settings or the Menu Bar update item): downloads & verifies SHA-256 of `SwiftShot-macOS-arm64.dmg`, shows an informational reminder that macOS may ask to re-enable Screen Recording (`حذف التطبيق بـ (-) وإضافته مجدداً في الخصوصية والأمان ← تسجيل الشاشة`), then performs the atomic `.app` swap & relaunch (or opens the verified `.dmg` if running from a non-writable directory).
- **Post-Update Screen Recording Recovery UX (`ScreenCaptureMac`):**
  - If `CGPreflightScreenCaptureAccess()` returns `false` OR `SCShareableContent` fails with a permission/authorization error, displays a clear Arabic alert with both first-time grant steps AND post-update recovery steps (removing stale `SwiftShot` entry with `-` and re-adding it) plus a 1-click button to open `x-apple.systempreferences:com.apple.preference.security?Privacy_ScreenCapture`.

### 5.11 CMake Build, Icon Generation & GitHub Actions CI

1. **`CMakeLists.txt`:**
   - Enable `OBJCXX` language conditionally `if(APPLE)`.
   - Keep `swiftshot_core` and `swiftshot_tests` shared across Windows and macOS (linking `shell32 ole32` only `if(WIN32)`).
   - Under `if(WIN32)`: keep existing `SwiftShot`, `PackPayload`, `SwiftShotPayload`, `SwiftShot-Setup` targets 100% untouched.
   - Under `elseif(APPLE)`:
     - Generate `SwiftShot.icns` in `${CMAKE_BINARY_DIR}/generated/SwiftShot.icns` from `assets/SwiftShot.png` using macOS `sips` + `iconutil -c icns` via `add_custom_command`.
     - Build `add_executable(SwiftShot MACOSX_BUNDLE ...)` with `-fobjc-arc`, `-Wall -Wextra`, `MACOSX_BUNDLE_INFO_PLIST` pointing to configured `src/macos/Info.plist.in`, bundling `SwiftShot.icns` and `assets/SwiftShot.png` into `Contents/Resources/`.
     - Link Apple system frameworks: `AppKit`, `Foundation`, `CoreGraphics`, `CoreText`, `ScreenCaptureKit`, `Carbon`, `ImageIO`, `UniformTypeIdentifiers`, `UserNotifications`, `Security`.
2. **`tests/PrivacyAuditTests.cpp`:**
   - Extend scanned extensions to include `.m` and `.mm`.
   - Keep `winhttp` restricted strictly to `src/app/UpdateService.cpp`.
   - Restrict `nsurlsession`, `cfnetwork`, `curl` strictly to `src/macos/UpdateServiceMac.mm` (and forbid `curl`/`libcurl` everywhere!).
   - Verify `src/macos/UpdateServiceMac.mm` references `api.github.com`, `/repos/2-sa/SwiftShot/releases/latest`, `IsAllowedGitHubHost`, and `willPerformHTTPRedirection`.
   - Also check `CMakeLists.txt` for `"snapzero"` (fixing the minor deferred audit note).
3. **`.github/workflows/ci-release.yml`:**
   - `build-test-windows` (`windows-latest`): unchanged build/test/staging, writes `publish/SHA256SUMS.win.txt` and uploads `swiftshot-win-x64`.
   - `build-test-macos` (`macos-latest`, `arm64`):
     - Configures CMake with `-DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0`.
     - Builds `SwiftShot` + `swiftshot_tests`, runs `ctest --test-dir build --output-on-failure`.
     - Ad-hoc signs `build/SwiftShot.app` (`codesign --force --deep --sign - build/SwiftShot.app`).
     - Stages `SwiftShot.app` + `/Applications` symlink into a clean folder and creates compressed `publish/SwiftShot-macOS-arm64.dmg` via `hdiutil create -volname "SwiftShot" -srcfolder dmg_stage -ov -format UDZO`.
     - Computes `shasum -a 256` -> `publish/SHA256SUMS.macos.txt`.
     - Uploads `swiftshot-macos-arm64` artifact.
   - `release` (`ubuntu-latest`, `needs: [build-test-windows, build-test-macos]`, `if: startsWith(github.ref, 'refs/tags/v')`, `permissions: contents: write`):
     - Downloads both artifacts, concatenates `SHA256SUMS.win.txt` + `SHA256SUMS.macos.txt` into `publish/SHA256SUMS.txt`.
     - Publishes `SwiftShot-Setup.exe`, `SwiftShot-macOS-arm64.dmg`, and `SHA256SUMS.txt`.

---

## 6. Decisions Left to the Builder

- Exact AppKit custom-view drawing details for the 8 tool glyphs and 6 action glyphs (must visually match the Windows Direct2D crisp vector icons).
- Exact internal helper decomposition within `OverlayWindowMac.mm` and `SettingsWindowMac.mm` (e.g., Objective-C++ view subclasses vs C++ state structs).
- Exact `README.md` macOS installation note wording (documenting one-time Screen Recording permission and unsigned first-launch "Open Anyway" step on Apple Silicon).
