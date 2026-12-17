import { useCallback, useEffect, useState } from "react";
import type { LibraryItem } from "./types";

/** How often the library is re-read while a freshly imported wallpaper still has no thumbnail. */
export const THUMBNAIL_POLL_MS = 1000;

/** How many times before giving up — a large 4K video can take a while to decode a frame. */
export const THUMBNAIL_POLL_ATTEMPTS = 90;

/**
 * An import only waits briefly for its thumbnail (the native side decodes it on a background
 * thread), so a big video's comes back without one. This re-reads the library until each watched
 * item has its thumbnail, then fills it in. Returns watch(item), to call with every imported item.
 */
export function useThumbnailCatchUp(
  getLibrary: () => Promise<LibraryItem[]>,
  setLibrary: (update: (prev: LibraryItem[]) => LibraryItem[]) => void,
  intervalMs: number = THUMBNAIL_POLL_MS,
  maxAttempts: number = THUMBNAIL_POLL_ATTEMPTS,
): (item: LibraryItem) => void {
  const [waiting, setWaiting] = useState<string[]>([]);

  const watch = useCallback((item: LibraryItem) => {
    if (item.thumbnailUrl || item.type === "web") return; // web wallpapers never get one
    setWaiting((prev) => (prev.includes(item.id) ? prev : [...prev, item.id]));
  }, []);

  useEffect(() => {
    if (waiting.length === 0) return;
    let cancelled = false;
    let attempts = 0;
    let timer: ReturnType<typeof setTimeout>;

    async function poll() {
      attempts += 1;
      let fresh: LibraryItem[] | null = null;
      try {
        fresh = await getLibrary();
      } catch (error) {
        console.error("Failed to re-read the library for thumbnails", error);
      }
      if (cancelled) return;

      if (fresh) {
        const found = new Map<string, string>();
        const present = new Set<string>();
        for (const item of fresh) {
          present.add(item.id);
          if (item.thumbnailUrl && waiting.includes(item.id)) found.set(item.id, item.thumbnailUrl);
        }
        if (found.size > 0) {
          setLibrary((prev) =>
            prev.map((item) =>
              !item.thumbnailUrl && found.has(item.id)
                ? { ...item, thumbnailUrl: found.get(item.id) }
                : item,
            ),
          );
        }
        // Done with an item once it has its thumbnail, or once it's gone (removed or renamed).
        const stillWaiting = waiting.filter((id) => !found.has(id) && present.has(id));
        if (stillWaiting.length !== waiting.length) {
          setWaiting(attempts >= maxAttempts ? [] : stillWaiting);
          return;
        }
      }
      if (attempts >= maxAttempts) {
        setWaiting([]);
        return;
      }
      timer = setTimeout(poll, intervalMs);
    }

    timer = setTimeout(poll, intervalMs);
    return () => {
      cancelled = true;
      clearTimeout(timer);
    };
  }, [waiting, getLibrary, setLibrary, intervalMs, maxAttempts]);

  return watch;
}
