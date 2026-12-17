import { useEffect, useRef, useState } from "react";
import type { LibraryItem, UrlImportError, UrlImportPhase, UrlImportStatus, WallpaperType } from "../types";
import { Dialog } from "./Dialog";
import { Button } from "./Button";
import { handleRadioGroupKeyDown } from "../radioGroupNav";
import { useI18n } from "../i18n/I18nContext";
import type { Strings } from "../i18n/strings";
import { looksLikeHttpUrl, URL_IMPORT_POLL_MS, type UrlImportApi } from "../urlImport";
import styles from "./AddWallpaperDialog.module.css";

interface AddWallpaperDialogProps {
  onClose: () => void;
  /** Resolves to whether the import actually happened — the dialog stays open if not (e.g. the user cancelled the file picker). Throws (e.g. a duplicate title) instead of resolving falsy for an actual failure. */
  onImport: (title: string, type: WallpaperType) => Promise<boolean>;
  urlImport: UrlImportApi;
  /** Called with the new library entry once a link import has finished. */
  onUrlImported: (item: LibraryItem) => void;
  /** Defaults to URL_IMPORT_POLL_MS; tests shorten it. */
  pollIntervalMs?: number;
}

type Source = "file" | "link";

function urlImportErrorMessage(t: Strings, error: UrlImportError | undefined): string {
  const strings = t.addWallpaperDialog;
  switch (error) {
    case "toolSetupFailed":
      return strings.errorToolSetupFailed;
    case "siteFailed":
      return strings.errorSiteFailed;
    case "tooLarge":
      return strings.errorTooLarge;
    case "unsupportedMedia":
      return strings.errorUnsupportedMedia;
    case "importFailed":
      return strings.errorImportFailed;
    case "networkFailed":
    default:
      return strings.errorNetworkFailed;
  }
}

function phaseLabel(t: Strings, phase: UrlImportPhase): string {
  switch (phase) {
    case "preparing":
      return t.addWallpaperDialog.phasePreparing;
    case "processing":
      return t.addWallpaperDialog.phaseProcessing;
    default:
      return t.addWallpaperDialog.phaseDownloading;
  }
}

export function AddWallpaperDialog({
  onClose,
  onImport,
  urlImport,
  onUrlImported,
  pollIntervalMs = URL_IMPORT_POLL_MS,
}: AddWallpaperDialogProps) {
  const { t } = useI18n();
  const TYPE_OPTIONS: { value: WallpaperType; label: string; hint: string }[] = [
    { value: "video", label: t.wallpaperType.video, hint: t.addWallpaperDialog.typeHintVideo },
    { value: "image", label: t.wallpaperType.image, hint: t.addWallpaperDialog.typeHintImage },
    { value: "web", label: t.wallpaperType.web, hint: t.addWallpaperDialog.typeHintWeb },
  ];
  const SOURCE_OPTIONS: { value: Source; label: string }[] = [
    { value: "file", label: t.addWallpaperDialog.sourceFile },
    { value: "link", label: t.addWallpaperDialog.sourceLink },
  ];
  const [title, setTitle] = useState("");
  const [source, setSource] = useState<Source>("file");
  const [type, setType] = useState<WallpaperType>("video");
  const [url, setUrl] = useState("");
  const [busy, setBusy] = useState(false);
  const [statusMessage, setStatusMessage] = useState<string | null>(null);
  // Cancelling the file picker isn't an error — only a thrown import
  // failure should read as one (and get role="alert" for immediate
  // announcement instead of the calmer role="status").
  const [statusIsError, setStatusIsError] = useState(false);
  // yt-dlp's own (English) reason, shown under a failed link import's message.
  const [statusDetail, setStatusDetail] = useState<string | null>(null);
  const [progress, setProgress] = useState<{ phase: UrlImportPhase; fraction: number | null } | null>(
    null,
  );
  const [cancelling, setCancelling] = useState(false);

  // Polling stops once the dialog is gone. A download still running then
  // carries on natively; its result is dropped by the next start.
  const mounted = useRef(true);
  useEffect(() => {
    mounted.current = true;
    return () => {
      mounted.current = false;
    };
  }, []);

  // Ignored while an import is in flight — otherwise closing mid-import
  // doesn't stop it from completing and adding the wallpaper anyway once
  // it resolves after the dialog is already gone.
  function guardedClose() {
    if (!busy) onClose();
  }

  function showStatus(message: string, isError: boolean, detail: string | null = null) {
    setStatusMessage(message);
    setStatusIsError(isError);
    setStatusDetail(detail);
  }

  async function handleImport() {
    const trimmed = title.trim();
    if (!trimmed || busy) return;
    setBusy(true);
    setStatusMessage(null);
    setStatusIsError(false);
    setStatusDetail(null);
    try {
      const imported = await onImport(trimmed, type);
      if (imported) {
        onClose();
        return;
      }
      setStatusMessage(t.addWallpaperDialog.cancelledMessage);
    } catch (error) {
      setStatusIsError(true);
      setStatusMessage(error instanceof Error ? error.message : t.addWallpaperDialog.genericFailedMessage);
    } finally {
      setBusy(false);
    }
  }

  async function pollUntilEnded() {
    for (;;) {
      await new Promise((resolve) => setTimeout(resolve, pollIntervalMs));
      if (!mounted.current) return;
      let status: UrlImportStatus;
      try {
        status = await urlImport.status();
      } catch (error) {
        showStatus(error instanceof Error ? error.message : t.addWallpaperDialog.genericFailedMessage, true);
        return;
      }
      if (!mounted.current) return;
      switch (status.phase) {
        case "preparing":
        case "downloading":
        case "processing":
          setProgress({ phase: status.phase, fraction: status.fraction });
          continue;
        case "done":
          if (status.item) onUrlImported(status.item);
          onClose();
          return;
        case "failed":
          showStatus(urlImportErrorMessage(t, status.error), true, status.detail || null);
          return;
        case "cancelled":
          showStatus(t.addWallpaperDialog.downloadCancelled, false);
          return;
        case "idle":
          return;
      }
    }
  }

  async function handleUrlImport() {
    const trimmedTitle = title.trim();
    const trimmedUrl = url.trim();
    if (!trimmedTitle || !trimmedUrl || busy) return;
    if (!looksLikeHttpUrl(trimmedUrl)) {
      showStatus(t.addWallpaperDialog.invalidUrl, true);
      return;
    }
    setBusy(true);
    setCancelling(false);
    setStatusMessage(null);
    setStatusDetail(null);
    setProgress({ phase: "downloading", fraction: null });
    try {
      await urlImport.start(trimmedTitle, trimmedUrl);
      await pollUntilEnded();
    } catch (error) {
      showStatus(error instanceof Error ? error.message : t.addWallpaperDialog.genericFailedMessage, true);
    } finally {
      if (mounted.current) {
        setBusy(false);
        setProgress(null);
        setCancelling(false);
      }
    }
  }

  async function handleCancelDownload() {
    setCancelling(true);
    try {
      await urlImport.cancel();
    } catch (error) {
      console.error("Failed to cancel the download", error);
    }
  }

  const downloading = busy && source === "link";
  const canSubmit = source === "file" ? Boolean(title.trim()) : Boolean(title.trim() && url.trim());

  let primaryLabel: string;
  if (source === "file") {
    primaryLabel = busy ? t.addWallpaperDialog.importing : t.addWallpaperDialog.chooseFileAndImport;
  } else {
    primaryLabel = t.addWallpaperDialog.downloadAndImport;
  }

  const percent = progress?.fraction != null ? Math.round(Math.min(1, Math.max(0, progress.fraction)) * 100) : null;

  return (
    <Dialog
      title={t.addWallpaperDialog.title}
      onClose={guardedClose}
      footer={
        <>
          {downloading ? (
            <Button variant="ghost" onClick={handleCancelDownload} disabled={cancelling}>
              {cancelling ? t.addWallpaperDialog.cancelling : t.addWallpaperDialog.cancelDownload}
            </Button>
          ) : (
            <Button variant="ghost" onClick={guardedClose} disabled={busy}>
              {t.common.cancel}
            </Button>
          )}
          <Button
            variant="primary"
            onClick={source === "file" ? handleImport : handleUrlImport}
            disabled={!canSubmit || busy}
          >
            {primaryLabel}
          </Button>
        </>
      }
    >
      <label className={styles.field}>
        <span className={styles.fieldLabel}>{t.addWallpaperDialog.titleFieldLabel}</span>
        <input
          autoFocus
          className={styles.input}
          value={title}
          onChange={(event) => setTitle(event.target.value)}
          placeholder={t.addWallpaperDialog.titlePlaceholder}
          disabled={busy}
        />
      </label>

      <span className={styles.fieldLabel} id="wallpaper-source-label">
        {t.addWallpaperDialog.sourceFieldLabel}
      </span>
      <div
        className={styles.sourceGrid}
        role="radiogroup"
        aria-labelledby="wallpaper-source-label"
        onKeyDown={handleRadioGroupKeyDown}
      >
        {SOURCE_OPTIONS.map((option) => (
          <button
            type="button"
            role="radio"
            aria-checked={source === option.value}
            tabIndex={source === option.value ? 0 : -1}
            key={option.value}
            disabled={busy}
            className={[styles.typeOption, styles.sourceOption, source === option.value ? styles.typeOptionActive : ""]
              .filter(Boolean)
              .join(" ")}
            onClick={() => {
              setSource(option.value);
              setStatusMessage(null);
              setStatusDetail(null);
            }}
          >
            <span className={styles.typeOptionLabel}>{option.label}</span>
          </button>
        ))}
      </div>

      {source === "file" ? (
        <>
          <span className={styles.fieldLabel} id="wallpaper-type-label">
            {t.addWallpaperDialog.typeFieldLabel}
          </span>
          <div
            className={styles.typeGrid}
            role="radiogroup"
            aria-labelledby="wallpaper-type-label"
            onKeyDown={handleRadioGroupKeyDown}
          >
            {TYPE_OPTIONS.map((option) => (
              <button
                type="button"
                role="radio"
                aria-checked={type === option.value}
                tabIndex={type === option.value ? 0 : -1}
                key={option.value}
                className={[styles.typeOption, type === option.value ? styles.typeOptionActive : ""]
                  .filter(Boolean)
                  .join(" ")}
                onClick={() => setType(option.value)}
              >
                <span className={styles.typeOptionLabel}>{option.label}</span>
                <span className={styles.typeOptionHint}>{option.hint}</span>
              </button>
            ))}
          </div>
          <p className={styles.note}>{t.addWallpaperDialog.note}</p>
        </>
      ) : (
        <>
          <label className={styles.field}>
            <span className={styles.fieldLabel}>{t.addWallpaperDialog.urlFieldLabel}</span>
            <input
              type="url"
              className={styles.input}
              value={url}
              onChange={(event) => setUrl(event.target.value)}
              placeholder={t.addWallpaperDialog.urlPlaceholder}
              spellCheck={false}
              autoComplete="off"
              disabled={busy}
            />
            <span className={styles.typeOptionHint}>{t.addWallpaperDialog.linkHint}</span>
          </label>
          {progress && (
            <div className={styles.progress}>
              <div className={styles.progressLabel}>
                <span>{phaseLabel(t, progress.phase)}</span>
                {percent != null && <span>{percent}%</span>}
              </div>
              <div
                className={styles.progressTrack}
                role="progressbar"
                aria-label={phaseLabel(t, progress.phase)}
                aria-valuemin={0}
                aria-valuemax={100}
                aria-valuenow={percent ?? undefined}
              >
                <div
                  className={percent == null ? styles.progressIndeterminate : styles.progressFill}
                  style={percent == null ? undefined : { width: `${percent}%` }}
                />
              </div>
            </div>
          )}
          <p className={styles.note}>{t.addWallpaperDialog.linkNote}</p>
        </>
      )}
      {statusMessage && (
        <p
          role={statusIsError ? "alert" : "status"}
          className={statusIsError ? styles.errorNote : styles.cancelledNote}
        >
          {statusMessage}
          {statusDetail && <span className={styles.errorDetail}>{statusDetail}</span>}
        </p>
      )}
    </Dialog>
  );
}
