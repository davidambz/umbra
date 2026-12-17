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

// IProcessRunner over CreateProcessW (#134), for yt-dlp. The process runs
// without a console window, inside a job object that kills it — and the
// ffmpeg it starts for merging — on cancel, and also if Umbra itself
// exits mid-download, so no orphaned downloader keeps running. stdout and
// stderr are merged and read line by line. Windows-only, verified
// manually (TESTING.md); the argument quoting it relies on,
// buildWindowsCommandLine(), is unit-tested.
class Win32ProcessRunner final : public IProcessRunner {
   public:
    std::optional<int> run(const std::filesystem::path& program,
                           const std::vector<std::string>& args,
                           const std::function<void(const std::string& line)>& onLine,
                           const std::function<bool()>& cancelled) override;
};

}  // namespace umbra
