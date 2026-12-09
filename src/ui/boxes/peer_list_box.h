// Telim — PeerListBox: the generic searchable peer list (boxes/ tranche).
//
// Behaviour reference: tdesktop `Telegram/SourceFiles/boxes/
// peer_list_box.cpp` (2,999 lines) as documented in
// ~/workspace/analysis/tdesktop-review/boxes.md §29 (own words; no
// tdesktop code copied, tdesktop is GPLv3). What the note establishes:
//   * One box drives every picker in the app: a scrollable peer list
//     with a search field on top, section headers inside the list,
//     multi-select with checks, keyboard Down/Up/PageDown/PageUp/Enter,
//     and an optional A–Z side index. Callers plug a controller in that
//     decides the rows, the search, the selection rules and the footer.
//   * The box width is the controller's content width, height clamped to
//     a min/max; the search placeholder defaults to the participant
//     filter string; Esc clears the query when non-empty.
//
// Telim's shape follows that: filterPeers() is the (pure, testable)
// controller — rows + search + sections — and drawPeerListBox() is the
// box. Differences, all deliberate:
//   * Rows come from Session::chats() (the only enumerable peer source
//     in the foundation Session — peers_ has no list accessor; see the
//     LIMITS note in the .cpp). The caller may additionally pass peers
//     without a chat (e.g. from getContacts) via PeerListBoxOpts.
//   * No A–Z side index yet: CUI has no fisheye index widget, and the
//     list is short enough that section headers carry the navigation.
//     Deferred, not dropped — see the report.
//   * No keyboard navigation yet: CUI list keyboard nav needs an input
//     hook owned by main.cpp's frame; rows are clickable today.
//   * Single-select confirms on row click (the forward-to-chat flow);
//     multi-select toggles and confirms via the Confirm button.

#pragma once

#include <cui/cui.h>

#include <cstdint>
#include <string>
#include <vector>

#include "data/model.h"

namespace telim::boxes {

enum class PeerListMode { Single, Multi };

// Sections, in display order (boxes.md §29: section headers paint
// inside the list). Bots have no section of their own here — a bot chat
// is a Contact with isBot set, so the caller can badge it.
enum class PeerSection { Contacts = 0, Groups = 1, Channels = 2 };

struct PeerRow {
    int64_t id = 0;  // chat id (rows from chats) or peer id (extra peers)
    std::string name;
    std::string username;  // "" when none
    std::string subtitle;  // presence / member count, e.g. "online"
    PeerSection section = PeerSection::Contacts;
    bool isBot = false;
};

// Pure: which section a chat kind belongs to. Chat kinds come from
// Session (data::Chat::kind): "Chat" | "Group" | "Channel" | "Bot" |
// "Saved".
PeerSection sectionForChatKind(const std::string &kind);

// Pure: all rows the Session can offer, unfiltered, section-ordered.
// Built from Session::chats() — see the LIMITS note in the .cpp.
std::vector<PeerRow> peerRowsFromChats(const data::Session &session);
// Pure: rows from an explicit peer list (e.g. getContacts results).
std::vector<PeerRow> peerRowsFromPeers(const std::vector<data::Peer> &peers);
// Pure: filter rows by `query` (name/username substring,
// case-insensitive on ASCII) and sort section-first, then by name.
std::vector<PeerRow> filterPeerRows(std::vector<PeerRow> rows,
                                    const std::string &query);

// Pure, testable: the box's controller. `mode` is accepted for the
// caller's selection rules; it does not change filtering today (a
// future controller may restrict sections per mode — e.g. no channels
// when picking group members). Rows are section-ordered.
std::vector<PeerRow> filterPeers(const data::Session &session,
                                 const std::string &query, PeerListMode mode);
// Overload: also merge explicit peers (deduped by id; chat rows win).
std::vector<PeerRow> filterPeers(const data::Session &session,
                                 const std::string &query, PeerListMode mode,
                                 const std::vector<data::Peer> &extraPeers);
// Overload: filter an explicit peer list only (no chats).
std::vector<PeerRow> filterPeers(const std::vector<data::Peer> &peers,
                                 const std::string &query, PeerListMode mode);

// Mutable box state, owned by the caller (main.cpp) across frames.
struct PeerListBoxState {
    char query[128] = "";
    std::vector<int64_t> selectedIds;
    bool confirmed = false;
    bool cancelled = false;
    bool open = true;

    bool isSelected(int64_t id) const;
    // Single: replace the selection with `id`. Multi: toggle `id`.
    void toggleSelect(int64_t id, PeerListMode mode);
    void clearSelection();
};

struct PeerListBoxOpts {
    const char *title = "Select chat";
    const char *confirmLabel = "Select";
    const char *cancelLabel = "Cancel";
    const char *searchPlaceholder = "Search";
    PeerListMode mode = PeerListMode::Single;
    // Peers without a chat in the Session (e.g. from getContacts),
    // merged into the list. May be nullptr.
    const std::vector<data::Peer> *extraPeers = nullptr;
    bool showSections = true;
};

struct PeerListBoxResult {
    bool confirmed = false;
    bool cancelled = false;
    std::vector<int64_t> selectedIds;
};

// Render the box as a CUI modal dialog (same shape as kit::confirmBox:
// cui_dialog_begin + footer buttons). Call every frame while the box
// should be open. Returns the outcome of THIS frame: confirmed/cancelled
// are set only on the frame the user confirms/cancels; both false while
// the box is still open. In Single mode a row click selects AND confirms
// immediately; in Multi mode a row click toggles and the Confirm button
// confirms. Confirm is disabled while nothing is selected. The caller
// (main.cpp) opens the box for a real flow and acts on the result —
// this module never sends, forwards, or creates anything.
PeerListBoxResult drawPeerListBox(cui_ctx *ui, data::Session &session,
                                  PeerListBoxState &state,
                                  const PeerListBoxOpts &opts);

}  // namespace telim::boxes
