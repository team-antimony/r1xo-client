export interface NavItem {
  id: string;
  label: string;
  href: string;
}

export interface FeaturePillar {
  icon: "server" | "users" | "layers" | "gamepad" | "sliders" | "terminal";
  title: string;
  description: string;
}

export const SITE_CONFIG = {
  brand: "r1xo",
  brandUpper: "R1XO",
  gameTitle: "Call of Duty: Online",
  gameTitleZh: "使命召唤OL",
  version: "0.5.1",
  channel: "Release",
  compat: 1,
  supportedBuild: {
    id: "319",
    label: "3.19.26.22",
    build: "1649370",
    tag: "Retail",
    gamename: "CoDOL319",
  },
  githubOrg: "team-antimony",
  clientRepo: "r1xo",
  clientSourceRepo: "r1xo-client",
  serverRepo: "r1xo-server",
  defaultBranch: "main",
  license: "GPL-3.0",
  serverLicense: "AGPL-3.0-or-later",
  siteUrl: "https://r1xo.imaginary.network",
  master: {
    host: "master.imaginary.network",
    udpPort: 20810,
    udpAddress: "master.imaginary.network:20810",
    httpBase: "https://master.imaginary.network",
  },
  discord: {
    name: "Foundry",
    inviteCode: "WZBc688dZr",
    serverId: "1577370590493413487",
    inviteUrl: "https://discord.gg/WZBc688dZr",
    widgetUrl: "https://discord.com/widget?id=1577370590493413487&theme=dark",
  },
  urls: {
    clientRepo: "https://github.com/team-antimony/r1xo",
    clientSourceRepo: "https://github.com/team-antimony/r1xo-client",
    serverRepo: "https://github.com/team-antimony/r1xo-server",
    releases: "https://github.com/team-antimony/r1xo/releases/latest",
    issues: "https://github.com/team-antimony/r1xo/issues",
    discord: "https://discord.gg/WZBc688dZr",
    docFile: (relPath: string): string =>
      `https://github.com/team-antimony/r1xo-client/blob/main/${relPath}`,
    serverDocFile: (relPath: string): string =>
      `https://github.com/team-antimony/r1xo-server/blob/main/${relPath}`,
  },
} as const;

export const NAV_ITEMS: NavItem[] = [
  { id: "home", label: "Home", href: "/" },
  { id: "download", label: "Download", href: "/download" },
  { id: "servers", label: "Servers", href: "/servers" },
  { id: "docs", label: "Docs", href: "/docs" },
  { id: "faq", label: "FAQ", href: "/faq" },
];

export const FEATURE_PILLARS: FeaturePillar[] = [
  {
    icon: "server",
    title: "Dedicated servers",
    description:
      "Browse community servers, or start a private or LAN match directly.",
  },
  {
    icon: "users",
    title: "Play with friends",
    description:
      "Offline progression, saved loadouts, killcams, Discord presence, and direct match joining.",
  },
  {
    icon: "layers",
    title: "Mods and custom maps",
    description:
      "Stackable GSC mods, trickshot lobbies, and unsigned custom maps with automatic FastDL sync.",
  },
  {
    icon: "gamepad",
    title: "Modern PC controls",
    description:
      "High frame rates, raw mouse input, Xbox and PlayStation controller support with rumble, and classic weapon feel.",
  },
  {
    icon: "sliders",
    title: "In-game tools",
    description:
      "DevGui controls for lighting, fog, and sun cycle, controller diagnostics, and cheats-gated movement overlays.",
  },
  {
    icon: "terminal",
    title: "Console, themes & text",
    description:
      "Drop-down console with autocomplete, menu themes, English text overlays, and Windows or Proton support.",
  },
];
