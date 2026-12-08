// Telim Fluid theme — see theme.h.
#include "theme.h"

namespace fluid {

namespace {

const FluidPalette kLight = {
    0xF7F9FC,  // window
    0xF1F4F9,  // rail
    0xFFFFFF,  // surface
    0xF5F7FB,  // chat
    0xF0F3F8,  // field
    0xF0F4FA,  // hover
    0xE7F0FF,  // selected
    0xE3E8F0,  // line
    0x17243A,  // text
    0x52637B,  // secondary
    0x63748A,  // muted
    0x2163E8,  // accent
    0x194FCA,  // accentHover
    0xFFFFFF,  // accentText
    0xFFFFFF,  // incoming
    0x2163E8,  // outgoing
    0x16865C,  // online
    0xC52E48,  // danger
    0x2163E8,  // focus
};

const FluidPalette kDark = {
    0x101722,  // window
    0x131C2A,  // rail
    0x172131,  // surface
    0x101926,  // chat
    0x202C3D,  // field
    0x243249,  // hover
    0x223857,  // selected
    0x2A374B,  // line
    0xEDF3FC,  // text
    0xB1C0D5,  // secondary
    0x9AACC2,  // muted
    0x78A8FF,  // accent
    0x91B8FF,  // accentHover
    0x10203A,  // accentText
    0x202D40,  // incoming
    0x245BC9,  // outgoing (see theme.h: not reachable via CUI's chat bubbles)
    0x4AD49A,  // online
    0xFF8D9D,  // danger
    0x78A8FF,  // focus
};

// Warning amber is not in tokens.json; a muted amber that keeps contrast
// in both modes, used only for the WARNING token.
const uint32_t kWarningLight = 0x9A6B0F;
const uint32_t kWarningDark = 0xF2C14E;

}  // namespace

const FluidPalette &fluid_palette(bool dark) { return dark ? kDark : kLight; }

void fluid_apply_theme(cui_ctx *ui, bool dark) {
    cui_theme_mode want = dark ? CUI_THEME_DARK : CUI_THEME_LIGHT;
    if (cui_get_theme_mode(ui) != want) cui_set_theme(ui, want);

    const FluidPalette &p = fluid_palette(dark);
    cui_theme *t = cui_theme_get(ui);
    t->colors[CUI_TOKEN_BACKGROUND] = CUI_RGB(p.window);
    t->colors[CUI_TOKEN_SURFACE] = CUI_RGB(p.surface);
    t->colors[CUI_TOKEN_SURFACE_RAISED] = CUI_RGB(p.surface);
    t->colors[CUI_TOKEN_SURFACE_MUTED] = CUI_RGB(p.field);
    t->colors[CUI_TOKEN_FOREGROUND] = CUI_RGB(p.text);
    t->colors[CUI_TOKEN_TEXT_SECONDARY] = CUI_RGB(p.secondary);
    t->colors[CUI_TOKEN_TEXT_MUTED] = CUI_RGB(p.muted);
    t->colors[CUI_TOKEN_BORDER] = CUI_RGB(p.line);
    t->colors[CUI_TOKEN_BORDER_SUBTLE] = CUI_RGB(p.line);
    t->colors[CUI_TOKEN_BORDER_STRONG] = CUI_RGB(p.line);
    t->colors[CUI_TOKEN_ACCENT] = CUI_RGB(p.accent);
    t->colors[CUI_TOKEN_ACCENT_STRONG] = CUI_RGB(p.accentHover);
    t->colors[CUI_TOKEN_ACCENT_SUBTLE] = CUI_RGB(p.selected);
    t->colors[CUI_TOKEN_ACCENT_FOREGROUND] = CUI_RGB(p.accentText);
    t->colors[CUI_TOKEN_SUCCESS] = CUI_RGB(p.online);
    t->colors[CUI_TOKEN_WARNING] = CUI_RGB(dark ? kWarningDark : kWarningLight);
    t->colors[CUI_TOKEN_DANGER] = CUI_RGB(p.danger);
    t->colors[CUI_TOKEN_INFO] = CUI_RGB(p.accent);
    t->colors[CUI_TOKEN_HOVER] = CUI_RGB(p.hover);
    t->colors[CUI_TOKEN_ACTIVE] = CUI_RGB(p.selected);
    t->colors[CUI_TOKEN_FOCUS_RING] = CUI_RGB(p.focus);

    // tokens.json radii / type scale.
    t->radius_control = 10;  // field
    t->radius_panel = 16;    // panel
    t->radius_surface = 12;  // row
    t->text_xs = 11;
    t->text_sm = 12;
    t->text_body = 14;
    t->text_lg = 15;
}

}  // namespace fluid
