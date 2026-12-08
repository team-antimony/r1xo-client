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
      "<strong>3.19.26.22</strong> (retail, build <code>1649370</code>) is required. The game is also known as 使命召唤OL / 使命召唤Online. Older QA or test builds are not supported.",
  },
  {
    id: "game-files",
    q: "Does r1xo include game files?",
    aHtml:
      "No. Neither the client nor the server repository distributes copyrighted game files. You must supply your own clean retail 3.19.26.22 installation.",
  },
  {
    id: "linux",
    q: "Does r1xo work on Linux or Steam Deck?",
    aHtml:
      'Yes. The client runs through Proton, Lutris, or Wine, and the dedicated server (<code>r1xo-server</code>) runs headless under Wine (WoW64). See the <a href="/install">Install Guide</a> for setup steps.',
  },
  {
    id: "antivirus",
    q: "Why does my antivirus flag the client files?",
    aHtml:
      "Security software sometimes flags unsigned game mods as false positives. Verify the SHA-256 checksum on the <a href=\"/download\">Download page</a>, add the r1xo folder to your exclusions, or build from source with <code>build.bat</code>.",
  },
  {
    id: "hosting",
    q: "Can I host my own matches or a dedicated server?",
    aHtml:
      'Yes. Starting a Custom Game room in-game can automatically spin up a local match server (<code>game_server=auto</code>), or you can run a public dedicated server on Windows or Linux (Wine) and list it on the master. See <a href="/docs/servers">Servers &amp; Hosting</a>.',
  },
  {
    id: "social",
    q: "Does r1xo support Discord Rich Presence or Steam?",
    aHtml:
      'Yes. Discord Rich Presence works out of the box over local IPC with localized map names and live 3.19 match player counts. Optional Steamworks integration (<code>steam=auto</code>) is also supported in the local backend for Steam friends, presence, and lobby joins when you supply your own Steamworks SDK. See <a href="/docs/social">Discord &amp; Steam Integration</a>.',
  },
];

export const HOME_FAQ_IDS: string[] = ["builds", "game-files", "linux"];
