# r1xo Official Brand & Color Palette Kit

Version `1.0.0` — Canonical visual identity for **r1xo** (*Call of Duty: Online* 3.19.26.22 client, launcher, dedicated server, and web hub).

Single source of truth for machine-readable tokens:
- JSON tokens: [palette.json](palette.json)
- Standalone CSS kit: [palette.css](palette.css)
- Native C/C++ header: [../../src/common/brand_palette.h](../../src/common/brand_palette.h)
- Asset generator: [generate_assets.py](generate_assets.py)
- Launcher default theme: [../../launcher/themes/default.toml](../../launcher/themes/default.toml)
- Web hub tokens: `r1xo-hub/site/css/tokens.css`

---

## 1. Name & Casing

| Context | Form | Notes |
|---|---|---|
| Prose, docs, titles, binaries, logs, config | **`r1xo`** | Lowercase (`r1xo.exe`, `r1xo.dll`, `r1xo.ini`, `r1xo launcher`) |
| Wordmark, monogram, icons, banners | **`R1XO`** | Uppercase geometric display; `1` carries the product accent color |
| Full title | **`r1xo - Call of Duty Online`** | Matches `BRAND_GAME_TITLE_W` in `src/common/brand.h` |

Do not invent alternate spellings (`R1xO`, `r1-xo`, `R1-XO`) in user-facing UI or copy. Legacy `r1-mod` / `R1MOD_*` / `r1_*` identifiers remain strictly for wire and migration compatibility.

---

## 2. Marks & Product Color Coding

The mark follows the clean, flat IW4x geometric system: matte charcoal canvas (`#222226`), ultra-bold `Arial Black` glyphs with pure white `R`, `X`, `O` (`#ffffff`), and the `1` colored by product role. Zero outlines, drop shadows, or bevels on the characters.

| Product | Accent Name | Hex | Icon Treatment |
|---|---|---|---|
| **Client & Launcher** | Electric Blue | `#2f80ff` | Matte `#222226` rounded tile, `1` in `#2f80ff`, no border frame |
| **Release Dedicated Server** | Signal Amber | `#f59e0b` | Matte `#222226` rounded tile, `1` + inset frame (`20px`) in `#f59e0b` |
| **Debug Dedicated Server** | Alert Red | `#ef4444` | Matte `#222226` rounded tile, `1` + inset frame (`20px`) in `#ef4444` |

### Lockups
- **Monogram (`R1 / XO`)**: 2x2 stacked square (`400x400` viewBox, `rx="44"` rounded or square). Used for app icons, `.ico`, favicons, and vertical SteamGrid capsules.
- **Wordmark (`R1XO`)**: Horizontal single-line (`1400x420` viewBox, transparent or `#222226` canvas). Used for site header, banners (`1280x640`), game splash (`800x510`), and console banner (`610x60`).

---

## 3. Color Palette

### 3.1 Matte Charcoal Surfaces

| Token | Hex | RGB | Role |
|---|---|---|---|
| `bg-void` | `#0d0d11` | `13, 13, 17` | Deepest backdrop, launcher top gradient |
| `bg-well` | `#0f1014` | `15, 16, 20` | Recessed inputs, code blocks, log wells |
| `bg-base` | `#111115` | `17, 17, 21` | Primary page/window base, launcher bottom gradient |
| `bg-surface` | `#16161b` | `22, 22, 27` | Subtle card and alternating row surface |
| `bg-panel` | `#19191d` | `25, 25, 29` | Primary card/panel surface, SteamGrid dark slash |
| `bg-control` | `#1d1e26` | `29, 30, 38` | Secondary button and control fill |
| `bg-panel-hi` | `#222226` | `34, 34, 38` | Elevated panel, canonical icon/splash/banner canvas |
| `bg-control-hot` | `#292b36` | `41, 43, 54` | Secondary button hover fill |
| `bg-disabled` | `#1b1b20` | `27, 27, 32` | Disabled primary button fill |
| `bg-select` | `#232a3a` | `35, 42, 58` | Selected row / active list item tint |

### 3.2 Brand, Product & Semantic Accents

| Token | Hex | RGB | Contrast on `#19191d` | Role |
|---|---|---|---|---|
| `blue` | `#2f80ff` | `47, 128, 255` | `4.72:1` (AA) | Client brand accent, icon `1`, focus rings, accent borders |
| `blue-hi` | `#5ea0ff` | `94, 160, 255` | `6.63:1` (AA+) | Inline links, hover highlights, accent badge text on dark |
| `blue-primary` | `#1b6fe0` | `27, 111, 224` | `4.78:1` (`#fff` on fill, AA) | Solid primary button fill with `#ffffff` label |
| `blue-primary-hot` | `#2470e8` | `36, 112, 232` | `4.61:1` (`#fff` on fill, AA) | Solid primary button hover fill |
| `blue-dim` | `#1556b8` | `21, 86, 184` | `6.87:1` (`#fff` on fill, AA+) | Solid primary button pressed/active fill |
| `amber` | `#f59e0b` | `245, 158, 11` | `8.16:1` (AAA) | Release server identity, warning badges and callouts |
| `red` | `#ef4444` | `239, 68, 68` | `4.66:1` (AA) | Debug server identity, error/danger state |
| `red-hi` | `#f87171` | `248, 113, 113` | `6.34:1` (AA+) | High-legibility error text on dark surfaces |
| `emerald` | `#34d399` | `52, 211, 153` | `9.12:1` (AAA) | Online, verified, healthy, and success state |

> **Accessibility rule for buttons:** `#ffffff` on `#2f80ff` is `3.72:1` (below WCAG 2.1 AA `4.5:1` for normal text). Always use `blue-primary` (`#1b6fe0`, `4.78:1`) for filled buttons with white text, and reserve `#2f80ff` for icons, borders, focus rings, and accent text on dark surfaces (`4.72:1` on `#19191d`).

### 3.3 Text Neutrals

| Token | Hex | RGB | Contrast on `#19191d` | Role |
|---|---|---|---|---|
| `text-strong` | `#ffffff` | `255, 255, 255` | `17.53:1` (AAA) | Headings, wordmark `R/X/O`, primary button text |
| `text-body` | `#c9d0da` | `201, 208, 218` | `11.28:1` (AAA) | Primary body copy and readable labels |
| `text-dim` | `#8f98a6` | `143, 152, 166` | `6.02:1` (AA+) | Secondary metadata, helper copy, inactive tabs |
| `text-muted` | `#626b78` | `98, 107, 120` | `3.25:1` (UI/non-text) | Disabled controls, placeholders, non-critical captions |

### 3.4 Borders & Translucent Overlays

| Token | Web (`rgba`) | Solid (Native/TOML) | Role |
|---|---|---|---|
| `border` | `rgba(255, 255, 255, 0.085)` | `#343640` | Hairline dividers and default card strokes |
| `border-strong` | `rgba(255, 255, 255, 0.16)` | `#686b7a` (`3.67:1` on `#0d0d11`) | High-contrast panel outlines |
| `border-field` | — | `#727585` (`3.84:1` on `#19191d`) | Input and secondary button borders |
| `border-field-hot` | — | `#9da2b3` | Focused/hovered input borders |
| `border-blue` | `rgba(47, 128, 255, 0.5)` | `#2f80ff` | Selected or active accent outline |
| `border-blue-soft` | `rgba(47, 128, 255, 0.24)` | — | Soft accent badge border |
| `blue-glow` | `rgba(47, 128, 255, 0.14)` | — | Soft blue badge/tag tint |
| `blue-glow-strong` | `rgba(47, 128, 255, 0.28)` | — | Emphasized blue tint |
| `amber-soft` | `rgba(245, 158, 11, 0.14)` | — | Warning badge tint |
| `red-soft` | `rgba(239, 68, 68, 0.14)` | — | Error/danger badge tint |
| `emerald-soft` | `rgba(52, 211, 153, 0.14)` | — | Online/success badge tint |

---

## 4. Typography, Radii & Spacing

- **Mark / Wordmark**: `Arial Black` (weight `900`)
- **Display / Headings**: `"Chakra Petch", "Bahnschrift", "Segoe UI", Arial, sans-serif`
- **UI / Body**: `"Inter", "Segoe UI", system-ui, -apple-system, sans-serif`
- **Monospace / Code / Console**: `"JetBrains Mono", "Cascadia Code", Consolas, "Courier New", monospace`
- **Radii**: `--radius-xs: 2px` (buttons), `--radius-sm: 4px` (cards/inputs), `--radius-md: 6px` (modals/overlays)
- **Spacing scale**: 4px (`0.25rem`) increments — `space-1` (`4px`) through `space-6` (`24px`)
- **Motion**: `--ease-out: cubic-bezier(0.22, 1, 0.36, 1)`, `--t-fast: 150ms`, `--t-med: 250ms`

---

## 5. Generated Asset Suite

Regenerate all raster and vector assets from `palette.json` via:

```bash
python branding/r1xo/generate_assets.py
```

| Asset | Dimensions | Purpose |
|---|---|---|
| `r1xo-icon.{svg,png,ico}` | `1024x1024` / multi-size ICO | Client & launcher application icon (Electric Blue) |
| `r1xo-icon-square.{svg,png}` | `1024x1024` | Square full-bleed avatar |
| `r1xo-server-icon.{svg,png,ico}` | `1024x1024` / multi-size ICO | Release dedicated server icon (Signal Amber) |
| `r1xo-server-dev-icon.{svg,png,ico}` | `1024x1024` / multi-size ICO | Debug dedicated server icon (Alert Red) |
| `r1xo-logo.{svg,png}` | `1400x420` (transparent) | Horizontal wordmark |
| `r1xo-banner.{svg,png}` | `1280x640` | Repository / social banner |
| `splash.{png,bmp}` | `800x510` (24-bit BMP3) | Game startup splash (`game/splash.bmp`) |
| `logo.{png,bmp}` | `610x60` (24-bit BMP3) | Engine console header (`game/logo.bmp`) |
| `steamgrid/*` | `600x900`, `920x430`, `1920x620`, `512x512` | SteamGridDB vertical, horizontal, hero, logo, icon |
