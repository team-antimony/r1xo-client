#!/usr/bin/env python3
"""
Generate the IW4x-style R1XO rebranding asset suite (icons, logos, splash screen,
console header, and SteamGridDB pack) using SVG + ImageMagick (magick).

Design language:
- Matte dark charcoal background: #222226 (exact IW4x background)
- Ultra-bold geometric grotesque typography (Arial Black):
  'R', 'X', 'O' in pure white (#ffffff), '1' in CoDOL electric blue (#2f80ff)
- Clean, flush alignment across all characters with zero outline/cutout artifacts.
"""

from __future__ import annotations

import json
import shutil
import subprocess
import sys
from pathlib import Path

OUT_DIR = Path(__file__).resolve().parent
SVG_DIR = OUT_DIR / "svg"
STEAM_DIR = OUT_DIR / "steamgrid"
PALETTE_PATH = OUT_DIR / "palette.json"


def _load_palette() -> dict:
    if PALETTE_PATH.is_file():
        return json.loads(PALETTE_PATH.read_text(encoding="utf-8"))
    return {}


_PAL = _load_palette()
BG = _PAL.get("surfaces", {}).get("bg_panel_hi", {}).get("hex", "#222226")
BG_DARK = _PAL.get("surfaces", {}).get("bg_panel", {}).get("hex", "#19191d")
WHITE = _PAL.get("text", {}).get("strong", {}).get("hex", "#ffffff")
BLUE = _PAL.get("accents", {}).get("client", {}).get("hex", "#2f80ff")
AMBER = _PAL.get("accents", {}).get("server_release", {}).get("hex", "#f59e0b")
RED = _PAL.get("accents", {}).get("server_debug", {}).get("hex", "#ef4444")
FONT = _PAL.get("typography", {}).get("mark", "Arial Black")


def find_magick() -> str:
    exe = shutil.which("magick")
    if not exe:
        raise RuntimeError("ImageMagick `magick` executable not found on PATH.")
    return exe


def run_magick(args: list[str]) -> None:
    cmd = [find_magick(), *args]
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(
            f"ImageMagick failed ({res.returncode}):\nCMD: {' '.join(cmd)}\nSTDERR: {res.stderr}"
        )


def write_svg(path: Path, content: str) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(content.strip() + "\n", encoding="utf-8")
    return path


def horizontal_r1xo_group(cx: float, cy: float, scale: float = 1.0) -> str:
    """
    Horizontal IW4x-style R1XO wordmark centered at (cx, cy).
    All 4 characters share identical cap height and baseline; zero outline.
    """
    return f"""
  <g transform="translate({cx} {cy}) scale({scale})"
     font-family="{FONT}" font-weight="900" font-size="180" text-anchor="middle">
    <text x="-188" y="64" fill="{WHITE}">R</text>
    <text x="-66" y="64" fill="{BLUE}">1</text>
    <text x="52" y="64" fill="{WHITE}">X</text>
    <text x="192" y="64" fill="{WHITE}">O</text>
  </g>
"""


def stacked_r1xo_group(cx: float, cy: float, scale: float = 1.0, accent: str = BLUE) -> str:
    """
    Stacked 2x2 IW4x-style R1 / XO monogram centered at (cx, cy).
    Top row (R, 1) and bottom row (X, O) share identical size, flush baselines,
    and balanced column alignment with zero outline or overlap.
    """
    return f"""
  <g transform="translate({cx} {cy}) scale({scale})"
     font-family="{FONT}" font-weight="900" font-size="186" text-anchor="middle">
    <!-- Top row: R + 1 (flush baseline y=-16) -->
    <text x="-76" y="-16" fill="{WHITE}">R</text>
    <text x="72" y="-16" fill="{accent}">1</text>
    <!-- Bottom row: X + O (flush baseline y=148) -->
    <text x="-76" y="148" fill="{WHITE}">X</text>
    <text x="76" y="148" fill="{WHITE}">O</text>
  </g>
"""


# ---------------------------------------------------------------------------
# SVG Templates (Strictly IW4x style, zero Antimony branding)
# ---------------------------------------------------------------------------
def svg_icon(rounded: bool = True) -> str:
    rx = ' rx="44"' if rounded else ""
    return f"""
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 400 400" width="400" height="400">
  <title>R1XO - Icon</title>
  <rect x="0" y="0" width="400" height="400"{rx} fill="{BG}"/>
  {stacked_r1xo_group(200, 198, scale=0.98)}
</svg>
"""


def svg_server_icon(accent: str = AMBER, title: str = "R1XO - Dedicated Server Icon") -> str:
    """Dedicated server icon variant: accent-colored '1' + crisp inset frame."""
    return f"""
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 400 400" width="400" height="400">
  <title>{title}</title>
  <rect x="0" y="0" width="400" height="400" rx="44" fill="{BG}"/>
  <rect x="16" y="16" width="368" height="368" rx="32" fill="none" stroke="{accent}" stroke-width="20"/>
  {stacked_r1xo_group(200, 198, scale=0.84, accent=accent)}
</svg>
"""


def svg_logo_transparent() -> str:
    return f"""
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1400 420" width="1400" height="420">
  <title>R1XO - Logo</title>
  {horizontal_r1xo_group(700, 210, scale=2.0)}
</svg>
"""


def svg_banner() -> str:
    return f"""
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1280 640" width="1280" height="640">
  <title>R1XO - Banner</title>
  <rect width="1280" height="640" fill="{BG}"/>
  {horizontal_r1xo_group(640, 320, scale=1.72)}
</svg>
"""


def svg_splash() -> str:
    """800x510 IW4x-style game splash screen (exact CoDOL game/splash.bmp dimensions)."""
    return f"""
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 800 510" width="800" height="510">
  <title>R1XO - Splash Screen (800x510)</title>
  <rect width="800" height="510" fill="{BG}"/>
  {horizontal_r1xo_group(400, 255, scale=1.16)}
</svg>
"""


def svg_console_logo() -> str:
    """610x60 IW4x-style console header banner (exact game/logo.bmp dimensions)."""
    return f"""
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 610 60" width="610" height="60">
  <title>R1XO - Console Logo (610x60)</title>
  <rect width="610" height="60" fill="{BG}"/>
  {horizontal_r1xo_group(305, 30, scale=0.34)}
</svg>
"""


def svg_steam_grid_vertical() -> str:
    """600x900 SteamGridDB vertical capsule in clean IW4x style."""
    return f"""
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 600 900" width="600" height="900">
  <title>R1XO - SteamGrid Vertical (600x900)</title>
  <rect width="600" height="900" fill="{BG}"/>
  <polygon points="0,780 600,660 600,900 0,900" fill="{BG_DARK}"/>
  <polygon points="0,780 600,660 600,670 0,790" fill="{BLUE}"/>
  {stacked_r1xo_group(300, 395, scale=1.34)}
</svg>
"""


def svg_steam_grid_horizontal() -> str:
    """920x430 SteamGridDB horizontal capsule in clean IW4x style."""
    return f"""
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 920 430" width="920" height="430">
  <title>R1XO - SteamGrid Horizontal (920x430)</title>
  <rect width="920" height="430" fill="{BG}"/>
  <polygon points="720,430 920,250 920,430" fill="{BG_DARK}"/>
  <polygon points="720,430 920,250 920,262 733,430" fill="{BLUE}"/>
  {horizontal_r1xo_group(460, 215, scale=1.34)}
</svg>
"""


def svg_steam_hero() -> str:
    """1920x620 SteamGridDB Hero background (clean, text-free IW4x flat geometric style)."""
    return f"""
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1920 620" width="1920" height="620">
  <title>R1XO - SteamGrid Hero (1920x620)</title>
  <defs>
    <radialGradient id="heroBlue" cx="76%" cy="50%" r="42%">
      <stop offset="0%" stop-color="{BLUE}" stop-opacity="0.22"/>
      <stop offset="100%" stop-color="{BLUE}" stop-opacity="0"/>
    </radialGradient>
  </defs>
  <rect width="1920" height="620" fill="{BG}"/>
  <polygon points="1080,0 1920,0 1920,620 820,620" fill="{BG_DARK}"/>
  <polygon points="1080,0 1094,0 834,620 820,620" fill="{BLUE}" opacity="0.90"/>
  <polygon points="1116,0 1122,0 862,620 856,620" fill="{BLUE}" opacity="0.32"/>
  <rect width="1920" height="620" fill="url(#heroBlue)"/>
  <text x="1480" y="540" text-anchor="middle" fill="{BLUE}" opacity="0.11"
        font-family="{FONT}" font-weight="900" font-size="680">1</text>
</svg>
"""


def render_svg_png(svg_path: Path, png_path: Path, width: int, height: int, transparent: bool = False) -> None:
    run_magick([
        "-background", "none" if transparent else BG,
        "-density", "300",
        str(svg_path),
        "-resize", f"{width}x{height}!",
        "-strip",
        str(png_path),
    ])


def make_ico(src_png: Path, ico_path: Path) -> None:
    run_magick([
        str(src_png),
        "-background", "none",
        "-define", "icon:auto-resize=256,128,64,48,32,24,16",
        str(ico_path),
    ])


def main() -> int:
    SVG_DIR.mkdir(parents=True, exist_ok=True)
    STEAM_DIR.mkdir(parents=True, exist_ok=True)

    print(f"Using ImageMagick: {find_magick()}")

    icon_svg = write_svg(SVG_DIR / "r1xo-icon.svg", svg_icon(rounded=True))
    icon_sq_svg = write_svg(SVG_DIR / "r1xo-icon-square.svg", svg_icon(rounded=False))
    server_icon_svg = write_svg(
        SVG_DIR / "r1xo-server-icon.svg",
        svg_server_icon(accent=AMBER, title="R1XO - Dedicated Server Icon"),
    )
    server_dev_icon_svg = write_svg(
        SVG_DIR / "r1xo-server-dev-icon.svg",
        svg_server_icon(accent=RED, title="R1XO - Debug Server Icon"),
    )
    logo_svg = write_svg(SVG_DIR / "r1xo-logo.svg", svg_logo_transparent())
    banner_svg = write_svg(SVG_DIR / "r1xo-banner.svg", svg_banner())
    splash_svg = write_svg(SVG_DIR / "r1xo-splash.svg", svg_splash())
    console_svg = write_svg(SVG_DIR / "r1xo-console-logo.svg", svg_console_logo())
    sg_vert_svg = write_svg(SVG_DIR / "steamgrid-vertical.svg", svg_steam_grid_vertical())
    sg_horiz_svg = write_svg(SVG_DIR / "steamgrid-horizontal.svg", svg_steam_grid_horizontal())
    sg_hero_svg = write_svg(SVG_DIR / "steamgrid-hero.svg", svg_steam_hero())

    print("Rendering IW4x-style R1XO icons & logos...")
    render_svg_png(icon_svg, OUT_DIR / "r1xo-icon.png", 1024, 1024, transparent=True)
    make_ico(OUT_DIR / "r1xo-icon.png", OUT_DIR / "r1xo-icon.ico")

    render_svg_png(server_icon_svg, OUT_DIR / "r1xo-server-icon.png", 1024, 1024, transparent=True)
    make_ico(OUT_DIR / "r1xo-server-icon.png", OUT_DIR / "r1xo-server-icon.ico")

    render_svg_png(server_dev_icon_svg, OUT_DIR / "r1xo-server-dev-icon.png", 1024, 1024, transparent=True)
    make_ico(OUT_DIR / "r1xo-server-dev-icon.png", OUT_DIR / "r1xo-server-dev-icon.ico")

    render_svg_png(icon_sq_svg, OUT_DIR / "r1xo-icon-square.png", 1024, 1024, transparent=False)
    render_svg_png(logo_svg, OUT_DIR / "r1xo-logo.png", 1400, 420, transparent=True)
    render_svg_png(banner_svg, OUT_DIR / "r1xo-banner.png", 1280, 640, transparent=False)

    print("Rendering splash.bmp (800x510) & logo.bmp (610x60)...")
    render_svg_png(splash_svg, OUT_DIR / "splash.png", 800, 510, transparent=False)
    run_magick([str(OUT_DIR / "splash.png"), "-alpha", "off", "-type", "TrueColor", f"BMP3:{OUT_DIR / 'splash.bmp'}"])

    render_svg_png(console_svg, OUT_DIR / "logo.png", 610, 60, transparent=False)
    run_magick([str(OUT_DIR / "logo.png"), "-alpha", "off", "-type", "TrueColor", f"BMP3:{OUT_DIR / 'logo.bmp'}"])

    print("Rendering SteamGridDB pack...")
    render_svg_png(sg_vert_svg, STEAM_DIR / "grid_vertical.png", 600, 900, transparent=False)
    render_svg_png(sg_horiz_svg, STEAM_DIR / "grid_horizontal.png", 920, 430, transparent=False)
    render_svg_png(sg_hero_svg, STEAM_DIR / "hero.png", 1920, 620, transparent=False)
    shutil.copyfile(OUT_DIR / "r1xo-logo.png", STEAM_DIR / "logo.png")
    render_svg_png(icon_svg, STEAM_DIR / "icon.png", 512, 512, transparent=True)
    make_ico(STEAM_DIR / "icon.png", STEAM_DIR / "icon.ico")

    print("Done! Generated IW4x-style R1XO assets in:", OUT_DIR)
    return 0


if __name__ == "__main__":
    sys.exit(main())
