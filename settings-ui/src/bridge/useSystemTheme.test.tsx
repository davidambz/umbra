import { describe, expect, it } from "vitest";
import { render, waitFor } from "@testing-library/react";
import { useSystemTheme } from "./useSystemTheme";
import type { UiBridge } from "./uiBridge";

function fakeBridge(theme: "light" | "dark"): UiBridge {
  return {
    getMonitors: async () => [],
    getLibrary: async () => [],
    getAssignment: async () => ({ kind: "none" }),
    getSettings: async () => ({
      launchOnStartup: false,
      pauseOnFullscreen: false,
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
    }),
    getTheme: async () => theme,
    onThemeChange: () => () => {},
    getLanguage: async () => "en",
    getAppVersion: async () => "0.0.0-dev",
    checkForUpdate: async () => ({
      checkSucceeded: true,
      updateAvailable: false,
      latestVersion: "0.0.0-dev",
      downloadUrl: "",
      error: "",
    }),
    applyUpdate: async () => false,
    assignSingle: async () => {},
    assignPlaylist: async () => {},
    clearAssignment: async () => {},
    importWallpaper: async () => null,
    startUrlImport: async () => undefined,
    getUrlImportStatus: async () => ({ phase: "idle" as const, fraction: null }),
    cancelUrlImport: async () => undefined,
    renameWallpaper: async () => {},
    removeWallpaper: async () => {},
    updateSettings: async () => {},
  };
}

function Probe({ bridge, override }: { bridge: UiBridge; override?: "system" | "light" | "dark" }) {
  const theme = useSystemTheme(bridge, override);
  return <span data-testid="theme">{theme}</span>;
}

describe("useSystemTheme", () => {
  it("adopts the theme the bridge resolves to and reflects it on <html>", async () => {
    const { getByTestId } = render(<Probe bridge={fakeBridge("dark")} />);

    // Both assertions belong inside waitFor: the state update (the span's
    // text) and the attribute-setting effect it triggers land in the same
    // render's effect flush, but as two separate effects there's no
    // guarantee testing-library's DOM-mutation-driven waitFor wakes up only
    // once both have run — checking the attribute on its own right after
    // could observe it a tick early.
    await waitFor(() => {
      expect(getByTestId("theme").textContent).toBe("dark");
      expect(document.documentElement.getAttribute("data-theme")).toBe("dark");
    });
  });

  it("switches the <html> attribute when the bridge resolves to light", async () => {
    const { getByTestId } = render(<Probe bridge={fakeBridge("light")} />);

    await waitFor(() => {
      expect(getByTestId("theme").textContent).toBe("light");
      expect(document.documentElement.getAttribute("data-theme")).toBe("light");
    });
  });

  it("lets a non-system override win over whatever theme the bridge reports", async () => {
    const { getByTestId } = render(<Probe bridge={fakeBridge("light")} override="dark" />);

    await waitFor(() => {
      expect(getByTestId("theme").textContent).toBe("dark");
      expect(document.documentElement.getAttribute("data-theme")).toBe("dark");
    });
  });

  it("falls back to the live bridge theme once the override switches back to system", async () => {
    const bridge = fakeBridge("light");
    const { getByTestId, rerender } = render(<Probe bridge={bridge} override="dark" />);
    await waitFor(() => expect(getByTestId("theme").textContent).toBe("dark"));

    // Same bridge instance, no new getTheme() round trip needed — the
    // hook already had "light" cached as the live OS theme underneath.
    rerender(<Probe bridge={bridge} override="system" />);

    await waitFor(() => {
      expect(getByTestId("theme").textContent).toBe("light");
      expect(document.documentElement.getAttribute("data-theme")).toBe("light");
    });
  });
});
