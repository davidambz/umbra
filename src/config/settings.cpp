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

#include "config/settings.h"

#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <system_error>

namespace umbra {

using json = nlohmann::json;

Settings Settings::loadFromString(const std::string& text) {
    Settings settings;
    if (text.empty()) {
        return settings;
    }

    // A hand-edited or partially-written settings.json (invalid JSON syntax,
    // or an unrecognized "type"/"playlistMode" enum value) must not take the
    // whole process down before any UI shows. Fall back to defaults instead
    // — the user loses their saved wallpaper assignments, but the app still
    // starts and they can reconfigure it, rather than the app being
    // permanently unlaunchable until they find and fix/delete the file.
    try {
        const json root = json::parse(text);
        settings.launchOnStartup = root.value("launchOnStartup", settings.launchOnStartup);
        settings.pauseOnFullscreen = root.value("pauseOnFullscreen", settings.pauseOnFullscreen);
        settings.pauseOnBattery = root.value("pauseOnBattery", settings.pauseOnBattery);
        settings.pauseOnBatterySaver =
            root.value("pauseOnBatterySaver", settings.pauseOnBatterySaver);
        settings.reducedFpsCap = root.value("reducedFpsCap", settings.reducedFpsCap);
        settings.pauseBelowBatteryPercent =
            root.value("pauseBelowBatteryPercent", settings.pauseBelowBatteryPercent);
        settings.syncLockScreen = root.value("syncLockScreen", settings.syncLockScreen);
        settings.syncMonitors = root.value("syncMonitors", settings.syncMonitors);
        settings.themeOverride = root.value("themeOverride", settings.themeOverride);
        settings.languageOverride = root.value("languageOverride", settings.languageOverride);
        settings.defaultVolume = clampVolume(root.value("defaultVolume", settings.defaultVolume));
        settings.defaultMuted = root.value("defaultMuted", settings.defaultMuted);

        if (root.contains("profiles")) {
            for (const auto& item : root.at("profiles")) {
                // Recover per-profile, not per-file: one entry with a bad
                // "type"/"playlistMode" shouldn't discard every other
                // already-parsed profile (and the top-level fields above)
                // along with it.
                try {
                    WallpaperProfile profile;
                    profile.path = item.value("path", "");
                    profile.type =
                        wallpaperTypeFromString(item.value("type", std::string("video")));
                    profile.monitorId = item.value("monitorId", std::string());
                    profile.fpsCap = item.value("fpsCap", 60);
                    // Clamped rather than rejected: an out-of-range value
                    // here can only come from a hand-edited file, and
                    // dropping the whole profile over it would be harsher
                    // than snapping it to the nearest valid setting.
                    profile.volume = clampVolume(item.value("volume", profile.volume));
                    profile.muted = item.value("muted", profile.muted);
                    profile.playbackSpeed =
                        clampPlaybackSpeed(item.value("playbackSpeed", profile.playbackSpeed));
                    profile.playlistPaths = item.value("playlistPaths", std::vector<std::string>{});
                    profile.playlistIntervalSeconds = item.value("playlistIntervalSeconds", 300);
                    profile.playlistMode = playlistModeFromString(
                        item.value("playlistMode", std::string("sequential")));
                    settings.profiles.push_back(profile);
                } catch (const std::exception&) {
                    continue;
                }
            }
        }

        return settings;
    } catch (const std::exception&) {
        return Settings{};
    }
}

std::string Settings::toJsonString() const {
    json root;
    root["launchOnStartup"] = launchOnStartup;
    root["pauseOnFullscreen"] = pauseOnFullscreen;
    root["pauseOnBattery"] = pauseOnBattery;
    root["pauseOnBatterySaver"] = pauseOnBatterySaver;
    root["reducedFpsCap"] = reducedFpsCap;
    root["pauseBelowBatteryPercent"] = pauseBelowBatteryPercent;
    root["syncLockScreen"] = syncLockScreen;
    root["syncMonitors"] = syncMonitors;
    root["themeOverride"] = themeOverride;
    root["languageOverride"] = languageOverride;
    root["defaultVolume"] = defaultVolume;
    root["defaultMuted"] = defaultMuted;

    json profilesJson = json::array();
    for (const auto& profile : profiles) {
        json profileJson;
        profileJson["path"] = profile.path;
        profileJson["type"] = toString(profile.type);
        profileJson["monitorId"] = profile.monitorId;
        profileJson["fpsCap"] = profile.fpsCap;
        profileJson["volume"] = profile.volume;
        profileJson["muted"] = profile.muted;
        profileJson["playbackSpeed"] = profile.playbackSpeed;
        profileJson["playlistPaths"] = profile.playlistPaths;
        profileJson["playlistIntervalSeconds"] = profile.playlistIntervalSeconds;
        profileJson["playlistMode"] = toString(profile.playlistMode);
        profilesJson.push_back(profileJson);
    }
    root["profiles"] = profilesJson;

    return root.dump(2);
}

Settings Settings::loadFromFile(const std::string& path) {
    std::ifstream file(path);
    if (!file.is_open()) {
        return Settings{};
    }
    std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return loadFromString(content);
}

void Settings::saveToFile(const std::string& path) const {
    // Write to a temp file first and only rename it over the real path once
    // the write has fully succeeded, so a crash, forced shutdown, or full
    // disk mid-write leaves the previous settings.json intact instead of a
    // truncated one (which loadFromString would otherwise have to recover
    // from by discarding everything).
    const std::string tempPath = path + ".tmp";

    {
        std::ofstream file(tempPath, std::ios::trunc);
        file << toJsonString();
        file.flush();
        if (!file.good()) {
            return;
        }
    }

    std::error_code error;
    std::filesystem::rename(tempPath, path, error);
    if (error) {
        std::filesystem::remove(tempPath, error);
    }
}

}  // namespace umbra
