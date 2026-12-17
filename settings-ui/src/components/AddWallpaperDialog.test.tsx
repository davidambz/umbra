import { describe, expect, it, vi } from "vitest";
import { render, screen, waitFor } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import type { ComponentProps } from "react";
import { AddWallpaperDialog } from "./AddWallpaperDialog";
import { looksLikeHttpUrl, type UrlImportApi } from "../urlImport";
import type { UrlImportStatus } from "../types";

type Props = ComponentProps<typeof AddWallpaperDialog>;

/** A urlImport whose status() replies with each of statuses in turn, then keeps repeating the last. */
function scriptedUrlImport(statuses: UrlImportStatus[]): UrlImportApi & {
  start: ReturnType<typeof vi.fn>;
  cancel: ReturnType<typeof vi.fn>;
} {
  let next = 0;
  return {
    start: vi.fn(async () => undefined),
    status: vi.fn(async () => statuses[Math.min(next++, statuses.length - 1)]),
    cancel: vi.fn(async () => undefined),
  };
}

function renderDialog(overrides: Partial<Props> = {}) {
  const props: Props = {
    onClose: vi.fn(),
    onImport: vi.fn(async () => true),
    urlImport: scriptedUrlImport([{ phase: "idle", fraction: null }]),
    onUrlImported: vi.fn(),
    pollIntervalMs: 1,
    ...overrides,
  };
  render(<AddWallpaperDialog {...props} />);
  return props;
}

async function chooseLinkAndFill(title: string, url: string) {
  const user = userEvent.setup();
  await user.click(screen.getByRole("radio", { name: "From a link" }));
  await user.type(screen.getByPlaceholderText("e.g. Nebula Drift"), title);
  await user.type(screen.getByPlaceholderText("https://…"), url);
  return user;
}

describe("AddWallpaperDialog", () => {
  it("imports from a file by default", async () => {
    const props = renderDialog();
    const user = userEvent.setup();
    await user.type(screen.getByPlaceholderText("e.g. Nebula Drift"), "Rain");
    await user.click(screen.getByRole("button", { name: "Choose file & import" }));
    expect(props.onImport).toHaveBeenCalledWith("Rain", "video");
    expect(props.onClose).toHaveBeenCalled();
  });

  it("downloads a link, shows progress, and hands over the imported item", async () => {
    const item = { id: "clip", title: "Clip", type: "video" as const };
    const urlImport = scriptedUrlImport([
      { phase: "preparing", fraction: 0.5 },
      { phase: "downloading", fraction: 0.4 },
      { phase: "done", fraction: 1, item },
    ]);
    // Slow enough polling to observe the progress state before it finishes.
    const props = renderDialog({ urlImport, pollIntervalMs: 30 });
    const user = await chooseLinkAndFill("Clip", "https://youtu.be/abc");
    await user.click(screen.getByRole("button", { name: "Download & import" }));

    expect(urlImport.start).toHaveBeenCalledWith("Clip", "https://youtu.be/abc");
    expect(await screen.findByRole("progressbar")).toBeTruthy();
    await waitFor(() => expect(props.onUrlImported).toHaveBeenCalledWith(item));
    expect(props.onClose).toHaveBeenCalled();
  });

  it("refuses a non-http link without contacting the native side", async () => {
    const urlImport = scriptedUrlImport([{ phase: "idle", fraction: null }]);
    renderDialog({ urlImport });
    const user = await chooseLinkAndFill("Clip", "file:///C:/secret.txt");
    await user.click(screen.getByRole("button", { name: "Download & import" }));

    expect(screen.getByRole("alert").textContent).toContain("http://");
    expect(urlImport.start).not.toHaveBeenCalled();
  });

  it("explains a failed download, with the site's own reason", async () => {
    const urlImport = scriptedUrlImport([
      { phase: "failed", fraction: null, error: "siteFailed", detail: "Video unavailable" },
    ]);
    const props = renderDialog({ urlImport });
    const user = await chooseLinkAndFill("Clip", "https://youtu.be/abc");
    await user.click(screen.getByRole("button", { name: "Download & import" }));

    const alert = await screen.findByRole("alert");
    expect(alert.textContent).toContain("This link couldn't be downloaded.");
    expect(alert.textContent).toContain("Video unavailable");
    expect(props.onClose).not.toHaveBeenCalled();
  });

  it("shows a start failure such as a taken title", async () => {
    const urlImport = scriptedUrlImport([{ phase: "idle", fraction: null }]);
    urlImport.start.mockRejectedValueOnce(new Error('A wallpaper named "Clip" already exists.'));
    renderDialog({ urlImport });
    const user = await chooseLinkAndFill("Clip", "https://youtu.be/abc");
    await user.click(screen.getByRole("button", { name: "Download & import" }));

    expect((await screen.findByRole("alert")).textContent).toContain("already exists");
  });

  it("can cancel a running download and can't be closed meanwhile", async () => {
    let cancelled = false;
    const urlImport: UrlImportApi & { cancel: ReturnType<typeof vi.fn> } = {
      start: vi.fn(async () => undefined),
      status: vi.fn(async () =>
        cancelled
          ? ({ phase: "cancelled", fraction: null } as const)
          : ({ phase: "downloading", fraction: 0.2 } as const),
      ),
      cancel: vi.fn(async () => {
        cancelled = true;
      }),
    };
    const props = renderDialog({ urlImport, pollIntervalMs: 20 });
    const user = await chooseLinkAndFill("Clip", "https://youtu.be/abc");
    await user.click(screen.getByRole("button", { name: "Download & import" }));

    await screen.findByRole("progressbar");
    await user.keyboard("{Escape}");
    expect(props.onClose).not.toHaveBeenCalled();

    await user.click(screen.getByRole("button", { name: "Cancel download" }));
    expect(urlImport.cancel).toHaveBeenCalled();
    expect((await screen.findByRole("status")).textContent).toBe("Download cancelled.");
    expect(screen.queryByRole("progressbar")).toBeNull();
  });
});

describe("looksLikeHttpUrl", () => {
  it("accepts http(s) links and nothing else", () => {
    expect(looksLikeHttpUrl("https://www.youtube.com/watch?v=abc")).toBe(true);
    expect(looksLikeHttpUrl("http://example.com/a.mp4")).toBe(true);
    expect(looksLikeHttpUrl("ftp://example.com/a.mp4")).toBe(false);
    expect(looksLikeHttpUrl("www.youtube.com")).toBe(false);
    expect(looksLikeHttpUrl("https://example.com/a b")).toBe(false);
  });
});
