import type { UrlImportStatus } from "./types";

/** The bridge calls the link import (#134) needs — UiBridge's startUrlImport/getUrlImportStatus/cancelUrlImport. */
export interface UrlImportApi {
  start: (title: string, url: string) => Promise<void>;
  status: () => Promise<UrlImportStatus>;
  cancel: () => Promise<void>;
}

/** How often a running link import is polled for progress. */
export const URL_IMPORT_POLL_MS = 400;

/** The same rule ui_bridge.cpp enforces (checkDownloadUrl), checked here first for a translated message. */
export function looksLikeHttpUrl(url: string): boolean {
  return /^https?:\/\/[^\s"]+$/i.test(url);
}
