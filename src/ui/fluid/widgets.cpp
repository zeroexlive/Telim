// Telim Fluid widgets — see widgets.h.
#include "widgets.h"

#include <cstdio>
#include <string>

#include <cui/cui_icons.h>

#include "theme.h"
#include "ui/fluid_assets.h"

namespace fluid {

namespace {

void text(cui_ctx *ui, const char *s, cui_font font, float size, cui_color color,
          bool nowrap, cui_size width) {
    cui_text_opts o{};
    o.font = font;
    o.size = size;
    o.color = color;
    o.nowrap = nowrap;
    o.width = width;
    cui_text_ex(ui, s, &o);
}

void textCentered(cui_ctx *ui, const char *s, cui_font font, float size,
                  cui_color color) {
    cui_text_opts o{};
    o.font = font;
    o.size = size;
    o.color = color;
    o.nowrap = true;
    o.width = CUI_FILL;
    o.align = CUI_TEXT_CENTER;
    cui_text_ex(ui, s, &o);
}

}  // namespace

bool fluid_rail_item(cui_ctx *ui, const char *packIcon, const char *cuiFallback,
                     const char *label, int badge, bool active, float railW) {
    bool clicked = false;
    bool showLabel = railW >= 76;
    float itemW = railW - 4;  // 72 at the 76px rail, 60 at the compact rail
    cui_box row{};
    row.dir = CUI_ROW;
    row.width = CUI_FILL;
    row.height = CUI_PX(57);
    row.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &row);

    // 3px edge indicator (accent when active, transparent otherwise).
    cui_box bar{};
    bar.width = CUI_PX(3);
    bar.height = CUI_PX(40);
    bar.radius = 2;
    bar.bg = active ? CUI_COLOR_ACCENT : CUI_RGBA(0x00000000);
    cui_box_begin(ui, &bar);
    cui_box_end(ui);

    cui_box item{};
    item.width = CUI_PX(itemW);
    item.height = CUI_PX(57);
    item.gap = 1;
    item.radius = 12;
    item.bg = active ? CUI_COLOR_ACCENT_SUBTLE : CUI_RGBA(0x00000000);
    item.align = CUI_ALIGN_CENTER;
    cui_column_begin(ui, &item);
    cui_button_opts bo{};
    bo.tooltip = label;
    bo.selected = active;
    if (active) bo.color = CUI_COLOR_ACCENT;
    if (telim::fluid_assets::icon_button(
            ui, packIcon, cuiFallback,
            telim::fluid_assets::dark_theme(ui), &bo))
        clicked = true;
    if (showLabel) {
        if (badge > 0) {
            cui_box lr{};
            lr.dir = CUI_ROW;
            lr.width = CUI_FILL;
            lr.gap = 3;
            lr.align = CUI_ALIGN_CENTER;
            lr.justify = CUI_JUSTIFY_CENTER;
            cui_row_begin(ui, &lr);
            // 9px here (not the spec's 10px): "Channels" + badge needs
            // 66px and the item is 68px wide.
            text(ui, label, CUI_FONT_BODY, 9, CUI_COLOR_TEXT_SECONDARY, true, CUI_FIT);
            char buf[16];
            std::snprintf(buf, sizeof buf, "%d", badge);
            cui_badge_opts bgo{};
            bgo.tone = CUI_TONE_ACCENT;
            bgo.solid = true;
            bgo.size = CUI_SIZE_SM;
            cui_badge_ex(ui, buf, &bgo);
            cui_box_end(ui);
        } else {
            textCentered(ui, label, CUI_FONT_BODY, 10, CUI_COLOR_TEXT_SECONDARY);
        }
    }
    cui_box_end(ui);  // item
    cui_box_end(ui);  // row
    return clicked;
}

int fluid_tab_bar(cui_ctx *ui, const char *const *tabs, int count, int active) {
    int clicked = -1;
    cui_box row{};
    row.dir = CUI_ROW;
    row.width = CUI_FILL;
    row.height = CUI_PX(32);
    row.gap = 4;
    cui_row_begin(ui, &row);
    for (int i = 0; i < count; i++) {
        cui_button_opts bo{};
        bo.variant = CUI_BUTTON_GHOST;
        bo.size = CUI_SIZE_SM;
        bo.selected = (i == active);
        if (cui_button_ex(ui, tabs[i], &bo)) clicked = i;
    }
    cui_box_end(ui);
    return clicked;
}

void fluid_section_label(cui_ctx *ui, const char *label) {
    cui_box row{};
    row.dir = CUI_ROW;
    row.width = CUI_FILL;
    row.pad_x = 12;
    row.pad_y = 6;
    cui_row_begin(ui, &row);
    text(ui, label, CUI_FONT_MEDIUM, 11, CUI_COLOR_TEXT_MUTED, true, CUI_FILL);
    cui_box_end(ui);
}

bool fluid_chat_row(cui_ctx *ui, const char *name, const char *last,
                    const char *time, int unread, const char *status,
                    bool selected, bool compact) {
    float rowH = compact ? 56 : 68;
    float avatarSize = compact ? 36 : 44;
    cui_card_opts co{};
    co.width = CUI_FILL;
    co.height = CUI_PX(rowH);
    co.hoverable = true;
    co.selected = selected;
    co.pad = 8;
    co.gap = 10;
    bool clicked = cui_card_begin(ui, &co);
    cui_box row{};
    row.dir = CUI_ROW;
    row.gap = 10;
    row.width = CUI_FILL;
    row.height = CUI_FILL;
    row.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &row);
    cui_avatar_opts ao{};
    ao.size = avatarSize;
    ao.status = status && std::string(status) == "online" ? "online" : nullptr;
    cui_avatar_ex(ui, name, &ao);
    cui_box c2{};
    c2.width = CUI_FILL;
    c2.gap = 2;
    cui_column_begin(ui, &c2);
    cui_box r2{};
    r2.dir = CUI_ROW;
    r2.width = CUI_FILL;
    r2.gap = 8;
    cui_row_begin(ui, &r2);
    text(ui, name, unread ? CUI_FONT_MEDIUM : CUI_FONT_BODY, 14,
         CUI_COLOR_FOREGROUND, true, CUI_FILL);
    text(ui, time, CUI_FONT_BODY, 11, CUI_COLOR_TEXT_MUTED, true, CUI_FIT);
    cui_box_end(ui);
    cui_box r3{};
    r3.dir = CUI_ROW;
    r3.width = CUI_FILL;
    r3.gap = 8;
    r3.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &r3);
    text(ui, last, CUI_FONT_BODY, 12, CUI_COLOR_TEXT_SECONDARY, true, CUI_FILL);
    if (unread > 0) {
        char badge[16];
        std::snprintf(badge, sizeof badge, "%d", unread);
        cui_badge_opts bo{};
        bo.tone = CUI_TONE_ACCENT;
        bo.solid = true;
        bo.size = CUI_SIZE_SM;
        cui_badge_ex(ui, badge, &bo);
    }
    cui_box_end(ui);
    cui_box_end(ui);  // c2
    cui_box_end(ui);  // row
    cui_card_end(ui);
    return clicked;
}

}  // namespace fluid
