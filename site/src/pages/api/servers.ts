import type { APIRoute } from "astro";

export const prerender = false;

const DEFAULT_MASTER_BASE = "https://master.imaginary.network";
const UPSTREAM_TIMEOUT_MS = 5_000;

export const GET: APIRoute = async ({ locals }) => {
  const masterBase = (
    locals.runtime?.env?.MASTER_HTTP_BASE || DEFAULT_MASTER_BASE
  ).replace(/\/+$/, "");

  try {
    const [healthRes, serversRes] = await Promise.all([
      fetch(`${masterBase}/health`, {
        signal: AbortSignal.timeout(UPSTREAM_TIMEOUT_MS),
        headers: { Accept: "application/json" },
      }),
      fetch(`${masterBase}/api/v1/servers`, {
        signal: AbortSignal.timeout(UPSTREAM_TIMEOUT_MS),
        headers: { Accept: "application/json" },
      }),
    ]);

    if (!healthRes.ok || !serversRes.ok) {
      console.error(
        JSON.stringify({
          event: "master_proxy_http_error",
          healthStatus: healthRes.status,
          serversStatus: serversRes.status,
        }),
      );
      return Response.json(
        { error: `Master HTTP ${healthRes.status}/${serversRes.status}` },
        { status: 502, headers: { "Cache-Control": "no-store" } },
      );
    }

    const [health, serversPayload] = (await Promise.all([
      healthRes.json(),
      serversRes.json(),
    ])) as [Record<string, unknown>, { servers?: unknown[] }];

    return Response.json(
      {
        health,
        servers: Array.isArray(serversPayload?.servers)
          ? serversPayload.servers
          : [],
        fetchedAt: new Date().toISOString(),
      },
      {
        status: 200,
        headers: {
          "Cache-Control": "public, max-age=5, s-maxage=10",
          "X-Content-Type-Options": "nosniff",
        },
      },
    );
  } catch (error) {
    console.error(
      JSON.stringify({
        event: "master_proxy_failed",
        error: error instanceof Error ? error.message : String(error),
      }),
    );
    return Response.json(
      { error: "Master server unreachable" },
      { status: 502, headers: { "Cache-Control": "no-store" } },
    );
  }
};
