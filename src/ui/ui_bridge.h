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

#include <filesystem>
#include <nlohmann/json.hpp>
#include <string>

#include "config/settings.h"
#include "config/wallpaper_profile.h"
#include "desktop/monitor_manager.h"
#include "download/url_downloader.h"
#include "library/library_manager.h"

namespace umbra {

// The outcome of asking the update source (GitHub Releases) whether a
// newer build exists — see IUiBridgeHost::checkForUpdate() and #78.
// checkSucceeded is false only when the check itself couldn't complete
// (network/parse failure), independent of whether an update was found;
// error is only meaningful when checkSucceeded is false.
struct UpdateCheckResult {
    bool checkSucceeded = false;
    bool updateAvailable = false;
    std::string latestVersion;  // e.g. "0.2.0" — no leading "v"
    std::string downloadUrl;    // the installer asset's direct download URL
    std::string error;
};

// What UiBridge needs from the running app to answer a request — settings_window.*
// (#9's Windows-only half) implements this against the real Application;
// tests implement it against a fake. Keeping this interface free of Win32
// types is what makes UiBridge's request-handling logic (the actual JSON
// protocol/validation/mutation logic settings-ui/'s UiBridge contract
// needs) unit-testable without a live WebView2 host.
class IUiBridgeHost {
   public:
    virtual ~IUiBridgeHost() = default;

    virtual Settings& settings() = 0;
    virtual LibraryManager& library() = 0;
    virtual std::vector<MonitorInfo> monitors() = 0;

    // "light" or "dark", per ARCHITECTURE.md's "follows the Windows
    // system theme" requirement.
    virtual std::string currentTheme() = 0;

    // The raw OS UI language tag ("en", "pt-BR", "es", "zh-CN", "fr",
    // "ru", ...) — same "always the live OS value, unresolved against any
    // override" contract as currentTheme() above, per #95.
    virtual std::string currentLanguage() = 0;

    // Persists settings() to disk and re-applies its non-monitor-specific
    // effects live (autostart, power-throttle config) — called after any
    // request that mutates settings(), including ones that don't touch
    // any monitor's assignment (updateSettings, a rename/remove that
    // didn't affect an active assignment).
    virtual void persistSettings() = 0;

    // persistSettings(), plus rebuilding every monitor's render host —
    // called only after a request that actually changed which
    // wallpaper(s) are assigned (assignSingle/assignPlaylist/
    // clearAssignment, or a rename/remove that did affect one), since
    // that rebuild restarts playback on every monitor and shouldn't fire
    // for a change that didn't need it.
    virtual void persistSettingsAndRebuildMonitorHosts() = 0;

    // Shows a native "choose a file/folder" picker appropriate for type
    // (a single file for Video/Image, a folder or .zip for Web). Returns
    // the chosen source path, or an empty path if the user cancelled.
    // A real filesystem::path (not a UTF-8 std::string round-tripped back
    // into one) so a title/filename with non-ASCII characters — e.g. a
    // fancy Unicode separator someone's downloaded wallpaper file is
    // named with — survives intact: constructing fs::path from a narrow
    // std::string on Windows decodes it with the current C locale, not
    // UTF-8, silently mangling anything outside ASCII and making a
    // perfectly real file "not found".
    virtual std::filesystem::path pickImportSource(WallpaperType type) = 0;

    // Best-effort: generates a preview thumbnail for the wallpaper just
    // imported at contentDir (LibraryManager::pathForTitle(title)) and
    // writes it to LibraryManager::thumbnailPathForTitle(title), so it
    // shows up next time getLibrary()/importWallpaper's own response is
    // built. Needs Media Foundation (Video) or WIC (Image) — Win32-only,
    // which is why this can't just live inside LibraryManager::import()
    // itself. A no-op for Web (no single frame to grab) or on any failure;
    // never surfaced as an error to the caller.
    virtual void generateThumbnail(const std::string& title, WallpaperType type,
                                   const std::filesystem::path& contentDir) = 0;

    // UMBRA_VERSION_STRING (resources/version.h) — the version this
    // running build was compiled with, per #37/#78.
    virtual std::string currentVersion() = 0;

    // Hits GitHub Releases' "latest" endpoint and reports whether it's
    // newer than currentVersion(). Real network I/O — settings-ui calls
    // this on demand (a "Check for updates" button) and on its own
    // startup/periodic timer; ui_bridge.cpp's own tests fake this at the
    // IUiBridgeHost boundary rather than making real requests.
    virtual UpdateCheckResult checkForUpdate() = 0;

    // Downloads the installer at downloadUrl and launches it silently
    // (/VERYSILENT /SUPPRESSMSGBOXES /NORESTART) — installer/umbra.iss's
    // CloseApplications/RestartApplications directives handle closing and
    // relaunching this running process once the silent install completes.
    // Returns whether the download+launch handoff itself succeeded; a
    // successful call typically means this process is about to receive a
    // Restart Manager shutdown request.
    virtual bool applyUpdate(const std::string& downloadUrl) = 0;

    // "Add wallpaper → From a link" (#134), backed by UrlDownloader in the
    // real app. Starts downloading url (already vetted with
    // checkDownloadUrl()) on a background thread; false if a download is
    // already running.
    virtual bool startUrlDownload(const std::string& url) = 0;
    virtual DownloadStatus urlDownloadStatus() = 0;
    virtual void cancelUrlDownload() = 0;
    // Deletes an ended download's files and returns to Idle; a no-op
    // while one is still running.
    virtual void discardUrlDownload() = 0;
};

// Implements the JSON request/response protocol settings-ui/'s
// src/bridge/uiBridge.ts UiBridge interface expects from window.umbra:
// a request is `{"id": number, "method": string, "params": object}`;
// handleRequest() returns `{"id": ..., "result": ...}` on success or
// `{"id": ..., "error": "..."}` on failure. settings_window.cpp is the
// thin Windows-only layer that actually wires this to WebView2's
// WebMessageReceived/PostWebMessageAsJson.
class UiBridge {
   public:
    // host must outlive this UiBridge.
    explicit UiBridge(IUiBridgeHost& host);

    std::string handleRequest(const std::string& rawRequestJson);

    // The unsolicited event message to push when the native theme
    // changes live (settings-ui/'s onThemeChange listens for this).
    static std::string buildThemeChangedEvent(const std::string& theme);

    // themeOverride ("system"/"light"/"dark", Settings::themeOverride)
    // resolved against the raw OS theme: itself whenever it isn't "system",
    // osTheme otherwise. Used for the settings window's native title bar
    // (settings_window.cpp), which has no client-side override logic of
    // its own the way settings-ui/'s useSystemTheme.ts does — the bridge
    // protocol itself (getTheme/onThemeChange) always carries the raw OS
    // theme, deliberately unresolved; see useSystemTheme.ts's doc comment.
    static std::string resolveTheme(const std::string& themeOverride, const std::string& osTheme);

    // languageOverride ("system" or an explicit locale tag,
    // Settings::languageOverride) resolved against the raw OS UI
    // language: itself whenever it isn't "system", osLanguage otherwise.
    // Used directly by the native tray menu (src/app/application.cpp),
    // which has no client-side i18n layer of its own the way
    // settings-ui/'s src/i18n does.
    static std::string resolveLanguage(const std::string& languageOverride,
                                       const std::string& osLanguage);

   private:
    // getUrlImportStatus's half of the link import: once the download
    // has ended, imports the file under pendingUrlImportTitle_ (on this,
    // the UI thread, like every other library change) and reports the
    // outcome exactly once.
    nlohmann::json takeUrlImportStatus();

    IUiBridgeHost& host_;
    // The title startUrlImport was given, for the download in flight.
    std::string pendingUrlImportTitle_;
};

}  // namespace umbra
