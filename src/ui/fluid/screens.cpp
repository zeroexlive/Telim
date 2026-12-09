// Telim Fluid inspector — see screens.h.
#include "screens.h"

#include <cstring>

#include <cui/cui_icons.h>

#include "theme.h"
#include "ui/fluid_assets.h"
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
    if (telim::fluid_assets::icon_button(ui, "close", CUI_ICON_X,
                                         telim::fluid_assets::dark_theme(ui),
                                         &bo))
        close = true;
    cui_box_end(ui);
    cui_separator(ui);

    if (!data.hasChat) {
        // Pack illustration + pack title; the site's own description
        // is kept as an override. No language accessor reaches this
        // inspector, so the English pack strings are used.
        // (Pack cta "Select chat" has no old action — its click does
        // nothing here.)
        (void)telim::fluid_assets::empty_state(
            ui, "no-chat", telim::fluid_assets::dark_theme(ui), false,
            CUI_ICON_MESSAGE_SQUARE, nullptr,
            "Select a chat to see its details here.");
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

    // Details block (info.md §2.1): bio/description + @username.
    if (data.details && data.details[0] != '\0')
        text(ui, data.details, CUI_FONT_BODY, 13, CUI_COLOR_TEXT_SECONDARY,
             false, CUI_FILL);
    if (data.username && data.username[0] != '\0') {
        std::string at = std::string("@") + data.username;
        text(ui, at.c_str(), CUI_FONT_BODY, 13, CUI_COLOR_ACCENT, true,
             CUI_FILL);
    }

    cui_separator(ui);

    // Action row (info.md §2.1): max 3 buttons + More. Call only for
    // users/bots; Mute/Unmute always; More always.
    {
        data.clickedMute = false;
        data.clickedCall = false;
        data.clickedMore = false;
        data.clickedManage = false;
        data.clickedInfoPane = 0;
        cui_box row{};
        row.dir = CUI_ROW;
        row.width = CUI_FILL;
        row.gap = 8;
        cui_row_begin(ui, &row);
        cui_button_opts bo{};
        bo.variant = CUI_BUTTON_SECONDARY;
        bool isUser = data.kind && (std::strcmp(data.kind, "Chat") == 0 ||
                                    std::strcmp(data.kind, "Bot") == 0);
        if (isUser && cui_button_ex(ui, "Call", &bo)) data.clickedCall = true;
        if (cui_button_ex(ui, data.isMuted ? "Unmute" : "Mute", &bo))
            data.clickedMute = true;
        if (data.canManage && cui_button_ex(ui, "Manage", &bo))
            data.clickedManage = true;
        if (cui_button_ex(ui, "More", &bo)) data.clickedMore = true;
        cui_box_end(ui);
    }

    cui_separator(ui);

    // Inline members (info.md §2.2): capped at 5 (kMembersInlineMax).
    // The full list opens from "View all".
    if (data.inlineMembers && !data.inlineMembers->empty()) {
        text(ui, "Members", CUI_FONT_MEDIUM, 13, CUI_COLOR_FOREGROUND, true,
             CUI_FILL);
        for (const telim::data::Member &m : *data.inlineMembers) {
            cui_box row{};
            row.dir = CUI_ROW;
            row.width = CUI_FILL;
            row.gap = 8;
            row.align = CUI_ALIGN_CENTER;
            cui_row_begin(ui, &row);
            cui_avatar_opts ao{};
            ao.size = 32;
            std::string mname = m.name.empty()
                                    ? "User " + std::to_string(m.userId)
                                    : m.name;
            cui_avatar_ex(ui, mname.c_str(), &ao);
            text(ui, mname.c_str(), CUI_FONT_BODY, 13,
                 CUI_COLOR_FOREGROUND, true, CUI_FILL);
            cui_box_end(ui);
        }
        if (data.memberTotalCount > (int)data.inlineMembers->size()) {
            cui_button_opts bo{};
            bo.variant = CUI_BUTTON_GHOST;
            std::string label = "View all " +
                                std::to_string(data.memberTotalCount) +
                                " members";
            if (cui_button_ex(ui, label.c_str(), &bo))
                data.clickedInfoPane = 1;
        }
        cui_separator(ui);
    }

    // Tab strip (info.md §7.1, tabs presentation): the full panes
    // open as dialogs from here.
    {
        text(ui, "Info", CUI_FONT_MEDIUM, 13, CUI_COLOR_FOREGROUND, true,
             CUI_FILL);
        const char *panes[] = {"Members", "Stories", "Gifts",
                               "Stats", "Requests", "Downloads"};
        // Two rows of three: six ghost buttons do not fit the
        // inspector width in a single row (labels truncated). The
        // second row uses the short "Stats" label — "Statistics"
        // truncates even three-across.
        for (int r = 0; r < 2; r++) {
            cui_box row{};
            row.dir = CUI_ROW;
            row.width = CUI_FILL;
            row.gap = 6;
            cui_row_begin(ui, &row);
            for (int i = 0; i < 3; i++) {
                cui_button_opts bo{};
                bo.variant = CUI_BUTTON_GHOST;
                if (cui_button_ex(ui, panes[r * 3 + i], &bo))
                    data.clickedInfoPane = r * 3 + i + 1;
            }
            cui_box_end(ui);
        }
    }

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
        const char *emptyId = nullptr;  // null = no pack illustration
        switch (tab) {
            case 1: emptyId = "no-files";
                    emptyDesc = "No shared files in this chat."; break;
            case 2: emptyDesc = "No shared links in this chat."; break;
            case 3: emptyDesc = "No voice messages in this chat."; break;
            default: emptyId = "no-media";
                     emptyDesc = "No shared media in this chat."; break;
        }
        if (emptyId) {
            // Pack illustration + pack title; the site's own
            // description is kept as an override. No language
            // accessor reaches this inspector (English pack strings).
            (void)telim::fluid_assets::empty_state(
                ui, emptyId, telim::fluid_assets::dark_theme(ui), false,
                CUI_ICON_IMAGE, nullptr, emptyDesc);
        } else {
            // Links / voice have no pack empty-state id — keep CUI.
            cui_empty_opts eo{};
            eo.icon = CUI_ICON_IMAGE;
            eo.description = emptyDesc;
            cui_empty_state_ex(ui, "Nothing here yet", &eo);
        }
    }

    cui_box_end(ui);  // col
    return close;
}

}  // namespace fluid
