// Telim Fluid assets — loader + widgets for the Fluid Native Asset Pack v2.
//
// The pack's PNGs are embedded as base64 text in the generated
// src/ui/fluid_assets_data.h (see tools/generate_fluid_assets.py for the
// curated subset and why). This module decodes them on demand (base64 ->
// PNG bytes -> FFmpeg RGBA -> CUI texture), caches the textures for the
// life of the process, and renders them in the same slots where the UI
// previously used CUI's built-in icon glyphs.
//
// Every widget here falls back to the CUI glyph when its art is absent
// or undecodable, so a broken asset can never blank a control: the
// fallback path is the pre-pack rendering, unchanged.
//
// Theme: callers pass the active Fluid theme (g_fluid.dark). Pack icons
// are pre-coloured per theme (light = dark strokes, dark = light
// strokes), so they are drawn untinted; the only tint applied is the
// accent tint for a selected/active icon button.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include <cui/cui.h>

namespace telim::fluid_assets {

// The embedded pack (manifest version + sha, from the generator).
const char *pack_version();
bool available();  // embedded table present and non-empty

// --- catalogue (manifest-derived; the generated table is the source) -----
int icon_count();                    // 162 in pack v2
const char *icon_name(int index);    // nullptr when out of range
int icon_index(const char *name);    // -1 when unknown
int icon_embedded_px();              // raster size embedded for icons (32)

// Active theme from the CUI context (what fluid_apply_theme set).
bool dark_theme(cui_ctx *ui);

// --- textures (0 when the asset is absent or undecodable) -----------------
// All textures are decoded once and cached; callers must not destroy them.
cui_texture icon_texture(cui_ctx *ui, const char *name, bool dark);
cui_texture filetype_texture(cui_ctx *ui, const char *extension, bool dark);
// `extension` may carry a leading dot and any case; unknown -> "unknown".
cui_texture empty_texture(cui_ctx *ui, const char *id, bool dark);
cui_texture wallpaper_texture(cui_ctx *ui, const char *id, bool dark);
int wallpaper_count();
const char *wallpaper_id(int index);  // flow, orbit, doodle, mesh

// --- raw embedded PNG bytes ------------------------------------------------
// Key format is kind:theme:name (see fluid_assets_data.h); brand keys are
// "brand:<size>", tray keys "tray:<ink>:<state>". Pure data access — no
// display needed. nullptr when the key is unknown or undecodable.
const uint8_t *embedded_png(const char *key, size_t *len);

// Canonical file-type id for an extension: lowercase, no leading dot,
// "unknown" when the pack has no icon for it. Pure — no display needed.
std::string filetype_id_for(const char *extension);

// --- raw embedded PNG bytes (brand/tray — for X11 _NET_WM_ICON and tray) --
// Returns nullptr when the size/state is not embedded; *len is set on success.
const uint8_t *brand_png(int size, size_t *len);  // sizes: 48/64/128/256
const uint8_t *tray_png(const char *state, const char *ink, size_t *len);
// state: normal | unread | muted | offline; ink: dark-ink | light-ink.

// --- empty-state strings from the pack (en + fa) --------------------------
// Unknown id -> all fields nullptr.
struct EmptyStrings {
    const char *title;
    const char *description;
    const char *cta;  // "" when the pack defines no action
};
EmptyStrings empty_strings(const char *id, bool persian);

// --- widgets ---------------------------------------------------------------
// Raster icon button in the same slot/size as cui_icon_button_ex.
// When the pack icon is available it draws a ghost button (same hover /
// press / tooltip / focus behaviour — the button itself is still CUI's)
// with the raster icon centred on top; otherwise it is exactly
// cui_icon_button_ex with the CUI glyph fallback. `px` is the drawn icon
// size in points (the embedded raster is 32px and is downscaled).
bool icon_button(cui_ctx *ui, const char *packId, const char *cuiFallback,
                 bool dark, const cui_button_opts *opts, float px = 16);

// Empty state with the pack illustration + pack strings. `titleOverride` /
// `descriptionOverride` replace the pack strings when non-null (existing
// call sites keep their own wording); the pack cta is the action label.
// Returns true when the action button is clicked. Falls back to
// cui_empty_state_ex with the CUI glyph when the art is unavailable.
bool empty_state(cui_ctx *ui, const char *id, bool dark, bool persian,
                 const char *cuiFallbackIcon,
                 const char *titleOverride = nullptr,
                 const char *descriptionOverride = nullptr);

// Wallpaper image as a fill child. Call as the FIRST child of a CUI_STACK
// box that wraps the chat column: the image stretches to the stack and
// paints under the later (content) children. No-op when the art is absent.
void wallpaper_image(cui_ctx *ui, const char *id, bool dark);

}  // namespace telim::fluid_assets
