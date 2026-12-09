import type { APIRoute } from "astro";
import { DOC_MODULES } from "../data/docs";
import { INSTALL_GUIDES } from "../data/install";

export const prerender = true;

const BASE = "https://r1xo.imaginary.network";

export const GET: APIRoute = () => {
  const staticPaths = ["/", "/download/", "/docs/", "/servers/", "/faq/"];
  const installPaths = INSTALL_GUIDES.map((g) => (g.href === "/install" ? "/install/" : `${g.href}/`));
  const docPaths = DOC_MODULES.map((mod) => `/docs/${mod.id}/`);
  const urls = [...staticPaths, ...installPaths, ...docPaths];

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
