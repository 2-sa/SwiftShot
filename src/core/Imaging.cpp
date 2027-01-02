#include "core/Imaging.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>

#if defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2) || defined(__SSE2__)
#define SWIFTSHOT_HAS_SSE2 1
#include <emmintrin.h>
#else
#define SWIFTSHOT_HAS_SSE2 0
#endif

namespace swiftshot {

namespace {

constexpr int kChunkBlocks = 256;
constexpr int kMaxUint32BlockSize = 4096;

#if SWIFTSHOT_HAS_SSE2

inline __m128i SumRowSegmentSse2(const uint8_t* px, int count) noexcept {
    const __m128i zero = _mm_setzero_si128();

    if (count <= 256) {
        __m128i acc16 = zero;
        int i = 0;
        for (; i + 4 <= count; i += 4) {
            const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(px + static_cast<size_t>(i) * 4));
            const __m128i lo = _mm_unpacklo_epi8(v, zero);
            const __m128i hi = _mm_unpackhi_epi8(v, zero);
            acc16 = _mm_add_epi16(acc16, _mm_add_epi16(lo, hi));
        }
        const int rem = count - i;
        if (rem > 0) {
            const uint8_t* tailPx = px + static_cast<size_t>(i) * 4;
            if (rem >= 2) {
                const __m128i v2 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(tailPx));
                acc16 = _mm_add_epi16(acc16, _mm_unpacklo_epi8(v2, zero));
                tailPx += 8;
            }
            if ((rem & 1) != 0) {
                int rawPx = 0;
                std::memcpy(&rawPx, tailPx, 4);
                const __m128i v1 = _mm_cvtsi32_si128(rawPx);
                acc16 = _mm_add_epi16(acc16, _mm_unpacklo_epi8(v1, zero));
            }
        }
        return _mm_add_epi32(_mm_unpacklo_epi16(acc16, zero), _mm_unpackhi_epi16(acc16, zero));
    }

    __m128i total32 = zero;
    int i = 0;
    while (i + 4 <= count) {
        // Up to 64 * 4 = 256 pixels per uint16_t flush (max lane sum = 64 * 2 * 255 = 32640 < 65535).
        const int vecEnd = std::min(count - 3, i + 256);
        __m128i acc16 = zero;
        for (; i < vecEnd; i += 4) {
            const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(px + static_cast<size_t>(i) * 4));
            const __m128i lo = _mm_unpacklo_epi8(v, zero);
            const __m128i hi = _mm_unpackhi_epi8(v, zero);
            acc16 = _mm_add_epi16(acc16, _mm_add_epi16(lo, hi));
        }
        const __m128i s32 = _mm_add_epi32(_mm_unpacklo_epi16(acc16, zero), _mm_unpackhi_epi16(acc16, zero));
        total32 = _mm_add_epi32(total32, s32);
    }

    const int rem = count - i;
    if (rem > 0) {
        __m128i tail16 = zero;
        const uint8_t* tailPx = px + static_cast<size_t>(i) * 4;
        if (rem >= 2) {
            const __m128i v2 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(tailPx));
            tail16 = _mm_unpacklo_epi8(v2, zero);
            tailPx += 8;
        }
        if ((rem & 1) != 0) {
            int rawPx = 0;
            std::memcpy(&rawPx, tailPx, 4);
            const __m128i v1 = _mm_cvtsi32_si128(rawPx);
            tail16 = _mm_add_epi16(tail16, _mm_unpacklo_epi8(v1, zero));
        }
        const __m128i s32 = _mm_add_epi32(_mm_unpacklo_epi16(tail16, zero), _mm_unpackhi_epi16(tail16, zero));
        total32 = _mm_add_epi32(total32, s32);
    }

    return total32;
}

#else

struct BlockAccum32 {
    uint32_t b;
    uint32_t g;
    uint32_t r;
};

inline void AccumulateRowSegmentScalar(const uint8_t* px, int count, BlockAccum32& acc) noexcept {
    uint32_t sb = 0;
    uint32_t sg = 0;
    uint32_t sr = 0;
    for (int i = 0; i < count; ++i) {
        const uint8_t* p = px + static_cast<size_t>(i) * 4;
        sb += p[0];
        sg += p[1];
        sr += p[2];
    }
    acc.b += sb;
    acc.g += sg;
    acc.r += sr;
}

#endif

inline void FillRowSegment(uint8_t* dstPx, int count, uint32_t packedBgra) noexcept {
#if SWIFTSHOT_HAS_SSE2
    if (count >= 4) {
        const __m128i fill = _mm_set1_epi32(static_cast<int>(packedBgra));
        int i = 0;
        for (; i + 4 <= count; i += 4) {
            _mm_storeu_si128(reinterpret_cast<__m128i*>(dstPx + static_cast<size_t>(i) * 4), fill);
        }
        if (i < count) {
            _mm_storeu_si128(reinterpret_cast<__m128i*>(dstPx + static_cast<size_t>(count - 4) * 4), fill);
        }
        return;
    }
#endif
    for (int i = 0; i < count; ++i) {
        std::memcpy(dstPx + static_cast<size_t>(i) * 4, &packedBgra, 4);
    }
}

void PixelateLargeBlocks(PixelBuffer& buffer, const IntRect& clipped, int block) noexcept {
    uint8_t* const basePtr = buffer.pixels.data();
    const size_t strideBytes = static_cast<size_t>(buffer.stride);

    for (int by = clipped.y; by < clipped.bottom();) {
        const int bh = std::min(block, clipped.bottom() - by);
        const int yEnd = by + bh;

        for (int bx = clipped.x; bx < clipped.right();) {
            const int bw = std::min(block, clipped.right() - bx);
            const int xEnd = bx + bw;

            uint64_t sumB = 0;
            uint64_t sumG = 0;
            uint64_t sumR = 0;

            for (int y = by; y < yEnd; ++y) {
                const uint8_t* rowPx = basePtr + static_cast<size_t>(y) * strideBytes + static_cast<size_t>(bx) * 4;
#if SWIFTSHOT_HAS_SSE2
                alignas(16) uint32_t lanes[4];
                _mm_store_si128(reinterpret_cast<__m128i*>(lanes), SumRowSegmentSse2(rowPx, bw));
                sumB += lanes[0];
                sumG += lanes[1];
                sumR += lanes[2];
#else
                BlockAccum32 rowAcc{0, 0, 0};
                AccumulateRowSegmentScalar(rowPx, bw, rowAcc);
                sumB += rowAcc.b;
                sumG += rowAcc.g;
                sumR += rowAcc.r;
#endif
            }

            const uint64_t count = static_cast<uint64_t>(bh) * static_cast<uint64_t>(bw);
            const uint32_t avgB = static_cast<uint32_t>(sumB / count);
            const uint32_t avgG = static_cast<uint32_t>(sumG / count);
            const uint32_t avgR = static_cast<uint32_t>(sumR / count);
            const uint32_t packedColor = 0xFF000000u | (avgR << 16) | (avgG << 8) | avgB;

            for (int y = by; y < yEnd; ++y) {
                uint8_t* rowPx = basePtr + static_cast<size_t>(y) * strideBytes + static_cast<size_t>(bx) * 4;
                FillRowSegment(rowPx, bw, packedColor);
            }

            bx = xEnd;
        }

        by = yEnd;
    }
}

} // namespace

PixelBuffer PixelBuffer::Create(int w, int h) {
    PixelBuffer out;
    if (w <= 0 || h <= 0 || w > 32768 || h > 32768) {
        return out;
    }
    const uint64_t pixelCount = static_cast<uint64_t>(w) * static_cast<uint64_t>(h);
    if (pixelCount > 100'000'000ULL) {
        return out;
    }
    const int stride = w * 4;
    try {
        out.pixels.assign(static_cast<size_t>(stride) * static_cast<size_t>(h), 0);
    } catch (...) {
        return PixelBuffer{};
    }
    out.width = w;
    out.height = h;
    out.stride = stride;
    return out;
}

PixelBuffer PixelBuffer::Crop(const IntRect& rect) const {
    if (empty()) {
        return PixelBuffer{};
    }
    const IntRect bounds{0, 0, width, height};
    const IntRect clipped = rect.Intersect(bounds);
    if (clipped.empty()) {
        return PixelBuffer{};
    }

    PixelBuffer out = PixelBuffer::Create(clipped.width, clipped.height);
    if (out.empty()) {
        return out;
    }

    if (clipped.x == 0 && clipped.width == width && stride == out.stride) {
        const uint8_t* src = pixels.data()
            + static_cast<size_t>(clipped.y) * static_cast<size_t>(stride);
        const size_t totalBytes = static_cast<size_t>(clipped.height) * static_cast<size_t>(stride);
        std::memcpy(out.pixels.data(), src, totalBytes);
        return out;
    }

    const size_t rowBytes = static_cast<size_t>(clipped.width) * 4;
    for (int row = 0; row < clipped.height; ++row) {
        const uint8_t* src = pixels.data()
            + static_cast<size_t>(clipped.y + row) * static_cast<size_t>(stride)
            + static_cast<size_t>(clipped.x) * 4;
        uint8_t* dst = out.pixels.data() + static_cast<size_t>(row) * static_cast<size_t>(out.stride);
        std::memcpy(dst, src, rowBytes);
    }
    return out;
}

PixelBuffer PixelBuffer::DeepCopy() const {
    PixelBuffer out;
    if (empty()) {
        return out;
    }
    try {
        out.pixels = pixels;
    } catch (...) {
        return PixelBuffer{};
    }
    out.width = width;
    out.height = height;
    out.stride = stride;
    return out;
}

void PixelBuffer::Clear() noexcept {
    width = 0;
    height = 0;
    stride = 0;
    std::vector<uint8_t>().swap(pixels);
}

void PixelateFilter::ApplyInPlace(PixelBuffer& buffer, const IntRect& region, int blockSize) noexcept {
    if (buffer.empty() || region.empty()) {
        return;
    }
    const IntRect bounds{0, 0, buffer.width, buffer.height};
    const IntRect clipped = region.Intersect(bounds);
    if (clipped.empty()) {
        return;
    }

    const int maxDim = std::max(clipped.width, clipped.height);
    const int block = std::min(std::max(2, blockSize), maxDim);

    if (block > kMaxUint32BlockSize) {
        PixelateLargeBlocks(buffer, clipped, block);
        return;
    }

    uint8_t* const basePtr = buffer.pixels.data();
    const size_t strideBytes = static_cast<size_t>(buffer.stride);
    const size_t blockBytes = static_cast<size_t>(block) * 4;

#if SWIFTSHOT_HAS_SSE2
    alignas(64) __m128i acc[kChunkBlocks];
#else
    alignas(64) BlockAccum32 acc[kChunkBlocks];
#endif
    alignas(64) uint32_t packedColor[kChunkBlocks];

    for (int by = clipped.y; by < clipped.bottom();) {
        const int bh = std::min(block, clipped.bottom() - by);
        const int yEnd = by + bh;

        const uint32_t fullCount = static_cast<uint32_t>(bh) * static_cast<uint32_t>(block);
        const bool useRecip = (fullCount <= 4096u);
        const uint64_t fullRecip = useRecip ? (((1ULL << 32) + fullCount - 1u) / fullCount) : 0ULL;

        for (int chunkX = clipped.x; chunkX < clipped.right();) {
            const int remX = clipped.right() - chunkX;
            const int numBlocks = std::min(kChunkBlocks, 1 + (remX - 1) / block);
            const int fullBlocks = std::min(numBlocks, remX / block);
            const int lastWidth = (fullBlocks < numBlocks) ? (remX - fullBlocks * block) : 0;
            const int chunkWidth = fullBlocks * block + lastWidth;

#if SWIFTSHOT_HAS_SSE2
            const __m128i zero = _mm_setzero_si128();
            for (int bi = 0; bi < numBlocks; ++bi) {
                acc[bi] = zero;
            }
#else
            std::memset(acc, 0, static_cast<size_t>(numBlocks) * sizeof(BlockAccum32));
#endif

            // Row-major sequential accumulation pass across the band chunk.
            for (int y = by; y < yEnd; ++y) {
                const uint8_t* rowPx = basePtr + static_cast<size_t>(y) * strideBytes + static_cast<size_t>(chunkX) * 4;
                for (int bi = 0; bi < fullBlocks; ++bi) {
#if SWIFTSHOT_HAS_SSE2
                    acc[bi] = _mm_add_epi32(acc[bi], SumRowSegmentSse2(rowPx, block));
#else
                    AccumulateRowSegmentScalar(rowPx, block, acc[bi]);
#endif
                    rowPx += blockBytes;
                }
                if (lastWidth > 0) {
#if SWIFTSHOT_HAS_SSE2
                    acc[fullBlocks] = _mm_add_epi32(acc[fullBlocks], SumRowSegmentSse2(rowPx, lastWidth));
#else
                    AccumulateRowSegmentScalar(rowPx, lastWidth, acc[fullBlocks]);
#endif
                }
            }

            // Compute packed BGRA average per block (exact reciprocal multiply for fullCount <= 4096).
            if (useRecip) {
                for (int bi = 0; bi < fullBlocks; ++bi) {
#if SWIFTSHOT_HAS_SSE2
                    alignas(16) uint32_t lanes[4];
                    _mm_store_si128(reinterpret_cast<__m128i*>(lanes), acc[bi]);
                    const uint32_t avgB = static_cast<uint32_t>((static_cast<uint64_t>(lanes[0]) * fullRecip) >> 32);
                    const uint32_t avgG = static_cast<uint32_t>((static_cast<uint64_t>(lanes[1]) * fullRecip) >> 32);
                    const uint32_t avgR = static_cast<uint32_t>((static_cast<uint64_t>(lanes[2]) * fullRecip) >> 32);
#else
                    const uint32_t avgB = static_cast<uint32_t>((static_cast<uint64_t>(acc[bi].b) * fullRecip) >> 32);
                    const uint32_t avgG = static_cast<uint32_t>((static_cast<uint64_t>(acc[bi].g) * fullRecip) >> 32);
                    const uint32_t avgR = static_cast<uint32_t>((static_cast<uint64_t>(acc[bi].r) * fullRecip) >> 32);
#endif
                    packedColor[bi] = 0xFF000000u | (avgR << 16) | (avgG << 8) | avgB;
                }
            } else {
                for (int bi = 0; bi < fullBlocks; ++bi) {
#if SWIFTSHOT_HAS_SSE2
                    alignas(16) uint32_t lanes[4];
                    _mm_store_si128(reinterpret_cast<__m128i*>(lanes), acc[bi]);
                    const uint32_t avgB = lanes[0] / fullCount;
                    const uint32_t avgG = lanes[1] / fullCount;
                    const uint32_t avgR = lanes[2] / fullCount;
#else
                    const uint32_t avgB = acc[bi].b / fullCount;
                    const uint32_t avgG = acc[bi].g / fullCount;
                    const uint32_t avgR = acc[bi].r / fullCount;
#endif
                    packedColor[bi] = 0xFF000000u | (avgR << 16) | (avgG << 8) | avgB;
                }
            }

            if (lastWidth > 0) {
                const uint32_t lastCount = static_cast<uint32_t>(bh) * static_cast<uint32_t>(lastWidth);
#if SWIFTSHOT_HAS_SSE2
                alignas(16) uint32_t lanes[4];
                _mm_store_si128(reinterpret_cast<__m128i*>(lanes), acc[fullBlocks]);
                const uint32_t avgB = lanes[0] / lastCount;
                const uint32_t avgG = lanes[1] / lastCount;
                const uint32_t avgR = lanes[2] / lastCount;
#else
                const uint32_t avgB = acc[fullBlocks].b / lastCount;
                const uint32_t avgG = acc[fullBlocks].g / lastCount;
                const uint32_t avgR = acc[fullBlocks].r / lastCount;
#endif
                packedColor[fullBlocks] = 0xFF000000u | (avgR << 16) | (avgG << 8) | avgB;
            }

            // Row-major sequential fill pass across the band chunk.
            for (int y = by; y < yEnd; ++y) {
                uint8_t* rowPx = basePtr + static_cast<size_t>(y) * strideBytes + static_cast<size_t>(chunkX) * 4;
                for (int bi = 0; bi < fullBlocks; ++bi) {
                    FillRowSegment(rowPx, block, packedColor[bi]);
                    rowPx += blockBytes;
                }
                if (lastWidth > 0) {
                    FillRowSegment(rowPx, lastWidth, packedColor[fullBlocks]);
                }
            }

            chunkX += chunkWidth;
        }

        by = yEnd;
    }
}

} // namespace swiftshot
