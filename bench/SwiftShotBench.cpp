#include "core/Annotations.hpp"
#include "core/Geometry.hpp"
#include "core/Imaging.hpp"
#include "core/Settings.hpp"
#include "core/UpdateManifest.hpp"
#include "app/ImageExportService.hpp"
#include "app/UpdateService.hpp"

#include <Windows.h>
#include <TlHelp32.h>
#include <bcrypt.h>
#include <compressapi.h>
#include <d2d1.h>
#include <dwrite.h>
#include <malloc.h>
#include <psapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <new>
#include <numeric>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;
using namespace swiftshot;

// ============================================================================
// Global allocation tracker (atomic counters)
// ============================================================================
namespace {

std::atomic<uint64_t> g_allocCount{0};
std::atomic<uint64_t> g_allocBytes{0};
std::atomic<int64_t> g_liveBytes{0};
std::atomic<int64_t> g_peakBytes{0};

void RecordAlloc(size_t n) noexcept {
    g_allocCount.fetch_add(1, std::memory_order_relaxed);
    g_allocBytes.fetch_add(static_cast<uint64_t>(n), std::memory_order_relaxed);
    const int64_t live = g_liveBytes.fetch_add(static_cast<int64_t>(n), std::memory_order_relaxed) + static_cast<int64_t>(n);
    int64_t peak = g_peakBytes.load(std::memory_order_relaxed);
    while (live > peak && !g_peakBytes.compare_exchange_weak(peak, live, std::memory_order_relaxed)) {
    }
}

void RecordFree(size_t n) noexcept {
    g_liveBytes.fetch_sub(static_cast<int64_t>(n), std::memory_order_relaxed);
}

void ResetAllocStats() noexcept {
    g_allocCount.store(0, std::memory_order_relaxed);
    g_allocBytes.store(0, std::memory_order_relaxed);
    g_liveBytes.store(0, std::memory_order_relaxed);
    g_peakBytes.store(0, std::memory_order_relaxed);
}

struct AllocSnapshot {
    uint64_t count = 0;
    uint64_t totalBytes = 0;
    int64_t peakBytes = 0;
};

AllocSnapshot ReadAllocStats() noexcept {
    return {
        g_allocCount.load(std::memory_order_relaxed),
        g_allocBytes.load(std::memory_order_relaxed),
        g_peakBytes.load(std::memory_order_relaxed),
    };
}

} // namespace

void* operator new(size_t size) {
    const size_t n = size == 0 ? 1 : size;
    void* p = std::malloc(n);
    if (!p) throw std::bad_alloc();
    RecordAlloc(_msize(p));
    return p;
}

void* operator new[](size_t size) {
    return ::operator new(size);
}

void* operator new(size_t size, const std::nothrow_t&) noexcept {
    const size_t n = size == 0 ? 1 : size;
    void* p = std::malloc(n);
    if (p) RecordAlloc(_msize(p));
    return p;
}

void* operator new[](size_t size, const std::nothrow_t& nt) noexcept {
    return ::operator new(size, nt);
}

void operator delete(void* p) noexcept {
    if (!p) return;
    RecordFree(_msize(p));
    std::free(p);
}

void operator delete[](void* p) noexcept {
    ::operator delete(p);
}

void operator delete(void* p, size_t) noexcept {
    ::operator delete(p);
}

void operator delete[](void* p, size_t) noexcept {
    ::operator delete(p);
}

void* operator new(size_t size, std::align_val_t al) {
    const size_t align = static_cast<size_t>(al);
    const size_t n = size == 0 ? 1 : size;
    void* p = _aligned_malloc(n, align);
    if (!p) throw std::bad_alloc();
    RecordAlloc(_aligned_msize(p, align, 0));
    return p;
}

void* operator new[](size_t size, std::align_val_t al) {
    return ::operator new(size, al);
}

void operator delete(void* p, std::align_val_t al) noexcept {
    if (!p) return;
    RecordFree(_aligned_msize(p, static_cast<size_t>(al), 0));
    _aligned_free(p);
}

void operator delete[](void* p, std::align_val_t al) noexcept {
    ::operator delete(p, al);
}

void operator delete(void* p, size_t, std::align_val_t al) noexcept {
    ::operator delete(p, al);
}

void operator delete[](void* p, size_t, std::align_val_t al) noexcept {
    ::operator delete(p, al);
}

// ============================================================================
// Timing & Memory helpers
// ============================================================================
namespace {

double g_qpcFreqInvMs = 0.0;

void InitTimer() {
    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    g_qpcFreqInvMs = 1000.0 / static_cast<double>(freq.QuadPart);
}

int64_t NowQpc() noexcept {
    LARGE_INTEGER t{};
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

double ElapsedMs(int64_t start, int64_t end) noexcept {
    return static_cast<double>(end - start) * g_qpcFreqInvMs;
}

size_t GetWorkingSetBytes() {
    PROCESS_MEMORY_COUNTERS pmc{};
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        return pmc.WorkingSetSize;
    }
    return 0;
}

double Median(std::vector<double> v) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    const size_t n = v.size();
    return (n % 2 == 1) ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

volatile uint64_t g_sink = 0;

void Consume(uint64_t v) noexcept {
    g_sink = g_sink + v;
}

void FillRealisticPixels(PixelBuffer& buf) {
    const int w = buf.width;
    const int h = buf.height;
    uint32_t state = 0x12345678u;
    for (int y = 0; y < h; ++y) {
        uint8_t* row = buf.pixels.data() + static_cast<size_t>(y) * static_cast<size_t>(buf.stride);
        for (int x = 0; x < w; ++x) {
            state = state * 1664525u + 1013904223u;
            const uint8_t noise = static_cast<uint8_t>((state >> 24) & 0x1F);
            row[x * 4 + 0] = static_cast<uint8_t>(((x * 255) / std::max(1, w) + noise) & 0xFF);
            row[x * 4 + 1] = static_cast<uint8_t>(((y * 255) / std::max(1, h) + noise) & 0xFF);
            row[x * 4 + 2] = static_cast<uint8_t>((((x ^ y) & 0xFF) + noise) & 0xFF);
            row[x * 4 + 3] = 0xFF;
        }
    }
}

std::string MakeReleaseJson(int assetCount) {
    std::string json;
    json.reserve(static_cast<size_t>(assetCount) * 1600 + 8192);
    json += "{\n";
    json += "  \"url\": \"https://api.github.com/repos/2-sa/SwiftShot/releases/12345678\",\n";
    json += "  \"html_url\": \"https://github.com/2-sa/SwiftShot/releases/tag/v1.1.15\",\n";
    json += "  \"id\": 12345678,\n";
    json += "  \"tag_name\": \"v1.1.15\",\n";
    json += "  \"target_commitish\": \"main\",\n";
    json += "  \"name\": \"SwiftShot v1.1.15\",\n";
    json += "  \"draft\": false,\n";
    json += "  \"prerelease\": false,\n";
    json += "  \"body\": \"";
    for (int i = 0; i < 60; ++i) {
        json += "Release notes line " + std::to_string(i) + " with performance improvements and fixes.\\n";
    }
    json += "\",\n";
    json += "  \"assets\": [\n";
    for (int i = 0; i < assetCount; ++i) {
        if (i > 0) json += ",\n";
        const std::string assetName = (i == assetCount - 2)
            ? "SwiftShot-Setup.exe"
            : (i == assetCount - 1)
                ? "SHA256SUMS.txt"
                : ("asset-" + std::to_string(i) + "-windows-x64.bin");
        json += "    {\n";
        json += "      \"url\": \"https://api.github.com/repos/2-sa/SwiftShot/releases/assets/" + std::to_string(10000 + i) + "\",\n";
        json += "      \"id\": " + std::to_string(10000 + i) + ",\n";
        json += "      \"node_id\": \"RA_kwDOABCDEF1234567890" + std::to_string(i) + "\",\n";
        json += "      \"name\": \"" + assetName + "\",\n";
        json += "      \"label\": \"\",\n";
        json += "      \"uploader\": {\n";
        json += "        \"login\": \"github-actions[bot]\",\n";
        json += "        \"id\": 41898282,\n";
        json += "        \"node_id\": \"MDM6Qm90NDE4OTgyODI=\",\n";
        json += "        \"avatar_url\": \"https://avatars.githubusercontent.com/in/15368?v=4\",\n";
        json += "        \"gravatar_id\": \"\",\n";
        json += "        \"url\": \"https://api.github.com/users/github-actions%5Bbot%5D\",\n";
        json += "        \"html_url\": \"https://github.com/apps/github-actions\",\n";
        json += "        \"followers_url\": \"https://api.github.com/users/github-actions%5Bbot%5D/followers\",\n";
        json += "        \"following_url\": \"https://api.github.com/users/github-actions%5Bbot%5D/following{/other_user}\",\n";
        json += "        \"gists_url\": \"https://api.github.com/users/github-actions%5Bbot%5D/gists{/gist_id}\",\n";
        json += "        \"starred_url\": \"https://api.github.com/users/github-actions%5Bbot%5D/starred{/owner}{/repo}\",\n";
        json += "        \"subscriptions_url\": \"https://api.github.com/users/github-actions%5Bbot%5D/subscriptions\",\n";
        json += "        \"organizations_url\": \"https://api.github.com/users/github-actions%5Bbot%5D/orgs\",\n";
        json += "        \"repos_url\": \"https://api.github.com/users/github-actions%5Bbot%5D/repos\",\n";
        json += "        \"type\": \"Bot\",\n";
        json += "        \"site_admin\": false\n";
        json += "      },\n";
        json += "      \"content_type\": \"application/octet-stream\",\n";
        json += "      \"state\": \"uploaded\",\n";
        json += "      \"size\": " + std::to_string(280000 + i * 17) + ",\n";
        json += "      \"download_count\": " + std::to_string(42 + i) + ",\n";
        json += "      \"created_at\": \"2026-01-01T00:00:00Z\",\n";
        json += "      \"updated_at\": \"2026-01-01T00:00:00Z\",\n";
        json += "      \"browser_download_url\": \"https://github.com/2-sa/SwiftShot/releases/download/v1.1.15/" + assetName + "\"\n";
        json += "    }";
    }
    json += "\n  ]\n}\n";
    return json;
}

std::string MakeAdversarialJson(const char* elem, size_t targetBytes) {
    std::string s;
    s.reserve(targetBytes + 16);
    s.push_back('[');
    const size_t elemLen = std::strlen(elem);
    bool first = true;
    while (s.size() + elemLen + 2 < targetBytes) {
        if (!first) s.push_back(',');
        first = false;
        s.append(elem, elemLen);
    }
    s.push_back(']');
    return s;
}

std::string ComputeSha256HexLocal(const std::wstring& filePath) {
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return {};
    DWORD objLen = 0, cbData = 0, hashLen = 0;
    BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objLen), sizeof(objLen), &cbData, 0);
    BCryptGetProperty(hAlg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashLen), sizeof(hashLen), &cbData, 0);
    std::vector<UCHAR> hashObj(objLen);
    std::vector<UCHAR> digest(hashLen);
    if (BCryptCreateHash(hAlg, &hHash, hashObj.data(), objLen, nullptr, 0, 0) != 0) {
        BCryptCloseAlgorithmProvider(hAlg, 0);
        return {};
    }
    std::ifstream in(std::filesystem::path(filePath), std::ios::binary);
    std::vector<char> buf(64 * 1024);
    while (in) {
        in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        const std::streamsize n = in.gcount();
        if (n > 0) {
            BCryptHashData(hHash, reinterpret_cast<PUCHAR>(buf.data()), static_cast<ULONG>(n), 0);
        }
    }
    BCryptFinishHash(hHash, digest.data(), hashLen, 0);
    BCryptDestroyHash(hHash);
    BCryptCloseAlgorithmProvider(hAlg, 0);
    static constexpr char kHex[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(hashLen * 2);
    for (UCHAR b : digest) {
        hex.push_back(kHex[(b >> 4) & 0xF]);
        hex.push_back(kHex[b & 0xF]);
    }
    return hex;
}

// ============================================================================
// Benchmark 9: Tray D2D/DWrite cold init vs GDI DrawTextW DIB (168x171)
// Run FIRST while D2D/DWrite are cold!
// ============================================================================
void Bench9_TrayColdInit() {
    std::cout << "\n=== [9] Tray D2D/DWrite Cold Init vs GDI DrawTextW DIB (168x171) ===\n";
    constexpr int W = 168;
    constexpr int H = 171;
    const std::array<const wchar_t*, 5> labels = {
        L"التقاط شاشة",
        L"الإعدادات...",
        L"التحقق من التحديثات",
        L"حول البرنامج",
        L"خروج",
    };

    // (A) GDI DIB + DrawTextW(DT_RTLREADING)
    const size_t wsBeforeGdi = GetWorkingSetBytes();
    const int64_t t0Gdi = NowQpc();
    {
        HDC screenDc = GetDC(nullptr);
        HDC memDc = CreateCompatibleDC(screenDc);
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = W;
        bmi.bmiHeader.biHeight = -H;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HBITMAP dib = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        HGDIOBJ oldBmp = SelectObject(memDc, dib);
        HFONT font = CreateFontW(-17, 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        HGDIOBJ oldFont = SelectObject(memDc, font);
        SetBkMode(memDc, TRANSPARENT);
        SetTextColor(memDc, RGB(240, 242, 245));
        RECT bg{0, 0, W, H};
        HBRUSH bgBrush = CreateSolidBrush(RGB(28, 30, 36));
        FillRect(memDc, &bg, bgBrush);
        DeleteObject(bgBrush);
        for (int i = 0; i < 5; ++i) {
            RECT rc{10, 6 + i * 30, W - 10, 6 + (i + 1) * 30};
            DrawTextW(memDc, labels[i], -1, &rc, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_RTLREADING);
        }
        GdiFlush();
        if (bits) Consume(static_cast<uint8_t*>(bits)[0]);
        SelectObject(memDc, oldFont);
        SelectObject(memDc, oldBmp);
        DeleteObject(font);
        DeleteObject(dib);
        DeleteDC(memDc);
        ReleaseDC(nullptr, screenDc);
    }
    const int64_t t1Gdi = NowQpc();
    const size_t wsAfterGdi = GetWorkingSetBytes();
    const double gdiMs = ElapsedMs(t0Gdi, t1Gdi);
    const double gdiWsKb = (wsAfterGdi > wsBeforeGdi) ? static_cast<double>(wsAfterGdi - wsBeforeGdi) / 1024.0 : 0.0;

    // (B) Cold D2D1CreateFactory + DWriteCreateFactory + CreateTextFormat + CreateWicBitmapRenderTarget
    const size_t wsBeforeD2d = GetWorkingSetBytes();
    const int64_t t0D2d = NowQpc();
    {
        ComPtr<ID2D1Factory> d2d;
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf());
        ComPtr<IDWriteFactory> dwrite;
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(dwrite.GetAddressOf()));
        ComPtr<IDWriteTextFormat> textFmt;
        if (dwrite) {
            dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM,
                                     DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                     12.5f, L"ar-SA", &textFmt);
            if (textFmt) {
                textFmt->SetReadingDirection(DWRITE_READING_DIRECTION_RIGHT_TO_LEFT);
                textFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                textFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
        }
        ComPtr<IWICImagingFactory> wic;
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
        ComPtr<IWICBitmap> wicBmp;
        if (wic) {
            wic->CreateBitmap(W, H, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &wicBmp);
        }
        ComPtr<ID2D1RenderTarget> rt;
        if (d2d && wicBmp) {
            D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
                D2D1_RENDER_TARGET_TYPE_SOFTWARE,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            d2d->CreateWicBitmapRenderTarget(wicBmp.Get(), props, &rt);
        }
        if (rt && textFmt) {
            ComPtr<ID2D1SolidColorBrush> brush;
            rt->CreateSolidColorBrush(D2D1::ColorF(0.94f, 0.95f, 0.96f, 1.0f), &brush);
            rt->BeginDraw();
            rt->Clear(D2D1::ColorF(0.11f, 0.12f, 0.14f, 1.0f));
            for (int i = 0; i < 5; ++i) {
                const D2D1_RECT_F rc = D2D1::RectF(10.0f, 6.0f + i * 30.0f, static_cast<float>(W - 10), 6.0f + (i + 1) * 30.0f);
                rt->DrawTextW(labels[i], static_cast<UINT32>(wcslen(labels[i])), textFmt.Get(), rc, brush.Get());
            }
            rt->EndDraw();
        }
    }
    const int64_t t1D2d = NowQpc();
    const size_t wsAfterD2d = GetWorkingSetBytes();
    const double d2dMs = ElapsedMs(t0D2d, t1D2d);
    const double d2dWsKb = (wsAfterD2d > wsBeforeD2d) ? static_cast<double>(wsAfterD2d - wsBeforeD2d) / 1024.0 : 0.0;

    std::cout << std::fixed << std::setprecision(3)
              << "  GDI DrawTextW DIB (168x171):       " << gdiMs << " ms | WorkingSet delta: " << std::setprecision(1) << gdiWsKb << " KB\n"
              << std::setprecision(3)
              << "  D2D+DWrite Cold Init (168x171):    " << d2dMs << " ms | WorkingSet delta: " << std::setprecision(1) << d2dWsKb << " KB\n";
}

// ============================================================================
// Benchmark 1: UpdateManifest (GitHubReleaseParser::TryParseLatestRelease)
// ============================================================================
void Bench1_UpdateManifest() {
    std::cout << "\n=== [1] UpdateManifest (GitHubReleaseParser::TryParseLatestRelease) ===\n";

    const std::string typicalJson = MakeReleaseJson(10);
    const std::string hugeJson = MakeReleaseJson(500);
    const std::string advObjs = MakeAdversarialJson("{}", 1900000);
    const std::string advNums = MakeAdversarialJson("0", 1900000);

    auto runCase = [](const char* label, const std::string& json, int iters, bool expectOk) {
        std::vector<double> times;
        times.reserve(static_cast<size_t>(iters));
        AllocSnapshot lastAlloc{};
        bool okAny = false;
        for (int i = 0; i < iters; ++i) {
            ResetAllocStats();
            UpdateReleaseInfo out;
            const int64_t t0 = NowQpc();
            const bool ok = GitHubReleaseParser::TryParseLatestRelease(json, out);
            const int64_t t1 = NowQpc();
            lastAlloc = ReadAllocStats();
            times.push_back(ElapsedMs(t0, t1));
            okAny = ok;
            Consume(out.assets.size());
        }
        std::cout << std::fixed << std::setprecision(3)
                  << "  " << std::left << std::setw(32) << label
                  << " size=" << std::setw(8) << std::setprecision(1) << (static_cast<double>(json.size()) / 1024.0) << " KB"
                  << " | ok=" << (okAny ? 1 : 0) << " (exp=" << (expectOk ? 1 : 0) << ")"
                  << " | median=" << std::setprecision(3) << Median(times) << " ms"
                  << " | allocs=" << lastAlloc.count
                  << " | totalAlloc=" << std::setprecision(1) << (static_cast<double>(lastAlloc.totalBytes) / 1024.0) << " KB"
                  << " | peakHeap=" << (static_cast<double>(lastAlloc.peakBytes) / 1024.0) << " KB\n";
    };

    runCase("Typical (10 assets)", typicalJson, 25, true);
    runCase("Huge release (500 assets)", hugeJson, 5, true);
    runCase("Adversarial [{},{}...]", advObjs, 3, false);
    runCase("Adversarial [0,0...]", advNums, 3, false);
}

// ============================================================================
// Benchmark 2: Imaging (PixelBuffer::Create, DeepCopy, Crop)
// ============================================================================
void Bench2_ImagingBuffers() {
    std::cout << "\n=== [2] Imaging (PixelBuffer::Create, DeepCopy, Crop) ===\n";
    struct Dim { const char* name; int w; int h; int iters; };
    const std::array<Dim, 4> dims = {{
        {"1920x1080 (1080p)", 1920, 1080, 15},
        {"3840x2160 (4K)", 3840, 2160, 10},
        {"7680x2160 (Dual-4K)", 7680, 2160, 7},
        {"4097x2161 (Odd)", 4097, 2161, 10},
    }};

    for (const auto& d : dims) {
        const double fullMb = static_cast<double>(static_cast<size_t>(d.w) * d.h * 4) / (1024.0 * 1024.0);
        PixelBuffer src = PixelBuffer::Create(d.w, d.h);
        FillRealisticPixels(src);
        const IntRect cropRect{d.w / 4, d.h / 4, d.w / 2, d.h / 2};
        const double cropMb = static_cast<double>(static_cast<size_t>(cropRect.width) * cropRect.height * 4) / (1024.0 * 1024.0);

        std::vector<double> tCreate, tCopy, tCrop;
        for (int i = 0; i < d.iters; ++i) {
            int64_t t0 = NowQpc();
            PixelBuffer b = PixelBuffer::Create(d.w, d.h);
            int64_t t1 = NowQpc();
            tCreate.push_back(ElapsedMs(t0, t1));
            Consume(b.pixels.empty() ? 0 : b.pixels[0]);

            t0 = NowQpc();
            PixelBuffer c = src.DeepCopy();
            t1 = NowQpc();
            tCopy.push_back(ElapsedMs(t0, t1));
            Consume(c.pixels.empty() ? 0 : c.pixels[0]);

            t0 = NowQpc();
            PixelBuffer cr = src.Crop(cropRect);
            t1 = NowQpc();
            tCrop.push_back(ElapsedMs(t0, t1));
            Consume(cr.pixels.empty() ? 0 : cr.pixels[0]);
        }

        const double mCreate = Median(tCreate);
        const double mCopy = Median(tCopy);
        const double mCrop = Median(tCrop);
        std::cout << std::fixed << std::setprecision(2)
                  << "  " << std::left << std::setw(21) << d.name << " (" << std::setw(5) << fullMb << " MB) | "
                  << "Create: " << std::setw(6) << mCreate << " ms (" << std::setw(7) << (fullMb / (mCreate / 1000.0)) << " MB/s) | "
                  << "DeepCopy: " << std::setw(6) << mCopy << " ms (" << std::setw(7) << (fullMb / (mCopy / 1000.0)) << " MB/s) | "
                  << "Crop(50%): " << std::setw(6) << mCrop << " ms (" << std::setw(7) << (cropMb / (mCrop / 1000.0)) << " MB/s)\n";
    }
}

// ============================================================================
// Benchmark 3: Imaging (PixelateFilter::ApplyInPlace)
// ============================================================================
void Bench3_PixelateFilter() {
    std::cout << "\n=== [3] Imaging (PixelateFilter::ApplyInPlace) ===\n";
    struct Case { const char* name; int w; int h; int block; int iters; };
    const std::array<Case, 9> cases = {{
        {"200x100   (b=10)", 200, 100, 10, 50},
        {"1000x1000 (b=10)", 1000, 1000, 10, 15},
        {"1920x1080 (b=10)", 1920, 1080, 10, 11},
        {"3840x2160 (b=10)", 3840, 2160, 10, 7},
        {"7680x2160 (b=10)", 7680, 2160, 10, 5},
        {"4097x2161 (b=10)", 4097, 2161, 10, 7},
        {"1920x1080 (b=4) ", 1920, 1080, 4, 11},
        {"1920x1080 (b=20)", 1920, 1080, 20, 11},
        {"1920x1080 (b=40)", 1920, 1080, 40, 11},
    }};

    for (const auto& c : cases) {
        PixelBuffer buf = PixelBuffer::Create(c.w, c.h);
        FillRealisticPixels(buf);
        const IntRect full{0, 0, c.w, c.h};
        std::vector<double> times;
        for (int i = 0; i < c.iters; ++i) {
            const int64_t t0 = NowQpc();
            PixelateFilter::ApplyInPlace(buf, full, c.block);
            const int64_t t1 = NowQpc();
            times.push_back(ElapsedMs(t0, t1));
            Consume(buf.pixels[0]);
        }
        const double med = Median(times);
        const double mp = (static_cast<double>(c.w) * c.h) / 1e6;
        const double mps = mp / (med / 1000.0);
        std::cout << std::fixed << std::setprecision(3)
                  << "  " << c.name << " | median=" << std::setw(8) << med << " ms | "
                  << std::setprecision(1) << std::setw(8) << mps << " MP/s\n";
    }
}

// ============================================================================
// Benchmark 4: Annotations (ColorRgba::FromHsv, ToHsv, ToHex)
// ============================================================================
void Bench4_AnnotationsColor() {
    std::cout << "\n=== [4] Annotations (ColorRgba::FromHsv, ToHsv, ToHex) ===\n";

    // 4,096 FromHsv calls (1 Hue drag frame)
    {
        std::vector<double> times;
        for (int iter = 0; iter < 25; ++iter) {
            uint64_t acc = 0;
            const int64_t t0 = NowQpc();
            for (int i = 0; i < 4096; ++i) {
                const float h = static_cast<float>(i % 360);
                const float s = static_cast<float>(i & 63) / 63.0f;
                const float v = static_cast<float>((i >> 6) & 63) / 63.0f;
                const ColorRgba c = ColorRgba::FromHsv(h, s, v);
                acc += c.r + c.g + c.b;
            }
            const int64_t t1 = NowQpc();
            times.push_back(ElapsedMs(t0, t1));
            Consume(acc);
        }
        std::cout << std::fixed << std::setprecision(4)
                  << "  FromHsv (4,096 calls, 1 Hue frame): median=" << Median(times) << " ms\n";
    }

    // 1,000,000 calls: FromHsv
    {
        constexpr int N = 1000000;
        uint64_t acc = 0;
        const int64_t t0 = NowQpc();
        for (int i = 0; i < N; ++i) {
            const float h = static_cast<float>(i % 360);
            const float s = static_cast<float>(i & 255) * (1.0f / 255.0f);
            const float v = static_cast<float>((i >> 8) & 255) * (1.0f / 255.0f);
            const ColorRgba c = ColorRgba::FromHsv(h, s, v);
            acc += c.r + c.g + c.b;
        }
        const int64_t t1 = NowQpc();
        Consume(acc);
        const double ms = ElapsedMs(t0, t1);
        std::cout << std::fixed << std::setprecision(2)
                  << "  FromHsv (1,000,000 calls):          total=" << ms << " ms | " << (ms * 1e6 / N) << " ns/call\n";
    }

    // 1,000,000 calls: ToHsv
    {
        constexpr int N = 1000000;
        double acc = 0.0;
        const int64_t t0 = NowQpc();
        for (int i = 0; i < N; ++i) {
            const ColorRgba c{
                static_cast<uint8_t>(i & 0xFF),
                static_cast<uint8_t>((i >> 8) & 0xFF),
                static_cast<uint8_t>((i >> 16) & 0xFF),
                0xFF};
            const ColorHsv hsv = c.ToHsv();
            acc += hsv.h + hsv.s + hsv.v;
        }
        const int64_t t1 = NowQpc();
        Consume(static_cast<uint64_t>(acc));
        const double ms = ElapsedMs(t0, t1);
        std::cout << std::fixed << std::setprecision(2)
                  << "  ToHsv   (1,000,000 calls):          total=" << ms << " ms | " << (ms * 1e6 / N) << " ns/call\n";
    }

    // 1,000,000 calls: ToHex
    {
        constexpr int N = 1000000;
        uint64_t acc = 0;
        const int64_t t0 = NowQpc();
        for (int i = 0; i < N; ++i) {
            const ColorRgba c{
                static_cast<uint8_t>(i & 0xFF),
                static_cast<uint8_t>((i >> 8) & 0xFF),
                static_cast<uint8_t>((i >> 16) & 0xFF),
                0xFF};
            const std::string hex = c.ToHex();
            acc += static_cast<uint8_t>(hex[1]);
        }
        const int64_t t1 = NowQpc();
        Consume(acc);
        const double ms = ElapsedMs(t0, t1);
        std::cout << std::fixed << std::setprecision(2)
                  << "  ToHex   (1,000,000 calls):          total=" << ms << " ms | " << (ms * 1e6 / N) << " ns/call\n";
    }
}

// ============================================================================
// Benchmark 5: SettingsStore::Load & Save (50 iterations)
// ============================================================================
void Bench5_SettingsStore() {
    std::cout << "\n=== [5] SettingsStore::Load & Save (50 iterations) ===\n";
    const auto tmpFile = std::filesystem::temp_directory_path() / "swiftshot_bench_settings.json";
    SettingsStore store(tmpFile);
    AppSettings s = AppSettings::CreateDefault(L"C:\\Users\\Test\\Pictures\\SwiftShot");
    s.defaultColorHex = "#38BDF8";
    store.Save(s);

    std::vector<double> saveMs, loadMs;
    uint64_t saveAllocs = 0, loadAllocs = 0;
    for (int i = 0; i < 50; ++i) {
        ResetAllocStats();
        const int64_t t0 = NowQpc();
        const bool ok = store.Save(s);
        const int64_t t1 = NowQpc();
        saveAllocs = ReadAllocStats().count;
        saveMs.push_back(ElapsedMs(t0, t1));
        Consume(ok ? 1 : 0);

        ResetAllocStats();
        const int64_t t2 = NowQpc();
        const AppSettings loaded = store.Load();
        const int64_t t3 = NowQpc();
        loadAllocs = ReadAllocStats().count;
        loadMs.push_back(ElapsedMs(t2, t3));
        Consume(loaded.hotkeyVirtualKey);
    }

    std::error_code ec;
    std::filesystem::remove(tmpFile, ec);

    const double medSaveMs = Median(saveMs);
    const double medLoadMs = Median(loadMs);
    std::cout << std::fixed << std::setprecision(3)
              << "  SettingsStore::Save: median=" << medSaveMs << " ms (" << std::setprecision(1) << (medSaveMs * 1000.0) << " us) | allocs/call=" << saveAllocs << "\n"
              << std::setprecision(3)
              << "  SettingsStore::Load: median=" << medLoadMs << " ms (" << std::setprecision(1) << (medLoadMs * 1000.0) << " us) | allocs/call=" << loadAllocs << "\n";
}

// ============================================================================
// Benchmark 6: Direct2D Software (WARP / Old-Device simulation)
// ============================================================================
void Bench6_Direct2DSoftware() {
    std::cout << "\n=== [6] Direct2D Software (IWICBitmap + D2D1_RENDER_TARGET_TYPE_SOFTWARE) ===\n";

    ComPtr<ID2D1Factory> d2d;
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf());
    ComPtr<IWICImagingFactory> wic;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    if (!d2d || !wic) {
        std::cout << "  ERROR: Failed to create D2D1/WIC factory\n";
        return;
    }

    auto createSwTarget = [&](UINT w, UINT h, ComPtr<IWICBitmap>& outWic, ComPtr<ID2D1RenderTarget>& outRt) -> bool {
        if (FAILED(wic->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &outWic))) return false;
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        return SUCCEEDED(d2d->CreateWicBitmapRenderTarget(outWic.Get(), props, &outRt));
    };

    // (6a) Highlighter O(N^2) rebuild vs cached geometry (1920x1080 target)
    {
        ComPtr<IWICBitmap> wicBmp;
        ComPtr<ID2D1RenderTarget> rt;
        if (createSwTarget(1920, 1080, wicBmp, rt)) {
            ComPtr<ID2D1SolidColorBrush> brush;
            rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 0.92f, 0.23f, 0.35f), &brush);
            ComPtr<ID2D1StrokeStyle> strokeStyle;
            D2D1_STROKE_STYLE_PROPERTIES ssp = D2D1::StrokeStyleProperties(
                D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
            d2d->CreateStrokeStyle(ssp, nullptr, 0, &strokeStyle);

            for (int maxPts : {2048, 4096}) {
                std::vector<D2D1_POINT_2F> pts(static_cast<size_t>(maxPts));
                for (int i = 0; i < maxPts; ++i) {
                    pts[static_cast<size_t>(i)] = D2D1::Point2F(
                        50.0f + static_cast<float>(i % 1800),
                        100.0f + 400.0f * std::sin(static_cast<float>(i) * 0.02f) + 400.0f);
                }

                // O(N^2) rebuild+draw every step (step by 1 from 2..maxPts)
                const int64_t t0 = NowQpc();
                rt->BeginDraw();
                for (int n = 2; n <= maxPts; ++n) {
                    ComPtr<ID2D1PathGeometry> geo;
                    d2d->CreatePathGeometry(&geo);
                    ComPtr<ID2D1GeometrySink> sink;
                    geo->Open(&sink);
                    sink->BeginFigure(pts[0], D2D1_FIGURE_BEGIN_HOLLOW);
                    for (int k = 1; k < n; ++k) {
                        sink->AddLine(pts[static_cast<size_t>(k)]);
                    }
                    sink->EndFigure(D2D1_FIGURE_END_OPEN);
                    sink->Close();
                    rt->DrawGeometry(geo.Get(), brush.Get(), 18.0f, strokeStyle.Get());
                }
                rt->EndDraw();
                const int64_t t1 = NowQpc();

                // Cached geometry: build once (full path) + DrawGeometry once
                const int64_t t2 = NowQpc();
                ComPtr<ID2D1PathGeometry> cachedGeo;
                d2d->CreatePathGeometry(&cachedGeo);
                {
                    ComPtr<ID2D1GeometrySink> sink;
                    cachedGeo->Open(&sink);
                    sink->BeginFigure(pts[0], D2D1_FIGURE_BEGIN_HOLLOW);
                    sink->AddLines(pts.data() + 1, static_cast<UINT32>(maxPts - 1));
                    sink->EndFigure(D2D1_FIGURE_END_OPEN);
                    sink->Close();
                }
                rt->BeginDraw();
                rt->DrawGeometry(cachedGeo.Get(), brush.Get(), 18.0f, strokeStyle.Get());
                rt->EndDraw();
                const int64_t t3 = NowQpc();

                std::cout << std::fixed << std::setprecision(2)
                          << "  Highlighter (" << maxPts << " pts): O(N^2) rebuild+draw=" << ElapsedMs(t0, t1)
                          << " ms | Cached single build+draw=" << ElapsedMs(t2, t3) << " ms\n";
            }
        }
    }

    // (6b) Pen per-segment DrawLine (500 strokes x 200 pts = 100,000 DrawLine) vs 1 cached DrawBitmap
    {
        ComPtr<IWICBitmap> wicBmp;
        ComPtr<ID2D1RenderTarget> rt;
        if (createSwTarget(1920, 1080, wicBmp, rt)) {
            ComPtr<ID2D1SolidColorBrush> brush;
            rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 0.18f, 0.18f, 1.0f), &brush);

            std::vector<D2D1_POINT_2F> pts(200);
            for (int i = 0; i < 200; ++i) {
                pts[static_cast<size_t>(i)] = D2D1::Point2F(20.0f + i * 9.0f, 50.0f + (i % 10) * 3.0f);
            }

            const int64_t t0 = NowQpc();
            rt->BeginDraw();
            for (int s = 0; s < 500; ++s) {
                const float yOff = static_cast<float>(s % 900);
                for (int i = 1; i < 200; ++i) {
                    D2D1_POINT_2F p0{pts[static_cast<size_t>(i - 1)].x, pts[static_cast<size_t>(i - 1)].y + yOff};
                    D2D1_POINT_2F p1{pts[static_cast<size_t>(i)].x, pts[static_cast<size_t>(i)].y + yOff};
                    rt->DrawLine(p0, p1, brush.Get(), 3.0f);
                }
            }
            rt->EndDraw();
            const int64_t t1 = NowQpc();

            // Cached bitmap blit
            PixelBuffer cacheBuf = PixelBuffer::Create(1920, 1080);
            ComPtr<ID2D1Bitmap> cachedBmp;
            rt->CreateBitmap(D2D1::SizeU(1920, 1080), cacheBuf.pixels.data(), cacheBuf.stride,
                             D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)),
                             &cachedBmp);
            std::vector<double> blitMs;
            for (int iter = 0; iter < 15; ++iter) {
                const int64_t b0 = NowQpc();
                rt->BeginDraw();
                rt->DrawBitmap(cachedBmp.Get(), D2D1::RectF(0, 0, 1920, 1080));
                rt->EndDraw();
                const int64_t b1 = NowQpc();
                blitMs.push_back(ElapsedMs(b0, b1));
            }

            std::cout << std::fixed << std::setprecision(2)
                      << "  Pen 100,000 DrawLine/frame: " << ElapsedMs(t0, t1)
                      << " ms | 1 cached DrawBitmap (1080p): " << Median(blitMs) << " ms\n";
        }
    }

    // (6c) Full-screen Clear + DrawBitmap (3840x2160) vs 168x171 dirty rect (PushAxisAlignedClip)
    {
        ComPtr<IWICBitmap> wicBmp;
        ComPtr<ID2D1RenderTarget> rt;
        if (createSwTarget(3840, 2160, wicBmp, rt)) {
            PixelBuffer src4k = PixelBuffer::Create(3840, 2160);
            FillRealisticPixels(src4k);
            ComPtr<ID2D1Bitmap> bmp4k;
            rt->CreateBitmap(D2D1::SizeU(3840, 2160), src4k.pixels.data(), src4k.stride,
                             D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE)),
                             &bmp4k);

            std::vector<double> fullMs, clipMs;
            for (int i = 0; i < 9; ++i) {
                int64_t t0 = NowQpc();
                rt->BeginDraw();
                rt->Clear(D2D1::ColorF(0, 0, 0, 1));
                rt->DrawBitmap(bmp4k.Get(), D2D1::RectF(0, 0, 3840, 2160));
                rt->EndDraw();
                int64_t t1 = NowQpc();
                fullMs.push_back(ElapsedMs(t0, t1));

                t0 = NowQpc();
                rt->BeginDraw();
                const D2D1_RECT_F dirty = D2D1::RectF(100.0f, 100.0f, 268.0f, 271.0f);
                rt->PushAxisAlignedClip(dirty, D2D1_ANTIALIAS_MODE_ALIASED);
                rt->DrawBitmap(bmp4k.Get(), dirty, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR, dirty);
                rt->PopAxisAlignedClip();
                rt->EndDraw();
                t1 = NowQpc();
                clipMs.push_back(ElapsedMs(t0, t1));
            }
            std::cout << std::fixed << std::setprecision(3)
                      << "  4K Clear+DrawBitmap full: " << Median(fullMs)
                      << " ms | 168x171 dirty rect clip: " << Median(clipMs) << " ms\n";
        }
    }

    // (6d) Pixelate Commit/Undo: DeepCopy + full CreateBitmap (4K & Dual-4K) vs CopyFromMemory (200x100 patch) for K=1 and K=20
    {
        struct Sz { const char* name; UINT w; UINT h; };
        const std::array<Sz, 2> sizes = {{{"3840x2160 (4K)", 3840, 2160}, {"7680x2160 (Dual-4K)", 7680, 2160}}};
        for (const auto& sz : sizes) {
            ComPtr<IWICBitmap> wicBmp;
            ComPtr<ID2D1RenderTarget> rt;
            if (!createSwTarget(sz.w, sz.h, wicBmp, rt)) continue;

            PixelBuffer base = PixelBuffer::Create(static_cast<int>(sz.w), static_cast<int>(sz.h));
            FillRealisticPixels(base);
            ComPtr<ID2D1Bitmap> gpuBmp;
            rt->CreateBitmap(D2D1::SizeU(sz.w, sz.h), base.pixels.data(), base.stride,
                             D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE)),
                             &gpuBmp);

            PixelBuffer patch = PixelBuffer::Create(200, 100);
            FillRealisticPixels(patch);
            const D2D1_RECT_U dstRect = D2D1::RectU(100, 100, 300, 200);

            for (int K : {1, 20}) {
                // Full DeepCopy + CreateBitmap K times
                const int64_t t0 = NowQpc();
                for (int k = 0; k < K; ++k) {
                    PixelBuffer copy = base.DeepCopy();
                    ComPtr<ID2D1Bitmap> newBmp;
                    rt->CreateBitmap(D2D1::SizeU(sz.w, sz.h), copy.pixels.data(), copy.stride,
                                     D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE)),
                                     &newBmp);
                    Consume(newBmp ? 1 : 0);
                }
                const int64_t t1 = NowQpc();

                // Patch CopyFromMemory (200x100) K times
                const int64_t t2 = NowQpc();
                for (int k = 0; k < K; ++k) {
                    gpuBmp->CopyFromMemory(&dstRect, patch.pixels.data(), static_cast<UINT32>(patch.stride));
                }
                const int64_t t3 = NowQpc();

                std::cout << std::fixed << std::setprecision(3)
                          << "  Pixelate Undo " << sz.name << " K=" << std::setw(2) << K
                          << " | DeepCopy+CreateBitmap=" << std::setw(8) << ElapsedMs(t0, t1) << " ms"
                          << " | CopyFromMemory(200x100)=" << std::setw(7) << ElapsedMs(t2, t3) << " ms\n";
            }
        }
    }
}

// ============================================================================
// Benchmark 7: Alpha-fix loop & BGRA->BGR24 conversion (1080p, 4K, Dual-4K)
// ============================================================================
void Bench7_AlphaAndBgr24() {
    std::cout << "\n=== [7] Alpha-fix Loop & BGRA->BGR24 Conversion ===\n";
    struct Sz { const char* name; int w; int h; int iters; };
    const std::array<Sz, 3> sizes = {{
        {"1920x1080 (1080p)", 1920, 1080, 15},
        {"3840x2160 (4K)", 3840, 2160, 9},
        {"7680x2160 (Dual-4K)", 7680, 2160, 7},
    }};

    for (const auto& sz : sizes) {
        PixelBuffer buf = PixelBuffer::Create(sz.w, sz.h);
        FillRealisticPixels(buf);
        const size_t totalBytes = buf.pixels.size();
        const size_t pixelCount = static_cast<size_t>(sz.w) * static_cast<size_t>(sz.h);

        std::vector<double> alphaScalar, alphaU32, bgrFull, bgrStrip;

        for (int iter = 0; iter < sz.iters; ++iter) {
            // (a) Scalar alpha fix
            int64_t t0 = NowQpc();
            for (size_t i = 3; i < totalBytes; i += 4) {
                buf.pixels[i] = 0xFF;
            }
            int64_t t1 = NowQpc();
            alphaScalar.push_back(ElapsedMs(t0, t1));
            Consume(buf.pixels[totalBytes - 1]);

            // (b) uint32_t* |= 0xFF000000u
            t0 = NowQpc();
            auto* p32 = reinterpret_cast<uint32_t*>(buf.pixels.data());
            for (size_t i = 0; i < pixelCount; ++i) {
                p32[i] |= 0xFF000000u;
            }
            t1 = NowQpc();
            alphaU32.push_back(ElapsedMs(t0, t1));
            Consume(p32[pixelCount - 1]);

            // (c) Full-buffer BGRA->BGR24
            const size_t dstStride = static_cast<size_t>(sz.w) * 3;
            t0 = NowQpc();
            {
                std::vector<uint8_t> bgr(dstStride * static_cast<size_t>(sz.h));
                for (int y = 0; y < sz.h; ++y) {
                    const uint8_t* srcRow = buf.pixels.data() + static_cast<size_t>(y) * static_cast<size_t>(buf.stride);
                    uint8_t* dstRow = bgr.data() + static_cast<size_t>(y) * dstStride;
                    for (int x = 0; x < sz.w; ++x) {
                        dstRow[x * 3 + 0] = srcRow[x * 4 + 0];
                        dstRow[x * 3 + 1] = srcRow[x * 4 + 1];
                        dstRow[x * 3 + 2] = srcRow[x * 4 + 2];
                    }
                }
                Consume(bgr.back());
            }
            t1 = NowQpc();
            bgrFull.push_back(ElapsedMs(t0, t1));

            // (d) L2 strip convert (64 rows at a time, reusable strip buffer)
            constexpr int kStripRows = 64;
            t0 = NowQpc();
            {
                std::vector<uint8_t> strip(dstStride * kStripRows);
                uint64_t check = 0;
                for (int y0 = 0; y0 < sz.h; y0 += kStripRows) {
                    const int rows = std::min(kStripRows, sz.h - y0);
                    for (int r = 0; r < rows; ++r) {
                        const uint8_t* srcRow = buf.pixels.data() + static_cast<size_t>(y0 + r) * static_cast<size_t>(buf.stride);
                        uint8_t* dstRow = strip.data() + static_cast<size_t>(r) * dstStride;
                        for (int x = 0; x < sz.w; ++x) {
                            dstRow[x * 3 + 0] = srcRow[x * 4 + 0];
                            dstRow[x * 3 + 1] = srcRow[x * 4 + 1];
                            dstRow[x * 3 + 2] = srcRow[x * 4 + 2];
                        }
                    }
                    check += strip[static_cast<size_t>(rows) * dstStride - 1];
                }
                Consume(check);
            }
            t1 = NowQpc();
            bgrStrip.push_back(ElapsedMs(t0, t1));
        }

        std::cout << std::fixed << std::setprecision(3)
                  << "  " << std::left << std::setw(20) << sz.name
                  << " | Alpha scalar=" << std::setw(6) << Median(alphaScalar) << " ms"
                  << " | Alpha u32=" << std::setw(6) << Median(alphaU32) << " ms"
                  << " | BGR24 full=" << std::setw(7) << Median(bgrFull) << " ms"
                  << " | BGR24 L2-strip=" << std::setw(7) << Median(bgrStrip) << " ms\n";
    }
}

// ============================================================================
// Benchmark 8: ImageExportService::SaveCleanImage (PNG & JPG) + VerifyFileSha256
// ============================================================================
void Bench8_ExportAndSha256() {
    std::cout << "\n=== [8] ImageExportService::SaveCleanImage & UpdateService::VerifyFileSha256 ===\n";
    const auto tmpDir = std::filesystem::temp_directory_path();

    struct Sz { const char* name; int w; int h; int iters; };
    const std::array<Sz, 2> sizes = {{
        {"1920x1080 (1080p)", 1920, 1080, 5},
        {"3840x2160 (4K)", 3840, 2160, 3},
    }};

    for (const auto& sz : sizes) {
        PixelBuffer buf = PixelBuffer::Create(sz.w, sz.h);
        FillRealisticPixels(buf);

        for (ImageFormat fmt : {ImageFormat::Png, ImageFormat::Jpg}) {
            const wchar_t* ext = (fmt == ImageFormat::Png) ? L".png" : L".jpg";
            const auto outPath = tmpDir / (std::wstring(L"swiftshot_bench_export_") + std::to_wstring(sz.w) + ext);
            std::vector<double> times;
            uintmax_t outBytes = 0;
            bool ok = false;
            for (int i = 0; i < sz.iters; ++i) {
                const int64_t t0 = NowQpc();
                ok = ImageExportService::SaveCleanImage(buf, outPath.wstring(), fmt);
                const int64_t t1 = NowQpc();
                times.push_back(ElapsedMs(t0, t1));
            }
            std::error_code ec;
            if (ok) outBytes = std::filesystem::file_size(outPath, ec);
            std::filesystem::remove(outPath, ec);

            std::cout << std::fixed << std::setprecision(2)
                      << "  SaveCleanImage " << sz.name << (fmt == ImageFormat::Png ? " PNG" : " JPG")
                      << " | ok=" << (ok ? 1 : 0)
                      << " | median=" << std::setw(7) << Median(times) << " ms"
                      << " | size=" << outBytes << " bytes (" << (static_cast<double>(outBytes) / 1024.0) << " KB)\n";
        }
    }

    // VerifyFileSha256 on 10 MB and 50 MB synthetic temp files
    for (int mb : {10, 50}) {
        const auto binPath = tmpDir / (L"swiftshot_bench_sha_" + std::to_wstring(mb) + L"mb.bin");
        {
            std::ofstream out(binPath, std::ios::binary | std::ios::trunc);
            std::vector<char> chunk(1024 * 1024);
            for (size_t i = 0; i < chunk.size(); ++i) {
                chunk[i] = static_cast<char>((i * 31 + 17) & 0xFF);
            }
            for (int m = 0; m < mb; ++m) {
                out.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
            }
        }
        const std::string expectedHex = ComputeSha256HexLocal(binPath.wstring());
        std::vector<double> times;
        bool ok = false;
        for (int i = 0; i < 5; ++i) {
            const int64_t t0 = NowQpc();
            ok = UpdateService::VerifyFileSha256(binPath.wstring(), expectedHex);
            const int64_t t1 = NowQpc();
            times.push_back(ElapsedMs(t0, t1));
        }
        std::error_code ec;
        std::filesystem::remove(binPath, ec);

        const double med = Median(times);
        const double mbps = static_cast<double>(mb) / (med / 1000.0);
        std::cout << std::fixed << std::setprecision(2)
                  << "  VerifyFileSha256 (" << std::setw(2) << mb << " MB)      "
                  << " | ok=" << (ok ? 1 : 0)
                  << " | median=" << std::setw(7) << med << " ms"
                  << " | " << mbps << " MB/s\n";
    }
}

// ============================================================================
// Benchmark 10: StopRunningSwiftShot Toolhelp snapshot vs OpenMutexW fast-path
// ============================================================================
void Bench10_ToolhelpVsMutex() {
    std::cout << "\n=== [10] StopRunningSwiftShot Toolhelp Snapshot vs OpenMutexW Fast-Path (50 iters) ===\n";
    std::vector<double> snapUs, mutexUs;
    for (int iter = 0; iter < 50; ++iter) {
        // Toolhelp32 snapshot scan
        int64_t t0 = NowQpc();
        int matches = 0;
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap != INVALID_HANDLE_VALUE) {
            PROCESSENTRY32W pe{};
            pe.dwSize = sizeof(pe);
            if (Process32FirstW(snap, &pe)) {
                do {
                    if (_wcsicmp(pe.szExeFile, L"SwiftShot.exe") == 0) {
                        ++matches;
                    }
                } while (Process32NextW(snap, &pe));
            }
            CloseHandle(snap);
        }
        int64_t t1 = NowQpc();
        snapUs.push_back(ElapsedMs(t0, t1) * 1000.0);
        Consume(static_cast<uint64_t>(matches));

        // OpenMutexW fast-path
        t0 = NowQpc();
        HANDLE hMutex = OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\SwiftShot_SingleInstance_Mutex");
        if (hMutex) CloseHandle(hMutex);
        t1 = NowQpc();
        mutexUs.push_back(ElapsedMs(t0, t1) * 1000.0);
        Consume(hMutex ? 1 : 0);
    }

    std::cout << std::fixed << std::setprecision(2)
              << "  CreateToolhelp32Snapshot scan: median=" << Median(snapUs) << " us\n"
              << "  OpenMutexW fast-path:          median=" << Median(mutexUs) << " us\n";
}

// ============================================================================
// Benchmark 11: PackPayload compression comparison on built SwiftShot.exe
// ============================================================================
void Bench11_PackPayload(const std::wstring& exePath) {
    std::cout << "\n=== [11] PackPayload Compression Comparison on SwiftShot.exe ===\n";
    std::ifstream in(std::filesystem::path(exePath), std::ios::binary | std::ios::ate);
    if (!in.is_open()) {
        std::cout << "  WARNING: Could not open SwiftShot.exe for compression bench.\n";
        return;
    }
    const auto sz = static_cast<size_t>(in.tellg());
    in.seekg(0, std::ios::beg);
    std::vector<uint8_t> raw(sz);
    in.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(sz));
    std::cout << "  Input SwiftShot.exe size: " << sz << " bytes (" << std::fixed << std::setprecision(1)
              << (static_cast<double>(sz) / 1024.0) << " KB)\n";

    struct Algo { const char* name; DWORD id; };
    const std::array<Algo, 3> algos = {{
        {"MSZIP (current 2-pass)", COMPRESS_ALGORITHM_MSZIP},
        {"XPRESS_HUFF           ", COMPRESS_ALGORITHM_XPRESS_HUFF},
        {"LZMS                  ", COMPRESS_ALGORITHM_LZMS},
    }};

    for (const auto& a : algos) {
        std::vector<double> packMs, unpackMs;
        SIZE_T outSize = 0;
        bool verified = false;
        for (int iter = 0; iter < 5; ++iter) {
            // Pack (2-pass like PackPayload.cpp)
            const int64_t t0 = NowQpc();
            COMPRESSOR_HANDLE comp = nullptr;
            if (!CreateCompressor(a.id, nullptr, &comp)) break;
            SIZE_T compSize = 0;
            Compress(comp, raw.data(), raw.size(), nullptr, 0, &compSize);
            std::vector<uint8_t> compressed(compSize);
            Compress(comp, raw.data(), raw.size(), compressed.data(), compressed.size(), &compSize);
            CloseCompressor(comp);
            const int64_t t1 = NowQpc();
            packMs.push_back(ElapsedMs(t0, t1));
            outSize = compSize;

            // Decompress
            const int64_t t2 = NowQpc();
            DECOMPRESSOR_HANDLE decomp = nullptr;
            if (!CreateDecompressor(a.id, nullptr, &decomp)) break;
            std::vector<uint8_t> restored(raw.size());
            SIZE_T decompSize = 0;
            const BOOL ok = Decompress(decomp, compressed.data(), compSize, restored.data(), restored.size(), &decompSize);
            CloseDecompressor(decomp);
            const int64_t t3 = NowQpc();
            unpackMs.push_back(ElapsedMs(t2, t3));
            verified = (ok && decompSize == raw.size() && std::memcmp(restored.data(), raw.data(), raw.size()) == 0);
        }

        const double ratio = (sz > 0) ? (100.0 * static_cast<double>(outSize) / static_cast<double>(sz)) : 0.0;
        std::cout << std::fixed << std::setprecision(2)
                  << "  " << a.name
                  << " | pack=" << std::setw(7) << Median(packMs) << " ms"
                  << " | decompress=" << std::setw(6) << Median(unpackMs) << " ms"
                  << " | compressed=" << std::setw(7) << outSize << " bytes (" << std::setprecision(1) << ratio << "%)"
                  << " | ok=" << (verified ? 1 : 0) << "\n";
    }
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    InitTimer();

    std::wstring exePath;
    for (int i = 1; i + 1 < argc; ++i) {
        if (wcscmp(argv[i], L"--exe") == 0) {
            exePath = argv[i + 1];
        }
    }
    if (exePath.empty()) {
        wchar_t selfBuf[MAX_PATH]{};
        GetModuleFileNameW(nullptr, selfBuf, MAX_PATH);
        exePath = (std::filesystem::path(selfBuf).parent_path() / L"SwiftShot.exe").wstring();
    }

    std::cout << "====================================================================\n";
    std::cout << "SwiftShot 10WH Baseline Benchmark Suite (Release, x64)\n";
    std::cout << "====================================================================\n";

    // Run Bench 9 FIRST so D2D/DWrite are truly cold!
    Bench9_TrayColdInit();
    Bench1_UpdateManifest();
    Bench2_ImagingBuffers();
    Bench3_PixelateFilter();
    Bench4_AnnotationsColor();
    Bench5_SettingsStore();
    Bench6_Direct2DSoftware();
    Bench7_AlphaAndBgr24();
    Bench8_ExportAndSha256();
    Bench10_ToolhelpVsMutex();
    Bench11_PackPayload(exePath);

    std::cout << "\n====================================================================\n";
    std::cout << "Done. sink=" << g_sink << "\n";
    CoUninitialize();
    return 0;
}
