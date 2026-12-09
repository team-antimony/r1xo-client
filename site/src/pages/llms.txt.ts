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
  const clientModules = DOC_MODULES.filter((m) => m.category === "client");
  const serverModules = DOC_MODULES.filter((m) => m.category === "server");

  const lines: string[] = [
    `# ${SITE_CONFIG.brand}`,
    "",
    `> Community multiplayer client and dedicated server for ${SITE_CONFIG.gameTitle} (${SITE_CONFIG.gameTitleZh}), targeting the final retail release (${SITE_CONFIG.supportedBuild.label}, build ${SITE_CONFIG.supportedBuild.build}). No copyrighted game files are distributed; players and hosts supply their own clean retail installation.`,
    "",
    "## Latest Published Release",
    "",
    `- Client & Server Version: \`${RELEASES.version}\` (tag \`${RELEASES.tag}\`, launcher commit \`${RELEASES.launcherVersion}\`, released \`${RELEASES.date}\`)`,
    `- Protocol compatibility: \`r1_compat = ${SITE_CONFIG.compat}\``,
    `- Downloads: ${base}/download`,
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
    `- Community (${SITE_CONFIG.discord.name} Discord): ${SITE_CONFIG.urls.discord}`,
    `- Master Server (UDP heartbeats & queries): \`${SITE_CONFIG.master.udpAddress}\``,
    `- Master Server HTTP API: \`${SITE_CONFIG.master.httpBase}/api/v1/servers\` (proxied same-origin at \`/api/servers\`)`,
    "",
    "## Documentation — Start Here",
    "",
    `- [Documentation Overview](${base}/docs): Unified quick-start and reference index`,
    ...INSTALL_GUIDES.map((g) => `- [${g.title}](${base}${g.href}): ${g.summary}`),
    "",
    "## Documentation — Client & Gameplay",
    "",
    ...clientModules.map((m) => `- [${m.title}](${base}/docs/${m.id}): ${m.lead}`),
    "",
    "## Documentation — Hosting & Modding",
    "",
    ...serverModules.map(
      (m) =>
        `- [${m.title}${m.experimental ? " (Experimental / WIP)" : ""}](${base}/docs/${m.id}): ${m.lead}`
    ),
    `- [FAQ](${base}/faq): Supported build, port forwarding, Linux/Proton, antivirus notes, and troubleshooting`,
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
