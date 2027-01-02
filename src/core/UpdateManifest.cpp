#include "core/UpdateManifest.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <cstring>

namespace swiftshot {

namespace {

bool EqualsIgnoreCase(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i]))
            != std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

bool IsHexChar(char c) noexcept {
    return (c >= '0' && c <= '9')
        || (c >= 'a' && c <= 'f')
        || (c >= 'A' && c <= 'F');
}

bool ParsePositiveInt(std::string_view sv, int& out) noexcept {
    if (sv.empty()) {
        return false;
    }
    int val = 0;
    for (char c : sv) {
        if (c < '0' || c > '9') {
            return false;
        }
        const int digit = c - '0';
        if (val > 200000000) {
            return false;
        }
        val = val * 10 + digit;
    }
    out = val;
    return true;
}

// Strict, zero-DOM, single-pass streaming JSON parser for GitHub Releases API.
// Populates UpdateReleaseInfo directly and skips unknown keys/values in-place
// with zero heap allocations while preserving full syntax & depth validation.
class StreamingReleaseJsonParser {
public:
    explicit StreamingReleaseJsonParser(std::string_view input) noexcept
        : _data(input.data()), _size(input.size()) {}

    bool Parse(UpdateReleaseInfo& out) {
        SkipWs();
        if (_pos >= _size || _data[_pos] != '{') {
            return false;
        }

        bool isDraft = false;
        bool isPrerelease = false;
        bool hasTagName = false;
        bool hasHtmlUrl = false;
        std::string tagName;
        std::string htmlUrl;
        std::vector<ReleaseAssetInfo> assets;

        if (!ParseRootObject(isDraft, isPrerelease, hasTagName, tagName, hasHtmlUrl, htmlUrl, assets)) {
            return false;
        }

        SkipWs();
        if (_pos != _size) {
            return false;
        }

        if (isDraft || isPrerelease || !hasTagName) {
            return false;
        }

        SemVer ver{};
        if (!SemVer::TryParse(tagName, ver)) {
            return false;
        }

        out.tagName = std::move(tagName);
        out.version = ver;
        if (hasHtmlUrl && GitHubReleaseParser::IsAllowedGitHubHost(htmlUrl)) {
            out.htmlUrl = std::move(htmlUrl);
        }
        out.assets = std::move(assets);
        return true;
    }

private:
    struct DepthGuard {
        int& depth;
        explicit DepthGuard(int& d) noexcept : depth(d) { ++depth; }
        ~DepthGuard() noexcept { --depth; }
    };

    const char* _data = nullptr;
    size_t _size = 0;
    size_t _pos = 0;
    int _depth = 0;
    std::string _keyScratch;
    static constexpr int kMaxJsonDepth = 32;

    void SkipWs() noexcept {
        while (_pos < _size) {
            const char c = _data[_pos];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++_pos;
            } else {
                break;
            }
        }
    }

    bool Match(std::string_view literal) noexcept {
        if (_size - _pos < literal.size()) {
            return false;
        }
        if (std::memcmp(_data + _pos, literal.data(), literal.size()) != 0) {
            return false;
        }
        _pos += literal.size();
        return true;
    }

    bool ParseEscape(std::string& out) {
        if (_pos >= _size) return false;
        const char esc = _data[_pos++];
        switch (esc) {
            case '"': out.push_back('"'); return true;
            case '\\': out.push_back('\\'); return true;
            case '/': out.push_back('/'); return true;
            case 'b': out.push_back('\b'); return true;
            case 'f': out.push_back('\f'); return true;
            case 'n': out.push_back('\n'); return true;
            case 'r': out.push_back('\r'); return true;
            case 't': out.push_back('\t'); return true;
            case 'u': {
                if (_pos + 4 > _size) return false;
                uint32_t code = 0;
                for (int i = 0; i < 4; ++i) {
                    const char h = _data[_pos++];
                    if (!IsHexChar(h)) return false;
                    code <<= 4;
                    if (h >= '0' && h <= '9') code |= static_cast<uint32_t>(h - '0');
                    else if (h >= 'a' && h <= 'f') code |= static_cast<uint32_t>(10 + (h - 'a'));
                    else code |= static_cast<uint32_t>(10 + (h - 'A'));
                }
                if (code >= 0x20 && code <= 0x7E) {
                    out.push_back(static_cast<char>(code));
                } else {
                    out.push_back('?');
                }
                return true;
            }
            default:
                return false;
        }
    }

    bool SkipEscape() noexcept {
        if (_pos >= _size) return false;
        const char esc = _data[_pos++];
        switch (esc) {
            case '"':
            case '\\':
            case '/':
            case 'b':
            case 'f':
            case 'n':
            case 'r':
            case 't':
                return true;
            case 'u':
                if (_pos + 4 > _size) return false;
                for (int i = 0; i < 4; ++i) {
                    if (!IsHexChar(_data[_pos++])) return false;
                }
                return true;
            default:
                return false;
        }
    }

    bool ParseString(std::string& out) {
        if (_pos >= _size || _data[_pos] != '"') return false;
        ++_pos;
        out.clear();
        size_t spanStart = _pos;
        while (_pos < _size) {
            const unsigned char uc = static_cast<unsigned char>(_data[_pos]);
            if (uc == '"') {
                if (_pos > spanStart) {
                    out.append(_data + spanStart, _pos - spanStart);
                }
                ++_pos;
                return true;
            }
            if (uc == '\\') {
                if (_pos > spanStart) {
                    out.append(_data + spanStart, _pos - spanStart);
                }
                ++_pos;
                if (!ParseEscape(out)) return false;
                spanStart = _pos;
                continue;
            }
            if (uc < 0x20) {
                return false;
            }
            ++_pos;
        }
        return false;
    }

    // Zero-allocation key parser for unescaped keys; falls back to _keyScratch
    // only when the key contains backslash escapes.
    bool ParseKey(std::string_view& outKey) {
        if (_pos >= _size || _data[_pos] != '"') return false;
        const size_t quotePos = _pos;
        ++_pos;
        const size_t start = _pos;
        while (_pos < _size) {
            const unsigned char uc = static_cast<unsigned char>(_data[_pos]);
            if (uc == '"') {
                outKey = std::string_view(_data + start, _pos - start);
                ++_pos;
                return true;
            }
            if (uc == '\\') {
                _pos = quotePos;
                if (!ParseString(_keyScratch)) return false;
                outKey = _keyScratch;
                return true;
            }
            if (uc < 0x20) {
                return false;
            }
            ++_pos;
        }
        return false;
    }

    bool SkipString() noexcept {
        if (_pos >= _size || _data[_pos] != '"') return false;
        ++_pos;
        while (_pos < _size) {
            const unsigned char uc = static_cast<unsigned char>(_data[_pos++]);
            if (uc == '"') return true;
            if (uc < 0x20) return false;
            if (uc == '\\') {
                if (!SkipEscape()) return false;
            }
        }
        return false;
    }

    bool ParseNumber(uint64_t& outNum) noexcept {
        bool negative = false;
        if (_pos < _size && _data[_pos] == '-') {
            negative = true;
            ++_pos;
        }
        uint64_t val = 0;
        bool hasDigit = false;
        while (_pos < _size && _data[_pos] >= '0' && _data[_pos] <= '9') {
            hasDigit = true;
            const uint64_t digit = static_cast<uint64_t>(_data[_pos] - '0');
            if (val <= (UINT64_MAX - digit) / 10) {
                val = val * 10 + digit;
            } else {
                val = UINT64_MAX;
            }
            ++_pos;
        }
        if (!hasDigit) return false;
        if (_pos < _size && _data[_pos] == '.') {
            ++_pos;
            while (_pos < _size && _data[_pos] >= '0' && _data[_pos] <= '9') ++_pos;
        }
        if (_pos < _size && (_data[_pos] == 'e' || _data[_pos] == 'E')) {
            ++_pos;
            if (_pos < _size && (_data[_pos] == '+' || _data[_pos] == '-')) ++_pos;
            while (_pos < _size && _data[_pos] >= '0' && _data[_pos] <= '9') ++_pos;
        }
        outNum = negative ? 0 : val;
        return true;
    }

    bool SkipNumber() noexcept {
        if (_pos < _size && _data[_pos] == '-') {
            ++_pos;
        }
        bool hasDigit = false;
        while (_pos < _size && _data[_pos] >= '0' && _data[_pos] <= '9') {
            hasDigit = true;
            ++_pos;
        }
        if (!hasDigit) return false;
        if (_pos < _size && _data[_pos] == '.') {
            ++_pos;
            while (_pos < _size && _data[_pos] >= '0' && _data[_pos] <= '9') ++_pos;
        }
        if (_pos < _size && (_data[_pos] == 'e' || _data[_pos] == 'E')) {
            ++_pos;
            if (_pos < _size && (_data[_pos] == '+' || _data[_pos] == '-')) ++_pos;
            while (_pos < _size && _data[_pos] >= '0' && _data[_pos] <= '9') ++_pos;
        }
        return true;
    }

    bool SkipValue() noexcept {
        SkipWs();
        if (_pos >= _size) return false;
        const char c = _data[_pos];
        if (c == '"') return SkipString();
        if (c == '{') return SkipObject();
        if (c == '[') return SkipArray();
        if (c == 't') return Match("true");
        if (c == 'f') return Match("false");
        if (c == 'n') return Match("null");
        if (c == '-' || (c >= '0' && c <= '9')) return SkipNumber();
        return false;
    }

    bool SkipArray() noexcept {
        if (_depth >= kMaxJsonDepth) return false;
        DepthGuard guard(_depth);
        ++_pos; // '['
        SkipWs();
        if (_pos < _size && _data[_pos] == ']') {
            ++_pos;
            return true;
        }
        while (_pos < _size) {
            if (!SkipValue()) return false;
            SkipWs();
            if (_pos < _size && _data[_pos] == ',') {
                ++_pos;
                continue;
            }
            if (_pos < _size && _data[_pos] == ']') {
                ++_pos;
                return true;
            }
            return false;
        }
        return false;
    }

    bool SkipObject() noexcept {
        if (_depth >= kMaxJsonDepth) return false;
        DepthGuard guard(_depth);
        ++_pos; // '{'
        SkipWs();
        if (_pos < _size && _data[_pos] == '}') {
            ++_pos;
            return true;
        }
        while (_pos < _size) {
            SkipWs();
            if (!SkipString()) return false;
            SkipWs();
            if (_pos >= _size || _data[_pos] != ':') return false;
            ++_pos;
            if (!SkipValue()) return false;
            SkipWs();
            if (_pos < _size && _data[_pos] == ',') {
                ++_pos;
                continue;
            }
            if (_pos < _size && _data[_pos] == '}') {
                ++_pos;
                return true;
            }
            return false;
        }
        return false;
    }

    bool ParseBoolOrSkip(bool& outBool) noexcept {
        SkipWs();
        if (_pos >= _size) return false;
        if (_data[_pos] == 't' && Match("true")) {
            outBool = true;
            return true;
        }
        if (_data[_pos] == 'f' && Match("false")) {
            outBool = false;
            return true;
        }
        outBool = false;
        return SkipValue();
    }

    bool ParseAssetObject(
        std::vector<ReleaseAssetInfo>& assets,
        std::string& nameBuf,
        std::string& urlBuf) {
        if (_depth >= kMaxJsonDepth) return false;
        DepthGuard guard(_depth);
        ++_pos; // '{'
        SkipWs();

        bool hasName = false;
        bool hasUrl = false;
        uint64_t sizeBytes = 0;
        nameBuf.clear();
        urlBuf.clear();

        if (_pos < _size && _data[_pos] == '}') {
            ++_pos;
            return true;
        }

        while (_pos < _size) {
            SkipWs();
            std::string_view key;
            if (!ParseKey(key)) return false;
            SkipWs();
            if (_pos >= _size || _data[_pos] != ':') return false;
            ++_pos;
            SkipWs();
            if (_pos >= _size) return false;

            if (key == "name") {
                if (_data[_pos] == '"') {
                    if (!ParseString(nameBuf)) return false;
                    hasName = true;
                } else {
                    if (!SkipValue()) return false;
                    hasName = false;
                    nameBuf.clear();
                }
            } else if (key == "browser_download_url") {
                if (_data[_pos] == '"') {
                    if (!ParseString(urlBuf)) return false;
                    hasUrl = true;
                } else {
                    if (!SkipValue()) return false;
                    hasUrl = false;
                    urlBuf.clear();
                }
            } else if (key == "size") {
                const char c = _data[_pos];
                if (c == '-' || (c >= '0' && c <= '9')) {
                    if (!ParseNumber(sizeBytes)) return false;
                } else {
                    if (!SkipValue()) return false;
                    sizeBytes = 0;
                }
            } else {
                if (!SkipValue()) return false;
            }

            SkipWs();
            if (_pos < _size && _data[_pos] == ',') {
                ++_pos;
                continue;
            }
            if (_pos < _size && _data[_pos] == '}') {
                ++_pos;
                if (hasName && hasUrl && GitHubReleaseParser::IsAllowedGitHubHost(urlBuf)) {
                    ReleaseAssetInfo asset;
                    asset.name = std::move(nameBuf);
                    asset.downloadUrl = std::move(urlBuf);
                    asset.sizeBytes = sizeBytes;
                    assets.push_back(std::move(asset));
                }
                return true;
            }
            return false;
        }
        return false;
    }

    bool ParseAssetsArray(std::vector<ReleaseAssetInfo>& assets) {
        if (_depth >= kMaxJsonDepth) return false;
        DepthGuard guard(_depth);
        ++_pos; // '['
        SkipWs();
        if (_pos < _size && _data[_pos] == ']') {
            ++_pos;
            return true;
        }

        std::string nameBuf;
        std::string urlBuf;
        while (_pos < _size) {
            SkipWs();
            if (_pos >= _size) return false;
            if (_data[_pos] == '{') {
                if (!ParseAssetObject(assets, nameBuf, urlBuf)) return false;
            } else {
                if (!SkipValue()) return false;
            }
            SkipWs();
            if (_pos < _size && _data[_pos] == ',') {
                ++_pos;
                continue;
            }
            if (_pos < _size && _data[_pos] == ']') {
                ++_pos;
                return true;
            }
            return false;
        }
        return false;
    }

    bool ParseRootObject(
        bool& isDraft,
        bool& isPrerelease,
        bool& hasTagName,
        std::string& tagName,
        bool& hasHtmlUrl,
        std::string& htmlUrl,
        std::vector<ReleaseAssetInfo>& assets) {
        if (_depth >= kMaxJsonDepth) return false;
        DepthGuard guard(_depth);
        ++_pos; // '{'
        SkipWs();
        if (_pos < _size && _data[_pos] == '}') {
            ++_pos;
            return true;
        }

        while (_pos < _size) {
            SkipWs();
            std::string_view key;
            if (!ParseKey(key)) return false;
            SkipWs();
            if (_pos >= _size || _data[_pos] != ':') return false;
            ++_pos;
            SkipWs();
            if (_pos >= _size) return false;

            if (key == "draft") {
                if (!ParseBoolOrSkip(isDraft)) return false;
            } else if (key == "prerelease") {
                if (!ParseBoolOrSkip(isPrerelease)) return false;
            } else if (key == "tag_name") {
                if (_data[_pos] == '"') {
                    if (!ParseString(tagName)) return false;
                    hasTagName = true;
                } else {
                    if (!SkipValue()) return false;
                    hasTagName = false;
                    tagName.clear();
                }
            } else if (key == "html_url") {
                if (_data[_pos] == '"') {
                    if (!ParseString(htmlUrl)) return false;
                    hasHtmlUrl = true;
                } else {
                    if (!SkipValue()) return false;
                    hasHtmlUrl = false;
                    htmlUrl.clear();
                }
            } else if (key == "assets") {
                assets.clear();
                if (_data[_pos] == '[') {
                    if (!ParseAssetsArray(assets)) return false;
                } else {
                    if (!SkipValue()) return false;
                }
            } else {
                if (!SkipValue()) return false;
            }

            SkipWs();
            if (_pos < _size && _data[_pos] == ',') {
                ++_pos;
                continue;
            }
            if (_pos < _size && _data[_pos] == '}') {
                ++_pos;
                return true;
            }
            return false;
        }
        return false;
    }
};

} // namespace

bool SemVer::TryParse(std::string_view text, SemVer& out) noexcept {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r' || text.back() == '\n')) {
        text.remove_suffix(1);
    }
    if (!text.empty() && (text.front() == 'v' || text.front() == 'V')) {
        text.remove_prefix(1);
    }
    if (text.empty()) {
        return false;
    }

    std::array<std::string_view, 4> parts{};
    size_t partCount = 0;
    size_t start = 0;
    while (start <= text.size()) {
        if (partCount >= parts.size()) {
            return false;
        }
        const size_t dot = text.find('.', start);
        if (dot == std::string_view::npos) {
            parts[partCount++] = text.substr(start);
            break;
        }
        parts[partCount++] = text.substr(start, dot - start);
        start = dot + 1;
    }

    if (partCount < 2) {
        return false;
    }

    int maj = 0;
    int min = 0;
    int pat = 0;
    if (!ParsePositiveInt(parts[0], maj) || !ParsePositiveInt(parts[1], min)) {
        return false;
    }
    if (partCount >= 3 && !ParsePositiveInt(parts[2], pat)) {
        return false;
    }
    if (partCount == 4) {
        int rev = 0;
        if (!ParsePositiveInt(parts[3], rev)) {
            return false;
        }
    }

    out = SemVer{maj, min, pat};
    return true;
}

int SemVer::Compare(const SemVer& other) const noexcept {
    if (major != other.major) return major < other.major ? -1 : 1;
    if (minor != other.minor) return minor < other.minor ? -1 : 1;
    if (patch != other.patch) return patch < other.patch ? -1 : 1;
    return 0;
}

std::string SemVer::ToTagString() const {
    return "v" + std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch);
}

bool SemVer::operator==(const SemVer& other) const noexcept {
    return major == other.major && minor == other.minor && patch == other.patch;
}

bool GitHubReleaseParser::IsUpdateAvailable(const SemVer& current, const SemVer& candidate) noexcept {
    return candidate.Compare(current) > 0;
}

bool GitHubReleaseParser::IsAllowedGitHubHost(std::string_view url) noexcept {
    constexpr std::string_view kScheme = "https://";
    if (url.size() <= kScheme.size()) {
        return false;
    }
    if (!EqualsIgnoreCase(url.substr(0, kScheme.size()), kScheme)) {
        return false;
    }

    std::string_view rest = url.substr(kScheme.size());
    const size_t endHost = rest.find_first_of("/?#");
    std::string_view host = endHost == std::string_view::npos ? rest : rest.substr(0, endHost);
    if (host.empty()) {
        return false;
    }

    // Reject authority tricks (userinfo '@', backslashes '\', whitespace/control chars).
    for (unsigned char ch : host) {
        if (ch <= 0x20 || ch == '@' || ch == '\\') {
            return false;
        }
    }

    // Reject explicit non-443 ports (e.g. https://github.com:8443/...).
    const size_t colon = host.find(':');
    if (colon != std::string_view::npos) {
        const std::string_view port = host.substr(colon + 1);
        if (port != "443") {
            return false;
        }
        host = host.substr(0, colon);
    }

    constexpr std::array<std::string_view, 4> kAllowedHosts = {
        "api.github.com",
        "github.com",
        "objects.githubusercontent.com",
        "release-assets.githubusercontent.com",
    };

    for (std::string_view allowed : kAllowedHosts) {
        if (EqualsIgnoreCase(host, allowed)) {
            return true;
        }
    }
    return false;
}

bool GitHubReleaseParser::TryParseLatestRelease(std::string_view json, UpdateReleaseInfo& out) {
    out = UpdateReleaseInfo{};
    StreamingReleaseJsonParser parser(json);
    return parser.Parse(out);
}

bool GitHubReleaseParser::TryFindExpectedSha256(
    std::string_view checksums,
    std::string_view assetName,
    std::string& outHexLower) {
    outHexLower.clear();
    if (checksums.empty() || assetName.empty()) {
        return false;
    }

    size_t lineStart = 0;
    while (lineStart < checksums.size()) {
        size_t lineEnd = checksums.find_first_of("\r\n", lineStart);
        const std::string_view line = lineEnd == std::string_view::npos
            ? checksums.substr(lineStart)
            : checksums.substr(lineStart, lineEnd - lineStart);
        lineStart = lineEnd == std::string_view::npos
            ? checksums.size()
            : lineEnd + 1;

        if (line.size() < 66) {
            continue;
        }

        const size_t sep = line.find_first_of(" \t");
        if (sep != 64) {
            continue;
        }

        const std::string_view hashPart = line.substr(0, 64);
        bool validHex = true;
        for (char c : hashPart) {
            if (!IsHexChar(c)) {
                validHex = false;
                break;
            }
        }
        if (!validHex) {
            continue;
        }

        size_t nameStart = sep;
        while (nameStart < line.size() && (line[nameStart] == ' ' || line[nameStart] == '\t' || line[nameStart] == '*')) {
            ++nameStart;
        }
        size_t nameEnd = line.size();
        while (nameEnd > nameStart && (line[nameEnd - 1] == ' ' || line[nameEnd - 1] == '\t')) {
            --nameEnd;
        }

        const std::string_view candidateName = line.substr(nameStart, nameEnd - nameStart);
        if (EqualsIgnoreCase(candidateName, assetName)) {
            outHexLower.resize(64);
            for (size_t i = 0; i < 64; ++i) {
                outHexLower[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(hashPart[i])));
            }
            return true;
        }
    }

    return false;
}

} // namespace swiftshot
