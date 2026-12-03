/**
 * Central site configuration.
 *
 * Designed to survive repository renames (e.g. r1-mod -> r1xo-client, r1-server -> r1xo-server):
 * - All internal page assets use relative paths (./css, ./js, ./assets).
 * - When served on GitHub Pages (<org>.github.io/<repo>/), the client repo URL is auto-detected
 *   from window.location and falls back to the defaults below for local preview or custom domains.
 */

const DEFAULTS = {
  brand: "r1xo",
  brandUpper: "R1XO",
  gameTitle: "Call of Duty: Online",
  version: "2026.12.02",
  channel: "PTB",
  compat: 1,
  targetBuilds: [
    { id: "319", label: "3.19.26.22", tag: "Retail", gamename: "CoDOL319" },
    { id: "qa", label: "3.3.3.3", tag: "QA", gamename: "CoDOLQA" }
  ],
  githubOrg: "team-antimony",
  clientRepo: "r1xo-client",
  serverRepo: "r1xo-server",
  defaultBranch: "main",
  license: "GPL-3.0",
  serverLicense: "AGPL-3.0",
  master: {
    host: "master.imaginary.network",
    udpPort: 20810,
    udpAddress: "master.imaginary.network:20810",
    httpBase: "https://master.imaginary.network"
  }
};

function detectGitHubRepo() {
  if (typeof window === "undefined") return null;
  const host = window.location.hostname || "";
  if (!host.endsWith(".github.io")) return null;
  const org = host.slice(0, -".github.io".length);
  const segs = window.location.pathname.split("/").filter(Boolean);
  const repo = segs[0] || DEFAULTS.clientRepo;
  return { org, repo };
}

const detected = detectGitHubRepo();
const org = detected ? detected.org : DEFAULTS.githubOrg;
const clientRepo = detected ? detected.repo : DEFAULTS.clientRepo;

export const SITE_CONFIG = {
  ...DEFAULTS,
  githubOrg: org,
  clientRepo,
  urls: {
    clientRepo: `https://github.com/${org}/${clientRepo}`,
    releases: `https://github.com/${org}/${clientRepo}/releases`,
    issues: `https://github.com/${org}/${clientRepo}/issues`,
    serverRepo: `https://github.com/${org}/${DEFAULTS.serverRepo}`,
    docFile: (relPath) =>
      `https://github.com/${org}/${clientRepo}/blob/${DEFAULTS.defaultBranch}/${relPath}`
  }
};
