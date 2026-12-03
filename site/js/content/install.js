/**
 * Install guide content, verified against src/launcher/main.c and backend/README.md.
 * Direct steps up front; collapsible "Under the hood" context for readers who want the full picture.
 */

export const INSTALL_TABS = [
  {
    id: "windows-319",
    label: "Windows (3.19 Retail)",
    badge: "Recommended",
    summary:
      "Targets a clean Call of Duty: Online 3.19.26.22 (build 1649370) installation. Boots the stock retail executable directly — no unpacking or administrator rights required.",
    callout: {
      tone: "amber",
      title: "Before You Start",
      body: "Place your own 3.19.26.22 install in a short ASCII path outside Program Files (e.g. <code>C:\\Games\\codol</code>). You need Python 3 and <code>uv</code> installed for the local Demonware backend unless you are using a bundled portable release."
    },
    steps: [
      {
        title: "Extract r1xo to its own folder",
        body: "Keep <code>r1xo.exe</code>, <code>r1xo.dll</code>, <code>r1-iips.dll</code>, <code>r1-version.dll</code>, and <code>backend\\</code> in their own directory — do not dump them into the game folder. The launcher installs <code>r1-version.dll</code> as <code>&lt;game&gt;\\version.dll</code> (and <code>&lt;game&gt;\\IIPS\\version.dll</code>) and loads the mod DLLs from the launcher folder — no process injection, no staged copies. Any pre-existing <code>version.dll</code> is backed up to <code>*.orig</code> with SHA-256 verification."
      },
      {
        title: "Generate the local CA certificate (first time only)",
        body: "If your release does not already include a generated <code>pki\\</code> directory, create the local HTTPS certificate once from <code>backend\\</code>. Skip this step if you already have <code>ca.pem</code> / <code>server.pem</code>.",
        code: {
          label: "PowerShell",
          content: `cd backend
uv run --with cryptography python make_ca.py
uv run python make_publisher319.py`
        }
      },
      {
        title: "Run r1xo.exe and point it at your 3.19 folder",
        body: "Double-click <code>r1xo.exe</code> to open the launcher window and set your player name and 3.19 game folder (<code>game_dir_319</code>). Or edit the generated <code>r1-mod.ini</code> directly:",
        code: {
          label: "r1-mod.ini (minimal)",
          content: `[r1-mod]
name=YourName
game_dir_319=C:\\Games\\codol
english=1
skip_intro=1`
        }
      },
      {
        title: "Launch and play",
        body: "Press Launch (or run <code>r1xo.exe</code> from a terminal). Open the server browser with <kbd>F6</kbd>, the console with <kbd>`</kbd>, or start a Custom Game room in-game — with <code>game_server_319=auto</code> (default), r1xo spins up a local match server automatically.",
        code: {
          label: "In-Game Console",
          content: `connect <ip>[:port] [password]
# or start a local cheats-enabled match:
devmap mp_seatown war`
        }
      }
    ],
    context: {
      title: "Under the hood: what the launcher changes on launch",
      body: `<p>On launch, <code>r1xo.exe</code> updates four files inside <code>game_dir_319</code> so the retail client talks to loopback instead of Tencent's shut-down servers: <code>dwauth.ini</code> (<code>127.0.0.1</code> ports <code>3075</code> / <code>8443</code>), <code>stun.ini</code> (<code>127.0.0.1</code>), <code>iips.ini</code> (<code>enable_iips=1</code>), and <code>cacert.pem</code> (appending your local CA). Every stock file is backed up once as <code>.orig</code>.</p>
      <p>Nothing is added to the Windows certificate store, registry, hosts file, or system services. <code>r1-version.dll</code> forwards all 16 <code>VERSION.dll</code> exports to the system module and loads <code>r1-iips.dll</code> + <code>r1xo.dll</code> in-process before the packer entry point runs, so <code>r1xo.dll</code> arms the TerSafe bypass in memory while <code>TerSafe.dll</code> stays stock on disk.</p>
      <p><strong>Legacy 3.3.3.3 QA note:</strong> <code>r1xo.exe</code> targets 3.19.26.22. <code>r1xo.dll</code> still retains build detection for unpacked 3.3.3.3 QA clients when injected manually (see <code>docs/CLIENT.md</code>).</p>`
    }
  },
  {
    id: "linux-proton",
    label: "Linux / Proton",
    badge: "Wine-Friendly",
    summary:
      "Plain Win32/GDI launcher with no UAC prompts or heavy dependencies. Runs under Steam Proton, Lutris, or vanilla Wine.",
    callout: {
      tone: "blue",
      title: "Native Linux Backend",
      body: "Running the Python backend natively on Linux is faster and avoids setting up Python inside your Wine prefix. Set <code>start_backend=0</code> in <code>r1-mod.ini</code> so the launcher connects to your host backend."
    },
    steps: [
      {
        title: "Add r1xo.exe to Steam or Lutris",
        body: "Add <code>r1xo.exe</code> as a Non-Steam Game using Proton (or point Lutris at it). Keep both the r1xo folder and the 3.19 install on a cleanly cased path."
      },
      {
        title: "Start the 3.19 backend natively on Linux",
        body: "All 3.19 backend ports (<code>8443</code>, <code>3075</code>, <code>3074</code>, <code>8000</code>, <code>20810</code>, <code>20812</code>) are unprivileged — no <code>setcap</code> or root needed:",
        code: {
          label: "bash",
          content: `cd backend
uv run --with cryptography python -m local_auth.server \\
  --player YourName \\
  --port 8443 --lobby-port 3075 --discovery-port 3074 --stun-port 8000 \\
  --certificate ../build/pki319/pki/server.pem \\
  --database ../build/profiles319.sqlite3`
        }
      },
      {
        title: "Point r1-mod.ini at the host backend",
        body: "Tell the launcher not to spawn or kill a Wine-side Python process:",
        code: {
          label: "r1-mod.ini",
          content: `[r1-mod]
start_backend=0`
        }
      }
    ],
    context: {
      title: "Under the hood: Wine / Proton behavior",
      body: `<p>The launcher detects Wine via <code>ntdll!wine_get_version</code> and logs the version at startup. Because the launcher GUI uses standard <code>user32</code> / <code>comctl32</code> / <code>comdlg32</code> controls and <code>r1-iips.dll</code> removes elevation requirements, both the launcher and game start cleanly without Wine administrator workarounds.</p>`
    }
  },
  {
    id: "build-source",
    label: "Build from Source",
    badge: "MSVC Win32",
    summary:
      "32-bit x86 Windows target built with MSVC (Visual Studio 2022 or Build Tools with C++ x86) and bundled Premake 5.",
    steps: [
      {
        title: "Build Release or Debug binaries",
        body: "Output lands in <code>build\\bin\\Win32\\Release\\</code> (<code>r1xo.exe</code>, <code>r1xo.dll</code>, <code>r1-iips.dll</code>).",
        code: {
          label: "cmd",
          content: `build.bat
# Debug build:
build.bat debug
# Generate build\\r1-mod.sln for Visual Studio only:
generate.bat`
        }
      },
      {
        title: "Run from build output or deploy",
        body: "The launcher installs <code>r1-version.dll</code> as the game's <code>version.dll</code> and loads the mod DLLs in place, so <code>build\\bin\\Win32\\Release\\r1xo.exe</code> runs without locking a rebuild. If you keep a launcher inside your game folder, deploy with:",
        code: {
          label: "cmd",
          content: `build.bat deploy
# Or target a specific directory:
build.bat deploy "C:\\Games\\codol"`
        }
      },
      {
        title: "Run verification tests",
        body: "Check the protocol compatibility number and run the backend unit tests before committing:",
        code: {
          label: "PowerShell",
          content: `uv run python tools\\check_compat.py
cd backend
uv run --with cryptography python -m unittest discover -s tests -v`
        }
      }
    ],
    context: {
      title: "Under the hood: why Win32 x86 and staged DLLs",
      body: `<p>Call of Duty: Online is a 32-bit x86 MSVC binary, so the client DLL, IIPS shim, and launcher all compile as <code>Win32</code> with the static CRT. Staging copies of <code>r1xo.dll</code> and <code>r1-iips.dll</code> per launch means a running game holds only its staged copy — <code>build.bat</code> can rebuild while the game is open, and old run folders are pruned automatically on the next launch.</p>`
    }
  }
];
