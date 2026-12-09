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

bool fluid_draw_inspector(cui_ctx *ui, FluidInspectorData &data, int &tab) {
    data.clickedSharedMediaId = 0;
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

    // Shared media tabs. P2: real entries from the caller (Session::
    // sharedMedia in live mode, the chat window in mock mode); honest
    // empty states where the data is absent or still loading.
    text(ui, "Shared media", CUI_FONT_MEDIUM, 13, CUI_COLOR_FOREGROUND, true,
         CUI_FILL);
    const char *tabs[4] = { "Media", "Files", "Links", "Voice" };
    int clicked = fluid_tab_bar(ui, tabs, 4, tab);
    if (clicked >= 0) tab = clicked;
    if (data.sharedMediaLoading) {
        cui_spinner_opts so{};
        cui_spinner_ex(ui, 20, &so);
        text(ui, "Loading shared media…", CUI_FONT_BODY, 12,
             CUI_COLOR_TEXT_SECONDARY, true, CUI_FILL);
    } else if (data.sharedMedia && !data.sharedMedia->empty()) {
        // Two-column thumbnail grid; click opens the viewer.
        const auto &entries = *data.sharedMedia;
        for (size_t i = 0; i < entries.size(); i += 2) {
            cui_box row{};
            row.dir = CUI_ROW;
            row.width = CUI_FILL;
            row.gap = 8;
            cui_row_begin(ui, &row);
            for (size_t j = i; j < i + 2 && j < entries.size(); j++) {
                const FluidInspectorData::SharedMediaEntry &e = entries[j];
                cui_box cell{};
                cell.width = CUI_FILL;
                cell.gap = 2;
                cui_column_begin(ui, &cell);
                if (e.thumb) {
                    std::string cardId = "shared-thumb-" +
                                         std::to_string(e.messageId);
                    cui_card_opts co{};
                    co.id = cardId.c_str();
                    co.hoverable = true;
                    co.muted = true;
                    co.width = CUI_FILL;
                    co.height = CUI_PX(110);
                    if (cui_card_begin(ui, &co))
                        data.clickedSharedMediaId = e.messageId;
                    cui_image_opts io{};
                    io.width = CUI_FILL;
                    io.height = CUI_FILL;
                    cui_image_ex(ui, e.thumb, &io);
                    cui_card_end(ui);
                } else {
                    std::string label = e.kind == "document"  ? "Document"
                                        : e.kind == "audio"    ? "Audio"
                                        : e.kind == "voice"    ? "Voice"
                                        : e.kind == "video"    ? "Video"
                                        : e.kind == "photo"    ? "Photo"
                                                               : "Media";
                    cui_box ph{};
                    ph.width = CUI_FILL;
                    ph.height = CUI_PX(110);
                    ph.align = CUI_ALIGN_CENTER;
                    cui_column_begin(ui, &ph);
                    text(ui, label.c_str(), CUI_FONT_BODY, 12,
                         CUI_COLOR_TEXT_SECONDARY, true, CUI_FILL);
                    cui_box_end(ui);
                }
                std::string title = e.title.empty() ? e.kind : e.title;
                text(ui, title.c_str(), CUI_FONT_BODY, 11,
                     CUI_COLOR_TEXT_SECONDARY, true, CUI_FILL);
                cui_box_end(ui);  // cell
            }
            cui_box_end(ui);  // row
        }
    } else {
        const char *emptyDesc = nullptr;
        switch (tab) {
            case 1: emptyDesc = "No shared files in this chat."; break;
            case 2: emptyDesc = "No shared links in this chat."; break;
            case 3: emptyDesc = "No voice messages in this chat."; break;
            default: emptyDesc = "No shared media in this chat."; break;
        }
        cui_empty_opts eo{};
        eo.icon = CUI_ICON_IMAGE;
        eo.description = emptyDesc;
        cui_empty_state_ex(ui, "Nothing here yet", &eo);
    }

    cui_box_end(ui);  // col
    return close;
}

}  // namespace fluid
