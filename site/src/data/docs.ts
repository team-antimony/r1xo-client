export interface DocQuickItem {
  key: string;
  label: string;
}

export interface DocTable {
  headers: string[];
  rows: string[][];
}

export interface DocCodeBlock {
  label: string;
  content: string;
}

export interface DocBanner {
  tone: "info" | "caution";
  label: string;
  title: string;
  bodyHtml: string;
}

export interface DocBlock {
  heading: string;
  introHtml?: string;
  table?: DocTable;
  code?: DocCodeBlock;
  noteHtml?: string;
  noteTone?: "info" | "tip" | "caution";
  noteLabel?: string;
}

export interface DocContext {
  title: string;
  bodyHtml: string;
}

export interface DocLink {
  label: string;
  href: string;
}

export type DocCategory = "client" | "server";

export interface DocModule {
  id: string;
  category: DocCategory;
  title: string;
  badge?: string;
  experimental?: boolean;
  lead: string;
  banner?: DocBanner;
  quick?: DocQuickItem[];
  guideLink?: DocLink;
  blocks: DocBlock[];
  context?: DocContext;
}

export interface RepoDoc {
  label: string;
  repo: "client" | "server";
  path: string;
}

export const REPO_DOCS: RepoDoc[] = [
  { label: "Client Reference", repo: "client", path: "docs/CLIENT.md" },
  { label: "Architecture", repo: "client", path: "docs/ARCHITECTURE.md" },
  { label: "Protocol Compat", repo: "client", path: "docs/COMPATIBILITY.md" },
  { label: "Steam Adapter", repo: "client", path: "docs/STEAM.md" },
  { label: "Client Changelog", repo: "client", path: "CHANGELOG.md" },
  { label: "Server README", repo: "server", path: "README.md" },
  { label: "Server Port Status", repo: "server", path: "docs/CODOL_PORT.md" },
  { label: "GSC Reference", repo: "server", path: "scripts/r1/README-gsc.md" },
  { label: "Server Changelog", repo: "server", path: "CHANGELOG.md" },
];

export const DOC_MODULES: DocModule[] = [
  {
    id: "launcher",
    category: "client",
    title: "Launcher, Config & Profiles",
    badge: "r1xo.exe",
    lead:
      "Cross-platform native launcher managing OS staging, release updates, retail build verification, local backend startup, and schema-1 r1xo.ini profiles.",
    guideLink: {
      label: "Read the Client Quick-Start Guide",
      href: "/install",
    },
    quick: [
      { key: "r1xo.ini", label: "Active profile config ([r1xo])" },
      { key: "profiles/", label: "Saved profile copies" },
      { key: "--profile <name>", label: "Switch or clone profile" },
      { key: "game_server=auto", label: "On-demand Custom Games" },
    ],
    blocks: [
      {
        heading: "Launcher Tabs & Staging Locations",
        table: {
          headers: ["Area / OS", "Details"],
          rows: [
            [
              "<strong>Play</strong> tab",
              "Profile selector (<code>+ New</code>), Player Name, Game Directory picker with build <code>1649370</code> SHA-256 verification, display options (<code>r_mode</code>, <code>r_displayMode</code>, <code>r_displayRefresh</code>), <strong>PLAY CLIENT</strong>, <strong>HOST SERVER</strong>, and Log drawer with <strong>Export Support Logs</strong>.",
            ],
            [
              "<strong>Releases</strong> tab",
              "Independent update cards for <strong>r1xo Launcher</strong>, <strong>r1xo Client</strong>, and <strong>r1xo Dedicated Server</strong>, integrity verify actions, and live master status.",
            ],
            [
              "<strong>Settings</strong> tab",
              "Match Server, Master Server, Game Arguments, Localization, In-Game Theme, raw input / gamepad / CEF toggles, Steam &amp; Discord integrations, release channel (<code>release</code> / <code>beta</code>) + auto-update switches, and custom <code>themes/*.toml</code> appearance controls.",
            ],
            [
              "Windows staging",
              "<code>C:\\ProgramData\\r1xo</code> (falls back to <code>%LOCALAPPDATA%\\r1xo</code> only if ProgramData is not writable).",
            ],
            [
              "Linux / macOS staging",
              "<code>/var/lib/r1xo</code> or <code>~/.local/share/r1xo</code> on Linux; <code>/Library/Application Support/r1xo</code> or <code>~/Library/Application Support/r1xo</code> on macOS.",
            ],
          ],
        },
      },
      {
        heading: "CLI Flags & Environment Overrides",
        table: {
          headers: ["Flag / Env", "What it does"],
          rows: [
            [
              "<code>--gui</code> / <code>--cli</code>",
              "Force the graphical window or run headlessly from a terminal.",
            ],
            [
              "<code>--game-dir &lt;path&gt;</code><br><code>R1XO_GAME_DIR</code>",
              "Override your Call of Duty: Online game directory.",
            ],
            [
              "<code>--staging-dir &lt;path&gt;</code><br><code>R1XO_STAGING_DIR</code>",
              "Override the OS staging root (fails fast if non-writable). Also <code>--client-dir</code> / <code>--server-dir</code>.",
            ],
            [
              "<code>--master &lt;host:port&gt;</code><br><code>R1XO_MASTER</code>",
              "Override the master server address (default <code>master.imaginary.network:20810</code>).",
            ],
            [
              "<code>--channel &lt;release|beta&gt;</code>",
              "Select release channel, paired with <code>--check-updates</code>, <code>--update-client</code>, <code>--update-server</code>, <code>--auto-update</code> / <code>--no-auto-update</code>.",
            ],
            [
              "<code>--launch-server</code>",
              "Start the staged dedicated server (<code>codoMP_319.exe</code>) directly.",
            ],
            [
              "<code>--wine &lt;bin&gt;</code> / <code>--wineprefix</code>",
              "Specify Wine/Proton/CrossOver/Whisky binary or prefix on Linux and macOS.",
            ],
            [
              "<code>--profile &lt;name&gt;</code> / <code>--list-profiles</code>",
              "Switch active profile (new names clone the active profile) or list profiles in <code>profiles\\</code>.",
            ],
            [
              "<code>--set key=value</code>",
              "Set an <code>[r1xo]</code> key in the active profile (repeatable, saved). Pair with <code>--no-launch</code> to apply without starting.",
            ],
            [
              "<code>--skip-intro</code> / <code>--intro</code> / <code>--no-wait</code>",
              "Override intro playback for this launch, or return immediately after spawning.",
            ],
          ],
        },
      },
      {
        heading: "Core r1xo.ini Settings (Schema 1)",
        table: {
          headers: ["Key", "Default &amp; purpose"],
          rows: [
            [
              "<code>player_name</code>",
              "<code>player</code> — display name (up to 31 bytes). Renaming keeps your stats and classes.",
            ],
            [
              "<code>game_dir</code>",
              "Path to your clean Call of Duty: Online game folder.",
            ],
            [
              "<code>game_server</code> / <code>game_zm_server</code>",
              "<code>auto</code> — spawns a local match server on demand for Custom Games (<code>game_custom_port=28971</code>, <code>game_custom_idle=300</code>s). Set <code>ip:port</code> for a fixed server; <code>game_zm_server</code> optionally overrides Zombies rooms.",
            ],
            [
              "<code>master</code> / <code>net_master</code>",
              "UDP master server (<code>master.imaginary.network:20810</code>).",
            ],
            [
              "<code>text_english</code> / <code>text_files</code>",
              "<code>text_english=1</code> loads <code>r1_english_319.txt</code> / <code>custom_localization.txt</code>; <code>text_files=</code> overrides with custom semicolon-separated files or folders.",
            ],
            [
              "<code>ui_theme</code> / <code>ui_hide_unsupported</code>",
              "In-game theme <code>0..6</code> (CODO, ESport, SDP, Dystopic, Battle City, Space Station, Custom); <code>ui_hide_unsupported=1</code> hides buttons with no backend (Supply Drops, Crafting, Esports, Global Chat).",
            ],
            [
              "<code>client_disable_cef</code> / <code>client_overlay</code>",
              "<code>client_disable_cef=1</code> skips the retail embedded Chromium browser; <code>client_overlay=0</code> disables Direct3D9 frame hooks for render troubleshooting.",
            ],
            [
              "<code>input_raw</code> / <code>input_gamepad</code>",
              "<code>1</code> (default on) enables raw mouse counts and native Xbox/DualSense/DualShock 4 controller support.",
            ],
            [
              "<code>net_max_packets</code>",
              "Keeps <code>cl_maxpackets</code> at <code>100</code> instead of stock <code>30</code> (<code>15..100</code>, or <code>0</code> for stock).",
            ],
          ],
        },
      },
    ],
    context: {
      title: "Under the hood: profiles, retail verification, and safe game preparation",
      bodyHtml: `<p><strong>Profiles &amp; Identity:</strong> <code>r1xo.ini</code> (<code>[r1xo]</code>, schema 1) in your staging root is always the active profile. Switching profiles saves <code>r1xo.ini</code> into <code>profiles\\&lt;name&gt;.ini</code> and copies the target profile over it. Each profile keeps its own <code>launcher_account</code> id, so changing your display name never resets your loadouts or stats. Legacy <code>r1-mod.ini</code> files are backed up once as <code>r1-mod.ini.bak</code> and migrated automatically.</p>
      <p><strong>Safe Game-Folder Setup:</strong> Before launch, <code>r1xo.exe</code> verifies that <code>codoMP_client_shipRetail.exe</code> matches build <code>1649370</code> and its retail SHA-256 (rejecting unpacked/modified binaries), writes loopback <code>dwauth.ini</code>, <code>stun.ini</code>, <code>iips.ini</code>, <code>buildconfig.ini</code>, and <code>cacert.pem</code> (backing up stock files once as <code>*.orig</code>), and installs <code>r1-version.dll</code> as <code>version.dll</code> with SHA-256 verification. Retail executables remain untouched on disk.</p>`,
    },
  },
  {
    id: "console",
    category: "client",
    title: "Console, Commands & UI",
    badge: "In-Game Overlay",
    lead:
      "Dear ImGui drop-down console with Tab autocomplete, persistent keybinds, IW-style chat, custom colors/emojis, playercard sync, and live localization.",
    quick: [
      { key: "` / ~", label: "Console (Shift+` tall)" },
      { key: "F6", label: "Server browser" },
      { key: "F7", label: "Stats & wallet" },
      { key: "F8", label: "DevGui" },
    ],
    blocks: [
      {
        heading: "Joining, Hosting & Server Control",
        table: {
          headers: ["Command", "What it does"],
          rows: [
            [
              "<code>connect &lt;ip&gt;[:port] [pw]</code>",
              "Join a dedicated server (fallback port <code>28960</code> if omitted; dedicated servers default to <code>28962</code>). Alias: <code>cx_match</code>.",
            ],
            [
              "<code>devmap &lt;map&gt; [gametype]</code>",
              "Launch a local <code>sv_cheats 1</code> server on port <code>28970</code> and join automatically. Stop with <code>cx_stopserver</code>.",
            ],
            [
              "<code>host &lt;map&gt; [mode] [public] [pw]</code>",
              "Start a hosted match on port <code>28970</code> (no cheats), optionally binding <code>0.0.0.0</code> and listing on the master (<code>public</code>).",
            ],
            [
              "<code>map &lt;map&gt; [mode]</code>",
              "Start a private match via the local backend (<code>game_server=auto</code>) on port <code>28971</code>; shuts down automatically when empty.",
            ],
            [
              "<code>cx_rcon &lt;cmd&gt;</code>",
              "Send an RCON command to the connected server using <code>net_rcon_password</code>.",
            ],
            [
              "<code>cx_god</code> / <code>cx_noclip</code> / <code>cx_ufo</code> / <code>cx_devmap</code> / <code>cx_endgame</code>",
              "Host RCON shortcuts forwarded directly to the active server.",
            ],
            [
              "<code>dvar &lt;name&gt;</code> / <code>cmdlist [filter]</code>",
              "Inspect a dvar's type, bounds, and default, or search registered commands.",
            ],
          ],
        },
      },
      {
        heading: "Binds, Chat, Profile & Localization",
        table: {
          headers: ["Command", "What it does"],
          rows: [
            [
              "<code>cx_name [name]</code>",
              "Show or change your name. Supports IW4x color codes (<code>^0..^9</code>, <code>^a</code>, <code>^:</code> rainbow, <code>^;</code> server color, <code>^=..^K</code>).",
            ],
            [
              "<code>cx_fps [n|off]</code> / <code>cx_packets [n|off]</code>",
              "Cap frame rate up to <code>1000</code> (default game cap raised) and set <code>cl_maxpackets</code> (default <code>100</code>).",
            ],
            [
              "<code>cx_bind &lt;key&gt; &lt;cmd&gt;</code> / <code>bind</code>",
              "<code>cx_bind</code> binds any command (saved in <code>r1-mod_binds.txt</code>); console <code>bind</code> persists engine binds in <code>r1-mod_gamebinds.txt</code>. Clear with <code>cx_unbind</code> / <code>cx_bindforget</code>.",
            ],
            [
              "<code>cx_chatbox [0|1]</code> / <code>cx_chatsize</code>",
              "<code>0</code> (default) uses the IW-style <code>Say:</code> line (<kbd>T</kbd>/<kbd>Y</kbd>); <code>1</code> restores Scaleform chat. <code>cx_chatsize 6..24</code> scales text.",
            ],
            [
              "<code>cx_emoji [0|1]</code> / <code>cx_textcolors</code>",
              "Toggle inline chat emojis (e.g. <code>:heart:</code>) and color palettes (<code>game</code> / <code>iw4x</code> / <code>iw4</code>).",
            ],
            [
              "<code>cx_card [0|1|send|list]</code>",
              "Sync your local rank, prestige, emblem, title, background, nameplate, and frame so killcams display your playercard.",
            ],
            [
              "<code>cx_playerdata [reset|list|restore n]</code>",
              "Manage offline loadouts and automatic backups (last 20 stored in <code>playerdata_backups\\</code>).",
            ],
            [
              "<code>cx_stats</code> / <kbd>F7</kbd> (<code>cx_statspanel</code>)",
              "Non-destructive offline level, prestige, unlock-flag, and weapon XP overlay; also inspect/edit classes via <code>cx_loadout</code> and <code>cx_operator</code>.",
            ],
            [
              "<code>cx_loc [on|off|files|dump|playlists]</code>",
              "Toggle English/custom text live, list loaded text files, dump missing strings to translate, or toggle English playlist names.",
            ],
            [
              "<code>cx_inspect</code> / <code>cx_thirdperson</code>",
              "Play weapon inspect animations; toggle third-person camera (cheats-gated on live servers).",
            ],
          ],
        },
      },
    ],
    context: {
      title: "Under the hood: command pipe, offline progression, and localization precedence",
      bodyHtml: `<p><strong>External Console Pipe:</strong> Any complete line appended to <code>r1-mod_in.txt</code> while the game runs executes on the game thread (one line per frame). Console history persists across restarts in <code>r1-mod_history.txt</code>.</p>
      <p><strong>Localization Order:</strong> With <code>text_english=1</code>, r1xo loads <code>r1_english_319.txt</code> (falling back to <code>r1_english.txt</code>) at startup, then layers <code>custom_localization.txt</code> (or <code>text_files</code>) on top so fixes or alternate languages override cleanly. Lines whose <code>&amp;&amp;1..&amp;&amp;9</code> format placeholders do not match the game's string are skipped automatically.</p>
      <p><strong>Offline Stats &amp; Store:</strong> The local backend starts with catalogue items unlocked plus 500,000 COD points and coins, skipping first-run onboarding automatically.</p>`,
    },
  },
  {
    id: "servers",
    category: "server",
    title: "Dedicated Servers & Admin",
    badge: "r1xo-server",
    lead:
      "Launch, configure, port-forward, monitor, and administer dedicated servers on Windows or Linux (headless under Wine), including RCON and IW4M-Admin.",
    guideLink: {
      label: "Read the Server Host Quick-Start Guide",
      href: "/install/server",
    },
    quick: [
      { key: "UDP 28962", label: "Public MP default port" },
      { key: "server.cfg", label: "Direct launch config" },
      { key: "CODOL_HEADLESS=1", label: "Linux Wine / service mode" },
      { key: "r1xo_status", label: "RCON status command" },
    ],
    blocks: [
      {
        heading: "Launch Methods & Wrapper Flags",
        table: {
          headers: ["Option / Method", "Behavior"],
          rows: [
            [
              "<code>codoMP_319.exe +exec server.cfg</code>",
              "Direct launch with zero wrapper flags when <code>data\\local.json</code>, <code>R1_GAME_DIR</code>, or a nearby <code>r1xo.ini</code> points to your game install. Uses <code>data\\base\\main\\server.cfg</code>.",
            ],
            [
              "<code>host.cmd</code> / <code>start-server.ps1</code>",
              "Windows launcher wrapper. Saves <code>-GameDir</code> to <code>data\\local.json</code>, builds <code>codomp319.cfg</code> per port, and supports <code>-Mode mp|private</code>.",
            ],
            [
              "<code>./host.sh</code> / <code>./start-server.sh</code>",
              "POSIX launcher for Linux hosts. Automatically runs <code>bin/codoMP_319.exe</code> via Wine (WoW64) with <code>CODOL_HEADLESS=1</code> and <code>Z:</code>-mapped paths.",
            ],
            [
              "<code>-BindIp 0.0.0.0</code> / <code>-Port &lt;n&gt;</code>",
              "Wrappers default <code>-BindIp</code> to <code>127.0.0.1</code> — set <code>0.0.0.0</code> for public servers (<code>server.cfg</code> sets <code>net_ip \"0.0.0.0\"</code> already).",
            ],
            [
              "<code>-Map</code> / <code>-Gametype</code> / <code>-JoinPassword</code>",
              "Set initial map, gametype, and optional <code>r1_joinPassword</code>.",
            ],
            [
              "<code>-Master</code> / <code>-NoMaster</code>",
              "Override master endpoint (default <code>master.imaginary.network:20810</code>) or disable master heartbeats for LAN/unlisted play.",
            ],
            [
              "<code>-Mod &lt;name&gt;</code> / <code>-FastDl &lt;url&gt;</code>",
              "Load a script/asset mod and advertise HTTP(S) FastDL (<code>sv_wwwDownload 1</code>, <code>sv_wwwBaseURL</code>).",
            ],
            [
              "<code>-Hidden</code> / <code>-Background</code> / <code>-DryRun</code>",
              "Run hidden (Windows) or backgrounded (Linux), or print the resolved command line without starting.",
            ],
          ],
        },
      },
      {
        heading: "Key Server Dvars & Gametypes",
        table: {
          headers: ["Setting", "Purpose &amp; notes"],
          rows: [
            [
              "<code>g_gametype</code>",
              "Multiplayer modes: <code>war</code> (TDM), <code>dm</code> (FFA), <code>dom</code>, <code>sd</code>, <code>conf</code>, <code>koth</code>, <code>ctf</code>, <code>hq</code>, <code>sab</code>, <code>dd</code>, plus <code>coop</code> / <code>survival</code>. Note: <code>-Mode zm</code> is reserved and not yet shipped.",
            ],
            [
              "<code>sv_maxclients</code> / <code>scr_codol_bots</code>",
              "Up to <code>18</code> total player slots; bots can fill up to <code>17</code> slots (<code>0..17</code>) using <code>botnames.txt</code>.",
            ],
            [
              "<code>sv_hostname</code> / <code>sv_motd</code> / <code>sv_customTextColor</code>",
              "Server browser name, loading-screen MOTD tip, and custom RGB color (<code>\"r g b\"</code> from <code>0..1</code>) for <code>^;</code> text.",
            ],
            [
              "<code>rcon_password</code> / <code>r1_joinPassword</code>",
              "Admin RCON password (change from default before exposing publicly) and optional player join password.",
            ],
            [
              "<code>sv_mapRotation</code>",
              "Rotation list consumed by <code>map_rotate</code> (e.g. <code>\"gametype war map mp_nuked map mp_raid\"</code>).",
            ],
            [
              "<code>codol_quitAfterMatch</code>",
              "Set automatically in private matches to shut down once the match concludes; keep <code>0</code> on dedicated servers.",
            ],
          ],
        },
      },
      {
        heading: "Admin, RCON & IW4M-Admin Integration",
        code: {
          label: "server.cfg — IW4M-Admin & Graceful Logs",
          content: `set logfile 1
set g_logsync 1                // flush kill/chat log lines immediately
set g_disabledefcmdprefix 1    // forward !commands in chat to IW4M-Admin`,
        },
        noteHtml:
          "Copy <code>ParserR1Server.js</code> (or <code>.cs</code>) into IW4M-Admin's <code>Plugins</code> folder and set <code>RConParserVersion</code> / <code>EventParserVersion</code> to <code>r1-server</code>. For in-game Game Interface commands (<code>!giveweapon</code>, <code>!switchteam</code>, <code>!noclip</code>), copy <code>_integration_base.gsc</code> and <code>_integration_shared.gsc</code> into <code>server/userraw/scripts/</code>. External RCON callers should use <code>r1xo_status</code>.",
      },
    ],
    context: {
      title: "Under the hood: zero-config game loading, IIPS caching, and client join checks",
      bodyHtml: `<p><strong>In-Place IIPS Decoding:</strong> <code>codoMP_319.exe</code> reads start-up zones, map zones, and streamed models directly from your game's <code>IIPS\\IIPSDownload\\</code> archives, caching extracted map zones under <code>server\\data\\cache\\zones\\</code> on demand. If <code>-GameDir</code> is omitted, the server resolves <code>R1_GAME_DIR</code> &rarr; <code>data/local.json</code> &rarr; nearby <code>r1xo.ini</code> automatically.</p>
      <p><strong>Browser Preflight &amp; Match Handoff:</strong> Before joining, the client checks <code>gamename</code> (<code>CoDOL319</code>), <code>r1_compat</code>, and composed weapon indexing (<code>r1_wfirst</code> / <code>r1_ncs</code>) via <code>getinfo</code> so incompatible servers are greyed out instead of failing mid-load. The local backend then requests a match key via <code>getmatchkey</code> and hands off over <code>bdDTLS</code>.</p>`,
    },
  },
  {
    id: "master-server",
    category: "server",
    title: "Master Server & Protocol",
    badge: "Network + ACLs",
    lead:
      "How the master server handles UDP heartbeats, reachability probes, access/publish policies, and HTTP/UDP browser queries — plus how to run your own standalone master.",
    quick: [
      { key: "UDP 20810", label: "Master heartbeat & query port" },
      { key: "--require-reachable", label: "Hide NAT-blocked servers" },
      { key: "127.0.0.1:20811", label: "Local HTTP JSON API" },
      { key: "r1_compat 1", label: "Client/server wire contract" },
    ],
    blocks: [
      {
        heading: "Public Master Endpoints & Reachability",
        introHtml:
          "Dedicated servers register over UDP using <code>sv_master1</code>, while clients query the server list from the <kbd>F6</kbd> overlay or <code>net_master</code>. The master stays stateless on disk and tracks active servers purely from live heartbeats and reachability probes.",
        table: {
          headers: ["Surface", "Details"],
          rows: [
            [
              "Default Master (UDP)",
              "<code>master.imaginary.network:20810</code> — receives server <code>heartbeat</code> / <code>infoResponse</code> packets and answers client <code>getservers</code> / <code>getreach</code> queries.",
            ],
            [
              "HTTP JSON API",
              "<code>https://master.imaginary.network/api/v1/servers</code> and <code>/health</code> (also proxied on the <a href=\"/servers\">Servers page</a>). Locally bound to <code>127.0.0.1:20811</code> behind Caddy or nginx.",
            ],
            [
              "Reachability Probing",
              "With <code>--require-reachable</code> enabled, the master probes each heartbeating server from a second UDP socket (ephemeral by default, or fixed via <code>--probe-port</code>). Servers behind closed NAT or bound to <code>127.0.0.1</code> stay hidden from <code>getservers</code> and <code>/api/v1/servers</code>. Hosts can query <code>getreach &lt;port&gt;</code> to test reachability.",
            ],
            [
              "Protocol &amp; Game Filtering",
              "Use <code>--allow-gamename CoDOL319</code> and <code>--require-compat</code> to restrict listings to compatible r1xo servers and reject stale or foreign heartbeats.",
            ],
            [
              "Client Loopback Ports",
              "The client's local backend binds <code>127.0.0.1</code> only: Auth TLS <code>8443</code>, Lobby TCP <code>3075</code>, Discovery UDP <code>3074</code>, STUN/Content <code>8000</code>, Control TCP <code>20812</code>. Never forward these on your router.",
            ],
          ],
        },
      },
      {
        heading: "Hosting a Standalone Master Server",
        introHtml:
          "<code>backend/local_auth/master.py</code> is a single-file Python 3 server using only the standard library (no pip dependencies). Deployment templates — including the systemd unit, Caddyfile, ACL examples, and <code>smoke_test.py</code> — live under <code>backend/deploy/master/</code> in <code>r1xo-client</code>.",
        code: {
          label: "Python 3 standalone master (matches r1xo-master.service)",
          content: `python3 -m local_auth.master \\
  --bind 0.0.0.0 --port 20810 \\
  --require-reachable --require-compat --allow-gamename CoDOL319 \\
  --http-bind 127.0.0.1 --http-port 20811 \\
  --deny-file /etc/r1xo-master/deny.txt \\
  --access-mode blacklist --access-exclude-file /etc/r1xo-master/access-exclude.txt \\
  --publish-mode blacklist --publish-exclude-file /etc/r1xo-master/publish-exclude.txt

# Verify remotely from another host:
python3 smoke_test.py --master master.yourdomain.tld:20810 --http-url https://master.yourdomain.tld`,
        },
        noteHtml:
          "Allow inbound <code>UDP 20810</code> (plus <code>--probe-port</code> if your stateful firewall requires a fixed outbound/return probe port) and TCP <code>80/443</code> when reverse-proxying <code>127.0.0.1:20811</code> through Caddy or nginx.",
        noteTone: "tip",
        noteLabel: "Firewall & Smoke Test",
      },
      {
        heading: "Access, Publish & Deny Policies",
        introHtml:
          "Two independent ACL policies run on top of the global <code>--deny-file</code> hard block. Every list accepts one IPv4 address, CIDR block (<code>203.0.113.0/24</code>), or <code>IP:port</code> per line.",
        table: {
          headers: ["Control", "How it works"],
          rows: [
            [
              "<strong>Access policy</strong><br><code>--access-mode</code>",
              "Gates client queries (<code>getservers</code>, <code>getreach</code>). In <code>blacklist</code> mode (default) all clients can browse except excluded IPs; <code>whitelist</code> fails closed to included IPs.",
            ],
            [
              "<strong>Publish policy</strong><br><code>--publish-mode</code>",
              "Gates server registration (<code>heartbeat</code>, <code>infoResponse</code>, reachability probes) and visibility. The shipped <code>r1xo-master.service</code> defaults to <code>--publish-mode whitelist</code> for controlled testing — switch to <code>blacklist</code> to open public hosting.",
            ],
            [
              "<strong>Global deny file</strong><br><code>--deny-file</code>",
              "Hard-blocks matching IPs/CIDRs across both queries and server publishing regardless of allowlists.",
            ],
            [
              "<strong>Zero-downtime reload</strong>",
              "Edit any list under <code>/etc/r1xo-master/</code> or run <code>systemctl reload r1xo-master</code>. File mtimes reload within 5 seconds and newly disallowed servers are evicted immediately.",
            ],
          ],
        },
        noteHtml:
          "Players can point their client at a custom master without rebuilding by setting <code>master=host:20810</code> under <code>[r1xo]</code> in <code>r1xo.ini</code> (or Settings &rarr; Network). Dedicated servers override via <code>+set sv_master1 host:20810</code> or <code>-Master host:20810</code>.",
        noteTone: "info",
        noteLabel: "Custom Master Override",
      },
    ],
    context: {
      title: "Under the hood: r1_compat protocol contract",
      bodyHtml: `<p>Client and server declare <code>r1_compat</code> (currently <code>1</code>; inspect with <code>cx_compat</code> in-game). Any wire-breaking change bumps <code>r1_compat</code> across both repositories so mismatched builds are flagged clearly in the server browser. Full field-level details live in <a href="https://github.com/team-antimony/r1xo-client/blob/main/docs/COMPATIBILITY.md" target="_blank" rel="noopener"><code>docs/COMPATIBILITY.md</code></a>.</p>`,
    },
  },
  {
    id: "mods-fastdl",
    category: "server",
    title: "Mods, Usermaps & FastDL",
    badge: "Experimental",
    experimental: true,
    lead:
      "Server-side script mods, client asset overrides, unsigned custom maps, and pre-join HTTP FastDL syncing.",
    banner: {
      tone: "caution",
      label: "Caution — Work in Progress",
      title: "Experimental Modding & FastDL Pipeline",
      bodyHtml:
        "Client asset mods, unsigned usermaps, and HTTP FastDL are <strong>experimental and under active development</strong>. File formats, manifest schemas, and asset-pool limits may change between releases. Always test mods and custom maps on an isolated local server before hosting publicly.",
    },
    quick: [
      { key: "server/userraw/scripts/", label: "Stable server GSC mods" },
      { key: "cx_mod <name>", label: "Layered mod stacks (WIP)" },
      { key: "cx_usermaps", label: "Unsigned usermaps (WIP)" },
      { key: "r1_allowDownload 1", label: "HTTP FastDL sync (WIP)" },
    ],
    blocks: [
      {
        heading: "Current Support Status",
        introHtml:
          "Different parts of the modding pipeline are at different stages of maturity. Server-only GSC scripts work reliably today with zero client setup; client asset overrides, unsigned usermaps, and HTTP FastDL are still experimental.",
        table: {
          headers: ["Layer", "Status", "How it works today"],
          rows: [
            [
              "<strong>Server GSC scripts</strong><br><code>server/userraw/scripts/</code>",
              "<strong>Stable</strong>",
              "Auto-loaded via <code>codol_scriptMods</code> and preserved across launcher updates. Runs purely on the server — players need zero downloads.",
            ],
            [
              "<strong>Layered mods</strong><br><code>cx_mod</code> &amp; <code>mod.ini</code>",
              "<strong>Experimental</strong>",
              "Stacks multiple folders from <code>mods\\&lt;name&gt;</code> over RCON, resolves <code>requires=</code> / <code>init=</code> / <code>uses=</code> dialect checks, and restarts the map.",
            ],
            [
              "<strong>Client asset overrides</strong><br><code>cx_clientmod</code> / <code>r1_clientMod</code>",
              "<strong>Experimental</strong>",
              "Hooks the client's IIPS file reader so loose <code>.iwi</code>, <code>.cfg</code>, <code>.wav</code>, <code>.mp3</code>, and streamed <code>models/</code> load from disk while retail archives stay untouched. Directory enumeration is not hooked, so assets must be opened by exact path.",
            ],
            [
              "<strong>Unsigned usermaps</strong><br><code>usermaps\\&lt;map&gt;\\*.ff</code>",
              "<strong>Experimental</strong>",
              "Indexed by zone name with unsigned fastfiles (<code>IWffu100</code>) enabled by default (<code>mod_unsigned_zones=0</code> restores signature enforcement). Subject to engine asset-pool limits.",
            ],
            [
              "<strong>HTTP FastDL</strong><br><code>sv_wwwDownload</code> / <code>sv_wwwBaseURL</code>",
              "<strong>Experimental</strong>",
              "Pre-join WinHTTP downloader that checks <code>getinfo</code> for <code>r1_fastdl</code>, <code>r1_clientMod</code>, and <code>r1_usermap</code>, validates <code>manifest.json</code> SHA-256 digests and <code>IWff</code> headers, and stages files atomically.",
            ],
          ],
        },
      },
      {
        heading: "Mod, Usermap & FastDL Commands",
        table: {
          headers: ["Command", "Usage"],
          rows: [
            [
              "<code>cx_mod [name|add|remove|off]</code>",
              "List active server mods, load a mod (and its <code>requires=</code> chain) over RCON, stack/remove mods, or revert to stock server scripts. Verifies the server can see the folder before restarting.",
            ],
            [
              "<code>cx_clientmod [name|off]</code>",
              "Activate or unload a client-side asset mod folder (triggers <code>FS_Restart</code> + <code>vid_restart</code> in lobby and runs <code>client_off.cfg</code> on unload).",
            ],
            [
              "<code>cx_usermaps [rescan]</code>",
              "List or re-index custom maps in <code>&lt;game_dir&gt;\\usermaps\\&lt;map&gt;\\*.ff</code> (or <code>mod_usermaps_dir</code> in <code>r1xo.ini</code>) without restarting the game.",
            ],
            [
              "<code>cx_fastdl [status|cancel|test]</code>",
              "Check or abort an active download (toggle globally with <code>r1_allowDownload 0|1</code>). Use <code>cx_fastdl test &lt;url&gt; &lt;mod|usermap&gt; &lt;name&gt;</code> to verify a FastDL manifest without joining.",
            ],
          ],
        },
      },
      {
        heading: "Packaging a Mod & Generating a FastDL Manifest",
        introHtml:
          "FastDL serves plain static files over HTTP/HTTPS alongside a generated <code>manifest.json</code>. Generate manifests with <code>tools/make-fastdl-manifest.py</code> from <code>r1xo-server</code> so only allowed extensions (<code>.ff</code>, <code>.iwi</code>, <code>.cfg</code>, <code>.wav</code>, <code>.mp3</code>, <code>.txt</code>, and extensionless <code>models/&lt;name&gt;</code>) and exact SHA-256 hashes are included.",
        code: {
          label: "Manifest generation, mod.ini & server.cfg",
          content: `# 1. Generate FastDL manifest.json for a mod or usermap
python tools/make-fastdl-manifest.py mods/my_mod
python tools/make-fastdl-manifest.py usermaps/mp_custom

# 2. Optional mods/<name>/mod.ini (server script layering)
[mod]
init=maps/mp/gametypes/_my_mod
requires=r1dbg
uses=ternary replacefunc

# 3. Upload to static web host under:
#    https://cdn.example.com/r1xo-fastdl/mods/my_mod/manifest.json
#    https://cdn.example.com/r1xo-fastdl/usermaps/mp_custom/manifest.json

# 4. Enable in server.cfg
set sv_wwwDownload 1
set sv_wwwBaseURL "https://cdn.example.com/r1xo-fastdl"
set r1_clientMod "my_mod"`,
        },
        noteHtml:
          "<strong>Known constraints:</strong> FastDL enforces a <strong>512 MB per-file</strong> and <strong>2 GB per-package</strong> cap, rejects path traversal and unlisted extensions, and requires <code>IWff0100</code> / <code>IWffu100</code> magic on <code>.ff</code> files. Optional <code>mod.cfg</code> runs server commands before restart, and <code>client_off.cfg</code> resets client dvars when a mod unloads.",
        noteTone: "caution",
        noteLabel: "Caution & Limits",
      },
    ],
    context: {
      title: "Under the hood: cx_zone testing and failure modes",
      bodyHtml: `<p><strong>Script compile errors:</strong> A GSC syntax or compile error halts <code>SV_LoadLevel</code> on the server and requires a process restart. Always test mod scripts on a spare port before touching a live server.</p>
      <p><strong>Frontend zone inspection:</strong> <code>cx_zone load &lt;name&gt;</code>, <code>cx_zone loaded &lt;name&gt;</code>, and <code>cx_zone asset &lt;type&gt; &lt;name&gt;</code> queue custom fastfiles for inspection in the frontend menu only; those zones are automatically freed when a match starts.</p>`,
    },
  },
  {
    id: "gsc-scripting",
    category: "server",
    title: "GSC Scripting & Server Extensions",
    badge: "r1xo-server VM",
    lead:
      "C-like preprocessor directives, lowered ternary operators, runtime function replacement (replaceFunc), utility helpers, and custom VM builtins added by r1xo-server.",
    quick: [
      { key: "#define / #if / #insert", label: "Preprocessor directives" },
      { key: "cond ? a : b", label: "Lowered ternary operator" },
      { key: "replaceFunc(old, new)", label: "Live function hooking" },
      { key: "#include r1\\util", label: "Array & string utilities" },
    ],
    blocks: [
      {
        heading: "Preprocessor, Paths & Ternary Lowering",
        table: {
          headers: ["Feature", "Syntax &amp; behavior"],
          rows: [
            [
              "Macros &amp; Conditionals",
              "<code>#define</code> (object &amp; function-like), <code>#undef</code>, <code>#if</code> / <code>#elif</code> / <code>#else</code> / <code>#endif</code>, <code>#ifdef</code> / <code>#ifndef</code>, <code>#error</code>, and predefined <code>R1_SERVER</code> / <code>R1_GSC</code>.",
            ],
            [
              "Header Inserts",
              "<code>#insert \"path\"</code> includes directive-only headers (<code>#define</code> / <code>#if</code>) while preserving exact source line numbers for errors.",
            ],
            [
              "Forward-Slash Paths",
              "<code>common_scripts/utility::flag_set</code> and <code>#include common_scripts/utility;</code> work identically to backslash paths.",
            ],
            [
              "Ternary (<code>?:</code>)",
              "Although CoD Online's raw compiler lacks <code>?:</code>, <code>r1xo-server</code> automatically lowers <code>cond ? a : b</code> before compilation so short-circuit ternary expressions work cleanly.",
            ],
          ],
        },
      },
      {
        heading: "Function Hooks & Builtin Extensions",
        table: {
          headers: ["API / Builtin", "What it provides"],
          rows: [
            [
              "<code>replaceFunc</code> / <code>restoreFunc</code> / <code>isFuncReplaced</code>",
              "Redirect any script function (calls, threads, engine callbacks) to your replacement function with identical arguments and <code>self</code>.",
            ],
            [
              "String &amp; Type Helpers",
              "<code>typeOf(val)</code>, <code>strFind</code>, <code>strStartsWith</code>, <code>strEndsWith</code>, <code>strTrim</code>, plus CoD4x builtins (<code>strTok</code>, <code>strRepl</code>, <code>toLower</code>, <code>sha256</code>, <code>getRealTime</code>) and <code>#include r1\\util</code> array helpers.",
            ],
            [
              "Modding Builtins (VM)",
              "<code>getFunction</code>, <code>onPlayerSay</code>, <code>printConsole</code>, <code>getIP</code>, <code>setName</code> / <code>resetName</code>, <code>setClanTag</code>, <code>int64*</code> / <code>castFloat</code> / <code>strtol</code> / <code>getChar</code>.",
            ],
            [
              "Sandboxed I/O &amp; Bot Control",
              "Sandboxed <code>file*</code> / <code>storage*</code> key-value persistence and script-driven bot commands (<code>isBot</code>, <code>botMovement</code>, <code>botAction</code>, <code>botWeapon</code>, <code>botStop</code>).",
            ],
          ],
        },
      },
      {
        heading: "Example: Preprocessor & replaceFunc",
        code: {
          label: "server/userraw/scripts/maps/mp/_custom.gsc",
          content: `#if R1_GSC >= 1
#define LOG_PREFIX "[mod] "
#endif

main()
{
    replaceFunc( common_scripts\\utility::flag_set, ::flag_set_hook );
}

flag_set_hook( flagname )
{
    printConsole( LOG_PREFIX + "Flag set: " + flagname + "\\n" );
    level.flag[ flagname ] = 1;
    level notify( flagname );
    common_scripts\\utility::set_trigger_flag_permissions( flagname );
}`,
        },
        noteHtml:
          "<strong>Safe testing rule:</strong> A script compile error halts server level load. Always compile-test new GSC changes on a spare server port (e.g. <code>host.cmd -Port 28969</code>) before deploying to a live public server.",
        noteTone: "caution",
        noteLabel: "Caution",
      },
    ],
    context: {
      title: "Script search order and mod.ini dialect checks",
      bodyHtml: `<p><code>r1xo-server</code> compiles each script from the first root containing it: <code>codol_scriptMods</code> (including auto-loaded <code>userraw/scripts/</code>), <code>codol_scriptNativeOverlay</code>, <code>codol_scriptOverlay</code>, <code>scripts/overlay319/</code>, and <code>scripts/r1/</code>. Mods can declare <code>uses=ternary preprocessor insert replacefunc mods</code> in <code>mod.ini</code> so <code>cx_mod</code> checks <code>codol_scriptDialect</code> before restarting.</p>`,
    },
  },
  {
    id: "mechanics",
    category: "client",
    title: "Movement & Legacy Mechanics",
    badge: "Server-Authoritative",
    lead:
      "Classic movement physics and legacy weapon timing/animation switches. Servers push every setting via match variables so client prediction matches server physics.",
    quick: [
      { key: "bg_bounces", label: "Classic surface bouncing" },
      { key: "bg_legacyTimings", label: "Legacy weapon timings" },
      { key: "bg_legacyAnims", label: "Bolt cuts & quick-drop" },
      { key: "cx_movement", label: "Inspect active server values" },
    ],
    blocks: [
      {
        heading: "Movement Dvars",
        table: {
          headers: ["Dvar", "Effect"],
          rows: [
            [
              "<code>bg_bounces</code> / <code>bg_bouncesAllAngles</code>",
              "Enable classic surface bouncing (<code>1</code> standard, <code>2</code> double bounces, or all-angle).",
            ],
            [
              "<code>bg_disableLandingSlowdown</code>",
              "Remove landing velocity penalty.",
            ],
            [
              "<code>bg_bunnyHopAuto</code>",
              "Queue jumps automatically while jump is held.",
            ],
            [
              "<code>bg_playerCollision</code> / <code>bg_climbAnything</code>",
              "Toggle player-to-player collision and arbitrary surface mantling.",
            ],
            [
              "<code>player_duckedSpeedScale</code> / <code>player_proneSpeedScale</code>",
              "Override crouch and prone movement speed multipliers.",
            ],
            [
              "<code>cg_noclip_scaler</code> / <code>cg_ufo_scaler</code>",
              "Scale noclip and ufo flight speed on cheats-enabled servers.",
            ],
          ],
        },
      },
      {
        heading: "Legacy Weapon Switches",
        table: {
          headers: ["Dvar", "Effect (0 = retail default)"],
          rows: [
            [
              "<code>bg_legacyTimings</code>",
              "Applies legacy reload, add-ammo, rechamber/bolt, raise/drop, ADS, sprint, and melee timings across supported weapons, skins, and attachments.",
            ],
            [
              "<code>bg_legacyDoubleTap</code>",
              "Switching back to the weapon being stowed cancels the swap immediately.",
            ],
            [
              "<code>bg_legacyAnims</code>",
              "Rebolts bolt-actions at the bolt point (allowing reload cuts), restores below-the-hip quick raise/drop clips, and lets offhands cancel melee.",
            ],
            [
              "<code>bg_weaponSwapStyle</code> / <code>bg_weaponAnimFix</code>",
              "Controls swap interpolation and viewmodel animation fixes.",
            ],
          ],
        },
      },
    ],
    context: {
      title: "Under the hood: prediction parity and quick-drop rules",
      bodyHtml: `<p>The server is authoritative over player movement and weapon state while the client predicts locally. Because servers publish these switches as match variables and reset them to retail defaults (<code>0</code>) when you disconnect, vanilla servers stay vanilla and trickshot/custom servers stay rubberband-free.</p>
      <p>With <code>bg_legacyTimings</code> or <code>bg_legacyAnims</code> active, quick-drop classification follows legacy class rules (for example, TMP, G18, and PP2000 count as SMGs rather than pistols).</p>`,
    },
  },
  {
    id: "social",
    category: "client",
    title: "Discord & Steam Integration",
    badge: "Presence + Friends",
    lead:
      "Optional social adapters that stay completely out of your way when disabled: native Discord Rich Presence over local IPC pipes (zero third-party SDK) and a 64-bit Steamworks backend adapter for Steam identity, rich presence, friends list, and lobby invites.",
    quick: [
      { key: "discord=1", label: "Opt-in Discord presence" },
      { key: "discord_invite=1", label: "Party & Join buttons" },
      { key: "steam=auto", label: "64-bit Steamworks adapter" },
      { key: "steam_tcls=1", label: "In-game Friends panel" },
    ],
    blocks: [
      {
        heading: "Discord Rich Presence",
        introHtml:
          "<code>r1xo.dll</code> speaks Discord's local IPC protocol directly over <code>\\\\.\\pipe\\discord-ipc-0..9</code> with no Discord SDK shipped or loaded. It stays off by default (<code>discord=0</code>), polls every 5 seconds, sends updates only when your map, mode, or party count changes, and reconnects automatically if Discord restarts.",
        table: {
          headers: ["Feature", "Behavior &amp; settings"],
          rows: [
            [
              "Enabling Discord Presence",
              "Turn on <strong>Discord Rich Presence</strong> under <strong>Settings &rarr; Integrations</strong> in the launcher, set <code>discord=1</code> in <code>r1xo.ini</code>, or toggle live in-game with <code>cx_discord 1</code> (<code>cx_discord</code> alone prints the connection state).",
            ],
            [
              "Map Names, Modes &amp; Counts",
              "Shows <em>In the menus</em> while idle, or <em>&lt;mode&gt; on &lt;map&gt;</em> using localized map titles from <code>mp/coMapList.csv</code>, elapsed match time, and live player counts.",
            ],
            [
              "Party &amp; Join Invites",
              "Publishes party size and a <code>r1xo:&lt;host&gt;:&lt;port&gt;</code> join secret while connected to a server. Accepted Discord join invites are strictly parsed before entering the normal join queue; set <code>discord_invite=0</code> (or uncheck <strong>Party / Join invites</strong>) to hide join buttons.",
            ],
          ],
        },
      },
      {
        heading: "Optional Steamworks Adapter (No Bridge Required)",
        introHtml:
          "Steam integration runs on a single dedicated worker thread inside r1xo's <strong>64-bit Python local backend</strong> — neither <code>r1xo.dll</code> nor the 32-bit game process ever loads a Valve DLL. Because the backend calls the official Steamworks C flat API directly via <code>steam_api64.dll</code>, any modern 64-bit <code>steam_api64.dll</code> built on <strong>Steamworks SDK 1.50 or newer</strong> (exporting <code>SteamAPI_ManualDispatch_*</code> and <code>SteamUser_v021+</code>) works directly with no 32-bit/64-bit bridge.",
        table: {
          headers: ["Setting / Behavior", "How it works"],
          rows: [
            [
              "Supplying <code>steam_api64.dll</code>",
              "Searched in order: <code>steam_sdk_dir</code> in <code>r1xo.ini</code> &rarr; <code>$STEAM_SDK_DIR</code> &rarr; staged <code>client\\steam_api64.dll</code>. 32-bit <code>steam_api.dll</code> files are refused automatically.",
            ],
            [
              "Compatible Game DLLs",
              "Besides <strong>Team Fortress 2</strong> (64-bit) and <strong>WEBFISHING</strong>, many free-to-play and popular 64-bit Steam games ship a directly compatible <code>steam_api64.dll</code> (SDK 1.50+) — for example <strong>Counter-Strike 2</strong>, <strong>Dota 2</strong>, <strong>VRChat</strong>, <strong>Warframe</strong>, <strong>Lethal Company</strong>, or <strong>Stardew Valley</strong> (64-bit).",
            ],
            [
              "App ID (<code>steam_app_id</code>)",
              "No implicit App ID is assumed. Configure <code>steam_app_id</code> in <code>r1xo.ini</code> (or <code>--steam-app-id</code>); <code>480</code> (Spacewar) is accepted for development testing only when set explicitly.",
            ],
            [
              "Identity, Friends &amp; Lobby Joins",
              "Maps SteamID64 and persona read-only to your local profile, creates a friends-only lobby (up to 18 members), and — with <code>steam_tcls=1</code> (default) — unlocks the in-game Friends panel so Steam friends appear alongside local players and invites route through validated <code>connect &lt;host&gt;:&lt;port&gt;</code> lines.",
            ],
          ],
        },
        noteHtml:
          "Steam is strictly an optional adapter: with <code>steam=0</code>, no <code>steam_api64.dll</code>, no configured <code>steam_app_id</code>, or Steam closed, the client and backend run identically without it.",
        noteTone: "info",
        noteLabel: "Optional Adapter",
      },
      {
        heading: "Limitations & Caveats",
        introHtml:
          "Both integrations deliberately avoid invasive hooks, third-party account logins, and proprietary transport layers. Keep these limits in mind:",
        table: {
          headers: ["Limitation", "Details"],
          rows: [
            [
              "Discord desktop client required",
              "Discord must be running locally on the desktop for IPC pipes (<code>discord-ipc-0..9</code>) to exist. Browser Discord cannot receive Rich Presence, and Linux/Proton users need a Wine-to-host Discord IPC bridge for presence inside Proton.",
            ],
            [
              "No Steam cold-launch under App ID <code>480</code>",
              "App ID <code>480</code> (Spacewar) is shared across every Steam account. Accepting a Steam invite cannot launch r1xo from cold (Steam would launch Spacewar instead) — friends must already have r1xo open. Lobby membership is never treated as trust; build, channel, owner, and <code>connect</code> syntax are all re-verified.",
            ],
            [
              "No Steam P2P relay or Steam Overlay",
              "<code>ISteamNetworkingMessages</code> (Steam P2P transport) and the in-game Steam Overlay are out of scope. Invites pass your server's normal UDP <code>host:port</code> address, so on-demand local hosts (<code>game_server=auto</code>) do not advertise a public <code>connect</code> key.",
            ],
            [
              "Single-instance &amp; sandboxed Steam",
              "Running a second Steam instance on one machine, Flatpak/Snap sandboxed Steam namespaces on Linux, and host migration are not handled by the Steam adapter.",
            ],
          ],
        },
        noteHtml:
          "If a friend clicks Join in Discord or Steam and nothing happens, confirm both players are on the same r1xo build/channel and that the target server is reachable from the internet (not bound to <code>127.0.0.1</code>).",
        noteTone: "tip",
        noteLabel: "Troubleshooting Invites",
      },
    ],
    context: {
      title: "Under the hood: TCLS gate & invite validation rules",
      bodyHtml: `<p><strong>In-game Friends panel:</strong> When Steam is active and <code>steam_tcls=1</code>, r1xo unlocks the client's Friends UI gate only after the local Demonware login completes — no TCLS service or Tencent shared memory is created. Set <code>steam_tcls=0</code> to keep the panel hidden.</p>
      <p><strong>Strict invite validation:</strong> Discord join secrets must match <code>r1xo:&lt;host&gt;:&lt;port&gt;</code>, and Steam lobby joins verify matching <code>r1xo</code> build, <code>r1xo_channel</code>, lobby ownership, and a strict <code>connect &lt;host&gt;[:&lt;port&gt;] [password]</code> whitelist before touching the game.</p>`,
    },
  },
  {
    id: "input-hud",
    category: "client",
    title: "Input, HUD & Troubleshooting",
    badge: "Controls + Logs",
    lead:
      "Raw mouse input, native Xbox/DualSense/DualShock 4 controllers with rumble, cheats-gated movement visuals, support log export, and common error fixes.",
    quick: [
      { key: "cx_rawinput", label: "Stutter-free raw mouse" },
      { key: "cx_gpad", label: "XInput + DualSense / DS4" },
      { key: "Export Support Logs", label: "One-click diagnostic zip" },
      { key: "r1-mod.log", label: "Primary client DLL log" },
    ],
    blocks: [
      {
        heading: "Mouse & Controller",
        table: {
          headers: ["Command / Dvar", "Behavior"],
          rows: [
            [
              "<code>cx_rawinput [0|1]</code>",
              "Reads raw <code>WM_INPUT</code> mouse counts directly so Windows pointer acceleration and high-polling-rate message-pump lag never affect aiming.",
            ],
            [
              "<code>cx_gpad [0|1]</code>",
              "Native XInput + USB/Bluetooth DualSense, DualSense Edge, and DualShock 4 support — no DS4Windows required.",
            ],
            [
              "<code>cx_gpadset &lt;opt&gt; &lt;val&gt;</code>",
              "Tune <code>deadzone</code>, <code>curve</code>, hip/ADS yaw &amp; pitch sensitivity, button prompts (auto/Xbox/PlayStation), and synthesized <code>rumble 0..1</code>.",
            ],
            [
              "<code>cx_gpadbind</code>",
              "Rebind controller buttons; inspect live sticks, triggers, and motors in DevGui (<kbd>F8</kbd> &rarr; Controller tab).",
            ],
          ],
        },
      },
      {
        heading: "HUD, DevGui & Cheats-Gated Diagnostics",
        table: {
          headers: ["Dvar / Panel", "Behavior &amp; gating"],
          rows: [
            [
              "<code>r1_drawFps 1..4</code> / <code>r1_drawNet 1..4</code> / <code>r1_drawCompass</code>",
              "FPS/frametime counter (mode <code>4</code> shows min/max/hitch), ping readout, and directional compass. Always available.",
            ],
            [
              "<code>r1_drawCgaz</code> / <code>cx_cgaz</code>",
              "Quake-style CGaz strafe bar and wish-speed delta. <strong>Requires <code>sv_cheats 1</code></strong>.",
            ],
            [
              "<code>r1_drawCollision</code> / <code>cx_collision</code>",
              "Translucent clip-brush overlay (filter by contents, material, or index). <strong>Requires <code>sv_cheats 1</code></strong>.",
            ],
            [
              "<code>r1_drawPath</code> / <code>cx_path</code>",
              "Speed-colored 3D movement trail. <strong>Requires <code>sv_cheats 1</code></strong>.",
            ],
            [
              "DevGui (<kbd>F8</kbd>, <code>cx_devgui</code>)",
              "Renderer lighting/fog/sun controls, collision inspector, and controller tester. Renderer tweaks require <code>sv_cheats 1</code> in matches.",
            ],
          ],
        },
      },
      {
        heading: "Troubleshooting & Log Files",
        table: {
          headers: ["Symptom / File", "Where to check &amp; how to fix"],
          rows: [
            [
              "<strong>Export Support Logs</strong> (Launcher Log drawer)",
              "Creates <code>r1xo-support-logs.zip</code> containing <code>launcher.log</code>, redacted <code>r1xo.ini</code>, <code>backend.log</code>, and the latest server <code>qconsole.log</code>.",
            ],
            [
              "<code>&lt;staging&gt;\\logs\\launcher.log</code> &amp; <code>backend.log</code>",
              "Check launcher staging, retail SHA-256 verification verdicts, port conflicts on <code>8443</code>/<code>3075</code>/<code>8000</code>, and TLS auth events.",
            ],
            [
              "<code>&lt;staging&gt;\\client\\r1-mod.log</code>",
              "Primary in-game mod log (<code>r1-mod.log.old</code> keeps the previous run). Check here for hook errors, FastDL issues, or crash reports.",
            ],
            [
              "<code>&lt;game_dir&gt;\\r1-iips.log</code>",
              "Logs administrator-free IIPS shimming. If IIPS fails to initialize, close any leftover elevated <code>IIPSHostApp.exe</code> process and relaunch.",
            ],
            [
              "<code>server\\data\\home\\&lt;mode&gt;\\main\\qconsole.log</code>",
              "Dedicated server startup, zone loading, master heartbeats, RCON, and GSC script compile diagnostics.",
            ],
            [
              "<code>LIVE_DISCONNECTED</code> (~20s after login)",
              "Another process is holding UDP port <code>3074</code> or the local backend exited. Check <code>backend.log</code> and run <code>cx_backend</code> in console.",
            ],
            [
              "Input stutter or DX9/CEF issues",
              "Try <code>client_disable_cef=1</code> to skip embedded Chromium, <code>cx_pumpfix 1</code> (default) for message-pump stutter, or <code>client_overlay=0</code> to isolate DX9 hooks.",
            ],
          ],
        },
      },
    ],
    context: {
      title: "Under the hood: cheats gating and automatic crash recovery",
      bodyHtml: `<p>Every diagnostic overlay that confers a gameplay advantage (CGaz strafe bars, clip-brush x-ray, path trails, third-person, and DevGui renderer tweaks) checks <code>sv_cheats</code> every frame and restores modified dvars automatically when cheats turn off or when you leave the match.</p>
      <p>Unexpected client crashes write minidumps automatically next to <code>r1xo.dll</code>, and fatal main-thread faults after the first frame attempt safe recovery back to the menu so logs flush cleanly.</p>`,
    },
  },
];
