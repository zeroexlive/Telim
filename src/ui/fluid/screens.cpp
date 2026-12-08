// Telim Fluid inspector — see screens.h.
#include "screens.h"

#include <cstring>

#include <cui/cui_icons.h>

#include "theme.h"
#include "widgets.h"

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

const char *panelTitle(const char *kind) {
    if (std::strcmp(kind, "Group") == 0) return "Group info";
    if (std::strcmp(kind, "Channel") == 0) return "Channel info";
    if (std::strcmp(kind, "Bot") == 0) return "Bot info";
    if (std::strcmp(kind, "Saved") == 0) return "Saved Messages";
    return "Chat info";
}

}  // namespace

bool fluid_draw_inspector(cui_ctx *ui, const FluidInspectorData &data, int &tab) {
    bool close = false;

    // Panel header: title + close.
    cui_box hdr{};
    hdr.dir = CUI_ROW;
    hdr.width = CUI_FILL;
    hdr.height = CUI_PX(66);
    hdr.pad_x = 16;
    hdr.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &hdr);
    text(ui, panelTitle(data.kind), CUI_FONT_MEDIUM, 15, CUI_COLOR_FOREGROUND,
         true, CUI_FILL);
    cui_button_opts bo{};
    bo.tooltip = "Close panel";
    if (cui_icon_button_ex(ui, CUI_ICON_X, &bo)) close = true;
    cui_box_end(ui);
    cui_separator(ui);

    if (!data.hasChat) {
        cui_empty_opts eo{};
        eo.icon = CUI_ICON_MESSAGE_SQUARE;
        eo.description = "Select a chat to see its details here.";
        cui_empty_state_ex(ui, "No chat selected", &eo);
        return close;
    }

    cui_box col{};
    col.width = CUI_FILL;
    col.height = CUI_FILL;
    col.gap = 8;
    col.pad = 16;
    cui_column_begin(ui, &col);

    // Profile: 76px avatar, title, status.
    cui_box prof{};
    prof.width = CUI_FILL;
    prof.gap = 8;
    prof.align = CUI_ALIGN_CENTER;
    cui_column_begin(ui, &prof);
    cui_avatar_opts ao{};
    ao.size = 76;
    ao.status = data.status && std::strcmp(data.status, "online") == 0 ? "online" : nullptr;
    cui_avatar_ex(ui, data.avatarName, &ao);
    textCentered(ui, data.title, CUI_FONT_MEDIUM, 18, CUI_COLOR_FOREGROUND);
    if (data.status && data.status[0] != '\0')
        textCentered(ui, data.status, CUI_FONT_BODY, 13, CUI_COLOR_TEXT_SECONDARY);
    cui_box_end(ui);  // prof

    cui_separator(ui);

    // Shared media tabs. P1 has no media index, so every tab is an
    // honest empty state — never a fake grid.
    text(ui, "Shared media", CUI_FONT_MEDIUM, 13, CUI_COLOR_FOREGROUND, true,
         CUI_FILL);
    const char *tabs[4] = { "Media", "Files", "Links", "Voice" };
    int clicked = fluid_tab_bar(ui, tabs, 4, tab);
    if (clicked >= 0) tab = clicked;
    const char *emptyDesc = nullptr;
    switch (tab) {
        case 1: emptyDesc = "No shared files yet. File indexing arrives in P2."; break;
        case 2: emptyDesc = "No shared links yet. Link indexing arrives in P2."; break;
        case 3: emptyDesc = "No voice messages yet. Voice indexing arrives in P2."; break;
        default: emptyDesc = "No shared media yet. Media loading arrives in P2."; break;
    }
    cui_empty_opts eo{};
    eo.icon = CUI_ICON_IMAGE;
    eo.description = emptyDesc;
    cui_empty_state_ex(ui, "Nothing here yet", &eo);

    cui_box_end(ui);  // col
    return close;
}

}  // namespace fluid
