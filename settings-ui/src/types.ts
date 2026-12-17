// Mirrors the C++ core types this UI is a view over — src/config/wallpaper_profile.h,
// src/config/settings.h, and src/playlist/playlist.h — so the shapes ui_bridge (#9)
// sends across stay in sync with what the native side actually persists.

export type WallpaperType = "video" | "image" | "web";

export interface MonitorInfo {
  id: string;
  x: number;
  y: number;
  width: number;
  height: number;
  isPrimary: boolean;
}

/** One entry in the imported wallpaper library (independent of any monitor assignment). */
export interface LibraryItem {
  id: string;
  title: string;
  type: WallpaperType;
  /** Data URL or file:// path to a preview frame; undefined until a thumbnail exists. */
  thumbnailUrl?: string;
}

export type PlaylistMode = "sequential" | "shuffle";

export interface Playlist {
  wallpaperIds: string[];
  intervalSeconds: number;
  mode: PlaylistMode;
}

/**
 * Per-assignment playback settings — mirrors WallpaperProfile's fpsCap/volume/muted/
 * playbackSpeed. volume/muted/playbackSpeed only affect video content.
 */
export interface PlaybackOptions {
  fpsCap: number;
  /** 0–100. */
  volume: number;
  muted: boolean;
  /** Multiplier, MIN_PLAYBACK_SPEED–MAX_PLAYBACK_SPEED (playback.ts); 1 is normal speed. */
  playbackSpeed: number;
}

/** What's currently assigned to one monitor: nothing, a single wallpaper, or a playlist. */
export type MonitorAssignment =
  | { kind: "none" }
  | ({ kind: "single"; wallpaperId: string } & PlaybackOptions)
  | ({ kind: "playlist"; playlist: Playlist } & PlaybackOptions);

export interface AppSettings {
  launchOnStartup: boolean;
  pauseOnFullscreen: boolean;
  pauseOnBattery: boolean;
  /** Paused instead of reduced once Windows' own Battery Saver turns on. */
  pauseOnBatterySaver: boolean;
  /** fps to render at while Battery Saver is on and pauseOnBatterySaver is false. */
  reducedFpsCap: number;
  /** Paused once battery drops to/below this percent while on battery. -1 disables the check. */
  pauseBelowBatteryPercent: number;
  syncLockScreen: boolean;
  /** While on, assigning a wallpaper to any monitor mirrors it to every other connected monitor. */
  syncMonitors: boolean;
  /** "system" (default) follows the live Windows theme; "light"/"dark" pins it. */
  themeOverride: ThemeOverride;
  /** "system" (default) follows the OS UI language; otherwise pins one Locale. */
  languageOverride: LanguageOverride;
  /**
   * Where the assign dialog's volume control starts for a monitor with no assignment yet.
   * Not edited directly: the native side updates both to whatever was last saved.
   */
  defaultVolume: number;
  defaultMuted: boolean;
}

export type Theme = "light" | "dark";
export type ThemeOverride = Theme | "system";

/**
 * Every locale settings-ui ships strings for — src/i18n/locales/*.ts, one
 * file per tag. This set is hand-duplicated in two other places that have
 * no way to import a TS type: src/ui/ui_bridge.cpp's isKnownLanguageOverride
 * (validates updateSettings' languageOverride patch) and
 * src/app/tray_strings.cpp's kTables (the native tray menu's locale table).
 * Adding or removing a language here needs the same change in both, or
 * updateSettings will reject a language the picker already offers, or the
 * tray menu will silently fall back to English for one settings-ui shows
 * correctly.
 */
export type Locale = "en" | "pt-BR" | "es" | "zh-CN" | "fr" | "ru" | "ja" | "ko";
export type LanguageOverride = Locale | "system";

/**
 * Mirrors src/ui/ui_bridge.h's UpdateCheckResult (#78) — what checking
 * GitHub Releases for a newer Umbra build found. checkSucceeded is false
 * only when the check itself couldn't complete (network/parse failure),
 * independent of whether an update was found; error is only meaningful
 * when checkSucceeded is false.
 */
export interface UpdateCheckResult {
  checkSucceeded: boolean;
  updateAvailable: boolean;
  latestVersion: string;
  downloadUrl: string;
  error: string;
}

/** Mirrors ui_bridge.cpp's downloadPhaseName — where a link import (#134) is. */
export type UrlImportPhase =
  | "idle"
  | "preparing"
  | "downloading"
  | "processing"
  | "done"
  | "failed"
  | "cancelled";

/** Mirrors ui_bridge.cpp's downloadErrorName, plus importFailed for a download that couldn't be added to the library. */
export type UrlImportError =
  | "toolSetupFailed"
  | "networkFailed"
  | "siteFailed"
  | "tooLarge"
  | "unsupportedMedia"
  | "importFailed";

/**
 * getUrlImportStatus()'s reply. fraction is 0..1 within the current phase, or null when the size
 * isn't known. A "done", "failed" or "cancelled" status is reported once; after that the status is
 * "idle" again. item is the new library entry when phase is "done"; error (and, for siteFailed /
 * importFailed, a native English detail) when it's "failed".
 */
export interface UrlImportStatus {
  phase: UrlImportPhase;
  fraction: number | null;
  error?: UrlImportError;
  detail?: string;
  item?: LibraryItem;
}
