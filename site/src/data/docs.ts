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

export interface DocModule {
  id: string;
  title: string;
  badge?: string;
  lead: string;
  quick?: DocQuickItem[];
  blocks: DocBlock[];
  context?: DocContext;
}

export interface RepoDoc {
  label: string;
  path: string;
}

export const REPO_DOCS: RepoDoc[] = [
  { label: "CLIENT.md", path: "docs/CLIENT.md" },
  { label: "ARCHITECTURE.md", path: "docs/ARCHITECTURE.md" },
  { label: "COMPATIBILITY.md", path: "docs/COMPATIBILITY.md" },
  { label: "STEAM.md", path: "docs/STEAM.md" },
  { label: "CHANGELOG.md", path: "CHANGELOG.md" },
];

export const DOC_MODULES: DocModule[] = [
  {
    id: "launcher",
    title: "Launcher & Profiles",
    badge: "r1xo.exe",
    lead:
      "One Win32 executable handles loopback setup, non-elevated IIPS, DLL loading, and multi-profile configs under schema-1 r1xo.ini. Double-click for the settings window, or pass flags from a terminal.",
    quick: [
      { key: "r1xo.ini", label: "Active profile config ([r1xo])" },
      { key: "profiles\\", label: "Saved profile copies" },
      { key: "--profile <name>", label: "Switch or clone profile" },
      { key: "game_server=auto", label: "On-demand private match" },
    ],
    blocks: [
      {
        heading: "CLI Flags",
        table: {
          headers: ["Flag", "What it does"],
          rows: [
            [
              "<code>--gui</code> / <code>--cli</code>",
              "Force the Win32 settings window or headless terminal launch.",
            ],
            [
              "<code>--profile &lt;name&gt;</code>",
              "Switch active profile (a new name starts as a copy of the current one).",
            ],
            [
              "<code>--list-profiles</code>",
              "Print profiles in <code>profiles\\</code> (<code>*</code> marks active) and exit.",
            ],
            [
              "<code>--set key=value</code>",
              "Set an <code>[r1xo]</code> key in the active profile (repeatable, saved).",
            ],
            [
              "<code>--skip-intro</code> / <code>--intro</code>",
              "Override <code>game_skip_intro</code> for this launch.",
            ],
            [
              "<code>--no-wait</code> / <code>--no-launch</code>",
              "Return right after launch, or apply <code>--profile</code>/<code>--set</code> and exit.",
            ],
          ],
        },
      },
      {
        heading: "Core r1xo.ini Settings (Schema 1)",
        table: {
          headers: ["Key", "Default & purpose"],
          rows: [
            [
              "<code>player_name</code>",
              "<code>player</code> — display name (up to 31 bytes). Renaming keeps your stats and classes.",
            ],
            [
              "<code>game_dir</code>",
              "Path to your retail 3.19.26.22 install folder (relative paths resolve from <code>r1xo.ini</code>).",
            ],
            [
              "<code>game_server</code>",
              "<code>auto</code> — starts a local server on demand for Custom Games (<code>game_custom_port=28971</code>, <code>game_custom_idle=300</code>s). Set <code>ip:port</code> for a fixed server.",
            ],
            [
              "<code>game_zm_server</code>",
              "Optional separate <code>ip:port</code> for Zombies rooms (empty uses <code>game_server</code>).",
            ],
            [
              "<code>net_master</code>",
              "UDP server list master (<code>host:port</code>, default port <code>20810</code>).",
            ],
            [
              "<code>text_english</code> / <code>text_files</code>",
              "<code>text_english=1</code> loads <code>r1_english_319.txt</code> / <code>custom_localization.txt</code>; <code>text_files=</code> sets custom semicolon-separated files or folders.",
            ],
            [
              "<code>ui_theme</code> / <code>ui_hide_unsupported</code>",
              "Menu theme <code>0..5</code> (CODO, ESport, SDP, Dystopic, Battle City, Space Station); hides buttons with no backend (<code>1</code>).",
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
      title: "Technical details: profiles, migration, and load path",
      bodyHtml: `<p><strong>Profiles &amp; Identity:</strong> <code>r1xo.ini</code> (<code>[r1xo]</code>, schema 1) is always the active profile because the DLL reads and saves to it directly. Existing <code>r1-mod.ini</code> files are backed up once as <code>r1-mod.ini.bak</code> and migrated automatically. Switching profiles saves <code>r1xo.ini</code> into <code>profiles\\&lt;name&gt;.ini</code> and copies the target profile over it. Each profile carries its own <code>launcher_account</code> key (passed as <code>R1XO_ACCOUNT</code>), so changing your display name never resets your XUID or loadouts.</p>
      <p><strong>Load Path:</strong> The launcher installs <code>r1-version.dll</code> as <code>&lt;game&gt;\\version.dll</code> (and <code>&lt;game&gt;\\IIPS\\version.dll</code>), which loads <code>r1-iips.dll</code> + <code>r1xo.dll</code> from the launcher folder before the packer's entry point. The retail executable stays stock on disk and is verified against build <code>1649370</code> before launch.</p>`,
    },
  },
  {
    id: "console",
    title: "Console, Binds & UI",
    badge: "In-Game Overlay",
    lead:
      "Dear ImGui drop-down console with Tab autocomplete, persistent keybinds, IW-style chat, custom colors/emojis, and live localization switching.",
    quick: [
      { key: "` / ~", label: "Console (Shift+` tall)" },
      { key: "F6", label: "Server browser" },
      { key: "F7", label: "Stats & wallet" },
      { key: "F8", label: "DevGui" },
    ],
    blocks: [
      {
        heading: "Everyday Commands",
        table: {
          headers: ["Command", "What it does"],
          rows: [
            [
              "<code>connect &lt;ip&gt;[:port] [pw]</code>",
              "Join a dedicated server (default port <code>28960</code>). Alias: <code>cx_match</code>.",
            ],
            [
              "<code>devmap &lt;map&gt; [gametype]</code>",
              "Spin up a local <code>sv_cheats 1</code> match and auto-join. Stop with <code>cx_stopserver</code>.",
            ],
            [
              "<code>cx_rcon &lt;cmd&gt;</code>",
              "Run an RCON command on the current server using <code>rcon_password</code>.",
            ],
            [
              "<code>cx_name [name]</code>",
              "Show or change your name. Supports classic color codes (<code>^0..^K</code>, <code>^:</code> rainbow, <code>^;</code> server color).",
            ],
            ["<code>cx_fps [n|off]</code>", "Cap frame rate up to <code>1000</code>."],
            [
              "<code>cx_packets [n|off]</code>",
              "Show or change <code>cl_maxpackets</code> override (default <code>100</code>).",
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
              "<code>cx_bind &lt;key&gt; &lt;cmd&gt;</code>",
              "Bind any console command to a key (saved in <code>r1xo_binds.txt</code>). Clear with <code>cx_unbind</code>.",
            ],
            [
              "<code>cx_chatbox [0|1]</code> / <code>cx_chatsize</code>",
              "<code>0</code> (default) uses the standard <code>Say:</code> line (<kbd>T</kbd>/<kbd>Y</kbd>); <code>1</code> restores Scaleform chat. <code>cx_chatsize 6..24</code> scales text.",
            ],
            [
              "<code>cx_emoji [0|1]</code> / <code>cx_textcolors</code>",
              "Toggle inline chat emojis (e.g. <code>:heart:</code>) and classic text color codes.",
            ],
            [
              "<code>cx_card [0|1|send]</code>",
              "Sync your local rank, prestige, emblem, and title to the server so 3.19 killcams show your card.",
            ],
            [
              "<code>cx_playerdata [reset|list|restore n]</code>",
              "Manage offline classes and backups (last 20 auto-saved in <code>playerdata_backups\\</code>).",
            ],
            [
              "<code>cx_loc [on|off|files|dump]</code>",
              "Toggle English/custom text live, list loaded text files, or dump missing 3.19 text entries to translate.",
            ],
            [
              "<code>cx_inspect</code> / <code>cx_thirdperson</code>",
              "Modern-style weapon inspect rules; third-person camera (cheats-gated on live servers).",
            ],
          ],
        },
      },
    ],
    context: {
      title: "Under the hood: console input pipe, stats, and localization precedence",
      bodyHtml: `<p><strong>External Console Pipe:</strong> Any complete line appended to <code>r1xo_in.txt</code> while the game runs is executed on the game thread (one line per frame), making scripted testing and tooling straightforward. Console history persists in <code>r1xo_history.txt</code>.</p>
      <p><strong>Localization Order:</strong> With <code>text_english=1</code>, r1xo loads <code>r1_english_319.txt</code> (falling back to <code>r1_english.txt</code>) early on startup, then layers <code>custom_localization.txt</code> on top so fixes or alternate languages override cleanly. Entries whose <code>&amp;&amp;1</code> format placeholders do not match the game's string are skipped automatically to prevent formatting crashes.</p>
      <p><strong>Offline Stats &amp; Wallet:</strong> The 3.19 local backend starts you with catalogue items from <code>mp/coMarketplaceItems.csv</code> unlocked plus 500,000 COD points and coins. Use <kbd>F7</kbd> (<code>cx_statspanel</code>) or <code>cx_stats</code> for non-destructive level/prestige/weapon XP adjustments.</p>`,
    },
  },
  {
    id: "servers",
    title: "Servers & Hosting",
    badge: "Master + RCON",
    lead:
      "Join community servers from F6, play automatic private Custom Games, or run a dedicated server and public master.",
    quick: [
      { key: "F6", label: "Internet / Favorites / Recent" },
      { key: "sv_master1", label: "Dedicated server heartbeat" },
      { key: "UDP 20810", label: "Master server port" },
      { key: "r1_compat 1", label: "Protocol version" },
    ],
    blocks: [
      {
        heading: "Server Browser & Match Joining",
        table: {
          headers: ["Feature", "How it works"],
          rows: [
            [
              "Build & Weapon Check",
              "Servers on another build or with a mismatched composed-weapon index (<code>r1_wfirst</code>) are greyed out before join so you never hit error 181.",
            ],
            [
              "Favorites & Recents",
              "Right-click any server in <kbd>F6</kbd> to favorite it. Stored in <code>r1xo_servers.txt</code> and queried directly even if unlisted on the master.",
            ],
            [
              "Passwords",
              "Passworded servers prompt cleanly (not echoed or logged) or fall back to <code>net_join_password</code> in <code>r1xo.ini</code>.",
            ],
            [
              "Host RCON Shortcuts",
              "<code>cx_god</code>, <code>cx_noclip</code>, <code>cx_ufo</code>, <code>cx_devmap</code>, and <code>cx_endgame</code> forward directly over RCON.",
            ],
          ],
        },
      },
      {
        heading: "Hosting a Dedicated Server or Public Master",
        code: {
          label: "Dedicated Server & Master CLI",
          content: `# Heartbeat a dedicated server to the public master:
+set sv_master1 master.imaginary.network:20810

# Run a standalone public master (Python 3 stdlib only, no extra packages):
python3 -m local_auth.master \\
  --bind 0.0.0.0 --port 20810 \\
  --require-reachable --http-port 8080`,
        },
        noteHtml:
          "When <code>--require-reachable</code> is enabled, the master probes each server from a second UDP socket and hides NAT-blocked hosts from <code>getservers</code> and <code>GET /api/v1/servers</code>. Forward your server's UDP game port (default <code>28962</code>) if hosting publicly.",
      },
    ],
    context: {
      title: "Under the hood: match handoff, local ports, and r1_compat",
      bodyHtml: `<p><strong>Match Handoff:</strong> When you join a server, the local backend sends <code>getmatchkey [password]</code> to the game server, embeds the returned match token into the lobby's StartGame push, and hands the client off over standard <code>bdDTLS</code>. For Custom Games with <code>game_server=auto</code>, the backend launches a local server on <code>game_custom_port</code> (default <code>28971</code>) and shuts it down after <code>game_custom_idle</code> seconds empty.</p>
      <p><strong>Local Loopback Ports (3.19):</strong> Auth TLS <code>127.0.0.1:8443</code>, Lobby TCP <code>127.0.0.1:3075</code>, Address Discovery UDP <code>127.0.0.1:3074</code>, STUN/Content <code>127.0.0.1:8000</code>, Master UDP <code>127.0.0.1:20810</code>, Control TCP <code>127.0.0.1:20812</code>. Never port-forward the local backend.</p>
      <p><strong>Compatibility Contract:</strong> Client and server negotiate via <code>r1_compat</code> (currently <code>1</code>; run <code>cx_compat</code> in-game). Full wire field tables live in <code>docs/COMPATIBILITY.md</code>.</p>`,
    },
  },
  {
    id: "social",
    title: "Discord & Steam Integration",
    badge: "Presence + Friends",
    lead:
      "Built-in Discord Rich Presence over local IPC (no SDK) and an optional Steamworks backend adapter for Steam friends, rich presence, and lobby joins.",
    quick: [
      { key: "Discord IPC", label: "Localized maps + player counts" },
      { key: "discord_invite=0", label: "Disable Discord join secrets" },
      { key: "steam=auto", label: "Optional Steamworks adapter" },
      { key: "steam_tcls=1", label: "In-game Friends panel gate" },
    ],
    blocks: [
      {
        heading: "Discord Rich Presence",
        table: {
          headers: ["Feature", "Current behavior & status"],
          rows: [
            [
              "Status & Map Names",
              "Connects over Discord's local IPC pipe (no SDK shipped). Displays the current mode, localized map title from <code>mp/coMapList.csv</code>, and live 3.19 match player counts.",
            ],
            [
              "Invites & Direct Joins",
              "Publishes <code>party</code> and <code>secrets.join</code> (<code>r1xo:&lt;host&gt;:&lt;port&gt;</code>) and routes validated <code>ACTIVITY_JOIN</code> / <code>ACTIVITY_JOIN_REQUEST</code> events through <code>match_join()</code>. Set <code>discord_invite=0</code> in <code>r1xo.ini</code> to turn it off.",
            ],
          ],
        },
      },
      {
        heading: "Optional Steam API Adapter",
        table: {
          headers: ["Setting / Behavior", "How it works"],
          rows: [
            [
              "<code>steam=auto</code>",
              "Enables the backend Steamworks adapter when a user-supplied 64-bit Steamworks SDK and app ID are present. No Valve binary ships, and neither <code>r1xo.dll</code> nor the game loads Steam.",
            ],
            [
              "Identity & Presence",
              "Reads SteamID64 and persona (mapped read-only to the local profile), publishes change-only rich presence and a friends-only lobby, and clears presence cleanly on disconnect.",
            ],
            [
              "Friends & Lobby Joins",
              "With <code>steam_tcls=1</code> (default), merges Steam friends into the in-game Friends panel, turns invites into <code>InviteUserToLobby</code>, and routes validated <code>GameLobbyJoinRequested</code> events through the normal join path.",
            ],
          ],
        },
      },
    ],
    context: {
      title: "Under the hood: zero-SDK Discord IPC and isolated Steam loading",
      bodyHtml: `<p><strong>Discord:</strong> <code>discord.c</code> talks directly to Discord's local named pipe on a background thread and uses lookup-only asset queries so it never allocates default assets off the main thread. Join secrets and Discord snowflake user IDs are validated before routing.</p>
      <p><strong>Steam:</strong> The Steamworks DLL is loaded exclusively inside the 64-bit Python local backend (<code>backend/local_auth/steam/</code>), keeping the 32-bit game process completely isolated. Without a configured SDK, Steam stays off with no behavioral change.</p>`,
    },
  },
  {
    id: "mechanics",
    title: "Movement & Legacy Mechanics",
    badge: "Server-Authoritative",
    lead:
      "Classic movement physics and legacy weapon timing/animation backports. Every switch is pushed by the server via match variables so client prediction never desyncs.",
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
              "Enable classic surface bouncing (standard or all-angle).",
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
          headers: ["Dvar", "Effect"],
          rows: [
            [
              "<code>bg_legacyTimings</code>",
              "Applies legacy reload, add-ammo, rechamber/bolt, raise/drop, ADS, sprint, and melee timings to all supported weapons (including skins and attachment builds).",
            ],
            [
              "<code>bg_legacyDoubleTap</code>",
              "Switching back to the weapon being put away cancels the swap immediately.",
            ],
            [
              "<code>bg_legacyAnims</code>",
              "Rebolts bolt-actions at the bolt point (allowing reload cuts), restores below-the-hip quick raise/drop clips, and lets any offhand cancel melee.",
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
      title: "Under the hood: prediction parity and weapon classification",
      bodyHtml: `<p>In the IW engine, the server is authoritative over <code>pmove</code> and <code>PM_Weapon</code> while the client predicts locally. Because servers push these switches as match variables (<code>s &lt;dvar&gt; "&lt;value&gt;"</code>) and reset them to stock defaults when you leave, vanilla lobbies stay vanilla and custom/trickshot servers stay rubberband-free.</p>
      <p>With <code>bg_legacyTimings</code> or <code>bg_legacyAnims</code> enabled, quick-drop classification follows the legacy weapon class rules (for example, the TMP, G18, and PP2000 are SMGs rather than pistols, so a CheyTac &rarr; TMP swap goes over the shoulder).</p>`,
    },
  },
  {
    id: "mods-fastdl",
    title: "Mods, Usermaps & FastDL",
    badge: "GSC + HTTP Sync",
    lead:
      "Stackable GSC script mods, client asset overrides, unsigned custom maps, and automatic HTTP FastDL downloads on join.",
    quick: [
      { key: "cx_mod <name>", label: "Load GSC mod" },
      { key: "cx_usermaps", label: "List / rescan custom maps" },
      { key: "r1_allowDownload", label: "FastDL toggle (Default: 1)" },
      { key: "mods/<name>/mod.ini", label: "Mod manifest" },
    ],
    blocks: [
      {
        heading: "Commands",
        table: {
          headers: ["Command", "Usage"],
          rows: [
            [
              "<code>cx_mod &lt;name&gt;</code>",
              "Load a mod from <code>mods\\&lt;name&gt;</code> over RCON (checks server visibility before restarting). A <code>mod.ff</code> in the mod folder auto-loads via <code>DB_ZONE_MOD</code> while the client mod is active.",
            ],
            [
              "<code>cx_mod add|remove &lt;name&gt;</code>",
              "Layer multiple mods on servers supporting <code>codol_scriptMods</code> (<code>cx_mod off</code> clears).",
            ],
            [
              "<code>cx_clientmod [name|off]</code>",
              "Load or unload a client-side asset mod (runs <code>client_off.cfg</code> on unload).",
            ],
            [
              "<code>cx_usermaps [rescan]</code>",
              "List or re-index custom maps in <code>usermaps\\&lt;map&gt;\\*.ff</code> without restarting.",
            ],
            [
              "<code>cx_fastdl [status|cancel|test]</code>",
              "Check or cancel an active HTTP FastDL download (<code>r1_allowDownload 0|1</code>); <code>test &lt;url&gt; &lt;mod|usermap&gt; &lt;name&gt;</code> does a manual sync.",
            ],
          ],
        },
      },
      {
        heading: "Layered Mod Manifest (mod.ini)",
        code: {
          label: "mods/<name>/mod.ini",
          content: `init=maps/mp/_my_mod.gsc
requires=r1dbg
uses=codol319`,
        },
        noteHtml:
          "<strong>GSC compiler note:</strong> CoD Online's raw GSC dialect has no ternary (<code>?:</code>) operator — prefer explicit <code>if</code>/<code>else</code> blocks and compile-check mods on a spare server before deploying live.",
      },
    ],
    context: {
      title: "Under the hood: unsigned usermaps and FastDL safety",
      bodyHtml: `<p><strong>Usermaps:</strong> Place ported maps in <code>usermaps\\&lt;folder&gt;\\*.ff</code> (or set <code>mod_usermaps_dir</code> in <code>r1xo.ini</code>). r1xo indexes them by zone name regardless of which client mod is active and allows unsigned fastfiles (<code>IWffu100</code>) by default (set <code>mod_unsigned_zones=0</code> to re-enable signature enforcement).</p>
      <p><strong>FastDL Preflight:</strong> When joining a server advertising custom content with <code>r1_allowDownload 1</code>, r1xo runs an asynchronous HTTP sync before entering the match. Every file is path-traversal checked, capped by per-file (512 MB) and package (2 GB) limits, verified against its manifest SHA-256 hash, and checked for valid fastfile headers.</p>`,
    },
  },
  {
    id: "input-hud",
    title: "Input, HUD & Troubleshooting",
    badge: "Controls + Diagnostics",
    lead:
      "Lock-free raw mouse input, native Xbox/PlayStation controllers with rumble, cheats-gated movement diagnostics, and where to look when something breaks.",
    quick: [
      { key: "cx_rawinput", label: "Stutter-free raw mouse" },
      { key: "cx_gpad", label: "XInput + DualSense / DS4" },
      { key: "r1_drawFps 4", label: "Legacy verbose FPS" },
      { key: "r1xo.log", label: "Primary client log" },
    ],
    blocks: [
      {
        heading: "Mouse & Controller",
        table: {
          headers: ["Command / Dvar", "Behavior"],
          rows: [
            [
              "<code>cx_rawinput</code>",
              "Reads raw mouse messages before the game's message loop lock to eliminate high-polling-rate lag.",
            ],
            [
              "<code>cx_gpad [0|1]</code>",
              "Native XInput + USB/Bluetooth DualSense, DualSense Edge, and DualShock 4 support — no DS4Windows required.",
            ],
            [
              "<code>cx_gpadset &lt;opt&gt; &lt;val&gt;</code>",
              "Tune <code>deadzone</code>, <code>curve</code>, hip/ADS sensitivity, button prompts (Xbox/PS), and synthesized <code>rumble 0..1</code>.",
            ],
            [
              "<code>cx_gpadbind</code>",
              "Rebind controller buttons; inspect live sticks/triggers in DevGui (<kbd>F8</kbd> &rarr; Controller tab).",
            ],
          ],
        },
      },
      {
        heading: "HUD, DevGui & Cheats-Gated Visuals",
        table: {
          headers: ["Dvar / Panel", "Behavior & gating"],
          rows: [
            [
              "<code>r1_drawFps 1..4</code> / <code>r1_drawCompass</code>",
              "FPS/frametime counter (mode <code>4</code> = legacy min/max/hitch readout) and directional compass. Always available.",
            ],
            [
              "<code>r1_drawCgaz</code> / <code>cx_cgaz</code>",
              "Quake-style CGaz strafe bar + speed delta. <strong>Requires <code>sv_cheats 1</code></strong>.",
            ],
            [
              "<code>r1_drawCollision</code> / <code>cx_collision</code>",
              "Translucent clip-brush overlay (filter by material, contents, or index). <strong>Requires <code>sv_cheats 1</code></strong>.",
            ],
            [
              "<code>r1_drawPath</code> / <code>cx_path</code>",
              "Speed-colored movement trail. <strong>Requires <code>sv_cheats 1</code></strong>.",
            ],
            [
              "DevGui (<kbd>F8</kbd>, <code>cx_devgui</code>)",
              "~80 renderer dvars (lighting, film tweaks, fog, sun direction/color, day cycle), collision inspector, and controller tester. Renderer tweaks require <code>sv_cheats 1</code> in matches.",
            ],
          ],
        },
      },
      {
        heading: "Troubleshooting & Log Files",
        table: {
          headers: ["Symptom / File", "Where to check"],
          rows: [
            [
              "<code>r1xo.log</code> / <code>backend.log</code>",
              "Next to <code>r1xo.exe</code>. First place to check for hook mismatches, port conflicts, or TLS errors.",
            ],
            [
              "<code>r1-iips.log</code>",
              "Inside <code>game_dir</code>. Logs non-elevated IIPS shimming; close any leftover elevated <code>IIPSHostApp.exe</code> if IIPS fails to init.",
            ],
            [
              "<code>LIVE_DISCONNECTED</code> (~20s after login)",
              "Something else is holding UDP port <code>3074</code> (address discovery) or the local backend stopped. Check <code>backend.log</code>.",
            ],
            [
              "Crash or render isolation",
              "Set <code>client_overlay=0</code> in <code>r1xo.ini</code> to test without DX9 frame hooks; fatal crashes write minidumps automatically.",
            ],
          ],
        },
      },
    ],
    context: {
      title: "Under the hood: cheats gating and fair play",
      bodyHtml: `<p>Every diagnostic overlay that grants a gameplay advantage — CGaz strafe bars, clip-brush x-ray, path trails, third-person, and DevGui renderer/fog overrides — checks <code>sv_cheats</code> every frame and automatically restores modified dvars when you leave a cheats-enabled match or when cheats turn off.</p>`,
    },
  },
];
