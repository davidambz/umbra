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

#include <gtest/gtest.h>

#include <algorithm>

using namespace umbra;

namespace {

bool contains(const std::vector<std::string>& args, const std::string& value) {
    return std::find(args.begin(), args.end(), value) != args.end();
}

std::string valueAfter(const std::vector<std::string>& args, const std::string& option) {
    const auto it = std::find(args.begin(), args.end(), option);
    return it == args.end() || it + 1 == args.end() ? std::string() : *(it + 1);
}

}  // namespace

TEST(YtDlpCommand, PutsTheUrlLastAfterAnEndOfOptionsMarker) {
    const auto args = buildYtDlpArguments("https://youtu.be/abc", "out", "tools/ffmpeg");
    ASSERT_GE(args.size(), 2u);
    EXPECT_EQ(args[args.size() - 2], "--");
    EXPECT_EQ(args.back(), "https://youtu.be/abc");
}

TEST(YtDlpCommand, IgnoresUserConfigAndPlaylists) {
    const auto args = buildYtDlpArguments("https://youtu.be/abc", "out", "ff");
    EXPECT_TRUE(contains(args, "--no-config"));
    EXPECT_TRUE(contains(args, "--no-playlist"));
}

TEST(YtDlpCommand, MergesVideoAndAudioIntoAnMp4WithTheGivenFfmpeg) {
    const auto args = buildYtDlpArguments("https://youtu.be/abc", "out", "ff");
    EXPECT_EQ(valueAfter(args, "--merge-output-format"), "mp4");
    EXPECT_EQ(valueAfter(args, "--ffmpeg-location"), std::filesystem::path("ff").string());
    EXPECT_EQ(valueAfter(args, "-o"), (std::filesystem::path("out") / "media.%(ext)s").string());
    // Video and audio, not one or the other.
    EXPECT_NE(valueAfter(args, "-f").find("+ba"), std::string::npos);
}

TEST(YtDlpCommand, ParsesOurProgressLines) {
    const auto exact = parseYtDlpProgressLine("umbra-progress 1500 3000 NA");
    ASSERT_TRUE(exact);
    EXPECT_EQ(exact->downloadedBytes, 1500u);
    EXPECT_EQ(exact->totalBytes, 3000u);

    const auto estimated = parseYtDlpProgressLine("umbra-progress 10 NA 4000.5");
    ASSERT_TRUE(estimated);
    EXPECT_EQ(estimated->totalBytes, 4000u);

    const auto unknown = parseYtDlpProgressLine("umbra-progress 10 NA NA");
    ASSERT_TRUE(unknown);
    EXPECT_FALSE(unknown->totalBytes);
}

TEST(YtDlpCommand, IgnoresOtherOutput) {
    EXPECT_FALSE(parseYtDlpProgressLine("[download]  45.0% of 10.00MiB"));
    EXPECT_FALSE(parseYtDlpProgressLine("umbra-progress NA NA NA"));
    EXPECT_FALSE(parseYtDlpProgressLine(""));
}

TEST(YtDlpCommand, RecognizesPostProcessingAndErrors) {
    EXPECT_TRUE(isYtDlpPostProcessingLine("[Merger] Merging formats into \"media.mp4\""));
    EXPECT_TRUE(isYtDlpPostProcessingLine("[FixupM3u8] Fixing MPEG-TS in MP4 container"));
    EXPECT_FALSE(isYtDlpPostProcessingLine("[download] Destination: media.f137.mp4"));

    EXPECT_EQ(parseYtDlpErrorLine("ERROR: [youtube] abc: Video unavailable"),
              "[youtube] abc: Video unavailable");
    EXPECT_FALSE(parseYtDlpErrorLine("WARNING: something"));
}

TEST(WindowsCommandLine, LeavesPlainArgumentsAlone) {
    EXPECT_EQ(buildWindowsCommandLine({"yt-dlp.exe", "--no-config", "-f", "bv*+ba/b"}),
              "yt-dlp.exe --no-config -f bv*+ba/b");
}

TEST(WindowsCommandLine, QuotesSpacesAndEmptyArguments) {
    EXPECT_EQ(buildWindowsCommandLine({"C:\\Program Files\\a.exe", ""}),
              "\"C:\\Program Files\\a.exe\" \"\"");
}

TEST(WindowsCommandLine, EscapesQuotesAndTheBackslashesBeforeThem) {
    EXPECT_EQ(buildWindowsCommandLine({"a", "say \"hi\""}), "a \"say \\\"hi\\\"\"");
    EXPECT_EQ(buildWindowsCommandLine({"a", "x\\\"y"}), "a \"x\\\\\\\"y\"");
}

TEST(WindowsCommandLine, DoublesTrailingBackslashesInsideQuotes) {
    // Otherwise the closing quote would be escaped.
    EXPECT_EQ(buildWindowsCommandLine({"a", "C:\\my dir\\"}), "a \"C:\\my dir\\\\\"");
    // Backslashes not followed by a quote stay as they are.
    EXPECT_EQ(buildWindowsCommandLine({"a", "C:\\dir\\file"}), "a C:\\dir\\file");
}

TEST(YtDlpCommand, PassesNonAsciiFoldersAsUtf8) {
    const std::filesystem::path folder(u8"Jo\u00e3o");
    EXPECT_EQ(pathToUtf8(folder), "Jo\xc3\xa3o");

    const auto args = buildYtDlpArguments("https://youtu.be/abc", folder, folder);
    EXPECT_EQ(valueAfter(args, "--ffmpeg-location"), "Jo\xc3\xa3o");
    EXPECT_EQ(valueAfter(args, "-o").rfind("Jo\xc3\xa3o", 0), 0u);
}
