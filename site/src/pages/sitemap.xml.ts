import type { APIRoute } from "astro";
import { DOC_MODULES } from "../data/docs";

export const prerender = true;

const BASE = "https://r1xo.imaginary.network";

export const GET: APIRoute = () => {
  const staticPaths = ["/", "/download/", "/install/", "/docs/", "/servers/", "/faq/"];
  const docPaths = DOC_MODULES.slice(1).map((mod) => `/docs/${mod.id}/`);
  const urls = [...staticPaths, ...docPaths];

  const body = `<?xml version="1.0" encoding="UTF-8"?>
<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">
${urls.map((p) => `  <url><loc>${BASE}${p}</loc></url>`).join("\n")}
</urlset>
`;

  return new Response(body, {
    headers: {
      "Content-Type": "application/xml; charset=utf-8",
    },
  });
};
