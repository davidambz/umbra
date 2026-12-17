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

#include <optional>
#include <string>

namespace umbra {

// Why a URL typed into "Add wallpaper → From a link" (#134) was refused,
// before anything is fetched. The URL ends up as a command-line argument
// to yt-dlp and as a WinHTTP request, so only plain http(s) URLs get
// through: no other schemes (file://, data:, javascript:), no whitespace
// or control characters, and nothing that could read as an option.
enum class UrlProblem {
    None,
    Empty,
    TooLong,
    UnsupportedScheme,
    Malformed,
};

// Longer than any real media/video page URL; keeps a pasted blob of text
// from being sent anywhere.
inline constexpr size_t kMaxDownloadUrlLength = 2048;

UrlProblem checkDownloadUrl(const std::string& url);

// If url's path ends in a file extension LibraryManager can import
// (.mp4, .webm, .gif, .png, ... — the
// same list detectWallpaperType() accepts), the lowercase extension with its dot.
// Such links are fetched directly, without yt-dlp; everything else (a
// YouTube page, a link with no extension) goes through yt-dlp. Assumes
// checkDownloadUrl(url) == UrlProblem::None.
std::optional<std::string> directMediaExtension(const std::string& url);

}  // namespace umbra
