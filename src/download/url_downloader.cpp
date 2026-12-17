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

#include <zip.h>

#include <chrono>
#include <fstream>
#include <system_error>
#include <vector>

#include "download/download_url.h"
#include "download/sha256.h"
#include "download/yt_dlp_command.h"

namespace umbra {

namespace fs = std::filesystem;

namespace {

constexpr const char* kYtDlpExe = "yt-dlp.exe";
constexpr const char* kFfmpegDir = "ffmpeg";
constexpr const char* kFfmpegExe = "ffmpeg.exe";

bool isFresh(const fs::path& file, int maxAgeDays) {
    std::error_code ec;
    const auto written = fs::last_write_time(file, ec);
    if (ec) {
        return false;
    }
    return fs::file_time_type::clock::now() - written < std::chrono::hours(24 * maxAgeDays);
}

std::string lowerExtension(const fs::path& file) {
    std::string extension = pathToUtf8(file.extension());
    for (char& c : extension) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return extension;
}

bool isImportableExtension(const std::string& extension) {
    // Reuses the direct-link list: the same set LibraryManager imports.
    return directMediaExtension("https://x/media" + extension).has_value();
}

}  // namespace

bool extractZipBinFolder(const fs::path& zipPath, const fs::path& destDir) {
    int errorCode = 0;
    // libzip takes UTF-8 file names on Windows.
    zip_t* archive = zip_open(pathToUtf8(zipPath).c_str(), ZIP_RDONLY, &errorCode);
    if (archive == nullptr) {
        return false;
    }
    std::error_code ec;
    fs::create_directories(destDir, ec);
    bool ok = !ec;
    bool extractedAny = false;
    const zip_int64_t entries = zip_get_num_entries(archive, 0);
    for (zip_int64_t i = 0; ok && i < entries; ++i) {
        const char* rawName = zip_get_name(archive, static_cast<zip_uint64_t>(i), 0);
        if (rawName == nullptr) {
            continue;  // unreadable entry name: not one of the files we want
        }
        const std::string name = rawName;
        // "<top>/bin/<file>": exactly a file directly inside a bin folder.
        const size_t lastSlash = name.find_last_of('/');
        if (lastSlash == std::string::npos || lastSlash + 1 == name.size()) {
            continue;
        }
        const std::string folder = name.substr(0, lastSlash);
        const std::string fileName = name.substr(lastSlash + 1);
        const bool inBin = folder == "bin" ||
                           (folder.size() > 4 && folder.compare(folder.size() - 4, 4, "/bin") == 0);
        // ffplay is a media player: yt-dlp never runs it, and it's ~25 MB.
        if (!inBin || fileName == "." || fileName == ".." || fileName == "ffplay.exe" ||
            fileName.find('\\') != std::string::npos || fileName.find(':') != std::string::npos) {
            continue;
        }

        zip_file_t* entry = zip_fopen_index(archive, static_cast<zip_uint64_t>(i), 0);
        if (entry == nullptr) {
            ok = false;
            break;
        }
        std::ofstream out(destDir / fs::path(std::u8string(fileName.begin(), fileName.end())),
                          std::ios::binary | std::ios::trunc);
        std::vector<char> chunk(1 << 16);
        zip_int64_t read = 0;
        while (out && (read = zip_fread(entry, chunk.data(), chunk.size())) > 0) {
            out.write(chunk.data(), read);
        }
        zip_fclose(entry);
        if (read < 0 || !out) {
            ok = false;
        }
        extractedAny = true;
    }
    zip_close(archive);
    return ok && extractedAny;
}

UrlDownloader::UrlDownloader(IDownloadTransport& transport, IProcessRunner& runner,
                             fs::path toolsDir, fs::path workDir, DownloadToolSources sources)
    : transport_(transport),
      runner_(runner),
      toolsDir_(std::move(toolsDir)),
      workDir_(std::move(workDir)),
      sources_(std::move(sources)) {}

UrlDownloader::~UrlDownloader() {
    cancelRequested_ = true;
    if (worker_.joinable()) {
        worker_.join();
    }
    std::error_code ec;
    fs::remove_all(workDir_, ec);
}

bool UrlDownloader::running() const {
    return status_.phase == DownloadPhase::PreparingTools ||
           status_.phase == DownloadPhase::Downloading ||
           status_.phase == DownloadPhase::Processing;
}

bool UrlDownloader::start(const std::string& url) {
    std::lock_guard lock(mutex_);
    if (status_.phase != DownloadPhase::Idle) {
        return false;
    }
    if (worker_.joinable()) {
        worker_.join();  // a previous, already-ended download's thread
    }
    cancelRequested_ = false;
    status_ = DownloadStatus{};
    status_.phase = DownloadPhase::Downloading;
    worker_ = std::thread(&UrlDownloader::run, this, url);
    return true;
}

DownloadStatus UrlDownloader::status() const {
    std::lock_guard lock(mutex_);
    return status_;
}

void UrlDownloader::cancel() { cancelRequested_ = true; }

bool UrlDownloader::reset() {
    {
        std::lock_guard lock(mutex_);
        if (running()) {
            return false;
        }
        status_ = DownloadStatus{};
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    std::error_code ec;
    fs::remove_all(workDir_, ec);
    return true;
}

void UrlDownloader::waitForTest() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

void UrlDownloader::setPhase(DownloadPhase phase, std::optional<double> fraction) {
    std::lock_guard lock(mutex_);
    status_.phase = phase;
    status_.fraction = fraction;
}

void UrlDownloader::setFraction(std::optional<double> fraction) {
    std::lock_guard lock(mutex_);
    status_.fraction = fraction;
}

void UrlDownloader::fail(DownloadError error, std::string detail) {
    std::lock_guard lock(mutex_);
    status_.fraction.reset();
    if (cancelRequested_) {
        // Whatever failed, it was most likely the cancellation itself.
        status_.phase = DownloadPhase::Cancelled;
        return;
    }
    status_.phase = DownloadPhase::Failed;
    status_.error = error;
    status_.errorDetail = std::move(detail);
}

void UrlDownloader::finishWith(const fs::path& file) {
    if (!isImportableExtension(lowerExtension(file))) {
        fail(DownloadError::UnsupportedMedia, pathToUtf8(file.extension()));
        return;
    }
    std::lock_guard lock(mutex_);
    if (cancelRequested_) {
        status_.phase = DownloadPhase::Cancelled;
        return;
    }
    status_.phase = DownloadPhase::Finished;
    status_.fraction = 1.0;
    status_.file = file;
}

void UrlDownloader::run(std::string url) {
    // This is a std::thread's body: an exception escaping it would end
    // the whole app, wallpapers included, so any that slips through is
    // reported as a failed download instead.
    try {
        download(url);
    } catch (const std::exception& error) {
        fail(DownloadError::NetworkFailed, error.what());
    } catch (...) {
        fail(DownloadError::NetworkFailed);
    }
}

void UrlDownloader::download(const std::string& url) {
    std::error_code ec;
    fs::remove_all(workDir_, ec);
    fs::create_directories(workDir_, ec);
    if (ec) {
        fail(DownloadError::NetworkFailed, "couldn't create " + pathToUtf8(workDir_));
        return;
    }
    if (const auto extension = directMediaExtension(url)) {
        downloadDirect(url, *extension);
    } else {
        downloadWithYtDlp(url);
    }
}

void UrlDownloader::downloadDirect(const std::string& url, const std::string& extension) {
    const fs::path destination = workDir_ / ("media" + extension);
    const bool ok = transport_.downloadToFile(
        url, destination, [&](std::uint64_t received, std::uint64_t total) {
            if (cancelRequested_) {
                return false;
            }
            setFraction(total > 0 ? std::optional<double>(static_cast<double>(received) / total)
                                  : std::nullopt);
            return true;
        });
    if (!ok) {
        fail(DownloadError::NetworkFailed);
        return;
    }
    finishWith(destination);
}

bool UrlDownloader::downloadVerified(const std::string& url, const std::string& checksumsUrl,
                                     const std::string& checksumName, const fs::path& destination,
                                     bool reportProgress) {
    const auto checksums = transport_.fetchText(checksumsUrl);
    if (!checksums) {
        return false;
    }
    const auto expected = findSha256InList(*checksums, checksumName);
    if (!expected) {
        return false;
    }
    fs::path partial = destination;
    partial += ".download";
    const bool downloaded =
        transport_.downloadToFile(url, partial, [&](std::uint64_t received, std::uint64_t total) {
            if (cancelRequested_) {
                return false;
            }
            if (reportProgress) {
                setFraction(total > 0 ? std::optional<double>(static_cast<double>(received) / total)
                                      : std::nullopt);
            }
            return true;
        });
    std::error_code ec;
    if (!downloaded || sha256FileHex(partial) != expected) {
        // A corrupt or tampered download is never kept, let alone run.
        fs::remove(partial, ec);
        return false;
    }
    fs::rename(partial, destination, ec);
    if (ec) {
        fs::remove(partial, ec);
        return false;
    }
    return true;
}

bool UrlDownloader::ensureYtDlp() {
    const fs::path exe = toolsDir_ / kYtDlpExe;
    std::error_code ec;
    const bool present = fs::exists(exe, ec);
    if (present && isFresh(exe, kYtDlpMaxAgeDays)) {
        return true;
    }
    fs::create_directories(toolsDir_, ec);
    setPhase(DownloadPhase::PreparingTools);
    const bool refreshed = downloadVerified(sources_.ytDlpUrl, sources_.ytDlpChecksumsUrl,
                                            sources_.ytDlpChecksumName, exe, false);
    // An outdated copy that couldn't be refreshed (offline, GitHub down)
    // still gets a chance — it usually still works.
    return refreshed || (present && !cancelRequested_);
}

bool UrlDownloader::ensureFfmpeg() {
    const fs::path dir = toolsDir_ / kFfmpegDir;
    std::error_code ec;
    if (fs::exists(dir / kFfmpegExe, ec)) {
        return true;
    }
    fs::create_directories(toolsDir_, ec);
    setPhase(DownloadPhase::PreparingTools, 0.0);
    const fs::path zip = toolsDir_ / "ffmpeg.zip";
    if (!downloadVerified(sources_.ffmpegZipUrl, sources_.ffmpegChecksumsUrl,
                          sources_.ffmpegChecksumName, zip, true)) {
        return false;
    }
    // Extracted next to the final folder and renamed into place, so an
    // interrupted extraction never leaves a half-populated ffmpeg folder
    // that the check above would take as installed.
    const fs::path staging = toolsDir_ / "ffmpeg.extracting";
    fs::remove_all(staging, ec);
    const bool extracted =
        extractZipBinFolder(zip, staging) && fs::exists(staging / kFfmpegExe, ec);
    fs::remove(zip, ec);
    if (!extracted) {
        fs::remove_all(staging, ec);
        return false;
    }
    fs::remove_all(dir, ec);
    fs::rename(staging, dir, ec);
    return !ec;
}

void UrlDownloader::downloadWithYtDlp(const std::string& url) {
    if (!ensureYtDlp() || !ensureFfmpeg()) {
        fail(DownloadError::ToolSetupFailed);
        return;
    }
    setPhase(DownloadPhase::Downloading);

    std::string lastError;
    const auto exitCode = runner_.run(
        toolsDir_ / kYtDlpExe, buildYtDlpArguments(url, workDir_, toolsDir_ / kFfmpegDir),
        [&](const std::string& line) {
            if (const auto progress = parseYtDlpProgressLine(line)) {
                setFraction(
                    progress->totalBytes
                        ? std::optional<double>(static_cast<double>(progress->downloadedBytes) /
                                                static_cast<double>(*progress->totalBytes))
                        : std::nullopt);
            } else if (isYtDlpPostProcessingLine(line)) {
                setPhase(DownloadPhase::Processing);
            } else if (const auto error = parseYtDlpErrorLine(line)) {
                lastError = *error;
            }
        },
        [&]() { return cancelRequested_.load(); });

    if (!exitCode) {
        fail(DownloadError::ToolSetupFailed, "yt-dlp couldn't be started");
        return;
    }

    // The finished file: media.<ext>, not one of yt-dlp's intermediate
    // .part/.ytdl/.fNNN.<ext> files.
    fs::path produced;
    std::error_code ec;
    for (fs::directory_iterator it(workDir_, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code typeEc;
        if (it->is_regular_file(typeEc) && it->path().stem() == "media") {
            produced = it->path();
        }
    }
    if (*exitCode != 0 || produced.empty()) {
        fail(DownloadError::SiteFailed, lastError);
    } else {
        finishWith(produced);
    }
}

}  // namespace umbra
