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

#include "download/sha256.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

using namespace umbra;

TEST(Sha256, MatchesTheStandardTestVectors) {
    EXPECT_EQ(sha256Hex(""), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    EXPECT_EQ(sha256Hex("abc"), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    EXPECT_EQ(sha256Hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
              "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    EXPECT_EQ(sha256Hex(std::string(1'000'000, 'a')),
              "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

TEST(Sha256, GivesTheSameResultHoweverTheInputIsChunked) {
    const std::string data(1000, 'x');
    Sha256 chunked;
    for (size_t i = 0; i < data.size(); i += 7) {
        chunked.update(data.data() + i, std::min<size_t>(7, data.size() - i));
    }
    EXPECT_EQ(chunked.finishHex(), sha256Hex(data));
}

TEST(Sha256, HashesAFile) {
    const auto path = std::filesystem::temp_directory_path() / "umbra_sha256_test.bin";
    {
        std::ofstream out(path, std::ios::binary);
        out << "abc";
    }
    EXPECT_EQ(sha256FileHex(path),
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    std::filesystem::remove(path);
    EXPECT_EQ(sha256FileHex(path), std::nullopt);
}

TEST(Sha256, FindsAFileInAChecksumList) {
    const std::string list =
        "64dc23fcd1838b1c085d20b4e60c63add7d8847f93348f58f28dc91ddf9a07cf  yt-dlp\n"
        "4ECF269CF8D492DF9A1E5C8B52658A2B531BB18CB7739045229707FA3D8C76B6 *yt-dlp.exe\r\n"
        "garbage line\n";
    EXPECT_EQ(findSha256InList(list, "yt-dlp.exe"),
              "4ecf269cf8d492df9a1e5c8b52658a2b531bb18cb7739045229707fa3d8c76b6");
    EXPECT_EQ(findSha256InList(list, "yt-dlp"),
              "64dc23fcd1838b1c085d20b4e60c63add7d8847f93348f58f28dc91ddf9a07cf");
    EXPECT_EQ(findSha256InList(list, "yt-dlp_x86.exe"), std::nullopt);
}

TEST(Sha256, IgnoresEntriesThatArentAValidDigest) {
    EXPECT_EQ(findSha256InList("abc123  yt-dlp.exe\n", "yt-dlp.exe"), std::nullopt);
}
