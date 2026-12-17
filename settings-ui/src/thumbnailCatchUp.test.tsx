import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { act, renderHook } from "@testing-library/react";
import { useState } from "react";
import { useThumbnailCatchUp } from "./thumbnailCatchUp";
import type { LibraryItem } from "./types";

const video: LibraryItem = { id: "Clip", title: "Clip", type: "video" };

function setup(getLibrary: () => Promise<LibraryItem[]>, maxAttempts = 5) {
  return renderHook(() => {
    const [library, setLibrary] = useState<LibraryItem[]>([video]);
    const watch = useThumbnailCatchUp(getLibrary, setLibrary, 100, maxAttempts);
    return { library, watch };
  });
}

async function tick(ms: number) {
  await act(async () => {
    await vi.advanceTimersByTimeAsync(ms);
  });
}

describe("useThumbnailCatchUp", () => {
  beforeEach(() => vi.useFakeTimers());
  afterEach(() => vi.useRealTimers());

  it("fills in a thumbnail that shows up after the import", async () => {
    let ready = false;
    const getLibrary = vi.fn(async () => [ready ? { ...video, thumbnailUrl: "data:x" } : video]);
    const { result } = setup(getLibrary);

    act(() => result.current.watch(video));
    await tick(100);
    expect(result.current.library[0].thumbnailUrl).toBeUndefined();

    ready = true;
    await tick(100);
    expect(result.current.library[0].thumbnailUrl).toBe("data:x");

    const calls = getLibrary.mock.calls.length;
    await tick(500);
    expect(getLibrary).toHaveBeenCalledTimes(calls); // stopped once found
  });

  it("gives up after the attempt limit", async () => {
    const getLibrary = vi.fn(async () => [video]);
    const { result } = setup(getLibrary, 3);

    act(() => result.current.watch(video));
    await tick(1000);
    expect(getLibrary).toHaveBeenCalledTimes(3);
  });

  it("doesn't poll for items that already have one, or for web wallpapers", async () => {
    const getLibrary = vi.fn(async () => [video]);
    const { result } = setup(getLibrary);

    act(() => {
      result.current.watch({ ...video, thumbnailUrl: "data:y" });
      result.current.watch({ id: "Page", title: "Page", type: "web" });
    });
    await tick(500);
    expect(getLibrary).not.toHaveBeenCalled();
  });

  it("stops waiting for an item that left the library", async () => {
    const getLibrary = vi.fn(async () => [] as LibraryItem[]);
    const { result } = setup(getLibrary);

    act(() => result.current.watch(video));
    await tick(500);
    expect(getLibrary).toHaveBeenCalledTimes(1);
  });
});
