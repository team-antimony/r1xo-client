# r1xo Website (`site/`)

Astro-based hub for **r1xo** (`r1xo.imaginary.network`) deployed on **Cloudflare Workers** with **Workers Static Assets**.

## Architecture

- **Static prerendering (`output: "static"`)**: All content pages (`/`, `/download`, `/install`, `/docs`, `/docs/[id]`, `/faq`, `/servers`, `/404`) are prerendered at build time into `dist/` and served directly from Workers Static Assets with zero Worker CPU usage.
- **On-demand Worker API routes (`export const prerender = false`)**:
  - `POST /api/download` — Verifies a single-use Cloudflare Turnstile token (`action: "download"`, strict hostname allowlist) and mints a short-lived HMAC-SHA256 download ticket.
  - `GET /api/download` — Verifies the HMAC-SHA256 ticket (constant-time digest comparison) and streams the requested archive directly from the private `RELEASES_BUCKET` R2 binding (with `Range` support and zero memory buffering), or falls back to a secret-backed `DOWNLOAD_TARGETS_JSON` map.
  - `GET /api/servers` — Same-origin read-only proxy to `https://master.imaginary.network/health` and `/api/v1/servers` (short edge cache, eliminates browser CORS failures).

## Bot & Spam Mitigation (Turnstile + Private R2)

### Why public R2 URLs are not enough
Exposing release archives on a public `r2.dev` subdomain or an unauthenticated R2 custom domain allows bots and scrapers to bypass Turnstile completely — once a URL is discovered, automated clients can hotlink and hammer egress/reads directly.

### How `r1xo.imaginary.network` gates downloads
1. **Private R2 bucket**: Keep `r1xo-releases` (`RELEASES_BUCKET`) private with `r2.dev` disabled and no public custom domain attached. Zero raw R2 or upstream download URLs appear in static HTML or client JS.
2. **Invisible Turnstile (`appearance: "interaction-only"`)**: `/download` renders Turnstile explicitly (`render=explicit`, `execution: "execute"`). Normal visitors never see a widget; Cloudflare only surfaces an interactive check if risk signals require it. Tokens are single-use and reset in `finally` after every attempt.
3. **Fail-closed server-side `siteverify`**: `src/lib/turnstile.ts` enforces `success === true`, `action === "download"`, and an exact hostname match against `TURNSTILE_HOSTNAMES` (`r1xo.imaginary.network` in production — never `localhost` or `127.0.0.1`). Any network error, timeout, or invalid payload fails closed with HTTP `403`.
4. **Short-lived HMAC-SHA256 tickets**: Passing `siteverify` mints a 120-second signed `/api/download?artifact=...&exp=...&sig=...` URL so the browser performs a native resumable download without buffering the archive in JS.
5. **Recommended Cloudflare WAF Rate Limiting**: In the Cloudflare dashboard for `r1xo.imaginary.network`, add a Rate Limiting rule on `POST /api/download` (for example, 10 requests per minute per IP, action: Block or Managed Challenge) to cap automated abuse before it reaches the Worker.

## Local Development

```powershell
cd site
npm install
Copy-Item .dev.vars.example .dev.vars
# Edit .dev.vars with local dev values (file is gitignored)
npm run dev
```

### Build, Typecheck & Local Workers Preview

```powershell
npm run cf-typegen   # regenerate worker-configuration.d.ts after editing wrangler.jsonc
npm run check        # astro check + TypeScript validation
npm run build        # build static assets + Worker bundle into dist/
npm run preview      # run locally in workerd via wrangler dev
```

## Production Secrets (Wrangler)

Configure secrets directly in Cloudflare (never commit them to `wrangler.jsonc` or git):

```powershell
wrangler secret put TURNSTILE_SECRET
wrangler secret put DOWNLOAD_SIGNING_SECRET
# Optional fallback if an artifact is not yet stored in RELEASES_BUCKET:
# wrangler secret put DOWNLOAD_TARGETS_JSON
```

Upload release archives to the private R2 bucket under:
- `releases/0.4.0/r1xo-client-0.4.0.zip`
- `releases/0.4.0/r1xo-server-0.4.0.zip`
- `releases/0.4.0/r1xo-client-0.4.0-symbols.zip`
