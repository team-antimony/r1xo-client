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
  launcherVersion: string;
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
  launcherVersion: "89aaa92",
  channel: "Release",
  date: "2026-12-08",
  launcherX64: {
    id: "launcher-x64",
    name: "r1xo Launcher (Windows 64-bit)",
    version: "89aaa92",
    date: "2026-12-08",
    filename: "r1xo-launcher-89aaa92-windows-x86_64.zip",
    sizeBytes: 2039217,
    sizeLabel: "1.9 MB",
    sha256: "cded370f1eeee1cff94abdef98d8f69235cd268ab2368b3afb01293c1765db23",
    notes:
      "Recommended for Windows 64-bit. Downloads, verifies, and updates the r1xo client and dedicated server automatically while preserving r1xo.ini, profiles, and server/userraw/.",
    requiresTurnstile: true,
  },
  launcherX86: {
    id: "launcher-x86",
    name: "r1xo Launcher (Windows 32-bit)",
    version: "89aaa92",
    date: "2026-12-08",
    filename: "r1xo-launcher-89aaa92-windows-x86.zip",
    sizeBytes: 1749191,
    sizeLabel: "1.7 MB",
    sha256: "ba85e15bbf6b8f12ee4344bc1bff67659ddd4b4bf69761f9a39bd48fc377247b",
    notes:
      "Windows 32-bit launcher build with automatic verified client and server updates.",
    requiresTurnstile: true,
  },
  launcherLinuxX64: {
    id: "launcher-linux-x64",
    name: "r1xo Launcher (Linux x86_64)",
    version: "89aaa92",
    date: "2026-12-08",
    filename: "r1xo-launcher-89aaa92-linux-x86_64.zip",
    sizeBytes: 2797701,
    sizeLabel: "2.7 MB",
    sha256: "b25da8c775b5c712cdca0c659ead1e478d1b0eede560cb268a9ca427b8a2f101",
    notes:
      "Native Linux x86_64 launcher (built on Ubuntu 22.04, glibc 2.35+, requires GTK3 + WebKit2GTK 4.1). Launches CoDOL 3.19 via Proton or Wine.",
    requiresTurnstile: true,
  },
  launcherLinuxArm64: {
    id: "launcher-linux-arm64",
    name: "r1xo Launcher (Linux ARM64)",
    version: "89aaa92",
    date: "2026-12-08",
    filename: "r1xo-launcher-89aaa92-linux-aarch64.zip",
    sizeBytes: 2672595,
    sizeLabel: "2.5 MB",
    sha256: "95f643c4541e6fdb9d537b829aeb068c8ed5e780dce8bd2b6edf676c7a3ca364",
    notes:
      "Native Linux ARM64 (aarch64) launcher (requires GTK3 + WebKit2GTK 4.1).",
    requiresTurnstile: true,
  },
  client: {
    id: "client",
    name: "r1xo Standalone Client",
    version: "0.5.1",
    date: "2026-12-08",
    filename: "r1xo-client-0.5.1.zip",
    sizeBytes: 26437676,
    sizeLabel: "25.2 MB",
    sha256: "ffabbb1df781174768b6d67e5c2491b3ad2de1db366d1579acac34d4e9c39fb6",
    notes:
      "Standalone client package (r1xo.dll, overlay, local backend, embedded Python; no launcher binary). Requires your own clean retail 3.19.26.22 game install.",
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
      "Dedicated server package (codoMP_319.exe, configs, scripts, userraw/scripts/) for Windows or Linux under Wine. Requires your own retail 3.19.26.22 game install.",
    requiresTurnstile: true,
  },
};
