// Telim — PeerListBox. See peer_list_box.h.
//
// LIMITS (honest, for the parent/wiring agent):
//   * Rows come from Session::chats(). Session::peers_ (populated by
//     applyUser / applyPeerFromChat) has NO enumeration accessor in the
//     foundation model, so a contact with no chat in the list cannot be
//     offered unless the caller passes it via PeerListBoxOpts::extraPeers
//     (e.g. from a getContacts response). Adding a Session::peers()
//     accessor is a one-line model change for a later tranche — it was
//     NOT made here because the task allows only the reply-markup
//     extension to model.*.
//   * Mock data works: the mock seeder builds chats (Alice, Family
//     Group, Telegram News, BotFather, …), so the box is usable with
//     --mock with no live connection.
//   * No A–Z side index (boxes.md §41 fisheye index): CUI has no such
//     widget; section headers carry navigation for now.
//   * No keyboard navigation (Down/Up/Enter per boxes.md §29): CUI list
//     keyboard nav needs an input hook owned by the frame; rows are
//     clickable today.

#include "ui/boxes/peer_list_box.h"

#include <algorithm>
#include <cctype>

#include <cui/cui_icons.h>

namespace telim::boxes {

namespace {

std::string fold(const std::string &s) {
    std::string out = s;
    for (char &c : out) c = (char)std::tolower((unsigned char)c);
    return out;
}

bool containsFolded(const std::string &hay, const std::string &needle) {
    if (needle.empty()) return true;
    return fold(hay).find(fold(needle)) != std::string::npos;
}

const char *sectionLabel(PeerSection section) {
    switch (section) {
        case PeerSection::Contacts: return "CONTACTS";
        case PeerSection::Groups: return "GROUPS";
        case PeerSection::Channels: return "CHANNELS";
    }
    return "";
}

}  // namespace

PeerSection sectionForChatKind(const std::string &kind) {
    if (kind == "Group") return PeerSection::Groups;
    if (kind == "Channel") return PeerSection::Channels;
    return PeerSection::Contacts;  // "Chat", "Bot", "Saved", unknown
}

std::vector<PeerRow> peerRowsFromChats(const data::Session &session) {
    std::vector<PeerRow> rows;
    for (const data::Chat &c : session.chats()) {
        PeerRow row;
        row.id = c.id;
        row.name = c.title;
        row.subtitle = c.status;
        row.section = sectionForChatKind(c.kind);
        row.isBot = (c.kind == "Bot");
        const data::Peer *p = session.peer(c.id);
        if (p && !p->username.empty()) row.username = p->username;
        rows.push_back(row);
    }
    return rows;
}

std::vector<PeerRow> peerRowsFromPeers(const std::vector<data::Peer> &peers) {
    std::vector<PeerRow> rows;
    for (const data::Peer &p : peers) {
        PeerRow row;
        row.id = p.id;
        row.name = p.name;
        row.username = p.username;
        row.subtitle = p.status;
        row.isBot = p.isBot;
        switch (p.kind) {
            case data::Peer::Kind::Chat: row.section = PeerSection::Groups; break;
            case data::Peer::Kind::Channel: row.section = PeerSection::Channels; break;
            case data::Peer::Kind::User:
            default: row.section = PeerSection::Contacts; break;
        }
        rows.push_back(row);
    }
    return rows;
}

std::vector<PeerRow> filterPeerRows(std::vector<PeerRow> rows,
                                    const std::string &query) {
    if (!query.empty()) {
        rows.erase(std::remove_if(rows.begin(), rows.end(),
                                  [&](const PeerRow &r) {
                                      return !containsFolded(r.name, query) &&
                                             !containsFolded(r.username, query);
                                  }),
                   rows.end());
    }
    std::stable_sort(rows.begin(), rows.end(), [](const PeerRow &a, const PeerRow &b) {
        if (a.section != b.section) return (int)a.section < (int)b.section;
        return fold(a.name) < fold(b.name);
    });
    return rows;
}

std::vector<PeerRow> filterPeers(const data::Session &session,
                                 const std::string &query, PeerListMode mode) {
    (void)mode;  // accepted for the caller's selection rules; filtering
                 // does not depend on it today (see the header).
    return filterPeerRows(peerRowsFromChats(session), query);
}

std::vector<PeerRow> filterPeers(const data::Session &session,
                                 const std::string &query, PeerListMode mode,
                                 const std::vector<data::Peer> &extraPeers) {
    (void)mode;
    std::vector<PeerRow> rows = peerRowsFromChats(session);
    for (const PeerRow &extra : peerRowsFromPeers(extraPeers)) {
        bool dup = false;
        for (const PeerRow &r : rows)
            if (r.id == extra.id) dup = true;
        if (!dup) rows.push_back(extra);
    }
    return filterPeerRows(std::move(rows), query);
}

std::vector<PeerRow> filterPeers(const std::vector<data::Peer> &peers,
                                 const std::string &query, PeerListMode mode) {
    (void)mode;
    return filterPeerRows(peerRowsFromPeers(peers), query);
}

// ---------------------------------------------------------------- state
bool PeerListBoxState::isSelected(int64_t id) const {
    for (int64_t s : selectedIds)
        if (s == id) return true;
    return false;
}

void PeerListBoxState::toggleSelect(int64_t id, PeerListMode mode) {
    if (mode == PeerListMode::Single) {
        selectedIds.clear();
        selectedIds.push_back(id);
        return;
    }
    for (size_t i = 0; i < selectedIds.size(); i++) {
        if (selectedIds[i] == id) {
            selectedIds.erase(selectedIds.begin() + (long)i);
            return;
        }
    }
    selectedIds.push_back(id);
}

void PeerListBoxState::clearSelection() { selectedIds.clear(); }

// ---------------------------------------------------------------- render
PeerListBoxResult drawPeerListBox(cui_ctx *ui, data::Session &session,
                                  PeerListBoxState &state,
                                  const PeerListBoxOpts &opts) {
    PeerListBoxResult result;
    if (!ui || !state.open) return result;

    bool open = state.open;
    cui_dialog_opts do_{};
    do_.width = 480;
    if (!cui_dialog_begin(ui, opts.title ? opts.title : "Select chat", &open, &do_)) {
        // Closed via Esc / outside click / the corner X.
        state.open = false;
        state.cancelled = true;
        result.cancelled = true;
        return result;
    }
    state.open = open;

    // Search field (boxes.md §29: typing filters via the controller;
    // Esc clears the query when non-empty — CUI's search field is
    // clearable, which covers the Esc-clears case via its clear button).
    cui_input_opts io{};
    io.placeholder = opts.searchPlaceholder ? opts.searchPlaceholder : "Search";
    io.clearable = true;
    cui_search_ex(ui, "peer-list-search", state.query, sizeof state.query, &io);

    std::vector<PeerRow> rows;
    if (opts.extraPeers)
        rows = filterPeers(session, state.query, opts.mode, *opts.extraPeers);
    else
        rows = filterPeers(session, state.query, opts.mode);

    cui_scroll_opts sc{};
    sc.id = "peer-list-scroll";
    sc.width = CUI_FILL;
    sc.height = CUI_PX(320);
    cui_scroll_begin(ui, &sc);
    if (rows.empty()) {
        cui_muted(ui, state.query[0] != '\0' ? "No results" : "No chats yet");
    } else {
        PeerSection current = rows[0].section;
        bool firstSection = true;
        for (const PeerRow &row : rows) {
            if (opts.showSections && (firstSection || row.section != current)) {
                current = row.section;
                firstSection = false;
                cui_gap(ui, 6);
                cui_text_opts to{};
                to.font = CUI_FONT_BODY;
                to.size = 11;
                to.color = CUI_COLOR_TEXT_MUTED;
                cui_text_ex(ui, sectionLabel(row.section), &to);
            }
            bool checked = state.isSelected(row.id);
            // A checkbox row carries the visible check (boxes.md §29:
            // "Checked rows show a check"). The label shows the name
            // plus a bot badge; the username/subtitle is secondary text.
            std::string label = row.name;
            if (row.isBot) label += " (bot)";
            if (!row.username.empty()) label += " @" + row.username;
            bool next = checked;
            cui_check_opts co{};
            if (cui_checkbox_ex(ui, label.c_str(), &next, &co) || next != checked) {
                if (opts.mode == PeerListMode::Single) {
                    state.toggleSelect(row.id, opts.mode);
                    state.confirmed = true;
                    result.confirmed = true;
                    result.selectedIds = state.selectedIds;
                    // Close on confirm (single-select confirms on click).
                    state.open = false;
                    cui_scroll_end(ui);
                    cui_dialog_end(ui);
                    return result;
                }
                state.toggleSelect(row.id, opts.mode);
            }
            if (!row.subtitle.empty()) {
                cui_text_opts to{};
                to.font = CUI_FONT_BODY;
                to.size = 12;
                to.color = CUI_COLOR_TEXT_MUTED;
                cui_text_ex(ui, row.subtitle.c_str(), &to);
            }
        }
    }
    cui_scroll_end(ui);

    cui_dialog_footer_begin(ui);
    {
        cui_button_opts bo{};
        if (cui_button_ex(ui, opts.cancelLabel ? opts.cancelLabel : "Cancel", &bo)) {
            state.open = false;
            state.cancelled = true;
            result.cancelled = true;
        }
    }
    {
        cui_button_opts bo{};
        bo.variant = CUI_BUTTON_PRIMARY;
        bo.disabled = state.selectedIds.empty();
        if (cui_button_ex(ui, opts.confirmLabel ? opts.confirmLabel : "Select", &bo)) {
            state.open = false;
            state.confirmed = true;
            result.confirmed = true;
            result.selectedIds = state.selectedIds;
        }
    }
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);

    if (!state.open && !result.confirmed && !result.cancelled) {
        // Dialog closed without a button (e.g. Esc after the footer
        // was drawn): treat as cancelled.
        state.cancelled = true;
        result.cancelled = true;
    }
    return result;
}

}  // namespace telim::boxes
