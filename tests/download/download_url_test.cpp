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

#include <gtest/gtest.h>

using umbra::checkDownloadUrl;
using umbra::directMediaExtension;
using umbra::UrlProblem;

TEST(DownloadUrl, AcceptsHttpAndHttpsLinks) {
    EXPECT_EQ(checkDownloadUrl("https://www.youtube.com/watch?v=abc123"), UrlProblem::None);
    EXPECT_EQ(checkDownloadUrl("http://example.com/clip.mp4"), UrlProblem::None);
    EXPECT_EQ(checkDownloadUrl("HTTPS://Example.com:8443/a%20b.webm#t=3"), UrlProblem::None);
}

TEST(DownloadUrl, RejectsAnEmptyOrOverlongUrl) {
    EXPECT_EQ(checkDownloadUrl(""), UrlProblem::Empty);
    EXPECT_EQ(checkDownloadUrl("https://example.com/" + std::string(3000, 'a')),
              UrlProblem::TooLong);
}

TEST(DownloadUrl, RejectsOtherSchemes) {
    EXPECT_EQ(checkDownloadUrl("file:///C:/Windows/win.ini"), UrlProblem::UnsupportedScheme);
    EXPECT_EQ(checkDownloadUrl("javascript:alert(1)"), UrlProblem::UnsupportedScheme);
    EXPECT_EQ(checkDownloadUrl("ftp://example.com/a.mp4"), UrlProblem::UnsupportedScheme);
    EXPECT_EQ(checkDownloadUrl("www.youtube.com/watch?v=abc"), UrlProblem::UnsupportedScheme);
    EXPECT_EQ(checkDownloadUrl("--exec=calc https://x.com"), UrlProblem::UnsupportedScheme);
}

TEST(DownloadUrl, RejectsWhitespaceControlCharactersAndQuotes) {
    // Each of these could split or smuggle a command-line argument.
    EXPECT_EQ(checkDownloadUrl("https://example.com/a b"), UrlProblem::Malformed);
    EXPECT_EQ(checkDownloadUrl("https://example.com/a\tb"), UrlProblem::Malformed);
    EXPECT_EQ(checkDownloadUrl("https://example.com/a\nb"), UrlProblem::Malformed);
    EXPECT_EQ(checkDownloadUrl("https://example.com/a\"b"), UrlProblem::Malformed);
}

TEST(DownloadUrl, RejectsAMissingOrSuspiciousHost) {
    EXPECT_EQ(checkDownloadUrl("https://"), UrlProblem::Malformed);
    EXPECT_EQ(checkDownloadUrl("https:///path"), UrlProblem::Malformed);
    EXPECT_EQ(checkDownloadUrl("https://-x.com/"), UrlProblem::Malformed);
    EXPECT_EQ(checkDownloadUrl("https://user:pass@example.com/a.mp4"), UrlProblem::Malformed);
    EXPECT_EQ(checkDownloadUrl("https://youtube.com@evil.example/a.mp4"), UrlProblem::Malformed);
}

TEST(DownloadUrl, RecognizesDirectMediaLinksByTheirPath) {
    EXPECT_EQ(directMediaExtension("https://cdn.example.com/v/clip.MP4"), ".mp4");
    EXPECT_EQ(directMediaExtension("https://example.com/loop.webm?token=abc.mp4"), ".webm");
    EXPECT_EQ(directMediaExtension("https://example.com/a/b/anim.gif#x"), ".gif");
    EXPECT_EQ(directMediaExtension("https://example.com/photo.jpeg"), ".jpeg");
}

TEST(DownloadUrl, SendsEverythingElseToYtDlp) {
    EXPECT_EQ(directMediaExtension("https://www.youtube.com/watch?v=abc"), std::nullopt);
    EXPECT_EQ(directMediaExtension("https://youtu.be/abc"), std::nullopt);
    // The extension has to be on the path, not the query or host.
    EXPECT_EQ(directMediaExtension("https://example.com/watch?file=clip.mp4"), std::nullopt);
    EXPECT_EQ(directMediaExtension("https://clip.mp4"), std::nullopt);
    EXPECT_EQ(directMediaExtension("https://example.com/video.mkv"), std::nullopt);
    EXPECT_EQ(directMediaExtension("https://example.com/.mp4"), std::nullopt);
}
