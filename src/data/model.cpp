// Telim — data model implementation. See model.h for the design and the
// review citations. All TDLib object shapes below follow td_api.tl
// v1.8.71 (field names verified by grep, 9 Dec 2026).

#include "model.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <random>

#include "tdlib_client.h"

namespace telim::data {

namespace {

// Read a field the way TDLib's JSON interface emits it: int53 ids arrive
// as numbers, int64 ids as strings; Json::asInt handles both.
int64_t fieldInt(const Json &o, const char *key, int64_t fallback = 0) {
    const Json *v = o.find(key);
    return v ? v->asInt(fallback) : fallback;
}

std::string fieldStr(const Json &o, const char *key) {
    const Json *v = o.find(key);
    return v ? v->asString() : std::string();
}

bool fieldBool(const Json &o, const char *key, bool fallback = false) {
    const Json *v = o.find(key);
    return v ? v->asBool(fallback) : fallback;
}

std::string presenceText(const Json &user) {
    const Json *st = user.find("status");
    if (!st || !st->isObject()) return "";
    std::string t = st->tdType();
    if (t == "userStatusOnline") return "online";
    if (t == "userStatusRecently") return "last seen recently";
    if (t == "userStatusLastWeek") return "last seen within a week";
    if (t == "userStatusLastMonth") return "last seen within a month";
    if (t == "userStatusOffline")
        return "last seen " + displayTime(fieldInt(*st, "was_online"));
    return "";
}

std::string chatKindFromTl(const Json &chat, int64_t myUserId) {
    const Json *type = chat.find("type");
    std::string t = type ? type->tdType() : "";
    if (t == "chatTypePrivate") {
        const Json *uid = type ? type->find("user_id") : nullptr;
        if (uid && uid->asInt() == myUserId) return "Saved";
        return "Chat";
    }
    if (t == "chatTypeBasicGroup") return "Group";
    if (t == "chatTypeSupergroup") {
        const Json *ch = type ? type->find("is_channel") : nullptr;
        return (ch && ch->asBool()) ? "Channel" : "Group";
    }
    if (t == "chatTypeSecret") return "Chat";
    return "Chat";
}

}  // namespace

// ---------------------------------------------------------------- event bus
int EventBus::subscribe(Handler handler) {
    int token = nextToken_++;
    handlers_[token] = std::move(handler);
    return token;
}

void EventBus::unsubscribe(int token) { handlers_.erase(token); }

void EventBus::publish(const Event &event) {
    // Copy: a handler may subscribe/unsubscribe while publishing.
    auto copy = handlers_;
    for (const auto &kv : copy) kv.second(event);
}

// ---------------------------------------------------------------- folders
bool ChatFolder::contains(int64_t chatId) const {
    // Excluded wins over included/pinned: a chat on the excluded list
    // is never in the folder (fixed 9 Dec 2026 — the old version only
    // checked inclusion, so chatMatchesFolder had to check exclusions
    // separately; it still does, harmlessly).
    for (int64_t id : excludedChatIds)
        if (id == chatId) return false;
    for (int64_t id : includedChatIds)
        if (id == chatId) return true;
    for (int64_t id : pinnedChatIds)
        if (id == chatId) return true;
    return false;
}

// ---------------------------------------------------------------- premium limits
int64_t PremiumLimits::value(const std::string &defaultKey,
                             const std::string &premiumKey,
                             int64_t defaultFallback, int64_t premiumFallback,
                             bool isPremium) const {
    if (!options) return isPremium ? premiumFallback : defaultFallback;
    auto find = [&](const std::string &key, int64_t fallback) {
        auto it = options->find(key);
        return it == options->end() ? fallback : it->second.asInt(fallback);
    };
    return isPremium ? find(premiumKey, premiumFallback)
                      : find(defaultKey, defaultFallback);
}

int64_t PremiumLimits::channels(bool p) const {
    return value("channels_limit_default", "channels_limit_premium", 500, 1000, p);
}
int64_t PremiumLimits::savedGifs(bool p) const {
    return value("saved_gifs_limit_default", "saved_gifs_limit_premium", 200, 400, p);
}
int64_t PremiumLimits::favedStickers(bool p) const {
    return value("stickers_faved_limit_default", "stickers_faved_limit_premium", 5, 10, p);
}
int64_t PremiumLimits::dialogFilters(bool p) const {
    return value("dialog_filters_limit_default", "dialog_filters_limit_premium", 10, 30, p);
}
int64_t PremiumLimits::pinnedDialogs(bool p) const {
    return value("dialogs_pinned_limit_default", "dialogs_pinned_limit_premium", 5, 10, p);
}
int64_t PremiumLimits::captionLength(bool p) const {
    return value("caption_length_limit_default", "caption_length_limit_premium", 1024, 2048, p);
}
int64_t PremiumLimits::messageLength(bool p) const {
    return value("message_length_limit_default", "message_length_limit_premium", 4096, 8192, p);
}
int64_t PremiumLimits::aboutLength(bool p) const {
    return value("about_length_limit_default", "about_length_limit_premium", 70, 140, p);
}
int64_t PremiumLimits::storyCaptionLength(bool p) const {
    return value("story_caption_length_limit_default",
                 "story_caption_length_limit_premium", 200, 2048, p);
}
int64_t PremiumLimits::storiesSentWeekly(bool p) const {
    return value("stories_sent_weekly_limit_default",
                 "stories_sent_weekly_limit_premium", 7, 70, p);
}
int64_t PremiumLimits::storiesSentMonthly(bool p) const {
    return value("stories_sent_monthly_limit_default",
                 "stories_sent_monthly_limit_premium", 30, 300, p);
}

// ---------------------------------------------------------------- session
Session::Session() { limits_.options = &options_; }

const Peer *Session::peer(int64_t id) const {
    auto it = peers_.find(id);
    return it == peers_.end() ? nullptr : &it->second;
}

std::vector<Peer> Session::peers() const {
    std::vector<Peer> out;
    out.reserve(peers_.size());
    for (const auto &kv : peers_) out.push_back(kv.second);
    return out;
}

std::vector<int64_t> Session::stickerSetIds() const {
    std::vector<int64_t> out;
    out.reserve(stickerSets_.size());
    for (const auto &kv : stickerSets_) out.push_back(kv.first);
    return out;
}

void Session::applyUser(const Json &user) {
    Peer p;
    p.id = fieldInt(user, "id");
    if (p.id == 0) return;
    p.kind = Peer::Kind::User;
    std::string first = fieldStr(user, "first_name");
    std::string last = fieldStr(user, "last_name");
    p.name = first;
    if (!last.empty()) {
        if (!p.name.empty()) p.name += " ";
        p.name += last;
    }
    const Json *names = user.find("usernames");
    if (names) {
        const Json *active = names->find("active_usernames");
        if (active && active->isArray() && !active->arr.empty())
            p.username = active->arr[0].asString();
    }
    const Json *type = user.find("type");
    std::string t = type ? type->tdType() : "";
    p.isBot = (t == "userTypeBot");
    p.isPremium = type ? fieldBool(*type, "is_premium") : false;
    p.isContact = fieldBool(user, "is_contact");
    p.isSelf = (p.id == myUserId_);
    p.status = presenceText(user);
    p.accentColorId = fieldInt(user, "accent_color_id");
    auto it = peers_.find(p.id);
    bool changed = it == peers_.end() || it->second.name != p.name ||
                   it->second.status != p.status || it->second.isBot != p.isBot;
    peers_[p.id] = p;
    if (changed)
        bus_.publish(Event{EventType::PeerUpdated, p.id, 0, 0, ""});
}

void Session::applyUserStatus(int64_t userId, const Json &status) {
    auto it = peers_.find(userId);
    if (it == peers_.end()) return;
    Json fake = Json::makeObj();
    fake.set("status", status);
    it->second.status = presenceText(fake);
    bus_.publish(Event{EventType::PeerUpdated, userId, 0, 0, ""});
}

void Session::applyPeerFromChat(const Json &chat) {
    const Json *type = chat.find("type");
    if (!type || type->tdType() != "chatTypePrivate") return;
    const Json *uid = type->find("user_id");
    if (!uid) return;
    int64_t id = uid->asInt();
    if (id == 0) return;
    Peer &p = peers_[id];  // create-or-return (data.md §4.1)
    p.id = id;
    p.kind = Peer::Kind::User;
    p.name = fieldStr(chat, "title");
    p.isSelf = (id == myUserId_);
}

Chat *Session::findChat(int64_t id) {
    for (Chat &c : chats_)
        if (c.id == id) return &c;
    return nullptr;
}

Chat *Session::chat(int64_t id) { return findChat(id); }

const Chat *Session::chat(int64_t id) const {
    for (const Chat &c : chats_)
        if (c.id == id) return &c;
    return nullptr;
}

void Session::addChat(Chat c) {
    if (c.id == 0) return;
    Chat *old = findChat(c.id);
    if (old) {
        *old = std::move(c);
        bus_.publish(Event{EventType::ChatUpdated, old->id, 0, 0, ""});
    } else {
        int64_t id = c.id;
        chats_.push_back(std::move(c));
        bus_.publish(Event{EventType::ChatAdded, id, 0, 0, ""});
    }
}

void Session::upsertChat(const Json &chat) {
    Chat c;
    c.id = fieldInt(chat, "id");
    if (c.id == 0) return;
    c.title = fieldStr(chat, "title");
    c.kind = chatKindFromTl(chat, myUserId_);
    c.unread = (int)fieldInt(chat, "unread_count");
    c.unreadMentions = (int)fieldInt(chat, "unread_mention_count");
    c.unreadReactions = (int)fieldInt(chat, "unread_reaction_count");
    c.unreadPollVotes = (int)fieldInt(chat, "unread_poll_vote_count");
    c.lastReadOutbox = fieldInt(chat, "last_read_outbox_message_id");
    c.lastReadInbox = fieldInt(chat, "last_read_inbox_message_id");
    const Json *lm = chat.find("last_message");
    if (lm && lm->isObject()) {
        const Json *content = lm->find("content");
        c.lastText = content ? messageContentText(*content) : "";
        c.lastTime = displayTime(fieldInt(*lm, "date"));
    }
    const Json *pos = chat.find("positions");
    if (pos && pos->isArray()) {
        for (const Json &p : pos->arr) {
            const Json *list = p.find("list");
            std::string lt = list ? list->tdType() : "";
            if (lt == "chatListMain") {
                c.pinned = fieldBool(p, "is_pinned");
                c.order = fieldInt(p, "order");
            } else if (lt == "chatListArchive") {
                c.archived = true;
            }
        }
    }
    // Mute: chatNotificationSettings.mute_for (seconds left; 0 = unmuted).
    const Json *ns = chat.find("notification_settings");
    if (ns && ns->isObject()) {
        int64_t muteFor = fieldInt(*ns, "mute_for");
        if (muteFor > 0) {
            c.mute = Chat::Mute::Muted;
            c.muteUntil =
                (int64_t)std::chrono::system_clock::to_time_t(
                    std::chrono::system_clock::now()) +
                muteFor;
        } else {
            c.mute = Chat::Mute::Unmuted;
        }
    }
    const Json *dm = chat.find("draft_message");
    if (dm && dm->isObject()) {
        const Json *content = dm->find("content");
        if (content) {
            const Json *text = content->find("text");
            if (text) {
                const Json *t = text->find("text");
                if (t) c.cloudDraftText = t->asString();
            }
        }
    }
    Chat *old = findChat(c.id);
    if (old) {
        // Keep the message window and history flag; refresh the rest.
        std::vector<Message> keep = std::move(old->messages);
        bool loaded = old->historyLoaded;
        bool typing = old->typing;
        *old = std::move(c);
        old->messages = std::move(keep);
        old->historyLoaded = loaded;
        old->typing = typing;
        bus_.publish(Event{EventType::ChatUpdated, old->id, 0, 0, ""});
    } else {
        int64_t id = c.id;
        chats_.push_back(std::move(c));
        bus_.publish(Event{EventType::ChatAdded, id, 0, 0, ""});
    }
    applyPeerFromChat(chat);
}

void Session::applyChatPosition(int64_t chatId, const Json &position) {
    Chat *c = findChat(chatId);
    if (!c) return;
    const Json *list = position.find("list");
    std::string lt = list ? list->tdType() : "";
    if (lt == "chatListMain") {
        c->pinned = fieldBool(position, "is_pinned");
        c->order = fieldInt(position, "order");
        c->archived = false;
    } else if (lt == "chatListArchive") {
        c->archived = true;
        c->pinned = fieldBool(position, "is_pinned");
        c->order = fieldInt(position, "order");
    }
    // chatListFolder positions belong to a folder list, not the main
    // list: the chat stays visible in its folder; nothing to change here.
    bus_.publish(Event{EventType::ChatPositionChanged, chatId, 0, 0, ""});
}

void Session::applyLastMessage(int64_t chatId, const Json &lastMessage,
                               const Json &positions) {
    Chat *c = findChat(chatId);
    if (!c) return;
    const Json *content = lastMessage.find("content");
    c->lastText = content ? messageContentText(*content) : "";
    c->lastTime = displayTime(fieldInt(lastMessage, "date"));
    if (positions.isArray()) {
        for (const Json &p : positions.arr) applyChatPosition(chatId, p);
    }
    moveChatToTop(chatId);
    bus_.publish(Event{EventType::ChatLastMessage, chatId, 0, 0, ""});
}

void Session::applyChatReadInbox(int64_t chatId, int64_t lastReadInboxId,
                                 int unreadCount) {
    Chat *c = findChat(chatId);
    if (!c) return;
    c->lastReadInbox = lastReadInboxId;
    c->unread = unreadCount;
    bus_.publish(Event{EventType::ChatRead, chatId, 0, 0, ""});
}

void Session::applyChatReadOutbox(int64_t chatId, int64_t lastReadOutboxId) {
    Chat *c = findChat(chatId);
    if (!c) return;
    c->lastReadOutbox = lastReadOutboxId;
    for (Message &m : c->messages) {
        if (m.mine && m.id != 0 && m.id <= lastReadOutboxId &&
            m.status == Message::Status::Sent)
            m.status = Message::Status::Read;
    }
    bus_.publish(Event{EventType::ChatUpdated, chatId, 0, 0, ""});
}

void Session::applyChatUnreadCounts(int64_t chatId, int unread, int mentions,
                                    int reactions, int pollVotes) {
    Chat *c = findChat(chatId);
    if (!c) return;
    c->unread = unread;
    c->unreadMentions = mentions;
    c->unreadReactions = reactions;
    c->unreadPollVotes = pollVotes;
    bus_.publish(Event{EventType::ChatRead, chatId, 0, 0, ""});
}

void Session::setUnreadMentions(int64_t chatId, int count) {
    Chat *c = findChat(chatId);
    if (!c) return;
    c->unreadMentions = count;
    bus_.publish(Event{EventType::ChatRead, chatId, 0, 0, ""});
}

void Session::setUnreadReactions(int64_t chatId, int count) {
    Chat *c = findChat(chatId);
    if (!c) return;
    c->unreadReactions = count;
    bus_.publish(Event{EventType::ChatRead, chatId, 0, 0, ""});
}

void Session::setUnreadPollVotes(int64_t chatId, int count) {
    Chat *c = findChat(chatId);
    if (!c) return;
    c->unreadPollVotes = count;
    bus_.publish(Event{EventType::ChatRead, chatId, 0, 0, ""});
}

void Session::setChatTitle(int64_t chatId, const std::string &title) {
    Chat *c = findChat(chatId);
    if (!c) return;
    c->title = title;
    bus_.publish(Event{EventType::ChatUpdated, chatId, 0, 0, ""});
}

void Session::moveChatToTop(int64_t chatId) {
    for (size_t i = 0; i < chats_.size(); i++) {
        if (chats_[i].id == chatId) {
            if (i == 0) return;
            Chat moved = std::move(chats_[i]);
            chats_.erase(chats_.begin() + (long)i);
            chats_.insert(chats_.begin(), std::move(moved));
            return;
        }
    }
}

void Session::removeChat(int64_t chatId) {
    for (size_t i = 0; i < chats_.size(); i++) {
        if (chats_[i].id == chatId) {
            chats_.erase(chats_.begin() + (long)i);
            bus_.publish(Event{EventType::ChatRemoved, chatId, 0, 0, ""});
            return;
        }
    }
}

int32_t Session::nextSendingId() {
    static std::mt19937 rng{std::random_device{}()};
    static std::uniform_int_distribution<int32_t> dist{1, INT32_MAX};
    int32_t id = 0;
    while (id == 0) id = dist(rng);
    return id;
}

int64_t Session::nextTempId() { return nextTempId_--; }

Session::LocalEcho Session::insertLocalMessage(int64_t chatId,
                                               const std::string &text,
                                               const std::string &kind) {
    Chat *c = findChat(chatId);
    LocalEcho echo;
    if (!c) return echo;
    Message m;
    m.id = nextTempId();
    m.sendingId = nextSendingId();
    m.chatId = chatId;
    m.senderId = myUserId_;
    m.mine = true;
    m.text = text;
    m.kind = kind;
    m.date = (int64_t)std::chrono::system_clock::to_time_t(
        std::chrono::system_clock::now());
    m.status = Message::Status::Sending;
    echo.tempId = m.id;
    echo.sendingId = m.sendingId;
    sendingToTemp_[m.sendingId] = m.id;
    if ((int)c->messages.size() >= kMaxMessages) c->messages.erase(c->messages.begin());
    c->messages.push_back(m);
    updateLastFromMessage(*c, m);
    bus_.publish(Event{EventType::MessageAdded, chatId, m.id, m.sendingId, ""});
    return echo;
}

bool Session::adoptEchoIds(int64_t chatId,
                           const std::vector<int64_t> &tempIds,
                           const std::vector<int64_t> &serverIds) {
    if (tempIds.size() != serverIds.size()) return false;
    Chat *c = findChat(chatId);
    if (!c) return false;
    for (size_t i = 0; i < tempIds.size(); i++) {
        bool found = false;
        for (Message &m : c->messages) {
            if (m.id == tempIds[i]) {
                m.id = serverIds[i];
                m.status = Message::Status::Sending;
                found = true;
                break;
            }
        }
        if (!found) return false;
    }
    bus_.publish(Event{EventType::MessageUpdated, chatId, 0, 0, ""});
    return true;
}

bool Session::failLocalMessage(int64_t tempId, const std::string &error) {
    for (Chat &c : chats_) {
        for (Message &m : c.messages) {
            if (m.id == tempId) {
                m.status = Message::Status::Failed;
                m.failError = error;
                bus_.publish(Event{EventType::MessageSendFailed, c.id, m.id,
                                   m.sendingId, error});
                return true;
            }
        }
    }
    return false;
}

bool Session::failLocalMessageBySendingId(int32_t sendingId,
                                          const std::string &error) {
    auto it = sendingToTemp_.find(sendingId);
    if (it == sendingToTemp_.end()) return false;
    return failLocalMessage(it->second, error);
}

Message Session::messageFromTl(const Json &m) {
    Message out;
    out.id = fieldInt(m, "id");
    out.chatId = fieldInt(m, "chat_id");
    out.mine = fieldBool(m, "is_outgoing");
    // NOTE (fixed 9 Dec 2026, core-messaging tranche): the TDLib
    // `message` field is `sender_id` (td_api.tl:3970), not
    // `message_sender_id` — that name belongs to the `chat` object
    // (td_api.tl:4396). The old name left Message::senderId always 0.
    const Json *sender = m.find("sender_id");
    if (sender && sender->isObject()) {
        if (sender->tdType() == "messageSenderUser")
            out.senderId = fieldInt(*sender, "user_id");
        else if (sender->tdType() == "messageSenderChat")
            out.senderId = fieldInt(*sender, "chat_id");
    }
    const Json *content = m.find("content");
    out.text = content ? messageContentText(*content) : "";
    out.kind = content ? content->tdType() : "";
    out.date = fieldInt(m, "date");
    const Json *reply = m.find("reply_to");
    if (reply && reply->isObject() &&
        reply->tdType() == "messageReplyToMessage")
        out.replyToId = fieldInt(*reply, "message_id");
    // Bot reply markup: keep the raw object (inline keyboard or custom
    // keyboard); empty when absent or null. Stored as JSON text so the
    // UI layer can parse it without another TDLib round trip.
    const Json *markup = m.find("reply_markup");
    if (markup && !markup->isNull()) out.replyMarkupJson = markup->dump();
    // Forwarded-from name (td_api.tl:3740 messageForwardInfo; origins
    // at 3670-3684): resolve the origin peer's display name where the
    // Session knows it, else the author signature / hidden-user name.
    const Json *fwd = m.find("forward_info");
    if (fwd && fwd->isObject()) {
        const Json *origin = fwd->find("origin");
        if (origin && origin->isObject()) {
            std::string t = origin->tdType();
            if (t == "messageOriginUser") {
                int64_t uid = fieldInt(*origin, "sender_user_id");
                const Peer *p = peer(uid);
                out.forwardedFrom = (p && !p->name.empty()) ? p->name : "";
            } else if (t == "messageOriginHiddenUser") {
                out.forwardedFrom = fieldStr(*origin, "sender_name");
            } else if (t == "messageOriginChat") {
                std::string sig = fieldStr(*origin, "author_signature");
                const Peer *p = peer(fieldInt(*origin, "sender_chat_id"));
                out.forwardedFrom =
                    !sig.empty() ? sig : (p ? p->name : "");
            } else if (t == "messageOriginChannel") {
                std::string sig = fieldStr(*origin, "author_signature");
                const Peer *p = peer(fieldInt(*origin, "chat_id"));
                out.forwardedFrom =
                    !sig.empty() ? sig : (p ? p->name : "");
            }
        }
    }
    out.edited = fieldInt(m, "edit_date") != 0;
    // Reactions (td_api.tl:3762 messageReaction, 3777
    // messageInteractionInfo): emoji type only — custom-emoji and paid
    // reactions have no renderable glyph in this tranche.
    const Json *inter = m.find("interaction_info");
    if (inter && inter->isObject()) {
        const Json *reacts = inter->find("reactions");
        if (reacts && reacts->isObject()) {
            const Json *arr = reacts->find("reactions");
            if (arr && arr->isArray()) {
                for (const Json &r : arr->arr) {
                    const Json *type = r.find("type");
                    if (!type || !type->isObject() ||
                        type->tdType() != "reactionTypeEmoji")
                        continue;
                    Message::Reaction mr;
                    mr.emoji = fieldStr(*type, "emoji");
                    mr.count = (int)fieldInt(r, "total_count");
                    mr.mine = fieldBool(r, "is_chosen");
                    if (!mr.emoji.empty()) out.reactions.push_back(mr);
                }
            }
        }
    }
    if (out.mine) {
        const Chat *c = chat(out.chatId);
        int64_t lastRead = c ? c->lastReadOutbox : 0;
        out.status = (out.id != 0 && out.id <= lastRead)
                         ? Message::Status::Read
                         : Message::Status::Sent;
    }
    // A message still being sent carries sending_state pending with the
    // app-chosen sending_id; the caller matches it to the local echo.
    const Json *state = m.find("sending_state");
    if (state && state->isObject() &&
        state->tdType() == "messageSendingStatePending") {
        out.sendingId = (int32_t)fieldInt(*state, "sending_id");
        out.status = Message::Status::Sending;
    } else if (state && state->isObject() &&
               state->tdType() == "messageSendingStateFailed") {
        out.status = Message::Status::Failed;
        const Json *err = state->find("error");
        if (err) out.failError = fieldStr(*err, "message");
    }
    return out;
}

void Session::updateLastFromMessage(Chat &c, const Message &m) {
    c.lastText = m.text;
    c.lastTime = displayTime(m.date);
}

bool Session::applySentMessageResponse(const Json &message) {
    const Json *state = message.find("sending_state");
    if (!state || !state->isObject() ||
        state->tdType() != "messageSendingStatePending")
        return false;
    int32_t sendingId = (int32_t)fieldInt(*state, "sending_id");
    auto it = sendingToTemp_.find(sendingId);
    if (it == sendingToTemp_.end()) return false;
    int64_t tempId = it->second;
    int64_t chatId = fieldInt(message, "chat_id");
    Chat *c = findChat(chatId);
    if (!c) return false;
    for (Message &m : c->messages) {
        if (m.id == tempId) {
            m.id = fieldInt(message, "id");
            m.date = fieldInt(message, "date");
            m.status = Message::Status::Sending;
            bus_.publish(Event{EventType::MessageUpdated, chatId, m.id,
                               sendingId, ""});
            return true;
        }
    }
    return false;
}

int32_t Session::applyMessageSendSucceeded(int64_t oldMessageId,
                                           const Json &message) {
    int64_t chatId = fieldInt(message, "chat_id");
    Chat *c = findChat(chatId);
    if (!c) return 0;
    for (Message &m : c->messages) {
        if (m.id == oldMessageId) {
            int32_t sendingId = m.sendingId;
            Message real = messageFromTl(message);
            real.sendingId = sendingId;
            m = std::move(real);
            m.status = Message::Status::Sent;
            sendingToTemp_.erase(sendingId);
            if (c->messages.empty() || c->messages.back().id == m.id)
                updateLastFromMessage(*c, m);
            bus_.publish(Event{EventType::MessageSendSucceeded, chatId, m.id,
                               sendingId, ""});
            return sendingId;
        }
    }
    return 0;
}

int32_t Session::applyMessageSendFailed(int64_t oldMessageId,
                                        const Json &message,
                                        const Json &error) {
    int64_t chatId = fieldInt(message, "chat_id");
    Chat *c = findChat(chatId);
    if (!c) return 0;
    for (Message &m : c->messages) {
        if (m.id == oldMessageId) {
            m.status = Message::Status::Failed;
            m.failError = fieldStr(error, "message");
            bus_.publish(Event{EventType::MessageSendFailed, chatId, m.id,
                               m.sendingId, m.failError});
            return m.sendingId;
        }
    }
    return 0;
}

void Session::applyNewMessage(const Json &message, bool chatOpen) {
    int64_t chatId = fieldInt(message, "chat_id");
    Chat *c = findChat(chatId);
    if (!c) return;
    Message m = messageFromTl(message);
    if (m.id == 0) return;
    // Own message still sending: match the local echo by sending_id and
    // adopt the temporary server id (same match as
    // applySentMessageResponse; the update may arrive first).
    if (m.mine && m.sendingId != 0) {
        auto it = sendingToTemp_.find(m.sendingId);
        if (it != sendingToTemp_.end()) {
            for (Message &ex : c->messages) {
                if (ex.id == it->second) {
                    ex.id = m.id;
                    ex.date = m.date;
                    ex.status = Message::Status::Sending;
                    bus_.publish(Event{EventType::MessageUpdated, chatId,
                                       ex.id, m.sendingId, ""});
                    return;
                }
            }
        }
    }
    // Fallback for echoes without a sending_id (mock mode): same text.
    if (m.mine) {
        for (Message &ex : c->messages) {
            if (ex.id < 0 && ex.text == m.text) {
                ex.id = m.id;
                ex.date = m.date;
                ex.status = m.status;
                updateLastFromMessage(*c, ex);
                bus_.publish(Event{EventType::MessageUpdated, chatId, ex.id,
                                   0, ""});
                return;
            }
        }
    }
    for (const Message &ex : c->messages)
        if (ex.id != 0 && ex.id == m.id) return;  // duplicate delivery
    if ((int)c->messages.size() >= kMaxMessages) c->messages.erase(c->messages.begin());
    c->messages.push_back(m);
    updateLastFromMessage(*c, m);
    if (!m.mine && !chatOpen) c->unread++;
    bus_.publish(Event{EventType::MessageAdded, chatId, m.id, 0, ""});
    if (!m.mine) moveChatToTop(chatId);
}

void Session::applyMessageContent(int64_t chatId, int64_t messageId,
                                  const Json &newContent) {
    Chat *c = findChat(chatId);
    if (!c) return;
    std::string txt = messageContentText(newContent);
    for (Message &m : c->messages) {
        if (m.id == messageId) {
            m.text = txt;
            bus_.publish(
                Event{EventType::MessageUpdated, chatId, messageId, 0, ""});
            break;
        }
    }
    if (!c->messages.empty() && c->messages.back().id == messageId)
        c->lastText = txt;
}

void Session::applyDeleteMessages(int64_t chatId,
                                  const std::vector<int64_t> &ids) {
    Chat *c = findChat(chatId);
    if (!c) return;
    for (int64_t id : ids) {
        auto &msgs = c->messages;
        auto it = std::remove_if(msgs.begin(), msgs.end(),
                                 [&](const Message &m) { return m.id == id; });
        if (it != msgs.end()) {
            msgs.erase(it, msgs.end());
            bus_.publish(
                Event{EventType::MessageRemoved, chatId, id, 0, ""});
        }
    }
    if (!c->messages.empty()) updateLastFromMessage(*c, c->messages.back());
}

void Session::applyMessageEdited(int64_t chatId, int64_t messageId,
                                 const Json & /*content*/) {
    // updateMessageEdited carries no content — the new text arrives via
    // updateMessageContent. This only re-publishes so the UI refreshes.
    if (findChat(chatId))
        bus_.publish(
            Event{EventType::MessageUpdated, chatId, messageId, 0, ""});
}

void Session::applyHistoryPage(int64_t chatId, const Json &messages) {
    Chat *c = findChat(chatId);
    if (!c || !messages.isArray()) return;
    c->messages.clear();
    // TDLib returns newest first; display oldest first.
    for (auto rit = messages.arr.rbegin(); rit != messages.arr.rend(); ++rit)
        c->messages.push_back(messageFromTl(*rit));
    c->historyLoaded = true;
    if (!c->messages.empty()) updateLastFromMessage(*c, c->messages.back());
    bus_.publish(Event{EventType::MessageAdded, chatId, 0, 0, ""});
}

void Session::addMessage(int64_t chatId, Message m) {
    Chat *c = findChat(chatId);
    if (!c) return;
    m.chatId = chatId;
    if ((int)c->messages.size() >= kMaxMessages) c->messages.erase(c->messages.begin());
    c->messages.push_back(m);
    updateLastFromMessage(*c, m);
    bus_.publish(Event{EventType::MessageAdded, chatId, m.id, 0, ""});
}

// ---------------------------------------------------------------- drafts
void Session::setDraft(int64_t chatId, const DraftKey &key, Draft draft) {
    drafts_[chatId][key] = std::move(draft);
    bus_.publish(Event{EventType::DraftChanged, chatId, 0, 0, ""});
}

const Draft *Session::draft(int64_t chatId, const DraftKey &key) const {
    auto it = drafts_.find(chatId);
    if (it == drafts_.end()) return nullptr;
    auto jt = it->second.find(key);
    return jt == it->second.end() ? nullptr : &jt->second;
}

void Session::clearDraft(int64_t chatId, const DraftKey &key) {
    auto it = drafts_.find(chatId);
    if (it == drafts_.end()) return;
    if (it->second.erase(key) > 0)
        bus_.publish(Event{EventType::DraftChanged, chatId, 0, 0, ""});
}

void Session::applyCloudDraft(int64_t chatId, const Json &draftMessage) {
    Chat *c = findChat(chatId);
    if (!c) return;
    Draft d;
    const Json *content = draftMessage.find("content");
    if (content) {
        const Json *text = content->find("text");
        if (text) {
            const Json *t = text->find("text");
            if (t) d.text = t->asString();
        }
        const Json *reply = draftMessage.find("reply_to");
        if (reply && reply->isObject())
            d.replyToId = fieldInt(*reply, "message_id");
    }
    d.date = (int32_t)fieldInt(draftMessage, "date");
    c->cloudDraftText = d.text;
    DraftKey key;
    key.kind = DraftKind::Cloud;
    drafts_[chatId][key] = std::move(d);
    bus_.publish(Event{EventType::DraftChanged, chatId, 0, 0, ""});
}

void Session::clearCloudDraft(int64_t chatId) {
    Chat *c = findChat(chatId);
    if (c) c->cloudDraftText.clear();
    DraftKey key;
    key.kind = DraftKind::Cloud;
    clearDraft(chatId, key);
}

// ---------------------------------------------------------------- folders
void Session::setFolder(ChatFolder folder) {
    int32_t id = folder.id;
    folders_[id] = std::move(folder);
    bus_.publish(Event{EventType::FolderChanged, 0, 0, 0, ""});
}

const ChatFolder *Session::folder(int32_t id) const {
    auto it = folders_.find(id);
    return it == folders_.end() ? nullptr : &it->second;
}

void Session::applyChatFolder(const Json &folderObj) {
    ChatFolder f;
    f.id = (int32_t)fieldInt(folderObj, "id");
    f.name = fieldStr(folderObj, "name");
    const Json *icon = folderObj.find("icon");
    if (icon) f.iconEmoji = fieldStr(*icon, "emoji");
    f.colorId = (int32_t)fieldInt(folderObj, "color_id");
    f.isShareable = fieldBool(folderObj, "is_shareable");
    auto fillIds = [&](const char *key, std::vector<int64_t> &out) {
        const Json *arr = folderObj.find(key);
        if (arr && arr->isArray())
            for (const Json &v : arr->arr) out.push_back(v.asInt());
    };
    fillIds("pinned_chat_ids", f.pinnedChatIds);
    fillIds("included_chat_ids", f.includedChatIds);
    fillIds("excluded_chat_ids", f.excludedChatIds);
    f.excludeMuted = fieldBool(folderObj, "exclude_muted");
    f.excludeRead = fieldBool(folderObj, "exclude_read");
    f.excludeArchived = fieldBool(folderObj, "exclude_archived");
    f.includeContacts = fieldBool(folderObj, "include_contacts");
    f.includeNonContacts = fieldBool(folderObj, "include_non_contacts");
    f.includeBots = fieldBool(folderObj, "include_bots");
    f.includeGroups = fieldBool(folderObj, "include_groups");
    f.includeChannels = fieldBool(folderObj, "include_channels");
    setFolder(std::move(f));
}

// ---------------------------------------------------------------- stickers / stories / bots
void Session::setStickerSet(const Json &setObj) {
    StickerSet s;
    s.id = fieldInt(setObj, "id");
    if (s.id == 0) return;
    s.title = fieldStr(setObj, "title");
    s.name = fieldStr(setObj, "name");
    const Json *type = setObj.find("sticker_type");
    s.stickerType = type ? type->tdType() : "";
    s.isInstalled = fieldBool(setObj, "is_installed");
    s.isArchived = fieldBool(setObj, "is_archived");
    s.isOfficial = fieldBool(setObj, "is_official");
    const Json *stickers = setObj.find("stickers");
    s.count = (stickers && stickers->isArray()) ? (int)stickers->arr.size() : 0;
    stickerSets_[s.id] = s;
    bus_.publish(Event{EventType::StickerSetUpdated, 0, s.id, 0, ""});
}

const StickerSet *Session::stickerSet(int64_t id) const {
    auto it = stickerSets_.find(id);
    return it == stickerSets_.end() ? nullptr : &it->second;
}

void Session::applyActiveStories(int64_t chatId, const Json &activeStories) {
    const Json *stories = activeStories.find("stories");
    if (!stories || !stories->isArray()) return;
    auto &byId = stories_[chatId];
    byId.clear();
    for (const Json &info : stories->arr) {
        Story s;
        s.chatId = chatId;
        const Json *story = info.find("story");
        if (story) {
            s.id = (int32_t)fieldInt(*story, "id");
            s.date = fieldInt(*story, "date");
            s.expiresAt = fieldInt(*story, "expires_at");
            const Json *content = story->find("content");
            s.mediaKind = content ? content->tdType() : "";
        } else {
            s.id = (int32_t)fieldInt(info, "id");
        }
        s.isRead = fieldBool(info, "is_read");
        if (s.id != 0) byId[s.id] = s;
    }
    bus_.publish(Event{EventType::StoryUpdated, chatId, 0, 0, ""});
}

const Story *Session::story(int64_t chatId, int32_t storyId) const {
    auto it = stories_.find(chatId);
    if (it == stories_.end()) return nullptr;
    auto jt = it->second.find(storyId);
    return jt == it->second.end() ? nullptr : &jt->second;
}

void Session::setStealthMode(int64_t enabledTill, int64_t cooldownTill) {
    stealth_.enabledTill = enabledTill;
    stealth_.cooldownTill = cooldownTill;
    bus_.publish(Event{EventType::StoryUpdated, 0, 0, 0, ""});
}

void Session::setBotInfo(int64_t userId, BotInfo info) {
    bots_[userId] = std::move(info);
    bus_.publish(Event{EventType::PeerUpdated, userId, 0, 0, ""});
}

const BotInfo *Session::botInfo(int64_t userId) const {
    auto it = bots_.find(userId);
    return it == bots_.end() ? nullptr : &it->second;
}

// ---------------------------------------------------------------- options
void Session::applyOption(const std::string &name, const Json &value) {
    // updateOption carries an OptionValue wrapper object
    // (optionValueInteger / Boolean / String / Empty) — unwrap it so
    // optionInt() reads the plain value.
    Json stored = value;
    if (value.isObject()) {
        std::string t = value.tdType();
        const Json *v = value.find("value");
        if ((t == "optionValueInteger" || t == "optionValueBoolean" ||
             t == "optionValueString") &&
            v)
            stored = *v;
        else if (t == "optionValueEmpty")
            stored = Json();
    }
    options_[name] = stored;
    limits_.options = &options_;
    bus_.publish(Event{EventType::OptionChanged, 0, 0, 0, name});
}

int64_t Session::optionInt(const std::string &name, int64_t fallback) const {
    auto it = options_.find(name);
    return it == options_.end() ? fallback : it->second.asInt(fallback);
}

// ---------------------------------------------------------------- lifecycle
void Session::clear() {
    peers_.clear();
    chats_.clear();
    drafts_.clear();
    folders_.clear();
    stickerSets_.clear();
    stories_.clear();
    bots_.clear();
    options_.clear();
    sendingToTemp_.clear();
    myUserId_ = 0;
    isPremium_ = false;
    stealth_ = StealthMode{};
    nextTempId_ = -1;
    bus_.publish(Event{EventType::SessionCleared, 0, 0, 0, ""});
}

}  // namespace telim::data
