# CoDOL Scaleform UI Preview Workbench

Standalone, zero-dependency Python + HTML5 Canvas workbench for prototyping Call of Duty: Online (`3.19.26.22`) Scaleform UI screens, MW2019 (`ui_theme=6`) layout/palette tweaks, and rendering the real `.gfx` symbol tree without restarting the game client.

## Preview

![Scaleform Workbench: outliner, rendered lobby scene and contextual inspector](docs/images/workbench.png)

Every loaded menu/HUD session preset, captured from the live canvas. These are
retail `.gfx` scenes without loose atlas files, so unresolved bitmaps appear as
amber placeholders; supply extracted textures with `--images-dir` for full art.

![Menu and HUD session frameshow](docs/images/menu-frames.gif)

![Bake review dialog with output and deploy paths](docs/images/bake-review.png)

## Features

- **Real Scaleform GFx 4 Binary Parser (`gfx_parser.py`)**: Reads `codo.gfx` and `codoingame.gfx` directly (CFX/GFX headers, compressed/uncompressed bodies) and extracts:
  - `DefineShape` 1–4 vector geometry: solid/linear/radial/focal/bitmap fills, line styles, straight/curve records, fill winding rules.
  - `DefineSprite` timelines: every frame, frame labels, display-list placement/removal, masks (`clipDepth`).
  - `PlaceObject2/3` transforms, color transforms, names and visibility.
  - `DefineEditText` bounds, font size, color/alpha, alignment, `varName` bindings and layout flags.
  - `DefineFont2/3` embedded glyph outlines, code tables, advances, ascent/descent/leading.
  - HTML text markup (`<p align>`, `<font size color face letterSpacing>`, `<b>`) into per-paragraph runs.
  - `DefineSubImage` / `DefineExternalImage2` atlas references (GFx sub-images store the low 16 bits of the 32-bit image id).
  - `SymbolClass` exports, `DefineScalingGrid`, `DefineMorphShape`, root timeline/background color.
- **Retail + modified A/B variants**: every movie lists all candidates found in `$R1_GAME_DIR`, `$R1_PRIVATE_UI319/out`, and `build/atlas319_data`; the scene toolbar switches between them.
- **Optional CoD texture decoding (`iwi_decoder.py`, `tga_decoder.py`)**: loose `.iwi` (v6/v8/v9/v13/v27 ARGB8888, RGB888, DXT1/3/5), `.png`, or `.tga` atlases. Missing atlases render as labelled amber quads and are reported by `/api/atlases`.
- **Real `.gfx` Scene mode**: draws the actual menu/HUD symbol tree with shape paths, bitmap fills, text, color transforms, animated sprite timelines (frame scrubber + play/pause), `clipDepth` masks evaluated in parent space, and `DefineScalingGrid` 9-slice stretching for scaled instances. Supports both 1920×1080 `codo.gfx` and 1280×960 `codoingame.gfx` stages, auto-fitting to content bounds.
- **Menu/HUD editor shell**:
  - Symbol browser plus a real timeline **outliner** with per-node depth paths, filtering and canvas selection sync.
  - **Session presets** jump across both movies: Home, Lobby, Match select, Room options, Create a class, Shell, Store, Career, Options, Chat, and HUD Spy/DMZ/ZA, Pause, Scoreboard, HUD message.
  - Click any drawn node to inspect id/type/depth path/transform/`varName`/text/atlas; drag nodes in **Edit** mode, drag a corner handle to scale, wheel-zoom around the cursor, middle/Alt/Space pan, `F` fit.
  - Non-destructive per-node X/Y/scale/alpha/text overrides, hide, duplicate copies and atlas file/rect overrides, with undo/redo (`Ctrl+Z`/`Ctrl+Y`), keyboard nudge, persisted in `localStorage`.
  - Optional **Snap 1 px** / **Snap 43 grid** movement, arrow-key nudge (`Shift` = 10 px).
  - **Save/Load layout** projects under `work/hud_layouts/` (or `PRIVATE_UI319/hud_layouts/` when that folder exists), and **Bake modified .gfx** with a confirm summary before writing.
  - Runtime **Textures…** scan: point the server at loose `.iwi`/`.png`/`.tga` folders without restarting.
  - `varName` binding inventory (`/api/bindings`) to audit dvar/AS3-bound text fields before rebuilding menus.
- **Declarative menu sessions** (`sessions/*.json`): click-through simulations of a retail menu and its submenus, with server-held state, conditional hotspots, host/guest gating, tab and option mutations, ban toggles, and a committed-event transcript. Ships with `frontend_room_options` (Lobby → CreateRoomOptionsView → Match / Weapon Bans / Item Bans) and `in_game_pause` (pause → Options / Video / Leave Game / Back to Lobby, with real slider and record-button paths). Every node, label and action carries provenance; AVM2-built controls are simulated and marked as inference.
- **Mock menu session + theme editor** (original feature set): screen presets (Home, Server Browser, Custom Game, Armory, Advanced Options, Weapon Tooltip), live palette/layout sliders, `ui_theme=0` vs `6`, 43px grid, bounds overlay, Export AS3, and Build & Deploy via the private toolchain.

## Quick Start

Double-click [START-PREVIEW.cmd](START-PREVIEW.cmd) or run:

```powershell
python tools/scaleform_preview/preview_server.py
```

Then open `http://127.0.0.1:8765` in any browser. The workbench opens in Scene
mode on `gameLobbyView`; pick a movie/variant, search or pick a symbol in the top
bar or left browser, or use a session preset.

### Editor workflow and shortcuts

1. Pick a movie/variant and a view/HUD symbol in the left **Symbols** list (or a session preset).
2. Find the element in **Outliner**, or click it on the canvas.
3. Switch to **Edit** and drag to move, or drag a corner handle to scale. Numeric fields stay in sync.
4. Use the inspector actions for duplicate/hide/reset/text/atlas, then undo/redo as needed.
5. **Save** stores the current overrides, atlas map and camera; **Bake** shows the patch plan and writes only after confirmation.

| Key | Action |
|---|---|
| `V` | Inspect mode |
| `E` | Toggle Inspect/Edit |
| `D` | Duplicate selected node |
| `H` | Hide/unhide selected node |
| `Delete` | Remove selected placement |
| `Arrow` / `Shift+Arrow` | Nudge 1 px / 10 px |
| `F` | Fit content |
| `Space` + drag | Pan |
| `Wheel` | Zoom at cursor |
| `Ctrl+Z` / `Ctrl+Y` | Undo / redo |
| `Esc` | Close atlas drawer, then clear selection |

### Menu session simulation

A session is a JSON screen graph in `sessions/` (see `frontend_room_options.json` and `in_game_pause.json`). Each node names a retail movie symbol and carries:
- `widgets` — session-drawn controls with a rect normalized to the symbol's `contentBounds`, a label (localization key or text), optional `when`/`enabledWhen`/`activeWhen` conditions, and actions;
- `hotspots` — a real node path (`"0.284.1"`) whose rendered sub-tree becomes the clickable rect; and
- `textBindings` — a real text path bound to a state key, so the retail counter (`0.1.14.1`) shows the simulated value.

Actions are declarative: `goto`, `back`, `exit`, `set`, `toggle`, `cycle`, `toggleItem`, `banAll`, `unbanAll`, `commit`. A `commit` appends `{event, data}` to the transcript, so a walkthrough shows exactly what the game would send (for example `change_room_options`, `quit_game`, `gamemoments_record`). Conditions use `{key, eq|ne|in|contains|truthy}` or `all`/`any`/`not`. State lives on the server per session id, so the scripted assertions and the browser drive the same machine.

1. Start the workbench, pick a session in **Simulations**, choose Host/Guest, and press **Start**.
2. Click the highlighted controls on the canvas: real `.gfx` nodes get a dashed outline, simulated AS3 controls are drawn as panels/rows.
3. The right dock shows the stack, state, and committed events; **Back**/**Reset** replay a branch without reloading the client.
4. `node --check static/app.js` and `python -m unittest tools.scaleform_preview.test_preview` cover both graphs, every node's symbol rendering, every hotspot/text-binding path, and full walkthroughs including quit confirmation and MCP measurement (42 tests).

Unknown AS3-built geometry is intentionally not guessed: rects are a simulation layout marked `INFERENCE` in the session's `provenance`, while real node paths and localization keys are evidence-backed.

### CLI Options

```powershell
python tools/scaleform_preview/preview_server.py `
  --host 127.0.0.1 `
  --port 8765 `
  --gfx "$env:R1_GAME_DIR\ui_319\scaleform\default\codo.gfx" `
  --images-dir D:\path\to\unpacked\ui\images
```

- `--host`: Bind address (default: `127.0.0.1`).
- `--port`: HTTP port (default: `8765`).
- `--gfx`: Explicit path to `codo.gfx`; it becomes the first (default) `codo` variant.
- `--images-dir`: Optional directory (repeatable) containing loose `.iwi`, `.png`, or `.tga` files matching `DefineExternalImage2` filenames (e.g. `codo_I66.iwi` / `codo_I66.png`). `$R1_UI_IMAGES` is also read (`;`-separated on Windows).

`R1_GAME_DIR` sets the game installation used for auto-discovery (default `D:\CODOL_v3.19.26.22`). `R1_PRIVATE_UI319` points at the private patched-AS3/build folder; its `out/scaleform/default/*.gfx` builds appear as **modified** variants next to the **retail** ones.

## MCP server (theme automation)

`mcp_server.py` exposes the workbench over stdio JSON-RPC so an agent can move
elements, verify the result numerically, and capture a screenshot without
touching the browser UI. Start the previewer first, then mount it:

```powershell
o2ctl mcp mount scaleform --cwd D:\r1xo-dev\src\r1xo-client\tools\scaleform_preview -- python mcp_server.py --base-url http://127.0.0.1:8765
```

| Tool | Use |
|---|---|
| `measure` | World rects for every display-list path after `overrides` (`dx/dy/scale/hidden/duplicate`), in symbol-local units |
| `get_scene`, `list_symbols`, `preview_info` | Inspect the loaded movies and one symbol's scene graph |
| `save_layout`, `get_layout`, `list_layouts`, `delete_layout` | Persist the exact overrides a theme edit applies |
| `bake` | Dry-run or write a modified `.gfx` (same override math as `measure`) |
| `screenshot` | Capture `/?layout=<name>`, a base symbol, or a mock screen (`screen` + `theme_name`) headlessly with Edge/Chrome; returns path, bytes and SHA-256 |
| `list_themes`, `get_theme` | Read the `themes/*.json` presets used by mock-screen captures |
| `theme_state`, `apply_theme`, `build` | Read/write the patched-AS3 palette/layout and run the private toolchain |
| `list_sessions`, `start_session`, `step_session`, `session_back`, `session_reset`, `session_state`, `end_session` | Drive the menu simulations from a script |

The workbench also accepts `?layout=<name>`, `?movie=<key>`, `?variant=<n>` and
`?symbol=<name>` so a headless capture reproduces a saved project exactly.
`measure` and `bake` share `gfx_patch.apply_override`, so a position assertion
describes what the baked movie will do, not a separate preview-only model.

### Theme presets

`themes/*.json` hold the mock-theme layout/palette/typography values as a
reviewable preset. `?theme=<name>` applies one on load, and the MCP `screenshot`
tool takes `--screen home --theme-name mw2019`:

```powershell
mcp__scaleform_screenshot --screen home --theme-name mw2019 --path work/theme-home.png
```

`GET /api/themes` lists presets and `GET /api/theme?name=<name>` returns one
(`values` is the cfg object written by `apply_theme`). `themes/mw2019.json` is
the current pass: blade on the 43px grid (`x=86`, `y=129`, row stride `86` =
`rowH 72 + gap 14`), rows widened to 480, title 32 / labels 20. Apply it to the
patched AS3 with the `apply_theme` tool once `R1_PRIVATE_UI319` is present.

## HUD ports and modifications

The HUD is `codoingame.gfx` (the frontend is `codo.gfx`). The client reads loose Scaleform files before the zones:

1. `<mods_dir>\<client_mod>\ui\scaleform\default\codoingame.gfx`
2. `<dll dir>\ui_319\scaleform\default\codoingame.gfx`
3. the cooked `ui_mp.ff` rawfile

So a patched `codoingame.gfx` is deployed by dropping it in a client mod's `ui\` (with `client_mod=<name>` in `r1xo.ini` or `cx_clientmod <name>`) or next to `r1xo.dll` in `ui_319\`. The same applies to `codo.gfx`.

Workflow:

1. Run the previewer with `--images-dir` pointing at extracted HUD atlases.
2. Pick `codoingame.gfx` and a HUD symbol (`hudSpy`, `hudDMZ`, `hudZombieArena`, `GamblerHUD`, pause menus, …).
3. Select a node and set ΔX/ΔY/Scale/Alpha; text nodes accept a text override; **Hide node** removes the placement; **Duplicate node** inserts a copy (Dup ΔX/ΔY/scale/alpha). Overrides are non-destructive and saved in `localStorage`.
4. **Copy patch JSON** exports the layout; **Bake modified .gfx** writes a patched movie to `<repo>\work\gfx_out\<movie>.gfx` and prints the deploy paths.
5. Copy the baked file into the client mod or `ui_319` path above and restart the UI (`cx_clientmod`, or restart for `ui_319`).

The baker handles `PlaceObject2` and `PlaceObject3`: translation/scale matrices, alpha (CXFORMWITHALPHA), `DefineEditText` initial text, placement removal, placement insertion/duplication, external image file-name remaps, and `DefineSubImage` atlas-rect remaps. Inserted copies get a fresh top depth in the owning sprite and are emitted before frame 0's first `ShowFrame`. Atlas remaps are exposed in the inspector (file + `x1/y1/x2/y2` rect) and are also accepted by the API/CLI:

```json
{
  "symbol": "hudSpy",
  "overrides": { "0.12": { "dx": 8, "dy": -4, "alpha": 0.8 } },
  "atlas": {
    "external": { "589826": "codoingame_swap.tga" },
    "subImages": { "44": [822, 866, 950, 994] }
  }
}
```

CLI equivalent:

```powershell
python tools/scaleform_preview/gfx_patch.py `
  --gfx "$env:R1_GAME_DIR\ui_319\scaleform\default\codoingame.gfx" `
  --layout hud_layout.json `
  --out build\codoingame.gfx
```

Limits of the baker: inserted duplicates reuse an existing character and are placed in frame 0 (they persist into later frames unless the source timeline removes them). It does not author brand-new symbols or edit `DefineShape`/atlas pixels. Text overrides bake the `DefineEditText` initial string, so AS3/dvar-driven values will overwrite them at runtime. Alpha is baked as a `CXFORMWITHALPHA` multiplier. `ui_enable_hudkit` / `ui_hudkitreplacemenu` are game-side HUD-kit switches; the previewer only renders what the selected movie contains.



- `GET /api/sessions`, `GET /api/session?name=` – session index and one graph (validated at load).
- `POST /api/session/start`, `/step`, `/state`, `/back`, `/reset`, `/end` – instance lifecycle; `step` takes `{id, hotspot}`.
- `GET /api/info` – loaded movies, stage, counts, variant paths/labels, atlas index size.
- `GET /api/symbols?movie=&variant=&q=` – exported symbols with type/child/frame counts.
- `GET /api/scene?movie=&variant=&symbol=&depth=&budget=` – renderable scene graph (`root`, `nodes`, `images`, `subImages`, `contentBounds`, timeline frames).
- `GET /api/sprite?...` – legacy single-symbol inspector tree.
- `GET /api/atlases?movie=&variant=` – every referenced external image and whether a loose texture was found.
- `GET /api/bindings?movie=&variant=&q=` – `DefineEditText` `varName` binding inventory.
- `GET /api/image?name=` – decoded PNG for a loose atlas (`.iwi`/`.png`/`.tga`).
- `GET /api/assets`, `POST /api/assets/scan` – list/index loose textures, or add/remove texture folders at runtime (`{"dirs":["D:\ui_images"]}`).
- `GET/POST/DELETE /api/layouts[/<name>]` – saved editor projects.
- `POST /api/bake` – dry-run (`dryRun:true`) or write a patched `.gfx` from the current overrides/atlas.
- `GET /api/theme-state`, `POST /api/apply-theme`, `POST /api/reload`, `POST /api/build` – existing AS3 live-sync/build flow.

## Known limits (best effort)

- Scaleform executes the embedded AVM2 bytecode (`DoABC`). This workbench does **not** run AS3; AS3-built document classes (`MenuMain`, `MenuInGame`) have an empty root timeline, and interactions are approximated by rendering the exported library views and compositing them manually. The scene view shows an explicit notice for document classes.
- **Text**: embedded `DefineFont2/3` outlines are rendered as vector paths using Flash advance/ascent metrics and the field's HTML runs (per-run size, color, face, letter spacing, alignment, wrapping). Fields without embedded glyphs fall back to system fonts (`Arial`, `Agency FB`, `FZLanTingHei`, `Microsoft YaHei`).
- Nine-slice regions use the placement's own scale; ancestor-scaled 9-slice sprites are stretched uniformly. Morph shapes render as bounds; filters/blend modes are recorded but not composited.
- Atlases must be extracted from fastfiles by the user (pass `--images-dir` or `R1_UI_IMAGES`). Without them the layout, vector shapes, text and masks still render, with amber placeholders for bitmaps.

## Verification

`theme_verify.py` checks a live `cx_uitree` capture against the patched AS3 theme state: image gate, completeness,
viewport/client size, `ui_theme`, rendered text fields, footer band, blade row bounds/stride and switch pill ranges.
Run `python tools/scaleform_preview/theme_verify.py <ui-tree.json> --theme 6`; it exits non-zero on any failed
check. The workbench cannot see AS3 `graphics` fill colours, so colour/occlusion checks stay visual.

Run the automated unit and HTTP endpoint tests:

```powershell
python -m unittest tools.scaleform_preview.test_preview -v
```

## Private toolchain

The AS3 sources and `.gfx` patcher are game-derived and are not part of this
repository. Read-only inspection works with the retail `.gfx`; the live watch,
**Export AS3** and **Build & Deploy** features need that private folder:

```powershell
$env:R1_PRIVATE_UI319 = 'D:\path\to\private\ui319'
python tools/scaleform_preview/preview_server.py
```

`R1_PRIVATE_UI319` defaults to `<repo>\private\ui319`.
