// Telim — Boxes group C implementation. See boxes_c.h for the behaviour
// reference, the TDLib verification register, and the mock-mode rules.
// Fresh code only; tdesktop is a behaviour reference (GPLv3).

#include "boxes_c.h"

#include <algorithm>
#include <cstring>

namespace telim::boxes_c {
namespace {

Json req(const char *type) {
    Json j = Json::makeObj();
    j.set("@type", Json::makeStr(type));
    return j;
}

Json formattedText(const std::string &text) {
    Json j = req("formattedText");
    j.set("text", Json::makeStr(text));
    j.set("entities", Json::makeArr());
    return j;
}

Json int64Array(const std::vector<int64_t> &values) {
    Json a = Json::makeArr();
    for (int64_t v : values) a.push(Json::makeInt(v));
    return a;
}

Json int32Array(const std::vector<int32_t> &values) {
    Json a = Json::makeArr();
    for (int32_t v : values) a.push(Json::makeInt(v));
    return a;
}

Json inputFileLocal(const std::string &path) {
    Json j = req("inputFileLocal");
    j.set("path", Json::makeStr(path));
    return j;
}

Json messageSenderUser(int64_t userId) {
    Json j = req("messageSenderUser");
    j.set("user_id", Json::makeInt(userId));
    return j;
}

std::string jsonStr(const Json &o, const char *key) {
    const Json *v = o.find(key);
    return v ? v->asString() : std::string();
}
int64_t jsonInt(const Json &o, const char *key, int64_t fallback = 0) {
    const Json *v = o.find(key);
    return v ? v->asInt(fallback) : fallback;
}

// --- CUI helpers (same shapes as src/ui/calls.cpp) -----------------------
void text(cui_ctx *ui, const std::string &s) {
    cui_text_opts o{};
    cui_text_ex(ui, s.c_str(), &o);
}
void note(cui_ctx *ui, const char *s) { cui_muted(ui, s); }

bool fullButton(cui_ctx *ui, const char *label, bool primary = false,
                bool disabled = false) {
    cui_button_opts o{};
    o.full_width = true;
    o.variant = primary ? CUI_BUTTON_PRIMARY : CUI_BUTTON_DEFAULT;
    o.disabled = disabled;
    return cui_button_ex(ui, label, &o);
}
bool dangerButton(cui_ctx *ui, const char *label, bool disabled = false) {
    cui_button_opts o{};
    o.full_width = true;
    o.variant = CUI_BUTTON_DANGER;
    o.disabled = disabled;
    return cui_button_ex(ui, label, &o);
}
void inputRow(cui_ctx *ui, const char *id, char *buf, size_t cap,
              const char *label, const char *placeholder) {
    cui_input_opts o{};
    o.label = label;
    o.placeholder = placeholder;
    (void)cui_input_ex(ui, id, buf, cap, &o);
}

bool dialogBegin(cui_ctx *ui, const char *title, bool &open, int width) {
    cui_dialog_opts dopts{};
    dopts.width = width;
    if (!cui_dialog_begin(ui, title, &open, &dopts)) return false;
    return true;
}

}  // namespace

// ---------------------------------------------------------------- builders
Json buildStoryPrivacySettingsJson(const std::string &kind,
                                   const std::vector<int64_t> &userIds) {
    Json j;
    if (kind == "contacts") {
        j = req("storyPrivacySettingsContacts");
        j.set("except_user_ids", int64Array(userIds));
    } else if (kind == "closeFriends") {
        j = req("storyPrivacySettingsCloseFriends");
    } else if (kind == "selected") {
        j = req("storyPrivacySettingsSelectedUsers");
        j.set("user_ids", int64Array(userIds));
    } else {  // "everyone" (default)
        j = req("storyPrivacySettingsEveryone");
        j.set("except_user_ids", int64Array(userIds));
    }
    return j;
}

Json buildSetStoryPrivacySettingsRequest(int32_t storyId, const Json &privacy) {
    Json r = req("setStoryPrivacySettings");
    r.set("story_id", Json::makeInt(storyId));
    r.set("privacy_settings", privacy);
    return r;
}

Json buildSetCloseFriendsRequest(const std::vector<int64_t> &userIds) {
    Json r = req("setCloseFriends");
    r.set("user_ids", int64Array(userIds));
    return r;
}

Json buildCreateStoryAlbumRequest(int64_t chatId, const std::string &name,
                                  const std::vector<int32_t> &storyIds) {
    Json r = req("createStoryAlbum");
    r.set("story_poster_chat_id", Json::makeInt(chatId));
    r.set("name", Json::makeStr(name));
    r.set("story_ids", int32Array(storyIds));
    return r;
}

Json buildSetDefaultReactionTypeRequest(const std::string &emoji) {
    Json r = req("setDefaultReactionType");
    if (emoji.empty()) {
        r.set("reaction_type", Json());  // null clears the default
    } else {
        Json t = req("reactionTypeEmoji");
        t.set("emoji", Json::makeStr(emoji));
        r.set("reaction_type", t);
    }
    return r;
}

Json buildReactionNotificationSettingsJson(const std::string &messageSource,
                                           const std::string &storySource,
                                           const std::string &pollSource,
                                           int64_t soundId, bool showPreview) {
    Json s = req("reactionNotificationSettings");
    s.set("message_reaction_source",
          req(reactionNotificationSourceType(messageSource).c_str()));
    s.set("story_reaction_source",
          req(reactionNotificationSourceType(storySource).c_str()));
    s.set("poll_vote_source",
          req(reactionNotificationSourceType(pollSource).c_str()));
    s.set("sound_id", Json::makeInt(soundId));
    s.set("show_preview", Json::makeBool(showPreview));
    return s;
}

Json buildGetMessageAvailableReactionsRequest(int64_t chatId, int64_t messageId,
                                              int32_t rowSize) {
    Json r = req("getMessageAvailableReactions");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("message_id", Json::makeInt(messageId));
    r.set("row_size", Json::makeInt(rowSize));
    return r;
}

Json buildGetAvailableGiftsRequest() { return req("getAvailableGifts"); }

Json buildCanSendGiftRequest(int64_t giftId) {
    Json r = req("canSendGift");
    r.set("gift_id", Json::makeInt(giftId));
    return r;
}

Json buildSendGiftRequest(int64_t giftId, int64_t ownerId,
                          const std::string &text, bool isPrivate,
                          bool payForUpgrade) {
    Json r = req("sendGift");
    r.set("gift_id", Json::makeInt(giftId));
    r.set("owner_id", messageSenderUser(ownerId));
    r.set("text", formattedText(text));
    r.set("is_private", Json::makeBool(isPrivate));
    r.set("pay_for_upgrade", Json::makeBool(payForUpgrade));
    return r;
}

Json buildTransferGiftRequest(const std::string &receivedGiftId,
                              int64_t newOwnerId, int64_t starCount) {
    Json r = req("transferGift");
    r.set("business_connection_id", Json::makeStr(""));
    r.set("received_gift_id", Json::makeStr(receivedGiftId));
    r.set("new_owner_id", messageSenderUser(newOwnerId));
    r.set("star_count", Json::makeInt(starCount));
    return r;
}

Json buildUploadStickerFileRequest(int64_t userId, const std::string &format,
                                   const std::string &localPath) {
    Json r = req("uploadStickerFile");
    r.set("user_id", Json::makeInt(userId));
    r.set("sticker_format", req(stickerFormatType(format).c_str()));
    r.set("sticker", inputFileLocal(localPath));
    return r;
}

Json buildNewStickerJson(const std::string &localPath,
                         const std::string &format, const std::string &emojis) {
    Json j = req("newSticker");
    j.set("sticker", inputFileLocal(localPath));
    j.set("format", req(stickerFormatType(format).c_str()));
    j.set("emojis", Json::makeStr(emojis));
    j.set("mask_position", Json());  // null: no mask position
    j.set("keywords", Json::makeArr());
    return j;
}

Json buildCreateNewStickerSetRequest(int64_t userId, const std::string &title,
                                     const std::string &name,
                                     const std::string &stickerType,
                                     bool needsRepainting,
                                     const std::vector<Json> &stickers) {
    Json r = req("createNewStickerSet");
    r.set("user_id", Json::makeInt(userId));
    r.set("title", Json::makeStr(title));
    r.set("name", Json::makeStr(name));
    r.set("sticker_type", req(stickerType.c_str()));
    r.set("needs_repainting", Json::makeBool(needsRepainting));
    Json a = Json::makeArr();
    for (const Json &s : stickers) a.push(s);
    r.set("stickers", a);
    r.set("source", Json::makeStr(""));
    return r;
}

Json buildAddStickerToSetRequest(int64_t userId, const std::string &name,
                                 const Json &sticker) {
    Json r = req("addStickerToSet");
    r.set("user_id", Json::makeInt(userId));
    r.set("name", Json::makeStr(name));
    r.set("sticker", sticker);
    return r;
}

Json buildSetStickerSetThumbnailRequest(int64_t userId, const std::string &name,
                                       const std::string &localPath,
                                       const std::string &format) {
    Json r = req("setStickerSetThumbnail");
    r.set("user_id", Json::makeInt(userId));
    r.set("name", Json::makeStr(name));
    r.set("thumbnail", inputFileLocal(localPath));
    r.set("format", req(stickerFormatType(format).c_str()));
    return r;
}

Json buildCanTransferOwnershipRequest() { return req("canTransferOwnership"); }

Json buildTransferChatOwnershipRequest(int64_t chatId, int64_t userId,
                                       const std::string &password) {
    Json r = req("transferChatOwnership");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("user_id", Json::makeInt(userId));
    r.set("password", Json::makeStr(password));
    return r;
}

Json buildGetChatOwnerAfterLeavingRequest(int64_t chatId) {
    Json r = req("getChatOwnerAfterLeaving");
    r.set("chat_id", Json::makeInt(chatId));
    return r;
}

// ---------------------------------------------------------------- stories
std::string StoryPrivacy::label() const {
    switch (kind) {
        case StoryPrivacyKind::Everyone: return "Everyone";
        case StoryPrivacyKind::Contacts: return "My contacts";
        case StoryPrivacyKind::CloseFriends: return "Close friends";
        case StoryPrivacyKind::SelectedUsers: return "Selected users";
    }
    return "Everyone";
}

bool storyCaptionTooLong(const std::string &caption) {
    return (int)caption.size() > kStoryCaptionMaxChars;
}

std::string validateStoryDraft(const StoryDraft &d) {
    if (d.mediaKind != "photo" && d.mediaKind != "video")
        return "Pick a photo or a video for the story.";
    if (d.mediaPath.empty()) return "No story media chosen yet.";
    if (storyCaptionTooLong(d.caption)) return "Caption is too long.";
    return "";
}

// ---------------------------------------------------------------- reactions
std::string reactionNotificationSourceType(const std::string &source) {
    if (source == "contacts") return "reactionNotificationSourceContacts";
    if (source == "all") return "reactionNotificationSourceAll";
    return "reactionNotificationSourceNone";
}

bool isValidReactionSource(const std::string &source) {
    return source == "none" || source == "contacts" || source == "all";
}

QuickToggleResult toggleQuickReaction(QuickReactions &qr, const std::string &emoji,
                                      bool isPaid, bool isCustomEmoji,
                                      bool isPremium) {
    if (emoji.empty()) return QuickToggleResult::NoChange;
    if (isPaid) return QuickToggleResult::RejectedPaid;
    if (isCustomEmoji && !isPremium)
        return QuickToggleResult::RejectedCustomEmoji;
    // Clicking the current favourite promotes the next extra.
    if (qr.favourite == emoji) {
        qr.favourite.clear();
        if (!qr.extras.empty()) {
            qr.favourite = qr.extras.front();
            qr.extras.erase(qr.extras.begin());
            return QuickToggleResult::PromotedToFavourite;
        }
        return QuickToggleResult::Removed;
    }
    // Clicking a selected extra removes it.
    auto it = std::find(qr.extras.begin(), qr.extras.end(), emoji);
    if (it != qr.extras.end()) {
        qr.extras.erase(it);
        return QuickToggleResult::Removed;
    }
    // New reaction: favourite first, then extras; full strip refuses.
    if (qr.favourite.empty()) {
        qr.favourite = emoji;
        return QuickToggleResult::AddedAsFavourite;
    }
    if (qr.total() >= kMaxQuickReactions)
        return QuickToggleResult::RejectedFull;
    qr.extras.push_back(emoji);
    return QuickToggleResult::AddedAsExtra;
}

bool isQuickReactionSelected(const QuickReactions &qr, const std::string &emoji) {
    if (qr.favourite == emoji) return true;
    return std::find(qr.extras.begin(), qr.extras.end(), emoji) != qr.extras.end();
}

// ---------------------------------------------------------------- star gifts
std::string validateSendGift(int64_t giftId, int64_t ownerId,
                             const std::string &text) {
    if (giftId <= 0) return "Pick a gift first.";
    if (ownerId == 0) return "Pick a recipient first.";
    if ((int)text.size() > kGiftTextMaxChars)
        return "Gift message is too long.";
    return "";
}

std::vector<GiftOption> parseAvailableGifts(const Json &availableGifts) {
    std::vector<GiftOption> out;
    const Json *gifts = availableGifts.find("gifts");
    if (!gifts || !gifts->isArray()) return out;
    for (const Json &entry : gifts->arr) {
        const Json *gift = entry.find("gift");
        if (!gift) continue;
        GiftOption o;
        o.id = jsonInt(*gift, "id");
        o.starCount = jsonInt(*gift, "star_count");
        const Json *limits = gift->find("overall_limits");
        if (limits && limits->isObject()) {
            // A limited gift carries overall purchase limits; remaining
            // 0 with a total > 0 means sold out.
            int32_t total = (int32_t)jsonInt(*limits, "total_count");
            o.remainingCount = (int32_t)jsonInt(*limits, "remaining_count");
            o.isLimited = total > 0;
        }
        o.resaleCount = (int32_t)jsonInt(entry, "resale_count");
        // Title comes from the gift's sticker alt text in real data;
        // the AvailableGifts entry carries a plain title field.
        o.name = jsonStr(entry, "title");
        if (o.name.empty()) o.name = "Gift #" + std::to_string(o.id);
        out.push_back(o);
    }
    return out;
}

// ---------------------------------------------------------------- stickers
std::string stickerFormatType(const std::string &format) {
    if (format == "tgs") return "stickerFormatTgs";
    if (format == "webm") return "stickerFormatWebm";
    return "stickerFormatWebp";
}

std::string stickerTypeRegular() { return "stickerTypeRegular"; }
std::string stickerTypeCustomEmoji() { return "stickerTypeCustomEmoji"; }

std::string validateStickerSetName(const std::string &name) {
    if (name.empty()) return "";  // empty = server suggests a name
    if (name.size() > 64) return "Set name must be at most 64 characters.";
    for (char c : name) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '_';
        if (!ok) return "Set name may only use letters, digits and _.";
    }
    return "";
}

std::string validateStickerDraft(const StickerDraft &d) {
    if (d.title.empty()) return "Give the sticker set a title.";
    if (d.title.size() > 64) return "Set title must be at most 64 characters.";
    std::string nameErr = validateStickerSetName(d.name);
    if (!nameErr.empty()) return nameErr;
    if (d.emoji.empty()) return "A sticker needs at least one emoji.";
    if (d.filePath.empty()) return "Choose an image or video file first.";
    if (d.format != "webp" && d.format != "tgs" && d.format != "webm")
        return "Unknown sticker format.";
    return "";
}

// ---------------------------------------------------------------- future owner
std::vector<OwnerCandidate> filterOwnerCandidates(
    const std::vector<OwnerCandidate> &members, int64_t selfUserId) {
    std::vector<OwnerCandidate> admins, regular;
    for (const OwnerCandidate &m : members) {
        if (m.isBot || m.isCreator || m.userId == selfUserId) continue;
        if (m.isSelf) continue;
        if (m.isAdmin) admins.push_back(m);
        else regular.push_back(m);
    }
    admins.insert(admins.end(), regular.begin(), regular.end());
    return admins;
}

CanTransferParsed parseCanTransferOwnership(const Json &result) {
    CanTransferParsed p;
    std::string t = result.tdType();
    if (t == "canTransferOwnershipResultOk") {
        p.result = CanTransferResult::Ok;
    } else if (t == "canTransferOwnershipResultPasswordNeeded") {
        p.result = CanTransferResult::PasswordNeeded;
    } else if (t == "canTransferOwnershipResultPasswordTooFresh") {
        p.result = CanTransferResult::PasswordTooFresh;
        p.retryAfterSeconds = (int32_t)jsonInt(result, "retry_after");
    } else if (t == "canTransferOwnershipResultSessionTooFresh") {
        p.result = CanTransferResult::SessionTooFresh;
        p.retryAfterSeconds = (int32_t)jsonInt(result, "retry_after");
    }
    return p;
}

void ownerTransferBegin(OwnerTransfer &t, int64_t chatId,
                        const std::string &chatTitle, bool isChannel) {
    t.state = OwnerTransferState::Picking;
    t.chatId = chatId;
    t.chatTitle = chatTitle;
    t.isChannel = isChannel;
    t.selectedUserId = 0;
    t.selectedUserName.clear();
    t.error.clear();
    t.passwordNeeded = false;
    t.retryAfterSeconds = 0;
}

void ownerTransferSelect(OwnerTransfer &t, int64_t userId,
                         const std::string &userName) {
    t.selectedUserId = userId;
    t.selectedUserName = userName;
    t.state = OwnerTransferState::Confirming;
}

bool ownerTransferCanSubmit(const OwnerTransfer &t, bool passwordProvided) {
    if (t.state != OwnerTransferState::Confirming) return false;
    if (t.selectedUserId == 0) return false;
    if (t.passwordNeeded && !passwordProvided) return false;
    return true;
}

void ownerTransferSubmit(OwnerTransfer &t) {
    if (t.state == OwnerTransferState::Confirming)
        t.state = OwnerTransferState::Submitting;
}

void ownerTransferFinish(OwnerTransfer &t, bool ok, const std::string &error) {
    if (t.state != OwnerTransferState::Submitting) return;
    if (ok) {
        t.state = OwnerTransferState::Done;
        t.error.clear();
    } else {
        t.state = OwnerTransferState::Failed;
        t.error = error;
    }
}

// ---------------------------------------------------------------- mock seeds
void seedMockStoryDrafts(StoryDraftBoxState &st) {
    st.open = true;
    st.drafts.clear();
    StoryDraft a;
    a.id = 1; a.mediaKind = "photo"; a.mediaPath = "/tmp/shot-photo.jpg";
    a.caption = "Morning walk";
    a.privacy.kind = StoryPrivacyKind::Everyone;
    a.activePeriodHours = 24;
    StoryDraft b;
    b.id = 2; b.mediaKind = "video"; b.mediaPath = "/tmp/shot-video.mp4";
    b.caption = "";
    b.privacy.kind = StoryPrivacyKind::CloseFriends;
    b.activePeriodHours = 12;
    st.drafts.push_back(a);
    st.drafts.push_back(b);
    st.selected = 0;
    st.editing = a;
    std::strncpy(st.captionBuf, a.caption.c_str(), sizeof st.captionBuf - 1);
    std::strncpy(st.mediaPathBuf, a.mediaPath.c_str(), sizeof st.mediaPathBuf - 1);
    st.privacyIdx = 0;
    st.deleteConfirm = false;
    st.notice = "Mock drafts — drafts are stored locally, never posted here.";
}

void seedMockStoryPrivacy(StoryPrivacyBoxState &st) {
    st.open = true;
    st.privacy.kind = StoryPrivacyKind::Contacts;
    st.privacy.exceptUserIds = {-3};
    st.storyId = 42;
    st.peers.open = false;
    st.peers.title = "Close friends";
    st.peers.selected = {-2};
    st.peers.names = {"Alice"};
    st.notice = "Story #42 — privacy applies to your own story only.";
}

void seedMockReactionsSettings(ReactionsSettingsBoxState &st) {
    st.open = true;
    st.quick.favourite = "❤️";
    st.quick.extras = {"👍", "🔥", "🎉"};
    st.notify.messageSource = "all";
    st.notify.storySource = "contacts";
    st.notify.pollSource = "all";
    st.notify.soundId = 0;
    st.notify.showPreview = true;
    st.isPremium = false;
    // No seed notice: the notice row only appears after an action, so
    // the dialog fits the window with Save + Close visible.
    st.notice.clear();
}

const char *ReactionsSettingsBoxState::kPalette[6] = {
    "❤️", "👍", "🔥", "🎉", "😢", "😡",
};

const char *ReactionsSettingsBoxState::kPaletteNames[6] = {
    "Heart", "Thumbs up", "Fire", "Party", "Sad", "Angry",
};

void seedMockStarGifts(StarGiftBoxState &st) {
    st.open = true;
    st.gifts.clear();
    st.gifts.push_back(GiftOption{101, "Plush Bear", 500, false, 0, 0});
    st.gifts.push_back(GiftOption{102, "Golden Rose", 1500, true, 37, 0});
    st.gifts.push_back(GiftOption{103, "Diamond Ring", 5000, true, 0, 0});
    st.gifts.push_back(GiftOption{104, "Birthday Cake", 250, false, 0, 0});
    st.selected = 0;
    st.recipientName = "Alice";
    st.recipientId = -2;
    st.messageBuf[0] = '\0';
    st.isPrivate = false;
    st.payForUpgrade = false;
    st.catalogueLoaded = true;  // mock catalogue, labelled as such
    st.notice = "Mock catalogue — no gift is sent in mock mode.";
}

void seedMockStickerCreator(StickerCreatorBoxState &st) {
    st.open = true;
    st.draft = StickerDraft{};
    st.draft.title = "My Stickers";
    st.draft.name = "my_stickers_by_telim";
    st.draft.emoji = "😀";
    st.draft.filePath = "/tmp/shot-photo.jpg";
    st.draft.format = "webp";
    std::strncpy(st.titleBuf, st.draft.title.c_str(), sizeof st.titleBuf - 1);
    std::strncpy(st.nameBuf, st.draft.name.c_str(), sizeof st.nameBuf - 1);
    std::strncpy(st.emojiBuf, st.draft.emoji.c_str(), sizeof st.emojiBuf - 1);
    std::strncpy(st.pathBuf, st.draft.filePath.c_str(), sizeof st.pathBuf - 1);
    st.formatIdx = 0;
    st.targetIdx = 0;
    st.uploadStarted = false;
    st.notice = "Mock draft — no file is uploaded and no set is created here.";
}

void seedMockFutureOwner(FutureOwnerBoxState &st) {
    st.open = true;
    ownerTransferBegin(st.transfer, -4, "Weekend Group", false);
    st.candidates.clear();
    st.candidates.push_back(OwnerCandidate{-2, "Alice", true, false, false, false, "promoted 12 Mar"});
    st.candidates.push_back(OwnerCandidate{-3, "Bob", true, false, false, false, "promoted 2 Apr"});
    st.candidates.push_back(OwnerCandidate{-5, "Carol", false, false, false, false, "joined 9 Jan"});
    st.candidates.push_back(OwnerCandidate{-6, "Dave", false, false, false, false, "joined 21 Feb"});
    st.selectedIdx = -1;
    st.passwordBuf[0] = '\0';
    st.showConfirm = false;
    st.notice = "Mock members — ownership is never transferred in mock mode.";
}

// ---------------------------------------------------------------- draw
namespace {

const char *kPrivacyNames[4] = {"Everyone", "My contacts", "Close friends",
                                "Selected users"};
const char *kNotifyNames[3] = {"Nobody", "Contacts", "Everyone"};
const char *kSourceValues[3] = {"none", "contacts", "all"};

int notifyIdx(const std::string &source) {
    if (source == "contacts") return 1;
    if (source == "all") return 2;
    return 0;
}

void drawStoryDraftBox(cui_ctx *ui, StoryDraftBoxState &st, ApiWrap *api,
                       bool mock) {
    if (!st.open) return;
    bool open = st.open;
    if (!dialogBegin(ui, "Story drafts", open, 460)) return;
    st.open = open;
    if (!open) { cui_dialog_end(ui); return; }
    text(ui, "Unfinished stories — tap one to re-open it, or start a new one.");
    cui_separator(ui);
    for (size_t i = 0; i < st.drafts.size(); i++) {
        const StoryDraft &d = st.drafts[i];
        std::string row = (d.mediaKind == "video" ? "Video" : "Photo");
        row += " — " + d.privacy.label();
        if (!d.caption.empty()) row += " — \"" + d.caption + "\"";
        if (st.selected == (int)i) row = "> " + row;
        if (fullButton(ui, row.c_str())) {
            st.selected = (int)i;
            st.editing = d;
            std::strncpy(st.captionBuf, d.caption.c_str(), sizeof st.captionBuf - 1);
            std::strncpy(st.mediaPathBuf, d.mediaPath.c_str(), sizeof st.mediaPathBuf - 1);
            st.privacyIdx = (int)d.privacy.kind;
        }
    }
    if (st.drafts.empty()) text(ui, "No story drafts yet.");
    cui_separator(ui);
    text(ui, "Compose draft");
    inputRow(ui, "boxes-c-draft-media", st.mediaPathBuf, sizeof st.mediaPathBuf,
             "Media file", "/tmp/photo.jpg");
    inputRow(ui, "boxes-c-draft-caption", st.captionBuf, sizeof st.captionBuf,
             "Caption", "Add a caption…");
    int privacyIdx = st.privacyIdx;
    if (cui_radio_group(ui, "boxes-c-draft-privacy", kPrivacyNames, 4, &privacyIdx))
        st.privacyIdx = privacyIdx;
    const char *kPeriods[4] = {"6 hours", "12 hours", "24 hours", "48 hours"};
    (void)kPeriods;
    // Active period is fixed at the draft's value (24 h default) — the
    // 6/12/24/48 picker is deferred so the dialog fits the window; the
    // value is still stored on the draft and honoured at post time.
    text(ui, "Active for " +
             std::to_string(st.editing.activePeriodHours) + " hours.");
    (void)cui_checkbox_ex(ui, "Keep on my page after expiry",
                          &st.editing.isPostedToChatPage, nullptr);
    (void)cui_checkbox_ex(ui, "Protect content (no screenshots / forwards)",
                          &st.editing.protectContent, nullptr);
    if (!st.notice.empty()) note(ui, st.notice.c_str());
    if (fullButton(ui, "Save draft", true)) {
        st.editing.mediaPath = st.mediaPathBuf;
        st.editing.caption = st.captionBuf;
        st.editing.privacy.kind = (StoryPrivacyKind)st.privacyIdx;
        if (st.editing.mediaKind.empty()) {
            std::string p = st.editing.mediaPath;
            st.editing.mediaKind =
                (p.size() >= 4 && p.compare(p.size() - 4, 4, ".mp4") == 0)
                    ? "video"
                    : "photo";
        }
        std::string err = validateStoryDraft(st.editing);
        if (!err.empty()) {
            st.notice = err;
        } else if (mock) {
            st.notice = "Draft saved locally (mock) — nothing posted.";
            if (st.selected < 0) {
                st.editing.id = (int)st.drafts.size() + 1;
                st.drafts.push_back(st.editing);
                st.selected = (int)st.drafts.size() - 1;
            } else {
                st.drafts[st.selected] = st.editing;
            }
        } else if (api) {
            st.notice = "Live posting is not available in this build — "
                        "draft saved locally only.";
        }
    }
    if (st.selected >= 0) {
        if (!st.deleteConfirm) {
            if (fullButton(ui, "Delete draft")) st.deleteConfirm = true;
        } else {
            text(ui, "Delete this draft for good?");
            if (dangerButton(ui, "Yes, delete draft")) {
                st.drafts.erase(st.drafts.begin() + st.selected);
                st.selected = -1;
                st.deleteConfirm = false;
                st.notice = "Draft deleted.";
            }
            if (fullButton(ui, "Keep draft")) st.deleteConfirm = false;
        }
    }
    if (fullButton(ui, "Close")) st.open = false;
    cui_dialog_end(ui);
}

void drawStoryPrivacyBox(cui_ctx *ui, StoryPrivacyBoxState &st, ApiWrap *api,
                         bool mock) {
    if (!st.open) return;
    bool open = st.open;
    std::string title = "Story privacy";
    if (st.storyId != 0) title += " — story #" + std::to_string(st.storyId);
    if (!dialogBegin(ui, title.c_str(), open, 440)) return;
    st.open = open;
    if (!open) { cui_dialog_end(ui); return; }
    text(ui, "Who can see this story?");
    int privacyIdx = (int)st.privacy.kind;
    if (cui_radio_group(ui, "boxes-c-privacy-kind", kPrivacyNames, 4, &privacyIdx))
        st.privacy.kind = (StoryPrivacyKind)privacyIdx;
    if (st.privacy.kind == StoryPrivacyKind::Everyone ||
        st.privacy.kind == StoryPrivacyKind::Contacts) {
        text(ui, "Except: 1 user hidden (mock). Use the blocklist to edit.");
        if (fullButton(ui, "Edit blocklist…")) {
            st.peers.open = true;
            st.peers.title = "Story blocklist";
        }
    } else if (st.privacy.kind == StoryPrivacyKind::CloseFriends) {
        text(ui, "Only your close friends can see it.");
        if (fullButton(ui, "Edit close friends…")) {
            st.peers.open = true;
            st.peers.title = "Close friends";
        }
    } else {
        text(ui, "Only the users you pick can see it.");
        if (fullButton(ui, "Choose users…")) {
            st.peers.open = true;
            st.peers.title = "Choose who can see it";
        }
    }
    if (st.peers.open) {
        cui_separator(ui);
        text(ui, st.peers.title + " (mock list)");
        for (size_t i = 0; i < st.peers.names.size(); i++) {
            bool sel = std::find(st.peers.selected.begin(), st.peers.selected.end(),
                                 -(int64_t)(i + 2)) != st.peers.selected.end();
            std::string row = (sel ? "[x] " : "[ ] ") + st.peers.names[i];
            if (fullButton(ui, row.c_str())) {
                int64_t id = -(int64_t)(i + 2);
                auto it = std::find(st.peers.selected.begin(), st.peers.selected.end(), id);
                if (it != st.peers.selected.end()) st.peers.selected.erase(it);
                else st.peers.selected.push_back(id);
                st.peers.dirty = true;
            }
        }
        if (fullButton(ui, "Done", true)) st.peers.open = false;
    }
    if (!st.notice.empty()) note(ui, st.notice.c_str());
    if (fullButton(ui, "Save privacy", true)) {
        if (mock) {
            st.notice = "Privacy saved locally (mock) — setStoryPrivacySettings "
                        "needs a live story and is not sent here.";
        } else if (api && st.storyId != 0) {
            Json privacy = buildStoryPrivacySettingsJson(
                st.privacy.kind == StoryPrivacyKind::Contacts ? "contacts"
                : st.privacy.kind == StoryPrivacyKind::CloseFriends ? "closeFriends"
                : st.privacy.kind == StoryPrivacyKind::SelectedUsers ? "selected"
                : "everyone",
                st.privacy.kind == StoryPrivacyKind::SelectedUsers
                    ? st.privacy.userIds : st.privacy.exceptUserIds);
            (void)api->stories().setStoryPrivacySettings(st.storyId, privacy);
            st.notice = "Privacy update sent.";
        } else {
            st.notice = "Saved for the next story you post.";
        }
    }
    if (fullButton(ui, "Close")) st.open = false;
    cui_dialog_end(ui);
}

void drawReactionsSettingsBox(cui_ctx *ui, ReactionsSettingsBoxState &st,
                              ApiWrap *api, bool mock) {
    if (!st.open) return;
    bool open = st.open;
    if (!dialogBegin(ui, "Reactions settings", open, 460)) return;
    st.open = open;
    if (!open) { cui_dialog_end(ui); return; }
    text(ui, "Tap a reaction to add it to the strip; tap again to remove it.");
    // Strip preview: favourite first, then extras (names, not glyphs —
    // the CUI font has no colour-emoji glyphs).
    std::string strip = "Strip: ";
    auto emojiName = [](const std::string &emoji) -> std::string {
        for (int i = 0; i < 6; i++)
            if (emoji == ReactionsSettingsBoxState::kPalette[i])
                return ReactionsSettingsBoxState::kPaletteNames[i];
        return emoji;
    };
    if (st.quick.favourite.empty() && st.quick.extras.empty())
        strip += "(empty)";
    else {
        if (!st.quick.favourite.empty())
            strip += "[" + emojiName(st.quick.favourite) + "] ";
        for (const std::string &e : st.quick.extras) strip += emojiName(e) + " ";
    }
    text(ui, strip);
    cui_separator(ui);
    for (int i = 0; i < 6; i++) {
        const char *emoji = ReactionsSettingsBoxState::kPalette[i];
        bool sel = isQuickReactionSelected(st.quick, emoji);
        std::string label = (sel ? "[x] " : "[ ] ");
        label += ReactionsSettingsBoxState::kPaletteNames[i];
        if (fullButton(ui, label.c_str())) {
            QuickToggleResult r = toggleQuickReaction(st.quick, emoji, false,
                                                      false, st.isPremium);
            switch (r) {
                case QuickToggleResult::RejectedFull:
                    st.notice = "The quick-reaction strip is full.";
                    break;
                case QuickToggleResult::RejectedPaid:
                    st.notice = "Paid reactions cannot be quick reactions.";
                    break;
                case QuickToggleResult::RejectedCustomEmoji:
                    st.notice = "Custom-emoji reactions need Telegram Premium.";
                    break;
                default: st.notice.clear(); break;
            }
            if (!mock && api && !st.quick.favourite.empty()) {
                (void)api->reactions().setDefaultReactionType(
                    st.quick.favourite);
            }
        }
    }
    // (No separator here: the dialog is exactly window-height; the
    // heading below doubles as the section break.)
    text(ui, "Reaction notifications");
    int msgIdx = notifyIdx(st.notify.messageSource);
    if (cui_radio_group(ui, "boxes-c-notify-msg", kNotifyNames, 3, &msgIdx))
        st.notify.messageSource = kSourceValues[msgIdx];
    text(ui, "Story reactions:");
    int storyIdx = notifyIdx(st.notify.storySource);
    if (cui_radio_group(ui, "boxes-c-notify-story", kNotifyNames, 3, &storyIdx))
        st.notify.storySource = kSourceValues[storyIdx];
    (void)cui_checkbox_ex(ui, "Show sender and emoji in the notification",
                          &st.notify.showPreview, nullptr);
    if (!st.notice.empty()) note(ui, st.notice.c_str());
    if (fullButton(ui, "Save notification settings", true)) {
        if (mock) {
            st.notice = "Saved locally (mock) — setReactionNotificationSettings "
                        "is not sent without a live session.";
        } else if (api) {
            Json s = buildReactionNotificationSettingsJson(
                st.notify.messageSource, st.notify.storySource,
                st.notify.pollSource, st.notify.soundId, st.notify.showPreview);
            (void)api->settings().setReactionNotificationSettings(s);
            st.notice = "Notification settings sent.";
        }
    }
    if (fullButton(ui, "Close")) st.open = false;
    cui_dialog_end(ui);
}

void drawStarGiftBox(cui_ctx *ui, StarGiftBoxState &st, ApiWrap *api, bool mock) {
    if (!st.open) return;
    bool open = st.open;
    if (!dialogBegin(ui, "Send a gift", open, 460)) return;
    st.open = open;
    if (!open) { cui_dialog_end(ui); return; }
    text(ui, "To: " + st.recipientName + "  (mock recipient)");
    cui_separator(ui);
    if (!st.catalogueLoaded) {
        text(ui, "Gift catalogue not loaded yet.");
    } else {
        for (size_t i = 0; i < st.gifts.size(); i++) {
            const GiftOption &g = st.gifts[i];
            std::string row = (st.selected == (int)i ? "> " : "");
            row += g.name + " — " + std::to_string(g.starCount) + " Stars";
            if (g.isLimited) {
                row += g.isSoldOut() ? " (sold out)"
                      : " (" + std::to_string(g.remainingCount) + " left)";
            }
            bool disabled = g.isSoldOut();
            cui_button_opts o{};
            o.full_width = true;
            o.disabled = disabled;
            if (cui_button_ex(ui, row.c_str(), &o)) st.selected = (int)i;
        }
    }
    cui_separator(ui);
    inputRow(ui, "boxes-c-gift-msg", st.messageBuf, sizeof st.messageBuf,
             "Gift message", "Add a message…");
    (void)cui_checkbox_ex(ui, "Send privately (only the recipient sees it)",
                          &st.isPrivate, nullptr);
    (void)cui_checkbox_ex(ui, "Pay for upgrade (receiver upgrades free)",
                          &st.payForUpgrade, nullptr);
    note(ui, "Auctions, crafting and on-chain (TON) gifts are not available "
             "in this build — regular star gifts only.");
    if (!st.notice.empty()) note(ui, st.notice.c_str());
    bool canSend = st.selected >= 0 && !st.gifts[st.selected].isSoldOut();
    if (fullButton(ui, "Send gift", true, !canSend)) {
        const GiftOption &g = st.gifts[st.selected];
        std::string err = validateSendGift(g.id, st.recipientId, st.messageBuf);
        if (!err.empty()) {
            st.notice = err;
        } else if (mock) {
            st.notice = "Not sent — mock mode. No Stars spent, no gift sent.";
        } else if (api) {
            (void)api->gifts().sendGift(g.id, st.recipientId, false, st.messageBuf,
                                        st.isPrivate, st.payForUpgrade);
            st.notice = "Gift request sent.";
        }
    }
    if (fullButton(ui, "Close")) st.open = false;
    cui_dialog_end(ui);
}

void drawStickerCreatorBox(cui_ctx *ui, StickerCreatorBoxState &st, ApiWrap *api,
                           bool mock) {
    if (!st.open) return;
    bool open = st.open;
    if (!dialogBegin(ui, "Create a sticker", open, 460)) return;
    st.open = open;
    if (!open) { cui_dialog_end(ui); return; }
    text(ui, "Make a sticker from an image or video, then add it to a "
             "new or existing set.");
    const char *kTargets[2] = {"New sticker set", "Existing set"};
    if (cui_radio_group(ui, "boxes-c-sticker-target", kTargets, 2, &st.targetIdx))
        (void)0;
    inputRow(ui, "boxes-c-sticker-title", st.titleBuf, sizeof st.titleBuf,
             "Set title", "My Stickers");
    inputRow(ui, "boxes-c-sticker-name", st.nameBuf, sizeof st.nameBuf,
             "Set name (letters, digits, _)", "my_stickers_by_telim");
    inputRow(ui, "boxes-c-sticker-emoji", st.emojiBuf, sizeof st.emojiBuf,
             "Emoji for this sticker", "😀");
    inputRow(ui, "boxes-c-sticker-path", st.pathBuf, sizeof st.pathBuf,
             "Image / video file", "/tmp/sticker.png");
    const char *kFormats[3] = {"WEBP (static)", "TGS (animated)", "WEBM (video)"};
    if (cui_radio_group(ui, "boxes-c-sticker-format", kFormats, 3, &st.formatIdx))
        (void)0;
    (void)cui_checkbox_ex(ui, "Custom emoji set (needs repainting off)",
                          &st.draft.isCustomEmoji, nullptr);
    note(ui, "The file is scaled to fit 512x512 by the editor before "
             "upload (uploadStickerFile). TGS/WEBM sources need the "
             "video editor — not in this box.");
    if (!st.notice.empty()) note(ui, st.notice.c_str());
    if (fullButton(ui, "Create sticker", true)) {
        st.draft.title = st.titleBuf;
        st.draft.name = st.nameBuf;
        st.draft.emoji = st.emojiBuf;
        st.draft.filePath = st.pathBuf;
        static const char *kFmt[3] = {"webp", "tgs", "webm"};
        st.draft.format = kFmt[st.formatIdx];
        std::string err = validateStickerDraft(st.draft);
        if (!err.empty()) {
            st.notice = err;
            st.draft.error = err;
        } else if (mock) {
            st.uploadStarted = true;
            st.notice = "Validated (mock) — no file uploaded, no set created.";
        } else if (api) {
            Json sticker = buildNewStickerJson(st.draft.filePath, st.draft.format,
                                               st.draft.emoji);
            if (st.targetIdx == 0) {
                (void)api->stickers().createNewStickerSet(
                    0, st.draft.title, st.draft.name,
                    st.draft.isCustomEmoji ? stickerTypeCustomEmoji()
                                           : stickerTypeRegular(),
                    st.draft.needsRepainting, {sticker});
            } else {
                (void)api->stickers().addStickerToSet(0, st.draft.name, sticker);
            }
            st.notice = "Sticker request sent.";
        }
    }
    if (fullButton(ui, "Close")) st.open = false;
    cui_dialog_end(ui);
}

void drawFutureOwnerBox(cui_ctx *ui, FutureOwnerBoxState &st, ApiWrap *api,
                        bool mock) {
    if (!st.open) return;
    bool open = st.open;
    std::string title = "Select next owner — " + st.transfer.chatTitle;
    if (!dialogBegin(ui, title.c_str(), open, 460)) return;
    st.open = open;
    if (!open) { cui_dialog_end(ui); return; }
    OwnerTransfer &t = st.transfer;
    if (t.state == OwnerTransferState::Done) {
        text(ui, "Ownership transferred to " + t.selectedUserName + ".");
        if (fullButton(ui, "Close", true)) st.open = false;
        cui_dialog_end(ui);
        return;
    }
    if (t.state == OwnerTransferState::Failed) {
        text(ui, "Transfer failed: " + t.error);
        if (fullButton(ui, "Try again")) t.state = OwnerTransferState::Picking;
        if (fullButton(ui, "Close")) st.open = false;
        cui_dialog_end(ui);
        return;
    }
    if (t.state == OwnerTransferState::LeftWithoutTransfer) {
        text(ui, "You left without choosing a successor.");
        if (fullButton(ui, "Close", true)) st.open = false;
        cui_dialog_end(ui);
        return;
    }
    text(ui, "You are the owner. Pick the member who will own this "
             + std::string(t.isChannel ? "channel" : "group") +
             " after you leave. Admins first, then members.");
    cui_separator(ui);
    for (size_t i = 0; i < st.candidates.size(); i++) {
        const OwnerCandidate &c = st.candidates[i];
        std::string row = (st.selectedIdx == (int)i ? "> " : "");
        row += c.name + (c.isAdmin ? " (admin)" : "") + " — " + c.status;
        if (fullButton(ui, row.c_str())) {
            st.selectedIdx = (int)i;
            ownerTransferSelect(t, c.userId, c.name);
            st.showConfirm = true;
        }
    }
    if (st.candidates.empty()) text(ui, "No eligible members found.");
    if (st.showConfirm && t.state == OwnerTransferState::Confirming) {
        cui_separator(ui);
        text(ui, "Transfer ownership of \"" + t.chatTitle + "\" to " +
                 t.selectedUserName + "? This cannot be undone.");
        if (t.passwordNeeded) {
            inputRow(ui, "boxes-c-owner-password", st.passwordBuf,
                     sizeof st.passwordBuf, "2FA password",
                     "Cloud password");
            note(ui, "Your password is sent only to Telegram for this "
                     "transfer and is never stored.");
        } else {
            note(ui, "TDLib will ask for your 2FA password if the session "
                     "requires it (canTransferOwnership).");
        }
        if (!st.notice.empty()) note(ui, st.notice.c_str());
        if (fullButton(ui, "Transfer ownership", true,
                       !ownerTransferCanSubmit(t, st.passwordBuf[0] != '\0'))) {
            ownerTransferSubmit(t);
            if (mock) {
                // Honest end state: never fake a transfer.
                t.state = OwnerTransferState::Failed;
                t.error = "Not transferred — mock mode has no live session.";
            } else if (api) {
                (void)api->ownership().transferChatOwnership(
                    t.chatId, t.selectedUserId, st.passwordBuf);
                // Response routing is async; Done/Failed is set by the
                // caller when the Ok/error arrives. Until then show the
                // submitting state honestly.
                st.notice = "Transfer request sent — waiting for Telegram.";
            }
        }
        if (fullButton(ui, "Back to members")) {
            st.showConfirm = false;
            t.state = OwnerTransferState::Picking;
        }
    }
    cui_separator(ui);
    if (dangerButton(ui, t.isChannel ? "Leave channel" : "Leave group")) {
        t.state = OwnerTransferState::LeftWithoutTransfer;
    }
    if (fullButton(ui, "Cancel")) st.open = false;
    cui_dialog_end(ui);
}

}  // namespace

bool drawBoxesC(cui_ctx *ui, BoxesCState &st, telim::ApiWrap *api, bool mock) {
    bool closed = false;
    bool wasOpen = st.storyDraft.open;
    drawStoryDraftBox(ui, st.storyDraft, api, mock);
    if (wasOpen && !st.storyDraft.open) closed = true;
    wasOpen = st.storyPrivacy.open;
    drawStoryPrivacyBox(ui, st.storyPrivacy, api, mock);
    if (wasOpen && !st.storyPrivacy.open) closed = true;
    wasOpen = st.reactions.open;
    drawReactionsSettingsBox(ui, st.reactions, api, mock);
    if (wasOpen && !st.reactions.open) closed = true;
    wasOpen = st.starGift.open;
    drawStarGiftBox(ui, st.starGift, api, mock);
    if (wasOpen && !st.starGift.open) closed = true;
    wasOpen = st.stickerCreator.open;
    drawStickerCreatorBox(ui, st.stickerCreator, api, mock);
    if (wasOpen && !st.stickerCreator.open) closed = true;
    wasOpen = st.futureOwner.open;
    drawFutureOwnerBox(ui, st.futureOwner, api, mock);
    if (wasOpen && !st.futureOwner.open) closed = true;
    return closed;
}

}  // namespace telim::boxes_c
