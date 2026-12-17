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

#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace umbra {

// How Umbra drives yt-dlp (#134) for links that aren't a direct media
// file: pure argument building and output parsing, unit-tested on any
// platform. Launching the process is Win32ProcessRunner's job.

// path as UTF-8, whatever the platform. On Windows path::string() gives
// the ANSI code page instead, which garbles (or throws on) a profile
// folder like C:\Users\João — and every argument here ends up decoded as
// UTF-8 by Win32ProcessRunner.
std::string pathToUtf8(const std::filesystem::path& path);

// Marks the progress lines our --progress-template makes yt-dlp print,
// so they can't be confused with anything else on its output.
inline constexpr const char* kYtDlpProgressMarker = "umbra-progress";

// The download lands in outputDir as "media.<ext>" — always an .mp4 for
// a separate video+audio pair, since they're merged with the ffmpeg in
// ffmpegDir. The URL goes after "--", so even a URL starting with "-"
// couldn't be read as an option (checkDownloadUrl() refuses those
// anyway). --no-config keeps a user's own yt-dlp config file from
// changing what Umbra runs.
std::vector<std::string> buildYtDlpArguments(const std::string& url,
                                             const std::filesystem::path& outputDir,
                                             const std::filesystem::path& ffmpegDir);

struct YtDlpProgress {
    std::uint64_t downloadedBytes = 0;
    // yt-dlp's exact size, or its estimate when the server doesn't say.
    std::optional<std::uint64_t> totalBytes;
};

// A progress line printed through buildYtDlpArguments()'s template, or
// nullopt for any other line.
std::optional<YtDlpProgress> parseYtDlpProgressLine(const std::string& line);

// yt-dlp prints "[Merger] ..." / "[FixupM3u8] ..." etc. once downloading
// is over and ffmpeg is processing the result.
bool isYtDlpPostProcessingLine(const std::string& line);

// The message of an "ERROR: ..." line, for showing the user why a site
// download failed (yt-dlp's own English text — it's specific, e.g. "Video
// unavailable", where a generic translated message would lose that).
std::optional<std::string> parseYtDlpErrorLine(const std::string& line);

// Quotes args (args[0] being the program) into one Windows command line
// that CommandLineToArgvW / the MSVC runtime splits back into exactly
// args — CreateProcessW takes a single string, not an argv array.
std::string buildWindowsCommandLine(const std::vector<std::string>& args);

}  // namespace umbra
