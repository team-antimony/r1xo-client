export type ArtifactId =
  | "launcher-x64"
  | "launcher-x86"
  | "launcher-linux-x64"
  | "launcher-linux-arm64"
  | "client"
  | "server";

export interface ReleaseEntry {
  id: ArtifactId;
  name: string;
  version: string;
  date: string;
  filename: string;
  sizeBytes: number;
  sizeLabel: string;
  sha256: string;
  notes: string;
  requiresTurnstile: boolean;
  externalUrl?: string;
}

export interface ReleaseBundle {
  version: string;
  tag: string;
  channel: string;
  date: string;
  launcherX64: ReleaseEntry;
  launcherX86: ReleaseEntry;
  launcherLinuxX64: ReleaseEntry;
  launcherLinuxArm64: ReleaseEntry;
  client: ReleaseEntry;
  server: ReleaseEntry;
}

export const RELEASES: ReleaseBundle = {
  version: "0.5.1",
  tag: "v0.5.1",
  channel: "Release",
  date: "2026-12-08",
  launcherX64: {
    id: "launcher-x64",
    name: "r1xo Launcher (Windows 64-bit)",
    version: "0.5.1",
    date: "2026-12-08",
    filename: "r1xo-launcher-0.5.1-windows-x86_64.zip",
    sizeBytes: 1985227,
    sizeLabel: "1.9 MB",
    sha256: "a39dfe3d08d2a0f543f41b4e4a8a1440044f8bc338e307fba38d2f2196273c99",
    notes:
      "Recommended for Windows 64-bit. Downloads, verifies, and updates the r1xo client and dedicated server automatically while preserving r1xo.ini, profiles, and server/userraw/.",
    requiresTurnstile: true,
  },
  launcherX86: {
    id: "launcher-x86",
    name: "r1xo Launcher (Windows 32-bit)",
    version: "0.5.1",
    date: "2026-12-08",
    filename: "r1xo-launcher-0.5.1-windows-x86.zip",
    sizeBytes: 1709313,
    sizeLabel: "1.6 MB",
    sha256: "1ea0fc7ba009679a03c7ba5980fdf35b43f2eab3367b66a416350ca17b985e70",
    notes:
      "Windows 32-bit launcher build with automatic verified client and server updates.",
    requiresTurnstile: true,
  },
  launcherLinuxX64: {
    id: "launcher-linux-x64",
    name: "r1xo Launcher (Linux x86_64)",
    version: "0.5.1",
    date: "2026-12-08",
    filename: "r1xo-launcher-0.5.1-linux-x86_64.zip",
    sizeBytes: 2795867,
    sizeLabel: "2.7 MB",
    sha256: "859657286fbd8ed417b2b02554074e3cb336733438e6e748e28a160ca0d2449d",
    notes:
      "Native Linux x86_64 launcher (built on Ubuntu 22.04, glibc 2.35+, requires GTK3 + WebKit2GTK 4.1). Launches CoDOL 3.19 via Proton or Wine.",
    requiresTurnstile: true,
  },
  launcherLinuxArm64: {
    id: "launcher-linux-arm64",
    name: "r1xo Launcher (Linux ARM64)",
    version: "0.5.1",
    date: "2026-12-08",
    filename: "r1xo-launcher-0.5.1-linux-aarch64.zip",
    sizeBytes: 2672762,
    sizeLabel: "2.5 MB",
    sha256: "9571945b12564919cc83e1b98cbe1230fad7169139f9311098a0032702c6090a",
    notes:
      "Native Linux ARM64 (aarch64) launcher (requires GTK3 + WebKit2GTK 4.1).",
    requiresTurnstile: true,
  },
  client: {
    id: "client",
    name: "r1xo Client Payload",
    version: "0.5.1",
    date: "2026-12-08",
    filename: "r1xo-client-0.5.1.zip",
    sizeBytes: 26437676,
    sizeLabel: "25.2 MB",
    sha256: "ffabbb1df781174768b6d67e5c2491b3ad2de1db366d1579acac34d4e9c39fb6",
    notes:
      "Standalone client mod payload (r1xo.dll, overlay, local backend, embedded Python; no launcher binary). Requires your own clean retail 3.19.26.22 game install.",
    requiresTurnstile: true,
  },
  server: {
    id: "server",
    name: "r1xo Dedicated Server",
    version: "0.5.1",
    date: "2026-12-08",
    filename: "r1xo-server-0.5.1.zip",
    sizeBytes: 11120362,
    sizeLabel: "10.6 MB",
    sha256: "b5badb6242a8a806598e30533fcbab7a69c5a333605713f6a46cb7d602e13f77",
    notes:
      "100% 3.19-native dedicated server package (codoMP_319.exe, configs, clean-room scripts, userraw/scripts/) for Windows or Linux under Wine. Requires your own retail 3.19.26.22 game install.",
    requiresTurnstile: true,
  },
};
