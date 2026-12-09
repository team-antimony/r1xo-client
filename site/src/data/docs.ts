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

export interface DocBlock {
  heading: string;
  table?: DocTable;
  code?: DocCodeBlock;
  noteHtml?: string;
}

export interface DocContext {
  title: string;
  bodyHtml: string;
}

export interface DocLink {
  label: string;
  href: string;
}

export interface DocModule {
  id: string;
  title: string;
  badge?: string;
  lead: string;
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
  { label: "CLIENT.md", repo: "client", path: "docs/CLIENT.md" },
  { label: "ARCHITECTURE.md", repo: "client", path: "docs/ARCHITECTURE.md" },
  { label: "COMPATIBILITY.md", repo: "client", path: "docs/COMPATIBILITY.md" },
  { label: "STEAM.md", repo: "client", path: "docs/STEAM.md" },
  { label: "Client CHANGELOG.md", repo: "client", path: "CHANGELOG.md" },
  { label: "r1xo-server README.md", repo: "server", path: "README.md" },
  { label: "CODOL_PORT.md", repo: "server", path: "docs/CODOL_PORT.md" },
  { label: "README-gsc.md", repo: "server", path: "scripts/r1/README-gsc.md" },
  { label: "Server CHANGELOG.md", repo: "server", path: "CHANGELOG.md" },
];

export const DOC_MODULES: DocModule[] = [
  {
    id: "launcher",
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
              "Override your retail <code>3.19.26.22</code> game directory.",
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
              "Path to your clean retail <code>3.19.26.22</code> folder.",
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
    title: "Dedicated Servers & Admin",
    badge: "r1xo-server",
    lead:
      "Launch, configure, port-forward, monitor, and administer dedicated 3.19.26.22 servers on Windows or Linux (headless under Wine), including RCON and IW4M-Admin.",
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
              "Direct launch with zero wrapper flags when <code>data\\local.json</code>, <code>R1_GAME_DIR</code>, or a nearby <code>r1xo.ini</code> points to your 3.19 install. Uses <code>data\\base\\main\\server.cfg</code>.",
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
      title: "Under the hood: zero-config 3.19 loading, IIPS caching, and client join checks",
      bodyHtml: `<p><strong>In-Place IIPS Decoding:</strong> <code>codoMP_319.exe</code> reads start-up zones, map zones, and streamed models directly from your <code>3.19.26.22</code> <code>IIPS\\IIPSDownload\\</code> archives, caching extracted map zones under <code>server\\data\\cache\\zones\\</code> on demand. If <code>-GameDir</code> is omitted, the server resolves <code>R1_GAME_DIR</code> &rarr; <code>data/local.json</code> &rarr; nearby <code>r1xo.ini</code> automatically.</p>
      <p><strong>Browser Preflight &amp; Match Handoff:</strong> Before joining, the client checks <code>gamename</code> (<code>CoDOL319</code>), <code>r1_compat</code>, and composed weapon indexing (<code>r1_wfirst</code> / <code>r1_ncs</code>) via <code>getinfo</code> so incompatible servers are greyed out instead of failing mid-load. The local backend then requests a match key via <code>getmatchkey</code> and hands off over <code>bdDTLS</code>.</p>`,
    },
  },
  {
    id: "master-server",
    title: "Master Server & Protocol",
    badge: "Network + ACLs",
    lead:
      "How the master server handles heartbeats, reachability probes, and HTTP/UDP browser queries — plus how to host a standalone public master.",
    quick: [
      { key: "UDP 20810", label: "Master heartbeat & query port" },
      { key: "--require-reachable", label: "Hide NAT-blocked servers" },
      { key: "GET /api/v1/servers", label: "Read-only HTTP JSON API" },
      { key: "r1_compat 1", label: "Client/server wire contract" },
    ],
    blocks: [
      {
        heading: "Public Master Endpoints & Reachability",
        table: {
          headers: ["Surface", "Details"],
          rows: [
            [
              "Default Master (UDP)",
              "<code>master.imaginary.network:20810</code> — dedicated servers send heartbeats via <code>sv_master1</code>; clients query via <kbd>F6</kbd> or <code>net_master</code>.",
            ],
            [
              "HTTP JSON API",
              "<code>https://master.imaginary.network/api/v1/servers</code> and <code>/health</code> (also proxied on the <a href=\"/servers\">Servers page</a>).",
            ],
            [
              "Reachability Probing",
              "When <code>--require-reachable</code> is enabled, the master probes each heartbeating server from a second UDP socket. NAT-blocked servers or hosts bound to <code>127.0.0.1</code> stay hidden from <code>getservers</code> and <code>/api/v1/servers</code> (hosts can query <code>getreach &lt;port&gt;</code> to verify).",
            ],
            [
              "Client Loopback Ports",
              "The client's local Demonware backend uses <code>127.0.0.1</code> only: Auth TLS <code>8443</code>, Lobby TCP <code>3075</code>, Discovery UDP <code>3074</code>, STUN/Content <code>8000</code>, Control TCP <code>20812</code>. Never forward these on your router.",
            ],
          ],
        },
      },
      {
        heading: "Hosting a Standalone Master Server",
        code: {
          label: "Python 3 (stdlib only — no extra packages)",
          content: `python3 -m local_auth.master \\
  --bind 0.0.0.0 --port 20810 \\
  --require-reachable --http-port 8080 \\
  --access-mode blacklist --access-exclude-file /etc/r1xo-master/access-exclude.txt \\
  --publish-mode blacklist --publish-exclude-file /etc/r1xo-master/publish-exclude.txt`,
        },
        noteHtml:
          "Allow inbound <code>UDP 20810</code> (and optional <code>--probe-port</code> if your stateful firewall requires a fixed probe socket) plus TCP <code>80/443</code> behind Caddy/nginx for the HTTP JSON API. Deployment files (systemd unit, Caddyfile, ACL templates, and <code>smoke_test.py</code>) live under <code>backend/deploy/master/</code> in <code>r1xo-client</code>.",
      },
      {
        heading: "Access & Publish Allow/Exclude Lists",
        table: {
          headers: ["Control", "How it works"],
          rows: [
            [
              "Access policy (<code>--access-mode</code>)",
              "Controls which client IPs/CIDRs can query <code>getservers</code> and <code>getreach</code> (<code>whitelist</code> or <code>blacklist</code>, using <code>access-include.txt</code> / <code>access-exclude.txt</code>).",
            ],
            [
              "Publish policy (<code>--publish-mode</code>)",
              "Controls which game server IPs, CIDRs, or <code>IP:port</code> targets can register heartbeats and appear in listings.",
            ],
            [
              "Live reload",
              "Edit any list file or send <code>systemctl reload r1xo-master</code> — file mtimes reload within 5 seconds and disallowed servers are evicted immediately.",
            ],
          ],
        },
      },
    ],
    context: {
      title: "Under the hood: r1_compat protocol contract",
      bodyHtml: `<p>Client and server declare <code>r1_compat</code> (currently <code>1</code>; inspect with <code>cx_compat</code> in-game). Any wire-breaking change bumps <code>r1_compat</code> across both repositories so mismatched builds are flagged clearly in the server browser. Full field-level details live in <code>docs/COMPATIBILITY.md</code>.</p>`,
    },
  },
  {
    id: "mods-fastdl",
    title: "Mods, Usermaps & FastDL",
    badge: "Mods + HTTP Sync",
    lead:
      "Auto-loaded server userraw scripts, layered GSC & asset mods, unsigned custom maps, and automatic SHA-256 verified HTTP FastDL sync on join.",
    quick: [
      { key: "server/userraw/scripts/", label: "Auto-loaded server scripts" },
      { key: "cx_mod <name>", label: "Load / stack server mods" },
      { key: "cx_usermaps", label: "List / rescan custom maps" },
      { key: "r1_allowDownload 1", label: "Automatic FastDL sync" },
    ],
    blocks: [
      {
        heading: "Client & Server Mod Commands",
        table: {
          headers: ["Command / Path", "Usage"],
          rows: [
            [
              "<code>server/userraw/scripts/</code>",
              "Server-side custom scripts placed here load automatically via <code>codol_scriptMods</code> and are preserved across launcher updates.",
            ],
            [
              "<code>cx_mod &lt;name&gt;</code>",
              "Load a mod from <code>mods\\&lt;name&gt;</code> over RCON (checks server visibility before restarting). Any <code>mod.ff</code> in the mod folder loads on the client as well.",
            ],
            [
              "<code>cx_mod add|remove &lt;name&gt;</code>",
              "Stack multiple mods on top of one another (<code>cx_mod off</code> clears all).",
            ],
            [
              "<code>cx_clientmod [name|off]</code>",
              "Load or unload a client-side asset override mod (runs <code>client_off.cfg</code> on unload).",
            ],
            [
              "<code>cx_usermaps [rescan]</code>",
              "List or re-index ported custom maps in <code>&lt;game_dir&gt;\\usermaps\\&lt;map&gt;\\*.ff</code> without restarting.",
            ],
            [
              "<code>cx_fastdl [status|cancel|test]</code>",
              "Inspect or cancel an active FastDL sync (<code>r1_allowDownload 0|1</code>); <code>test &lt;url&gt; &lt;mod|usermap&gt; &lt;name&gt;</code> verifies a package URL manually.",
            ],
          ],
        },
      },
      {
        heading: "Layered Mod Manifest (mod.ini) & FastDL Hosting",
        code: {
          label: "mods/<name>/mod.ini & FastDL server.cfg",
          content: `# mods/<name>/mod.ini
[mod]
init=maps/mp/gametypes/_my_mod
requires=r1dbg
uses=ternary replacefunc

# server.cfg — advertise HTTP(S) FastDL
set sv_wwwDownload 1
set sv_wwwBaseURL "https://cdn.example.com/r1xo-fastdl"`,
        },
        noteHtml:
          "Optional <code>mods\\&lt;name&gt;\\mod.cfg</code> sends server commands before restart; <code>client_off.cfg</code> resets client dvars when the mod unloads. FastDL packages serve a <code>manifest.json</code> listing relative paths and SHA-256 digests under <code>&lt;sv_wwwBaseURL&gt;/mods/&lt;name&gt;/</code> or <code>/usermaps/&lt;map&gt;/</code>.",
      },
    ],
    context: {
      title: "Under the hood: unsigned usermaps and FastDL security limits",
      bodyHtml: `<p><strong>Unsigned Usermaps:</strong> Place custom maps in <code>&lt;game_dir&gt;\\usermaps\\&lt;folder&gt;\\*.ff</code> (or set <code>mod_usermaps_dir</code> in <code>r1xo.ini</code>). r1xo indexes them by zone name regardless of the active client mod and allows unsigned fastfiles (<code>IWffu100</code>) by default (<code>mod_unsigned_zones=0</code> restores signature enforcement).</p>
      <p><strong>FastDL Verification:</strong> Before entering a match with custom content, the client checks every file against path-traversal rules, enforces 512 MB per-file and 2 GB per-package limits, verifies SHA-256 hashes from <code>manifest.json</code>, and validates fastfile headers before atomic staging.</p>`,
    },
  },
  {
    id: "gsc-scripting",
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
      },
    ],
    context: {
      title: "Script search order and mod.ini dialect checks",
      bodyHtml: `<p><code>r1xo-server</code> compiles each script from the first root containing it: <code>codol_scriptMods</code> (including auto-loaded <code>userraw/scripts/</code>), <code>codol_scriptNativeOverlay</code>, <code>codol_scriptOverlay</code>, <code>scripts/overlay319/</code>, and <code>scripts/r1/</code>. Mods can declare <code>uses=ternary preprocessor insert replacefunc mods</code> in <code>mod.ini</code> so <code>cx_mod</code> checks <code>codol_scriptDialect</code> before restarting.</p>`,
    },
  },
  {
    id: "mechanics",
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
          headers: ["Dvar", "Effect (0 = retail 3.19 default)"],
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
      bodyHtml: `<p>The server is authoritative over player movement and weapon state while the client predicts locally. Because servers publish these switches as match variables and reset them to retail 3.19 defaults (<code>0</code>) when you disconnect, vanilla servers stay vanilla and trickshot/custom servers stay rubberband-free.</p>
      <p>With <code>bg_legacyTimings</code> or <code>bg_legacyAnims</code> active, quick-drop classification follows legacy class rules (for example, TMP, G18, and PP2000 count as SMGs rather than pistols).</p>`,
    },
  },
  {
    id: "social",
    title: "Discord & Steam Integration",
    badge: "Presence + Friends",
    lead:
      "Built-in Discord Rich Presence over local IPC (no SDK required) and an optional Steamworks backend adapter for Steam friends, presence, and lobby joins.",
    quick: [
      { key: "discord=1", label: "Enable in Settings or INI" },
      { key: "discord_invite=1", label: "Party & Join buttons" },
      { key: "steam=auto", label: "Optional Steamworks adapter" },
      { key: "steam_tcls=1", label: "In-game Friends panel" },
    ],
    blocks: [
      {
        heading: "Discord Rich Presence",
        table: {
          headers: ["Feature", "Behavior &amp; settings"],
          rows: [
            [
              "Enabling Discord Presence",
              "Turn on <strong>Discord Rich Presence</strong> under <strong>Settings &rarr; Integrations</strong> in the launcher, set <code>discord=1</code> in <code>r1xo.ini</code>, or run <code>cx_discord 1</code> in-game.",
            ],
            [
              "Map Names &amp; Player Counts",
              "Connects directly over Discord's local IPC pipe with no SDK shipped. Displays the active mode, localized map title from <code>mp/coMapList.csv</code>, and live 3.19 match player counts.",
            ],
            [
              "Invites &amp; Direct Joins",
              "Publishes <code>party</code> size and a <code>r1xo:&lt;host&gt;:&lt;port&gt;</code> join secret while connected. Accepted Discord join invites route through the standard validated join path; set <code>discord_invite=0</code> (or uncheck <strong>Party / Join invites</strong>) to disable.",
            ],
          ],
        },
      },
      {
        heading: "Optional Steamworks Adapter",
        table: {
          headers: ["Setting / Behavior", "How it works"],
          rows: [
            [
              "<code>steam=auto</code> / <code>steam_app_id</code>",
              "Activates in the 64-bit Python local backend when you provide your own 64-bit <code>steam_api64.dll</code> (via <code>steam_sdk_dir</code>, <code>STEAM_SDK_DIR</code>, or staged <code>client\\steam_api64.dll</code>) and a configured App ID (e.g. <code>480</code> for dev testing). Neither <code>r1xo.dll</code> nor the game ever loads Valve DLLs.",
            ],
            [
              "Identity &amp; Presence",
              "Maps SteamID64 and persona read-only to your local profile, publishes change-only presence and a friends-only lobby, and clears presence cleanly on exit.",
            ],
            [
              "Friends &amp; Lobby Joins",
              "With <code>steam_tcls=1</code> (default), merges Steam friends into the in-game Friends panel and routes validated Steam lobby invites through the normal join pipeline.",
            ],
          ],
        },
      },
    ],
    context: {
      title: "Security & process isolation notes",
      bodyHtml: `<p><strong>Discord IPC:</strong> Join secrets are strictly validated as <code>r1xo:&lt;host&gt;:&lt;port&gt;</code> before entering the join queue, and Discord must already be running when a friend clicks Join.</p>
      <p><strong>Steam Boundary:</strong> Because the retail game is 32-bit and isolated from Valve libraries, Steamworks runs solely inside a dedicated worker thread in the 64-bit Python backend. Under development App ID <code>480</code> (Spacewar), friends must already have r1xo running before accepting an invite.</p>`,
    },
  },
  {
    id: "input-hud",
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
