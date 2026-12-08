const SITEVERIFY_URL =
  "https://challenges.cloudflare.com/turnstile/v0/siteverify";
const SITEVERIFY_TIMEOUT_MS = 10_000;
const MAX_TOKEN_LENGTH = 2048;

export interface TurnstileVerifyParams {
  token: unknown;
  secret: string | undefined;
  expectedAction: string;
  expectedHostnamesRaw: string | undefined;
  remoteIp?: string;
}

export interface TurnstileVerifyResult {
  ok: boolean;
  reason?: string;
}

interface SiteverifyPayload {
  success?: boolean;
  hostname?: string;
  action?: string;
  "error-codes"?: string[];
}

export function parseAllowedHostnames(raw: string | undefined): Set<string> {
  return new Set(
    (raw ?? "")
      .split(",")
      .map((host) => host.trim().toLowerCase())
      .filter(Boolean),
  );
}

/**
 * Canonical fail-closed Cloudflare Turnstile server-side verification.
 * Requires success === true, exact action match, and exact hostname allowlist match.
 */
export async function verifyTurnstileToken(
  params: TurnstileVerifyParams,
): Promise<TurnstileVerifyResult> {
  const { token, secret, expectedAction, expectedHostnamesRaw, remoteIp } =
    params;

  if (!secret || !secret.trim()) {
    console.error(
      JSON.stringify({
        event: "turnstile_misconfigured",
        reason: "missing_secret",
      }),
    );
    return { ok: false, reason: "misconfigured" };
  }

  const expectedHostnames = parseAllowedHostnames(expectedHostnamesRaw);
  if (expectedHostnames.size === 0) {
    console.error(
      JSON.stringify({
        event: "turnstile_misconfigured",
        reason: "missing_hostnames",
      }),
    );
    return { ok: false, reason: "misconfigured" };
  }

  if (
    typeof token !== "string" ||
    token.length === 0 ||
    token.length > MAX_TOKEN_LENGTH
  ) {
    return { ok: false, reason: "invalid_token" };
  }

  const body = new URLSearchParams({
    secret,
    response: token,
  });
  if (remoteIp) {
    body.set("remoteip", remoteIp);
  }

  let payload: SiteverifyPayload;
  try {
    const response = await fetch(SITEVERIFY_URL, {
      method: "POST",
      headers: { "Content-Type": "application/x-www-form-urlencoded" },
      signal: AbortSignal.timeout(SITEVERIFY_TIMEOUT_MS),
      body,
    });
    if (!response.ok) {
      console.error(
        JSON.stringify({
          event: "turnstile_http_error",
          status: response.status,
        }),
      );
      return { ok: false, reason: "upstream_error" };
    }
    payload = (await response.json()) as SiteverifyPayload;
  } catch (error) {
    console.error(
      JSON.stringify({
        event: "turnstile_fetch_failed",
        error: error instanceof Error ? error.message : String(error),
      }),
    );
    return { ok: false, reason: "network_error" };
  }

  const hostname =
    typeof payload.hostname === "string" ? payload.hostname.toLowerCase() : "";

  if (
    payload.success !== true ||
    payload.action !== expectedAction ||
    !expectedHostnames.has(hostname)
  ) {
    console.warn(
      JSON.stringify({
        event: "turnstile_rejected",
        success: payload.success === true,
        actionMatched: payload.action === expectedAction,
        hostnameMatched: expectedHostnames.has(hostname),
        errorCodes: Array.isArray(payload["error-codes"])
          ? payload["error-codes"]
          : [],
      }),
    );
    return { ok: false, reason: "rejected" };
  }

  return { ok: true };
}

function bytesToHex(bytes: Uint8Array): string {
  return Array.from(bytes, (b) => b.toString(16).padStart(2, "0")).join("");
}

function hexToBytes(hex: string): Uint8Array<ArrayBuffer> | null {
  if (hex.length !== 64 || !/^[0-9a-f]{64}$/i.test(hex)) {
    return null;
  }
  const bytes = new Uint8Array(new ArrayBuffer(32));
  for (let i = 0; i < 32; i++) {
    bytes[i] = Number.parseInt(hex.slice(i * 2, i * 2 + 2), 16);
  }
  return bytes;
}

async function importHmacKey(
  secret: string,
  usages: KeyUsage[],
): Promise<CryptoKey> {
  const keyBytes = new TextEncoder().encode(secret);
  return crypto.subtle.importKey(
    "raw",
    keyBytes,
    { name: "HMAC", hash: "SHA-256" },
    false,
    usages,
  );
}

/**
 * Mints a short-lived HMAC-SHA256 signature binding an artifact ID and Unix expiry timestamp.
 */
export async function signDownloadTicket(
  artifactId: string,
  expiresAtSec: number,
  secret: string,
): Promise<string> {
  const key = await importHmacKey(secret, ["sign"]);
  const message = new TextEncoder().encode(`${artifactId}:${expiresAtSec}`);
  const mac = await crypto.subtle.sign("HMAC", key, message);
  return bytesToHex(new Uint8Array(mac));
}

/**
 * Verifies an HMAC-SHA256 download ticket using Web Crypto constant-time verification.
 */
export async function verifyDownloadTicket(
  artifactId: string,
  expiresAtSec: number,
  providedSig: string,
  secret: string,
  nowSec = Math.floor(Date.now() / 1000),
): Promise<boolean> {
  if (
    !secret ||
    !providedSig ||
    !Number.isSafeInteger(expiresAtSec) ||
    expiresAtSec <= nowSec
  ) {
    return false;
  }

  const sigBytes = hexToBytes(providedSig);
  if (!sigBytes) {
    return false;
  }

  const key = await importHmacKey(secret, ["verify"]);
  const message = new TextEncoder().encode(`${artifactId}:${expiresAtSec}`);
  return crypto.subtle.verify("HMAC", key, sigBytes, message);
}
