import type { APIRoute } from "astro";
import {
  signDownloadTicket,
  verifyDownloadTicket,
  verifyTurnstileToken,
} from "../../lib/turnstile";

export const prerender = false;

const TURNSTILE_ACTION = "download";
const DEFAULT_TTL_SECONDS = 120;
const MIN_TTL_SECONDS = 30;
const MAX_TTL_SECONDS = 300;

interface ArtifactSpec {
  filename: string;
  r2Key: string;
  contentType: string;
}

const ARTIFACTS: Record<string, ArtifactSpec> = {
  "launcher-x64": {
    filename: "r1xo-launcher-89aaa92-windows-x86_64.zip",
    r2Key: "launcher/89aaa92/r1xo-launcher-89aaa92-windows-x86_64.zip",
    contentType: "application/zip",
  },
  "launcher-x86": {
    filename: "r1xo-launcher-89aaa92-windows-x86.zip",
    r2Key: "launcher/89aaa92/r1xo-launcher-89aaa92-windows-x86.zip",
    contentType: "application/zip",
  },
  "launcher-linux-x64": {
    filename: "r1xo-launcher-89aaa92-linux-x86_64.zip",
    r2Key: "launcher/89aaa92/r1xo-launcher-89aaa92-linux-x86_64.zip",
    contentType: "application/zip",
  },
  "launcher-linux-arm64": {
    filename: "r1xo-launcher-89aaa92-linux-aarch64.zip",
    r2Key: "launcher/89aaa92/r1xo-launcher-89aaa92-linux-aarch64.zip",
    contentType: "application/zip",
  },
  client: {
    filename: "r1xo-client-0.5.1.zip",
    r2Key: "client/0.5.1/r1xo-client-0.5.1.zip",
    contentType: "application/zip",
  },
  server: {
    filename: "r1xo-server-0.5.1.zip",
    r2Key: "server/0.5.1/r1xo-server-0.5.1.zip",
    contentType: "application/zip",
  },
};

const NO_STORE_HEADERS = {
  "Cache-Control": "private, no-store",
  "X-Content-Type-Options": "nosniff",
  "Referrer-Policy": "no-referrer",
} as const;

function jsonError(message: string, status: number): Response {
  return Response.json(
    { error: message },
    { status, headers: NO_STORE_HEADERS },
  );
}

function resolveTtlSeconds(raw: string | undefined): number {
  const parsed = Number.parseInt(raw ?? "", 10);
  if (!Number.isFinite(parsed)) return DEFAULT_TTL_SECONDS;
  return Math.min(MAX_TTL_SECONDS, Math.max(MIN_TTL_SECONDS, parsed));
}

function parseFallbackTargets(
  raw: string | undefined,
): Record<string, string> | null {
  if (!raw || !raw.trim()) return null;
  try {
    const parsed = JSON.parse(raw) as unknown;
    if (!parsed || typeof parsed !== "object" || Array.isArray(parsed)) {
      return null;
    }
    const out: Record<string, string> = {};
    for (const [k, v] of Object.entries(parsed)) {
      if (typeof v === "string" && v.startsWith("https://")) {
        out[k] = v;
      }
    }
    return out;
  } catch {
    console.error(
      JSON.stringify({
        event: "download_targets_invalid_json",
      }),
    );
    return null;
  }
}

export const POST: APIRoute = async ({ request, locals, clientAddress }) => {
  const env = locals.runtime?.env;
  if (!env) {
    return jsonError("Download service unavailable.", 503);
  }

  let artifact = "";
  let token: unknown = "";

  const contentType = request.headers.get("content-type") ?? "";
  try {
    if (contentType.includes("application/json")) {
      const body = (await request.json()) as {
        artifact?: unknown;
        token?: unknown;
      };
      artifact = typeof body.artifact === "string" ? body.artifact.trim() : "";
      token = body.token;
    } else {
      const form = await request.formData();
      const rawArtifact = form.get("artifact");
      artifact = typeof rawArtifact === "string" ? rawArtifact.trim() : "";
      token = form.get("cf-turnstile-response");
    }
  } catch {
    return jsonError("Invalid request body.", 400);
  }

  const spec = ARTIFACTS[artifact];
  if (!spec) {
    return jsonError("Unknown download artifact.", 400);
  }

  const remoteIp =
    request.headers.get("CF-Connecting-IP") || clientAddress || undefined;

  const verification = await verifyTurnstileToken({
    token,
    secret: env.TURNSTILE_SECRET,
    expectedAction: TURNSTILE_ACTION,
    expectedHostnamesRaw: env.TURNSTILE_HOSTNAMES,
    remoteIp,
  });

  if (!verification.ok) {
    return jsonError("Verification failed. Please try again.", 403);
  }

  const signingSecret = env.DOWNLOAD_SIGNING_SECRET;
  if (!signingSecret || !signingSecret.trim()) {
    console.error(
      JSON.stringify({
        event: "download_misconfigured",
        reason: "missing_signing_secret",
      }),
    );
    return jsonError("Download service is not configured.", 503);
  }

  const ttlSeconds = resolveTtlSeconds(env.DOWNLOAD_TOKEN_TTL_SECONDS);
  const expiresAtSec = Math.floor(Date.now() / 1000) + ttlSeconds;
  const sig = await signDownloadTicket(artifact, expiresAtSec, signingSecret);

  const downloadUrl = `/api/download?artifact=${encodeURIComponent(artifact)}&exp=${expiresAtSec}&sig=${sig}`;

  return Response.json(
    {
      downloadUrl,
      filename: spec.filename,
      expiresAt: expiresAtSec,
    },
    { status: 200, headers: NO_STORE_HEADERS },
  );
};

export const GET: APIRoute = async ({ request, locals }) => {
  const env = locals.runtime?.env;
  if (!env) {
    return jsonError("Download service unavailable.", 503);
  }

  const url = new URL(request.url);
  const artifact = url.searchParams.get("artifact") ?? "";
  const expRaw = url.searchParams.get("exp") ?? "";
  const sig = url.searchParams.get("sig") ?? "";

  const spec = ARTIFACTS[artifact];
  if (!spec) {
    return jsonError("Invalid download link.", 400);
  }

  const expiresAtSec = Number.parseInt(expRaw, 10);
  const signingSecret = env.DOWNLOAD_SIGNING_SECRET ?? "";
  const validTicket = await verifyDownloadTicket(
    artifact,
    expiresAtSec,
    sig,
    signingSecret,
  );

  if (!validTicket) {
    return jsonError("Download link expired or invalid.", 403);
  }

  // Primary path: stream directly from private R2 bucket binding (zero memory buffering).
  if (env.RELEASES_BUCKET) {
    try {
      const object = await env.RELEASES_BUCKET.get(spec.r2Key, {
        range: request.headers,
      });

      if (object && "body" in object && object.body) {
        const headers = new Headers(NO_STORE_HEADERS);
        headers.set(
          "Content-Type",
          object.httpMetadata?.contentType || spec.contentType,
        );
        headers.set(
          "Content-Disposition",
          `attachment; filename="${spec.filename}"`,
        );
        headers.set("Accept-Ranges", "bytes");
        headers.set("ETag", object.httpEtag);

        let status = 200;
        if (object.range && "offset" in object.range && "length" in object.range) {
          const start = object.range.offset ?? 0;
          const length = object.range.length ?? object.size - start;
          const end = Math.max(start, start + length - 1);
          headers.set("Content-Range", `bytes ${start}-${end}/${object.size}`);
          headers.set("Content-Length", String(length));
          status = 206;
        } else {
          headers.set("Content-Length", String(object.size));
        }

        return new Response(object.body, { status, headers });
      }
    } catch (error) {
      console.error(
        JSON.stringify({
          event: "r2_stream_error",
          artifact,
          error: error instanceof Error ? error.message : String(error),
        }),
      );
    }
  }

  // Fallback path: secret-backed URL map (never exposed in static HTML/JS).
  const fallbackTargets = parseFallbackTargets(env.DOWNLOAD_TARGETS_JSON);
  const fallbackUrl = fallbackTargets?.[artifact];
  if (fallbackUrl) {
    return new Response(null, {
      status: 302,
      headers: {
        ...NO_STORE_HEADERS,
        Location: fallbackUrl,
      },
    });
  }

  console.error(
    JSON.stringify({
      event: "download_artifact_unavailable",
      artifact,
    }),
  );
  return jsonError("Release artifact is temporarily unavailable.", 503);
};
