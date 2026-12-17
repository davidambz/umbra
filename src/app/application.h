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

#include <windows.h>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "app/autostart.h"
#include "app/updater.h"
#include "app/win32_registry_api.h"
#include "config/settings.h"
#include "desktop/lock_screen_sync.h"
#include "desktop/monitor_manager.h"
#include "desktop/win32_lock_screen_api.h"
#include "desktop/win32_monitor_enumerator.h"
#include "desktop/win32_workerw_api.h"
#include "desktop/workerw_host.h"
#include "download/url_downloader.h"
#include "download/win32_process_runner.h"
#include "download/win_http_transport.h"
#include "library/library_manager.h"
#include "power/fullscreen_watcher.h"
#include "power/power_watcher.h"
#include "power/win32_fullscreen_api.h"
#include "power/win32_power_api.h"
#include "ui/ui_bridge.h"

namespace umbra {

class MonitorHost;
class SettingsWindow;

// The main orchestrator (per ARCHITECTURE.md's "Main App" box): the only
// layer that wires the core (Settings, WallpaperProfile, MonitorManager's
// diffing) together with every Windows-only adapter (WorkerWHost,
// RenderSurface/Compositor, the three engines, the power/fullscreen
// watchers, the tray icon, autostart). Windows-only, verified manually
// against a live desktop session (see TESTING.md) — the pieces of its
// decision logic worth unit-testing on their own (monitor_assignment,
// render_policy, Autostart) already are.
class Application : public IUiBridgeHost {
   public:
    // settingsPath is where Settings persists (e.g.
    // %LOCALAPPDATA%\Umbra\settings.json); storageRoot is where
    // LibraryManager keeps imported wallpapers (e.g.
    // %LOCALAPPDATA%\Umbra\Wallpapers).
    Application(std::filesystem::path settingsPath, std::filesystem::path storageRoot);
    ~Application() override;

    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    // Loads Settings, creates the hidden message window + tray icon,
    // spawns WorkerW, and creates one render host per connected monitor
    // that has a wallpaper assigned. Returns false if any unrecoverable
    // step fails (e.g. WorkerW couldn't be spawned).
    bool initialize(HINSTANCE instance);

    // Runs the Win32 message loop until "Quit" is chosen from the tray
    // menu. Returns the process exit code.
    int run();

    // Creates (or shows, if already created) the native Settings window.
    // Called both from the tray (double-click / "Open Settings") and by
    // main.cpp right after a non-autostart launch finishes initializing.
    void openSettingsWindow();

    // Finds an already-running instance's message window (by class name —
    // see kMessageWindowClassName in application.cpp) and asks it to open
    // its Settings window, mirroring a tray double-click. Called from
    // main.cpp when CreateMutexW finds another instance already holds the
    // single-instance mutex; a no-op if no such window is found.
    static void notifyRunningInstance();

    // IUiBridgeHost — lets ui_bridge (#9) read/mutate live app state on
    // behalf of settings-ui/ without that dispatch logic needing to know
    // it's talking to *this* orchestrator specifically.
    Settings& settings() override { return settings_; }
    LibraryManager& library() override { return libraryManager_; }
    std::vector<MonitorInfo> monitors() override { return monitorManager_.monitors(); }
    std::string currentTheme() override;
    std::string currentLanguage() override;
    void persistSettings() override;
    void persistSettingsAndRebuildMonitorHosts() override;
    std::filesystem::path pickImportSource(WallpaperType type) override;
    void generateThumbnail(const std::string& title, WallpaperType type,
                           const std::filesystem::path& contentDir) override;
    std::string currentVersion() override;
    UpdateCheckResult checkForUpdate() override;
    bool applyUpdate(const std::string& downloadUrl) override;
    bool startUrlDownload(const std::string& url) override;
    DownloadStatus urlDownloadStatus() override;
    void cancelUrlDownload() override;
    void discardUrlDownload() override;

   private:
    static LRESULT CALLBACK staticWndProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT handleMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam);

    void onTick();
    void advancePlaylistRotations(double elapsedSeconds);
    void onDisplayChange();
    void rebuildMonitorHosts();
    // Redoes every video thumbnail once if they predate kThumbnailVersion.
    void refreshOutdatedThumbnails();
    void rebuildMonitorHostsFromCurrentMonitorList();
    void applyRenderPolicies();
    void setAllPaused(bool paused);
    void quit();
    void addTrayIcon();
    void syncLockScreenIfPrimary(const MonitorHost& host, WallpaperType type,
                                 const std::filesystem::path& contentDir);
    void syncLockScreenFromPrimaryAssignment();
    // Tears down host's current renderSurface/compositor/engine/webEngine
    // (if any) and recreates them for (dir, type). Returns false, leaving
    // the host without an engine, if the content can't be resolved or
    // engine construction throws. Shared by
    // rebuildMonitorHostsFromCurrentMonitorList(), advancePlaylistRotations(),
    // and recreateRenderPipelineForHost().
    bool rebuildHostEngine(MonitorHost& host, const std::filesystem::path& dir, WallpaperType type);
    // Recreates host's renderSurface/compositor/engine in place (window and
    // WorkerW attachment untouched) for whatever content is currently
    // active on it — called from onTick() when Compositor::draw() reports
    // the GPU device was removed/reset (#128), since only the D3D device
    // was lost, not the window.
    void recreateRenderPipelineForHost(MonitorHost& host);
    // Calls recreateRenderPipelineForHost() and, if it still leaves the
    // host without an engine, arms deviceLostCooldownSeconds so onTick()
    // retries later instead of leaving the monitor blank forever.
    void attemptRenderPipelineRecovery(MonitorHost& host);
    // Spawns a detached background thread that checks for an update and,
    // if one is found, notifies via a tray balloon and silently applies
    // it (see updater_) — called once at startup and again on a periodic
    // timer (kUpdateCheckTimerId). Never blocks the message loop; the
    // language it resolves for the balloon text is captured by value
    // before the thread starts rather than read from settings_ off the
    // main thread.
    void checkForUpdatesInBackground();

    std::filesystem::path settingsPath_;
    Settings settings_;
    LibraryManager libraryManager_;

    HINSTANCE instance_ = nullptr;
    HWND messageWindow_ = nullptr;
    // The registered "TaskbarCreated" message id, broadcast by Explorer to
    // every top-level window when it restarts — the standard way a Win32
    // app detects that restart and knows to re-add its tray icon and
    // re-attach its render windows (see handleMessage()). Not a #define'd
    // WM_* constant, so it can't be a switch case label; checked
    // separately before the switch instead.
    UINT taskbarCreatedMessage_ = 0;
    struct TrayIconState;
    std::unique_ptr<TrayIconState> trayIcon_;
    std::unique_ptr<SettingsWindow> settingsWindow_;

    Win32WorkerWApi workerWApi_;
    WorkerWHost workerWHost_;

    Win32MonitorEnumerator monitorEnumerator_;
    MonitorManager monitorManager_;

    Win32FullscreenApi fullscreenApi_;
    FullscreenWatcher fullscreenWatcher_;
    Win32PowerApi powerApi_;
    PowerWatcher powerWatcher_;

    Win32RegistryApi registryApi_;
    Autostart autostart_;

    Win32LockScreenApi lockScreenApi_;
    LockScreenSync lockScreenSync_;
    // The syncLockScreen setting's value as of the last persistSettings()
    // call — lets persistSettings() tell "the user just turned this on"
    // apart from "some unrelated setting was saved while this was already
    // on," so it only calls syncLockScreenFromPrimaryAssignment() on an
    // actual false-to-true transition. Seeded from the value loaded at startup
    // in the constructor's body (not a same-line default member
    // initializer reading settings_, which would silently break if a
    // future edit reordered these two members) — not a hardcoded false,
    // so a config that already has this on doesn't look like a fresh
    // transition the first time any setting is saved.
    bool lockScreenSyncWasEnabled_ = false;

    std::vector<std::unique_ptr<MonitorHost>> monitorHosts_;
    bool manuallyPausedAll_ = false;

    // davidambz/umbra — see #37/#78. Not read from Settings: there's
    // nowhere else this app's own release repo would come from.
    Updater updater_{"davidambz", "umbra"};

    // "Add wallpaper → From a link" (#134). yt-dlp and ffmpeg live in
    // %LOCALAPPDATA%\Umbra\tools once fetched; downloads in progress in
    // %LOCALAPPDATA%\Umbra\downloads until imported. Declared after the
    // transport and runner it uses, so it's destroyed (cancelling and
    // joining any download) before them.
    WinHttpTransport downloadTransport_;
    Win32ProcessRunner processRunner_;
    UrlDownloader urlDownloader_{downloadTransport_, processRunner_,
                                 settingsPath_.parent_path() / "tools",
                                 settingsPath_.parent_path() / "downloads"};
};

}  // namespace umbra
