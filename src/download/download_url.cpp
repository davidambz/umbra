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

#include "download/download_url.h"

#include <algorithm>
#include <cctype>

namespace umbra {

namespace {

std::string toLower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

// Everything after "scheme://", split into the authority (host[:port])
// and the path, with any query/fragment dropped. Empty authority if the
// URL doesn't have the http(s):// shape at all.
struct UrlParts {
    std::string authority;
    std::string path;
};

UrlParts splitUrl(const std::string& url) {
    const size_t schemeEnd = url.find("://");
    if (schemeEnd == std::string::npos) {
        return {};
    }
    const size_t authorityStart = schemeEnd + 3;
    const size_t authorityEnd = url.find_first_of("/?#", authorityStart);
    UrlParts parts;
    parts.authority = url.substr(authorityStart, authorityEnd == std::string::npos
                                                     ? std::string::npos
                                                     : authorityEnd - authorityStart);
    if (authorityEnd != std::string::npos && url[authorityEnd] == '/') {
        const size_t pathEnd = url.find_first_of("?#", authorityEnd);
        parts.path =
            url.substr(authorityEnd,
                       pathEnd == std::string::npos ? std::string::npos : pathEnd - authorityEnd);
    }
    return parts;
}

}  // namespace

UrlProblem checkDownloadUrl(const std::string& url) {
    if (url.empty()) {
        return UrlProblem::Empty;
    }
    if (url.size() > kMaxDownloadUrlLength) {
        return UrlProblem::TooLong;
    }
    const std::string lower = toLower(url.substr(0, 8));
    if (lower.rfind("http://", 0) != 0 && lower.rfind("https://", 0) != 0) {
        return UrlProblem::UnsupportedScheme;
    }
    for (const unsigned char c : url) {
        // Spaces, control characters and DEL: a real URL has them
        // percent-encoded, and on a command line they'd split or smuggle
        // arguments.
        if (c <= 0x20 || c == 0x7f || c == '"') {
            return UrlProblem::Malformed;
        }
    }
    const UrlParts parts = splitUrl(url);
    if (parts.authority.empty() || parts.authority.front() == '-' ||
        parts.authority.front() == '.' || parts.authority.front() == ':' ||
        // user:password@host — no credentials go into a request on the
        // user's behalf, and "@" is a classic way to disguise the host.
        parts.authority.find('@') != std::string::npos) {
        return UrlProblem::Malformed;
    }
    return UrlProblem::None;
}

std::optional<std::string> directMediaExtension(const std::string& url) {
    const std::string path = splitUrl(url).path;
    const size_t slash = path.find_last_of('/');
    const std::string name = path.substr(slash == std::string::npos ? 0 : slash + 1);
    const size_t dot = name.find_last_of('.');
    if (dot == std::string::npos || dot == 0) {
        return std::nullopt;
    }
    const std::string extension = toLower(name.substr(dot));
    // Same list detectWallpaperType() accepts for single-file imports.
    static constexpr const char* kSupported[] = {".mp4", ".webm", ".gif", ".apng", ".png",
                                                 ".jpg", ".jpeg", ".bmp", ".tif",  ".tiff"};
    for (const char* supported : kSupported) {
        if (extension == supported) {
            return extension;
        }
    }
    return std::nullopt;
}

}  // namespace umbra
