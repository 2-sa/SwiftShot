#include "core/UpdateManifest.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <unordered_map>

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

// Minimal, strict JSON value representation for GitHub Releases API parsing.
struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolVal = false;
    uint64_t numVal = 0;
    std::string strVal;
    std::vector<JsonValue> arrayVal;
    std::unordered_map<std::string, JsonValue> objectVal;

    const JsonValue* Get(const std::string& key) const {
        if (type != Type::Object) return nullptr;
        auto it = objectVal.find(key);
        return it == objectVal.end() ? nullptr : &it->second;
    }
};

class JsonParser {
public:
    explicit JsonParser(std::string_view input) : _in(input) {}

    bool Parse(JsonValue& out) {
        SkipWs();
        if (!ParseValue(out)) return false;
        SkipWs();
        return _pos == _in.size();
    }

private:
    std::string_view _in;
    size_t _pos = 0;
    int _depth = 0;
    static constexpr int kMaxJsonDepth = 32;

    void SkipWs() {
        while (_pos < _in.size()) {
            const char c = _in[_pos];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++_pos;
            } else {
                break;
            }
        }
    }

    bool Match(std::string_view literal) {
        if (_in.substr(_pos, literal.size()) == literal) {
            _pos += literal.size();
            return true;
        }
        return false;
    }

    bool ParseValue(JsonValue& out) {
        SkipWs();
        if (_pos >= _in.size()) return false;
        const char c = _in[_pos];
        if (c == '"') {
            out.type = JsonValue::Type::String;
            return ParseString(out.strVal);
        }
        if (c == '{') return ParseObject(out);
        if (c == '[') return ParseArray(out);
        if (c == 't' && Match("true")) {
            out.type = JsonValue::Type::Bool;
            out.boolVal = true;
            return true;
        }
        if (c == 'f' && Match("false")) {
            out.type = JsonValue::Type::Bool;
            out.boolVal = false;
            return true;
        }
        if (c == 'n' && Match("null")) {
            out.type = JsonValue::Type::Null;
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            return ParseNumber(out);
        }
        return false;
    }

    bool ParseString(std::string& out) {
        if (_pos >= _in.size() || _in[_pos] != '"') return false;
        ++_pos;
        out.clear();
        while (_pos < _in.size()) {
            const char c = _in[_pos++];
            if (static_cast<unsigned char>(c) < 0x20) return false;
            if (c == '"') return true;
            if (c == '\\') {
                if (_pos >= _in.size()) return false;
                const char esc = _in[_pos++];
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (_pos + 4 > _in.size()) return false;
                        uint32_t code = 0;
                        for (int i = 0; i < 4; ++i) {
                            const char h = _in[_pos++];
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
                        break;
                    }
                    default: return false;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool ParseNumber(JsonValue& out) {
        out.type = JsonValue::Type::Number;
        bool negative = false;
        if (_in[_pos] == '-') {
            negative = true;
            ++_pos;
        }
        uint64_t val = 0;
        bool hasDigit = false;
        while (_pos < _in.size() && _in[_pos] >= '0' && _in[_pos] <= '9') {
            hasDigit = true;
            const uint64_t digit = static_cast<uint64_t>(_in[_pos] - '0');
            if (val <= (UINT64_MAX - digit) / 10) {
                val = val * 10 + digit;
            } else {
                val = UINT64_MAX;
            }
            ++_pos;
        }
        if (!hasDigit) return false;
        // Skip optional fraction/exponent parts.
        if (_pos < _in.size() && _in[_pos] == '.') {
            ++_pos;
            while (_pos < _in.size() && _in[_pos] >= '0' && _in[_pos] <= '9') ++_pos;
        }
        if (_pos < _in.size() && (_in[_pos] == 'e' || _in[_pos] == 'E')) {
            ++_pos;
            if (_pos < _in.size() && (_in[_pos] == '+' || _in[_pos] == '-')) ++_pos;
            while (_pos < _in.size() && _in[_pos] >= '0' && _in[_pos] <= '9') ++_pos;
        }
        out.numVal = negative ? 0 : val;
        return true;
    }

    bool ParseArray(JsonValue& out) {
        if (++_depth > kMaxJsonDepth) return false;
        ++_pos; // '['
        out.type = JsonValue::Type::Array;
        SkipWs();
        if (_pos < _in.size() && _in[_pos] == ']') {
            ++_pos;
            --_depth;
            return true;
        }
        while (_pos < _in.size()) {
            JsonValue elem;
            if (!ParseValue(elem)) { --_depth; return false; }
            out.arrayVal.push_back(std::move(elem));
            SkipWs();
            if (_pos < _in.size() && _in[_pos] == ',') {
                ++_pos;
                continue;
            }
            if (_pos < _in.size() && _in[_pos] == ']') {
                ++_pos;
                --_depth;
                return true;
            }
            --_depth;
            return false;
        }
        --_depth;
        return false;
    }

    bool ParseObject(JsonValue& out) {
        if (++_depth > kMaxJsonDepth) return false;
        ++_pos; // '{'
        out.type = JsonValue::Type::Object;
        SkipWs();
        if (_pos < _in.size() && _in[_pos] == '}') {
            ++_pos;
            --_depth;
            return true;
        }
        while (_pos < _in.size()) {
            SkipWs();
            std::string key;
            if (!ParseString(key)) { --_depth; return false; }
            SkipWs();
            if (_pos >= _in.size() || _in[_pos] != ':') { --_depth; return false; }
            ++_pos;
            JsonValue val;
            if (!ParseValue(val)) { --_depth; return false; }
            out.objectVal.insert_or_assign(std::move(key), std::move(val));
            SkipWs();
            if (_pos < _in.size() && _in[_pos] == ',') {
                ++_pos;
                continue;
            }
            if (_pos < _in.size() && _in[_pos] == '}') {
                ++_pos;
                --_depth;
                return true;
            }
            --_depth;
            return false;
        }
        --_depth;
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
    JsonValue root;
    JsonParser parser(json);
    if (!parser.Parse(root) || root.type != JsonValue::Type::Object) {
        return false;
    }

    if (const auto* draft = root.Get("draft"); draft && draft->type == JsonValue::Type::Bool && draft->boolVal) {
        return false;
    }
    if (const auto* pre = root.Get("prerelease"); pre && pre->type == JsonValue::Type::Bool && pre->boolVal) {
        return false;
    }

    const auto* tagNode = root.Get("tag_name");
    if (!tagNode || tagNode->type != JsonValue::Type::String) {
        return false;
    }
    SemVer ver{};
    if (!SemVer::TryParse(tagNode->strVal, ver)) {
        return false;
    }

    out.tagName = tagNode->strVal;
    out.version = ver;

    if (const auto* htmlNode = root.Get("html_url"); htmlNode && htmlNode->type == JsonValue::Type::String) {
        if (IsAllowedGitHubHost(htmlNode->strVal)) {
            out.htmlUrl = htmlNode->strVal;
        }
    }

    if (const auto* assetsNode = root.Get("assets"); assetsNode && assetsNode->type == JsonValue::Type::Array) {
        for (const auto& elem : assetsNode->arrayVal) {
            if (elem.type != JsonValue::Type::Object) continue;
            const auto* nameNode = elem.Get("name");
            const auto* urlNode = elem.Get("browser_download_url");
            if (!nameNode || nameNode->type != JsonValue::Type::String) continue;
            if (!urlNode || urlNode->type != JsonValue::Type::String) continue;
            if (!IsAllowedGitHubHost(urlNode->strVal)) continue;

            ReleaseAssetInfo asset;
            asset.name = nameNode->strVal;
            asset.downloadUrl = urlNode->strVal;
            if (const auto* sizeNode = elem.Get("size"); sizeNode && sizeNode->type == JsonValue::Type::Number) {
                asset.sizeBytes = sizeNode->numVal;
            }
            out.assets.push_back(std::move(asset));
        }
    }

    return true;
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
