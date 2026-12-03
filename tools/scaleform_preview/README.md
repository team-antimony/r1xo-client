# CoDOL Scaleform UI Preview Workbench

Standalone, zero-dependency Python + HTML5 Canvas workbench for prototyping Call of Duty: Online (`3.19.26.22`) Scaleform UI screens, MW2019 (`ui_theme=6`) layout/palette tweaks, and inspecting real `.gfx` symbols without restarting the game client.

## Features

- **Real Scaleform GFx 4 Binary Parser (`gfx_parser.py`)**: Reads `codo.gfx` and `codoingame.gfx` directly (CFX/GFX headers, `DefineExternalImage2`, `DefineSubImage`, `DefineShape`, `DefineEditText`, `DefineSprite` transform hierarchies, and all `SymbolClass` exports).
- **Optional CoD `.iwi` Texture Decoder (`iwi_decoder.py`)**: Decodes loose `.iwi` (v6/v8/v9/v13/v27 ARGB8888, RGB888, DXT1, DXT3, DXT5) or `.png` UI atlases on demand when `--images-dir` is supplied. Falls back cleanly to labeled vector quads when atlases are not unpacked.
- **Interactive 1920x1080 Canvas Workbench (`static/`)**:
  - Screen presets: **Home (MW2019 Blade)**, **Play — Server Browser**, **Play — Custom Game**, **Armory — Create a Class**, **Room — Advanced Options**, **Weapon Tooltip**, and **Raw `.gfx` Symbol Inspector**.
  - Live theme palette color pickers, layout metric sliders (`alpha`, `headerH`, `footerH`, `bladeX/Y/W`, `rowH`, `rowGap`), `ui_theme=0` vs `6` toggle, 43px Scaleform Design Grid (`F10`), 3D operator silhouette toggle, and hover bounding-box / coordinate inspector.
  - **Export AS3** snippet generator for copying tuned palette and layout constants directly into `ModernTheme.as` / view patches.
- **Live Watch & Build/Deploy**: Polls patched AS3 sources and `.gfx` timestamps automatically (`/api/watch`), and provides a one-click **Build & Deploy `.gfx`** button (`POST /api/build`) that runs `python D:\r1-mod\private\ui319\build_ui.py --deploy`.

## Quick Start

Double-click [START-PREVIEW.cmd](START-PREVIEW.cmd) or run:

```powershell
python D:\r1-mod\tools\scaleform_preview\preview_server.py
```

Then open `http://127.0.0.1:8765` in any browser.

### CLI Options

```powershell
python D:\r1-mod\tools\scaleform_preview\preview_server.py `
  --host 127.0.0.1 `
  --port 8765 `
  --gfx D:\CODOL_v3.19.26.22\ui_319\scaleform\default\codo.gfx `
  --images-dir D:\path\to\unpacked\ui\images
```

- `--host`: Bind address (default: `127.0.0.1`).
- `--port`: HTTP port (default: `8765`).
- `--gfx`: Explicit path to `codo.gfx`. When omitted, auto-discovers `codo.gfx` and `codoingame.gfx` in `D:\CODOL_v3.19.26.22\ui_319\scaleform\default\`.
- `--images-dir`: Optional directory (repeatable) containing loose `.iwi` or `.png` files matching `DefineExternalImage2` filenames (e.g. `codo_I1.iwi` / `codo_I1.png`).

## Verification

Run the automated unit and HTTP endpoint tests:

```powershell
python -m unittest D:\r1-mod\tools\scaleform_preview\test_preview.py -v
```
