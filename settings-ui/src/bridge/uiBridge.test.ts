import { beforeEach, describe, expect, it } from "vitest";
import { createUiBridge } from "./uiBridge";
import type { PlaybackOptions } from "../types";

// The playback fields every non-"none" assignment carries — irrelevant to
// what these tests check, so kept out of each fixture's way.
const AUDIO = { volume: 100, muted: false, playbackSpeed: 1 } as const;

function playback(fpsCap: number, overrides: Partial<PlaybackOptions> = {}): PlaybackOptions {
  return { fpsCap, ...AUDIO, ...overrides };
}

describe("mock ui bridge", () => {
  beforeEach(() => {
    localStorage.clear();
  });

  it("seeds a non-empty monitor list and library on first use", async () => {
    const bridge = createUiBridge();
    const monitors = await bridge.getMonitors();
    const library = await bridge.getLibrary();
    expect(monitors.length).toBeGreaterThan(0);
    expect(library.length).toBeGreaterThan(0);
  });

  it("round-trips a single-wallpaper assignment", async () => {
    const bridge = createUiBridge();
    const [monitor] = await bridge.getMonitors();
    const [wallpaper] = await bridge.getLibrary();

    await bridge.assignSingle(monitor.id, wallpaper.id, playback(30));
    const assignment = await bridge.getAssignment(monitor.id);

    expect(assignment).toEqual({ kind: "single", wallpaperId: wallpaper.id, fpsCap: 30, ...AUDIO });
  });

  it("clearAssignment resets a monitor back to none", async () => {
    const bridge = createUiBridge();
    const [monitor] = await bridge.getMonitors();
    const [wallpaper] = await bridge.getLibrary();

    await bridge.assignSingle(monitor.id, wallpaper.id, playback(30));
    await bridge.clearAssignment(monitor.id);

    expect(await bridge.getAssignment(monitor.id)).toEqual({ kind: "none" });
  });

  it("removeWallpaper clears any monitor assignment pointing at it", async () => {
    const bridge = createUiBridge();
    const [monitor] = await bridge.getMonitors();
    const [wallpaper] = await bridge.getLibrary();

    await bridge.assignSingle(monitor.id, wallpaper.id, playback(30));
    await bridge.removeWallpaper(wallpaper.id);

    expect(await bridge.getAssignment(monitor.id)).toEqual({ kind: "none" });
    expect((await bridge.getLibrary()).find((item) => item.id === wallpaper.id)).toBeUndefined();
  });

  it("removeWallpaper drops the id from a playlist assignment's rotation too", async () => {
    const bridge = createUiBridge();
    const [monitor] = await bridge.getMonitors();
    const [first, second] = await bridge.getLibrary();

    await bridge.assignPlaylist(
      monitor.id,
      { wallpaperIds: [first.id, second.id], intervalSeconds: 300, mode: "sequential" },
      playback(30),
    );
    await bridge.removeWallpaper(first.id);

    expect(await bridge.getAssignment(monitor.id)).toEqual({
      kind: "playlist",
      playlist: { wallpaperIds: [second.id], intervalSeconds: 300, mode: "sequential" },
      fpsCap: 30, ...AUDIO,
    });
  });

  it("importWallpaper adds a new library entry with the given title and type", async () => {
    const bridge = createUiBridge();
    const before = (await bridge.getLibrary()).length;

    const item = await bridge.importWallpaper("Test Wallpaper", "image");

    expect(item?.title).toBe("Test Wallpaper");
    expect(item?.type).toBe("image");
    expect((await bridge.getLibrary()).length).toBe(before + 1);
  });

  it("importWallpaper throws for a title that's already in the library", async () => {
    const bridge = createUiBridge();
    const [existing] = await bridge.getLibrary();
    const before = (await bridge.getLibrary()).length;

    await expect(bridge.importWallpaper(existing.title, "video")).rejects.toThrow();

    expect((await bridge.getLibrary()).length).toBe(before);
  });

  it("importWallpaper never returns two entries with the same id", async () => {
    const bridge = createUiBridge();
    const first = await bridge.importWallpaper("First", "video");
    const second = await bridge.importWallpaper("Second", "video");
    expect(first?.id).not.toBe(second?.id);
  });

  it("renameWallpaper updates the title in place", async () => {
    const bridge = createUiBridge();
    const [wallpaper] = await bridge.getLibrary();

    await bridge.renameWallpaper(wallpaper.id, "Renamed");

    const updated = (await bridge.getLibrary()).find((item) => item.id === wallpaper.id);
    expect(updated?.title).toBe("Renamed");
  });

  it("updateSettings merges a partial patch", async () => {
    const bridge = createUiBridge();
    const before = await bridge.getSettings();

    await bridge.updateSettings({ pauseOnBattery: !before.pauseOnBattery });

    const after = await bridge.getSettings();
    expect(after.pauseOnBattery).toBe(!before.pauseOnBattery);
    expect(after.launchOnStartup).toBe(before.launchOnStartup);
  });

  it("assignSingle mirrors the assignment to every monitor while syncMonitors is on", async () => {
    const bridge = createUiBridge();
    const [primary, secondary] = await bridge.getMonitors();
    const [wallpaper] = await bridge.getLibrary();
    await bridge.updateSettings({ syncMonitors: true });

    await bridge.assignSingle(secondary.id, wallpaper.id, playback(30));

    expect(await bridge.getAssignment(primary.id)).toEqual({
      kind: "single",
      wallpaperId: wallpaper.id,
      fpsCap: 30, ...AUDIO,
    });
    expect(await bridge.getAssignment(secondary.id)).toEqual({
      kind: "single",
      wallpaperId: wallpaper.id,
      fpsCap: 30, ...AUDIO,
    });
  });

  it("clearAssignment clears every monitor while syncMonitors is on", async () => {
    const bridge = createUiBridge();
    const [primary, secondary] = await bridge.getMonitors();
    const [wallpaper] = await bridge.getLibrary();
    await bridge.updateSettings({ syncMonitors: true });
    await bridge.assignSingle(primary.id, wallpaper.id, playback(30));

    await bridge.clearAssignment(secondary.id);

    expect(await bridge.getAssignment(primary.id)).toEqual({ kind: "none" });
    expect(await bridge.getAssignment(secondary.id)).toEqual({ kind: "none" });
  });

  it("assignSingle only affects the named monitor while syncMonitors is off", async () => {
    const bridge = createUiBridge();
    const [primary, secondary] = await bridge.getMonitors();
    const [wallpaper] = await bridge.getLibrary();
    const primaryAssignmentBefore = await bridge.getAssignment(primary.id);

    await bridge.assignSingle(secondary.id, wallpaper.id, playback(30));

    expect(await bridge.getAssignment(primary.id)).toEqual(primaryAssignmentBefore);
  });

  it("turning syncMonitors on copies the primary's current assignment to every other monitor", async () => {
    const bridge = createUiBridge();
    const [primary, secondary] = await bridge.getMonitors();
    const [wallpaper] = await bridge.getLibrary();
    await bridge.assignSingle(primary.id, wallpaper.id, playback(30));

    await bridge.updateSettings({ syncMonitors: true });

    expect(await bridge.getAssignment(secondary.id)).toEqual({
      kind: "single",
      wallpaperId: wallpaper.id,
      fpsCap: 30, ...AUDIO,
    });
  });

  it("turning syncMonitors on with no primary assignment clears every monitor", async () => {
    const bridge = createUiBridge();
    const [primary, secondary] = await bridge.getMonitors();
    const [wallpaper] = await bridge.getLibrary();
    await bridge.assignSingle(secondary.id, wallpaper.id, playback(30));
    await bridge.clearAssignment(primary.id);

    await bridge.updateSettings({ syncMonitors: true });

    expect(await bridge.getAssignment(secondary.id)).toEqual({ kind: "none" });
  });

  it("round-trips volume, mute and playback speed", async () => {
    const bridge = createUiBridge();
    const [monitor] = await bridge.getMonitors();
    const [wallpaper] = await bridge.getLibrary();

    await bridge.assignSingle(
      monitor.id,
      wallpaper.id,
      playback(30, { volume: 35, muted: true, playbackSpeed: 1.5 }),
    );

    expect(await bridge.getAssignment(monitor.id)).toEqual({
      kind: "single",
      wallpaperId: wallpaper.id,
      fpsCap: 30,
      volume: 35,
      muted: true,
      playbackSpeed: 1.5,
    });
  });

  it("remembers the last saved volume/mute as the dialog default", async () => {
    const bridge = createUiBridge();
    const [monitor] = await bridge.getMonitors();
    const [wallpaper] = await bridge.getLibrary();

    await bridge.assignSingle(monitor.id, wallpaper.id, playback(30, { volume: 20, muted: true }));

    const settings = await bridge.getSettings();
    expect(settings.defaultVolume).toBe(20);
    expect(settings.defaultMuted).toBe(true);
  });
});
