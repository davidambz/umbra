// Umbra
// Copyright (C) 2026 David Ambrozio
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

#include "download/yt_dlp_command.h"

#include <charconv>
#include <sstream>

namespace umbra {

namespace {

std::optional<std::uint64_t> parseBytes(const std::string& token) {
    // yt-dlp prints "NA" for a missing field, and the estimate can be a
    // float ("1234567.0").
    std::uint64_t value = 0;
    const char* begin = token.data();
    const char* end = token.data() + token.size();
    const auto [stop, error] = std::from_chars(begin, end, value);
    if (error != std::errc() || stop == begin) {
        return std::nullopt;
    }
    if (stop != end && *stop != '.') {
        return std::nullopt;
    }
    return value;
}

bool startsWith(const std::string& text, const std::string& prefix) {
    return text.rfind(prefix, 0) == 0;
}

}  // namespace

std::vector<std::string> buildYtDlpArguments(const std::string& url,
                                             const std::filesystem::path& outputDir,
                                             const std::filesystem::path& ffmpegDir,
                                             std::uint64_t maxFileBytes) {
    const std::string progressTemplate = std::string("download:") + kYtDlpProgressMarker +
                                         " %(progress.downloaded_bytes)s %(progress.total_bytes)s"
                                         " %(progress.total_bytes_estimate)s";
    return {
        "--no-config",
        "--no-playlist",
        "--newline",
        "--progress",
        "--no-colors",
        "--no-mtime",
        "--progress-template",
        progressTemplate,
        // Best quality, video and audio together. AV1 is skipped: Windows
        // only decodes it with an optional Store extension, and a
        // wallpaper that imports fine but never plays is worse than a
        // VP9/H.264 one.
        "-f",
        "bv*[vcodec!^=av01]+ba/b[vcodec!^=av01]/bv*+ba/b",
        // Highest resolution and frame rate first; at equal resolution
        // prefer H.264 and AAC, which play everywhere and fit an .mp4
        // without re-encoding.
        "-S",
        "res,fps,vcodec:h264,acodec:aac",
        "--merge-output-format",
        "mp4",
        "--ffmpeg-location",
        ffmpegDir.string(),
        "--max-filesize",
        std::to_string(maxFileBytes),
        "-o",
        (outputDir / "media.%(ext)s").string(),
        "--",
        url,
    };
}

std::optional<YtDlpProgress> parseYtDlpProgressLine(const std::string& line) {
    std::istringstream stream(line);
    std::string marker;
    std::string downloaded;
    std::string total;
    std::string estimate;
    if (!(stream >> marker >> downloaded >> total >> estimate) || marker != kYtDlpProgressMarker) {
        return std::nullopt;
    }
    const auto downloadedBytes = parseBytes(downloaded);
    if (!downloadedBytes) {
        return std::nullopt;
    }
    YtDlpProgress progress;
    progress.downloadedBytes = *downloadedBytes;
    progress.totalBytes = parseBytes(total);
    if (!progress.totalBytes) {
        progress.totalBytes = parseBytes(estimate);
    }
    if (progress.totalBytes && *progress.totalBytes == 0) {
        progress.totalBytes.reset();
    }
    return progress;
}

bool isYtDlpPostProcessingLine(const std::string& line) {
    return startsWith(line, "[Merger]") || startsWith(line, "[Fixup") ||
           startsWith(line, "[VideoConvertor]") || startsWith(line, "[VideoRemuxer]");
}

std::optional<std::string> parseYtDlpErrorLine(const std::string& line) {
    static const std::string kPrefix = "ERROR: ";
    if (!startsWith(line, kPrefix)) {
        return std::nullopt;
    }
    return line.substr(kPrefix.size());
}

bool isYtDlpTooLargeLine(const std::string& line) {
    // "[download] File is larger than max-filesize (... bytes > ... bytes).
    // Aborting."
    return line.find("max-filesize") != std::string::npos;
}

std::string buildWindowsCommandLine(const std::vector<std::string>& args) {
    std::string commandLine;
    for (size_t i = 0; i < args.size(); ++i) {
        if (i > 0) {
            commandLine += ' ';
        }
        const std::string& arg = args[i];
        if (!arg.empty() && arg.find_first_of(" \t\n\v\"") == std::string::npos) {
            commandLine += arg;
            continue;
        }
        // The MSVC/CommandLineToArgvW rules: inside quotes, backslashes
        // are literal unless they precede a '"', where 2n backslashes
        // become n and a following '"' needs its own escaping backslash.
        commandLine += '"';
        size_t backslashes = 0;
        for (const char c : arg) {
            if (c == '\\') {
                ++backslashes;
                continue;
            }
            if (c == '"') {
                commandLine.append(backslashes * 2 + 1, '\\');
            } else {
                commandLine.append(backslashes, '\\');
            }
            backslashes = 0;
            commandLine += c;
        }
        commandLine.append(backslashes * 2, '\\');
        commandLine += '"';
    }
    return commandLine;
}

}  // namespace umbra
