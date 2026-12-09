export interface InstallCallout {
  tone: "blue" | "amber";
  title: string;
  bodyHtml: string;
}

export interface InstallCodeBlock {
  label: string;
  content: string;
}

export interface InstallTable {
  caption: string;
  headers: string[];
  rows: string[][];
}

export interface InstallQuickItem {
  key: string;
  label: string;
}

export interface InstallLinkItem {
  title: string;
  href: string;
  description: string;
}

export interface InstallStep {
  title: string;
  bodyHtml: string;
  table?: InstallTable;
  code?: InstallCodeBlock;
  noteHtml?: string;
}

export interface InstallContext {
  title: string;
  bodyHtml: string;
}

export interface InstallOption {
  title: string;
  tag?: string;
  bodyHtml: string;
}

export interface InstallGuide {
  id: "client" | "server" | "linux" | "source";
  href: string;
  tabLabel: string;
  title: string;
  pageTitle: string;
  pageDescription: string;
  badge?: string;
  summary: string;
  quick?: InstallQuickItem[];
  options?: InstallOption[];
  callout?: InstallCallout;
  steps: InstallStep[];
  links?: InstallLinkItem[];
  context?: InstallContext;
}

export const INSTALL_GUIDES: InstallGuide[] = [
  {
    id: "client",
    href: "/install",
    tabLabel: "Client Quick-Start",
    title: "Client Quick-Start (Windows)",
    pageTitle: "Client Quick-Start — Documentation — r1xo",
    pageDescription:
      "Fast 4-step setup for Call of Duty: Online players using the r1xo launcher.",
    badge: "Players",
    summary:
      "Get in-game in a few minutes with the r1xo Launcher — no Python install, unpacking, or administrator rights needed.",
    callout: {
      tone: "amber",
      title: "Before You Start",
      bodyHtml:
        'You need your own clean retail <strong>Call of Duty: Online</strong> folder (<code>3.19.26.22</code>, build <code>1649370</code>). Put it in a short path outside Program Files, such as <code>C:\\Games\\codol</code>.',
    },
    steps: [
      {
        title: "Download and extract the launcher",
        bodyHtml:
          'Grab the Windows launcher from the <a href="/download">Download page</a> and extract <code>r1xo.exe</code> into its own folder — keep it separate from your game folder (for example <code>C:\\Games\\r1xo</code>).',
      },
      {
        title: "Install the client inside the launcher",
        bodyHtml:
          "Open <code>r1xo.exe</code>, go to the <strong>Releases</strong> tab, and click <strong>Download</strong> on <strong>r1xo Client</strong>. If you also want local Custom Games or <code>devmap</code>, download <strong>r1xo Dedicated Server</strong> there too.",
      },
      {
        title: "Select your game folder",
        bodyHtml:
          "Switch to the <strong>Play</strong> tab, type your <strong>Player Name</strong>, and click <strong>Browse…</strong> next to <strong>Game Directory</strong> (or let it auto-detect). Confirm the badge shows <code>Verified retail 3.19.26.22 (1649370)</code>.",
      },
      {
        title: "Launch and join a match",
        bodyHtml:
          'Click <strong>PLAY CLIENT</strong>. In-game, press <kbd>F6</kbd> to open the <strong>Server Browser</strong>, press <kbd>`</kbd> for the console (<code>connect ip:port</code>), or open <strong>Custom Game</strong> to play locally.',
      },
    ],
    context: {
      title: "What the launcher manages automatically (updates, staging & backups)",
      bodyHtml: `<p><strong>Staging &amp; Updates:</strong> The launcher stores client/server files, <code>r1xo.ini</code>, and profiles under <code>C:\\ProgramData\\r1xo</code> (or <code>%LOCALAPPDATA%\\r1xo</code> if read-only). Updating from <strong>Releases</strong> keeps your config, profiles, and saved loadouts intact.</p>
      <p><strong>Safe Game-Folder Setup:</strong> On launch, <code>r1xo.exe</code> starts the local backend silently, backs up stock <code>.ini</code> / <code>cacert.pem</code> / <code>version.dll</code> files once as <code>*.orig</code>, and handles local TLS certificates automatically.</p>`,
    },
    links: [
      {
        title: "Launcher, Config & Profiles",
        href: "/docs/launcher",
        description: "Display options, r1xo.ini settings, profiles, and auto-updates.",
      },
      {
        title: "Console, Commands & UI",
        href: "/docs/console",
        description: "Direct connect commands, binds, chat, themes, and localization.",
      },
      {
        title: "Input, HUD & Troubleshooting",
        href: "/docs/input-hud",
        description: "Controller & raw-mouse setup, support log export, and common fixes.",
      },
      {
        title: "Read the FAQ",
        href: "/faq",
        description: "Build requirements, antivirus false positives, and Discord/Steam.",
      },
    ],
  },
  {
    id: "server",
    href: "/install/server",
    tabLabel: "Server Host Quick-Start",
    title: "Server Host Quick-Start",
    pageTitle: "Server Host Quick-Start — Documentation — r1xo",
    pageDescription:
      "Concise setup for hosting a public or private r1xo dedicated server: ports, config, master server listing, and updating.",
    badge: "Hosts",
    summary:
      "Host a dedicated Call of Duty: Online server on Windows or Linux (headless under Wine). Supply your clean game install — no Python or build tools required.",
    quick: [
      { key: "UDP 28962", label: "Default MP game port" },
      { key: "UDP 20810", label: "Master server heartbeat" },
      { key: "host.cmd / ./host.sh", label: "Windows / Linux wrappers" },
      { key: "server/userraw/scripts/", label: "Preserved custom scripts" },
    ],
    options: [
      {
        title: "Via Launcher",
        tag: "Recommended",
        bodyHtml:
          "Open <code>r1xo.exe</code> &rarr; <strong>Releases</strong> &rarr; Download <strong>r1xo Dedicated Server</strong>. Handles one-click updates and automatic in-game Custom Games.",
      },
      {
        title: "Standalone Archive",
        tag: "VPS / Headless",
        bodyHtml:
          'Grab the server zip from the <a href="/download">Download page</a> and extract it to a short path like <code>C:\\Games\\r1xo-server</code> or <code>/opt/r1xo-server</code>.',
      },
    ],
    steps: [
      {
        title: "Open firewall and router ports",
        bodyHtml:
          "Forward your game <strong>UDP</strong> port on your router and OS firewall for public servers, and allow outbound UDP traffic to the master server (<code>master.imaginary.network:20810</code>). Never port-forward the local client backend ports.",
        table: {
          caption: "Dedicated server port reference",
          headers: ["Port / Protocol", "Direction", "Purpose"],
          rows: [
            [
              "<code>UDP 28962</code>",
              "Inbound + Outbound",
              "Default public dedicated server game port (or your custom <code>-Port</code> / <code>net_port</code>).",
            ],
            [
              "<code>UDP 28970</code>",
              "Inbound (optional)",
              "Private/hosted matches started with <code>host.cmd -Mode private</code> or in-game <code>devmap</code> / <code>host</code>.",
            ],
            [
              "<code>UDP 20810</code>",
              "Outbound (+ probe reply)",
              "Master server heartbeat to <code>master.imaginary.network:20810</code>. Master also probes your game UDP port from a second socket.",
            ],
            [
              "<code>TCP 80 / 443</code>",
              "Outbound / HTTP host",
              "Optional FastDL web hosting for custom usermaps and client mods (<code>sv_wwwBaseURL</code>).",
            ],
          ],
        },
      },
      {
        title: "Point the server at your game folder (first run)",
        bodyHtml:
          "Run the wrapper once with <code>-GameDir</code> pointing to your game folder. The path is saved to <code>server\\data\\local.json</code> so later starts need no path flag.",
        code: {
          label: "First Run (Windows & Linux)",
          content: `# Windows (cmd or PowerShell from your r1xo-server folder):
host.cmd -GameDir "C:\\Games\\codol"

# Linux (headless under Wine WoW64, no native Linux binary needed):
./host.sh -GameDir /games/codol`,
        },
      },
      {
        title: "Configure hostname, map rotation, bots, and RCON",
        bodyHtml:
          "Pass flags directly to <code>host.cmd</code> / <code>./host.sh</code>, or edit <code>server.cfg</code> and launch <code>bin\\codoMP_319.exe +exec server.cfg</code>. <strong>Important:</strong> the wrapper defaults <code>-BindIp</code> to <code>127.0.0.1</code>, so pass <code>-BindIp 0.0.0.0</code> (or set <code>net_ip \"0.0.0.0\"</code> in <code>server.cfg</code>) and change the default RCON password before hosting publicly.",
        code: {
          label: "Public Launch & Minimal server.cfg",
          content: `# Windows / Linux wrapper with public bind, custom mode, and RCON password:
host.cmd -BindIp 0.0.0.0 -Map mp_raid -Gametype war -Rcon "change-me"
./host.sh -BindIp 0.0.0.0 -Map mp_raid -Gametype war -Rcon "change-me"

# Or launch directly using server.cfg:
bin\\codoMP_319.exe +exec server.cfg

# Key server.cfg dvars:
set sv_hostname "My r1xo Server"
set sv_motd "Welcome to r1xo!"
set sv_master1 "master.imaginary.network:20810"
set net_ip "0.0.0.0"
set net_port 28962
set sv_maxclients 18
set rcon_password "change-me"
set g_gametype "war"             // war, dm, dom, sd, conf, koth, ctf, hq, sab, dd
set scr_codol_bots 4             // 0..17 bots (18th slot reserved if needed)
set sv_mapRotation "gametype war map mp_nuked map mp_raid map mp_hijacked"
map_rotate`,
        },
        noteHtml:
          "Note: <code>-Mode zm</code> is reserved and not yet shipped. Zombies constant-configstring banks are incomplete.",
      },
      {
        title: "Register on the master server and verify visibility",
        bodyHtml:
          'Dedicated servers heartbeat to <code>master.imaginary.network:20810</code> by default (<code>-NoMaster</code> disables listing; <code>-Master host:port</code> targets another master). The master checks reachability from a second UDP socket — NAT-blocked or <code>127.0.0.1</code>-bound servers stay hidden. Check the <a href="/servers">Live Server Browser</a> or press <kbd>F6</kbd> in-game to confirm your server appears.',
      },
      {
        title: "Stop gracefully, inspect logs, and update cleanly",
        bodyHtml:
          "Stop the server cleanly with <kbd>Ctrl</kbd>+<kbd>C</kbd>, RCON <code>quit</code>, <code>stop.cmd</code> (Windows), or <code>./stop.sh</code> (Linux). Server logs live at <code>server\\data\\home\\mp\\main\\qconsole.log</code> and <code>games_mp.log</code>.",
        noteHtml:
          "<strong>Updating:</strong> If installed via the launcher, update in <strong>Releases &rarr; r1xo Dedicated Server</strong> (or enable <strong>Settings &rarr; Updates &rarr; Server</strong>). Updates automatically preserve <code>data/local.json</code>, <code>server/userraw/</code> scripts, <code>data/state/profiles/</code>, and user-added config files. For standalone zips, keep your <code>data/local.json</code>, <code>userraw/</code>, and custom <code>server.cfg</code>.",
      },
    ],
    links: [
      {
        title: "Dedicated Servers & Admin",
        href: "/docs/servers",
        description: "All launch flags, gametypes, Linux Wine headless mode, RCON, and IW4M-Admin.",
      },
      {
        title: "Mods, Usermaps & FastDL",
        href: "/docs/mods-fastdl",
        description: "Auto-loaded userraw/scripts/, layered mod folders, and HTTP FastDL setup.",
      },
      {
        title: "GSC Scripting Extensions",
        href: "/docs/gsc-scripting",
        description: "Preprocessor macros, ternary lowering, replaceFunc, and custom VM builtins.",
      },
      {
        title: "Master Server & Protocol",
        href: "/docs/master-server",
        description: "Self-hosting local_auth.master, CIDR allow/exclude ACLs, and r1_compat.",
      },
    ],
  },
  {
    id: "linux",
    href: "/install/linux",
    tabLabel: "Linux / Proton",
    title: "Linux / Proton Setup",
    pageTitle: "Linux & Proton Setup — Documentation — r1xo",
    pageDescription:
      "Run the native Linux r1xo launcher with Wine or Steam Proton in three simple steps.",
    badge: "Proton / Wine",
    summary:
      "The native Linux launcher handles client updates, runs the local backend natively with Python 3, detects Wine or Steam Proton automatically, and sets WINEDLLOVERRIDES for you.",
    quick: [
      { key: "Linux x86_64", label: "glibc 2.35+ (GTK3 + WebKit2GTK 4.1)" },
      { key: "Wine / Proton", label: "Auto-detected on launch" },
      { key: "python3", label: "Runs local backend natively" },
      { key: "~/.local/share/r1xo", label: "Default staging folder" },
    ],
    callout: {
      tone: "blue",
      title: "What you need installed",
      bodyHtml:
        'A Linux distro (<code>x86_64</code> or <code>ARM64 / aarch64</code>, <code>glibc 2.35+</code>) with <code>GTK3</code>, <code>WebKit2GTK 4.1</code>, <code>python3</code>, and either <strong>Wine</strong> (<code>wine</code>/<code>wine64</code>) or <strong>Steam Proton</strong> installed, plus your own clean retail game folder.',
    },
    steps: [
      {
        title: "Download and launch r1xo",
        bodyHtml:
          'Download the Linux launcher (<code>x86_64</code> or <code>ARM64</code>) from the <a href="/download">Download page</a>, extract it into its own folder, and run <code>./r1xo</code>. Open the <strong>Releases</strong> tab and click <strong>Download</strong> on <strong>r1xo Client</strong>.',
        code: {
          label: "bash",
          content: `chmod +x r1xo
./r1xo`,
        },
      },
      {
        title: "Select your game folder and play",
        bodyHtml:
          "Switch to the <strong>Play</strong> tab, enter your <strong>Player Name</strong>, and browse to your game folder. Press <strong>PLAY CLIENT</strong> — <code>./r1xo</code> starts the local backend natively via <code>python3</code>, locates Wine or Steam Proton, injects <code>WINEDLLOVERRIDES=\"version=n,b\"</code>, and launches the game.",
      },
      {
        title: "Optional: Override Wine/Proton or launch via Steam / Lutris",
        bodyHtml:
          "If auto-detection picks the wrong Wine or Proton build, pass <code>--wine</code> / <code>--wineprefix</code> (or set <code>R1XO_WINE</code> / <code>WINEPREFIX</code>). Add <code>--cli</code> for headless terminal launches.",
        code: {
          label: "bash",
          content: `./r1xo --game-dir /games/codol --wine /usr/bin/wine --wineprefix ~/.r1xo-wine`,
        },
        noteHtml:
          "<strong>Steam / Lutris alternative:</strong> If you prefer running the Windows <code>r1xo.exe</code> as a Non-Steam Game or in Lutris instead of the native Linux launcher, select <strong>Proton Experimental</strong> or <strong>GE-Proton</strong> and set launch options to <code>WINEDLLOVERRIDES=\"version=n,b\" %command%</code>.",
      },
    ],
    context: {
      title: "Technical details: staging paths and unprivileged ports",
      bodyHtml: `<p><strong>Staging:</strong> The Linux launcher stages client payloads under <code>~/.local/share/r1xo</code> by default (override with <code>--data-dir</code> or <code>XDG_DATA_HOME</code>).</p>
      <p><strong>Loopback ports:</strong> All local backend ports (<code>8443</code>, <code>3075</code>, <code>3074</code>, <code>8000</code>, <code>20810</code>, <code>20812</code>) bind <code>127.0.0.1</code> above 1024 and need no <code>setcap</code> or root privileges. Set <code>backend_start=0</code> in <code>r1xo.ini</code> only if you manage the backend externally.</p>`,
    },
    links: [
      {
        title: "Server Host Quick-Start",
        href: "/install/server",
        description: "Run the dedicated server headless on Linux under Wine WoW64 via ./host.sh.",
      },
      {
        title: "Launcher, Config & Profiles",
        href: "/docs/launcher",
        description: "Staging directories, --wine / --wineprefix flags, and r1xo.ini keys.",
      },
    ],
  },
  {
    id: "source",
    href: "/install/source",
    tabLabel: "Build from Source",
    title: "Build from Source",
    pageTitle: "Build from Source — Documentation — r1xo",
    pageDescription:
      "Developer build commands for the Rust launcher, 32-bit Windows mod DLLs, dedicated server, and verification tests.",
    badge: "Developer",
    summary:
      "Compile the Rust WebView launcher, 32-bit x86 MSVC client DLLs, and MSYS2/Linux 32-bit dedicated server directly from the source repositories.",
    quick: [
      { key: "Rust 1.80+", label: "r1xo launcher (launcher/)" },
      { key: "MSVC Win32", label: "Client mod DLLs (build.bat)" },
      { key: "MSYS2 mingw32", label: "Dedicated server (codoMP_319.exe)" },
    ],
    steps: [
      {
        title: "Build the Rust WebView launcher (r1xo.exe / r1xo)",
        bodyHtml:
          "From <code>r1xo-client</code> with Rust 1.80+ (Edge WebView2 on Windows, GTK3 + WebKit2GTK 4.1 on Linux, WKWebView on macOS):",
        code: {
          label: "PowerShell / bash",
          content: `cargo build --release --manifest-path launcher/Cargo.toml
cargo test --manifest-path launcher/Cargo.toml --all-targets`,
        },
      },
      {
        title: "Build the 32-bit client mod DLLs",
        bodyHtml:
          "From <code>r1xo-client</code> with Visual Studio 2022 (or Build Tools) C++ x86 tools. Output lands in <code>build\\bin\\Win32\\Release\\</code> (<code>r1xo.dll</code>, <code>r1-iips.dll</code>, <code>r1-version.dll</code>):",
        code: {
          label: "cmd",
          content: `build.bat
# Debug build:
build.bat debug
# Generate build\\r1-mod.sln without building:
generate.bat`,
        },
      },
      {
        title: "Build the dedicated server binary",
        bodyHtml:
          "From <code>r1xo-server</code> with MSYS2 at <code>C:\\msys64</code> (mingw32 gcc, NASM, make), build <code>bin\\codoMP_319.exe</code> (or use <code>tools/build_codol_linux.sh</code> on 32-bit Linux):",
        code: {
          label: "PowerShell",
          content: `powershell -ExecutionPolicy Bypass -File tools\\BUILD-CODOL.ps1 -Jobs 8
# Compile check only (zero new warnings):
powershell -ExecutionPolicy Bypass -File tools\\BUILD-CODOL.ps1 -ObjectsOnly
# Debug build with crash minidumps & spec tracker:
powershell -ExecutionPolicy Bypass -File tools\\BUILD-CODOL-DEBUG.ps1`,
        },
      },
      {
        title: "Run source-dev certificates and tests",
        bodyHtml:
          "Generate local TLS certificates only when running the backend outside launcher staging, then run compatibility and backend unit checks:",
        code: {
          label: "PowerShell",
          content: `uv run python tools\\check_compat.py
cd backend
uv run --with cryptography python make_ca.py
uv run --with cryptography python -m unittest discover -s tests -v`,
        },
      },
    ],
    links: [
      {
        title: "Launcher, Config & Profiles",
        href: "/docs/launcher",
        description: "CLI overrides for local staging directories (--staging-dir, --client-dir, --server-dir).",
      },
      {
        title: "Dedicated Servers & Admin",
        href: "/docs/servers",
        description: "Server config, zero-config path resolution, and debug stability tests.",
      },
    ],
  },
];

export const INSTALL_GUIDE_BY_ID: Record<InstallGuide["id"], InstallGuide> = {
  client: INSTALL_GUIDES[0],
  server: INSTALL_GUIDES[1],
  linux: INSTALL_GUIDES[2],
  source: INSTALL_GUIDES[3],
};
