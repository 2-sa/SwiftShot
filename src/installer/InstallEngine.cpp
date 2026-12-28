#include "installer/InstallEngine.hpp"
#include "installer/Resource.h"

#include <Windows.h>
#include <ShObjIdl.h>
#include <ShlObj.h>
#include <TlHelp32.h>
#include <compressapi.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <vector>

namespace swiftshot::installer {

namespace {

constexpr wchar_t kUninstallKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\SwiftShot";
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"SwiftShot";
constexpr wchar_t kAppExeName[] = L"SwiftShot.exe";
constexpr wchar_t kUninstallExeName[] = L"SwiftShot-Uninstall.exe";
constexpr wchar_t kShortcutName[] = L"SwiftShot.lnk";

std::wstring GetCurrentExePath() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) {
            return {};
        }
        if (len < buf.size() - 1 || buf.size() >= 32768) {
            buf.resize(len);
            return buf;
        }
        buf.resize(buf.size() * 2);
    }
}

bool ShouldEnableStartWithWindows() {
    // Default is true on fresh install, but respect user opt-out (startWithWindows=0) on upgrades/updates.
    PWSTR raw = nullptr;
    std::wstring settingsPath;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &raw)) && raw) {
        settingsPath = std::wstring(raw) + L"\\SwiftShot\\settings.json";
        CoTaskMemFree(raw);
    }
    if (settingsPath.empty()) {
        return true;
    }
    std::ifstream in(std::filesystem::path(settingsPath), std::ios::binary);
    if (!in.is_open()) {
        return true;
    }
    auto trimAscii = [](std::string s) {
        while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
        while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.erase(s.begin());
        return s;
    };
    std::string line;
    bool firstLine = true;
    while (std::getline(in, line)) {
        if (firstLine) {
            firstLine = false;
            if (line.size() >= 3
                && static_cast<unsigned char>(line[0]) == 0xEF
                && static_cast<unsigned char>(line[1]) == 0xBB
                && static_cast<unsigned char>(line[2]) == 0xBF) {
                line.erase(0, 3);
            }
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trimAscii(line.substr(0, eq));
        if (key == "startWithWindows") {
            const std::string val = trimAscii(line.substr(eq + 1));
            return (val == "1" || val == "true");
        }
    }
    return true;
}

bool IsReparsePoint(const std::wstring& path) {
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return (attrs != INVALID_FILE_ATTRIBUTES) && ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0);
}

bool HasCmdMetaChars(const std::wstring& s) {
    for (wchar_t ch : s) {
        if (ch < 0x20 || ch == L'"' || ch == L'%' || ch == L'&' || ch == L'|'
            || ch == L'<' || ch == L'>' || ch == L'^' || ch == L'(' || ch == L')' || ch == L'!') {
            return true;
        }
    }
    return false;
}

std::wstring GetSystemCmdExePath() {
    wchar_t sysDir[MAX_PATH]{};
    const UINT len = GetSystemDirectoryW(sysDir, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return {};
    }
    return std::wstring(sysDir, len) + L"\\cmd.exe";
}

std::wstring FormatWin32Error(DWORD err) {
    wchar_t* msg = nullptr;
    const DWORD n = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, err, 0, reinterpret_cast<LPWSTR>(&msg), 0, nullptr);
    std::wstring out = (n > 0 && msg) ? std::wstring(msg, n) : (L"Error " + std::to_wstring(err));
    if (msg) LocalFree(msg);
    while (!out.empty() && (out.back() == L'\r' || out.back() == L'\n' || out.back() == L' ')) {
        out.pop_back();
    }
    return out;
}

bool RetryIo(const std::function<bool()>& fn, int maxAttempts = 5, DWORD baseDelayMs = 180) {
    for (int i = 1; i <= maxAttempts; ++i) {
        if (fn()) return true;
        if (i < maxAttempts) {
            Sleep(baseDelayMs * static_cast<DWORD>(i));
        }
    }
    return false;
}

void StopRunningSwiftShot() {
    const DWORD selfPid = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        return;
    }

    std::vector<DWORD> pids;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID != selfPid && _wcsicmp(pe.szExeFile, kAppExeName) == 0) {
                pids.push_back(pe.th32ProcessID);
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);

    // Send graceful WM_CLOSE first so SwiftShot removes its tray icon cleanly.
    for (DWORD pid : pids) {
        struct EnumCtx { DWORD targetPid; };
        EnumCtx ctx{pid};
        EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<EnumCtx*>(lp);
            DWORD winPid = 0;
            GetWindowThreadProcessId(hwnd, &winPid);
            if (winPid == c->targetPid) {
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&ctx));
    }

    for (DWORD pid : pids) {
        HANDLE proc = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
        if (proc) {
            if (WaitForSingleObject(proc, 1500) == WAIT_TIMEOUT) {
                TerminateProcess(proc, 0);
                WaitForSingleObject(proc, 2000);
            }
            CloseHandle(proc);
        }
    }
}

bool ExtractEmbeddedPayload(const std::wstring& destPath, std::wstring& outError) {
    HMODULE mod = GetModuleHandleW(nullptr);
    HRSRC res = FindResourceW(mod, MAKEINTRESOURCEW(IDR_PAYLOAD), RT_RCDATA);
    if (!res) {
        outError = L"Embedded payload resource missing.";
        return false;
    }
    const DWORD totalSize = SizeofResource(mod, res);
    HGLOBAL loaded = LoadResource(mod, res);
    const auto* rawData = loaded ? static_cast<const uint8_t*>(LockResource(loaded)) : nullptr;
    if (!rawData || totalSize <= sizeof(uint64_t)) {
        outError = L"Embedded payload resource is empty.";
        return false;
    }

    uint64_t expectedRawLen = 0;
    memcpy(&expectedRawLen, rawData, sizeof(expectedRawLen));
    constexpr uint64_t kMaxPayloadBytes = 64ULL * 1024 * 1024;
    if (expectedRawLen == 0 || expectedRawLen > kMaxPayloadBytes) {
        outError = L"Embedded payload size is invalid.";
        return false;
    }
    const uint8_t* compPtr = rawData + sizeof(uint64_t);
    const size_t compLen = totalSize - sizeof(uint64_t);

    struct DecompGuard {
        DECOMPRESSOR_HANDLE handle = nullptr;
        ~DecompGuard() { if (handle) CloseDecompressor(handle); }
    };
    DecompGuard decomp;
    if (!CreateDecompressor(COMPRESS_ALGORITHM_MSZIP, nullptr, &decomp.handle)) {
        outError = FormatWin32Error(GetLastError());
        return false;
    }

    std::vector<uint8_t> output;
    try {
        output.resize(static_cast<size_t>(expectedRawLen));
    } catch (...) {
        outError = L"Insufficient memory to extract payload.";
        return false;
    }

    SIZE_T outBytes = 0;
    const BOOL ok = Decompress(
        decomp.handle,
        const_cast<uint8_t*>(compPtr),
        compLen,
        output.data(),
        output.size(),
        &outBytes);
    const DWORD decompErr = ok ? 0 : GetLastError();

    if (!ok) {
        outError = FormatWin32Error(decompErr);
        return false;
    }
    if (outBytes != expectedRawLen) {
        outError = L"Embedded payload size mismatch.";
        return false;
    }

    bool wroteOk = false;
    {
        std::ofstream out(std::filesystem::path(destPath), std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            outError = L"Cannot write temporary executable.";
            return false;
        }
        out.write(reinterpret_cast<const char*>(output.data()), static_cast<std::streamsize>(outBytes));
        out.flush();
        wroteOk = out.good();
    }
    if (!wroteOk) {
        std::error_code rmEc;
        std::filesystem::remove(std::filesystem::path(destPath), rmEc);
        outError = L"Disk write failed.";
        return false;
    }
    return true;
}

void TryCreateShortcut(const std::wstring& lnkPath, const std::wstring& targetExe, const std::wstring& workDir) {
    if (lnkPath.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(lnkPath).parent_path(), ec);

    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IShellLinkW* link = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) && link) {
        link->SetPath(targetExe.c_str());
        link->SetWorkingDirectory(workDir.c_str());
        link->SetIconLocation(targetExe.c_str(), 0);
        link->SetDescription(L"SwiftShot — Offline Screenshot Tool");

        IPersistFile* pf = nullptr;
        if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&pf))) && pf) {
            pf->Save(lnkPath.c_str(), TRUE);
            pf->Release();
        }
        link->Release();
    }
    if (SUCCEEDED(coHr)) {
        CoUninitialize();
    }
}

std::wstring GetStartMenuShortcutPath() {
    PWSTR raw = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Programs, 0, nullptr, &raw)) && raw) {
        std::wstring p = std::wstring(raw) + L"\\" + kShortcutName;
        CoTaskMemFree(raw);
        return p;
    }
    return {};
}

std::wstring GetDesktopShortcutPath() {
    PWSTR raw = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &raw)) && raw) {
        std::wstring p = std::wstring(raw) + L"\\" + kShortcutName;
        CoTaskMemFree(raw);
        return p;
    }
    return {};
}

void RegisterUninstall(
    const std::wstring& installDir,
    const std::wstring& exePath,
    const std::wstring& uninstallerPath,
    bool hasUninstaller) {
    if (!hasUninstaller) return;

    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kUninstallKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS || !key) {
        return;
    }
    auto setStr = [&](const wchar_t* name, const std::wstring& val) {
        const DWORD bytes = static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t));
        RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(val.c_str()), bytes);
    };
    auto setDword = [&](const wchar_t* name, DWORD val) {
        RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&val), sizeof(val));
    };

    setStr(L"DisplayName", L"SwiftShot");
    setStr(L"DisplayVersion", SWIFTSHOT_VERSION_WIDE);
    setStr(L"Publisher", L"SwiftShot");
    setStr(L"InstallLocation", installDir);
    setStr(L"DisplayIcon", exePath);
    setStr(L"UninstallString", L"\"" + uninstallerPath + L"\" --uninstall");
    setDword(L"NoModify", 1);
    setDword(L"NoRepair", 1);
    RegCloseKey(key);
}

bool IsSafeCanonicalInstallDir(const std::wstring& dir) {
    if (dir.empty() || IsReparsePoint(dir)) {
        return false;
    }
    std::error_code ec1, ec2;
    const auto canonDir = std::filesystem::weakly_canonical(std::filesystem::path(dir), ec1);
    const auto canonDefault = std::filesystem::weakly_canonical(
        std::filesystem::path(InstallEngine::DefaultInstallDirectory()), ec2);
    if (ec1 || ec2 || canonDir.empty() || canonDefault.empty()) {
        return false;
    }
    return _wcsicmp(canonDir.c_str(), canonDefault.c_str()) == 0;
}

std::wstring ResolveInstalledDir() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kUninstallKey, 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS && key) {
        DWORD type = 0;
        DWORD size = 0;
        if (RegQueryValueExW(key, L"InstallLocation", nullptr, &type, nullptr, &size) == ERROR_SUCCESS
            && type == REG_SZ && size > sizeof(wchar_t) && size < 65536) {
            std::wstring buf(size / sizeof(wchar_t), L'\0');
            if (RegQueryValueExW(key, L"InstallLocation", nullptr, &type, reinterpret_cast<LPBYTE>(buf.data()), &size) == ERROR_SUCCESS) {
                while (!buf.empty() && buf.back() == L'\0') buf.pop_back();
                if (IsSafeCanonicalInstallDir(buf)) {
                    RegCloseKey(key);
                    return InstallEngine::DefaultInstallDirectory();
                }
            }
        }
        RegCloseKey(key);
    }
    return InstallEngine::DefaultInstallDirectory();
}

} // namespace

std::wstring InstallEngine::DefaultInstallDirectory() {
    PWSTR raw = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &raw)) && raw) {
        std::wstring path = std::wstring(raw) + L"\\Programs\\SwiftShot";
        CoTaskMemFree(raw);
        return path;
    }
    wchar_t envBuf[MAX_PATH]{};
    const DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", envBuf, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        return std::wstring(envBuf, len) + L"\\Programs\\SwiftShot";
    }
    return L"C:\\Programs\\SwiftShot";
}

InstallResult InstallEngine::Install(const ProgressFn& progress) {
    InstallResult result;
    const std::wstring targetDir = DefaultInstallDirectory();
    const std::wstring exePath = targetDir + L"\\" + kAppExeName;
    const std::wstring tmpPath = exePath + L".tmp";
    const std::wstring uninstallerPath = targetDir + L"\\" + kUninstallExeName;

    if (progress) progress(10, L"إغلاق أي نسخة سابقة...");
    StopRunningSwiftShot();

    std::error_code ec;
    std::filesystem::create_directories(targetDir, ec);
    if (ec) {
        result.stepLabel = L"إنشاء مجلد التثبيت";
        result.errorDetail = L"CreateDirectory failed: " + std::to_wstring(ec.value());
        return result;
    }

    if (progress) progress(35, L"استخراج ملفات SwiftShot...");
    std::wstring err;
    if (!ExtractEmbeddedPayload(tmpPath, err)) {
        result.stepLabel = L"استخراج ملفات البرنامج";
        result.errorDetail = err;
        return result;
    }

    const bool moved = RetryIo([&]() {
        return MoveFileExW(tmpPath.c_str(), exePath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
    });
    if (!moved) {
        result.stepLabel = L"استبدال ملف البرنامج";
        result.errorDetail = FormatWin32Error(GetLastError());
        std::filesystem::remove(tmpPath, ec);
        return result;
    }

    if (progress) progress(70, L"تجهيز أداة الإزالة...");
    bool hasUninstaller = false;
    const std::wstring selfPath = GetCurrentExePath();
    if (!selfPath.empty()) {
        if (_wcsicmp(selfPath.c_str(), uninstallerPath.c_str()) == 0) {
            hasUninstaller = true;
        } else {
            hasUninstaller = RetryIo([&]() {
                return CopyFileW(selfPath.c_str(), uninstallerPath.c_str(), FALSE) != FALSE;
            }, 3, 150);
        }
    }

    if (progress) progress(85, L"إنشاء الاختصار...");
    TryCreateShortcut(GetStartMenuShortcutPath(), exePath, targetDir);

    if (progress) progress(94, L"تسجيل البرنامج في ويندوز...");
    RegisterUninstall(targetDir, exePath, uninstallerPath, hasUninstaller);

    // Enable start with Windows by default on fresh installs, respecting existing user opt-out on upgrades.
    if (ShouldEnableStartWithWindows()) {
        HKEY runKey = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &runKey, nullptr) == ERROR_SUCCESS && runKey) {
            const std::wstring quoted = L"\"" + exePath + L"\"";
            const DWORD bytes = static_cast<DWORD>((quoted.size() + 1) * sizeof(wchar_t));
            RegSetValueExW(runKey, kRunValueName, 0, REG_SZ, reinterpret_cast<const BYTE*>(quoted.c_str()), bytes);
            RegCloseKey(runKey);
        }
    }

    if (progress) progress(100, L"اكتمل التثبيت!");
    result.success = true;
    result.installedExePath = exePath;
    return result;
}

InstallResult InstallEngine::Uninstall(const ProgressFn& progress) {
    InstallResult result;
    const std::wstring installDir = ResolveInstalledDir();

    if (progress) progress(20, L"إغلاق SwiftShot...");
    StopRunningSwiftShot();

    if (progress) progress(45, L"حذف الاختصارات...");
    std::error_code ec;
    const std::wstring startLnk = GetStartMenuShortcutPath();
    if (!startLnk.empty()) std::filesystem::remove(startLnk, ec);
    const std::wstring deskLnk = GetDesktopShortcutPath();
    if (!deskLnk.empty()) std::filesystem::remove(deskLnk, ec);

    if (progress) progress(65, L"تنظيف السجل...");
    HKEY runKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &runKey) == ERROR_SUCCESS && runKey) {
        RegDeleteValueW(runKey, kRunValueName);
        RegCloseKey(runKey);
    }
    RegDeleteTreeW(HKEY_CURRENT_USER, kUninstallKey);

    if (progress) progress(85, L"حذف الملفات...");
    if (IsSafeCanonicalInstallDir(installDir)) {
        const std::wstring appPath = installDir + L"\\" + kAppExeName;
        const std::wstring uninstPath = installDir + L"\\" + kUninstallExeName;
        std::filesystem::remove(std::filesystem::path(appPath), ec);

        // Self-cleanup: use pinned System32\cmd.exe only when path has zero cmd metacharacters;
        // otherwise schedule safe delayed cleanup on reboot.
        const std::wstring cmdExe = GetSystemCmdExePath();
        if (!cmdExe.empty() && !HasCmdMetaChars(installDir)) {
            std::wstring cmdLine = L"\"" + cmdExe + L"\" /d /v:off /c for /l %i in (1,1,15) do (rmdir /s /q \""
                + installDir + L"\" 2>nul & if not exist \"" + installDir + L"\" exit /b 0 & ping -n 2 127.0.0.1 >nul)";
            STARTUPINFOW si{};
            si.cb = sizeof(si);
            si.dwFlags = STARTF_USESHOWWINDOW;
            si.wShowWindow = SW_HIDE;
            PROCESS_INFORMATION pi{};
            if (CreateProcessW(cmdExe.c_str(), cmdLine.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
            }
        } else {
            MoveFileExW(uninstPath.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
            MoveFileExW(installDir.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
        }
    }

    if (progress) progress(100, L"أُزيل SwiftShot بنجاح.");
    result.success = true;
    return result;
}

bool InstallEngine::LaunchInstalledApp(const std::wstring& exePath) {
    if (exePath.empty()) return false;
    const std::wstring workDir = std::filesystem::path(exePath).parent_path().wstring();
    std::wstring cmdLine = L"\"" + exePath + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(
            exePath.c_str(),
            cmdLine.data(),
            nullptr,
            nullptr,
            FALSE,
            0,
            nullptr,
            workDir.empty() ? nullptr : workDir.c_str(),
            &si,
            &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

} // namespace swiftshot::installer
