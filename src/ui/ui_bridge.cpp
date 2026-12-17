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

#include "ui/ui_bridge.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <utility>

#include "app/monitor_assignment.h"
#include "download/download_url.h"

namespace umbra {

namespace {

using json = nlohmann::json;

std::string titleOf(const std::string& path) {
    return std::filesystem::path(path).filename().string();
}

// Embeds thumbnailPath's bytes directly as a data: URL rather than serving
// it through the WebView2 virtual host mapping (settings_window.cpp) —
// thumbnails are small (a downscaled preview, not full-res), so there's no
// real cost to this, and it sidesteps adding a second virtual host mapping
// or reusing the settings-ui assets one for unrelated content. Returns an
// empty string if the file can't be read.
std::string thumbnailDataUrl(const std::filesystem::path& thumbnailPath) {
    std::ifstream file(thumbnailPath, std::ios::binary);
    if (!file) {
        return {};
    }
    const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(file)),
                                           std::istreambuf_iterator<char>());
    if (bytes.empty()) {
        return {};
    }

    static constexpr char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string encoded;
    encoded.reserve(((bytes.size() + 2) / 3) * 4);
    for (size_t i = 0; i < bytes.size(); i += 3) {
        const unsigned int byte0 = bytes[i];
        const unsigned int byte1 = i + 1 < bytes.size() ? bytes[i + 1] : 0;
        const unsigned int byte2 = i + 2 < bytes.size() ? bytes[i + 2] : 0;
        const unsigned int triple = (byte0 << 16) | (byte1 << 8) | byte2;

        encoded.push_back(kAlphabet[(triple >> 18) & 0x3F]);
        encoded.push_back(kAlphabet[(triple >> 12) & 0x3F]);
        encoded.push_back(i + 1 < bytes.size() ? kAlphabet[(triple >> 6) & 0x3F] : '=');
        encoded.push_back(i + 2 < bytes.size() ? kAlphabet[triple & 0x3F] : '=');
    }

    return "data:image/png;base64," + encoded;
}

// This set is hand-duplicated in two other places with no way to share a
// single source of truth across languages: settings-ui/src/types.ts's
// Locale type and src/app/tray_strings.cpp's kTables. Adding or removing a
// shipped language needs the same change in all three, or this rejects a
// language the Settings picker already offers (if this list falls behind),
// or the tray menu silently falls back to English for one settings-ui
// shows correctly (if tray_strings.cpp's falls behind).
bool isKnownLanguageOverride(const std::string& value) {
    static const std::vector<std::string> kKnown = {"system", "en", "pt-BR", "es", "zh-CN",
                                                    "fr",     "ru", "ja",    "ko"};
    return std::find(kKnown.begin(), kKnown.end(), value) != kKnown.end();
}

std::string renamedPath(const std::string& path, const std::string& oldTitle,
                        const std::string& newTitle) {
    const std::filesystem::path p(path);
    if (p.filename().string() != oldTitle) {
        return path;
    }
    return (p.parent_path() / newTitle).string();
}

const LibraryEntry* findEntry(const std::vector<LibraryEntry>& entries, const std::string& id) {
    for (const auto& entry : entries) {
        if (entry.title == id) {
            return &entry;
        }
    }
    return nullptr;
}

json monitorToJson(const MonitorInfo& monitor) {
    return json{{"id", monitor.id},         {"x", monitor.x},
                {"y", monitor.y},           {"width", monitor.width},
                {"height", monitor.height}, {"isPrimary", monitor.isPrimary}};
}

json monitorsToJson(const std::vector<MonitorInfo>& monitors) {
    json array = json::array();
    for (const auto& monitor : monitors) {
        array.push_back(monitorToJson(monitor));
    }
    return array;
}

json libraryEntryToJson(const LibraryEntry& entry) {
    json result{{"id", entry.title}, {"title", entry.title}, {"type", toString(entry.type)}};
    if (!entry.thumbnailPath.empty()) {
        const std::string dataUrl = thumbnailDataUrl(entry.thumbnailPath);
        if (!dataUrl.empty()) {
            result["thumbnailUrl"] = dataUrl;
        }
    }
    return result;
}

json libraryToJson(const std::vector<LibraryEntry>& entries) {
    json array = json::array();
    for (const auto& entry : entries) {
        array.push_back(libraryEntryToJson(entry));
    }
    return array;
}

json assignmentToJson(const WallpaperProfile* profile) {
    if (profile == nullptr) {
        return json{{"kind", "none"}};
    }
    if (profile->isPlaylist()) {
        json wallpaperIds = json::array();
        for (const auto& path : profile->playlistPaths) {
            wallpaperIds.push_back(titleOf(path));
        }
        return json{{"kind", "playlist"},
                    {"playlist", json{{"wallpaperIds", wallpaperIds},
                                      {"intervalSeconds", profile->playlistIntervalSeconds},
                                      {"mode", toString(profile->playlistMode)}}},
                    {"fpsCap", profile->fpsCap},
                    {"volume", profile->volume},
                    {"muted", profile->muted},
                    {"playbackSpeed", profile->playbackSpeed}};
    }
    return json{{"kind", "single"},          {"wallpaperId", titleOf(profile->path)},
                {"fpsCap", profile->fpsCap}, {"volume", profile->volume},
                {"muted", profile->muted},   {"playbackSpeed", profile->playbackSpeed}};
}

json settingsToJson(const Settings& settings) {
    return json{{"launchOnStartup", settings.launchOnStartup},
                {"pauseOnFullscreen", settings.pauseOnFullscreen},
                {"pauseOnBattery", settings.pauseOnBattery},
                {"pauseOnBatterySaver", settings.pauseOnBatterySaver},
                {"reducedFpsCap", settings.reducedFpsCap},
                {"pauseBelowBatteryPercent", settings.pauseBelowBatteryPercent},
                {"syncLockScreen", settings.syncLockScreen},
                {"syncMonitors", settings.syncMonitors},
                {"themeOverride", settings.themeOverride},
                {"languageOverride", settings.languageOverride},
                {"defaultVolume", settings.defaultVolume},
                {"defaultMuted", settings.defaultMuted}};
}

json updateCheckResultToJson(const UpdateCheckResult& result) {
    return json{{"checkSucceeded", result.checkSucceeded},
                {"updateAvailable", result.updateAvailable},
                {"latestVersion", result.latestVersion},
                {"downloadUrl", result.downloadUrl},
                {"error", result.error}};
}

// Erases every profile currently targeting monitorId — assignSingle/
// assignPlaylist/clearAssignment all start from a clean slate for that
// monitor rather than trying to patch an existing entry in place.
void clearProfilesForMonitor(Settings& settings, const std::string& monitorId) {
    auto& profiles = settings.profiles;
    profiles.erase(std::remove_if(profiles.begin(), profiles.end(),
                                  [&monitorId](const WallpaperProfile& p) {
                                      return p.monitorId == monitorId;
                                  }),
                   profiles.end());
}

// Replaces every monitor's profile with its own copy of profileTemplate
// (monitorId overwritten per target) — used when settings.syncMonitors is
// on, so assignSingle/assignPlaylist/clearAssignment (an empty
// playlistPaths/path template, effectively) end up applying to every
// connected monitor at once instead of just the one the caller named, per
// issue #71.
//
// profileTemplate is taken by value rather than by reference deliberately:
// updateSettings' syncMonitors-toggled-on handling calls this with a
// reference into settings.profiles itself (the primary's current
// profile), and clearProfilesForMonitor() below mutates that very vector
// — a by-reference parameter would dangle the moment the loop clears
// whichever monitor that source profile originally belonged to.
void applyProfileToEveryMonitor(Settings& settings, WallpaperProfile profileTemplate,
                                const std::vector<MonitorInfo>& monitors) {
    for (const MonitorInfo& monitor : monitors) {
        clearProfilesForMonitor(settings, monitor.id);
        WallpaperProfile profile = profileTemplate;
        profile.monitorId = monitor.id;
        settings.profiles.push_back(profile);
    }
}

// clearAssignment's syncMonitors counterpart to applyProfileToEveryMonitor
// above — clears every monitor rather than assigning them all the same
// profile.
void clearEveryMonitor(Settings& settings, const std::vector<MonitorInfo>& monitors) {
    for (const MonitorInfo& monitor : monitors) {
        clearProfilesForMonitor(settings, monitor.id);
    }
}

void requireKnownMonitorId(const std::vector<MonitorInfo>& monitors, const std::string& monitorId) {
    const bool found =
        std::any_of(monitors.begin(), monitors.end(),
                    [&monitorId](const MonitorInfo& monitor) { return monitor.id == monitorId; });
    if (!found) {
        throw std::invalid_argument("unknown monitorId: " + monitorId);
    }
}

const LibraryEntry& requireLibraryEntry(const std::vector<LibraryEntry>& entries,
                                        const std::string& id) {
    const LibraryEntry* entry = findEntry(entries, id);
    if (entry == nullptr) {
        throw std::invalid_argument("unknown wallpaper id: " + id);
    }
    return *entry;
}

// AddWallpaperDialog.tsx's onImport contract (settings-ui/) is: resolve
// null only for a cancelled picker, throw for an actual import failure —
// so it can tell "the user backed out" apart from "something went
// wrong" and show a message that isn't just misleadingly generic. Each
// case here names the real reason instead of leaving the caller to
// guess from a bare failure.
std::string importErrorMessage(ImportError error, const std::string& title) {
    switch (error) {
        case ImportError::TitleEmpty:
            return "Title can't be empty.";
        case ImportError::InvalidTitle:
            return "\"" + title + "\" isn't a valid title.";
        case ImportError::SourceNotFound:
            return "The selected file couldn't be found.";
        case ImportError::UnsupportedFileType:
            return "That file type isn't supported.";
        case ImportError::WebMissingIndexHtml:
            return "That folder or .zip doesn't have an index.html at its root.";
        case ImportError::DestinationAlreadyExists:
            return "A wallpaper named \"" + title + "\" already exists.";
        case ImportError::CopyFailed:
            return "Failed to copy the file into Umbra's library.";
        case ImportError::None:
            break;
    }
    return "Import failed.";
}

std::string urlProblemMessage(UrlProblem problem) {
    switch (problem) {
        case UrlProblem::Empty:
            return "Enter a link to download.";
        case UrlProblem::TooLong:
            return "That link is too long.";
        case UrlProblem::UnsupportedScheme:
            return "Only http:// and https:// links can be downloaded.";
        case UrlProblem::Malformed:
        case UrlProblem::None:
            break;
    }
    return "That doesn't look like a valid link.";
}

// The phase names settings-ui's UrlImportStatus uses.
const char* downloadPhaseName(DownloadPhase phase) {
    switch (phase) {
        case DownloadPhase::PreparingTools:
            return "preparing";
        case DownloadPhase::Downloading:
            return "downloading";
        case DownloadPhase::Processing:
            return "processing";
        case DownloadPhase::Finished:
            return "done";
        case DownloadPhase::Failed:
            return "failed";
        case DownloadPhase::Cancelled:
            return "cancelled";
        case DownloadPhase::Idle:
            break;
    }
    return "idle";
}

// Error codes settings-ui translates (UrlImportError in types.ts).
const char* downloadErrorName(DownloadError error) {
    switch (error) {
        case DownloadError::ToolSetupFailed:
            return "toolSetupFailed";
        case DownloadError::NetworkFailed:
            return "networkFailed";
        case DownloadError::SiteFailed:
            return "siteFailed";
        case DownloadError::TooLarge:
            return "tooLarge";
        case DownloadError::UnsupportedMedia:
            return "unsupportedMedia";
        case DownloadError::None:
            break;
    }
    return "networkFailed";
}

// The playback fields assignSingle/assignPlaylist share. volume/muted/
// playbackSpeed are optional (an older settings-ui build doesn't send
// them) and fall back to the dialog's remembered defaults / normal speed,
// but whatever *is* sent is range-checked here rather than trusted (#120/
// #121): unlike fpsCap's long-standing unchecked .get<int>(), a negative
// volume or a zero/negative speed would reach the audio pipeline and the
// decoder clock as-is.
struct PlaybackParams {
    int fpsCap = 60;
    int volume = kMaxVolume;
    bool muted = false;
    double playbackSpeed = 1.0;
};

PlaybackParams parsePlaybackParams(const json& params, const Settings& settings) {
    PlaybackParams result;
    result.fpsCap = params.at("fpsCap").get<int>();
    result.volume = settings.defaultVolume;
    result.muted = settings.defaultMuted;

    if (params.contains("volume")) {
        const json& volume = params.at("volume");
        // is_number_integer, not just is_number: .get<int>() would
        // silently truncate a fractional 50.9 instead of rejecting it.
        if (!volume.is_number_integer() || !isValidVolume(volume.get<int>())) {
            throw std::invalid_argument("volume must be an integer from 0 to 100");
        }
        result.volume = volume.get<int>();
    }
    if (params.contains("muted")) {
        result.muted = params.at("muted").get<bool>();
    }
    if (params.contains("playbackSpeed")) {
        const json& speed = params.at("playbackSpeed");
        if (!speed.is_number() || !isValidPlaybackSpeed(speed.get<double>())) {
            throw std::invalid_argument("playbackSpeed must be between 0.25 and 2");
        }
        result.playbackSpeed = speed.get<double>();
    }
    return result;
}

void applyPlaybackParams(WallpaperProfile& profile, const PlaybackParams& playback) {
    profile.fpsCap = playback.fpsCap;
    profile.volume = playback.volume;
    profile.muted = playback.muted;
    profile.playbackSpeed = playback.playbackSpeed;
}

// The assign dialog seeds its volume slider for a not-yet-assigned monitor
// from these (#120), so the last value the user actually saved is what
// they're offered next time rather than a fixed 100%.
void rememberPlaybackDefaults(Settings& settings, const PlaybackParams& playback) {
    settings.defaultVolume = playback.volume;
    settings.defaultMuted = playback.muted;
}

}  // namespace

UiBridge::UiBridge(IUiBridgeHost& host) : host_(host) {}

json UiBridge::takeUrlImportStatus() {
    const DownloadStatus status = host_.urlDownloadStatus();
    json reply{{"phase", downloadPhaseName(status.phase)}};
    if (status.fraction) {
        reply["fraction"] = *status.fraction;
    } else {
        reply["fraction"] = nullptr;
    }

    switch (status.phase) {
        case DownloadPhase::Idle:
        case DownloadPhase::PreparingTools:
        case DownloadPhase::Downloading:
        case DownloadPhase::Processing:
            return reply;
        case DownloadPhase::Finished: {
            const std::string title = std::exchange(pendingUrlImportTitle_, {});
            const ImportResult imported = host_.library().import(title, status.file);
            host_.discardUrlDownload();
            if (!imported.success) {
                reply["phase"] = "failed";
                reply["error"] = "importFailed";
                reply["detail"] = importErrorMessage(imported.error, title);
                return reply;
            }
            const std::filesystem::path contentDir = host_.library().pathForTitle(title);
            host_.generateThumbnail(title, imported.profile.type, contentDir);
            const std::filesystem::path thumbnailPath =
                host_.library().thumbnailPathForTitle(title);
            std::error_code thumbnailEc;
            reply["item"] = libraryEntryToJson(LibraryEntry{
                title, imported.profile.type, contentDir,
                std::filesystem::exists(thumbnailPath, thumbnailEc) ? thumbnailPath
                                                                    : std::filesystem::path{}});
            return reply;
        }
        case DownloadPhase::Failed:
            reply["error"] = downloadErrorName(status.error);
            reply["detail"] = status.errorDetail;
            break;
        case DownloadPhase::Cancelled:
            break;
    }
    pendingUrlImportTitle_.clear();
    host_.discardUrlDownload();
    return reply;
}

std::string UiBridge::buildThemeChangedEvent(const std::string& theme) {
    return json{{"event", "themeChanged"}, {"payload", theme}}.dump();
}

std::string UiBridge::resolveTheme(const std::string& themeOverride, const std::string& osTheme) {
    return themeOverride == "system" ? osTheme : themeOverride;
}

std::string UiBridge::resolveLanguage(const std::string& languageOverride,
                                      const std::string& osLanguage) {
    return languageOverride == "system" ? osLanguage : languageOverride;
}

std::string UiBridge::handleRequest(const std::string& rawRequestJson) {
    json id = nullptr;
    try {
        const json request = json::parse(rawRequestJson);
        id = request.at("id");
        const std::string method = request.at("method").get<std::string>();
        const json params = request.contains("params") ? request.at("params") : json::object();

        json result;
        if (method == "getMonitors") {
            // Canonical order (primary first, then ascending x/y), not
            // whatever order the OS happened to enumerate them in — the
            // frontend derives each monitor's displayIndex from this
            // array's position (App.tsx). Purely a display convenience:
            // assignments are matched by each monitor's stable id
            // (WallpaperProfile::monitorId), not by position, so this
            // ordering has no bearing on which wallpaper applies where.
            result = monitorsToJson(canonicalMonitorOrder(host_.monitors()));
        } else if (method == "getLibrary") {
            result = libraryToJson(host_.library().list());
        } else if (method == "getAssignment") {
            const std::string monitorId = params.at("monitorId").get<std::string>();
            const auto monitors = host_.monitors();
            const auto assignments = assignProfilesToMonitors(monitors, host_.settings().profiles);
            const WallpaperProfile* profile = nullptr;
            for (const auto& assignment : assignments) {
                if (assignment.monitor.id == monitorId) {
                    profile = assignment.profile;
                    break;
                }
            }
            result = assignmentToJson(profile);
        } else if (method == "getSettings") {
            result = settingsToJson(host_.settings());
        } else if (method == "getTheme") {
            // Deliberately the raw OS theme, not resolveTheme()'d against
            // themeOverride: settings-ui/'s useSystemTheme.ts keeps its own
            // live OS-theme state and applies the override client-side, so
            // switching the override back to "system" reflects the current
            // OS theme immediately rather than a stale resolved snapshot
            // from whenever this was last called.
            result = host_.currentTheme();
        } else if (method == "getLanguage") {
            // Same "raw OS value, unresolved" contract as getTheme above —
            // settings-ui/src/i18n resolves languageOverride client-side.
            result = host_.currentLanguage();
        } else if (method == "getAppVersion") {
            result = host_.currentVersion();
        } else if (method == "checkForUpdate") {
            result = updateCheckResultToJson(host_.checkForUpdate());
        } else if (method == "startUrlImport") {
            const std::string title = params.at("title").get<std::string>();
            const std::string url = params.at("url").get<std::string>();
            // Checked before downloading anything: a taken title should
            // fail now, not after a 500 MB download.
            if (const ImportError titleError = host_.library().checkNewTitle(title);
                titleError != ImportError::None) {
                throw std::invalid_argument(importErrorMessage(titleError, title));
            }
            if (const UrlProblem problem = checkDownloadUrl(url); problem != UrlProblem::None) {
                throw std::invalid_argument(urlProblemMessage(problem));
            }
            // An earlier download nobody collected the result of (its
            // Settings page was closed mid-download) mustn't block this
            // one forever.
            host_.discardUrlDownload();
            if (!host_.startUrlDownload(url)) {
                throw std::invalid_argument("Another download is still in progress.");
            }
            pendingUrlImportTitle_ = title;
            result = nullptr;
        } else if (method == "getUrlImportStatus") {
            result = takeUrlImportStatus();
        } else if (method == "cancelUrlImport") {
            host_.cancelUrlDownload();
            result = nullptr;
        } else if (method == "applyUpdate") {
            const std::string downloadUrl = params.at("downloadUrl").get<std::string>();
            result = host_.applyUpdate(downloadUrl);
        } else if (method == "assignSingle") {
            const std::string monitorId = params.at("monitorId").get<std::string>();
            const std::string wallpaperId = params.at("wallpaperId").get<std::string>();
            const PlaybackParams playback = parsePlaybackParams(params, host_.settings());

            const auto monitors = host_.monitors();
            requireKnownMonitorId(monitors, monitorId);
            // Named rather than chained directly into requireLibraryEntry():
            // that would bind entry to a reference into a temporary
            // std::vector destroyed at the end of this statement, leaving
            // entry dangling for every use below it.
            const auto libraryEntries = host_.library().list();
            const LibraryEntry& entry = requireLibraryEntry(libraryEntries, wallpaperId);

            WallpaperProfile profile;
            profile.path = entry.path.string();
            profile.type = entry.type;
            applyPlaybackParams(profile, playback);
            rememberPlaybackDefaults(host_.settings(), playback);

            if (host_.settings().syncMonitors) {
                applyProfileToEveryMonitor(host_.settings(), profile, monitors);
            } else {
                profile.monitorId = monitorId;
                clearProfilesForMonitor(host_.settings(), monitorId);
                host_.settings().profiles.push_back(profile);
            }
            host_.persistSettingsAndRebuildMonitorHosts();
            result = nullptr;
        } else if (method == "assignPlaylist") {
            const std::string monitorId = params.at("monitorId").get<std::string>();
            const json playlistJson = params.at("playlist");
            const PlaybackParams playback = parsePlaybackParams(params, host_.settings());

            const auto monitors = host_.monitors();
            requireKnownMonitorId(monitors, monitorId);
            const auto libraryEntries = host_.library().list();

            std::vector<std::string> playlistPaths;
            WallpaperType firstType = WallpaperType::Video;
            for (const auto& wallpaperIdJson : playlistJson.at("wallpaperIds")) {
                const LibraryEntry& entry =
                    requireLibraryEntry(libraryEntries, wallpaperIdJson.get<std::string>());
                if (playlistPaths.empty()) {
                    firstType = entry.type;
                }
                playlistPaths.push_back(entry.path.string());
            }
            if (playlistPaths.empty()) {
                throw std::invalid_argument("a playlist needs at least one wallpaper");
            }
            const int intervalSeconds = playlistJson.at("intervalSeconds").get<int>();
            const PlaylistMode mode =
                playlistModeFromString(playlistJson.at("mode").get<std::string>());

            WallpaperProfile profile;
            profile.path = playlistPaths.front();
            profile.type = firstType;
            applyPlaybackParams(profile, playback);
            profile.playlistPaths = std::move(playlistPaths);
            profile.playlistIntervalSeconds = intervalSeconds;
            profile.playlistMode = mode;
            rememberPlaybackDefaults(host_.settings(), playback);

            if (host_.settings().syncMonitors) {
                applyProfileToEveryMonitor(host_.settings(), profile, monitors);
            } else {
                profile.monitorId = monitorId;
                clearProfilesForMonitor(host_.settings(), monitorId);
                host_.settings().profiles.push_back(profile);
            }
            host_.persistSettingsAndRebuildMonitorHosts();
            result = nullptr;
        } else if (method == "clearAssignment") {
            const std::string monitorId = params.at("monitorId").get<std::string>();
            const auto monitors = host_.monitors();
            requireKnownMonitorId(monitors, monitorId);
            if (host_.settings().syncMonitors) {
                clearEveryMonitor(host_.settings(), monitors);
            } else {
                clearProfilesForMonitor(host_.settings(), monitorId);
            }
            host_.persistSettingsAndRebuildMonitorHosts();
            result = nullptr;
        } else if (method == "importWallpaper") {
            const std::string title = params.at("title").get<std::string>();
            const WallpaperType type =
                wallpaperTypeFromString(params.at("type").get<std::string>());

            const std::filesystem::path sourcePath = host_.pickImportSource(type);
            if (sourcePath.empty()) {
                result = nullptr;  // user cancelled the picker
            } else {
                const ImportResult imported = host_.library().import(title, sourcePath);
                if (imported.success) {
                    const std::filesystem::path contentDir = host_.library().pathForTitle(title);
                    // Generated synchronously so the very first response
                    // (not just a later getLibrary() call) already carries
                    // a thumbnailUrl, matching how the mock bridge's
                    // importWallpaper behaves in settings-ui/'s dev mode.
                    host_.generateThumbnail(title, imported.profile.type, contentDir);
                    const std::filesystem::path thumbnailPath =
                        host_.library().thumbnailPathForTitle(title);
                    std::error_code thumbnailEc;
                    result = libraryEntryToJson(
                        LibraryEntry{title, imported.profile.type, contentDir,
                                     std::filesystem::exists(thumbnailPath, thumbnailEc)
                                         ? thumbnailPath
                                         : std::filesystem::path{}});
                } else {
                    throw std::invalid_argument(importErrorMessage(imported.error, title));
                }
            }
        } else if (method == "renameWallpaper") {
            const std::string oldTitle = params.at("id").get<std::string>();
            const std::string newTitle = params.at("newTitle").get<std::string>();
            if (host_.library().rename(oldTitle, newTitle)) {
                bool affectedAnyProfile = false;
                for (auto& profile : host_.settings().profiles) {
                    if (titleOf(profile.path) == oldTitle) {
                        affectedAnyProfile = true;
                    }
                    profile.path = renamedPath(profile.path, oldTitle, newTitle);
                    for (auto& path : profile.playlistPaths) {
                        if (titleOf(path) == oldTitle) {
                            affectedAnyProfile = true;
                        }
                        path = renamedPath(path, oldTitle, newTitle);
                    }
                }
                // A rename that didn't touch any monitor's actual
                // assignment doesn't need every render host rebuilt —
                // that restarts playback everywhere, per
                // rebuildMonitorHosts()'s own doc comment.
                if (affectedAnyProfile) {
                    host_.persistSettingsAndRebuildMonitorHosts();
                } else {
                    host_.persistSettings();
                }
            }
            result = nullptr;
        } else if (method == "removeWallpaper") {
            const std::string removedId = params.at("id").get<std::string>();
            if (host_.library().remove(removedId)) {
                bool affectedAnyProfile = false;
                auto& profiles = host_.settings().profiles;
                for (auto& profile : profiles) {
                    auto& paths = profile.playlistPaths;
                    const size_t sizeBefore = paths.size();
                    paths.erase(std::remove_if(
                                    paths.begin(), paths.end(),
                                    [&](const std::string& p) { return titleOf(p) == removedId; }),
                                paths.end());
                    if (paths.size() != sizeBefore) {
                        affectedAnyProfile = true;
                    }
                    if (!paths.empty() && titleOf(profile.path) == removedId) {
                        affectedAnyProfile = true;
                        profile.path = paths.front();
                    }
                }
                const size_t profileCountBefore = profiles.size();
                profiles.erase(std::remove_if(profiles.begin(), profiles.end(),
                                              [&](const WallpaperProfile& p) {
                                                  if (p.isPlaylist()) {
                                                      return p.playlistPaths.empty();
                                                  }
                                                  return titleOf(p.path) == removedId;
                                              }),
                               profiles.end());
                if (profiles.size() != profileCountBefore) {
                    affectedAnyProfile = true;
                }

                if (affectedAnyProfile) {
                    host_.persistSettingsAndRebuildMonitorHosts();
                } else {
                    host_.persistSettings();
                }
            }
            result = nullptr;
        } else if (method == "updateSettings") {
            // Validated before any field below is mutated on the live
            // Settings&: throwing partway through, after some earlier
            // field already changed the in-memory settings but before
            // persistSettings() runs, would leave that field silently
            // unpersisted and inconsistent with disk until some later,
            // unrelated change happens to persist it.
            if (params.contains("themeOverride")) {
                const std::string newValue = params.at("themeOverride").get<std::string>();
                if (newValue != "system" && newValue != "light" && newValue != "dark") {
                    throw std::invalid_argument("themeOverride must be system, light, or dark");
                }
            }
            if (params.contains("languageOverride")) {
                const std::string newValue = params.at("languageOverride").get<std::string>();
                if (!isKnownLanguageOverride(newValue)) {
                    throw std::invalid_argument("unknown languageOverride: " + newValue);
                }
            }
            if (params.contains("reducedFpsCap")) {
                const int newValue = params.at("reducedFpsCap").get<int>();
                if (newValue <= 0) {
                    throw std::invalid_argument("reducedFpsCap must be positive");
                }
            }
            if (params.contains("pauseBelowBatteryPercent")) {
                const int newValue = params.at("pauseBelowBatteryPercent").get<int>();
                if (newValue != -1 && (newValue < 0 || newValue > 100)) {
                    throw std::invalid_argument(
                        "pauseBelowBatteryPercent must be -1 (disabled) or 0-100");
                }
            }

            Settings& settings = host_.settings();
            bool needsRebuild = false;
            if (params.contains("launchOnStartup")) {
                settings.launchOnStartup = params.at("launchOnStartup").get<bool>();
            }
            if (params.contains("pauseOnFullscreen")) {
                settings.pauseOnFullscreen = params.at("pauseOnFullscreen").get<bool>();
            }
            if (params.contains("pauseOnBattery")) {
                settings.pauseOnBattery = params.at("pauseOnBattery").get<bool>();
            }
            if (params.contains("pauseOnBatterySaver")) {
                settings.pauseOnBatterySaver = params.at("pauseOnBatterySaver").get<bool>();
            }
            if (params.contains("reducedFpsCap")) {
                // Already validated above, before any field was mutated.
                settings.reducedFpsCap = params.at("reducedFpsCap").get<int>();
            }
            if (params.contains("pauseBelowBatteryPercent")) {
                // Already validated above, before any field was mutated.
                settings.pauseBelowBatteryPercent =
                    params.at("pauseBelowBatteryPercent").get<int>();
            }
            if (params.contains("syncLockScreen")) {
                settings.syncLockScreen = params.at("syncLockScreen").get<bool>();
            }
            if (params.contains("themeOverride")) {
                // Already validated above, before any field was mutated.
                settings.themeOverride = params.at("themeOverride").get<std::string>();
            }
            if (params.contains("languageOverride")) {
                // Already validated above, before any field was mutated.
                settings.languageOverride = params.at("languageOverride").get<std::string>();
            }
            if (params.contains("syncMonitors")) {
                const bool newValue = params.at("syncMonitors").get<bool>();
                if (newValue && !settings.syncMonitors) {
                    // Turning it on: copy whichever monitor is currently
                    // primary's current assignment to every other monitor,
                    // so this has an immediate, predictable effect rather
                    // than silently doing nothing until some monitor's
                    // assignment next happens to change. Found by the
                    // monitor's stable id, not a recomputed index, so a
                    // hotplug/reorder since that profile was assigned
                    // doesn't make this copy the wrong wallpaper.
                    const auto monitors = host_.monitors();
                    const auto primaryMonitor =
                        std::find_if(monitors.begin(), monitors.end(),
                                     [](const MonitorInfo& m) { return m.isPrimary; });
                    const auto primaryProfile =
                        primaryMonitor == monitors.end()
                            ? settings.profiles.end()
                            : std::find_if(settings.profiles.begin(), settings.profiles.end(),
                                           [&](const WallpaperProfile& p) {
                                               return p.monitorId == primaryMonitor->id;
                                           });
                    if (primaryProfile != settings.profiles.end()) {
                        applyProfileToEveryMonitor(settings, *primaryProfile, monitors);
                    } else {
                        clearEveryMonitor(settings, monitors);
                    }
                    needsRebuild = true;
                }
                settings.syncMonitors = newValue;
            }
            if (needsRebuild) {
                host_.persistSettingsAndRebuildMonitorHosts();
            } else {
                host_.persistSettings();
            }
            result = nullptr;
        } else {
            throw std::invalid_argument("unknown method: " + method);
        }

        return json{{"id", id}, {"result", result}}.dump();
    } catch (const std::exception& e) {
        return json{{"id", id}, {"error", std::string(e.what())}}.dump();
    }
}

}  // namespace umbra
