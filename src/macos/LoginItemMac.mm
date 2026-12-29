#include "macos/LoginItemMac.hpp"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <pwd.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>

#import <Foundation/Foundation.h>

namespace swiftshot {

namespace {

std::string ResolveHomeDirectoryUtf8() {
    if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') {
        return std::string(home);
    }
    if (const struct passwd* pw = ::getpwuid(::getuid());
        pw != nullptr && pw->pw_dir != nullptr && *pw->pw_dir != '\0') {
        return std::string(pw->pw_dir);
    }
    return {};
}

std::string XmlEscape(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (const char ch : input) {
        switch (ch) {
            case '&':  out += "&amp;";  break;
            case '<':  out += "&lt;";   break;
            case '>':  out += "&gt;";   break;
            case '"':  out += "&quot;"; break;
            case '\'': out += "&apos;"; break;
            default:   out.push_back(ch); break;
        }
    }
    return out;
}

} // namespace

std::filesystem::path LoginItemMac::PlistPath() {
    const std::string home = ResolveHomeDirectoryUtf8();
    if (home.empty()) {
        return {};
    }
    return std::filesystem::path(home)
        / "Library"
        / "LaunchAgents"
        / (std::string(LaunchAgentLabel) + ".plist");
}

bool LoginItemMac::SetEnabled(bool enabled) {
    const std::filesystem::path plistPath = PlistPath();
    if (plistPath.empty()) {
        return false;
    }

    std::error_code ec;
    if (!enabled) {
        std::filesystem::remove(plistPath, ec);
        return !ec;
    }

    std::string executablePath;
    @autoreleasepool {
        NSString* exePath = [[NSBundle mainBundle] executablePath];
        if (exePath != nil && [exePath length] > 0) {
            const char* fsPath = [exePath fileSystemRepresentation];
            if (fsPath != nullptr && *fsPath != '\0') {
                executablePath.assign(fsPath);
            }
        }
    }
    if (executablePath.empty()) {
        return false;
    }

    const std::filesystem::path parentDir = plistPath.parent_path();
    if (!parentDir.empty()) {
        std::filesystem::create_directories(parentDir, ec);
        if (ec) {
            return false;
        }
    }

    const std::string escapedExePath = XmlEscape(executablePath);
    std::string plistContent;
    plistContent.reserve(512u + escapedExePath.size());
    plistContent += "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    plistContent += "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
                    "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n";
    plistContent += "<plist version=\"1.0\">\n";
    plistContent += "<dict>\n";
    plistContent += "    <key>Label</key>\n";
    plistContent += "    <string>";
    plistContent += LaunchAgentLabel;
    plistContent += "</string>\n";
    plistContent += "    <key>ProgramArguments</key>\n";
    plistContent += "    <array>\n";
    plistContent += "        <string>";
    plistContent += escapedExePath;
    plistContent += "</string>\n";
    plistContent += "    </array>\n";
    plistContent += "    <key>RunAtLoad</key>\n";
    plistContent += "    <true/>\n";
    plistContent += "    <key>ProcessType</key>\n";
    plistContent += "    <string>Interactive</string>\n";
    plistContent += "</dict>\n";
    plistContent += "</plist>\n";

    std::filesystem::path tmpPath = plistPath;
    tmpPath += ".tmp";

    bool wroteOk = false;
    {
        std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
        if (out.is_open()) {
            out << plistContent;
            out.flush();
            const bool flushed = out.good();
            out.close();
            wroteOk = flushed && !out.fail();
        }
    }
    if (!wroteOk) {
        std::filesystem::remove(tmpPath, ec);
        return false;
    }

    if (::chmod(tmpPath.c_str(), static_cast<mode_t>(0644)) != 0) {
        std::filesystem::remove(tmpPath, ec);
        return false;
    }

    if (::rename(tmpPath.c_str(), plistPath.c_str()) != 0) {
        std::filesystem::remove(tmpPath, ec);
        return false;
    }

    return true;
}

bool LoginItemMac::IsEnabled() {
    const std::filesystem::path plistPath = PlistPath();
    if (plistPath.empty()) {
        return false;
    }
    std::error_code ec;
    return std::filesystem::is_regular_file(plistPath, ec) && !ec;
}

} // namespace swiftshot
