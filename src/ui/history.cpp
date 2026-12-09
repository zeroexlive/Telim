// Telim — history/: message list + composer. See history.h for the
// spec, the composer-location correction, and the model gaps.
// Fresh code on CUI v1.5.0; no tdesktop code.

#include "ui/history.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>

#include <cui/cui_icons.h>

#include "tdlib_client.h"
#include "ui/chat_helpers.h"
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
        text(ui, "📄", CUI_FONT_BODY, 14, CUI_COLOR_TEXT_SECONDARY, true,
             CUI_FIT);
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
        cui_empty_opts eo{};
        eo.icon = CUI_ICON_MESSAGE_SQUARE;
        eo.description = "Pick a chat to see its messages.";
        cui_empty_state_ex(ui, "No chat selected", &eo);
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

    // Pinned-message bar (history.md §2.5): one pinned message at a
    // time. Dismissable; jumping to the message needs scroll-to-message
    // support, deferred to P2.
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
        cui_button_opts xbo{};
        xbo.tooltip = "Hide pinned message";
        if (cui_icon_button_ex(ui, CUI_ICON_X, &xbo))
            state.pinnedBarDismissed = true;
        cui_box_end(ui);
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
        (void)cui_card_begin(ui, &wrap);  // clicked: ignored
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
        if (cui_icon_button_ex(ui, CUI_ICON_X, &xbo)) state.replyToId = 0;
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
        if (cui_icon_button_ex(ui, CUI_ICON_X, &xbo)) {
            // Restore the composer's pre-edit draft (the edit text was
            // parked in the buffer only — the Session Local draft was
            // never clobbered while editing).
            cancelEditDraft(state);
        }
        cui_box_end(ui);
    }

    // Emoji/sticker picker panel (chat_helpers): opens above the
    // composer. An emoji choice appends to the draft buffer; a sticker
    // set choice is reported, not sent — per-sticker cells are not
    // rendered yet (P2 media work), so there is nothing to send.
    if (state.pickerOpen) {
        chathelpers::PickerChoice choice = chathelpers::drawEmojiPicker(
            ui, session, state.picker, session.stickerSetIds());
        if (choice.chosen) {
            if (!choice.isSticker) {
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

    // Composer row: emoji button + field. The text is returned, never
    // sent here (main.cpp calls ApiWrap::sendText — local echo first).
    cui_box crow{};
    crow.dir = CUI_ROW;
    crow.width = CUI_FILL;
    crow.gap = 8;
    crow.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &crow);
    cui_button_opts ebo{};
    ebo.tooltip = "Emoji and stickers";
    ebo.selected = state.pickerOpen;
    if (cui_button_ex(ui, "😀", &ebo)) state.pickerOpen = !state.pickerOpen;
    kit::FieldOpts fo{};
    fo.placeholder = "Message";
    int ev = kit::field(ui, "history-composer", state.draftBuf,
                        sizeof state.draftBuf, fo);
    cui_box_end(ui);
    // While editing, the buffer holds edit text — typing must not
    // clobber the Session Local draft (the pre-edit draft is stashed
    // in preEditDraft and restored on cancel).
    if (ev & CUI_CHANGED && state.editingMessageId == 0)
        saveDraftFromState(session, chatId, state);
    if ((ev & CUI_SUBMITTED) && state.draftBuf[0] != '\0') {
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
