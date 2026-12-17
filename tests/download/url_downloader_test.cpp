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

#include "download/url_downloader.h"

#include <gtest/gtest.h>
#include <zip.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <thread>

#include "download/sha256.h"

using namespace umbra;
namespace fs = std::filesystem;

namespace {

std::string readFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

void writeFile(const fs::path& path, const std::string& content) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << content;
}

// A zip laid out like the real ffmpeg build: <top>/bin/<files>, plus
// other folders that must not be extracted.
std::string makeFfmpegZip(const fs::path& scratch) {
    const fs::path zipPath = scratch / "made.zip";
    int error = 0;
    zip_t* archive = zip_open(zipPath.string().c_str(), ZIP_CREATE | ZIP_TRUNCATE, &error);
    const auto add = [&](const char* name, const std::string& content) {
        // libzip reads the buffer when the archive is closed, so it needs
        // its own copy that outlives this call.
        char* copy = static_cast<char*>(malloc(content.size()));
        memcpy(copy, content.data(), content.size());
        zip_source_t* source = zip_source_buffer(archive, copy, content.size(), 1);
        zip_file_add(archive, name, source, ZIP_FL_OVERWRITE);
    };
    add("ffmpeg-build/bin/ffmpeg.exe", "FFMPEG");
    add("ffmpeg-build/bin/avcodec-61.dll", "DLL");
    add("ffmpeg-build/bin/ffplay.exe", "FFPLAY");
    add("ffmpeg-build/doc/readme.txt", "README");
    add("ffmpeg-build/LICENSE.txt", "GPL");
    zip_close(archive);
    const std::string bytes = readFile(zipPath);
    fs::remove(zipPath);
    return bytes;
}

class FakeTransport : public IDownloadTransport {
   public:
    std::map<std::string, std::string> files;
    std::vector<std::string> requested;
    // Reported as the Content-Length when set.
    std::uint64_t reportedTotal = 0;

    bool downloadToFile(
        const std::string& url, const fs::path& destination,
        const std::function<bool(std::uint64_t, std::uint64_t)>& onProgress) override {
        requested.push_back(url);
        const auto it = files.find(url);
        if (it == files.end()) {
            return false;
        }
        const std::uint64_t total = reportedTotal ? reportedTotal : it->second.size();
        if (!onProgress(0, total)) {
            return false;
        }
        writeFile(destination, it->second);
        return onProgress(it->second.size(), total);
    }

    std::optional<std::string> fetchText(const std::string& url) override {
        requested.push_back(url);
        const auto it = files.find(url);
        return it == files.end() ? std::nullopt : std::optional<std::string>(it->second);
    }

    int count(const std::string& url) const {
        return static_cast<int>(std::count(requested.begin(), requested.end(), url));
    }
};

class FakeRunner : public IProcessRunner {
   public:
    // What yt-dlp "prints", and what it leaves behind (file name inside
    // the -o folder → content).
    std::vector<std::string> lines;
    std::map<std::string, std::string> outputs;
    int exitCode = 0;
    bool waitForCancel = false;

    fs::path program;
    std::vector<std::string> args;
    int runs = 0;

    std::optional<int> run(const fs::path& programPath, const std::vector<std::string>& arguments,
                           const std::function<void(const std::string&)>& onLine,
                           const std::function<bool()>& cancelled) override {
        ++runs;
        program = programPath;
        args = arguments;
        const auto output = std::find(arguments.begin(), arguments.end(), "-o");
        const fs::path outputDir = fs::path(*(output + 1)).parent_path();
        for (const auto& line : lines) {
            onLine(line);
        }
        if (waitForCancel) {
            while (!cancelled()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            return 1;
        }
        for (const auto& [name, content] : outputs) {
            writeFile(outputDir / name, content);
        }
        return exitCode;
    }
};

class UrlDownloaderTest : public ::testing::Test {
   protected:
    void SetUp() override {
        root_ = fs::temp_directory_path() /
                ("umbra_url_downloader_" +
                 std::to_string(::testing::UnitTest::GetInstance()->random_seed()) + "_" +
                 ::testing::UnitTest::GetInstance()->current_test_info()->name());
        fs::remove_all(root_);
        fs::create_directories(root_);
        toolsDir_ = root_ / "tools";
        workDir_ = root_ / "work";

        const DownloadToolSources sources;
        ytDlpUrl_ = sources.ytDlpUrl;
        ffmpegUrl_ = sources.ffmpegZipUrl;
        transport_.files[sources.ytDlpUrl] = "YTDLP-BINARY";
        transport_.files[sources.ytDlpChecksumsUrl] =
            sha256Hex("YTDLP-BINARY") + "  yt-dlp.exe\n" + std::string(64, '0') + "  yt-dlp\n";
        const std::string zip = makeFfmpegZip(root_);
        transport_.files[sources.ffmpegZipUrl] = zip;
        transport_.files[sources.ffmpegChecksumsUrl] =
            sha256Hex(zip) + "  ffmpeg-master-latest-win64-gpl-shared.zip\n";

        runner_.outputs["media.mp4"] = "MERGED-MP4";
    }

    void TearDown() override { fs::remove_all(root_); }

    std::unique_ptr<UrlDownloader> make(std::uint64_t maxBytes = UrlDownloader::kDefaultMaxBytes) {
        return std::make_unique<UrlDownloader>(transport_, runner_, toolsDir_, workDir_,
                                               DownloadToolSources{}, maxBytes);
    }

    DownloadStatus runToEnd(UrlDownloader& downloader, const std::string& url) {
        EXPECT_TRUE(downloader.start(url));
        downloader.waitForTest();
        return downloader.status();
    }

    fs::path root_;
    fs::path toolsDir_;
    fs::path workDir_;
    std::string ytDlpUrl_;
    std::string ffmpegUrl_;
    FakeTransport transport_;
    FakeRunner runner_;
};

}  // namespace

TEST_F(UrlDownloaderTest, DownloadsADirectLinkWithoutAnyTools) {
    transport_.files["https://cdn.example.com/loop.webm"] = "WEBM-DATA";
    auto downloader = make();
    const DownloadStatus status = runToEnd(*downloader, "https://cdn.example.com/loop.webm");

    ASSERT_EQ(status.phase, DownloadPhase::Finished);
    EXPECT_EQ(status.file.filename(), "media.webm");
    EXPECT_EQ(readFile(status.file), "WEBM-DATA");
    EXPECT_EQ(runner_.runs, 0);
    EXPECT_EQ(transport_.count(ytDlpUrl_), 0);
}

TEST_F(UrlDownloaderTest, AFailedDirectDownloadIsANetworkError) {
    auto downloader = make();
    const DownloadStatus status = runToEnd(*downloader, "https://cdn.example.com/missing.mp4");
    EXPECT_EQ(status.phase, DownloadPhase::Failed);
    EXPECT_EQ(status.error, DownloadError::NetworkFailed);
}

TEST_F(UrlDownloaderTest, RefusesADirectDownloadOverTheSizeLimit) {
    transport_.files["https://cdn.example.com/huge.mp4"] = "small";
    transport_.reportedTotal = 5000;
    auto downloader = make(/*maxBytes=*/1000);
    const DownloadStatus status = runToEnd(*downloader, "https://cdn.example.com/huge.mp4");
    EXPECT_EQ(status.phase, DownloadPhase::Failed);
    EXPECT_EQ(status.error, DownloadError::TooLarge);
}

TEST_F(UrlDownloaderTest, FetchesVerifiesAndUsesTheToolsForASitePage) {
    auto downloader = make();
    const DownloadStatus status = runToEnd(*downloader, "https://www.youtube.com/watch?v=abc");

    ASSERT_EQ(status.phase, DownloadPhase::Finished) << status.errorDetail;
    EXPECT_EQ(readFile(status.file), "MERGED-MP4");
    EXPECT_EQ(readFile(toolsDir_ / "yt-dlp.exe"), "YTDLP-BINARY");
    // Only bin/ is extracted, flattened into tools/ffmpeg.
    EXPECT_EQ(readFile(toolsDir_ / "ffmpeg" / "ffmpeg.exe"), "FFMPEG");
    EXPECT_TRUE(fs::exists(toolsDir_ / "ffmpeg" / "avcodec-61.dll"));
    EXPECT_FALSE(fs::exists(toolsDir_ / "ffmpeg" / "readme.txt"));
    EXPECT_FALSE(fs::exists(toolsDir_ / "ffmpeg" / "ffplay.exe"));
    EXPECT_FALSE(fs::exists(toolsDir_ / "ffmpeg.zip"));

    EXPECT_EQ(runner_.program, toolsDir_ / "yt-dlp.exe");
    EXPECT_EQ(runner_.args.back(), "https://www.youtube.com/watch?v=abc");
}

TEST_F(UrlDownloaderTest, OnlyFetchesTheToolsOnce) {
    auto downloader = make();
    runToEnd(*downloader, "https://www.youtube.com/watch?v=a");
    ASSERT_TRUE(downloader->reset());
    runToEnd(*downloader, "https://www.youtube.com/watch?v=b");

    EXPECT_EQ(transport_.count(ytDlpUrl_), 1);
    EXPECT_EQ(transport_.count(ffmpegUrl_), 1);
    EXPECT_EQ(runner_.runs, 2);
}

TEST_F(UrlDownloaderTest, RefreshesAnOutdatedYtDlp) {
    fs::create_directories(toolsDir_);
    writeFile(toolsDir_ / "yt-dlp.exe", "OLD");
    fs::last_write_time(toolsDir_ / "yt-dlp.exe",
                        fs::file_time_type::clock::now() - std::chrono::hours(24 * 30));
    auto downloader = make();
    const DownloadStatus status = runToEnd(*downloader, "https://www.youtube.com/watch?v=abc");

    EXPECT_EQ(status.phase, DownloadPhase::Finished);
    EXPECT_EQ(readFile(toolsDir_ / "yt-dlp.exe"), "YTDLP-BINARY");
}

TEST_F(UrlDownloaderTest, KeepsUsingAnOutdatedYtDlpWhenItCantBeRefreshed) {
    fs::create_directories(toolsDir_);
    writeFile(toolsDir_ / "yt-dlp.exe", "OLD");
    fs::last_write_time(toolsDir_ / "yt-dlp.exe",
                        fs::file_time_type::clock::now() - std::chrono::hours(24 * 30));
    transport_.files.erase(ytDlpUrl_);
    auto downloader = make();
    const DownloadStatus status = runToEnd(*downloader, "https://www.youtube.com/watch?v=abc");

    EXPECT_EQ(status.phase, DownloadPhase::Finished);
    EXPECT_EQ(readFile(toolsDir_ / "yt-dlp.exe"), "OLD");
}

TEST_F(UrlDownloaderTest, NeverKeepsAToolWhoseChecksumDoesntMatch) {
    transport_.files[ytDlpUrl_] = "TAMPERED";
    auto downloader = make();
    const DownloadStatus status = runToEnd(*downloader, "https://www.youtube.com/watch?v=abc");

    EXPECT_EQ(status.phase, DownloadPhase::Failed);
    EXPECT_EQ(status.error, DownloadError::ToolSetupFailed);
    EXPECT_FALSE(fs::exists(toolsDir_ / "yt-dlp.exe"));
    EXPECT_FALSE(fs::exists(toolsDir_ / "yt-dlp.exe.download"));
    EXPECT_EQ(runner_.runs, 0);
}

TEST_F(UrlDownloaderTest, ReportsYtDlpsOwnErrorMessage) {
    runner_.outputs.clear();
    runner_.exitCode = 1;
    runner_.lines = {"[youtube] abc: Downloading webpage",
                     "ERROR: [youtube] abc: Video unavailable"};
    auto downloader = make();
    const DownloadStatus status = runToEnd(*downloader, "https://www.youtube.com/watch?v=abc");

    EXPECT_EQ(status.phase, DownloadPhase::Failed);
    EXPECT_EQ(status.error, DownloadError::SiteFailed);
    EXPECT_EQ(status.errorDetail, "[youtube] abc: Video unavailable");
}

TEST_F(UrlDownloaderTest, ReportsAVideoOverTheSizeLimit) {
    runner_.outputs.clear();
    runner_.lines = {
        "[download] File is larger than max-filesize (5000 bytes > 1000 bytes). Aborting."};
    auto downloader = make();
    const DownloadStatus status = runToEnd(*downloader, "https://www.youtube.com/watch?v=abc");
    EXPECT_EQ(status.error, DownloadError::TooLarge);
}

TEST_F(UrlDownloaderTest, IgnoresIntermediateFilesAndRejectsUnplayableResults) {
    runner_.outputs = {{"media.f137.mp4", "PART"}, {"media.mkv", "MKV"}};
    auto downloader = make();
    const DownloadStatus status = runToEnd(*downloader, "https://www.youtube.com/watch?v=abc");
    EXPECT_EQ(status.phase, DownloadPhase::Failed);
    EXPECT_EQ(status.error, DownloadError::UnsupportedMedia);
}

TEST_F(UrlDownloaderTest, CancellingStopsYtDlp) {
    runner_.waitForCancel = true;
    auto downloader = make();
    ASSERT_TRUE(downloader->start("https://www.youtube.com/watch?v=abc"));
    while (runner_.runs == 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    downloader->cancel();
    downloader->waitForTest();
    EXPECT_EQ(downloader->status().phase, DownloadPhase::Cancelled);
}

TEST_F(UrlDownloaderTest, OneDownloadAtATimeAndResetDiscardsTheFile) {
    runner_.waitForCancel = true;
    auto downloader = make();
    ASSERT_TRUE(downloader->start("https://www.youtube.com/watch?v=abc"));
    EXPECT_FALSE(downloader->start("https://www.youtube.com/watch?v=other"));
    EXPECT_FALSE(downloader->reset());  // still running
    downloader->cancel();
    downloader->waitForTest();

    transport_.files["https://cdn.example.com/a.gif"] = "GIF";
    // A finished download has to be reset() before the next one.
    EXPECT_FALSE(downloader->start("https://cdn.example.com/a.gif"));
    ASSERT_TRUE(downloader->reset());
    const DownloadStatus status = runToEnd(*downloader, "https://cdn.example.com/a.gif");
    ASSERT_EQ(status.phase, DownloadPhase::Finished);
    ASSERT_TRUE(downloader->reset());
    EXPECT_FALSE(fs::exists(status.file));
    EXPECT_EQ(downloader->status().phase, DownloadPhase::Idle);
}

TEST(ExtractZipBinFolder, FailsOnSomethingThatIsntAZip) {
    const auto path = fs::temp_directory_path() / "umbra_not_a_zip.zip";
    writeFile(path, "not a zip");
    EXPECT_FALSE(extractZipBinFolder(path, fs::temp_directory_path() / "umbra_not_a_zip_out"));
    fs::remove(path);
}
