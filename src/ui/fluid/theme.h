// Telim Fluid theme — Telegram Fluid design tokens (tokens.json v1.0.0).
//
// The tokens are applied on top of CUI's own theme system: every frame
// fluid_apply_theme() first makes sure CUI is in the right light/dark
// mode (cui_set_theme, which also keeps the mode's animation target) and
// then overwrites the live theme's token colors, radii and text sizes
// with the Fluid values. CUI rebuilds its colors on cui_set_theme, so
// the overwrite must happen every frame, not just on a mode change.
//
// Mapping notes (tokens.json has no CUI-token for every surface, so the
// closest Fluid surface is used):
//   window -> BACKGROUND, surface -> SURFACE/SURFACE_RAISED,
//   field  -> SURFACE_MUTED, chat   -> drawn explicitly by the screens
//   (CUI's scroll areas have no background of their own), rail -> drawn
//   explicitly, selected -> ACCENT_SUBTLE + ACTIVE, hover -> HOVER,
//   focus -> FOCUS_RING, online -> SUCCESS, danger -> DANGER.
//   "outgoing" is NOT mapped: CUI's chat component derives outgoing
//   bubbles from the ACCENT token, so in dark mode outgoing bubbles use
//   the dark accent (#78A8FF) instead of the token's #245BC9. That is a
//   documented deviation (see README), not an oversight.

#pragma once

#include <cstdint>

#include <cui/cui.h>

namespace fluid {

// One Fluid palette (light or dark), straight from tokens.json.
struct FluidPalette {
    uint32_t window, rail, surface, chat, field, hover, selected, line;
    uint32_t text, secondary, muted, accent, accentHover, accentText;
    uint32_t incoming, outgoing, online, danger, focus;
};

// tokens.json v1.0.0 palettes.
const FluidPalette &fluid_palette(bool dark);

// 0xRRGGBB -> opaque cui_color.
inline cui_color fluid_rgb(uint32_t hex) { return CUI_RGB(hex); }

// Apply the Fluid theme for this frame. `dark` selects the palette.
void fluid_apply_theme(cui_ctx *ui, bool dark);

}  // namespace fluid
