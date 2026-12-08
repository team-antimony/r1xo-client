export type ArtifactId = "client" | "server" | "client-symbols";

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
  client: ReleaseEntry;
  server: ReleaseEntry;
  symbols: ReleaseEntry;
}

export const RELEASES: ReleaseBundle = {
  version: "0.4.0",
  tag: "v0.4.0",
  channel: "Beta 5",
  date: "2026-12-06",
  client: {
    id: "client",
    name: "r1xo Client",
    version: "0.4.0",
    date: "2026-12-06",
    filename: "r1xo-client-0.4.0.zip",
    sizeBytes: 24409065,
    sizeLabel: "23.3 MB",
    sha256: "a512f02c9cdb799006035df92a70e112b385b2d25a7cd268532b02137a794104",
    notes:
      "Drop-in client archive with launcher (r1xo.exe), mod DLLs, overlay, and embedded Python local backend. Requires your own clean retail 3.19.26.22 game install.",
    requiresTurnstile: true,
  },
  server: {
    id: "server",
    name: "r1xo Dedicated Server",
    version: "0.4.0",
    date: "2026-12-06",
    filename: "r1xo-server-0.4.0.zip",
    sizeBytes: 13410391,
    sizeLabel: "12.8 MB",
    sha256: "18575156730f508b11629355f4e39f1b32bf2b2907a82fe0c832dc7c01016b05",
    notes:
      "Dedicated server package (codoMP_319.exe, configs, scripts, and data layout) for Windows or Linux under Wine. Requires your own retail 3.19.26.22 game install.",
    requiresTurnstile: true,
  },
  symbols: {
    id: "client-symbols",
    name: "Client Debug Symbols",
    version: "0.4.0",
    date: "2026-12-06",
    filename: "r1xo-client-0.4.0-symbols.zip",
    sizeBytes: 3588986,
    sizeLabel: "3.4 MB",
    sha256: "88c673325d47fd89b4d03c46df25a271922b27c92f066ca833d50f0995492649",
    notes:
      "Release PDB symbol archive for crash dump analysis and development.",
    requiresTurnstile: true,
  },
};
