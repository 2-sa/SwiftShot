#include "app/GlobalHotkeyService.hpp"
#include "app/OverlayWindow.hpp"
#include "app/Resource.h"
#include "app/ScreenCaptureService.hpp"
#include "app/SettingsWindow.hpp"
#include "app/StartupRegistryService.hpp"
#include "app/TrayIconService.hpp"
#include "app/UpdateService.hpp"
#include "core/Settings.hpp"

#include <Windows.h>
#include <ShlObj.h>
#include <malloc.h>
#include <objbase.h>

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

using namespace swiftshot;

namespace {

constexpr wchar_t kMutexName[] = L"Local\\SwiftShot_SingleInstance_Mutex";
constexpr wchar_t kMsgClassName[] = L"SwiftShotHiddenMessageWindow";
constexpr UINT kMsgSilentUpdateDone = WM_APP + 20;
constexpr UINT kMsgTrayUpdateDone = WM_APP + 21;
constexpr UINT kMsgInstallFinished = WM_APP + 22;
constexpr UINT kMsgSyncAvailableUpdate = WM_APP + 23;
constexpr UINT kMsgSilentInstallReady = WM_APP + 24;
constexpr UINT_PTR kTimerRetryTray = 2;
constexpr UINT_PTR kTimerDeferredCapture = 3;
constexpr UINT_PTR kTimerStartupUpdate = 4;
constexpr std::array<UINT, 5> kTrayRetryDelaysMs = {1000, 2000, 4000, 8000, 15000};
UINT g_msgTaskbarCreated = 0;

struct PendingSilentUpdate {
    std::wstring path;
    std::string sha256;
};

struct SharedWorkerState {
    std::mutex mtx;
    HWND hwnd = nullptr;
    bool exiting = false;
    std::atomic<bool> updateBusy{false};
    UpdateService updater;
};

struct AppState {
    std::shared_ptr<SharedWorkerState> shared = std::make_shared<SharedWorkerState>();
    HICON appIcon = nullptr;
    std::unique_ptr<SettingsStore> settingsStore;
    AppSettings settings;
    GlobalHotkeyService hotkey;
    TrayIconService tray;
    std::unique_ptr<OverlayWindow> overlay;
    std::unique_ptr<SettingsWindow> settingsWin;

    std::optional<UpdateReleaseInfo> availableUpdate;
    std::optional<PendingSilentUpdate> pendingSilentUpdate;
    bool deferredCaptureFullScreen = false;
    bool startupUpdateRetried = false;
    size_t trayRetryAttempt = 0;
};

AppState* g_app = nullptr;

void TryRunPendingSilentInstall() {
    if (!g_app || !g_app->pendingSilentUpdate || g_app->overlay || g_app->settingsWin) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(g_app->shared->mtx);
        if (g_app->shared->exiting) {
            return;
        }
    }
    PendingSilentUpdate pending = std::move(*g_app->pendingSilentUpdate);
    g_app->pendingSilentUpdate.reset();
    // Respect user opt-out if they disabled auto-update while Settings was open.
    if (!g_app->settings.autoUpdateOnStartup) {
        return;
    }
    if (g_app->shared->updateBusy.exchange(true)) {
        return;
    }
    // Re-verify SHA-256 right before execution to eliminate deferred TOCTOU window.
    if (UpdateService::VerifyFileSha256(pending.path, pending.sha256)
        && g_app->shared->updater.LaunchInstaller(pending.path, true)) {
        PostQuitMessage(0);
    } else {
        g_app->shared->updateBusy.store(false);
    }
}

std::wstring GetCurrentExePath() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) {
            return {};
        }
        if (len < buf.size() - 1) {
            buf.resize(len);
            return buf;
        }
        if (buf.size() >= 32768) {
            buf.resize(len);
            return buf;
        }
        buf.resize(buf.size() * 2);
    }
}

void TrimWorkingSet() {
    _heapmin();
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
}

std::wstring GetSettingsFilePath() {
    PWSTR raw = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &raw)) && raw) {
        std::wstring path = std::wstring(raw) + L"\\SwiftShot\\settings.json";
        CoTaskMemFree(raw);
        return path;
    }
    wchar_t buf[MAX_PATH]{};
    const DWORD len = GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        return std::wstring(buf, len) + L"\\SwiftShot\\settings.json";
    }
    return L"settings.json";
}

void PostToMain(const std::shared_ptr<SharedWorkerState>& shared, UINT msg, WPARAM wp, LPARAM lp, void (*cleanup)(LPARAM) = nullptr) {
    std::lock_guard<std::mutex> lock(shared->mtx);
    if (!shared->exiting && shared->hwnd && IsWindow(shared->hwnd)) {
        if (PostMessageW(shared->hwnd, msg, wp, lp)) {
            return;
        }
    }
    if (cleanup) {
        cleanup(lp);
    }
}

void DeleteCheckResult(LPARAM lp) {
    delete reinterpret_cast<UpdateCheckResult*>(lp);
}

struct StartupUpdateWork {
    std::shared_ptr<SharedWorkerState> shared;
};

VOID CALLBACK StartupUpdateThreadpoolCallback(PTP_CALLBACK_INSTANCE, PVOID context) {
    std::unique_ptr<StartupUpdateWork> owned(static_cast<StartupUpdateWork*>(context));
    {
        std::lock_guard<std::mutex> lock(owned->shared->mtx);
        if (owned->shared->exiting) {
            return;
        }
    }
    auto* res = new UpdateCheckResult(owned->shared->updater.CheckForUpdate());
    PostToMain(owned->shared, kMsgSilentUpdateDone, 0, reinterpret_cast<LPARAM>(res), DeleteCheckResult);
}

void DispatchStartupUpdateCheck(const std::shared_ptr<SharedWorkerState>& shared) {
    auto* work = new StartupUpdateWork{shared};
    if (!TrySubmitThreadpoolCallback(StartupUpdateThreadpoolCallback, work, nullptr)) {
        delete work;
    }
}

void DeleteWString(LPARAM lp) {
    delete reinterpret_cast<std::wstring*>(lp);
}

void DeletePendingSilentUpdate(LPARAM lp) {
    delete reinterpret_cast<PendingSilentUpdate*>(lp);
}

void StartCapture(bool fullScreen = false) {
    if (!g_app || g_app->overlay) {
        return;
    }
    if (g_app->shared && g_app->shared->hwnd) {
        KillTimer(g_app->shared->hwnd, kTimerDeferredCapture);
    }

    IntRect bounds;
    PixelBuffer buffer;
    if (!ScreenCaptureService::CaptureVirtualScreen(bounds, buffer)) {
        g_app->tray.ShowNotification(L"SwiftShot", L"تعذّر التقاط الشاشة.");
        return;
    }

    g_app->overlay = std::make_unique<OverlayWindow>(
        bounds,
        std::move(buffer),
        g_app->settings,
        []() {
            if (g_app) {
                g_app->overlay.reset();
                TrimWorkingSet();
                TryRunPendingSilentInstall();
            }
        },
        [](const std::wstring& title, const std::wstring& msg) {
            if (g_app) g_app->tray.ShowNotification(title, msg);
        },
        fullScreen);

    if (!g_app->overlay->Show()) {
        g_app->overlay.reset();
        TrimWorkingSet();
        TryRunPendingSilentInstall();
    }
}

void TriggerInstallAsync(const UpdateReleaseInfo& release, bool silent = false) {
    if (!g_app || g_app->shared->updateBusy.exchange(true)) {
        return;
    }
    if (!silent) {
        g_app->tray.SetUpdateBusy(true, L"جارٍ تنزيل التحديث...");
    }
    std::shared_ptr<SharedWorkerState> shared = g_app->shared;

    std::thread([shared, release, silent]() {
        std::wstring installerPath;
        std::string verifiedSha;
        std::wstring error;
        const bool ok = shared->updater.DownloadAndVerifyInstaller(release, {}, installerPath, verifiedSha, error);
        if (silent) {
            if (ok) {
                auto* pendingPtr = new PendingSilentUpdate{std::move(installerPath), std::move(verifiedSha)};
                PostToMain(shared, kMsgSilentInstallReady, 0, reinterpret_cast<LPARAM>(pendingPtr), DeletePendingSilentUpdate);
            } else {
                shared->updateBusy.store(false);
            }
            return;
        }
        if (ok) {
            if (shared->updater.LaunchInstaller(installerPath, false)) {
                PostToMain(shared, kMsgInstallFinished, 1, 0);
                return;
            }
            error = L"تعذّر تشغيل مثبّت التحديث.";
        }
        auto* errPtr = new std::wstring(std::move(error));
        PostToMain(shared, kMsgInstallFinished, 0, reinterpret_cast<LPARAM>(errPtr), DeleteWString);
    }).detach();
}

void OnTrayUpdateClick() {
    if (!g_app) {
        return;
    }
    if (g_app->availableUpdate) {
        TriggerInstallAsync(*g_app->availableUpdate);
        return;
    }
    if (g_app->shared->updateBusy.exchange(true)) {
        return;
    }

    g_app->tray.SetUpdateBusy(true, L"جارٍ التحقق...");
    std::shared_ptr<SharedWorkerState> shared = g_app->shared;

    std::thread([shared]() {
        auto* res = new UpdateCheckResult(shared->updater.CheckForUpdate());
        PostToMain(shared, kMsgTrayUpdateDone, 0, reinterpret_cast<LPARAM>(res), DeleteCheckResult);
    }).detach();
}

void OpenSettings() {
    if (!g_app) return;
    if (g_app->settingsWin && g_app->settingsWin->IsOpen()) {
        g_app->settingsWin->FocusIfOpen();
        return;
    }

    std::shared_ptr<SharedWorkerState> shared = g_app->shared;
    g_app->settingsWin = std::make_unique<SettingsWindow>(
        g_app->settings,
        shared->updater.CurrentVersionLabel(),
        g_app->availableUpdate,
        [shared]() {
            UpdateCheckResult res = shared->updater.CheckForUpdate();
            auto* heapRes = new UpdateCheckResult(res);
            PostToMain(shared, kMsgSyncAvailableUpdate, 0, reinterpret_cast<LPARAM>(heapRes), DeleteCheckResult);
            return res;
        },
        [shared](const UpdateReleaseInfo& rel, const std::function<void(int)>& prog, std::wstring& outErr) {
            if (shared->updateBusy.exchange(true)) {
                outErr = L"عملية تحديث أخرى قيد التنفيذ.";
                return false;
            }
            std::wstring path;
            std::string verifiedSha;
            const bool ok = shared->updater.DownloadAndVerifyInstaller(rel, prog, path, verifiedSha, outErr);
            if (ok) {
                if (shared->updater.LaunchInstaller(path)) {
                    PostToMain(shared, kMsgInstallFinished, 1, 0);
                    return true;
                }
                outErr = L"تعذّر تشغيل مثبّت التحديث.";
            }
            shared->updateBusy.store(false);
            return false;
        },
        [](bool listening) {
            if (!g_app) return;
            if (listening) {
                g_app->hotkey.Unregister();
            } else {
                g_app->hotkey.Register(g_app->shared->hwnd, g_app->settings.hotkeyModifiers, g_app->settings.hotkeyVirtualKey);
            }
        },
        [](const AppSettings& updated) {
            if (!g_app) return;
            g_app->settings = updated;
            g_app->settingsStore->Save(updated);
            const bool hkOk = g_app->hotkey.Register(g_app->shared->hwnd, updated.hotkeyModifiers, updated.hotkeyVirtualKey);
            g_app->tray.SetTooltip(L"اضغط \"" + SettingsWindow::FormatHotkey(updated.hotkeyModifiers, updated.hotkeyVirtualKey) + L"\" لالتقاط الشاشة");
            g_app->tray.SetNotificationsEnabled(updated.showNotifications);
            StartupRegistryService::SetEnabled(updated.startWithWindows, GetCurrentExePath());
            if (!hkOk) {
                g_app->tray.ShowNotification(
                    L"SwiftShot",
                    L"تعذّر تسجيل الاختصار الجديد (قد يكون مستخدماً من برنامج آخر).");
            }
        },
        []() {
            if (g_app) {
                g_app->settingsWin.reset();
                TrimWorkingSet();
                TryRunPendingSilentInstall();
            }
        });

    if (!g_app->settingsWin->Show(nullptr)) {
        g_app->settingsWin.reset();
    }
}

LRESULT CALLBACK HiddenWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (g_msgTaskbarCreated != 0 && msg == g_msgTaskbarCreated) {
        if (g_app) {
            if (g_app->tray.Recreate()) {
                KillTimer(hwnd, kTimerRetryTray);
                g_app->trayRetryAttempt = 0;
            } else {
                g_app->trayRetryAttempt = 0;
                SetTimer(hwnd, kTimerRetryTray, kTrayRetryDelaysMs[0], nullptr);
            }
        }
        return 0;
    }

    switch (msg) {
        case WM_TIMER:
            if (wParam == kTimerRetryTray) {
                KillTimer(hwnd, kTimerRetryTray);
                if (g_app && !g_app->tray.IsAdded()) {
                    if (g_app->tray.Recreate()) {
                        g_app->trayRetryAttempt = 0;
                    } else {
                        ++g_app->trayRetryAttempt;
                        if (g_app->trayRetryAttempt < kTrayRetryDelaysMs.size()) {
                            SetTimer(hwnd, kTimerRetryTray, kTrayRetryDelaysMs[g_app->trayRetryAttempt], nullptr);
                        }
                    }
                }
                return 0;
            }
            if (wParam == kTimerDeferredCapture) {
                KillTimer(hwnd, kTimerDeferredCapture);
                if (g_app) {
                    StartCapture(g_app->deferredCaptureFullScreen);
                }
                return 0;
            }
            if (wParam == kTimerStartupUpdate) {
                KillTimer(hwnd, kTimerStartupUpdate);
                if (g_app && g_app->settings.autoUpdateOnStartup) {
                    DispatchStartupUpdateCheck(g_app->shared);
                }
                return 0;
            }
            break;
        case WM_QUERYENDSESSION:
            return TRUE;
        case WM_ENDSESSION:
            if (wParam) {
                PostQuitMessage(0);
            }
            return 0;
        case WM_CLOSE:
            PostQuitMessage(0);
            return 0;
        case WM_HOTKEY:
            if (wParam == GlobalHotkeyService::HotkeyId) {
                StartCapture();
                return 0;
            }
            break;
        case TrayIconService::CallbackMessage:
            if (lParam == WM_LBUTTONUP) {
                StartCapture();
                return 0;
            }
            if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
                if (g_app) g_app->tray.ShowMenu();
                return 0;
            }
            if (lParam == NIN_BALLOONUSERCLICK) {
                if (g_app && g_app->tray.IsUpdateBalloonActive()) {
                    g_app->tray.ClearUpdateBalloonActive();
                    OnTrayUpdateClick();
                }
                return 0;
            }
            break;
        case WM_COMMAND:
            switch (LOWORD(wParam)) {
                case TrayIconService::CmdCapture:
                    if (g_app) {
                        g_app->tray.CloseMenu();
                        g_app->deferredCaptureFullScreen = false;
                        // Give DWM a moment (~90ms) to finish clearing the tray menu/shadow before BitBlt.
                        SetTimer(hwnd, kTimerDeferredCapture, 90, nullptr);
                    }
                    return 0;
                case TrayIconService::CmdCaptureFullScreen:
                    if (g_app) {
                        g_app->tray.CloseMenu();
                        g_app->deferredCaptureFullScreen = true;
                        SetTimer(hwnd, kTimerDeferredCapture, 90, nullptr);
                    }
                    return 0;
                case TrayIconService::CmdSettings: OpenSettings(); return 0;
                case TrayIconService::CmdUpdate: OnTrayUpdateClick(); return 0;
                case TrayIconService::CmdExit: PostQuitMessage(0); return 0;
                default: break;
            }
            break;
        case kMsgSilentUpdateDone: {
            auto* res = reinterpret_cast<UpdateCheckResult*>(lParam);
            if (res && g_app) {
                if (res->status == UpdateCheckStatus::Error
                    && !g_app->startupUpdateRetried
                    && g_app->settings.autoUpdateOnStartup) {
                    g_app->startupUpdateRetried = true;
                    SetTimer(hwnd, kTimerStartupUpdate, 20000, nullptr);
                } else if (res->status == UpdateCheckStatus::UpdateAvailable && res->release) {
                    g_app->availableUpdate = *res->release;
                    const std::wstring tag = Utf8ToWide(res->release->tagName);
                    g_app->tray.SetAvailableUpdate(tag);
                    if (g_app->settings.autoUpdateOnStartup && !g_app->overlay && !g_app->settingsWin) {
                        TriggerInstallAsync(*g_app->availableUpdate, true);
                    } else {
                        g_app->tray.ShowUpdateNotification(
                            L"SwiftShot",
                            L"يتوفر تحديث جديد (" + tag + L"). انقر للتحديث.");
                    }
                }
            }
            delete res;
            TrimWorkingSet();
            return 0;
        }
        case kMsgSilentInstallReady: {
            auto* pending = reinterpret_cast<PendingSilentUpdate*>(lParam);
            if (g_app) {
                if (pending && !pending->path.empty() && g_app->settings.autoUpdateOnStartup) {
                    if (!g_app->overlay && !g_app->settingsWin) {
                        if (UpdateService::VerifyFileSha256(pending->path, pending->sha256)
                            && g_app->shared->updater.LaunchInstaller(pending->path, true)) {
                            PostQuitMessage(0);
                        } else {
                            g_app->shared->updateBusy.store(false);
                        }
                    } else {
                        // Defer until overlay/settings close and release updateBusy so manual updates aren't blocked.
                        g_app->pendingSilentUpdate = std::move(*pending);
                        g_app->shared->updateBusy.store(false);
                    }
                } else {
                    g_app->shared->updateBusy.store(false);
                }
            }
            delete pending;
            TrimWorkingSet();
            return 0;
        }
        case kMsgTrayUpdateDone: {
            auto* res = reinterpret_cast<UpdateCheckResult*>(lParam);
            if (g_app) {
                g_app->shared->updateBusy.store(false);
                g_app->tray.SetUpdateBusy(false);
                if (res) {
                    if (res->status == UpdateCheckStatus::UpdateAvailable && res->release) {
                        g_app->availableUpdate = *res->release;
                        const std::wstring tag = Utf8ToWide(res->release->tagName);
                        g_app->tray.SetAvailableUpdate(tag);
                        g_app->tray.ShowUpdateNotification(
                            L"SwiftShot",
                            L"يتوفر تحديث جديد (" + tag + L"). انقر للتحديث.");
                    } else if (res->status == UpdateCheckStatus::UpToDate) {
                        g_app->availableUpdate.reset();
                        g_app->tray.SetAvailableUpdate({});
                        g_app->tray.ShowNotification(L"SwiftShot", L"أنت على أحدث إصدار.");
                    } else {
                        g_app->tray.ShowNotification(L"SwiftShot", L"تعذّر التحقق من التحديث.");
                    }
                }
            }
            delete res;
            TrimWorkingSet();
            return 0;
        }
        case kMsgSyncAvailableUpdate: {
            auto* res = reinterpret_cast<UpdateCheckResult*>(lParam);
            if (res && g_app) {
                if (res->status == UpdateCheckStatus::UpdateAvailable && res->release) {
                    g_app->availableUpdate = *res->release;
                    g_app->tray.SetAvailableUpdate(Utf8ToWide(res->release->tagName));
                } else if (res->status == UpdateCheckStatus::UpToDate) {
                    g_app->availableUpdate.reset();
                    g_app->tray.SetAvailableUpdate({});
                }
            }
            delete res;
            TrimWorkingSet();
            return 0;
        }
        case kMsgInstallFinished: {
            auto* err = reinterpret_cast<std::wstring*>(lParam);
            if (g_app) {
                g_app->shared->updateBusy.store(false);
                g_app->tray.SetUpdateBusy(false);
                if (wParam == 1) {
                    PostQuitMessage(0);
                } else {
                    g_app->tray.ShowNotification(
                        L"SwiftShot",
                        (err && !err->empty()) ? *err : L"تعذّر تنزيل التحديث.");
                }
            }
            delete err;
            TrimWorkingSet();
            return 0;
        }
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    HANDLE mutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (mutex) CloseHandle(mutex);
        return 0;
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    AppState state;
    g_app = &state;
    state.settingsStore = std::make_unique<SettingsStore>(GetSettingsFilePath());
    state.settings = state.settingsStore->Load();

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = HiddenWndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = kMsgClassName;
    if (!RegisterClassExW(&wc)) {
        CoUninitialize();
        ReleaseMutex(mutex);
        CloseHandle(mutex);
        return 1;
    }

    g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    // Top-level hidden window (not HWND_MESSAGE) so Explorer TaskbarCreated and WM_CLOSE broadcasts arrive.
    state.shared->hwnd = CreateWindowExW(
        0, kMsgClassName, L"SwiftShot", WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr, hInstance, nullptr);
    if (!state.shared->hwnd) {
        CoUninitialize();
        ReleaseMutex(mutex);
        CloseHandle(mutex);
        return 1;
    }

    state.appIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_SWIFTSHOT));
    if (!state.appIcon) {
        state.appIcon = LoadIconW(nullptr, IDI_APPLICATION);
    }

    const bool hotkeyRegistered = state.hotkey.Register(
        state.shared->hwnd, state.settings.hotkeyModifiers, state.settings.hotkeyVirtualKey);

    state.tray.SetTooltip(L"اضغط \"" + SettingsWindow::FormatHotkey(state.settings.hotkeyModifiers, state.settings.hotkeyVirtualKey) + L"\" لالتقاط الشاشة");
    state.tray.SetNotificationsEnabled(state.settings.showNotifications);
    if (!state.tray.Create(state.shared->hwnd, state.appIcon)) {
        SetTimer(state.shared->hwnd, kTimerRetryTray, kTrayRetryDelaysMs[0], nullptr);
    }

    if (!hotkeyRegistered) {
        state.tray.ShowNotification(
            L"SwiftShot",
            L"تعذّر تسجيل الاختصار (قد يكون مستخدماً). غيّره من الإعدادات.");
    }

    // One-shot timer for silent startup update check (zero idle startup threads).
    if (state.settings.autoUpdateOnStartup) {
        SetTimer(state.shared->hwnd, kTimerStartupUpdate, 5000, nullptr);
    }

    TrimWorkingSet();

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    HWND hiddenHwnd = nullptr;
    {
        std::lock_guard<std::mutex> lock(state.shared->mtx);
        state.shared->exiting = true;
        hiddenHwnd = state.shared->hwnd;
        state.shared->hwnd = nullptr;
    }
    state.pendingSilentUpdate.reset();
    g_app = nullptr;
    state.overlay.reset();
    state.settingsWin.reset();
    state.hotkey.Unregister();
    state.tray.Destroy();
    if (hiddenHwnd && IsWindow(hiddenHwnd)) {
        DestroyWindow(hiddenHwnd);
    }

    CoUninitialize();
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    return 0;
}
