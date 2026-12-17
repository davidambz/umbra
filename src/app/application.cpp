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

#include "app/application.h"

#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <future>
#include <memory>
#include <thread>
#include <utility>

#include "app/monitor_assignment.h"
#include "app/render_policy.h"
#include "app/render_tick.h"
#include "app/tray_strings.h"
#include "engines/audio_controls.h"
#include "engines/image_engine.h"
#include "engines/thumbnail_generator.h"
#include "engines/video_engine.h"
#include "engines/wallpaper_engine.h"
#include "engines/web_engine.h"
#include "engines/win32_text.h"
#include "render/compositor.h"
#include "render/render_surface.h"
#include "ui/settings_window.h"
#include "version.h"

namespace umbra {

namespace {

constexpr wchar_t kMessageWindowClassName[] = L"UmbraMessageWindow";
constexpr wchar_t kRenderWindowClassName[] = L"UmbraRenderWindow";
constexpr UINT_PTR kTickTimerId = 1;
constexpr UINT kTickIntervalMs = 16;  // ~60Hz; each host paces its own fps below this.
constexpr double kTickIntervalSeconds = kTickIntervalMs / 1000.0;
// How long to wait after a failed device-removed/reset recovery attempt
// (see Application::attemptRenderPipelineRecovery) before trying again.
constexpr double kDeviceLostRetryCooldownSeconds = 5.0;
// Per #78: re-checks for an update once a day while Umbra keeps running,
// on top of the one-shot check at startup (see initialize()) — covers
// someone who leaves the app open for days without restarting it.
constexpr UINT_PTR kUpdateCheckTimerId = 2;
constexpr UINT kUpdateCheckIntervalMs = 24u * 60u * 60u * 1000u;
constexpr UINT kTrayCallbackMessage = WM_APP + 1;
constexpr UINT kMenuOpenSettings = 1;
constexpr UINT kMenuTogglePause = 2;
constexpr UINT kMenuQuit = 3;
constexpr UINT kMenuCheckForUpdate = 4;

// Resolves a wallpaper folder's actual content file (see
// library_manager.cpp's import()): "video.<ext>"/"image.<ext>" for
// Video/Image, "index.html" for Web. Returns an empty path if the expected
// file isn't there (e.g. the folder was deleted out from under Settings).
// Takes a bare dir+type rather than a WallpaperProfile so it works equally
// for a profile's own path and for a playlist entry mid-rotation, whose
// type is re-detected fresh rather than read off the profile (see
// wallpaper_profile.h's playlistPaths comment).
std::filesystem::path resolveContentPath(const std::filesystem::path& dir, WallpaperType type) {
    if (type == WallpaperType::Web) {
        const std::filesystem::path indexHtml = dir / "index.html";
        std::error_code ec;
        return std::filesystem::exists(indexHtml, ec) ? indexHtml : std::filesystem::path{};
    }

    const std::string stem = type == WallpaperType::Video ? "video" : "image";
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (entry.path().stem() == stem) {
            return entry.path();
        }
    }
    return {};
}

// Returns an empty string (rather than a bogus quoted-empty command) if
// the running executable's own path can't be resolved — Autostart::enable()
// refuses to write an empty command to the registry.
//
// The registered command carries --autostart (parsed in main.cpp) so a
// sign-in-triggered launch stays silent instead of popping the Settings
// window like every other launch path does.
std::wstring currentExecutableCommand() {
    wchar_t buffer[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    if (length == 0 || length == MAX_PATH) {
        return L"";
    }
    return L"\"" + std::wstring(buffer, length) + L"\" --autostart";
}

std::filesystem::path currentExecutableDirectory() {
    wchar_t buffer[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    if (length == 0 || length == MAX_PATH) {
        return {};
    }
    return std::filesystem::path(buffer, buffer + length).parent_path();
}

// "light" or "dark", per ARCHITECTURE.md's "read via UISettings/registry
// (AppsUseLightTheme)". Defaults to dark if the value can't be read (a
// missing key on a very old build is more likely to mean "dark" was never
// overridden than anything else).
std::string readWindowsTheme() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0,
                      KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return "dark";
    }

    DWORD value = 0;
    DWORD size = sizeof(value);
    DWORD type = 0;
    const LONG status = RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, &type,
                                         reinterpret_cast<BYTE*>(&value), &size);
    RegCloseKey(key);

    if (status != ERROR_SUCCESS || type != REG_DWORD) {
        return "dark";
    }
    return value != 0 ? "light" : "dark";
}

// The OS UI language as a BCP-47-ish tag ("en-US", "pt-BR", "zh-CN", ...),
// per #95. Deliberately GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, ...)
// rather than GetUserDefaultLocaleName: the latter reports the Windows
// *regional format* (Region & language > formats — dates, numbers,
// currency), which can legitimately differ from the actual display
// language (e.g. UI language English, region format set to Brazil) and
// would silently mislocalize the tray menu/settings-ui to the wrong
// language for that combination. A locale name from this API is always
// plain ASCII, so this narrows each wchar_t directly rather than going
// through WideCharToMultiByte. Falls back to "en" if the call fails for
// any reason.
std::string readWindowsLanguage() {
    ULONG numLanguages = 0;
    ULONG bufferSize = 0;
    if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &numLanguages, nullptr, &bufferSize) ||
        bufferSize == 0) {
        return "en";
    }

    // A MUI_LANGUAGE_NAME buffer is a double-null-terminated MULTI_SZ list
    // of preferred languages, most-preferred first — only that first entry
    // is used here.
    std::vector<wchar_t> buffer(bufferSize);
    if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &numLanguages, buffer.data(),
                                     &bufferSize) ||
        numLanguages == 0) {
        return "en";
    }

    std::string tag;
    for (const wchar_t* c = buffer.data(); *c != L'\0'; ++c) {
        tag.push_back(static_cast<char>(*c));
    }
    return tag.empty() ? "en" : tag;
}

// Shows a native file picker (Video/Image: a single file with an
// appropriate extension filter) or folder picker (Web: a project
// folder — see AddWallpaperDialog.tsx's note that a .zip isn't offered
// through this flow). Returns the chosen path, or an empty string if the
// user cancelled or the dialog couldn't be created.
std::filesystem::path showImportPicker(WallpaperType type) {
    Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&dialog)))) {
        return {};
    }

    if (type == WallpaperType::Web) {
        DWORD options = 0;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_PICKFOLDERS);
    } else if (type == WallpaperType::Video) {
        const COMDLG_FILTERSPEC filters[] = {{L"Video files", L"*.mp4;*.webm"}};
        dialog->SetFileTypes(1, filters);
    } else {
        const COMDLG_FILTERSPEC filters[] = {
            {L"Image files", L"*.gif;*.apng;*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff"}};
        dialog->SetFileTypes(1, filters);
    }

    if (FAILED(dialog->Show(nullptr))) {
        return {};  // user cancelled
    }

    Microsoft::WRL::ComPtr<IShellItem> item;
    if (FAILED(dialog->GetResult(&item))) {
        return {};
    }

    PWSTR rawPath = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &rawPath))) {
        return {};
    }
    // Built straight from the wide string IFileOpenDialog handed back,
    // not round-tripped through a UTF-8 std::string first — fs::path's
    // narrow-string constructor decodes with the current C locale, not
    // UTF-8, which silently mangles any non-ASCII byte (a Unicode
    // separator or accented character in the file's own name is common
    // enough) and made a real, selected file register as "not found".
    const std::filesystem::path path(rawPath);
    CoTaskMemFree(rawPath);
    return path;
}

}  // namespace

// One connected monitor's live rendering pipeline: a WorkerW-attached
// render window plus whichever engine its assigned WallpaperProfile needs.
// VideoEngine/ImageEngine draw through renderSurface/compositor; WebEngine
// draws itself directly into window (see web_engine.h for why) and leaves
// renderSurface/compositor/engine null.
class MonitorHost {
   public:
    ~MonitorHost() {
        // Engines (WebEngine especially — see web_engine.h's "parentWindow
        // must outlive this WebEngine") must be torn down while window is
        // still alive; only then is it safe to destroy it. Declaration
        // order would otherwise destroy window first (member destructors
        // run in reverse declaration order, and window is declared before
        // these), so they're reset explicitly here instead of relying on
        // that order.
        webEngine.reset();
        engine.reset();
        compositor.reset();
        renderSurface.reset();
        if (window != nullptr) {
            DestroyWindow(window);
        }
    }

    MonitorInfo monitor;
    const WallpaperProfile* profile = nullptr;
    HWND window = nullptr;

    std::unique_ptr<RenderSurface> renderSurface;
    std::unique_ptr<Compositor> compositor;
    std::unique_ptr<IWallpaperEngine> engine;
    std::unique_ptr<WebEngine> webEngine;

    bool paused = false;
    bool webPauseApplied = false;
    // Same idea as webPauseApplied, for `engine` — only VideoEngine
    // actually acts on it (its audio keeps playing on its own clock
    // otherwise, #119), but it's pushed through IWallpaperEngine so this
    // doesn't need to know which engine it's holding.
    bool enginePauseApplied = false;
    // False on a mirrored secondary monitor while Settings::syncMonitors
    // is on: every monitor then plays the same video, and letting each one
    // output its soundtrack would play it several times over, slightly
    // out of step with itself.
    bool audioEnabled = true;
    // Set once a failed WebEngine has already triggered its one MessageBoxW
    // (Application::onTick()) — otherwise every tick would re-show it for
    // as long as this host lives.
    bool webEngineFailureReported = false;
    // Set once attemptRenderPipelineRecovery() fails to bring this host's
    // engine back after a device-removed/reset — onTick() retries after
    // kDeviceLostRetryCooldownSeconds instead of trying every tick or
    // giving up forever.
    bool deviceLost = false;
    double deviceLostCooldownSeconds = 0.0;
    int fpsCap = 60;
    double sinceLastRenderSeconds = 0.0;

    // Non-null only when `profile` is a playlist (see
    // WallpaperProfile::isPlaylist()) — tracks which entry is currently
    // showing and computes the next one per its rotation mode. Advanced by
    // Application::advancePlaylistRotations() based on elapsed wall time,
    // independently of paused/fps-capped rendering above.
    std::unique_ptr<PlaylistRotator> playlistRotator;
    double sincePlaylistAdvanceSeconds = 0.0;
};

struct Application::TrayIconState {
    NOTIFYICONDATAW data{};
};

namespace {

// (Re)builds the render pipeline for one already-windowed MonitorHost from
// a resolved content file, per `type`. Shared by
// rebuildMonitorHostsFromCurrentMonitorList() (fresh host, no prior engine)
// and advancePlaylistRotations() (host already torn down its previous
// engine before calling this) so the two don't duplicate this logic and
// silently drift apart.
void createEngineForHost(MonitorHost& host, const std::filesystem::path& contentPath,
                         WallpaperType type) {
    if (type == WallpaperType::Web) {
        host.webEngine = std::make_unique<WebEngine>(host.window, contentPath.string());
        host.webEngine->setBounds(host.monitor.width, host.monitor.height);
    } else {
        host.renderSurface =
            std::make_unique<RenderSurface>(host.window, host.monitor.width, host.monitor.height);
        // Cover, not Compositor's own Contain default: a desktop wallpaper
        // should fill the monitor, cropping any excess, rather than
        // letterboxing with black bars when its aspect ratio doesn't match
        // the monitor's (#117).
        host.compositor = std::make_unique<Compositor>(*host.renderSurface, FitMode::Cover);
        if (type == WallpaperType::Video) {
            auto video = std::make_unique<VideoEngine>(
                host.renderSurface->device(), contentPath.string(), host.fpsCap, host.audioEnabled);
            if (host.profile != nullptr) {
                video->setVolume(volumePercentToLinearGain(host.profile->volume));
                video->setMuted(host.profile->muted);
                video->setSpeed(host.profile->playbackSpeed);
            }
            host.engine = std::move(video);
        } else {
            host.engine =
                std::make_unique<ImageEngine>(host.renderSurface->device(), contentPath.string());
        }
        // A host can get a fresh engine while already paused (a playlist
        // entry or reassignment during a fullscreen game) — it has to
        // start out paused too, not wait for the next policy change.
        host.engine->setPaused(host.paused);
        host.enginePauseApplied = host.paused;
    }
}

}  // namespace

Application::Application(std::filesystem::path settingsPath, std::filesystem::path storageRoot)
    : settingsPath_(std::move(settingsPath)),
      settings_(Settings::loadFromFile(settingsPath_.string())),
      libraryManager_(std::move(storageRoot)),
      workerWHost_(workerWApi_),
      monitorManager_(monitorEnumerator_),
      fullscreenWatcher_(fullscreenApi_),
      powerWatcher_(
          powerApi_,
          PowerThrottleConfig{.pauseOnBattery = settings_.pauseOnBattery,
                              .pauseOnBatterySaver = settings_.pauseOnBatterySaver,
                              .reducedFpsCap = settings_.reducedFpsCap,
                              .pauseBelowBatteryPercent = settings_.pauseBelowBatteryPercent}),
      autostart_(registryApi_, currentExecutableCommand()),
      lockScreenSync_(lockScreenApi_, settingsPath_.parent_path() / "lockscreen.png") {
    // Set here rather than via a same-line default member initializer on
    // lockScreenSyncWasEnabled_ (application.h) — the constructor body
    // runs after every member is already constructed, regardless of
    // declaration order, so this can't silently start reading a not-yet-
    // loaded settings_ if the members are ever reordered.
    lockScreenSyncWasEnabled_ = settings_.syncLockScreen;
}

void Application::notifyRunningInstance() {
    // main.cpp claims the single-instance mutex before the running
    // instance's message window necessarily exists yet (it's created
    // partway through initialize(), well after that instance claimed the
    // mutex) — a launch that loses the mutex race an instant later could
    // find no window here at all. Retry briefly instead of silently giving
    // up on the first miss; initialize() finishing in under two seconds is
    // the normal case, not a generous allowance.
    HWND existing = nullptr;
    for (int attempt = 0; attempt < 20 && existing == nullptr; ++attempt) {
        existing = FindWindowW(kMessageWindowClassName, L"Umbra");
        if (existing == nullptr) {
            Sleep(100);
        }
    }
    if (existing != nullptr) {
        // Mirrors the tray icon's double-click handling in handleMessage()
        // below — reusing that path rather than inventing a second message
        // means a relaunch behaves identically to double-clicking the tray.
        PostMessageW(existing, kTrayCallbackMessage, 0, static_cast<LPARAM>(WM_LBUTTONDBLCLK));
    }
}

Application::~Application() {
    settingsWindow_.reset();
    monitorHosts_.clear();
    if (trayIcon_) {
        Shell_NotifyIconW(NIM_DELETE, &trayIcon_->data);
    }
    if (messageWindow_ != nullptr) {
        DestroyWindow(messageWindow_);
    }
}

bool Application::initialize(HINSTANCE instance) {
    instance_ = instance;

    WNDCLASSW messageClass{};
    messageClass.lpfnWndProc = &Application::staticWndProc;
    messageClass.hInstance = instance;
    messageClass.lpszClassName = kMessageWindowClassName;
    RegisterClassW(&messageClass);

    WNDCLASSW renderClass{};
    renderClass.lpfnWndProc = DefWindowProcW;
    renderClass.hInstance = instance;
    renderClass.lpszClassName = kRenderWindowClassName;
    RegisterClassW(&renderClass);

    // A real (if invisible, taskbar/Alt-Tab-excluded) top-level window,
    // *not* a message-only one (HWND_MESSAGE) — broadcast messages like
    // the registered "TaskbarCreated" below are only ever delivered to
    // top-level windows, never to message-only ones, so a message-only
    // window here would silently never learn that Explorer restarted
    // (see issue #27).
    messageWindow_ = CreateWindowExW(WS_EX_TOOLWINDOW, kMessageWindowClassName, L"Umbra", 0, 0, 0,
                                     0, 0, nullptr, nullptr, instance, this);
    if (messageWindow_ == nullptr) {
        return false;
    }

    if (!workerWHost_.ensureWorkerWSpawned()) {
        return false;
    }

    taskbarCreatedMessage_ = RegisterWindowMessageW(L"TaskbarCreated");

    addTrayIcon();

    if (settings_.launchOnStartup) {
        autostart_.enable();
    } else {
        autostart_.disable();
    }

    rebuildMonitorHosts();
    refreshOutdatedThumbnails();

    SetTimer(messageWindow_, kTickTimerId, kTickIntervalMs, nullptr);
    SetTimer(messageWindow_, kUpdateCheckTimerId, kUpdateCheckIntervalMs, nullptr);
    checkForUpdatesInBackground();
    return true;
}

int Application::run() {
    MSG msg;
    while (GetMessage(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return static_cast<int>(msg.wParam);
}

LRESULT CALLBACK Application::staticWndProc(HWND window, UINT message, WPARAM wParam,
                                            LPARAM lParam) {
    Application* self = nullptr;
    if (message == WM_NCCREATE) {
        auto* createStruct = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<Application*>(createStruct->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<Application*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    }

    if (self != nullptr) {
        return self->handleMessage(window, message, wParam, lParam);
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

LRESULT Application::handleMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    // A dynamically-registered message id can't be a switch case label, so
    // it's checked here first. Explorer broadcasts this to every top-level
    // window whenever it restarts (crash, manual kill, or otherwise) — the
    // WorkerW our render windows were parented into, and the tray icon
    // Explorer itself was hosting, are both gone by then (see issue #27).
    // Re-adding the tray icon and rebuilding every render window (which
    // re-attaches through WorkerWHost::attach()'s own self-healing) is the
    // standard, documented way to recover from this without requiring the
    // user to restart Umbra itself.
    if (taskbarCreatedMessage_ != 0 && message == taskbarCreatedMessage_) {
        addTrayIcon();
        rebuildMonitorHosts();
        return 0;
    }

    switch (message) {
        case WM_TIMER:
            if (wParam == kTickTimerId) {
                onTick();
            } else if (wParam == kUpdateCheckTimerId) {
                checkForUpdatesInBackground();
            }
            return 0;

        case WM_DISPLAYCHANGE:
            onDisplayChange();
            return 0;

        case WM_SETTINGCHANGE:
            // Fired (among other things) when the user flips Windows'
            // light/dark theme — push it to the settings window live
            // rather than making the user close and reopen it to see it
            // follow, per ARCHITECTURE.md's "re-applied live if the user
            // switches theme while Umbra is open".
            if (settingsWindow_) {
                settingsWindow_->notifyThemeChanged(currentTheme());
            }
            return 0;

        case kTrayCallbackMessage: {
            const UINT mouseMessage = static_cast<UINT>(lParam);
            if (mouseMessage == WM_LBUTTONDBLCLK) {
                openSettingsWindow();
            } else if (mouseMessage == WM_RBUTTONUP || mouseMessage == WM_CONTEXTMENU) {
                POINT cursor{};
                GetCursorPos(&cursor);

                const TrayStrings& tray = trayStringsFor(
                    UiBridge::resolveLanguage(settings_.languageOverride, currentLanguage()));

                HMENU menu = CreatePopupMenu();
                AppendMenuW(menu, MF_STRING, kMenuOpenSettings, tray.openSettings);
                AppendMenuW(menu, MF_STRING | (manuallyPausedAll_ ? MF_CHECKED : 0),
                            kMenuTogglePause, manuallyPausedAll_ ? tray.resume : tray.pauseAll);
                AppendMenuW(menu, MF_STRING, kMenuCheckForUpdate, tray.checkForUpdates);
                AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(menu, MF_STRING, kMenuQuit, tray.quit);

                SetForegroundWindow(messageWindow_);
                TrackPopupMenu(menu, TPM_RIGHTBUTTON, cursor.x, cursor.y, 0, messageWindow_,
                               nullptr);
                DestroyMenu(menu);
            }
            return 0;
        }

        case WM_COMMAND:
            switch (LOWORD(wParam)) {
                case kMenuOpenSettings:
                    openSettingsWindow();
                    break;
                case kMenuTogglePause:
                    setAllPaused(!manuallyPausedAll_);
                    break;
                case kMenuCheckForUpdate: {
                    // Runs the whole check (and, if one's available, the
                    // apply) on a detached thread rather than inline on
                    // this message-loop thread: a real GitHub round trip
                    // plus a multi-MB download would otherwise freeze the
                    // render tick and the tray for however long that
                    // takes. MessageBoxW/Shell_NotifyIconW are both fine
                    // to call off the main thread (each pumps its own
                    // messages / is independently thread-safe), so no
                    // marshaling back to messageWindow_ is needed. Same
                    // no-`this`-capture pattern as
                    // checkForUpdatesInBackground(), for the same
                    // use-after-free reason.
                    const std::string resolvedLanguageUtf8 =
                        UiBridge::resolveLanguage(settings_.languageOverride, currentLanguage());
                    const HWND messageWindow = messageWindow_;
                    std::thread([messageWindow, resolvedLanguageUtf8]() {
                        const TrayStrings& tray = trayStringsFor(resolvedLanguageUtf8);
                        Updater updater("davidambz", "umbra");
                        const UpdateCheckResult result =
                            updater.checkForUpdate(UMBRA_VERSION_STRING);
                        if (!result.checkSucceeded) {
                            MessageBoxW(messageWindow, tray.updateCheckFailed, L"Umbra",
                                        MB_OK | MB_ICONWARNING);
                        } else if (!result.updateAvailable) {
                            MessageBoxW(messageWindow, tray.upToDate, L"Umbra",
                                        MB_OK | MB_ICONINFORMATION);
                        } else {
                            NOTIFYICONDATAW data{};
                            data.cbSize = sizeof(data);
                            data.hWnd = messageWindow;
                            data.uID = 1;
                            data.uFlags = NIF_INFO;
                            data.dwInfoFlags = NIIF_INFO;
                            wcsncpy_s(data.szInfoTitle, tray.updateAvailableTitle, _TRUNCATE);
                            wcsncpy_s(data.szInfo, tray.updateInstalling, _TRUNCATE);
                            Shell_NotifyIconW(NIM_MODIFY, &data);
                            updater.applyUpdate(result.downloadUrl);
                        }
                    }).detach();
                    break;
                }
                case kMenuQuit:
                    quit();
                    break;
                default:
                    break;
            }
            return 0;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;

        default:
            return DefWindowProcW(window, message, wParam, lParam);
    }
}

void Application::onTick() {
    applyRenderPolicies();
    advancePlaylistRotations(kTickIntervalSeconds);

    // With Sync monitors on, only the primary plays audio and its video is
    // slaved to that audio; the mirrors run on summed timer ticks, which
    // drift from real time. Advance the primary first so each mirror can
    // re-anchor onto its timeline in the same tick.
    std::vector<MonitorHost*> hosts;
    hosts.reserve(monitorHosts_.size());
    for (auto& host : monitorHosts_) {
        if (host->audioEnabled) {
            hosts.push_back(host.get());
        }
    }
    for (auto& host : monitorHosts_) {
        if (!host->audioEnabled) {
            hosts.push_back(host.get());
        }
    }
    const VideoEngine* syncLeader = nullptr;

    for (MonitorHost* host : hosts) {
        if (host->webEngine != nullptr) {
            if (host->webEngine->hasFailed() && !host->webEngineFailureReported) {
                host->webEngineFailureReported = true;
                // Off this thread, not inline: MessageBoxW blocks and
                // pumps messages while it does, and this runs from
                // onTick() itself (a WM_TIMER handler) — a nested WM_TIMER
                // dispatched during that pump would re-enter onTick() (and
                // WM_DISPLAYCHANGE's monitorHosts_ rebuild) while this
                // very loop is still iterating monitorHosts_. Same
                // rationale, and no-`this`-capture pattern, as
                // kMenuCheckForUpdate's handler below.
                const HWND messageWindow = messageWindow_;
                const std::wstring message =
                    trayStringsFor(
                        UiBridge::resolveLanguage(settings_.languageOverride, currentLanguage()))
                        .webWallpaperFailed;
                std::thread([messageWindow, message]() {
                    MessageBoxW(messageWindow, message.c_str(), L"Umbra", MB_OK | MB_ICONWARNING);
                }).detach();
            }
            continue;  // WebView2 presents itself; nothing to drive here.
        }

        if (host->deviceLost) {
            host->deviceLostCooldownSeconds -= kTickIntervalSeconds;
            if (host->deviceLostCooldownSeconds <= 0.0) {
                attemptRenderPipelineRecovery(*host);
            }
            continue;
        }
        if (host->paused || host->engine == nullptr) {
            continue;
        }

        const RenderTickGate gate = evaluateRenderTickGate(host->sinceLastRenderSeconds,
                                                           kTickIntervalSeconds, host->fpsCap);
        if (!gate.shouldRender) {
            continue;
        }

        host->engine->advance(gate.elapsedSeconds);
        if (settings_.syncMonitors) {
            auto* video = dynamic_cast<VideoEngine*>(host->engine.get());
            if (video != nullptr && host->audioEnabled && syncLeader == nullptr) {
                syncLeader = video;
            } else if (video != nullptr && !host->audioEnabled && syncLeader != nullptr &&
                       std::abs(video->durationSeconds() - syncLeader->durationSeconds()) < 1e-3) {
                video->followTimeline(syncLeader->timelineSeconds());
            }
        }
        const bool presented =
            host->compositor->draw(host->engine->currentFrame(), host->engine->frameSize());
        if (!presented) {
            attemptRenderPipelineRecovery(*host);
        }
    }
}

void Application::attemptRenderPipelineRecovery(MonitorHost& host) {
    recreateRenderPipelineForHost(host);
    // Mirrors VideoEngine's own decode-failure cooldown/retry (#126): a
    // device-removed/reset recreation attempt can itself fail (e.g. the
    // driver is still mid-reset), and giving up on this monitor forever —
    // the previous behavior — contradicts the whole point of this
    // recovery path. Wait out kDeviceLostRetryCooldownSeconds and try
    // again instead.
    host.deviceLost = host.engine == nullptr;
    host.deviceLostCooldownSeconds = host.deviceLost ? kDeviceLostRetryCooldownSeconds : 0.0;
}

// Tears down host's current renderSurface/compositor/engine/webEngine (if
// any — harmless no-ops on a freshly constructed host) and recreates them
// for (dir, type). Returns false, leaving the host without an engine
// rather than taking down the whole app, if the content can't be resolved
// or engine construction throws (a corrupt/unreadable file, or the folder
// vanishing out from under Settings mid-scan). Shared by
// rebuildMonitorHostsFromCurrentMonitorList() (a fresh host),
// advancePlaylistRotations() (a new playlist entry), and
// recreateRenderPipelineForHost() (same content, recovering from a lost
// GPU device) so a future fix to this sequence — as already happened once
// — only needs to change one place.
bool Application::rebuildHostEngine(MonitorHost& host, const std::filesystem::path& dir,
                                    WallpaperType type) {
    const std::filesystem::path contentPath = resolveContentPath(dir, type);
    if (contentPath.empty()) {
        return false;
    }
    try {
        host.webEngine.reset();
        host.engine.reset();
        host.compositor.reset();
        host.renderSurface.reset();
        host.webPauseApplied = false;
        host.enginePauseApplied = false;
        createEngineForHost(host, contentPath, type);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

void Application::recreateRenderPipelineForHost(MonitorHost& host) {
    if (host.profile == nullptr) {
        return;
    }

    // The active content hasn't changed here — only the GPU device
    // backing renderSurface/compositor/engine was lost — so this resolves
    // the same activeDir/activeType a fresh build or a playlist advance
    // would.
    std::filesystem::path activeDir(host.profile->path);
    WallpaperType activeType = host.profile->type;
    if (host.playlistRotator != nullptr) {
        activeDir = host.playlistRotator->current();
        activeType = detectImportedFolderType(activeDir);
    }

    rebuildHostEngine(host, activeDir, activeType);
}

void Application::syncLockScreenIfPrimary(const MonitorHost& host, WallpaperType type,
                                          const std::filesystem::path& contentDir) {
    if (host.monitor.isPrimary && settings_.syncLockScreen) {
        lockScreenSync_.syncFromContentFile(type, contentDir);
    }
}

void Application::syncLockScreenFromPrimaryAssignment() {
    const auto primary = std::find_if(monitorHosts_.begin(), monitorHosts_.end(),
                                      [](const auto& host) { return host->monitor.isPrimary; });
    if (primary == monitorHosts_.end() || (*primary)->profile == nullptr) {
        return;
    }

    // The primary's *active* content: whichever playlistPaths entry its
    // rotator is currently on, or the profile's own path for a
    // single-wallpaper assignment — mirrors
    // rebuildMonitorHostsFromCurrentMonitorList()'s own activeDir/activeType
    // logic (see its comment on why the type is re-detected rather than
    // trusted from the profile for a playlist entry).
    const WallpaperProfile& profile = *(*primary)->profile;
    if ((*primary)->playlistRotator != nullptr) {
        const std::filesystem::path activeDir((*primary)->playlistRotator->current());
        syncLockScreenIfPrimary(**primary, detectImportedFolderType(activeDir), activeDir);
    } else {
        syncLockScreenIfPrimary(**primary, profile.type, profile.path);
    }
}

void Application::applyRenderPolicies() {
    fullscreenWatcher_.refresh();
    powerWatcher_.refresh();

    for (auto& host : monitorHosts_) {
        if (host->profile == nullptr) {
            continue;
        }
        const RenderPolicy policy = computeRenderPolicy(
            fullscreenWatcher_.isFullscreenActive(), settings_.pauseOnFullscreen,
            powerWatcher_.currentAction(), host->profile->fpsCap, powerWatcher_.reducedFpsCap());

        host->fpsCap = policy.fpsCap;
        host->paused = policy.paused || manuallyPausedAll_;

        if (host->webEngine != nullptr && host->paused != host->webPauseApplied) {
            host->webEngine->setPaused(host->paused);
            host->webPauseApplied = host->paused;
        }
        if (host->engine != nullptr && host->paused != host->enginePauseApplied) {
            host->engine->setPaused(host->paused);
            host->enginePauseApplied = host->paused;
        }
    }
}

void Application::advancePlaylistRotations(double elapsedSeconds) {
    for (auto& host : monitorHosts_) {
        if (host->playlistRotator == nullptr || host->profile == nullptr) {
            continue;
        }
        if (host->paused) {
            // Mirrors onTick()'s own render skip for a paused host (fullscreen
            // app, battery throttle, manual pause-all) — advancing the timer
            // here would be harmless, but swapping the engine below tears
            // down and reconstructs a RenderSurface/Compositor/VideoEngine
            // (GPU device + decoder init), exactly the work pausing exists to
            // avoid. The elapsed time is simply not counted while paused.
            continue;
        }

        host->sincePlaylistAdvanceSeconds += elapsedSeconds;
        const int intervalSeconds = host->profile->playlistIntervalSeconds;
        if (intervalSeconds <= 0 || host->sincePlaylistAdvanceSeconds < intervalSeconds) {
            continue;
        }
        // Subtracted rather than reset to 0 so a tick that runs long (e.g.
        // the process was suspended) doesn't perpetually re-arm the
        // interval from that moment instead of catching back up.
        host->sincePlaylistAdvanceSeconds -= intervalSeconds;

        const std::filesystem::path nextDir(host->playlistRotator->advance());
        const WallpaperType nextType = detectImportedFolderType(nextDir);
        // A playlist entry's folder vanishing out from under Settings (or
        // the engine failing to construct) leaves whatever this monitor
        // already has showing rather than going blank; the rotator has
        // still moved on, so the next interval tries the entry after this
        // one.
        if (rebuildHostEngine(*host, nextDir, nextType)) {
            syncLockScreenIfPrimary(*host, nextType, nextDir);
        }
    }
}

void Application::onDisplayChange() {
    const MonitorChangeSet changes = monitorManager_.refresh();
    if (changes.isEmpty() && !monitorHosts_.empty()) {
        // Nothing actually changed (e.g. a spurious WM_DISPLAYCHANGE) — skip
        // the full rebuild below so it doesn't restart playback on every
        // monitor for no reason. Still runs if monitorHosts_ is empty (the
        // very first real layout after startup), even though refresh()
        // reporting "every monitor added" on its first call would already
        // make changes non-empty then too.
        return;
    }
    // refresh() already ran above (it had to, to compute changes) — don't
    // call rebuildMonitorHosts() and pay for a second, redundant
    // EnumDisplayMonitors.
    rebuildMonitorHostsFromCurrentMonitorList();
}

void Application::rebuildMonitorHosts() {
    monitorManager_.refresh();
    rebuildMonitorHostsFromCurrentMonitorList();
}

void Application::rebuildMonitorHostsFromCurrentMonitorList() {
    // A full rebuild on every call is simpler than
    // incrementally diffing which monitors/profiles actually changed, at
    // the cost of restarting playback on every still-connected monitor too
    // — an acceptable trade for how rarely this runs (startup, and monitor
    // connect/disconnect).
    monitorHosts_.clear();

    const auto assignments =
        assignProfilesToMonitors(monitorManager_.monitors(), settings_.profiles);
    for (const auto& assignment : assignments) {
        if (assignment.profile == nullptr) {
            continue;
        }

        auto host = std::make_unique<MonitorHost>();
        host->monitor = assignment.monitor;
        host->profile = assignment.profile;
        host->fpsCap = assignment.profile->fpsCap;
        host->audioEnabled = !settings_.syncMonitors || assignment.monitor.isPrimary;

        host->window = CreateWindowExW(WS_EX_NOACTIVATE, kRenderWindowClassName, L"", WS_POPUP,
                                       assignment.monitor.x, assignment.monitor.y,
                                       assignment.monitor.width, assignment.monitor.height, nullptr,
                                       nullptr, GetModuleHandleW(nullptr), nullptr);
        if (host->window == nullptr) {
            continue;
        }
        if (!workerWHost_.attach(host->window, assignment.monitor.x, assignment.monitor.y,
                                 assignment.monitor.width, assignment.monitor.height)) {
            // Not parented behind the desktop icons — showing it anyway
            // would just be an ordinary top-level window covering the
            // screen, worse than not rendering at all.
            continue;
        }

        std::filesystem::path activeDir(assignment.profile->path);
        WallpaperType activeType = assignment.profile->type;
        if (assignment.profile->isPlaylist()) {
            // Seeded from the playlist's own content rather than
            // PlaylistRotator's default (deliberately fixed at 1 so tests
            // stay deterministic — see playlist.h) or a random one: a
            // fixed seed would reshuffle every playlist to the exact same
            // order, and a random one would make two monitors mirroring
            // the identical playlist while Settings.syncMonitors is on
            // (issue #71) shuffle independently and show different
            // wallpapers at the same time (issue #86) — deriving it from
            // content means identical playlists always shuffle identically,
            // with no coordination between monitors needed.
            const Playlist playlist{assignment.profile->playlistPaths,
                                    assignment.profile->playlistIntervalSeconds,
                                    assignment.profile->playlistMode};
            host->playlistRotator =
                std::make_unique<PlaylistRotator>(playlist, deterministicSeedForPlaylist(playlist));
            activeDir = host->playlistRotator->current();
            activeType = detectImportedFolderType(activeDir);
        }

        if (!rebuildHostEngine(*host, activeDir, activeType)) {
            // A corrupt/unreadable wallpaper file, or the folder vanishing
            // out from under us mid-scan, shouldn't take the whole app
            // down — leave this monitor without a host rather than
            // propagating the exception out of the message loop.
            continue;
        }

        ShowWindow(host->window, SW_SHOWNOACTIVATE);
        monitorHosts_.push_back(std::move(host));
    }

    syncLockScreenFromPrimaryAssignment();
}

void Application::openSettingsWindow() {
    if (!settingsWindow_) {
        // settings-ui/'s built bundle ships alongside the executable (see
        // the installer, #10) rather than under %LOCALAPPDATA% — it's
        // static content, not per-user state.
        const std::filesystem::path assetsDir = currentExecutableDirectory() / "settings-ui";
        settingsWindow_ = std::make_unique<SettingsWindow>(instance_, *this, assetsDir);
    }
    settingsWindow_->show();
}

std::string Application::currentTheme() { return readWindowsTheme(); }

std::string Application::currentLanguage() { return readWindowsLanguage(); }

std::string Application::currentVersion() { return UMBRA_VERSION_STRING; }

UpdateCheckResult Application::checkForUpdate() {
    return updater_.checkForUpdate(UMBRA_VERSION_STRING);
}

bool Application::applyUpdate(const std::string& downloadUrl) {
    // Called synchronously from UiBridge::handleRequest, itself invoked
    // straight off WebView2's WebMessageReceived on this same main
    // thread — running the download + installer launch inline here would
    // freeze the render tick and the Settings window for however long
    // that takes. Kick it off on a detached thread instead (same
    // no-`this`-capture pattern as checkForUpdatesInBackground(), for the
    // same use-after-free reason) and report "started" rather than
    // waiting for the result: the Settings UI (App.tsx's
    // handleApplyUpdate) doesn't otherwise act on a false return, and a
    // successful apply closes this process before there'd be anyone left
    // to tell.
    std::thread([downloadUrl]() {
        Updater updater("davidambz", "umbra");
        updater.applyUpdate(downloadUrl);
    }).detach();
    return true;
}

bool Application::startUrlDownload(const std::string& url) { return urlDownloader_.start(url); }

DownloadStatus Application::urlDownloadStatus() { return urlDownloader_.status(); }

void Application::cancelUrlDownload() { urlDownloader_.cancel(); }

void Application::discardUrlDownload() { urlDownloader_.reset(); }

void Application::persistSettings() {
    settings_.saveToFile(settingsPath_.string());

    if (settings_.launchOnStartup) {
        autostart_.enable();
    } else {
        autostart_.disable();
    }
    powerWatcher_.setConfig(
        PowerThrottleConfig{.pauseOnBattery = settings_.pauseOnBattery,
                            .pauseOnBatterySaver = settings_.pauseOnBatterySaver,
                            .reducedFpsCap = settings_.reducedFpsCap,
                            .pauseBelowBatteryPercent = settings_.pauseBelowBatteryPercent});

    // Only on an actual false-to-true transition of this one setting
    // (tracked via lockScreenSyncWasEnabled_) — not on every
    // persistSettings() call, which runs for any settings save at all
    // (e.g. toggling pauseOnBattery). Without that check, saving an
    // unrelated setting while this was already on would re-trigger a
    // spurious resync. Turning it on is what should make it take effect
    // immediately instead of waiting for the next monitor-host rebuild
    // (reassigning a wallpaper, a monitor hotplug, or an app restart).
    if (settings_.syncLockScreen && !lockScreenSyncWasEnabled_) {
        syncLockScreenFromPrimaryAssignment();
    }
    lockScreenSyncWasEnabled_ = settings_.syncLockScreen;
}

void Application::persistSettingsAndRebuildMonitorHosts() {
    persistSettings();
    rebuildMonitorHosts();
}

std::filesystem::path Application::pickImportSource(WallpaperType type) {
    return showImportPicker(type);
}

void Application::generateThumbnail(const std::string& title, WallpaperType type,
                                    const std::filesystem::path& contentDir) {
    const std::filesystem::path destination = libraryManager_.thumbnailPathForTitle(title);

    // Decoding a frame (Media Foundation especially, for Video) can take
    // anywhere from a few milliseconds to over a second depending on
    // codec/file — running it inline here would stall this process's one
    // message-loop thread, which is also what drives the render tick and
    // handles the WebView2 message that called this. Detached (not
    // joined) since the lambda only captures plain values/paths, not
    // anything tied to Application's own lifetime, so there's no
    // use-after-free risk in letting it keep running past this function
    // returning. Waiting briefly on doneFuture covers the common case —
    // most videos/images decode well under this — so importWallpaper's
    // own response can carry the thumbnail immediately; a slower decode
    // just finishes later and is picked up whenever getLibrary() is next
    // called (list() checks the file's existence fresh every time).
    //
    // Known, accepted gap: a rename/remove of this exact title racing
    // this thread's still-pending write can leave it writing under a
    // stale (or, in a very unlucky reuse, a since-recreated) path. The
    // worst case is a missing or wrong thumbnail for that one title,
    // self-corrected the next time it's regenerated — not a crash or
    // data-loss risk, so no cancellation/generation-id tracking here.
    auto done = std::make_shared<std::promise<void>>();
    std::future<void> doneFuture = done->get_future();
    std::thread([type, contentDir, destination, done]() {
        // This thread has never touched COM — main.cpp's CoInitializeEx
        // only covers the thread that called it, and every CoCreateInstance
        // inside ThumbnailGenerator (WIC) needs an apartment on *this*
        // thread specifically (same requirement lock_screen_sync.cpp's
        // background thread has, for the same reason).
        const bool comInitialized = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        if (comInitialized) {
            ThumbnailGenerator::generate(type, contentDir, destination);
            CoUninitialize();
        }
        done->set_value();
    }).detach();
    doneFuture.wait_for(std::chrono::milliseconds(250));
}

void Application::refreshOutdatedThumbnails() {
    const std::filesystem::path storageRoot = libraryManager_.storageRoot();
    if (!thumbnailsOutdated(storageRoot)) {
        return;
    }
    // Only video thumbnails changed (see kThumbnailVersion); images keep
    // theirs. Done once, in the background, a few hundred ms per video;
    // an open Settings window shows each new one on its next library read.
    std::vector<std::pair<std::filesystem::path, std::filesystem::path>> videos;
    for (const LibraryEntry& entry : libraryManager_.list()) {
        if (entry.type == WallpaperType::Video) {
            videos.emplace_back(entry.path, libraryManager_.thumbnailPathForTitle(entry.title));
        }
    }
    // Detached for the same reason as generateThumbnail(): it only holds
    // plain paths, nothing tied to Application's lifetime.
    std::thread([storageRoot, videos = std::move(videos)]() {
        if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
            return;
        }
        for (const auto& [contentDir, destination] : videos) {
            ThumbnailGenerator::generate(WallpaperType::Video, contentDir, destination);
        }
        CoUninitialize();
        markThumbnailsCurrent(storageRoot);
    }).detach();
}

void Application::setAllPaused(bool paused) { manuallyPausedAll_ = paused; }

void Application::quit() { DestroyWindow(messageWindow_); }

void Application::addTrayIcon() {
    trayIcon_ = std::make_unique<TrayIconState>();
    trayIcon_->data.cbSize = sizeof(NOTIFYICONDATAW);
    trayIcon_->data.hWnd = messageWindow_;
    trayIcon_->data.uID = 1;
    trayIcon_->data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    trayIcon_->data.uCallbackMessage = kTrayCallbackMessage;
    // The same icon shown on the Settings window (see win32_text.h's
    // loadAppIcon, shared so the two can't silently drift apart).
    trayIcon_->data.hIcon = loadAppIcon(instance_);
    wcsncpy_s(trayIcon_->data.szTip, L"Umbra", _TRUNCATE);
    Shell_NotifyIconW(NIM_ADD, &trayIcon_->data);
}

void Application::checkForUpdatesInBackground() {
    // Resolved here, on the calling (message-loop) thread, and captured by
    // value below — settings_ has no synchronization of its own, and this
    // runs on a detached thread that may still be alive while the message
    // loop concurrently handles an updateSettings request that mutates
    // settings_.languageOverride.
    const std::string resolvedLanguage =
        UiBridge::resolveLanguage(settings_.languageOverride, currentLanguage());

    // Deliberately touches nothing on `this` once inside the thread body:
    // a detached thread can still be mid-network-call when Quit destroys
    // this Application, and calling back into a destroyed object's
    // updater_/showUpdateBalloon would be a use-after-free. A fresh local
    // Updater is cheap (two strings) and messageWindow_'s value is just a
    // handle — copying it out is safe even if the window is later
    // destroyed (Shell_NotifyIconW on a stale HWND just fails quietly,
    // unlike dereferencing freed C++ object memory).
    const HWND messageWindow = messageWindow_;
    std::thread([messageWindow, resolvedLanguage]() {
        Updater updater("davidambz", "umbra");
        const UpdateCheckResult result = updater.checkForUpdate(UMBRA_VERSION_STRING);
        if (!result.checkSucceeded || !result.updateAvailable) {
            return;
        }
        const TrayStrings& tray = trayStringsFor(resolvedLanguage);

        NOTIFYICONDATAW data{};
        data.cbSize = sizeof(data);
        data.hWnd = messageWindow;
        data.uID = 1;
        data.uFlags = NIF_INFO;
        data.dwInfoFlags = NIIF_INFO;
        wcsncpy_s(data.szInfoTitle, tray.updateAvailableTitle, _TRUNCATE);
        wcsncpy_s(data.szInfo, tray.updateInstalling, _TRUNCATE);
        Shell_NotifyIconW(NIM_MODIFY, &data);

        updater.applyUpdate(result.downloadUrl);
    }).detach();
}

}  // namespace umbra
