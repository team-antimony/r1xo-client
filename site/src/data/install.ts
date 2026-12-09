export interface InstallCallout {
  tone: "blue" | "amber";
  title: string;
  bodyHtml: string;
}

export interface InstallCodeBlock {
  label: string;
  content: string;
}

export interface InstallStep {
  title: string;
  bodyHtml: string;
  code?: InstallCodeBlock;
}

export interface InstallContext {
  title: string;
  bodyHtml: string;
}

export interface InstallTab {
  id: string;
  label: string;
  badge?: string;
  summary: string;
  callout?: InstallCallout;
  steps: InstallStep[];
  context?: InstallContext;
}

export const INSTALL_TABS: InstallTab[] = [
  {
    id: "windows-319",
    label: "Windows (3.19 Retail)",
    badge: "Recommended",
    summary:
      "For the retail 3.19.26.22 game (build 1649370). Runs the stock game directly — no unpacking or administrator rights.",
    callout: {
      tone: "amber",
      title: "Before You Start",
      bodyHtml:
        'Place your own clean <strong>3.19.26.22</strong> game install in a short ASCII path outside Program Files (for example <code>C:\\Games\\codol</code>). There is no bundled game release; grab <a href="/download"><code>r1xo-launcher-89aaa92-windows-x86_64.zip</code></a> (recommended) or the standalone client (<code>r1xo-client-0.5.1.zip</code>).',
    },
    steps: [
      {
        title: "Download and extract r1xo to its own folder",
        bodyHtml:
          'Grab <code>r1xo-launcher-89aaa92-windows-x86_64.zip</code> from the <a href="/download">Download page</a> and extract <code>r1xo.exe</code> to its own folder. Keep it separate from the game folder; the launcher downloads client/server updates and configures your game directory automatically.',
      },
      {
        title: "Prepare the local certificate (only if needed)",
        bodyHtml:
          "If your download does not already include a <code>pki\\</code> folder, run these commands once from <code>backend\\</code>. Skip this step if <code>ca.pem</code> and <code>server.pem</code> already exist.",
        code: {
          label: "PowerShell",
          content: `cd backend
uv run --with cryptography python make_ca.py
uv run python make_publisher319.py`,
        },
      },
      {
        title: "Run r1xo.exe and point it at your 3.19 game folder",
        bodyHtml:
          "Double-click <code>r1xo.exe</code> to open the launcher window and set your player name and 3.19 game folder (<code>game_dir</code>), or edit the generated <code>r1xo.ini</code> directly:",
        code: {
          label: "r1xo.ini (minimal)",
          content: `[r1xo]
player_name=YourName
game_dir=C:\\Games\\codol
text_english=1
game_skip_intro=1`,
        },
      },
      {
        title: "Launch and play",
        bodyHtml:
          "Press Launch (or run <code>r1xo.exe</code> from a terminal). Open the server browser with <kbd>F6</kbd>, the console with <kbd>`</kbd>, or start a Custom Game room in-game — with <code>game_server=auto</code> (default), r1xo starts a local match server automatically.",
        code: {
          label: "In-Game Console",
          content: `connect <ip>[:port] [password]
# or start a local cheats-enabled match:
devmap mp_seatown war`,
        },
      },
    ],
  },
  {
    id: "dedicated-server",
    label: "Dedicated Server",
    badge: "Server",
    summary:
      "Host a dedicated server for 3.19.26.22 on Windows or Linux (under Wine). Point it at your 3.19 game install; no Python or build tools required.",
    callout: {
      tone: "blue",
      title: "Server archive and requirements",
      bodyHtml:
        'Download <code>r1xo-server-0.5.1.zip</code> from the <a href="/download">Download page</a> (or install it directly from the r1xo Launcher). It ships <code>codoMP_319.exe</code>, configs, clean-room scripts, and <code>userraw\\scripts\\</code>. Source code and build notes live in the <a href="https://github.com/team-antimony/r1xo-server" target="_blank" rel="noopener">r1xo-server repository &#8599;</a>.',
    },
    steps: [
      {
        title: "Extract the server package",
        bodyHtml:
          "Unzip <code>r1xo-server-0.5.1.zip</code> to a short ASCII path outside Program Files (for example <code>C:\\Games\\r1xo-server</code>). To let in-game Custom Games start it automatically, extract it into the same folder as the client so <code>server\\</code> sits beside <code>client\\</code> and <code>backend\\</code>.",
      },
      {
        title: "Point it at your 3.19 install (Windows)",
        bodyHtml:
          "Run <code>host.cmd</code> with your retail 3.19.26.22 game folder on first start; the path is saved to <code>server\\data\\local.json</code> so later launches need no arguments.",
        code: {
          label: "cmd",
          content: `host.cmd -GameDir "C:\\Games\\codol"`,
        },
      },
      {
        title: "Start hosting (Windows)",
        bodyHtml:
          "Defaults: multiplayer, <code>war</code> on <code>mp_nuked</code>, UDP <code>28962</code>, listed on the default master (<code>master.imaginary.network:20810</code>). Note: <code>-Mode zm</code> is reserved and not yet shipped.",
        code: {
          label: "cmd",
          content: `host.cmd                              :: multiplayer, UDP 28962
host.cmd -Map mp_raid -Gametype dm    :: pick the map and mode
host.cmd -Mode private                :: private match with cheats, UDP 28970
host.cmd -BindIp 0.0.0.0 -NoMaster    :: all interfaces, not listed
host.cmd -DryRun                      :: print the command line only`,
        },
      },
      {
        title: "Host on Linux with Wine (headless)",
        bodyHtml:
          "The shipped POSIX launcher runs <code>bin/codoMP_319.exe</code> under Wine (WoW64) with <code>CODOL_HEADLESS=1</code> automatically, mapping paths to Wine's <code>Z:</code> drive with no console window.",
        code: {
          label: "bash",
          content: `./start-server.sh -GameDir /games/CODOL_3.19.26.22
# Optional flags: -Map mp_raid -Gametype dm -BindIp 0.0.0.0 -Rcon "change-me"`,
        },
      },
      {
        title: "Join, stop, and read logs",
        bodyHtml:
          "Listed servers appear in the in-game browser (<kbd>F6</kbd>); join directly with <code>cx_match &lt;ip&gt; 28962</code>. Stop with <code>stop.cmd</code> (Windows) or <code>./stop.sh</code> (Linux). Logs live at <code>server\\data\\home\\&lt;mode&gt;\\main\\qconsole.log</code>.",
      },
    ],
  },
  {
    id: "linux-proton",
    label: "Linux / Proton",
    badge: "Proton / Wine",
    summary:
      "Runs through Steam Proton, Lutris, or Wine with no UAC prompts or extra Windows runtimes.",
    callout: {
      tone: "blue",
      title: "Native Linux Backend",
      bodyHtml:
        "Running the Python backend natively on Linux is faster and avoids setting up Python inside your Wine prefix. Set <code>backend_start=0</code> in <code>r1xo.ini</code> so the launcher connects to your host backend.",
    },
    steps: [
      {
        title: "Add r1xo.exe to Steam or Lutris",
        bodyHtml:
          "Add <code>r1xo.exe</code> as a Non-Steam Game using Proton (or point Lutris at it). Keep both the r1xo folder and the 3.19 install on a cleanly cased path.",
      },
      {
        title: "Start the 3.19 backend natively on Linux",
        bodyHtml:
          "All 3.19 backend ports (<code>8443</code>, <code>3075</code>, <code>3074</code>, <code>8000</code>, <code>20810</code>, <code>20812</code>) are unprivileged — no <code>setcap</code> or root required:",
        code: {
          label: "bash",
          content: `cd backend
uv run --with cryptography python -m local_auth.server \\
  --player YourName \\
  --port 8443 --lobby-port 3075 --discovery-port 3074 --stun-port 8000 \\
  --certificate ../build/pki319/pki/server.pem \\
  --database ../build/profiles319.sqlite3`,
        },
      },
      {
        title: "Point r1xo.ini at the host backend",
        bodyHtml:
          "Tell the launcher not to spawn or stop a Wine-side Python process:",
        code: {
          label: "r1xo.ini",
          content: `[r1xo]
backend_start=0`,
        },
      },
    ],
  },
  {
    id: "build-source",
    label: "Build from Source",
    badge: "Developer",
    summary:
      "32-bit x86 Windows client built with MSVC (Visual Studio 2022 or Build Tools with C++ x86) and bundled Premake 5; server built with MSYS2 mingw32.",
    steps: [
      {
        title: "Build client Release or Debug binaries",
        bodyHtml:
          "From <code>r1xo-client</code>, output lands in <code>build\\bin\\Win32\\Release\\</code> (<code>r1xo.exe</code>, <code>r1xo.dll</code>, <code>r1-iips.dll</code>, <code>r1-version.dll</code>).",
        code: {
          label: "cmd",
          content: `build.bat
# Debug build:
build.bat debug
# Generate build\\r1-mod.sln for Visual Studio only:
generate.bat`,
        },
      },
      {
        title: "Build the dedicated server binary",
        bodyHtml:
          "From <code>r1xo-server</code> with MSYS2 at <code>C:\\msys64</code> (mingw32 gcc, NASM, make), compile <code>bin\\codoMP_319.exe</code>:",
        code: {
          label: "PowerShell",
          content: `powershell -ExecutionPolicy Bypass -File tools\\BUILD-CODOL.ps1 -Jobs 8
# Compile check only:
powershell -ExecutionPolicy Bypass -File tools\\BUILD-CODOL.ps1 -ObjectsOnly`,
        },
      },
      {
        title: "Run verification tests",
        bodyHtml:
          "Check the protocol compatibility number and run the backend unit tests before committing:",
        code: {
          label: "PowerShell",
          content: `uv run python tools\\check_compat.py
cd backend
uv run --with cryptography python -m unittest discover -s tests -v`,
        },
      },
    ],
  },
];
