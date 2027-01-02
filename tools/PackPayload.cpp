#include <Windows.h>
#include <compressapi.h>

#include <cstdint>
#include <fstream>
#include <iostream>
#include <vector>

int wmain(int argc, wchar_t** argv) {
    if (argc != 3) {
        std::wcerr << L"Usage: PackPayload <input.exe> <output.bin>\n";
        return 1;
    }

    std::ifstream in(argv[1], std::ios::binary | std::ios::ate);
    if (!in.is_open()) {
        std::wcerr << L"Cannot open input file.\n";
        return 2;
    }
    const std::streamoff rawPos = in.tellg();
    if (rawPos <= 0) {
        std::wcerr << L"Input file is empty or unreadable.\n";
        return 2;
    }
    const auto fileSize = static_cast<size_t>(rawPos);
    in.seekg(0, std::ios::beg);
    std::vector<uint8_t> raw(fileSize);
    if (!in.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(fileSize))) {
        std::wcerr << L"Failed reading input file.\n";
        return 3;
    }

    COMPRESSOR_HANDLE compressor = nullptr;
    if (!CreateCompressor(COMPRESS_ALGORITHM_MSZIP, nullptr, &compressor)) {
        std::wcerr << L"CreateCompressor failed: " << GetLastError() << L"\n";
        return 4;
    }

    // Single-pass MSZIP compression into an upper-bound buffer (avoids running Compress twice).
    // If incompressible data exceeds the initial estimate, resize to the required size and retry once.
    const size_t initialCap = raw.size() + raw.size() / 4 + 4096;
    std::vector<uint8_t> compressed(initialCap);
    SIZE_T compressedSize = 0;
    if (!Compress(compressor, raw.data(), raw.size(), compressed.data(), compressed.size(), &compressedSize)) {
        const DWORD err = GetLastError();
        if (err != ERROR_INSUFFICIENT_BUFFER || compressedSize == 0) {
            std::wcerr << L"Compress failed: " << err << L"\n";
            CloseCompressor(compressor);
            return 5;
        }
        compressed.resize(compressedSize);
        if (!Compress(compressor, raw.data(), raw.size(), compressed.data(), compressed.size(), &compressedSize)) {
            std::wcerr << L"Compress failed: " << GetLastError() << L"\n";
            CloseCompressor(compressor);
            return 5;
        }
    }
    CloseCompressor(compressor);

    std::ofstream out(argv[2], std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        std::wcerr << L"Cannot open output file.\n";
        return 6;
    }

    // Header: 8-byte uncompressed size (little-endian) followed by MSZIP stream.
    const uint64_t rawLen = static_cast<uint64_t>(raw.size());
    out.write(reinterpret_cast<const char*>(&rawLen), sizeof(rawLen));
    out.write(reinterpret_cast<const char*>(compressed.data()), static_cast<std::streamsize>(compressedSize));
    out.flush();
    if (!out.good()) {
        std::wcerr << L"Failed writing output file.\n";
        return 7;
    }

    std::wcout << L"Packed " << rawLen << L" -> " << (sizeof(rawLen) + compressedSize) << L" bytes\n";
    return 0;
}
