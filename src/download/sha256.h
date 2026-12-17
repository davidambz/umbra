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

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace umbra {

// Incremental SHA-256 (FIPS 180-4), for checking the yt-dlp/ffmpeg
// binaries #134 downloads against the checksums their releases publish
// before anything is run. Plain C++ rather than a Windows crypto API so
// it's unit-tested against the standard test vectors on any platform.
class Sha256 {
   public:
    Sha256();
    void update(const void* data, size_t size);
    // Lowercase hex digest. The object can't be updated afterwards.
    std::string finishHex();

   private:
    void processBlock(const std::uint8_t* block);

    std::uint32_t state_[8];
    std::uint8_t buffer_[64];
    size_t bufferSize_ = 0;
    std::uint64_t totalBytes_ = 0;
};

std::string sha256Hex(const std::string& data);
// nullopt if the file can't be read.
std::optional<std::string> sha256FileHex(const std::filesystem::path& file);

// Looks fileName up in a checksum list in the usual `sha256sum` format
// ("<64 hex digits>  <name>" per line, optionally "*<name>"), returning
// its lowercase digest.
std::optional<std::string> findSha256InList(const std::string& list, const std::string& fileName);

}  // namespace umbra
