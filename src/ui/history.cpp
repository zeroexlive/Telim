// Telim — history/: message list + composer. See history.h for the
// spec, the composer-location correction, and the model gaps.
// Fresh code on CUI v1.5.0; no tdesktop code.

#include "ui/history.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>

#include <cui/cui_icons.h>

#include "tdlib_client.h"
#include "ui/chat_helpers.h"
#include "ui/completion.h"
#include "ui/fluid_assets.h"
#include "ui/inline_bots.h"
#include "ui/kit.h"
#include "ui/menu.h"

namespace telim::history {

namespace {

std::string truncate(const std::string &s, size_t maxLen) {
    if (s.size() <= maxLen) return s;
    if (maxLen <= 3) return "...";
    return s.substr(0, maxLen - 3) + "...";
}

// Local-midnight day number for a unix timestamp (DST-safe enough for
// labels: the difference of two midnights is rounded to whole days).
long dayNumber(int64_t unixSeconds) {
    std::time_t t = (std::time_t)unixSeconds;
    std::tm local = *std::localtime(&t);
    local.tm_hour = 0;
    local.tm_min = 0;
    local.tm_sec = 0;
    local.tm_isdst = -1;
    std::time_t midnight = std::mktime(&local);
    return (long)(midnight / 86400);
}

std::string weekdayName(int64_t unixSeconds) {
    std::time_t t = (std::time_t)unixSeconds;
    std::tm local = *std::localtime(&t);
    char buf[32];
    std::strftime(buf, sizeof buf, "%A", &local);
    return buf;
}

std::string fullDate(int64_t unixSeconds) {
    std::time_t t = (std::time_t)unixSeconds;
    std::tm local = *std::localtime(&t);
    char buf[64];
    std::strftime(buf, sizeof buf, "%e %b %Y", &local);
    std::string out = buf;
    if (!out.empty() && out[0] == ' ') out.erase(out.begin());
    return out;
}

void text(cui_ctx *ui, const char *s, cui_font font, float size,
          cui_color color, bool nowrap, cui_size width) {
    cui_text_opts o{};
    o.font = font;
    o.size = size;
    o.color = color;
    o.nowrap = nowrap;
    o.width = width;
    cui_text_ex(ui, s, &o);
}

std::string fmtMediaSize(int64_t bytes) {
    if (bytes < 1024) return std::to_string(bytes) + " B";
    if (bytes < 1024 * 1024) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "%.1f KB", bytes / 1024.0);
        return buf;
    }
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.1f MB", bytes / (1024.0 * 1024.0));
    return buf;
}

std::string fmtMediaTime(int seconds) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%d:%02d", seconds / 60, seconds % 60);
    return buf;
}

// Media attachment row for one message (P2 media tranche). Drawn
// above the text bubble; the caption (if any) becomes the bubble
// text, so a photo without a caption shows no bubble at all.
void drawMediaAttachment(cui_ctx *ui, const data::Message &m,
                         HistoryState &state, HistoryAction &action) {
    const data::Message::Media &md = m.media;
    if (md.kind == "photo" || md.kind == "video" || md.kind == "animation" ||
        md.kind == "sticker" || md.kind == "videoNote") {
        cui_texture tex = 0;
        if (state.mediaThumbnailFor) tex = state.mediaThumbnailFor(ui, m);
        if (tex) {
            // Clickable thumbnail: a hoverable card reports clicks.
            std::string cardId = "media-thumb-" + std::to_string(m.chatId) +
                                 "-" + std::to_string(m.id);
            cui_card_opts co{};
            co.id = cardId.c_str();
            co.hoverable = true;
            co.muted = true;
            co.width = CUI_PX(260);
            int w = md.width > 0 ? md.width : 260;
            int h = md.height > 0 ? md.height : 180;
            co.height = CUI_PX(std::max(60.0f, std::min(220.0f, 260.0f * (float)h / (float)w)));
            if (cui_card_begin(ui, &co)) action.openMediaMessageId = m.id;
            cui_image_opts io{};
            io.width = CUI_FILL;
            io.height = CUI_FILL;
            cui_image_ex(ui, tex, &io);
            if (md.kind == "video" || md.kind == "animation" ||
                md.kind == "videoNote") {
                std::string dur = "▶ " + fmtMediaTime(md.duration);
                text(ui, dur.c_str(), CUI_FONT_BODY, 12,
                     CUI_COLOR_TEXT_SECONDARY, true, CUI_FILL);
            }
            cui_card_end(ui);
        } else {
            // Not downloaded (or no thumbnail): placeholder + download.
            cui_box row{};
            row.dir = CUI_ROW;
            row.width = CUI_FILL;
            row.gap = 8;
            row.align = CUI_ALIGN_CENTER;
            cui_row_begin(ui, &row);
            std::string label = md.kind == "photo"    ? "Photo"
                                : md.kind == "video"   ? "Video"
                                : md.kind == "animation" ? "GIF"
                                : md.kind == "sticker" ? "Sticker"
                                : md.kind == "videoNote" ? "Video message"
                                                        : "Media";
            text(ui, label.c_str(), CUI_FONT_BODY, 12,
                 CUI_COLOR_TEXT_SECONDARY, true, CUI_FIT);
            if (md.size > 0)
                text(ui, fmtMediaSize(md.size).c_str(), CUI_FONT_BODY, 12,
                     CUI_COLOR_TEXT_SECONDARY, true, CUI_FIT);
            if (md.isDownloadingActive && md.size > 0) {
                cui_progress_opts po{};
                cui_progress_ex(
                    ui, (float)md.downloadedSize / (float)md.size, &po);
                text(ui, "Downloading…", CUI_FONT_BODY, 12,
                     CUI_COLOR_TEXT_SECONDARY, true, CUI_FIT);
            } else {
                cui_button_opts bo{};
                bo.size = CUI_SIZE_SM;
                if (cui_button_ex(ui, "Download", &bo))
                    action.downloadMediaMessageId = m.id;
            }
            cui_box_end(ui);
        }
    } else if (md.kind == "voice" || md.kind == "audio") {
        cui_box row{};
        row.dir = CUI_ROW;
        row.width = CUI_FILL;
        row.gap = 8;
        row.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &row);
        cui_button_opts bo{};
        bo.size = CUI_SIZE_SM;
        if (cui_button_ex(ui, "▶", &bo)) action.playVoiceMessageId = m.id;
        // Waveform: TDLib voice_note.waveform is 5-bit samples (0..31);
        // songs without one get a flat placeholder.
        std::vector<float> peaks;
        peaks.reserve(md.waveform.empty() ? 40 : md.waveform.size());
        if (md.waveform.empty()) {
            peaks.assign(40, 0.3f);
        } else {
            for (uint8_t b : md.waveform) peaks.push_back(b / 31.0f);
        }
        float prog = 0;
        cui_waveform_opts wo{};
        wo.height = 32;
        std::string waveId = "wave-" + std::to_string(m.id);
        cui_waveform_ex(ui, waveId.c_str(), peaks.data(), (int)peaks.size(),
                        &prog, &wo);
        std::string label = fmtMediaTime(md.duration);
        if (md.kind == "audio" && !md.title.empty()) label = md.title + " · " + label;
        text(ui, label.c_str(), CUI_FONT_BODY, 12,
             CUI_COLOR_TEXT_SECONDARY, true, CUI_FIT);
        cui_box_end(ui);
    } else if (md.kind == "document") {
        cui_box row{};
        row.dir = CUI_ROW;
        row.width = CUI_FILL;
        row.gap = 8;
        row.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &row);
        // File-type icon from the Fluid pack, by the file's
        // extension; "📄" stays as the fallback when the texture is
        // unavailable (unknown extensions get the pack "unknown" icon).
        std::string ext;
        size_t dot = md.fileName.rfind('.');
        if (dot != std::string::npos) ext = md.fileName.substr(dot + 1);
        cui_texture ft = telim::fluid_assets::filetype_texture(
            ui, ext.c_str(), telim::fluid_assets::dark_theme(ui));
        if (ft) {
            cui_image_opts io{};
            io.width = CUI_PX(20);
            io.height = CUI_PX(20);
            cui_image_ex(ui, ft, &io);
        } else {
            text(ui, "📄", CUI_FONT_BODY, 14, CUI_COLOR_TEXT_SECONDARY, true,
                 CUI_FIT);
        }
        std::string name = md.fileName.empty() ? "Document" : md.fileName;
        text(ui, name.c_str(), CUI_FONT_BODY, 12, CUI_COLOR_FOREGROUND,
             true, CUI_FILL);
        if (md.size > 0)
            text(ui, fmtMediaSize(md.size).c_str(), CUI_FONT_BODY, 12,
                 CUI_COLOR_TEXT_SECONDARY, true, CUI_FIT);
        cui_button_opts bo{};
        bo.size = CUI_SIZE_SM;
        if (md.isLocal) {
            if (cui_button_ex(ui, "Open", &bo))
                action.openMediaMessageId = m.id;
        } else if (cui_button_ex(ui, "Download", &bo)) {
            action.downloadMediaMessageId = m.id;
        }
        cui_box_end(ui);
    }
}

}  // namespace

std::string formatDayLabel(int64_t unixSeconds, int64_t nowUnixSeconds) {
    if (unixSeconds <= 0) return "";
    long daysAgo = dayNumber(nowUnixSeconds) - dayNumber(unixSeconds);
    if (daysAgo == 0) return "Today";
    if (daysAgo == 1) return "Yesterday";
    if (daysAgo > 1 && daysAgo < 7) return weekdayName(unixSeconds);
    return fullDate(unixSeconds);
}

std::string formatDayLabel(int64_t unixSeconds) {
    return formatDayLabel(unixSeconds, (int64_t)std::time(nullptr));
}

std::string statusTextFor(const data::Message &message) {
    switch (message.status) {
        case data::Message::Status::Sending: return "Sending…";
        case data::Message::Status::Sent: return "Sent";
        case data::Message::Status::Read: return "Read";
        case data::Message::Status::Failed:
            return message.failError.empty()
                       ? "Failed"
                       : "Failed: " + message.failError;
    }
    return "";
}

const data::Message *findMessageInWindow(const data::Chat &chat,
                                         int64_t messageId) {
    if (messageId == 0) return nullptr;
    for (const data::Message &m : chat.messages)
        if (m.id == messageId) return &m;
    return nullptr;
}

std::vector<MessageView> buildMessageViews(const data::Chat &chat) {
    std::vector<MessageView> views;
    views.reserve(chat.messages.size());
    const data::Message *prev = nullptr;
    long prevDay = 0;
    for (size_t i = 0; i < chat.messages.size(); i++) {
        const data::Message &m = chat.messages[i];
        MessageView v;
        v.message = &m;
        long day = dayNumber(m.date);
        if (prev == nullptr || day != prevDay) {
            v.showDateDivider = true;
            v.dateLabel = formatDayLabel(m.date);
        }
        // Sender grouping: consecutive messages from the same sender
        // collapse the avatar/name; a new day breaks a group.
        bool continues = prev != nullptr && !v.showDateDivider &&
                         prev->senderId == m.senderId &&
                         prev->mine == m.mine;
        v.grouped = continues;
        v.showSender = !continues;
        bool nextContinues = false;
        if (i + 1 < chat.messages.size()) {
            const data::Message &n = chat.messages[i + 1];
            nextContinues = n.senderId == m.senderId && n.mine == m.mine &&
                            dayNumber(n.date) == day;
        }
        v.lastInGroup = !nextContinues;
        // Reply-quote lookup against the chat window (history.md §5:
        // reply-to resolution is a store lookup; a dangling id — the
        // quoted message is not loaded — leaves replyTo null and the
        // quote empty rather than inventing text).
        if (m.replyToId != 0) {
            v.replyTo = findMessageInWindow(chat, m.replyToId);
            if (v.replyTo) v.replyQuote = v.replyTo->text;
        }
        // Forwarded-from / edited / reactions now come from the model
        // (messageFromTl parses forward_info, edit_date and
        // interaction_info.reactions — 9 Dec 2026 integration).
        v.forwardedFrom = m.forwardedFrom;
        v.edited = m.edited;
        for (const data::Message::Reaction &r : m.reactions) {
            ReactionView rv;
            rv.emoji = r.emoji;
            rv.count = r.count;
            rv.mine = r.mine;
            v.reactions.push_back(rv);
        }
        v.statusText = statusTextFor(m);
        views.push_back(std::move(v));
        prev = &m;
        prevDay = day;
    }
    return views;
}

// ------------------------------------------------------------ draft helpers

void restoreDraftIntoState(data::Session &session, int64_t chatId,
                           HistoryState &state) {
    using telim::data::DraftKey;
    using telim::data::DraftKind;
    if (state.draftLoaded && state.draftChatId == chatId) return;
    if (state.editingMessageId != 0) {
        // Leaving the chat mid-edit abandons the edit: restore the
        // pre-edit draft into the buffer FIRST, so the save below
        // parks the real draft — not the edit text — as the Local
        // draft of the edited chat.
        cancelEditDraft(state);
    }
    if (state.draftLoaded && state.draftChatId != 0 &&
        state.draftChatId != chatId) {
        // Leaving a chat: park the buffer back as that chat's draft
        // before loading the new chat's.
        saveDraftFromState(session, state.draftChatId, state);
    }
    DraftKey key{DraftKind::Local, 0, 0};
    const data::Draft *draft = session.draft(chatId, key);
    std::snprintf(state.draftBuf, sizeof state.draftBuf, "%s",
                  draft ? draft->text.c_str() : "");
    // The reply target is parked in the per-chat draft too (see
    // saveDraftFromState): restore it, so a reply set in one chat
    // does not leak into the next chat as a same-id message there.
    state.replyToId = draft ? draft->replyToId : 0;
    state.draftChatId = chatId;
    state.draftLoaded = true;
}

void saveDraftFromState(data::Session &session, int64_t chatId,
                        const HistoryState &state) {
    using telim::data::Draft;
    using telim::data::DraftKey;
    using telim::data::DraftKind;
    if (chatId == 0) return;
    DraftKey key{DraftKind::Local, 0, 0};
    // An empty buffer clears the draft — unless a reply target is set:
    // a reply with no text typed yet is still a draft (the target must
    // survive leaving the chat; restoreDraftIntoState restores it).
    if (state.draftBuf[0] == '\0' && state.replyToId == 0) {
        session.clearDraft(chatId, key);
        return;
    }
    Draft draft;
    draft.text = state.draftBuf;
    draft.replyToId = state.replyToId;
    draft.date = (int64_t)std::time(nullptr);
    session.setDraft(chatId, key, std::move(draft));
}

void clearDraftForChat(data::Session &session, int64_t chatId,
                       HistoryState &state) {
    using telim::data::DraftKey;
    using telim::data::DraftKind;
    if (chatId != 0)
        session.clearDraft(chatId, DraftKey{DraftKind::Local, 0, 0});
    if (state.draftChatId == chatId) {
        state.draftBuf[0] = '\0';
        state.draftChatId = 0;
        state.draftLoaded = false;
    }
}

void beginEditDraft(HistoryState &state, int64_t chatId, int64_t messageId,
                    const std::string &messageText) {
    // Stash the composer's current draft BEFORE overwriting the buffer
    // with the message text.
    state.preEditDraft = state.draftBuf;
    state.editingMessageId = messageId;
    state.editingChatId = chatId;
    std::snprintf(state.draftBuf, sizeof state.draftBuf, "%s",
                  messageText.c_str());
}

void cancelEditDraft(HistoryState &state) {
    // Restore the pre-edit draft into the buffer (the Session Local
    // draft was never clobbered: saveDraftFromState is skipped while
    // editing, so the buffer is the only copy that matters here).
    std::snprintf(state.draftBuf, sizeof state.draftBuf, "%s",
                  state.preEditDraft.c_str());
    state.preEditDraft.clear();
    state.editingMessageId = 0;
    state.editingChatId = 0;
}

bool applyPinnedMessageResponse(HistoryState &state, int64_t chatId,
                                const Json &frame) {
    if (state.pinnedRequestExtra == 0) return false;
    const Json *extra = frame.find("@extra");
    if (!extra || extra->asInt() != state.pinnedRequestExtra) return false;
    std::string t = frame.tdType();
    if (t == "error") {
        // No pinned message in this chat: honest empty state, no bar.
        state.pinnedMessageId = 0;
        state.pinnedText.clear();
        state.pinnedRequestExtra = 0;
        return true;
    }
    if (t != "message") return false;
    if (const Json *cid = frame.find("chat_id")) {
        if (cid->asInt() != chatId) return false;
    }
    state.pinnedMessageId =
        frame.find("id") ? frame.find("id")->asInt() : 0;
    const Json *content = frame.find("content");
    state.pinnedText = content ? messageContentText(*content) : "";
    state.pinnedRequestExtra = 0;
    return true;
}

HistoryAction drawHistory(cui_ctx *ui, data::Session &session, int64_t chatId,
                          HistoryState &state, ApiWrap &api) {
    HistoryAction action;
    data::Chat *chat = session.chat(chatId);
    if (!chat) {
        // Pack illustration + pack title; the site's own description
        // is kept as an override. No language accessor reaches the
        // history view, so the English pack strings are used.
        // (Pack cta "Select chat" has no old action — its click does
        // nothing here.)
        (void)telim::fluid_assets::empty_state(
            ui, "no-chat", telim::fluid_assets::dark_theme(ui), false,
            CUI_ICON_MESSAGE_SQUARE, nullptr,
            "Pick a chat to see its messages.");
        return action;
    }

    // Load history once per chat (getChatHistory, 50 — history.md §5).
    if (!chat->historyLoaded && state.historyRequestedForChat != chatId) {
        api.requestHistory(chatId, 0, 50);
        state.historyRequestedForChat = chatId;
    }
    // Pinned message once per chat. The response lands in
    // applyPinnedMessageResponse (called from the update pump); until
    // it arrives there is honestly no bar.
    if (state.pinnedRequestedForChat != chatId) {
        state.pinnedRequestExtra = api.getChatPinnedMessage(chatId);
        state.pinnedRequestedForChat = chatId;
        state.pinnedMessageId = 0;
        state.pinnedText.clear();
        state.pinnedBarDismissed = false;
    }

    restoreDraftIntoState(session, chatId, state);

    // An edit in progress belongs to one chat: leaving it drops the
    // edit (the reply target, by contrast, is parked in the per-chat
    // draft by restoreDraftIntoState and restored on return).
    if (state.editingMessageId != 0 && state.editingChatId != chatId) {
        state.editingMessageId = 0;
        state.editingChatId = 0;
    }

    // In-chat search state belongs to one chat: switching chats
    // closes the search and clears the jump/highlight.
    if (state.searchChatId != chatId) {
        state.search = completion::ChatSearchState{};
        state.searchChatId = chatId;
        state.jumpToMessageId = 0;
        state.highlightMessageId = 0;
        state.jumpHistoryRequestedFor = 0;
    }

    // Pinned-message bar (history.md §2.5): one pinned message at a
    // time. Dismissable; Jump scrolls the history to it (completion
    // tranche: jump-to-message, shared with search + global search).
    if (state.pinnedMessageId != 0 && !state.pinnedText.empty() &&
        !state.pinnedBarDismissed) {
        cui_box bar{};
        bar.dir = CUI_ROW;
        bar.width = CUI_FILL;
        bar.height = CUI_PX(40);
        bar.gap = 8;
        bar.pad_x = 12;
        bar.align = CUI_ALIGN_CENTER;
        bar.bg = CUI_COLOR_SURFACE_MUTED;
        bar.radius = 8;
        cui_row_begin(ui, &bar);
        std::string pinned = "Pinned: " + truncate(state.pinnedText, 120);
        text(ui, pinned.c_str(), CUI_FONT_BODY, 12,
             CUI_COLOR_TEXT_SECONDARY, true, CUI_FILL);
        cui_button_opts jbo{};
        jbo.size = CUI_SIZE_SM;
        jbo.tooltip = "Jump to pinned message";
        if (cui_button_ex(ui, "Jump", &jbo))
            completion::requestJump(state.jumpToMessageId,
                                   state.highlightMessageId,
                                   state.pinnedMessageId);
        cui_button_opts xbo{};
        xbo.tooltip = "Hide pinned message";
        if (telim::fluid_assets::icon_button(ui, "close", CUI_ICON_X,
                                             telim::fluid_assets::dark_theme(ui),
                                             &xbo))
            state.pinnedBarDismissed = true;
        cui_box_end(ui);
    }

    // In-chat search bar (history-part-view.md §5: searchChatMessages).
    // Live search runs through ApiWrap when connected (debounced
    // 400 ms, like the inline-bot queries); offline / mock mode
    // searches the loaded window only.
    if (state.search.active) {
        cui_box sbar{};
        sbar.dir = CUI_ROW;
        sbar.width = CUI_FILL;
        sbar.gap = 8;
        sbar.pad_x = 4;
        sbar.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &sbar);
        int sev = cui_search_ex(ui, "history-search", state.search.query,
                                sizeof state.search.query, nullptr);
        if (sev & CUI_CHANGED) {
            std::string q = state.search.query;
            state.search.results = completion::searchInWindow(*chat, q);
            state.search.selected =
                state.search.results.empty() ? -1 : 0;
            state.search.live = false;
            state.searchLastChangeMs =
                (int64_t)std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch())
                    .count();
            if (!q.empty() && state.search.results.empty())
                state.highlightMessageId = 0;
            else if (!state.search.results.empty()) {
                state.highlightMessageId =
                    completion::searchCurrentMessageId(state.search);
                state.jumpToMessageId = state.highlightMessageId;
            }
        }
        // Debounced live request for the current query.
        if (state.connected && state.search.query[0] != '\0' &&
            std::string(state.search.query) !=
                state.search.lastRequestedQuery &&
            state.search.pendingExtra == 0) {
            int64_t nowMs =
                (int64_t)std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch())
                    .count();
            if (nowMs - state.searchLastChangeMs >= 400)
                completion::requestChatSearch(api, state.search, chatId);
        }
        std::string pos = completion::searchPositionLabel(state.search);
        if (!pos.empty())
            text(ui, pos.c_str(), CUI_FONT_BODY, 12,
                 CUI_COLOR_TEXT_SECONDARY, true, CUI_FIT);
        cui_button_opts pbo{};
        pbo.size = CUI_SIZE_SM;
        pbo.disabled = state.search.results.empty();
        if (cui_button_ex(ui, "↑", &pbo)) {
            completion::searchPrev(state.search);
            state.highlightMessageId =
                completion::searchCurrentMessageId(state.search);
            state.jumpToMessageId = state.highlightMessageId;
        }
        if (cui_button_ex(ui, "↓", &pbo)) {
            completion::searchNext(state.search);
            state.highlightMessageId =
                completion::searchCurrentMessageId(state.search);
            state.jumpToMessageId = state.highlightMessageId;
        }
        // Boxes-A: jump to a date (history-part-view.md §5: the search
        // bar's jump-to-date). Opens the calendar dialog; the first
        // open issues getChatMessageCalendar for this chat. Text label,
        // not an emoji: the CUI font renders colour emoji blank.
        cui_button_opts cbo{};
        cbo.size = CUI_SIZE_SM;
        cbo.tooltip = "Jump to date";
        if (cui_button_ex(ui, "Date", &cbo)) {
            state.calendar.open = true;
            state.calendar.chatId = chatId;
        }
        cui_button_opts xbo{};
        xbo.size = CUI_SIZE_SM;
        xbo.tooltip = "Close search";
        if (cui_button_ex(ui, "×", &xbo)) {
            state.search = completion::ChatSearchState{};
            state.highlightMessageId = 0;
            state.jumpToMessageId = 0;
        }
        cui_box_end(ui);
        // Results list: one row per match (snippet around the query).
        // Clicking a row jumps to that message.
        if (state.search.query[0] != '\0' &&
            !state.search.results.empty()) {
            cui_scroll_opts rsc{};
            rsc.id = "history-search-results";
            rsc.width = CUI_FILL;
            rsc.height = CUI_PX(120);
            rsc.pad = 4;
            cui_scroll_begin(ui, &rsc);
            for (size_t i = 0; i < state.search.results.size(); i++) {
                const completion::ChatSearchMatch &m =
                    state.search.results[i];
                std::string label = m.snippet;
                if (label.size() > 100) label = label.substr(0, 100) + "…";
                cui_button_opts rbo{};
                rbo.variant = CUI_BUTTON_GHOST;
                rbo.size = CUI_SIZE_SM;
                rbo.selected = (int)i == state.search.selected;
                if (cui_button_ex(ui, label.c_str(), &rbo)) {
                    state.search.selected = (int)i;
                    state.highlightMessageId = m.messageId;
                    state.jumpToMessageId = m.messageId;
                }
            }
            cui_scroll_end(ui);
        } else if (state.search.query[0] != '\0') {
            text(ui, "No matches in this chat.", CUI_FONT_BODY, 12,
                 CUI_COLOR_TEXT_SECONDARY, true, CUI_FILL);
        }
    }

    // Calendar jump dialog (boxes-A): drawn whenever it is open, even
    // outside search mode (the debug trigger opens it directly). The
    // first open issues getChatMessageCalendar; "Load earlier days"
    // pages with the oldest loaded message id. A picked day jumps to
    // that day's first message via the shared jump mechanism.
    if (state.calendar.open) {
        // Live only: in mock/offline mode there is no calendar to
        // fetch — the dialog shows its (empty) grid honestly, and the
        // debug trigger seeds mock days instead of calling TDLib.
        if (state.connected && !state.calendar.loaded &&
            state.calendar.pendingExtra == 0 &&
            state.calendar.error.empty())
            completion::requestCalendar(api, state.calendar, chatId, 0);
        int64_t target = completion::drawCalendarDialog(ui, state.calendar);
        if (state.calendar.loadMoreRequested) {
            state.calendar.loadMoreRequested = false;
            if (state.connected)
                completion::requestCalendar(
                    api, state.calendar, chatId,
                    state.calendar.oldestLoadedMessageId);
        }
        if (target != 0) {
            state.jumpToMessageId = target;
            state.highlightMessageId = target;
        }
    }

    // Message list.
    cui_scroll_opts sc{};
    sc.id = "history-messages";
    sc.width = CUI_FILL;
    sc.height = CUI_FILL;
    sc.pad = 16;
    sc.gap = 2;
    sc.fade_edges = true;
    cui_scroll_begin(ui, &sc);
    std::vector<MessageView> views = buildMessageViews(*chat);
    if (views.empty()) {
        cui_empty_opts eo{};
        eo.icon = CUI_ICON_MESSAGE_SQUARE;
        eo.description = "Send the first message below.";
        cui_empty_state_ex(ui, "No messages yet", &eo);
    }
    for (const MessageView &v : views) {
        const data::Message &m = *v.message;
        if (v.showDateDivider) cui_chat_divider(ui, v.dateLabel.c_str());
        // One identified wrapper per message: its rect (previous
        // frame's layout) is the right-click hit target, and its id is
        // the popover anchor. The wrapper is a hoverable CUI card, not
        // a plain box, because only components that set ui->last_id can
        // anchor a popover — and CUI chat bubbles are not hoverable
        // (no CUI_NF_INTERACTIVE on their nodes), so a context menu
        // anchored on a bubble can never open. The card is visually
        // near-invisible (muted surface ~ the chat background, 0.01
        // padding, no border); hoverable only adds the lift/shadow
        // affordance and makes the whole row the hot area. The wrapper
        // gap (2) matches the scroll gap it replaces between the
        // message's pieces.
        std::string wrapIdStr = "history-msg-wrap-" +
                                std::to_string(chatId) + "-" +
                                std::to_string(m.id);
        cui_id wrapId = cui_make_id(ui, wrapIdStr.c_str());
        cui_card_opts wrap{};
        wrap.id = wrapIdStr.c_str();
        wrap.width = CUI_FILL;
        wrap.gap = 2;
        wrap.pad = 0.01f;
        wrap.muted = true;
        wrap.hoverable = true;
        // Jump/search target: accent border (cui_card selected) so the
        // jumped-to message is visible after the scroll reveal.
        wrap.selected = (m.id != 0 && m.id == state.highlightMessageId);
        (void)cui_card_begin(ui, &wrap);  // clicked: ignored
        // Match marker above the bubble of the current search result.
        if (m.id != 0 && m.id == state.highlightMessageId) {
            std::string marker = "→ Jumped to this message";
            if (!state.search.results.empty() &&
                m.id == completion::searchCurrentMessageId(state.search))
                marker = "→ Match " +
                         completion::searchPositionLabel(state.search);
            text(ui, marker.c_str(), CUI_FONT_BODY, 11, CUI_COLOR_ACCENT,
                 true, CUI_FILL);
        }
        if (!v.forwardedFrom.empty()) {
            std::string fwd = "Forwarded from " + v.forwardedFrom;
            text(ui, fwd.c_str(), CUI_FONT_BODY, 11,
                 CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
        }
        if (v.replyTo) {
            std::string sender = "Someone";
            if (const data::Peer *peer =
                    session.peer(v.replyTo->senderId)) {
                if (!peer->name.empty()) sender = peer->name;
            }
            std::string quote = "↩ " + sender + ": " +
                                truncate(v.replyQuote, 100);
            text(ui, quote.c_str(), CUI_FONT_BODY, 11,
                 CUI_COLOR_TEXT_SECONDARY, true, CUI_FILL);
        }
        // Media attachment (P2 tranche): thumbnail / waveform /
        // document row above the bubble. The caption becomes the
        // bubble text, so a photo without a caption shows no bubble.
        if (m.hasMedia()) drawMediaAttachment(ui, m, state, action);
        std::string bubbleText = m.hasMedia() ? m.media.caption : m.text;
        if (v.edited) bubbleText += " (edited)";
        if (!bubbleText.empty()) {
            cui_chat_opts o{};
            o.mine = m.mine;
            o.author = (!m.mine && v.showSender) ? chat->title.c_str() : nullptr;
            std::string msgTime = telim::displayTime(m.date);
            o.time = msgTime.c_str();
            o.status = (m.mine && v.lastInGroup) ? v.statusText.c_str() : nullptr;
            o.grouped = v.grouped;
            o.last_in_group = v.lastInGroup;
            cui_chat_message_ex(ui, bubbleText.c_str(), &o);
        }
        // Bot inline keyboard attached to this message
        // (chat_helpers): inert while offline (connected == false).
        {
            chathelpers::KeyboardAction ka =
                chathelpers::drawInlineKeyboard(ui, m, state.connected);
            if (ka.pressed) {
                action.keyboardAction = ka;
                action.keyboardMessageId = m.id;
            }
        }
        if (!v.reactions.empty()) {
            cui_box rrow{};
            rrow.dir = CUI_ROW;
            rrow.width = CUI_FILL;
            rrow.gap = 6;
            cui_row_begin(ui, &rrow);
            for (const ReactionView &r : v.reactions) {
                char label[48];
                std::snprintf(label, sizeof label, "%s %d", r.emoji.c_str(),
                              r.count);
                text(ui, label, CUI_FONT_BODY, 12, CUI_COLOR_TEXT_SECONDARY,
                     true, CUI_FIT);
            }
            cui_box_end(ui);
        }
        if (m.status == data::Message::Status::Failed) {
            cui_box frow{};
            frow.dir = CUI_ROW;
            frow.width = CUI_FILL;
            frow.gap = 8;
            frow.align = CUI_ALIGN_CENTER;
            cui_row_begin(ui, &frow);
            text(ui, v.statusText.c_str(), CUI_FONT_BODY, 12,
                 CUI_COLOR_DANGER, true, CUI_FILL);
            cui_button_opts rbo{};
            rbo.variant = CUI_BUTTON_GHOST;
            rbo.size = CUI_SIZE_SM;
            rbo.icon = CUI_ICON_ROTATE_CCW;
            if (cui_button_ex(ui, "Retry", &rbo))
                action.retryMessageId = m.id;
            cui_box_end(ui);
        }
        cui_card_end(ui);  // message wrapper
        // Right-click menu (popover, hit-tested on the wrapper rect —
        // see the wrapper comment above). Reply is applied immediately
        // (the composer bar shows it next frame); every other action
        // is returned for main.cpp to execute via ApiWrap.
        {
            cui_rect r = cui_get_rect(ui, wrapId);
            cui_vec2 mp = cui_mouse_pos(ui);
            bool inside = r.w > 0 && r.h > 0 && mp.x >= r.x &&
                          mp.x <= r.x + r.w && mp.y >= r.y &&
                          mp.y <= r.y + r.h;
            std::string menuId = "history-msg-pop-" +
                                 std::to_string(chatId) + "-" +
                                 std::to_string(m.id);
            if (inside && cui_mouse_clicked(ui, CUI_MOUSE_RIGHT))
                cui_popover_open(ui, menuId.c_str());
            telim::menu::Menu menu =
                telim::menu::messageContextMenu(m, m.mine);
            int chosen =
                telim::menu::drawPopoverMenu(ui, menuId.c_str(), menu);
            if (chosen != 0) {
                action.contextMenuMessageId = m.id;
                action.menuAction = chosen;
                if (chosen == static_cast<int>(
                                  telim::menu::MenuAction::kReply)) {
                    action.replyToId = m.id;
                    state.replyToId = m.id;
                }
            }
        }
    }
    if (chat->typing) cui_typing_indicator(ui, chat->title.c_str());
    cui_scroll_end(ui);

    // Jump-to-message (completion tranche): one mechanism for search
    // results, the pinned bar and global-search rows. When the target
    // is in the loaded window, reveal its wrapper row (cui_scroll_
    // reveal scrolls the least distance to bring it into view, from
    // this frame's layout). When it is not loaded yet, page history
    // around it once (getChatHistory from the target id) and reveal
    // on the next frame when it lands.
    if (state.jumpToMessageId != 0) {
        const data::Message *target =
            findMessageInWindow(*chat, state.jumpToMessageId);
        if (target) {
            std::string wrapIdStr = "history-msg-wrap-" +
                                    std::to_string(chatId) + "-" +
                                    std::to_string(state.jumpToMessageId);
            cui_id rowId = cui_make_id(ui, wrapIdStr.c_str());
            cui_scroll_reveal(ui, "history-messages", rowId);
            state.jumpToMessageId = 0;
        } else if (state.jumpHistoryRequestedFor !=
                   state.jumpToMessageId) {
            state.jumpHistoryRequestedFor = state.jumpToMessageId;
            api.requestHistory(chatId, state.jumpToMessageId, 50);
        }
    }

    // Bot custom keyboard (replyMarkupShowKeyboard) above the composer,
    // from the newest message in the window that carries one.
    for (auto it = chat->messages.rbegin(); it != chat->messages.rend();
         ++it) {
        if (chathelpers::replyMarkupKind(it->replyMarkupJson) != "keyboard")
            continue;
        chathelpers::KeyboardAction ka =
            chathelpers::drawReplyKeyboard(ui, *it, state.connected);
        if (ka.pressed) {
            action.keyboardAction = ka;
            action.keyboardMessageId = it->id;
        }
        break;
    }

    // Reply-to bar in the composer (history.md §2.7): shows the quoted
    // message, clearable.
    if (state.replyToId != 0) {
        cui_box rbar{};
        rbar.dir = CUI_ROW;
        rbar.width = CUI_FILL;
        rbar.gap = 8;
        rbar.pad_x = 12;
        rbar.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &rbar);
        std::string label = "Replying to ";
        if (const data::Message *target =
                findMessageInWindow(*chat, state.replyToId))
            label += truncate(target->text, 80);
        else
            label += "a message";
        text(ui, label.c_str(), CUI_FONT_BODY, 12,
             CUI_COLOR_TEXT_SECONDARY, true, CUI_FILL);
        cui_button_opts xbo{};
        xbo.tooltip = "Cancel reply";
        if (telim::fluid_assets::icon_button(ui, "close", CUI_ICON_X,
                                             telim::fluid_assets::dark_theme(ui),
                                             &xbo))
            state.replyToId = 0;
        cui_box_end(ui);
    }

    // Edit bar: while editing a message, Enter saves into it
    // (sendIsEdit) instead of sending new. X cancels the edit.
    if (state.editingMessageId != 0) {
        cui_box ebar{};
        ebar.dir = CUI_ROW;
        ebar.width = CUI_FILL;
        ebar.gap = 8;
        ebar.pad_x = 12;
        ebar.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &ebar);
        text(ui, "Editing message — Enter to save", CUI_FONT_BODY, 12,
             CUI_COLOR_ACCENT, true, CUI_FILL);
        cui_button_opts xbo{};
        xbo.tooltip = "Cancel edit";
        if (telim::fluid_assets::icon_button(ui, "close", CUI_ICON_X,
                                             telim::fluid_assets::dark_theme(ui),
                                             &xbo)) {
            // Restore the composer's pre-edit draft (the edit text was
            // parked in the buffer only — the Session Local draft was
            // never clobbered while editing).
            cancelEditDraft(state);
        }
        cui_box_end(ui);
    }

    // Emoji/sticker picker panel (chat_helpers): opens above the
    // composer. An emoji choice appends to the draft buffer; a
    // per-sticker cell choice (boxes-A) is returned for main.cpp to
    // send via ApiWrap::sendSticker; a set-level choice (no
    // per-sticker data) still toasts. The GIF tab reads main.cpp's
    // GifTabState (live inline-bot results or mock rows) plus the
    // Session's saved animations (boxes-A); a GIF choice is returned
    // for main.cpp to send via sendInlineQueryResultMessage (inline)
    // or ApiWrap::sendAnimation (saved).
    if (state.pickerOpen) {
        chathelpers::GifTabInput gifInput;
        const chathelpers::GifTabInput *gifPtr = nullptr;
        if (state.gifTab) {
            const std::vector<inline_bots::InlineResult> *results =
                completion::gifResultsFor(*state.gifTab,
                                          state.picker.search);
            gifInput.results = results;
            gifInput.loading = state.gifTab->pendingExtra != 0;
            // The inline query id lives on the cached InlineResults
            // (not on InlineQueryState) — look it up for this query.
            const inline_bots::CacheEntry *entry =
                inline_bots::queryCacheLookup(state.gifTab->query,
                                              state.picker.search);
            gifInput.queryId =
                entry ? entry->results.inlineQueryId : 0;
            gifInput.botUserId = state.gifTab->botUserId;
            // Boxes-A: saved GIFs from the Session (getSavedAnimations
            // response, or the mock seed).
            gifInput.saved = &session.savedAnimations();
            gifInput.savedLoading = state.gifTab->savedPendingExtra != 0;
            gifPtr = &gifInput;
        }
        chathelpers::PickerChoice choice = chathelpers::drawEmojiPicker(
            ui, session, state.picker, session.stickerSetIds(), gifPtr);
        if (choice.chosen) {
            if (choice.isGif) {
                action.gifChosen = true;
                action.gifResultId = choice.gifResultId;
                action.gifQueryId = gifInput.queryId;
                action.gifBotUserId = gifInput.botUserId;
            } else if (choice.isSavedGif) {
                action.savedGifChosen = true;
                action.savedGifFileId = choice.savedGifFileId;
            } else if (choice.isSticker && choice.stickerFileId != 0) {
                action.stickerChosen = true;
                action.stickerFileId = choice.stickerFileId;
                action.stickerEmoji = choice.stickerEmoji;
            } else if (!choice.isSticker) {
                size_t len = std::strlen(state.draftBuf);
                if (len + choice.emoji.size() < sizeof state.draftBuf) {
                    std::strcat(state.draftBuf, choice.emoji.c_str());
                    // While editing, the buffer holds edit text — do
                    // not let it clobber the Session Local draft.
                    if (state.editingMessageId == 0)
                        saveDraftFromState(session, chatId, state);
                }
                chathelpers::noteRecentEmoji(state.picker, choice.emoji);
            } else {
                cui_toast_ex(ui,
                             "Sticker sets open fully once per-sticker "
                             "data exists (P2)",
                             nullptr);
            }
            state.pickerOpen = false;
        }
    }

    // Composer row: attach + emoji buttons, the multi-line composer,
    // a Send button and the send-options ("...") menu. The composer is
    // a CUI textarea (history-part-view.md §2.3: multi-line field
    // with Enter-to-send). CUI's textarea inserts "\n" on plain Enter
    // as well as Shift+Enter and only submits on Ctrl+Enter, so the
    // Enter-sends contract is restored here: snapshot the buffer
    // first; when Enter arrives without Shift/Ctrl, strip the one
    // newline the textarea just inserted and treat the frame as a
    // send (completion::stripInsertedNewline). Shift+Enter keeps its
    // newline; Ctrl+Enter submits via CUI_SUBMITTED.
    cui_box crow{};
    crow.dir = CUI_ROW;
    crow.width = CUI_FILL;
    crow.gap = 8;
    crow.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &crow);
    cui_button_opts abo{};
    abo.tooltip = "Attach files";
    // Attach button — pack paperclip; "+" stays as the CUI fallback
    // (the CUI font has no paperclip glyph; 📎 renders blank).
    if (telim::fluid_assets::icon_button(ui, "attach", "+",
                                         telim::fluid_assets::dark_theme(ui),
                                         &abo))
        action.attachRequested = true;
    cui_button_opts ebo{};
    ebo.tooltip = "Emoji and stickers";
    ebo.selected = state.pickerOpen;
    // Pack emoji icon; "😀" stays as the CUI fallback.
    if (telim::fluid_assets::icon_button(ui, "emoji", "😀",
                                         telim::fluid_assets::dark_theme(ui),
                                         &ebo))
        state.pickerOpen = !state.pickerOpen;
    std::string composerBefore = state.draftBuf;
    cui_input_opts tio{};
    tio.placeholder = state.editingMessageId != 0 ? "Edit message"
                                                  : "Message";
    tio.height = completion::composerHeightFor(state.draftBuf);
    int ev = cui_textarea_ex(ui, "history-composer", state.draftBuf,
                             sizeof state.draftBuf, &tio);
    bool enterPressed = cui_key_pressed(ui, CUI_KEY_ENTER);
    int mods = cui_key_mods(ui);
    bool shiftHeld = (mods & CUI_MOD_SHIFT) != 0;
    bool primHeld = (mods & CUI_MOD_PRIMARY) != 0;
    bool submit = (ev & CUI_SUBMITTED) != 0;  // Ctrl+Enter
    if (!submit && enterPressed && !shiftHeld && !primHeld) {
        // Plain Enter: undo the textarea's inserted newline and send.
        std::string stripped;
        if (completion::stripInsertedNewline(composerBefore,
                                             state.draftBuf, stripped)) {
            std::snprintf(state.draftBuf, sizeof state.draftBuf, "%s",
                          stripped.c_str());
            submit = true;
        }
    }
    cui_button_opts sbo{};
    sbo.variant = CUI_BUTTON_PRIMARY;
    sbo.tooltip = "Send (Enter)";
    sbo.disabled = state.draftBuf[0] == '\0';
    // Text "Send" stays: the composer send is a word label, not an
    // icon slot, so the pack send icon is not wired here (no label
    // changes in this tranche). If the design wants an icon send
    // button, that is a separate UI decision.
    if (cui_button_ex(ui, "Send", &sbo)) submit = true;
    // Send-options menu (menu/menu_send.cpp FillSendMenu rows 1-3):
    // silent send, schedule, send when online. The choice is returned
    // for main.cpp — the menu never sends anything itself.
    cui_button_opts mbo{};
    mbo.tooltip = "Send options";
    // Send-options menu ("..." — the ⋯ glyph is not in the CUI font).
    if (cui_button_ex(ui, "...", &mbo))
        cui_popover_open(ui, "history-send-options");
    int sendChoice = telim::menu::drawPopoverMenu(
        ui, "history-send-options",
        telim::menu::sendOptionsMenu(state.editingMessageId == 0, true));
    if (sendChoice != 0) action.sendMenuAction = sendChoice;
    cui_box_end(ui);
    // While editing, the buffer holds edit text — typing must not
    // clobber the Session Local draft (the pre-edit draft is stashed
    // in preEditDraft and restored on cancel).
    if (ev & CUI_CHANGED && state.editingMessageId == 0)
        saveDraftFromState(session, chatId, state);
    if (submit && state.draftBuf[0] != '\0') {
        bool isEdit = state.editingMessageId != 0;
        action.sendText = state.draftBuf;
        action.sendReplyToId = state.replyToId;
        action.sendIsEdit = isEdit;
        action.sendEditMessageId = state.editingMessageId;
        if (isEdit) {
            // The edit is sent; the composer's pre-edit draft comes
            // back (it was never the text that was sent).
            std::string back = state.preEditDraft;
            state.preEditDraft.clear();
            state.editingMessageId = 0;
            std::snprintf(state.draftBuf, sizeof state.draftBuf, "%s",
                          back.c_str());
            saveDraftFromState(session, chatId, state);
        } else {
            clearDraftForChat(session, chatId, state);
        }
        state.replyToId = 0;
        state.editingMessageId = 0;
        state.preEditDraft.clear();
    }

    // Autocomplete popup (chat_helpers::suggest): @ mentions from the
    // session's peers and the chats themselves, : emoji shortcodes.
    // Bot commands need the bot's command list (P2). Rendered under
    // the composer; a click replaces the trigger word in the draft.
    // (Below the composer in this tranche — CUI draws the column in
    // order; moving it above the field is P2 polish.)
    {
        std::vector<data::Peer> peers = session.peers();
        for (const data::Chat &c : session.chats()) {
            bool known = false;
            for (const data::Peer &p : peers)
                if (p.id == c.id) known = true;
            if (known) continue;
            data::Peer p;
            p.id = c.id;
            p.name = c.title;
            p.isBot = c.kind == "Bot";
            peers.push_back(p);
        }
        chathelpers::AutocompleteResult ac = chathelpers::suggest(
            state.draftBuf, std::strlen(state.draftBuf), peers, {}, {});
        if (ac.kind != chathelpers::TriggerKind::None &&
            !ac.matches.empty()) {
            cui_box apop{};
            apop.dir = CUI_COLUMN;
            apop.width = CUI_FILL;
            apop.gap = 2;
            apop.pad = 4;
            apop.bg = CUI_COLOR_SURFACE;
            apop.radius = 8;
            cui_column_begin(ui, &apop);
            for (const chathelpers::AutocompleteCandidate &cand :
                 ac.matches) {
                cui_button_opts bo{};
                bo.variant = CUI_BUTTON_GHOST;
                bo.size = CUI_SIZE_SM;
                if (cui_button_ex(ui, cand.display.c_str(), &bo)) {
                    std::string buf = state.draftBuf;
                    buf.replace(ac.replaceStart,
                                ac.replaceEnd - ac.replaceStart,
                                cand.insertText);
                    std::snprintf(state.draftBuf, sizeof state.draftBuf,
                                  "%s", buf.c_str());
                    saveDraftFromState(session, chatId, state);
                    break;
                }
            }
            cui_box_end(ui);
        }
    }
    return action;
}

}  // namespace telim::history
