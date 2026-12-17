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

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace umbra {

// The network side of UrlDownloader — WinHttpTransport in production, a
// fake in tests.
class IDownloadTransport {
   public:
    virtual ~IDownloadTransport() = default;
    // Streams url into destination, calling onProgress(received, total)
    // as data arrives (total 0 when the server doesn't send a length);
    // onProgress returning false aborts. False on any failure, a non-2xx
    // status, or an abort — a partial file may be left behind.
    virtual bool downloadToFile(
        const std::string& url, const std::filesystem::path& destination,
        const std::function<bool(std::uint64_t received, std::uint64_t total)>& onProgress) = 0;
    // A small text resource (a checksum list); nullopt on failure.
    virtual std::optional<std::string> fetchText(const std::string& url) = 0;
};

// Runs a helper program (yt-dlp) — Win32ProcessRunner in production.
class IProcessRunner {
   public:
    virtual ~IProcessRunner() = default;
    // Runs program with args (not including the program itself), handing
    // every line it writes to stdout/stderr to onLine. Polls cancelled()
    // and kills the program — and anything it started, like ffmpeg — once
    // it returns true. The exit code, or nullopt if it couldn't start.
    virtual std::optional<int> run(const std::filesystem::path& program,
                                   const std::vector<std::string>& args,
                                   const std::function<void(const std::string& line)>& onLine,
                                   const std::function<bool()>& cancelled) = 0;
};

enum class DownloadPhase {
    Idle,
    // First use only: fetching and verifying yt-dlp and ffmpeg.
    PreparingTools,
    Downloading,
    // ffmpeg merging the separate video and audio streams.
    Processing,
    Finished,
    Failed,
    Cancelled,
};

enum class DownloadError {
    None,
    ToolSetupFailed,   // couldn't fetch or verify yt-dlp/ffmpeg
    NetworkFailed,     // a direct link couldn't be downloaded
    SiteFailed,        // yt-dlp failed (errorDetail says why)
    TooLarge,          // over UrlDownloader's size limit
    UnsupportedMedia,  // downloaded fine, but not something Umbra plays
};

struct DownloadStatus {
    DownloadPhase phase = DownloadPhase::Idle;
    // 0..1 within the current phase, when the size is known.
    std::optional<double> fraction;
    DownloadError error = DownloadError::None;
    // yt-dlp's own message for SiteFailed.
    std::string errorDetail;
    // The downloaded media file, once phase is Finished.
    std::filesystem::path file;
};

// Where UrlDownloader gets its helpers. GitHub "latest" URLs, so a fresh
// copy is always current — sites break old yt-dlp versions regularly.
struct DownloadToolSources {
    std::string ytDlpUrl = "https://github.com/yt-dlp/yt-dlp/releases/latest/download/yt-dlp.exe";
    std::string ytDlpChecksumsUrl =
        "https://github.com/yt-dlp/yt-dlp/releases/latest/download/SHA2-256SUMS";
    std::string ytDlpChecksumName = "yt-dlp.exe";
    // The "shared" build: ~90 MB instead of ~200 MB for the static one.
    std::string ffmpegZipUrl =
        "https://github.com/yt-dlp/FFmpeg-Builds/releases/download/latest/"
        "ffmpeg-master-latest-win64-gpl-shared.zip";
    std::string ffmpegChecksumsUrl =
        "https://github.com/yt-dlp/FFmpeg-Builds/releases/download/latest/checksums.sha256";
    std::string ffmpegChecksumName = "ffmpeg-master-latest-win64-gpl-shared.zip";
};

// Extracts every file in a "<anything>/bin/" folder of zipPath straight
// into destDir (ffmpeg.exe, ffprobe.exe and their DLLs, for the ffmpeg
// build above), except ffplay.exe, which nothing uses. Only plain file names are written, so an
// entry can't escape destDir. False if the archive can't be read or has no bin/.
bool extractZipBinFolder(const std::filesystem::path& zipPath,
                         const std::filesystem::path& destDir);

// Downloads the media behind a URL for "Add wallpaper → From a link"
// (#134), one download at a time, on a worker thread so neither the
// Settings window nor the render loop waits on the network.
//
// A link straight to a media file (.mp4, .gif, ...) is fetched directly.
// Anything else — a YouTube page, say — goes through yt-dlp, which picks
// the best video and audio streams and merges them with ffmpeg. Both
// tools are fetched on first use into toolsDir rather than shipped with
// the installer (that would add ~100 MB for a feature not everyone
// uses), and each download is checked against the SHA-256 its release
// publishes before it's ever run. yt-dlp is refreshed when it's more
// than kYtDlpMaxAgeDays old.
class UrlDownloader {
   public:
    static constexpr int kYtDlpMaxAgeDays = 7;
    static constexpr std::uint64_t kDefaultMaxBytes = 4ull * 1024 * 1024 * 1024;

    // transport and runner must outlive this. Downloads go to workDir,
    // which this owns: reset() empties it.
    UrlDownloader(IDownloadTransport& transport, IProcessRunner& runner,
                  std::filesystem::path toolsDir, std::filesystem::path workDir,
                  DownloadToolSources sources = {}, std::uint64_t maxBytes = kDefaultMaxBytes);
    // Cancels and waits for any download in progress.
    ~UrlDownloader();

    UrlDownloader(const UrlDownloader&) = delete;
    UrlDownloader& operator=(const UrlDownloader&) = delete;

    // Starts downloading url (already vetted by checkDownloadUrl()).
    // False if a download is already under way, or a finished one hasn't
    // been reset() yet.
    bool start(const std::string& url);
    DownloadStatus status() const;
    // Asks the download to stop; status() becomes Cancelled shortly.
    void cancel();
    // Once a download has ended (any way): discards its files and goes
    // back to Idle. False while one is still running.
    bool reset();

    // Test hook: blocks until the current download has ended.
    void waitForTest();

   private:
    void run(std::string url);
    bool ensureYtDlp();
    bool ensureFfmpeg();
    bool downloadVerified(const std::string& url, const std::string& checksumsUrl,
                          const std::string& checksumName, const std::filesystem::path& destination,
                          bool reportProgress);
    void downloadDirect(const std::string& url, const std::string& extension);
    void downloadWithYtDlp(const std::string& url);
    void finishWith(const std::filesystem::path& file);
    void fail(DownloadError error, std::string detail = {});
    void setPhase(DownloadPhase phase, std::optional<double> fraction = std::nullopt);
    void setFraction(std::optional<double> fraction);
    bool running() const;

    IDownloadTransport& transport_;
    IProcessRunner& runner_;
    std::filesystem::path toolsDir_;
    std::filesystem::path workDir_;
    DownloadToolSources sources_;
    std::uint64_t maxBytes_;

    mutable std::mutex mutex_;
    DownloadStatus status_;
    std::atomic<bool> cancelRequested_{false};
    std::thread worker_;
};

}  // namespace umbra
