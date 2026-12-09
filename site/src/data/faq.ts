export interface FaqItem {
  id: string;
  q: string;
  aHtml: string;
}

export const FAQ_ITEMS: FaqItem[] = [
  {
    id: "builds",
    q: "Which game version do I need?",
    aHtml:
      "r1xo targets the final retail release of Call of Duty: Online before shutdown — <strong>3.19.26.22</strong> (build <code>1649370</code>, also known as 使命召唤OL / 使命召唤Online). Earlier work targeted <strong>3.3.3.3</strong>, a very similar DRM-free QA build, while r1xo focuses on the final retail release so unmodified retail copies work out of the box.",
  },
  {
    id: "game-files",
    q: "Does r1xo include game files?",
    aHtml:
      "No. Neither the client nor the server distributes game files — you supply your own clean retail Call of Duty: Online installation.",
  },
  {
    id: "quick-start",
    q: "How do I install and join a match?",
    aHtml:
      'Download the <code>r1xo</code> launcher from the <a href="/download">Download page</a>, extract <code>r1xo.exe</code> into its own folder, install <strong>r1xo Client</strong> in the <strong>Releases</strong> tab, point <strong>Game Directory</strong> at your game folder, and press <strong>PLAY CLIENT</strong>. See the <a href="/install">Client Quick-Start Guide</a>.',
  },
  {
    id: "hosting",
    q: "Can I host my own matches or a dedicated server?",
    aHtml:
      'Yes. Installing <strong>r1xo Dedicated Server</strong> alongside the client lets in-game Custom Games and <code>devmap</code> spin up a local match server automatically (<code>game_server=auto</code>), or you can host a public dedicated server on Windows or Linux (Wine). Follow the <a href="/install/server">Server Host Quick-Start Guide</a> and <a href="/docs/servers">Dedicated Servers &amp; Admin</a>.',
  },
  {
    id: "ports",
    q: "Which ports do I need to forward to host publicly?",
    aHtml:
      'Forward <strong>UDP 28962</strong> (or your custom <code>net_port</code>) inbound and outbound and bind <code>0.0.0.0</code> (<code>-BindIp 0.0.0.0</code> or <code>net_ip "0.0.0.0"</code>). Allow outbound <strong>UDP 20810</strong> to <code>master.imaginary.network</code> and let its reachability probe reach your game port. Never forward the client\'s local loopback ports (<code>8443</code>, <code>3074</code>, <code>3075</code>, <code>8000</code>, <code>20812</code>). See <a href="/install/server">Server Host Quick-Start</a>.',
  },
  {
    id: "linux",
    q: "Does r1xo work on Linux or Steam Deck?",
    aHtml:
      'Yes. Native Linux launcher builds run the client through Proton, Lutris, or Wine, and the dedicated server runs headless under Wine (WoW64) via <code>./host.sh</code>. See <a href="/install/linux">Linux / Proton Setup</a> and the <a href="/install/server">Server Host Quick-Start</a>.',
  },
  {
    id: "antivirus",
    q: "Why does my antivirus flag the client files?",
    aHtml:
      'Security software sometimes flags unsigned mod DLLs (<code>r1xo.dll</code>, <code>r1-iips.dll</code>, <code>r1-version.dll</code>) as false positives. Verify the SHA-256 checksum on the <a href="/download">Download page</a>, add your r1xo staging folder to exclusions, or <a href="/install/source">build from source</a>.',
  },
  {
    id: "social",
    q: "Does r1xo support Discord Rich Presence or Steam?",
    aHtml:
      'Yes. Enable Discord Rich Presence under <strong>Settings &rarr; Integrations</strong> (or set <code>discord=1</code> in <code>r1xo.ini</code> / <code>cx_discord 1</code> in-game) for mode, localized map titles, player counts, and join invites. Optional Steamworks integration (<code>steam=auto</code>) works in the local backend when you provide your own 64-bit Steamworks SDK and App ID. See <a href="/docs/social">Discord &amp; Steam</a>.',
  },
  {
    id: "troubleshooting",
    q: "Where do I find logs or fix LIVE_DISCONNECTED / launch errors?",
    aHtml:
      'Open the launcher log drawer and click <strong>Export Support Logs</strong> to bundle <code>launcher.log</code>, <code>backend.log</code>, redacted <code>r1xo.ini</code>, and server logs into <code>r1xo-support-logs.zip</code>. Client runtime logs live at <code>r1-mod.log</code> and IIPS logs at <code>r1-iips.log</code>. See <a href="/docs/input-hud">Input, HUD &amp; Troubleshooting</a>.',
  },
];

export const HOME_FAQ_IDS: string[] = ["builds", "game-files", "linux"];
