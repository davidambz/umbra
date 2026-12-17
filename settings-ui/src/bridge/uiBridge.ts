import type {
  AppSettings,
  LibraryItem,
  MonitorAssignment,
  MonitorInfo,
  PlaybackOptions,
  Playlist,
  Theme,
  UpdateCheckResult,
  UrlImportStatus,
  WallpaperType,
} from "../types";
import { scrubWallpaperFromAssignment } from "../assignmentUtils";
import { prefersDarkMediaQuery, systemThemeFromMediaQuery } from "../systemTheme";
import { resolveSupportedLocale } from "../i18n";

/**
 * The contract this UI needs from the native side. src/ui/ui_bridge.* (#9)
 * implements the real version, injecting itself as `window.umbra` before
 * this page loads (mirroring how WebView2's `window.chrome.webview` host
 * objects are exposed). Until #9 exists — and for plain `npm run dev` in a
 * browser — createUiBridge() falls back to an in-memory mock so every
 * screen here is buildable and demoable without a native host at all.
 */
export interface UiBridge {
  getMonitors(): Promise<MonitorInfo[]>;
  getLibrary(): Promise<LibraryItem[]>;
  getAssignment(monitorId: string): Promise<MonitorAssignment>;
  getSettings(): Promise<AppSettings>;
  getTheme(): Promise<Theme>;
  /** Fires whenever the native host's Windows theme changes live. */
  onThemeChange(callback: (theme: Theme) => void): () => void;
  /** The raw OS UI language tag ("en", "pt-BR", ...) — see useSystemLanguage.ts. */
  getLanguage(): Promise<string>;

  /** The native side validates playback's volume/playbackSpeed ranges and rejects out-of-range
   * values; a successful save also becomes the settings' defaultVolume/defaultMuted. */
  assignSingle(monitorId: string, wallpaperId: string, playback: PlaybackOptions): Promise<void>;
  assignPlaylist(monitorId: string, playlist: Playlist, playback: PlaybackOptions): Promise<void>;
  clearAssignment(monitorId: string): Promise<void>;

  /**
   * Kicks off the native "Add wallpaper" flow (file/folder picker + import
   * into library/, per library_manager.h). Returns the new item, or null
   * if the user cancelled or the import failed.
   */
  importWallpaper(title: string, type: WallpaperType): Promise<LibraryItem | null>;
  /**
   * "Add wallpaper → From a link" (#134): starts downloading url in the background, to be imported
   * as title. Rejects up front for a taken/invalid title, a non-http(s) link, or another download
   * still running. Progress and the outcome come from polling getUrlImportStatus().
   */
  startUrlImport(title: string, url: string): Promise<void>;
  getUrlImportStatus(): Promise<UrlImportStatus>;
  /** Asks the running download to stop; getUrlImportStatus() then reports "cancelled". */
  cancelUrlImport(): Promise<void>;
  renameWallpaper(id: string, newTitle: string): Promise<void>;
  removeWallpaper(id: string): Promise<void>;

  updateSettings(patch: Partial<AppSettings>): Promise<void>;

  /** UMBRA_VERSION_STRING — the version this running build was compiled with. Per #37/#78. */
  getAppVersion(): Promise<string>;
  /** Real network I/O against GitHub Releases — see UpdateCheckResult's own doc comment. */
  checkForUpdate(): Promise<UpdateCheckResult>;
  /**
   * Downloads and silently launches the installer at downloadUrl (a
   * checkForUpdate() result's own downloadUrl) — the running app will
   * likely be closed and relaunched by the installer shortly after this
   * resolves, per installer/umbra.iss's CloseApplications/
   * RestartApplications. Resolves to whether the download+launch handoff
   * itself succeeded, not whether the install completes.
   */
  applyUpdate(downloadUrl: string): Promise<boolean>;
}

declare global {
  interface Window {
    umbra?: UiBridge;
  }
}

export function createUiBridge(): UiBridge {
  return window.umbra ?? createMockUiBridge();
}

// ---- Mock implementation (dev/demo only) ------------------------------

const STORAGE_KEY = "umbra.mock-bridge.v1";

interface MockState {
  monitors: MonitorInfo[];
  library: LibraryItem[];
  assignments: Record<string, MonitorAssignment>;
  settings: AppSettings;
}

function defaultState(): MockState {
  return {
    monitors: [
      { id: "\\\\.\\DISPLAY1", x: 0, y: 0, width: 1920, height: 1080, isPrimary: true },
      { id: "\\\\.\\DISPLAY2", x: -1920, y: 0, width: 1920, height: 1080, isPrimary: false },
    ],
    library: [
      { id: "wp-nebula", title: "Nebula Drift", type: "video" },
      { id: "wp-rain", title: "Rainy Window", type: "video" },
      { id: "wp-pixel-forest", title: "Pixel Forest", type: "image" },
      { id: "wp-clock", title: "Minimal Clock", type: "web" },
    ],
    assignments: {
      "\\\\.\\DISPLAY1": {
        kind: "single",
        wallpaperId: "wp-nebula",
        fpsCap: 30,
        volume: 100,
        muted: false,
        playbackSpeed: 1,
      },
      "\\\\.\\DISPLAY2": { kind: "none" },
    },
    settings: {
      launchOnStartup: true,
      pauseOnFullscreen: true,
      pauseOnBattery: false,
      pauseOnBatterySaver: false,
      reducedFpsCap: 15,
      pauseBelowBatteryPercent: -1,
      syncLockScreen: false,
      syncMonitors: false,
      themeOverride: "system",
      languageOverride: "system",
      defaultVolume: 100,
      defaultMuted: false,
    },
  };
}

/** Overwrites every monitor's assignment with the same one — the mock's equivalent of ui_bridge.cpp's applyProfileToEveryMonitor, used while settings.syncMonitors is on. */
function applyAssignmentToEveryMonitor(state: MockState, assignment: MonitorAssignment) {
  for (const monitor of state.monitors) {
    state.assignments[monitor.id] = assignment;
  }
}

/** The mock's equivalent of ui_bridge.cpp's rememberPlaybackDefaults. */
function rememberPlaybackDefaults(state: MockState, playback: PlaybackOptions) {
  state.settings = {
    ...state.settings,
    defaultVolume: playback.volume,
    defaultMuted: playback.muted,
  };
}

function loadState(): MockState {
  try {
    const raw = localStorage.getItem(STORAGE_KEY);
    if (!raw) return defaultState();
    const defaults = defaultState();
    const saved = JSON.parse(raw) as Partial<MockState>;
    // settings merged field by field, so a state saved before a settings
    // field existed (e.g. defaultVolume) still gets that field's default.
    return { ...defaults, ...saved, settings: { ...defaults.settings, ...saved.settings } };
  } catch {
    return defaultState();
  }
}

function saveState(state: MockState) {
  try {
    localStorage.setItem(STORAGE_KEY, JSON.stringify(state));
  } catch {
    // Best-effort only — a private/incognito webview shouldn't break the UI.
  }
}

// Not a counter: a counter reset by a page/module reload would collide
// with an id already sitting in localStorage from a previous session.
function nextMockId(): string {
  return `wp-mock-${Date.now().toString(36)}-${Math.random().toString(36).slice(2, 8)}`;
}

// Module-scoped (not per-bridge-instance) so creating multiple mock
// bridges — e.g. across a dev-server HMR reload — attaches the
// underlying matchMedia listener exactly once rather than stacking a new
// one every time that's never torn down.
const globalThemeListeners = new Set<(theme: Theme) => void>();
const media = prefersDarkMediaQuery();
media?.addEventListener?.("change", (event) => {
  const theme: Theme = event.matches ? "dark" : "light";
  globalThemeListeners.forEach((listener) => listener(theme));
});

const MOCK_DOWNLOAD_MS = 3000;

function createMockUiBridge(): UiBridge {
  const state = loadState();
  let mockDownload: { title: string; startedAt: number; cancelled: boolean; ended: boolean } | null =
    null;

  return {
    async getMonitors() {
      return state.monitors;
    },
    async getLibrary() {
      // A copy, not the live array — importWallpaper/removeWallpaper
      // mutate state.library in place, and callers (App.tsx) build their
      // own next-state array by spreading whatever this returns; sharing
      // the same array reference would double an entry that's already
      // been pushed by the time the caller spreads it.
      return [...state.library];
    },
    async getAssignment(monitorId) {
      return state.assignments[monitorId] ?? { kind: "none" };
    },
    async getSettings() {
      return state.settings;
    },
    async getTheme() {
      return systemThemeFromMediaQuery(media);
    },
    onThemeChange(callback) {
      globalThemeListeners.add(callback);
      return () => globalThemeListeners.delete(callback);
    },
    async getLanguage() {
      return resolveSupportedLocale(navigator.language);
    },
    async getAppVersion() {
      return "0.0.0-dev";
    },
    async checkForUpdate() {
      // Always "up to date" — there's no real GitHub Releases network
      // call to make in the mock, and no dev-mode reason to pretend
      // otherwise.
      return {
        checkSucceeded: true,
        updateAvailable: false,
        latestVersion: "0.0.0-dev",
        downloadUrl: "",
        error: "",
      };
    },
    async applyUpdate() {
      return false;
    },
    async assignSingle(monitorId, wallpaperId, playback) {
      const assignment: MonitorAssignment = { kind: "single", wallpaperId, ...playback };
      rememberPlaybackDefaults(state, playback);
      if (state.settings.syncMonitors) {
        applyAssignmentToEveryMonitor(state, assignment);
      } else {
        state.assignments[monitorId] = assignment;
      }
      saveState(state);
    },
    async assignPlaylist(monitorId, playlist, playback) {
      const assignment: MonitorAssignment = { kind: "playlist", playlist, ...playback };
      rememberPlaybackDefaults(state, playback);
      if (state.settings.syncMonitors) {
        applyAssignmentToEveryMonitor(state, assignment);
      } else {
        state.assignments[monitorId] = assignment;
      }
      saveState(state);
    },
    async clearAssignment(monitorId) {
      if (state.settings.syncMonitors) {
        applyAssignmentToEveryMonitor(state, { kind: "none" });
      } else {
        state.assignments[monitorId] = { kind: "none" };
      }
      saveState(state);
    },
    async importWallpaper(title, type) {
      // Mirrors library_manager.cpp's real ImportError::DestinationAlreadyExists
      // check (a title becomes a folder name, which can't collide) — thrown
      // rather than returning null, so callers (AddWallpaperDialog) can tell
      // this apart from a cancelled picker, which is what null means here.
      if (state.library.some((entry) => entry.title === title)) {
        throw new Error(`A wallpaper named "${title}" already exists.`);
      }
      const item: LibraryItem = { id: nextMockId(), title, type };
      state.library.push(item);
      saveState(state);
      return item;
    },
    async startUrlImport(title, url) {
      if (state.library.some((entry) => entry.title === title)) {
        throw new Error(`A wallpaper named "${title}" already exists.`);
      }
      if (!/^https?:\/\/\S+$/i.test(url)) {
        throw new Error("Only http:// and https:// links can be downloaded.");
      }
      if (mockDownload && !mockDownload.ended) {
        throw new Error("Another download is still in progress.");
      }
      mockDownload = { title, startedAt: Date.now(), cancelled: false, ended: false };
    },
    async getUrlImportStatus() {
      // Pretends to take MOCK_DOWNLOAD_MS, so the progress UI can be seen in `npm run dev`.
      const download = mockDownload;
      if (!download || download.ended) return { phase: "idle", fraction: null };
      if (download.cancelled) {
        download.ended = true;
        return { phase: "cancelled", fraction: null };
      }
      const elapsed = (Date.now() - download.startedAt) / MOCK_DOWNLOAD_MS;
      if (elapsed < 1) return { phase: "downloading", fraction: elapsed };
      download.ended = true;
      const item: LibraryItem = { id: nextMockId(), title: download.title, type: "video" };
      state.library.push(item);
      saveState(state);
      return { phase: "done", fraction: 1, item };
    },
    async cancelUrlImport() {
      if (mockDownload) mockDownload.cancelled = true;
    },
    async renameWallpaper(id, newTitle) {
      const item = state.library.find((entry) => entry.id === id);
      if (item) {
        item.title = newTitle;
        saveState(state);
      }
    },
    async removeWallpaper(id) {
      state.library = state.library.filter((entry) => entry.id !== id);
      for (const monitorId of Object.keys(state.assignments)) {
        state.assignments[monitorId] = scrubWallpaperFromAssignment(
          state.assignments[monitorId],
          id,
        );
      }
      saveState(state);
    },
    async updateSettings(patch) {
      // Mirrors ui_bridge.cpp's updateSettings handler: turning
      // syncMonitors on copies the primary monitor's current assignment
      // to every other one immediately, rather than silently doing
      // nothing until some monitor's assignment next happens to change.
      if (patch.syncMonitors && !state.settings.syncMonitors) {
        const primary = state.monitors.find((monitor) => monitor.isPrimary);
        const primaryAssignment: MonitorAssignment =
          (primary && state.assignments[primary.id]) ?? { kind: "none" };
        applyAssignmentToEveryMonitor(state, primaryAssignment);
      }
      state.settings = { ...state.settings, ...patch };
      saveState(state);
    },
  };
}
