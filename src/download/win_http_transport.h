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

#include "download/url_downloader.h"

namespace umbra {

// IDownloadTransport over WinHTTP (#134): streams a response straight to
// disk, so a multi-hundred-MB video or the ffmpeg archive never has to fit
// in memory. Follows redirects (GitHub release assets redirect to a CDN)
// and uses the system proxy settings. Windows-only, verified manually —
// see TESTING.md; UrlDownloader's logic on top of it is unit-tested with
// a fake.
class WinHttpTransport final : public IDownloadTransport {
   public:
    bool downloadToFile(const std::string& url, const std::filesystem::path& destination,
                        const std::function<bool(std::uint64_t received, std::uint64_t total)>&
                            onProgress) override;
    std::optional<std::string> fetchText(const std::string& url) override;
};

}  // namespace umbra
