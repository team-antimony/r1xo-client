/* Official r1xo color palette constants (canonical source: branding/r1xo/palette.json).
 * Shared across the client DLL, D3D9/ImGui overlays, console, and native tools. */
#ifndef R1_BRAND_PALETTE_H
#define R1_BRAND_PALETTE_H

#include <stdint.h>

/* Hex strings */
#define R1_HEX_BG_VOID          "#0d0d11"
#define R1_HEX_BG_WELL          "#0f1014"
#define R1_HEX_BG_BASE          "#111115"
#define R1_HEX_BG_SURFACE       "#16161b"
#define R1_HEX_BG_PANEL         "#19191d"
#define R1_HEX_BG_CONTROL       "#1d1e26"
#define R1_HEX_BG_PANEL_HI      "#222226"
#define R1_HEX_BG_CONTROL_HOT   "#292b36"
#define R1_HEX_BG_SELECT        "#232a3a"

#define R1_HEX_BORDER_SOLID     "#343640"
#define R1_HEX_BORDER_STRONG    "#686b7a"
#define R1_HEX_BORDER_FIELD     "#727585"
#define R1_HEX_BORDER_FIELD_HOT "#9da2b3"

#define R1_HEX_BLUE             "#2f80ff" /* Client accent */
#define R1_HEX_BLUE_HI          "#5ea0ff"
#define R1_HEX_BLUE_PRIMARY     "#1b6fe0" /* Solid button fill (AA with #fff) */
#define R1_HEX_BLUE_PRIMARY_HOT "#2470e8"
#define R1_HEX_BLUE_DIM         "#1556b8"

#define R1_HEX_AMBER            "#f59e0b" /* Release server / warning */
#define R1_HEX_RED              "#ef4444" /* Debug server / error */
#define R1_HEX_RED_HI           "#f87171"
#define R1_HEX_EMERALD          "#34d399" /* Online / success */

#define R1_HEX_TEXT_STRONG      "#ffffff"
#define R1_HEX_TEXT_BODY        "#c9d0da"
#define R1_HEX_TEXT_DIM         "#8f98a6"
#define R1_HEX_TEXT_MUTED       "#626b78"

/* Packed 24-bit 0xRRGGBB values */
#define R1_RGB_BG_VOID          UINT32_C(0x0D0D11)
#define R1_RGB_BG_WELL          UINT32_C(0x0F1014)
#define R1_RGB_BG_BASE          UINT32_C(0x111115)
#define R1_RGB_BG_SURFACE       UINT32_C(0x16161B)
#define R1_RGB_BG_PANEL         UINT32_C(0x19191D)
#define R1_RGB_BG_CONTROL       UINT32_C(0x1D1E26)
#define R1_RGB_BG_PANEL_HI      UINT32_C(0x222226)
#define R1_RGB_BG_CONTROL_HOT   UINT32_C(0x292B36)
#define R1_RGB_BG_SELECT        UINT32_C(0x232A3A)

#define R1_RGB_BORDER_SOLID     UINT32_C(0x343640)
#define R1_RGB_BORDER_STRONG    UINT32_C(0x686B7A)
#define R1_RGB_BORDER_FIELD     UINT32_C(0x727585)
#define R1_RGB_BORDER_FIELD_HOT UINT32_C(0x9DA2B3)

#define R1_RGB_BLUE             UINT32_C(0x2F80FF)
#define R1_RGB_BLUE_HI          UINT32_C(0x5EA0FF)
#define R1_RGB_BLUE_PRIMARY     UINT32_C(0x1B6FE0)
#define R1_RGB_BLUE_PRIMARY_HOT UINT32_C(0x2470E8)
#define R1_RGB_BLUE_DIM         UINT32_C(0x1556B8)

#define R1_RGB_AMBER            UINT32_C(0xF59E0B)
#define R1_RGB_RED              UINT32_C(0xEF4444)
#define R1_RGB_RED_HI           UINT32_C(0xF87171)
#define R1_RGB_EMERALD          UINT32_C(0x34D399)

#define R1_RGB_TEXT_STRONG      UINT32_C(0xFFFFFF)
#define R1_RGB_TEXT_BODY        UINT32_C(0xC9D0DA)
#define R1_RGB_TEXT_DIM         UINT32_C(0x8F98A6)
#define R1_RGB_TEXT_MUTED       UINT32_C(0x626B78)

/* Conversion helpers for D3D9 (0xAARRGGBB) and Win32 COLORREF (0x00BBGGRR) */
#define R1_ARGB(rgb, alpha) \
    (((uint32_t)(alpha) << 24) | ((uint32_t)(rgb) & UINT32_C(0x00FFFFFF)))

#define R1_COLORREF(rgb) \
    ((((uint32_t)(rgb) & UINT32_C(0x0000FF)) << 16) | \
     ((uint32_t)(rgb) & UINT32_C(0x00FF00)) | \
     (((uint32_t)(rgb) & UINT32_C(0xFF0000)) >> 16))

#endif
