# SwiftShot Full-Audit Remediation Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Resolve all 4 Critical, 12 Important, and actionable Minor security, lifetime, High-DPI, RTL, performance, and test-coverage findings from the full-codebase audit of SwiftShot.

**Architecture:** Fix each subsystem in clean, self-contained layers — starting from pure `swiftshot_core` parsers/settings/imaging (unit-tested in CTest), then the standalone installer/uninstaller engine, then the app's updater & lifecycle state machine (`UpdateService` + `Main`), then `SettingsWindow`, then `OverlayWindow` (modal safety, lazy buffer, High-DPI UI scaling, RTL inline text), and finally `.github/workflows/ci-release.yml` permission scoping. All edits remain local until the user explicitly requests a release.

**Tech Stack:** Native C++20 (MSVC x64, `/MT` static CRT, `/W4 /utf-8 /permissive-`), Win32, Direct2D, DirectWrite, WIC, WinHTTP, Windows CNG (`bcrypt`), Windows Compression API (`cabinet`), CMake + CTest.

**Spec:** Full-codebase audit report produced in this session (conversation `dbef9508-7d66-45b4-9bf1-db73d3d62263`) covering all files in `SwiftShot` (`src/core/*`, `src/app/*`, `src/installer/*`, `tools/PackPayload.cpp`, `tests/*`, `.github/workflows/ci-release.yml`).

## Global Constraints

- Zero third-party dependencies; `/MT` static CRT; clean compilation under MSVC x64 C++20 `/W4 /utf-8 /permissive-`.
- Strict privacy: zero telemetry; `winhttp` isolated exclusively to `src/app/UpdateService.cpp`; HTTPS port 443 to allowed GitHub hosts only; fail-closed SHA-256 verification.
- Zero `SnapZero` brand remnants in `src/`, `tools/`, `tests/`, `assets/`, `CMakeLists.txt`, or `.github/`.
- Keep idle RAM ultra-low (~2–5 MB) and idle CPU at `0%` (no polling loops, clean handle/COM lifetimes, working-set trimming).
- Authentic Arabic RTL UI microcopy (المصدر on actions, proper BiDi isolation).
- Do NOT bump `CMakeLists.txt` version, tag, push, or publish a GitHub Release until the user explicitly asks.
- Note: No local MSVC/CMake toolchain is installed on this workstation; unit-test commands below are exact CTest targets verified by CI (`windows-latest`), paired with local static/regex verification checks.

## Review Focus

1. Uninstaller invoked when `HKCU\...\Uninstall\SwiftShot\InstallLocation` is tampered with `%TEMP%` / `& calc` or points to a junction/unrelated `\SwiftShot` directory — must reject reparse points, never expand env vars or invoke arbitrary `cmd.exe`, and only delete inside the canonical default install path.
2. External `WM_CLOSE` (e.g., from `StopRunningSwiftShot()` during upgrade/uninstall) arriving while `IFileSaveDialog` (`OverlayWindow::ExecuteSave`) or `IFileOpenDialog` (`SettingsWindow::BrowseFolder`) is open — must never destroy `this` while the modal call is on the stack.
3. User opens Settings while a silent update finishes downloading, disables `autoUpdateOnStartup`, and clicks Save — closing Settings must NOT launch the deferred silent update, and manual update controls must never get stuck in `updateBusy`.
4. Pressing `PrintScreen` on a 200% 4K display or mixed 100%/150% multi-monitor desktop and typing mixed Arabic + numbers (`السعر: 50$`) near the right edge of a selection — toolbars/handles/text must scale cleanly with monitor DPI, keep RTL reading order while typing, and wrap without clipping off-screen.
5. Clicking Copy/Save when clipboard is locked or `IFileSaveDialog` fails to initialize — must notify the user in Arabic and keep the overlay open so annotations are never silently lost.

---

### Task 1: Core Parsers, Settings, Imaging, PackPayload & Test Coverage

**Files:**
- Modify: `src/core/UpdateManifest.cpp`
- Modify: `src/core/Settings.cpp`
- Modify: `src/core/Imaging.cpp`
- Modify: `tools/PackPayload.cpp`
- Test: `tests/UpdateManifestTests.cpp`
- Test: `tests/AnnotationsAndSettingsTests.cpp`
- Test: `tests/StressAndHardeningTests.cpp`
- Test: `tests/PrivacyAuditTests.cpp`

**Interfaces:**
- Consumes: Existing `SemVer`, `GitHubReleaseParser`, `SettingsStore`, `PixelBuffer`, `ToolbarPositioner`.
- Produces: Strictly `noexcept` zero-allocation `SemVer::TryParse`, hardened `JsonParser::ParseString`, sanitized `SettingsStore`, OOM-safe `PixelBuffer::DeepCopy`, expanded CTest coverage.

- [ ] **Step 1: Add unit tests for all core hardening cases**

In `tests/UpdateManifestTests.cpp`:
- `SemVer_RejectsExcessiveDotsWithoutAllocating`: assert `SemVer::TryParse(std::string(5000, '.'), ver) == false` and `SemVer::TryParse("1.2.3.4.5", ver) == false`.
- `TryParseLatestRelease_RejectsControlCharsAndDecodesAsciiEscapes`: assert embedded control char (`\x01` / `\x00`) in JSON string fails `TryParseLatestRelease`; assert invalid `\uZZZZ` fails; assert valid `\u0026` decodes to `'&'`.
- `TryFindExpectedSha256_SupportsBinaryStarPrefix`: assert `"<64-hex> *SwiftShot-Setup.exe\n"` resolves cleanly.

In `tests/AnnotationsAndSettingsTests.cpp`:
- `SettingsStore_SanitizesInvalidVkAndNewlines`: verify `hotkeyVirtualKey=999` falls back to default `0x2C`, and saving `saveDirectory` containing `\r\n` strips line breaks so the file never corrupts subsequent keys.
- `ToolbarPositioner_HandlesNegativeMultiMonitorCoords`: verify `Compute(IntRect{-1500, -800, 400, 300}, IntRect{-1920, -1080, 1920, 1080}, 142, 38, 38, 302)` keeps both bars strictly inside `[-1920, 0) x [-1080, 0)`.

In `tests/PrivacyAuditTests.cpp`:
- Extend `PrivacyAudit_NoForbiddenNetworkingOrTelemetryOutsideUpdateService` to also scan `tools/` and fail if `"snapzero"` appears anywhere in `src/`, `tools/`, or `CMakeLists.txt`.

- [ ] **Step 2: Harden `SemVer::TryParse` and `JsonParser::ParseString` in `src/core/UpdateManifest.cpp`**

- Replace `std::vector<std::string_view> parts` in `SemVer::TryParse` with `std::array<std::string_view, 4> parts{}; size_t partCount = 0;`, returning `false` immediately if more than 4 dot-separated segments appear (strictly `noexcept` with zero heap allocations).
- In `JsonParser::ParseString`:
  - Reject any raw byte `static_cast<unsigned char>(c) < 0x20` (RFC 8259 forbids unescaped control chars including NUL).
  - For `\uXXXX`, validate all 4 chars with `IsHexChar`; parse the 16-bit code unit and emit ASCII printable chars (`0x20..0x7E`) directly, `'?'` for non-ASCII BMP escapes, and reject control-char escapes if `< 0x20` only? No — valid JSON may contain `\u000a`, emit `'?'` or the char safely for metadata (just validate the 4 hex digits strictly).

- [ ] **Step 3: Harden `src/core/Settings.cpp`, `src/core/Imaging.cpp`, and `tools/PackPayload.cpp`**

- In `src/core/Settings.cpp`:
  - In `GetDefaultPicturesSwiftShot()`, fallback to `%USERPROFILE%\Pictures\SwiftShot` via `GetEnvironmentVariableW` before `L"C:\\Pictures\\SwiftShot"`.
  - In `SettingsStore::Load()`, require `vk > 0 && vk <= 0xFE` for `hotkeyVirtualKey`.
  - In `SettingsStore::Save()`, strip `\r` and `\n` from `saveDirectory` and `defaultColorHex` before writing, and construct `std::ofstream(std::filesystem::path(tmpPath), ...)` (standard C++20).
- In `src/core/Imaging.cpp`:
  - Wrap `out.pixels = pixels;` in `PixelBuffer::DeepCopy()` with `try { ... } catch (...) { return PixelBuffer{}; }`.
- In `tools/PackPayload.cpp`:
  - After the sizing `Compress(...)` call, check `if (compressedSize == 0 || GetLastError() != ERROR_INSUFFICIENT_BUFFER)` and fail cleanly with exit code `5`.

- [ ] **Step 4: Verify static cleanliness**

Run: PowerShell privacy/brand scan over `src/`, `tools/`, `tests/`, `CMakeLists.txt` + `git diff` review.
Expected: Zero forbidden tokens, zero `SnapZero` hits, clean C++20 syntax.

---

### Task 2: Uninstaller & Installer Security, Concurrency, and UI Polish

**Files:**
- Modify: `src/installer/InstallEngine.cpp`
- Modify: `src/installer/InstallerMain.cpp`

**Interfaces:**
- Consumes: `InstallEngine::DefaultInstallDirectory`, `InstallEngine::Install`, `InstallEngine::Uninstall`, `InstallEngine::LaunchInstalledApp`.
- Produces: Safe canonical-path uninstaller (zero command injection / arbitrary delete), `CreateProcessW`-based app launcher, single-instance installer mutex `Local\SwiftShot_Setup_Mutex`, exact-key `ShouldEnableStartWithWindows()`, clean uninstall error layout and `WM_DPICHANGED` handling.

- [ ] **Step 1: Fix `ShouldEnableStartWithWindows()`, `ExtractEmbeddedPayload()`, and `DefaultInstallDirectory()` in `src/installer/InstallEngine.cpp`**

- `ShouldEnableStartWithWindows()`: open via `std::filesystem::path(settingsPath)`, strip UTF-8 BOM on line 1, split on first `=`, trim key and value, and only act when `key == "startWithWindows"` (exact match, never substring).
- `DefaultInstallDirectory()`: fallback to `%LOCALAPPDATA%\Programs\SwiftShot` via `GetEnvironmentVariableW` before `L"C:\\Programs\\SwiftShot"`.
- `ExtractEmbeddedPayload()`: if `ok && outBytes != expectedRawLen`, set `outError = L"Embedded payload size mismatch."` instead of `FormatWin32Error(0)`; open `std::ofstream` with `std::filesystem::path(destPath)` and remove `destPath` on write failure.

- [ ] **Step 2: Fix Critical command-injection & arbitrary-delete bug in `InstallEngine::Uninstall()` and replace `ShellExecuteW` in `LaunchInstalledApp()`**

- Add helper `bool IsReparsePoint(const std::wstring& path)` using `GetFileAttributesW(path)` checking `(attrs != INVALID_FILE_ATTRIBUTES) && (attrs & FILE_ATTRIBUTE_REPARSE_POINT)`.
- Add helper `bool IsSafeInstallDir(const std::wstring& dir)`:
  - Canonicalize both `dir` and `DefaultInstallDirectory()` (via `std::filesystem::weakly_canonical` with `std::error_code`).
  - Require exact case-insensitive equality (`_wcsicmp`) with `DefaultInstallDirectory()` (prevents tampered `InstallLocation` in HKCU from deleting arbitrary folders!).
  - Reject if `IsReparsePoint(dir)` is true.
- In `InstallEngine::Uninstall()`:
  - Delete `SwiftShot.exe` directly via `std::filesystem::remove`.
  - Only if `IsSafeInstallDir(installDir)` is true:
    - Check for cmd metacharacters (`"`, `%`, `&`, `|`, `<`, `>`, `^`, `(`, `)`, `!`, `\r`, `\n`).
    - If clean, resolve `%SystemRoot%\System32\cmd.exe` via `GetSystemDirectoryW` and pass it as explicit `lpApplicationName` to `CreateProcessW` with `/d /v:off /c for /l %i in (1,1,15) do (rmdir /s /q "<installDir>" 2>nul & if not exist "<installDir>" exit /b 0 & ping -n 2 127.0.0.1 >nul)`.
    - Otherwise (e.g., username contains `%`), schedule safe reboot cleanup via `MoveFileExW` (`MOVEFILE_DELAY_UNTIL_REBOOT`) for `SwiftShot-Uninstall.exe` and `installDir`.
- In `InstallEngine::LaunchInstalledApp()`:
  - Replace `ShellExecuteW` with `CreateProcessW(exePath.c_str(), cmdLine.data(), nullptr, nullptr, FALSE, 0, nullptr, workDir.c_str(), &si, &pi)` (closing `pi.hThread` and `pi.hProcess`).

- [ ] **Step 3: Add single-instance mutex, `WM_DPICHANGED`, brush null-check, and uninstall error layout fix in `src/installer/InstallerMain.cpp`**

- Acquire `CreateMutexW(nullptr, TRUE, L"Local\\SwiftShot_Setup_Mutex")` at start of `wWinMain`; if `ERROR_ALREADY_EXISTS`, close handle and exit cleanly with `0` (release/close handle on exit).
- In `RenderSplash()`: check `if (!s.rt || !s.brush) return;`.
- When `uninstallMode && failed`, expand window logical height from `200` to `250` (and `SetWindowPos` cleanly when transitioning to `failed` in `kMsgDone`) so `errorDetail` never overlaps the Close button!
- Handle `WM_DPICHANGED` in `SplashWndProc`: update `g_state->dpiScale`, resize window to `suggested` rect, reset `rt`/`brush`/`iconBmp`, and invalidate.

- [ ] **Step 4: Verify `InstallEngine.cpp` and `InstallerMain.cpp` diff**

Inspect `git diff src/installer/` for zero warnings under `/W4 /permissive-` and clean handle lifetimes.

---

### Task 3: Updater Security, Thread Safety, & Lifecycle

**Files:**
- Modify: `src/app/UpdateService.hpp`
- Modify: `src/app/UpdateService.cpp`
- Modify: `src/app/Main.cpp`

**Interfaces:**
- Consumes: `GitHubReleaseParser::IsAllowedGitHubHost`, `UpdateService::CheckForUpdate`.
- Produces:
  - `bool UpdateService::DownloadAndVerifyInstaller(const UpdateReleaseInfo& release, const std::function<void(int)>& onProgress, std::wstring& outInstallerPath, std::string& outVerifiedSha256, std::wstring& outError) const`
  - `static bool UpdateService::VerifyFileSha256(const std::wstring& filePath, const std::string& expectedShaHexLower)`
  - `bool UpdateService::LaunchInstaller(const std::wstring& installerPath, bool silent = false) const` (using `CreateProcessW`, no COM required)

- [ ] **Step 1: Harden `src/app/UpdateService.hpp` and `src/app/UpdateService.cpp`**

- In `CrackHttpsUrl`: reject any char `static_cast<unsigned char>(c) < 0x20` anywhere in `url`.
- In `ComputeFileSha256Hex`: track `bool hashOk = true;` on every `BCryptHashData` call and require `hashOk && in.eof() && BCryptFinishHash(...) >= 0`; open `std::ifstream` via `std::filesystem::path(filePath)` (same for `std::ofstream` in `HttpDownloadToFile`).
- Expose `UpdateService::VerifyFileSha256(const std::wstring& filePath, const std::string& expectedShaHexLower)` using `ComputeFileSha256Hex`.
- In `DownloadAndVerifyInstaller`:
  - Reject `%TEMP%\SwiftShotUpdates` if `GetFileAttributesW` reports `FILE_ATTRIBUTE_REPARSE_POINT`.
  - Output `outVerifiedSha256 = expectedSha` on success.
- In `LaunchInstaller`:
  - Replace `ShellExecuteW` with `CreateProcessW(installerPath.c_str(), cmdLine.data(), nullptr, nullptr, FALSE, 0, nullptr, workDir.c_str(), &si, &pi)` (quoting `installerPath` + optional ` --silent`), closing `pi.hThread` and `pi.hProcess`. Remove unused `#include <shellapi.h>`.

- [ ] **Step 2: Fix Critical updater state-machine bugs and shutdown lifecycle in `src/app/Main.cpp`**

- Add `struct PendingSilentUpdate { std::wstring path; std::string sha256; };` in `AppState` (replacing raw `pendingSilentInstallerPath`).
- In `SharedWorkerState`: add `HANDLE exitEvent = nullptr;` (manual-reset event created in `wWinMain`, closed after shutdown).
- In `OnTrayUpdateClick()`:
  - Check `if (g_app->availableUpdate)` first, or use atomic `if (g_app->shared->updateBusy.exchange(true)) return;` before launching the check thread (eliminate check-then-set race!).
- In `TriggerInstallAsync(..., bool silent)`:
  - Pass `verifiedSha256` from `DownloadAndVerifyInstaller` into `kMsgSilentInstallReady` via `PendingSilentUpdate*` (with `DeletePendingSilentUpdate` cleanup).
- In `kMsgSilentInstallReady`:
  - If `!g_app->overlay && !g_app->settingsWin && g_app->settings.autoUpdateOnStartup`: verify `UpdateService::VerifyFileSha256(pending->path, pending->sha256)` right before `LaunchInstaller`, then `PostQuitMessage(0)`.
  - If busy (`overlay || settingsWin`): save `g_app->pendingSilentUpdate = std::move(*pending)` and set `g_app->shared->updateBusy.store(false)` so manual updates are NEVER locked out!
- In `TryRunPendingSilentInstall()`:
  - If `!g_app || !g_app->pendingSilentUpdate || g_app->overlay || g_app->settingsWin` -> return.
  - Move out `PendingSilentUpdate pending = std::move(*g_app->pendingSilentUpdate); g_app->pendingSilentUpdate.reset();`.
  - If `!g_app->settings.autoUpdateOnStartup` -> discard cleanly (respect user's just-saved opt-out!).
  - If `g_app->shared->updateBusy.exchange(true)` -> return.
  - Re-verify `UpdateService::VerifyFileSha256(pending.path, pending.sha256)` immediately before `LaunchInstaller(pending.path, true)` (closes TOCTOU gap!). If launch fails or verification fails, reset `updateBusy.store(false)`.
- Startup update check thread:
  - Only spawn when `state.settings.autoUpdateOnStartup` is `true` (zero background network calls when opted out!).
  - Replace `Sleep(5000)` and `Sleep(20000)` with `WaitForSingleObject(shared->exitEvent, 5000)` / `20000` — if `WAIT_OBJECT_0`, return immediately!
- Shutdown sequence in `wWinMain`:
  - Signal `SetEvent(state.shared->exitEvent)`.
  - Keep local `HWND hiddenHwnd = state.shared->hwnd;`, set `state.shared->exiting = true; state.shared->hwnd = nullptr;`, then call `DestroyWindow(hiddenHwnd)` if valid, and close `exitEvent` cleanly before exit.

- [ ] **Step 3: Verify `UpdateService` and `Main.cpp` diff**

Review `git diff src/app/UpdateService.* src/app/Main.cpp` ensuring `PrivacyAuditTests` passes (`winhttp` only in `UpdateService.cpp`).

---

### Task 4: SettingsWindow Modal Safety, BiDi Hotkey Isolation, & Polish

**Files:**
- Modify: `src/app/SettingsWindow.hpp`
- Modify: `src/app/SettingsWindow.cpp`

**Interfaces:**
- Consumes: `SettingsWindow::AliveState`, `SettingsWindow::FormatHotkey`.
- Produces: Modal-safe `BrowseFolder()` + `WM_CLOSE` guard (zero UAF), BiDi-isolated hotkey display, null-checked `_brush`.

- [ ] **Step 1: Add `_modalDialogOpen` and `WM_CLOSE` guard in `SettingsWindow`**

- Add `bool _modalDialogOpen = false;` to `SettingsWindow.hpp`.
- In `SettingsWindow::HandleMessage`:
  - Handle `case WM_CLOSE:`: if `_modalDialogOpen` return `0`; otherwise call `CloseDialog(); return 0;`.
- In `SettingsWindow::BrowseFolder()`:
  - If `_modalDialogOpen` return.
  - Capture `std::shared_ptr<AliveState> alive = _aliveState;` locally on the stack.
  - Set `_modalDialogOpen = true;`, call `const HRESULT showHr = dlg->Show(_hwnd);`.
  - Check `{ std::lock_guard<std::mutex> lock(alive->mtx); if (!alive->alive) return; }` BEFORE touching `_modalDialogOpen`, `_settings`, or `_saveDirEdit`!
  - Set `_modalDialogOpen = false;` and apply folder result if `SUCCEEDED(showHr)`.

- [ ] **Step 2: Fix BiDi hotkey rendering & brush null-check in `SettingsWindow.cpp`**

- In `SettingsWindow::Render()`:
  - Guard `if (!CreateDeviceResources() || !_rt || !_brush) return;`.
  - Draw `kHotkeyBox` wrapped in Unicode Left-to-Right Isolate characters: `L"\u2066" + FormatHotkey(_settings.hotkeyModifiers, _settings.hotkeyVirtualKey) + L"\u2069"` so punctuation keys (`Ctrl + /`, `Ctrl + -`, `Ctrl + [`) never flip order in RTL.

- [ ] **Step 3: Verify `SettingsWindow` diff**

Inspect `git diff src/app/SettingsWindow.*` for exact member lifetimes and zero `/W4` warnings.

---

### Task 5: OverlayWindow Modal Safety, Lazy Buffer, High-DPI Scaling, RTL Text, & Export Resilience

**Files:**
- Modify: `CMakeLists.txt` (link `shcore`? Wait — use dynamic `GetProcAddress` or `GetDpiForMonitor` via `GetModuleHandleW`/`LoadLibraryW(L"Shcore.dll")` so zero extra static link dependency, OR link `shcore` — dynamic `LoadLibraryW(L"Shcore.dll")` with fallback to `GetDpiForSystem()` works cleanly on Win10/11 without extra libs!)
- Modify: `src/app/OverlayWindow.hpp`
- Modify: `src/app/OverlayWindow.cpp`

**Interfaces:**
- Consumes: `PixelBuffer`, `ToolbarPositioner::Compute`, `ImageExportService`.
- Produces: Modal-safe `WM_CLOSE` + `alive` guard in `ExecuteSave()`, lazy `_workingBuffer` (`ActiveBuffer()`), `GetMaximumBitmapSize()` check, non-destructive export failure handling, per-monitor High-DPI UI scaling for toolbars/picker/handles/badge/text, dynamic Arabic `WS_EX_RTLREADING` + bounded text wrapping, cached Pen/Highlighter path geometries.

- [ ] **Step 1: Add modal `WM_CLOSE` UAF guard, lazy `_workingBuffer`, and export-failure safety**

- In `OverlayWindow.hpp`:
  - Add `std::shared_ptr<bool> _alive = std::make_shared<bool>(true);`
  - Add `const PixelBuffer& ActiveBuffer() const noexcept { return _workingBuffer.empty() ? _capture : _workingBuffer; }`
  - Add `void EnsureWorkingBuffer();` (lazily clones `_capture` into `_workingBuffer` only on first `Pixelate`).
  - Add `float _uiScale = 1.0f;` and cached `ComPtr<ID2D1PathGeometry>` fields for static pen/highlighter glyphs (or draw via crisp scale-aware lines/cached unit geometries) + `bool _captureBitmapFailed = false;`.
- In `OverlayWindow::OverlayWindow(...)`:
  - Remove `_workingBuffer(_capture.DeepCopy())` — leave `_workingBuffer` empty until first `Pixelate` commit (saves ~66 MB on dual-4K captures!).
- In `OverlayWindow::HandleMessage`:
  - Add `case WM_CLOSE:`: if `_modalDialogOpen` return `0`; otherwise `CloseSafely(); return 0;`.
  - Add `case WM_ACTIVATE:`: when `LOWORD(wParam) == WA_INACTIVE`:
    - If `!_modalDialogOpen && !_textEdit && !_hasSelection`, call `CloseSafely();` (prevents stuck empty topmost overlay on Alt+Tab while NEVER losing an active selection or annotations!).
    - Else if `_hwnd && GetCapture() == _hwnd`, call `ReleaseCapture();`.
  - In `case WM_NCDESTROY:`: set `*_alive = false;` before calling `_onClosed()`.
- In `OverlayWindow::ExecuteCopy()`:
  - On failure (`finalImg.empty()` or `!CopyToClipboard(...)`): notify `L"تعذّر نسخ الصورة إلى الحافظة."` and **keep overlay open** (do NOT call `CloseSafely()`!). Only close on success.
- In `OverlayWindow::ExecuteSave()`:
  - Capture `std::shared_ptr<bool> alive = _alive;` on the stack.
  - On `finalImg.empty()` or `CoCreateInstance` failure: notify `L"تعذّر فتح نافذة الحفظ."` and keep overlay open.
  - After `dlg->Show(_hwnd)`, check `if (!*alive) return;` before touching `_modalDialogOpen`, `_hwnd`, or any member!
  - On `SaveCleanImage` failure, notify and keep overlay open so user can retry or choose another folder.

- [ ] **Step 2: Check `GetMaximumBitmapSize()` and `CreateBitmap` `HRESULT`**

- In `OverlayWindow::RebuildCaptureBitmap()`:
  - Query `const UINT32 maxDim = _rt->GetMaximumBitmapSize();` and check `ActiveBuffer().width <= maxDim && ActiveBuffer().height <= maxDim`.
  - Check `SUCCEEDED(_rt->CreateBitmap(...))`; set `_captureBitmapFailed = !_captureBitmap;`.
- In `OverlayWindow::Show()`:
  - After `Render()`, if `_captureBitmapFailed`, notify `L"دقة الشاشات تتجاوز الحد الأقصى لكرت الشاشة."`, call `CloseSafely()`, and return `false`.
- In `OverlayWindow::Render()`:
  - Guard `if (!CreateDeviceResources() || !_rt || !_brush) return;`.

- [ ] **Step 3: Scale Overlay UI elements cleanly for High-DPI / mixed-DPI monitors**

- Add helper `float QueryMonitorScale(HMONITOR hMon)` using `GetDpiForMonitor` (from `Shcore.dll` via `GetModuleHandleW`/`LoadLibraryW`, fallback `GetDpiForSystem() / 96.0f`), clamped to `[1.0f, 3.0f]`.
- In `UpdateToolbarRects()`: compute `_uiScale = QueryMonitorScale(hMon)` for the monitor containing `_selection`, and scale `kHorizBarW`, `kHorizBarH`, `kVertBarW`, `kVertBarH`, `kPickerW`, `kPickerH`, `kBtnSize`, `kBarPad`, `kHandleSize`, and badge/picker hit-test coordinates proportionally by `_uiScale` (via clean inline scale helper `int S(int v) const` / `float Sf(float v) const`).
- Scale `HitTestResizeHandle` outward/inward tolerances (`kCornerOut`, `kEdgeOut`, etc.) by `_uiScale` so resize grab zones feel identical on 100%, 150%, and 200% displays!
- Scale `_badgeFormat` / `_annotationTextFormat` / `_textEditFont` proportionally to `_uiScale` (recreate `_textEditFont` if DPI scale changed).

- [ ] **Step 4: Polish Arabic RTL inline text editing & bounded wrapping**

- In `BeginInlineText`:
  - Scale `boxW` (`S(220)` clamped to selection width) and `boxH` (`S(30)`).
  - Store `item.maxWidth = static_cast<float>(std::max(60, _selection.right() - _inlineTextPos.x))` (or compute bounded box from `_selection` on screen and `crop.width - localX` on export!).
  - Handle `WM_COMMAND` (`HIWORD(wParam) == EN_CHANGE && LOWORD(wParam) == kInlineEditId`) in `OverlayWindow::HandleMessage`: inspect text in `_textEdit`, toggle `WS_EX_RTLREADING | WS_EX_RIGHT` dynamically when `ContainsArabic(text)` changes so mixed Arabic + numbers render in true RTL order *while typing*!
- In `RenderAnnotation` for `ToolKind::Text`:
  - Pass `maxRight` (selection width in local/export coords) so text wraps cleanly inside the selection instead of clipping off-screen at 500px.
  - For RTL text, use `DWRITE_TEXT_ALIGNMENT_LEADING` inside `[boxLeft, boxRight]` anchored cleanly to the right edge of the edit box (`origin.x + editW` clamped to selection right) so both single-line AND multi-line wrapped Arabic lines align naturally on the **right**!

- [ ] **Step 5: Verify `OverlayWindow` diff**

Review `git diff src/app/OverlayWindow.*` checking every scale helper, hit-test, and COM resource release.

---

### Task 6: CI Workflow Permission Hardening & Full Static Audit Verification

**Files:**
- Modify: `.github/workflows/ci-release.yml`

**Interfaces:**
- Consumes: Existing `CMakeLists.txt` build/test steps.
- Produces: Least-privilege GitHub Actions workflow (`permissions: contents: read` at workflow level; `contents: write` scoped strictly to the release job).

- [ ] **Step 1: Scope `permissions` in `.github/workflows/ci-release.yml`**

- Set top-level `permissions: contents: read`.
- Keep `build-test` job with default `contents: read` (runs on PRs, `main`, tags, `workflow_dispatch`, uploads `swiftshot-win-x64` artifact on non-PR builds).
- Add a lightweight `release` job (`needs: build-test`, `if: startsWith(github.ref, 'refs/tags/v')`, `permissions: contents: write`) that downloads `swiftshot-win-x64` and runs `softprops/action-gh-release@v2`.

- [ ] **Step 2: Run full local verification checks**

- Run privacy & brand scan across `src/`, `tools/`, `tests/`, `CMakeLists.txt`, `.github/`:
  - Zero `SnapZero` outside `docs/`.
  - Zero `wininet`, `winsock`, `ws2_32`, `urldownloadtofile`, `telemetry`, `urlmon`.
  - `winhttp` strictly inside `src/app/UpdateService.cpp`.
- Run `git status` and `git diff --stat` to verify clean scope and confirm `CMakeLists.txt` version was NOT bumped (awaiting user's explicit release approval).
