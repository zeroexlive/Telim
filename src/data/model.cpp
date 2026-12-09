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
    if (t == "chatTypeSecret") return "Secret";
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
    // Secret chats: the chat type carries the secret_chat_id
    // (chatTypeSecret, td_api.tl:4207).
    const Json *ctype = chat.find("type");
    if (ctype && ctype->tdType() == "chatTypeSecret") {
        if (const Json *scid = ctype->find("secret_chat_id"))
            c.secretChatId = (int32_t)scid->asInt();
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

// ---------------------------------------------------------------- media parsing
// All shapes below follow td_api.tl v1.8.71 (verified by grep, 9 Dec 2026):
//   messagePhoto:3765  photo:photo sizes:photoSize photo:file
//   messageVideo:3793  video:file thumbnail:thumbnail width height
//     duration supports_streaming has_stickers is_secret
//   messageDocument:3802  document:file thumbnail file_name mime_type
//   messageAudio:3782  audio:file duration title performer
//     album_cover_thumbnail
//   messageVoiceNote:3808  voice_note:file duration waveform
//   messageAnimation:3812  animation:file thumbnail width height
//     duration mime_type file_name
//   messageSticker:3787  sticker:file width height emoji is_animated
//     is_video
//   messageVideoNote:3837  video_note:file length duration is_secret
//   file:1554  local:localFile remote:remoteFile
//   thumbnail:1672  format:thumbnailFormat width height file
//   minithumbnail:1550  width height data (bytes — not stored here; the
//     smallest photoSize is used as the thumbnail instead)
void parseTlFile(Message::Media &md, const Json &file) {
    md.fileId = (int32_t)fieldInt(file, "id");
    md.size = fieldInt(file, "size");
    md.expectedSize = fieldInt(file, "expected_size");
    md.downloadedSize = fieldInt(file, "downloaded_size");
    md.isDownloadingActive = fieldBool(file, "is_downloading_active");
    md.isDownloadingCompleted =
        fieldBool(file, "is_downloading_completed");
    md.isUploadingActive = fieldBool(file, "is_uploading_active");
    const Json *local = file.find("local");
    if (local && local->isObject()) {
        md.localPath = fieldStr(*local, "path");
        md.downloadedPrefixSize = fieldInt(*local, "downloaded_prefix_size");
        md.isLocal = !md.localPath.empty() &&
                     fieldBool(*local, "is_downloading_completed");
    }
    const Json *remote = file.find("remote");
    if (remote && remote->isObject())
        md.remoteId = fieldStr(*remote, "id");
}

void parseTlThumbnail(Message::Media &md, const Json &thumb) {
    md.thumbWidth = (int)fieldInt(thumb, "width");
    md.thumbHeight = (int)fieldInt(thumb, "height");
    const Json *f = thumb.find("file");
    if (!f || !f->isObject()) return;
    md.thumbFileId = (int32_t)fieldInt(*f, "id");
    md.thumbSize = fieldInt(*f, "size");
    md.thumbDownloaded = fieldBool(*f, "is_downloading_completed");
    const Json *local = f->find("local");
    if (local && local->isObject())
        md.thumbLocalPath = fieldStr(*local, "path");
}

// Pick a photoSize from a photo object: largest by area for the main
// image, smallest for the thumbnail. The pointer borrows from the
// parsed JSON tree and is only used inside parseMedia().
const Json *pickPhotoSize(const Json &photo, bool largest) {
    const Json *sizes = photo.find("sizes");
    if (!sizes || !sizes->isArray()) return nullptr;
    const Json *best = nullptr;
    int64_t bestArea = largest ? -1 : INT64_MAX;
    for (const Json &s : sizes->arr) {
        if (!s.isObject()) continue;
        int64_t area = fieldInt(s, "width") * fieldInt(s, "height");
        if (largest ? area > bestArea : area < bestArea) {
            bestArea = area;
            best = &s;
        }
    }
    return best;
}

void parseMedia(Message &out, const Json &content) {
    Message::Media &md = out.media;
    std::string t = content.tdType();
    const Json *cap = content.find("caption");
    if (cap && cap->isObject()) md.caption = fieldStr(*cap, "text");
    auto objField = [&](const char *key) -> const Json * {
        const Json *v = content.find(key);
        return (v && v->isObject()) ? v : nullptr;
    };
    if (t == "messagePhoto") {
        md.kind = "photo";
        const Json *photo = objField("photo");
        if (!photo) return;
        if (const Json *best = pickPhotoSize(*photo, true)) {
            md.width = (int)fieldInt(*best, "width");
            md.height = (int)fieldInt(*best, "height");
            const Json *f = best->find("photo");
            if (f && f->isObject()) parseTlFile(md, *f);
        }
        if (const Json *small = pickPhotoSize(*photo, false)) {
            const Json *f = small->find("photo");
            if (f && f->isObject()) {
                md.thumbWidth = (int)fieldInt(*small, "width");
                md.thumbHeight = (int)fieldInt(*small, "height");
                md.thumbFileId = (int32_t)fieldInt(*f, "id");
                md.thumbSize = fieldInt(*f, "size");
                md.thumbDownloaded =
                    fieldBool(*f, "is_downloading_completed");
                const Json *local = f->find("local");
                if (local && local->isObject())
                    md.thumbLocalPath = fieldStr(*local, "path");
            }
        }
    } else if (t == "messageVideo") {
        md.kind = "video";
        const Json *video = objField("video");
        if (!video) return;
        const Json *f = video->find("file");
        if (f && f->isObject()) parseTlFile(md, *f);
        const Json *th = video->find("thumbnail");
        if (th && th->isObject()) parseTlThumbnail(md, *th);
        md.width = (int)fieldInt(*video, "width");
        md.height = (int)fieldInt(*video, "height");
        md.duration = (int)fieldInt(*video, "duration");
        md.supportsStreaming = fieldBool(*video, "supports_streaming");
        md.isSecret = fieldBool(*video, "is_secret");
    } else if (t == "messageDocument") {
        md.kind = "document";
        const Json *doc = objField("document");
        if (!doc) return;
        const Json *f = doc->find("file");
        if (f && f->isObject()) parseTlFile(md, *f);
        const Json *th = doc->find("thumbnail");
        if (th && th->isObject()) parseTlThumbnail(md, *th);
        md.fileName = fieldStr(*doc, "file_name");
        md.mimeType = fieldStr(*doc, "mime_type");
    } else if (t == "messageAudio") {
        md.kind = "audio";
        const Json *audio = objField("audio");
        if (!audio) return;
        const Json *f = audio->find("file");
        if (f && f->isObject()) parseTlFile(md, *f);
        const Json *th = audio->find("album_cover_thumbnail");
        if (th && th->isObject()) parseTlThumbnail(md, *th);
        md.duration = (int)fieldInt(*audio, "duration");
        md.title = fieldStr(*audio, "title");
        md.performer = fieldStr(*audio, "performer");
        md.mimeType = fieldStr(*audio, "mime_type");
        md.fileName = fieldStr(*audio, "file_name");
    } else if (t == "messageVoiceNote") {
        md.kind = "voice";
        const Json *vn = objField("voice_note");
        if (!vn) return;
        const Json *f = vn->find("file");
        if (f && f->isObject()) parseTlFile(md, *f);
        md.duration = (int)fieldInt(*vn, "duration");
        md.mimeType = fieldStr(*vn, "mime_type");
        const Json *wave = vn->find("waveform");
        if (wave && wave->isString()) {
            const std::string &w = wave->asString();
            md.waveform.assign(w.begin(), w.end());
        }
    } else if (t == "messageAnimation") {
        md.kind = "animation";
        const Json *anim = objField("animation");
        if (!anim) return;
        const Json *f = anim->find("file");
        if (f && f->isObject()) parseTlFile(md, *f);
        const Json *th = anim->find("thumbnail");
        if (th && th->isObject()) parseTlThumbnail(md, *th);
        md.width = (int)fieldInt(*anim, "width");
        md.height = (int)fieldInt(*anim, "height");
        md.duration = (int)fieldInt(*anim, "duration");
        md.mimeType = fieldStr(*anim, "mime_type");
        md.fileName = fieldStr(*anim, "file_name");
    } else if (t == "messageSticker") {
        md.kind = "sticker";
        const Json *st = objField("sticker");
        if (!st) return;
        const Json *f = st->find("file");
        if (f && f->isObject()) parseTlFile(md, *f);
        md.width = (int)fieldInt(*st, "width");
        md.height = (int)fieldInt(*st, "height");
        md.stickerEmoji = fieldStr(*st, "emoji");
        md.isAnimatedSticker = fieldBool(*st, "is_animated");
        md.isVideoSticker = fieldBool(*st, "is_video");
    } else if (t == "messageVideoNote") {
        md.kind = "videoNote";
        const Json *vn = objField("video_note");
        if (!vn) return;
        const Json *f = vn->find("file");
        if (f && f->isObject()) parseTlFile(md, *f);
        md.width = md.height = (int)fieldInt(*vn, "length");
        md.duration = (int)fieldInt(*vn, "duration");
        md.isRound = true;
        md.isSecret = fieldBool(*vn, "is_secret");
    }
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
    if (content) parseMedia(out, *content);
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
    // Pinned flag (td_api.tl:7232 `message.is_pinned`; boxes-A).
    out.isPinned = fieldBool(m, "is_pinned");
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

void Session::applyMessageReactions(int64_t chatId, int64_t messageId,
                                    const Json &interactionInfo) {
    Chat *c = findChat(chatId);
    if (!c) return;
    // Same emoji-only filter as messageFromTl (td_api.tl:3762): the
    // `reactions` object holds a `reactions` array of messageReaction.
    std::vector<Message::Reaction> parsed;
    if (interactionInfo.isObject()) {
        const Json *reacts = interactionInfo.find("reactions");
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
                    if (!mr.emoji.empty()) parsed.push_back(mr);
                }
            }
        }
    }
    for (Message &m : c->messages) {
        if (m.id == messageId) {
            m.reactions = std::move(parsed);
            bus_.publish(
                Event{EventType::MessageUpdated, chatId, messageId, 0, ""});
            break;
        }
    }
}

bool Session::applyLocalReaction(int64_t chatId, int64_t messageId,
                                 const std::string &emoji, bool mine) {
    Chat *c = findChat(chatId);
    if (!c) return false;
    for (Message &m : c->messages) {
        if (m.id != messageId) continue;
        auto it = std::find_if(
            m.reactions.begin(), m.reactions.end(),
            [&emoji](const Message::Reaction &r) { return r.emoji == emoji; });
        if (mine) {
            if (it == m.reactions.end()) {
                Message::Reaction r;
                r.emoji = emoji;
                r.count = 1;
                r.mine = true;
                m.reactions.push_back(r);
            } else {
                if (!it->mine) it->count++;
                it->mine = true;
            }
        } else {
            if (it != m.reactions.end()) {
                it->mine = false;
                if (it->count > 0) it->count--;
                if (it->count == 0) m.reactions.erase(it);
            }
        }
        bus_.publish(
            Event{EventType::MessageUpdated, chatId, messageId, 0, ""});
        return true;
    }
    return false;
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

// Boxes-A: updateMessageIsPinned (td_api.tl:11705). Flips the flag on
// the window copy; the pinned bar lives in HistoryState and is cleared
// by the caller (main.cpp) when the unpinned id matches the bar.
bool Session::applyMessageIsPinned(int64_t chatId, int64_t messageId,
                                   bool isPinned) {
    Chat *c = findChat(chatId);
    if (!c) return false;
    for (Message &m : c->messages) {
        if (m.id != messageId) continue;
        if (m.isPinned == isPinned) return true;
        m.isPinned = isPinned;
        bus_.publish(Event{EventType::MessageUpdated, chatId, messageId,
                           0, ""});
        return true;
    }
    return false;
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
    // Boxes-A: per-sticker cells (td_api.tl:636 `sticker`). Each entry
    // carries its own file id (sticker.id == sticker.file.id), emoji,
    // dimensions and format — the picker hands the caller the sticker,
    // not just the set. A set header arriving without its stickers
    // (e.g. from getInstalledStickerSets) keeps an empty list; the
    // picker then falls back to the set-level row.
    if (stickers && stickers->isArray()) {
        for (const Json &st : stickers->arr) {
            if (!st.isObject() || st.tdType() != "sticker") continue;
            StickerSet::Cell cell;
            cell.fileId = fieldInt(st, "id");
            // The nested file object carries the same id; prefer the
            // top-level one (it is the sticker's file id per td_api.tl).
            cell.emoji = fieldStr(st, "emoji");
            cell.width = (int)fieldInt(st, "width");
            cell.height = (int)fieldInt(st, "height");
            const Json *fmt = st.find("format");
            cell.format = fmt ? fmt->tdType() : "";
            cell.isAnimated = cell.format == "stickerFormatTgs";
            cell.isVideo = cell.format == "stickerFormatWebm";
            if (cell.fileId != 0) s.stickers.push_back(cell);
        }
    }
    stickerSets_[s.id] = s;
    bus_.publish(Event{EventType::StickerSetUpdated, 0, s.id, 0, ""});
}

// Boxes-A: getSavedAnimations response (TDLib `animations`, td_api.tl
// :8372). Each `animation` (:585) contributes its file id
// (animation.animation.id), name, mime type, dimensions and duration;
// the thumbnail file id comes from animation.thumbnail.photo.id when
// present (thumbnail.photo is a `file` object).
void Session::setSavedAnimations(const Json &animationsObj) {
    savedAnimations_.clear();
    const Json *arr = animationsObj.find("animations");
    if (arr && arr->isArray()) {
        for (const Json &a : arr->arr) {
            if (!a.isObject() || a.tdType() != "animation") continue;
            SavedAnimation sa;
            const Json *file = a.find("animation");
            if (file && file->isObject())
                sa.fileId = (int32_t)fieldInt(*file, "id");
            if (sa.fileId == 0) continue;
            sa.fileName = fieldStr(a, "file_name");
            sa.mimeType = fieldStr(a, "mime_type");
            sa.width = (int)fieldInt(a, "width");
            sa.height = (int)fieldInt(a, "height");
            sa.duration = (int)fieldInt(a, "duration");
            const Json *thumb = a.find("thumbnail");
            if (thumb && thumb->isObject()) {
                const Json *photo = thumb->find("photo");
                if (photo && photo->isObject())
                    sa.thumbFileId = (int32_t)fieldInt(*photo, "id");
            }
            savedAnimations_.push_back(sa);
        }
    }
    bus_.publish(
        Event{EventType::SavedAnimationsUpdated, 0, 0, 0, ""});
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

void Session::applyStory(int64_t chatId, const Json &storyObj) {
    Story s;
    s.chatId = chatId;
    s.id = (int32_t)fieldInt(storyObj, "id");
    s.date = fieldInt(storyObj, "date");
    s.expiresAt = fieldInt(storyObj, "expires_at");
    s.isRead = false;
    const Json *cap = storyObj.find("caption");
    if (cap && cap->isObject()) s.caption = fieldStr(*cap, "text");
    const Json *content = storyObj.find("content");
    if (content && content->isObject()) {
        std::string t = content->tdType();
        if (t == "storyContentPhoto") {
            s.mediaKind = "Photo";
            const Json *photo = content->find("photo");
            if (photo && photo->isObject()) {
                if (const Json *best = pickPhotoSize(*photo, true)) {
                    s.width = (int)fieldInt(*best, "width");
                    s.height = (int)fieldInt(*best, "height");
                    const Json *f = best->find("photo");
                    if (f && f->isObject()) {
                        s.fileId = (int32_t)fieldInt(*f, "id");
                        s.size = fieldInt(*f, "size");
                        const Json *local = f->find("local");
                        if (local && local->isObject()) {
                            s.localPath = fieldStr(*local, "path");
                            s.isLocal =
                                !s.localPath.empty() &&
                                fieldBool(*local, "is_downloading_completed");
                        }
                    }
                }
            }
        } else if (t == "storyContentVideo") {
            s.mediaKind = "Video";
            const Json *video = content->find("video");
            if (video && video->isObject()) {
                const Json *f = video->find("file");
                if (f && f->isObject()) {
                    s.fileId = (int32_t)fieldInt(*f, "id");
                    s.size = fieldInt(*f, "size");
                    const Json *local = f->find("local");
                    if (local && local->isObject()) {
                        s.localPath = fieldStr(*local, "path");
                        s.isLocal =
                            !s.localPath.empty() &&
                            fieldBool(*local, "is_downloading_completed");
                    }
                }
                s.width = (int)fieldInt(*video, "width");
                s.height = (int)fieldInt(*video, "height");
                s.duration = (int)fieldInt(*video, "duration");
            }
        }
    }
    if (s.id != 0) {
        // Preserve isRead from the header-only entry, if any.
        auto &byId = stories_[chatId];
        auto old = byId.find(s.id);
        if (old != byId.end()) s.isRead = old->second.isRead;
        byId[s.id] = s;
        bus_.publish(Event{EventType::StoryUpdated, chatId, s.id, 0, ""});
    }
}

const Story *Session::story(int64_t chatId, int32_t storyId) const {
    auto it = stories_.find(chatId);
    if (it == stories_.end()) return nullptr;
    auto jt = it->second.find(storyId);
    return jt == it->second.end() ? nullptr : &jt->second;
}

std::vector<Story> Session::storiesForChat(int64_t chatId) const {
    std::vector<Story> out;
    auto it = stories_.find(chatId);
    if (it == stories_.end()) return out;
    for (const auto &kv : it->second) out.push_back(kv.second);
    return out;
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

// ---------------------------------------------------------------- files / shared media
void Session::applyFileUpdate(const Json &updateFile) {
    const Json *file = updateFile.find("file");
    if (!file || !file->isObject()) return;
    FileProgress fp;
    fp.fileId = (int32_t)fieldInt(*file, "id");
    fp.size = fieldInt(*file, "size");
    fp.downloadedSize = fieldInt(*file, "downloaded_size");
    fp.isDownloadingActive = fieldBool(*file, "is_downloading_active");
    fp.isDownloadingCompleted =
        fieldBool(*file, "is_downloading_completed");
    fp.isUploadingActive = fieldBool(*file, "is_uploading_active");
    const Json *local = file->find("local");
    if (local && local->isObject()) {
        fp.localPath = fieldStr(*local, "path");
        fp.downloadedPrefixSize =
            fieldInt(*local, "downloaded_prefix_size");
    }
    fileProgress_[fp.fileId] = fp;
    // Mirror the progress into any loaded message carrying this file so
    // history rows and the viewer can read it from the model.
    for (Chat &c : chats_) {
        for (Message &m : c.messages) {
            if (m.media.fileId == fp.fileId) {
                m.media.downloadedSize = fp.downloadedSize;
                m.media.downloadedPrefixSize = fp.downloadedPrefixSize;
                m.media.isDownloadingActive = fp.isDownloadingActive;
                m.media.isDownloadingCompleted =
                    fp.isDownloadingCompleted;
                m.media.isUploadingActive = fp.isUploadingActive;
                if (!fp.localPath.empty()) {
                    m.media.localPath = fp.localPath;
                    m.media.isLocal = fp.isDownloadingCompleted;
                }
            }
        }
    }
    bus_.publish(Event{EventType::FileUpdated, 0, fp.fileId, 0,
                       fp.localPath});
}

const Session::FileProgress *Session::fileProgress(int32_t fileId) const {
    auto it = fileProgress_.find(fileId);
    return it == fileProgress_.end() ? nullptr : &it->second;
}

void Session::applySharedMedia(int64_t chatId, int tab,
                               const Json &messages) {
    auto &list = sharedMedia_[chatId][tab];
    list.clear();
    if (messages.isArray()) {
        for (const Json &m : messages.arr) {
            if (!m.isObject()) continue;
            Message msg = messageFromTl(m);
            if (msg.id != 0) list.push_back(std::move(msg));
        }
    }
    bus_.publish(
        Event{EventType::SharedMediaUpdated, chatId, tab, 0, ""});
}

const std::vector<Message> &Session::sharedMedia(int64_t chatId,
                                                  int tab) const {
    static const std::vector<Message> empty;
    auto it = sharedMedia_.find(chatId);
    if (it == sharedMedia_.end()) return empty;
    auto jt = it->second.find(tab);
    return jt == it->second.end() ? empty : jt->second;
}

bool Session::sharedMediaLoaded(int64_t chatId, int tab) const {
    auto it = sharedMedia_.find(chatId);
    if (it == sharedMedia_.end()) return false;
    return it->second.find(tab) != it->second.end();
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

std::string Session::optionString(const std::string &name,
                                  const std::string &fallback) const {
    auto it = options_.find(name);
    if (it == options_.end()) return fallback;
    return it->second.asString(fallback);
}

// ---------------------------------------------------------------- lifecycle
void Session::clear() {
    peers_.clear();
    chats_.clear();
    drafts_.clear();
    folders_.clear();
    stickerSets_.clear();
    savedAnimations_.clear();
    stories_.clear();
    bots_.clear();
    options_.clear();
    sendingToTemp_.clear();
    peerFull_.clear();
    members_.clear();
    memberTotalCounts_.clear();
    statistics_.clear();
    savedTopics_.clear();
    secretChats_.clear();
    myUserId_ = 0;
    isPremium_ = false;
    stealth_ = StealthMode{};
    nextTempId_ = -1;
    bus_.publish(Event{EventType::SessionCleared, 0, 0, 0, ""});
}

// ------------------------------------------------- profiles / members / stats
void Session::setPeerFull(PeerFull full) {
    int64_t id = full.peerId;
    peerFull_[id] = std::move(full);
    bus_.publish(Event{EventType::ProfileUpdated, id, 0, 0, ""});
}

const PeerFull *Session::peerFull(int64_t peerId) const {
    auto it = peerFull_.find(peerId);
    return it == peerFull_.end() ? nullptr : &it->second;
}

void Session::setMembers(int64_t chatId, std::vector<Member> members,
                         int64_t totalCount) {
    members_[chatId] = std::move(members);
    memberTotalCounts_[chatId] = totalCount;
    bus_.publish(
        Event{EventType::MembersUpdated, chatId, totalCount, 0, ""});
}

const std::vector<Member> &Session::members(int64_t chatId) const {
    static const std::vector<Member> empty;
    auto it = members_.find(chatId);
    return it == members_.end() ? empty : it->second;
}

int64_t Session::memberTotalCount(int64_t chatId) const {
    auto it = memberTotalCounts_.find(chatId);
    return it == memberTotalCounts_.end() ? 0 : it->second;
}

bool Session::membersLoaded(int64_t chatId) const {
    return members_.find(chatId) != members_.end();
}

void Session::setChatStatistics(int64_t chatId, ChatStatistics stats) {
    statistics_[chatId] = std::move(stats);
    bus_.publish(Event{EventType::StatisticsUpdated, chatId, 0, 0, ""});
}

const ChatStatistics *Session::chatStatistics(int64_t chatId) const {
    auto it = statistics_.find(chatId);
    return it == statistics_.end() ? nullptr : &it->second;
}

std::vector<Session::FileProgress> Session::allFileProgress() const {
    std::vector<FileProgress> out;
    out.reserve(fileProgress_.size());
    for (const auto &kv : fileProgress_) out.push_back(kv.second);
    return out;
}

void Session::addSavedTopic(SavedTopic topic) {
    for (SavedTopic &t : savedTopics_)
        if (t.id == topic.id) {
            t = topic;
            bus_.publish(Event{EventType::SavedTopicsUpdated, topic.id, 0, 0, ""});
            return;
        }
    savedTopics_.push_back(topic);
    bus_.publish(Event{EventType::SavedTopicsUpdated, topic.id, 0, 0, ""});
}

const std::vector<SavedTopic> &Session::savedTopics() const {
    return savedTopics_;
}

// ------------------------------------------------------------- secret chats
void Session::setSecretChat(const SecretChat &sc) {
    if (sc.id == 0) return;
    secretChats_[sc.id] = sc;
    int64_t chatId = 0;
    for (const Chat &c : chats_)
        if (c.secretChatId == sc.id) {
            chatId = c.id;
            break;
        }
    bus_.publish(Event{EventType::SecretChatUpdated, chatId, sc.id, 0, ""});
}

const SecretChat *Session::secretChat(int32_t id) const {
    auto it = secretChats_.find(id);
    return it == secretChats_.end() ? nullptr : &it->second;
}

std::vector<SecretChat> Session::secretChats() const {
    std::vector<SecretChat> out;
    out.reserve(secretChats_.size());
    for (const auto &kv : secretChats_) out.push_back(kv.second);
    return out;
}

void Session::applySecretChatUpdate(const Json &update) {
    const Json *sc = update.find("secret_chat");
    if (!sc) return;
    std::optional<SecretChat> parsed = parseSecretChat(*sc);
    if (parsed) setSecretChat(*parsed);
}

void Session::closeSecretChatLocal(int32_t id) {
    auto it = secretChats_.find(id);
    if (it == secretChats_.end()) return;
    it->second.state = SecretChatState::Closed;
    int64_t chatId = 0;
    for (const Chat &c : chats_)
        if (c.secretChatId == id) {
            chatId = c.id;
            break;
        }
    bus_.publish(Event{EventType::SecretChatUpdated, chatId, id, 0, ""});
}

}  // namespace telim::data
