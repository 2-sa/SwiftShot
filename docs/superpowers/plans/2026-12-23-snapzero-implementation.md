# SnapZero (Native C++20) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Build **SnapZero**, a lightweight, zero-`.NET`, native C++20 Windows 10/11 screenshot and quick-annotation utility with a custom zero-click installer, offline-first privacy, and a one-click GitHub Releases updater.

**Architecture:** Clean modular CMake layout with a pure standard C++20 static library (`snapzero_core`) covering geometry, imaging, annotations, toolbar layout, settings, and GitHub release parsing; a thin Win32/Direct2D/DirectWrite/WIC GUI executable (`SnapZero.exe`) with networking strictly isolated to `src/app/UpdateService.cpp`; a tiny payload packer (`tools/PackPayload.cpp` using Windows Compression API `MSZIP`); a zero-click `SnapZero-Setup.exe` installer using native `IShellLinkW`; and a CTest suite (`snapzero_tests`) run on GitHub Actions (`windows-latest`).

**Tech Stack:** C++20, CMake 3.20+, MSVC static CRT (`/MT`), Win32 API, GDI (`BitBlt`/`GetDIBits`), Direct2D, DirectWrite, WIC, WinHTTP (isolated), CNG (`bcrypt.lib`), Windows Compression API (`cabinet.lib`), GitHub Actions (`windows-latest`).

**Spec:** `docs/superpowers/specs/2026-12-23-snapzero-design.md`

## Global Constraints

- Compiler flags: `/std:c++20 /W4 /utf-8 /permissive-`, static CRT (`/MT`), zero third-party packages.
- Windows SDK libraries only: `user32`, `gdi32`, `shell32`, `ole32`, `comdlg32`, `shlwapi`, `d2d1`, `dwrite`, `windowscodecs`, `winhttp`, `bcrypt`, `advapi32`, `dwmapi`, `cabinet`.
- Single version source: `project(SnapZero VERSION 1.0.0)` in `CMakeLists.txt`.
- Public repo `2-sa/SnapZero`; HTTPS GitHub hosts only (`api.github.com`, `github.com`, `objects.githubusercontent.com`, `release-assets.githubusercontent.com`).
- Privacy audit: `wininet`, `winsock`, `ws2_32`, `URLDownloadToFile`, `Telemetry` forbidden everywhere in `src/`; `winhttp` / `WinHttp` allowed ONLY in `src/app/UpdateService.cpp`.
- Flat dark palette `#1E1F22` / `#2B2D31` / `#313338` / `#5865F2`, RTL Arabic microcopy following `arabic-ui`.
- Local build tools are not assumed; all build, CTest, and release verification runs on GitHub Actions (`windows-latest`).

## Review Focus

1. Negative multi-monitor virtual screen coordinates (`x < 0` or `y < 0`) and inverted drag rectangles must not break cropping, coordinate mapping, or pixelation bounds.
2. 4-part or `v`-prefixed version comparison must not cause false-positive self-update loops, and `draft`/`prerelease` releases must be ignored.
3. Non-GitHub or plain `http://` download/redirect URLs in release payloads must be rejected.
4. Corrupted, CRLF-terminated, uppercase, or missing-asset `SHA256SUMS.txt` entries must fail closed.
5. Network or telemetry APIs must never leak outside `src/app/UpdateService.cpp`.

---

### Task 1: Project Scaffold, Core Geometry & Imaging (`snapzero_core`)

**Files:**
- Create: `CMakeLists.txt`
- Create: `assets/app.manifest`
- Create: `assets/SnapZero.ico`
- Create: `src/core/Geometry.hpp`
- Create: `src/core/Geometry.cpp`
- Create: `src/core/Imaging.hpp`
- Create: `src/core/Imaging.cpp`
- Create: `tests/TestRunner.hpp`
- Create: `tests/CoreGeometryAndImagingTests.cpp`

**Interfaces:**
- Produces:
  - `struct IntRect { int x; int y; int width; int height; int right() const; int bottom() const; bool empty() const; static IntRect FromPoints(int x1, int y1, int x2, int y2); IntRect Intersect(const IntRect& other) const; };`
  - `class ScreenCoordinateMapper` with `static IntRect SelectionToBufferRect(const IntRect& selection, const IntRect& virtualBounds);`
  - `struct PixelBuffer { int width; int height; int stride; std::vector<uint8_t> pixels; PixelBuffer Crop(const IntRect& rect) const; PixelBuffer DeepCopy() const; };`
  - `class PixelateFilter` with `static void ApplyInPlace(PixelBuffer& buffer, const IntRect& region, int blockSize = 10);`

- [ ] **Step 1: Create `CMakeLists.txt`, `assets/app.manifest`, and `assets/SnapZero.ico`**

- Configure `project(SnapZero VERSION 1.0.0 LANGUAGES CXX)`, C++20, static CRT (`CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"`), `/W4 /utf-8 /permissive-`.
- Expose `SNAPZERO_VERSION_STR`, `SNAPZERO_VERSION_MAJOR`, `SNAPZERO_VERSION_MINOR`, `SNAPZERO_VERSION_PATCH` via compile definitions.
- Enable `CTest` and define `snapzero_core` static library and `snapzero_tests` executable (initially compiling `CoreGeometryAndImagingTests.cpp`).
- `assets/app.manifest` enables `PerMonitorV2` DPI awareness and Common Controls v6.
- Copy or generate multi-resolution `#5865F2` viewfinder icon at `assets/SnapZero.ico`.

- [ ] **Step 2: Write `tests/TestRunner.hpp` and `tests/CoreGeometryAndImagingTests.cpp`**

Minimal zero-dependency header-only test runner (`SNAPZERO_TEST`, `ASSERT_TRUE`, `ASSERT_EQ`, summary output, non-zero exit code on failure). Test:
- `FromPoints` with inverted coordinates (`(200, 150)` to `(10, 20)`).
- `SelectionToBufferRect` with negative multi-monitor `virtualBounds` (`x = -1920, y = -100`) and clipping beyond bounds.
- `PixelBuffer::Crop` and `DeepCopy` independence.
- `PixelateFilter::ApplyInPlace` averages blocks inside region and leaves pixels outside untouched; handles negative/out-of-bounds clamped region safely.

- [ ] **Step 3: Implement `src/core/Geometry.{hpp,cpp}` and `src/core/Imaging.{hpp,cpp}`**

- BGRA32 layout (`4` bytes per pixel, `stride = width * 4`).
- Clamp regions before looping; average RGB channels per block and preserve alpha `0xFF`.

- [ ] **Step 4: Commit Task 1**

```bash
git add CMakeLists.txt assets/ src/core/Geometry.hpp src/core/Geometry.cpp src/core/Imaging.hpp src/core/Imaging.cpp tests/TestRunner.hpp tests/CoreGeometryAndImagingTests.cpp
git commit -m "feat: scaffold SnapZero CMake project with core geometry and imaging"
```

---

### Task 2: Annotations, Undo/Redo, Toolbar Layout & Settings Store

**Files:**
- Create: `src/core/Annotations.hpp`
- Create: `src/core/Annotations.cpp`
- Create: `src/core/ToolbarPositioner.hpp`
- Create: `src/core/ToolbarPositioner.cpp`
- Create: `src/core/Settings.hpp`
- Create: `src/core/Settings.cpp`
- Create: `tests/AnnotationsAndSettingsTests.cpp`
- Modify: `CMakeLists.txt`

**Interfaces:**
- Produces:
  - `enum class ToolKind { Pen, Line, Arrow, Rectangle, Highlighter, Text, Pixelate };`
  - `struct ColorRgba { uint8_t r, g, b, a; };`
  - `struct PointF { float x, y; };`
  - `struct AnnotationItem` (tool, color, strokeWidth, points, start, end, `std::wstring text`, fontSize, pixelBlockSize).
  - `class UndoRedoStack` (`Push`, `Undo`, `Redo`, `Clear`, `CanUndo`, `CanRedo`, `Items`).
  - `struct ToolbarLayout { IntRect horizontalRect; IntRect verticalRect; };`
  - `class ToolbarPositioner` (`Compute(const IntRect& selection, const IntRect& monitorBounds, int hW, int hH, int vW, int vH)`).
  - `enum class ImageFormat { Png, Jpg };`
  - `struct AppSettings` (`hotkeyModifiers`, `hotkeyVirtualKey`, `saveDirectory`, `defaultFormat`, `startWithWindows`, `defaultColorHex`, `static CreateDefault()`).
  - `class SettingsStore` (`Load()`, `Save(const AppSettings&)` using simple UTF-8 key=value or minimal JSON with safe defaults on missing/corrupt file).

- [ ] **Step 1: Write `tests/AnnotationsAndSettingsTests.cpp`**

Test:
- `UndoRedoStack` push/undo/redo/branch-clears-redo/empty safety.
- `ToolbarPositioner::Compute` places horizontal bar below-right and vertical bar right-of-selection, and flips inside selection/monitor when near edges.
- `SettingsStore` round-trip (including Arabic paths in `saveDirectory`), missing file returns defaults, corrupt file returns defaults without throwing.

- [ ] **Step 2: Implement `Annotations`, `ToolbarPositioner`, and `Settings`**

- Add new `.cpp` files to `snapzero_core` and `AnnotationsAndSettingsTests.cpp` to `snapzero_tests` in `CMakeLists.txt`.

- [ ] **Step 3: Commit Task 2**

```bash
git add CMakeLists.txt src/core/Annotations.* src/core/ToolbarPositioner.* src/core/Settings.* tests/AnnotationsAndSettingsTests.cpp
git commit -m "feat: add annotations, undo stack, toolbar positioner, and settings store"
```

---

### Task 3: GitHub Update Manifest Parser & Privacy Audit Tests

**Files:**
- Create: `src/core/UpdateManifest.hpp`
- Create: `src/core/UpdateManifest.cpp`
- Create: `tests/UpdateManifestTests.cpp`
- Create: `tests/PrivacyAuditTests.cpp`
- Modify: `CMakeLists.txt`

**Interfaces:**
- Produces:
  - `struct SemVer { int major = 0; int minor = 0; int patch = 0; static bool TryParse(std::string_view text, SemVer& out); int Compare(const SemVer& other) const; std::string ToTagString() const; };`
  - `struct ReleaseAssetInfo { std::string name; std::string downloadUrl; uint64_t sizeBytes = 0; };`
  - `struct UpdateReleaseInfo { std::string tagName; SemVer version; std::string htmlUrl; std::vector<ReleaseAssetInfo> assets; };`
  - `class GitHubReleaseParser` (`IsUpdateAvailable(const SemVer& current, const SemVer& candidate)`, `IsAllowedGitHubHost(std::string_view url)`, `TryParseLatestRelease(std::string_view json, UpdateReleaseInfo& out)`, `TryFindExpectedSha256(std::string_view checksums, std::string_view assetName, std::string& outHexLower)`).

- [ ] **Step 1: Write `tests/UpdateManifestTests.cpp` and `tests/PrivacyAuditTests.cpp`**

- `UpdateManifestTests`:
  - `0.5.0.0` vs `v0.5.0` -> no update; `0.5.0.0` vs `v0.5.1` -> update available.
  - Ignores `"draft": true` and `"prerelease": true`.
  - Rejects `http://github.com/...` and `https://evil.example/...`; accepts all 4 allowed HTTPS GitHub hosts.
  - Parses CRLF-terminated and uppercase `SHA256SUMS.txt` entries; rejects missing asset or invalid hex length.
- `PrivacyAuditTests`:
  - Scans all `.h`, `.hpp`, `.cpp`, `.rc`, and `CMakeLists.txt` under `src/` (injected source root macro `SNAPZERO_SOURCE_DIR`).
  - Forbids `wininet`, `winsock`, `ws2_32`, `URLDownloadToFile`, `Telemetry` globally.
  - Allows `winhttp` / `WinHttp` ONLY in `src/app/UpdateService.cpp`.
  - Verifies `src/app/UpdateService.cpp` references `api.github.com/repos/2-sa/SnapZero/releases/latest` and `IsAllowedGitHubHost` (once created in Task 6, or guarded until Task 6 adds it — keep assertion active cleanly by checking in Task 6 or wiring both).

- [ ] **Step 2: Implement `src/core/UpdateManifest.{hpp,cpp}`**

- Self-contained minimal JSON parser helper (no third-party JSON library needed; handles strings with escapes, booleans, numbers, arrays, nested objects cleanly).
- Exact case-insensitive host matching against `api.github.com`, `github.com`, `objects.githubusercontent.com`, `release-assets.githubusercontent.com`.

- [ ] **Step 3: Commit Task 3**

```bash
git add CMakeLists.txt src/core/UpdateManifest.* tests/UpdateManifestTests.cpp tests/PrivacyAuditTests.cpp
git commit -m "feat: add GitHub release manifest parser and privacy audit tests"
```

---

### Task 4: Win32 Services (Capture, WIC Export, Hotkey, Startup, Tray)

**Files:**
- Create: `src/app/ScreenCaptureService.hpp`
- Create: `src/app/ScreenCaptureService.cpp`
- Create: `src/app/ImageExportService.hpp`
- Create: `src/app/ImageExportService.cpp`
- Create: `src/app/GlobalHotkeyService.hpp`
- Create: `src/app/GlobalHotkeyService.cpp`
- Create: `src/app/StartupRegistryService.hpp`
- Create: `src/app/StartupRegistryService.cpp`
- Create: `src/app/TrayIconService.hpp`
- Create: `src/app/TrayIconService.cpp`
- Modify: `CMakeLists.txt`

**Interfaces:**
- Produces:
  - `ScreenCaptureService::CaptureVirtualScreen(IntRect& outBounds, PixelBuffer& outBuffer)` (`BitBlt` + `GetDIBits`, sets alpha byte `+3` to `0xFF`).
  - `ImageExportService::CopyToClipboard(HWND owner, const PixelBuffer& image)` and `SaveCleanImage(const PixelBuffer& image, const std::wstring& path, ImageFormat format)` (WIC PNG/JPG, zero metadata/EXIF).
  - `GlobalHotkeyService` (`Register(HWND, UINT mods, UINT vk)`, `Unregister()`).
  - `StartupRegistryService::SetEnabled(bool enabled, const std::wstring& exePath)`.
  - `TrayIconService` (Arabic menu: `التقاط`, `الإعدادات`, `التحقق من التحديثات` -> bold `تحديث إلى vX.Y.Z`, `خروج`; `ShowNotification`, `ShowUpdateNotification`, `SetAvailableUpdate`, `SetUpdateBusy`, custom message IDs for capture/settings/update/balloon-click/exit).

- [ ] **Step 1: Implement all 5 Win32 services**

- Ensure `TrayIconService` loads `SnapZero.ico` from module resource (`LoadIconW`) with clean cleanup on destruction.
- Ensure `ImageExportService` creates parent directories if needed and uses WIC cleanly with ComPtr (`Microsoft::WRL::ComPtr`).

- [ ] **Step 2: Register `SnapZero` GUI target in `CMakeLists.txt` (temporary stub `WinMain` added in Task 6, or keep compiling as static object/lib until Task 6)**

- [ ] **Step 3: Commit Task 4**

```bash
git add CMakeLists.txt src/app/ScreenCaptureService.* src/app/ImageExportService.* src/app/GlobalHotkeyService.* src/app/StartupRegistryService.* src/app/TrayIconService.*
git commit -m "feat: add Win32 capture, WIC export, hotkey, startup, and Arabic tray services"
```

---

### Task 5: Direct2D / DirectWrite Frozen `OverlayWindow`

**Files:**
- Create: `src/app/OverlayWindow.hpp`
- Create: `src/app/OverlayWindow.cpp`
- Modify: `CMakeLists.txt`

**Interfaces:**
- Produces:
  - `class OverlayWindow` taking `IntRect virtualBounds`, `PixelBuffer buffer`, `const AppSettings& settings`, `std::function<void()> onClosed`.
  - Public `bool Show();` and `void CloseSafely();`.

- [ ] **Step 1: Implement `OverlayWindow` with Direct2D + DirectWrite**

- Topmost borderless window covering the exact physical `virtualBounds` (handles `WM_DPICHANGED`).
- Renders frozen screenshot bitmap, dark scrim outside selection, crisp dashed selection border with 8 resize handles, and dimension badge.
- 7 annotation tools: Pen, Line, Arrow, Rectangle, Highlighter (translucent), Text (inline edit box with DirectWrite RTL/LTR Arabic support), and Pixelate (real-time preview + applied on mouse up).
- Custom cursors: Pen/draw cursor for drawing tools, `IDC_IBEAM` for Text, `IDC_ARROW` over toolbars and neutral areas.
- Floating toolbars matching flat dark `#1E1F22` / `#2B2D31` / `#313338` / `#5865F2`:
  - Right vertical bar: 7 tools + Color swatch + **Undo (`↩`) below Color**.
  - Bottom horizontal bar: Copy, Save (`IFileSaveDialog` honoring `SaveDirectory` via `SetDefaultFolder`/`SetFolder`), Close (`Esc`).
- Keyboard shortcuts: `Esc` cancels, `Ctrl+Z` undoes, `Ctrl+C` copies, `Ctrl+S` saves.
- Composes final bitmap (frozen crop + annotations) via Direct2D offscreen WIC render target for Copy/Save.
- Releases Direct2D resources and pixel buffer cleanly on `WM_NCDESTROY`.

- [ ] **Step 2: Commit Task 5**

```bash
git add CMakeLists.txt src/app/OverlayWindow.hpp src/app/OverlayWindow.cpp
git commit -m "feat: implement Direct2D/DirectWrite multi-monitor OverlayWindow and toolbars"
```

---

### Task 6: Isolated WinHTTP `UpdateService`, Compact Dark RTL `SettingsWindow` & `Main.cpp`

**Files:**
- Create: `src/app/UpdateService.hpp`
- Create: `src/app/UpdateService.cpp`
- Create: `src/app/SettingsWindow.hpp`
- Create: `src/app/SettingsWindow.cpp`
- Create: `src/app/SnapZero.rc`
- Create: `src/app/Main.cpp`
- Modify: `CMakeLists.txt`

**Interfaces:**
- Produces:
  - `enum class UpdateCheckStatus { UpToDate, UpdateAvailable, Error };`
  - `struct UpdateCheckResult { UpdateCheckStatus status; std::optional<UpdateReleaseInfo> release; std::wstring errorMessage; };`
  - `class UpdateService` (`CurrentVersion()`, `CurrentVersionLabel()`, `CheckForUpdate()`, `DownloadAndVerifyInstaller(const UpdateReleaseInfo&, std::function<void(int)> progress, std::wstring& outPath, std::wstring& outError)`, `LaunchInstaller(const std::wstring& path)`).
  - `class SettingsWindow` (flat dark `420×350` RTL window rendered with Direct2D/DirectWrite + native edit controls styled dark, 3 tabs: `عام`, `الاختصارات`, `الصيغة` + update card).

- [ ] **Step 1: Implement `src/app/UpdateService.{hpp,cpp}`**

- **Only** file in `src/` referencing `winhttp.h` / `WinHttp*`.
- Queries `https://api.github.com/repos/2-sa/SnapZero/releases/latest` with `User-Agent: SnapZero/<ver>`.
- Checks redirect/final URL host via `GitHubReleaseParser::IsAllowedGitHubHost`.
- Fetches `SHA256SUMS.txt`, streams `SnapZero-Setup.exe` to `%TEMP%\SnapZeroUpdates\`, computes SHA-256 via `bcrypt.lib` (`BCryptOpenAlgorithmProvider`/`BCryptHash`), fails closed and deletes temp file on mismatch.
- Launches verified installer via `ShellExecuteW`.

- [ ] **Step 2: Implement `SettingsWindow`, `SnapZero.rc`, and `Main.cpp`**

- `SettingsWindow`: compact `420×350` flat dark `#1E1F22` RTL window with `عام` (SaveDirectory + Browse + StartWithWindows + Update card), `الاختصارات` (hotkey capture + reset to PrintScreen), `الصيغة` (PNG / JPG cards + EXIF-free hint), footer `إلغاء` / `حفظ`.
- `SnapZero.rc`: embeds `assets/SnapZero.ico`, `assets/app.manifest`, and `VERSIONINFO`.
- `Main.cpp`:
  - Single-instance mutex (`Local\SnapZero_SingleInstance_Mutex`).
  - Loads settings from `%APPDATA%\SnapZero\settings.json`.
  - Creates hidden message window for hotkey/tray/update callbacks.
  - Starts a 3-second delayed background thread for silent update check (posts result message back to main thread).
  - Wires one-click update from Tray menu, balloon click, and Settings card; calls `PostQuitMessage(0)` after launching verified installer.
  - Calls `SetProcessWorkingSetSize(GetCurrentProcess(), SIZE_T(-1), SIZE_T(-1))` after overlay/settings close and after update checks to keep idle RAM ~3–6 MB.

- [ ] **Step 3: Commit Task 6**

```bash
git add CMakeLists.txt src/app/UpdateService.* src/app/SettingsWindow.* src/app/SnapZero.rc src/app/Main.cpp
git commit -m "feat: add isolated WinHTTP UpdateService, dark RTL SettingsWindow, and app entrypoint"
```

---

### Task 7: Payload Packer, Zero-Click `SnapZero-Setup.exe`, GitHub Actions CI & `v1.0.0` Release

**Files:**
- Create: `tools/PackPayload.cpp`
- Create: `src/installer/InstallEngine.hpp`
- Create: `src/installer/InstallEngine.cpp`
- Create: `src/installer/InstallerMain.cpp`
- Create: `src/installer/Installer.rc`
- Create: `.github/workflows/ci-release.yml`
- Modify: `CMakeLists.txt`

**Interfaces:**
- Produces:
  - `PackPayload.exe <input.exe> <output.bin>` using Windows Compression API (`cabinet.lib`, `COMPRESS_ALGORITHM_MSZIP`).
  - `InstallEngine` (`Install`, `Uninstall`, native `IShellLinkW`/`IPersistFile`, `RetryIo`, uninstall registry key using `SNAPZERO_VERSION_STR`, `--uninstall` support).
  - `SnapZero-Setup.exe`: compact `320×320` flat dark `#1E1F22` zero-click Direct2D splash installer (and `320×200` uninstall card).

- [ ] **Step 1: Implement `tools/PackPayload.cpp` and `src/installer/*`**

- `InstallEngine` decompresses embedded `RCDATA` payload (`SNAPZERO_PAYLOAD`), writes atomically with `RetryIo`, stops any running `SnapZero.exe`, creates Start Menu shortcut (best-effort native `IShellLinkW`), registers `HKCU\...\Uninstall\SnapZero`, and launches `SnapZero.exe` automatically.
- `InstallerMain.cpp` renders the `#1E1F22` card with `#5865F2` viewfinder badge, Arabic status text, thin progress bar, and step-labeled error display if anything fails.

- [ ] **Step 2: Create `.github/workflows/ci-release.yml`**

- Trigger on push to `main`, tags `v*`, pull requests, and `workflow_dispatch`.
- Run on `windows-latest`:
  1. `cmake -B build -A x64`
  2. `cmake --build build --config Release`
  3. `ctest --test-dir build -C Release --output-on-failure`
  4. Generate LF-terminated `SHA256SUMS.txt` for `SnapZero-Setup.exe` and `SnapZero.exe`.
  5. Upload artifacts and, on `v*` tags, publish GitHub Release with `softprops/action-gh-release@v2`.

- [ ] **Step 3: Create public GitHub repo `2-sa/SnapZero`, push `main`, verify CI green, and tag `v1.0.0`**

```bash
gh repo create 2-sa/SnapZero --public --source=. --remote=origin --push
```
Wait for `CI & Release` run to pass (all CTest unit tests + PrivacyAuditTests green), then:
```bash
git tag v1.0.0
git push origin v1.0.0
```
Verify release assets (`SnapZero-Setup.exe`, `SnapZero.exe`, `SHA256SUMS.txt`) and report actual binary sizes.
