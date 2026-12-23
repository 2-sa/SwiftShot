# SnapZero Design Spec (Native C++20)

**Date:** 2026-12-23  
**Status:** Approved  
**Project Directory:** `C:\Users\PC\.gemini\antigravity\scratch\SnapZero`  
**Repository:** `https://github.com/2-sa/SnapZero` (public)

## Intent & Why

Build **SnapZero**, a native C++20 Windows 10/11 screenshot and quick-annotation utility matching Lightshot's speed and workflow with:
- **Zero `.NET` dependency** (runs directly on any Windows 10/11 machine).
- **Tiny single-file footprint** (~1–2 MB EXE and installer).
- **Minimal idle RAM** (~3–6 MB in the system tray).
- **Strict privacy** (100% offline capture, annotation, and metadata-free export; zero telemetry).
- **One-click GitHub Releases updater** with silent startup check and fail-closed SHA-256 verification.

## Goals

- **Zero Third-Party Dependencies:** C++20 + CMake + MSVC with static CRT (`/MT`), linking only Windows SDK libraries (`user32`, `gdi32`, `shell32`, `ole32`, `comdlg32`, `shlwapi`, `d2d1`, `dwrite`, `windowscodecs`, `winhttp`, `bcrypt`, `advapi32`, `dwmapi`, `cabinet`).
- **Single Version Source:** `project(SnapZero VERSION 1.0.0)` in `CMakeLists.txt`, propagated to `SnapZero.exe`, `SnapZero-Setup.exe`, and Windows uninstall registry entries.
- **Frozen Multi-Monitor `PerMonitorV2` Overlay:** Instant virtual screen capture (`BitBlt` + `GetDIBits` with `BI_RGB` alpha normalization to `0xFF`), 7 annotation tools (Pen, Line, Arrow, Rectangle, Highlighter, Text with RTL/LTR Arabic support via DirectWrite, Pixelate), custom tool cursors (Pen/IBeam/Arrow), color picker, and floating toolbars with **Undo (`↩`) below Color** on the right vertical bar and Copy/Save/Close on the bottom horizontal bar.
- **Metadata-Free Export:** PNG and JPG exports via WIC (zero EXIF/metadata), defaulting to `Pictures\SnapZero` and always respecting the user's saved `SaveDirectory` via `IFileSaveDialog`.
- **Flat Dark Arabic UI (`arabic-ui` compliant):** Restrained Discord-inspired flat dark palette (`#1E1F22`, `#2B2D31`, `#313338`, `#5865F2` accent) for both:
  - Compact `420×350` RTL `SettingsWindow` (`عام`, `الاختصارات`, `الصيغة` + update card).
  - Compact `320×320` zero-click `SnapZero-Setup.exe` splash installer (and `320×200` `--uninstall` card).
- **One-Click GitHub Updater (Isolated):**
  - Silent background check 3 seconds after startup (fails silently if offline).
  - Triggers from Tray menu (`التحقق من التحديثات` -> bold `تحديث إلى vX.Y.Z`), tray notification click, and Settings update card.
  - Networking (`winhttp` / `WinHttp`) strictly isolated to `src/app/UpdateService.cpp`, allowing only HTTPS GitHub hosts (`api.github.com`, `github.com`, `objects.githubusercontent.com`, `release-assets.githubusercontent.com`).
  - Fail-closed SHA-256 verification via Windows CNG (`bcrypt.lib`) against the release's `SHA256SUMS.txt` before launching the downloaded installer.
- **Automated CI/CD & Tests:** CTest unit tests and privacy audit executed on GitHub Actions (`windows-latest`), producing `SnapZero-Setup.exe`, `SnapZero.exe`, and LF-terminated `SHA256SUMS.txt`.

## Non-Goals / Anti-Goals

- No `.NET`, Electron, WebView2, or third-party GUI/updater frameworks.
- No cloud upload, link sharing, accounts, telemetry, or non-GitHub hosts.
- No silent forced restarts or auto-installing without an explicit user click.
- No neon gradients, multi-step installer wizards, or bloated options dialogs.

## Approaches Considered

1. **Native C++20 (Win32 + Direct2D + DirectWrite + WIC + WinHTTP + Cabinet) (Selected):** Fastest native Windows path, zero external dependencies, ~1–2 MB single-file EXE, ~4 MB idle RAM, first-class RTL/Arabic DirectWrite support, and MSVC comes pre-installed on GitHub Actions `windows-latest`.
2. **Rust (`windows-rs`):** Strong memory safety and small size, but slower iteration and heavier boilerplate for COM/Direct2D/Win32 UI.
3. **Stay on C# / .NET 8 WPF:** Either requires `.NET Desktop Runtime` on target PCs (Lite build) or ships a ~218 MB self-contained bundle.

## What Is Left to the Builder

- Exact Direct2D geometry/padding constants within the `420×350` Settings window and `320×320` Installer card using the `#1E1F22` / `#2B2D31` / `#313338` / `#5865F2` palette.
- WinHTTP timeouts (defaults: 15s for metadata/checksums, 120s for installer download).
- Reuse/adaptation of the `#5865F2` viewfinder icon design into `assets/SnapZero.ico`.
