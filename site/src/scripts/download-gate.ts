/**
 * Invisible Turnstile download gate for /download.
 * Renders explicitly with appearance: "interaction-only" and execution: "execute",
 * redeems single-use tokens via POST /api/download, and resets the widget in finally.
 */

type TurnstileRenderOptions = {
  sitekey: string;
  action: string;
  appearance?: "always" | "execute" | "interaction-only";
  execution?: "render" | "execute";
  callback?: (token: string) => void;
  "error-callback"?: (code?: string) => void;
  "expired-callback"?: () => void;
};

type TurnstileApi = {
  render: (
    container: HTMLElement,
    options: TurnstileRenderOptions,
  ) => string;
  execute: (containerOrWidgetId: HTMLElement | string) => void;
  reset: (widgetId?: string) => void;
};

const turnstileWindow = window as Window & { turnstile?: TurnstileApi };

const TURNSTILE_SCRIPT_SRC =
  "https://challenges.cloudflare.com/turnstile/v0/api.js?render=explicit";

function loadTurnstileScript(): Promise<TurnstileApi> {
  if (turnstileWindow.turnstile) {
    return Promise.resolve(turnstileWindow.turnstile);
  }

  return new Promise((resolve, reject) => {
    const existing = document.querySelector<HTMLScriptElement>(
      `script[src="${TURNSTILE_SCRIPT_SRC}"]`,
    );
    const onLoad = () => {
      if (turnstileWindow.turnstile) {
        resolve(turnstileWindow.turnstile);
      } else {
        reject(new Error("Turnstile failed to initialize."));
      }
    };
    const onError = () => reject(new Error("Could not load verification script."));

    if (existing) {
      existing.addEventListener("load", onLoad, { once: true });
      existing.addEventListener("error", onError, { once: true });
      return;
    }

    const script = document.createElement("script");
    script.src = TURNSTILE_SCRIPT_SRC;
    script.async = true;
    script.defer = true;
    script.addEventListener("load", onLoad, { once: true });
    script.addEventListener("error", onError, { once: true });
    document.head.appendChild(script);
  });
}

export function initDownloadGate(): void {
  const container = document.getElementById("download-turnstile");
  const buttons = Array.from(
    document.querySelectorAll<HTMLButtonElement>("[data-download-artifact]"),
  );
  if (!container || buttons.length === 0) return;

  const statusEl = document.getElementById("download-status");
  const sitekey = (container.dataset.sitekey ?? "").trim();

  let widgetId: string | undefined;
  let busy = false;
  let pendingResolve: ((token: string) => void) | null = null;
  let pendingReject: ((err: Error) => void) | null = null;

  const setStatus = (text: string, isError = false) => {
    if (!statusEl) return;
    statusEl.textContent = text;
    statusEl.dataset.state = isError ? "error" : "info";
  };

  const setButtonsDisabled = (disabled: boolean) => {
    for (const btn of buttons) {
      btn.disabled = disabled;
    }
  };

  const ensureWidget = async (): Promise<string> => {
    if (!sitekey) {
      throw new Error("Download verification is not configured.");
    }
    const api = await loadTurnstileScript();
    if (widgetId !== undefined) return widgetId;

    widgetId = api.render(container, {
      sitekey,
      action: "download",
      appearance: "interaction-only",
      execution: "execute",
      callback: (token: string) => {
        const resolve = pendingResolve;
        pendingResolve = null;
        pendingReject = null;
        resolve?.(token);
      },
      "error-callback": () => {
        const reject = pendingReject;
        pendingResolve = null;
        pendingReject = null;
        reject?.(new Error("Verification check failed. Please try again."));
      },
      "expired-callback": () => {
        const reject = pendingReject;
        pendingResolve = null;
        pendingReject = null;
        reject?.(new Error("Verification expired. Please try again."));
      },
    });
    return widgetId;
  };

  const requestFreshToken = async (): Promise<string> => {
    const id = await ensureWidget();
    const api = turnstileWindow.turnstile;
    if (!api) throw new Error("Verification script unavailable.");

    return new Promise<string>((resolve, reject) => {
      pendingResolve = resolve;
      pendingReject = reject;
      api.execute(id);
    });
  };

  const handleDownload = async (artifactId: string) => {
    if (busy) return;
    busy = true;
    setButtonsDisabled(true);
    setStatus("Verifying request…");

    try {
      const token = await requestFreshToken();
      setStatus("Preparing download…");

      const response = await fetch("/api/download", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ artifact: artifactId, token }),
      });

      const data = (await response.json().catch(() => ({}))) as {
        downloadUrl?: string;
        filename?: string;
        error?: string;
      };

      if (!response.ok || !data.downloadUrl) {
        throw new Error(data.error || "Download request rejected.");
      }

      setStatus(`Starting download: ${data.filename || artifactId}`);
      window.location.assign(data.downloadUrl);
    } catch (error) {
      const message =
        error instanceof Error ? error.message : "Download failed.";
      setStatus(message, true);
    } finally {
      pendingResolve = null;
      pendingReject = null;
      if (widgetId !== undefined) {
        turnstileWindow.turnstile?.reset(widgetId);
      }
      busy = false;
      setButtonsDisabled(false);
    }
  };

  for (const btn of buttons) {
    btn.addEventListener("click", () => {
      const artifactId = (btn.dataset.downloadArtifact ?? "").trim();
      if (artifactId) {
        void handleDownload(artifactId);
      }
    });
  }
}

initDownloadGate();
