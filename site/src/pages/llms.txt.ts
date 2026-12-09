import type { APIRoute } from "astro";
import { DOC_MODULES } from "../data/docs";
import { INSTALL_GUIDES } from "../data/install";
import { RELEASES } from "../data/releases";
import { SITE_CONFIG } from "../data/site";

export const prerender = true;

export const GET: APIRoute = () => {
  const base = SITE_CONFIG.siteUrl;
  const artifacts = [
    RELEASES.launcherX64,
    RELEASES.launcherX86,
    RELEASES.launcherLinuxX64,
    RELEASES.launcherLinuxArm64,
    RELEASES.client,
    RELEASES.server,
  ];

  const lines: string[] = [
    `# ${SITE_CONFIG.brand}`,
    "",
    `> Community multiplayer client and dedicated server for ${SITE_CONFIG.gameTitle} (${SITE_CONFIG.gameTitleZh}) ${SITE_CONFIG.supportedBuild.label} (retail, build ${SITE_CONFIG.supportedBuild.build}). No copyrighted game files are distributed; players and hosts must supply their own clean ${SITE_CONFIG.supportedBuild.label} installation.`,
    "",
    "## Latest Published Release",
    "",
    `- Client & Server Version: \`${RELEASES.version}\` (tag \`${RELEASES.tag}\`, launcher commit \`${RELEASES.launcherVersion}\`, released \`${RELEASES.date}\`)`,
    `- Protocol compatibility: \`r1_compat = ${SITE_CONFIG.compat}\``,
    `- Supported game build: \`${SITE_CONFIG.supportedBuild.label}\` (retail \`codoMP_client_shipRetail.exe\`, build \`${SITE_CONFIG.supportedBuild.build}\`)`,
    `- Downloads: gated via Turnstile at ${base}/download`,
    "",
    `### Release Artifacts (${RELEASES.tag})`,
    "",
    ...artifacts.map(
      (a) => `- \`${a.id}\` (\`${a.filename}\`, ${a.sizeLabel}, SHA-256 \`${a.sha256}\`): ${a.notes}`
    ),
    "",
    "## Endpoints & Master Server",
    "",
    `- Website: ${base}/`,
    `- Downloads: ${base}/download`,
    `- Live Server Browser: ${base}/servers`,
    `- Master Server (UDP heartbeats & queries): \`${SITE_CONFIG.master.udpAddress}\``,
    `- Master Server HTTP API: \`${SITE_CONFIG.master.httpBase}/api/v1/servers\` (proxied same-origin at \`/api/servers\`)`,
    "",
    "## Quick-Start Guides",
    "",
    ...INSTALL_GUIDES.map((g) => `- [${g.title}](${base}${g.href}): ${g.summary}`),
    "",
    "## Documentation",
    "",
    `- [Documentation Overview](${base}/docs): Quick-start links and full reference index`,
    ...DOC_MODULES.map((m) => `- [${m.title}](${base}/docs/${m.id}): ${m.lead}`),
    `- [FAQ](${base}/faq): Requirements, port forwarding, Linux/Proton, antivirus notes, and troubleshooting`,
    "",
    "## Source Repositories & Licenses",
    "",
    `- Distribution & Website: ${SITE_CONFIG.urls.clientRepo}`,
    `- Client Source (${SITE_CONFIG.license}): ${SITE_CONFIG.urls.clientSourceRepo}`,
    `- Server Source (${SITE_CONFIG.serverLicense}): ${SITE_CONFIG.urls.serverRepo}`,
    "",
  ];

  return new Response(lines.join("\n"), {
    headers: {
      "Content-Type": "text/plain; charset=utf-8",
    },
  });
};
