// Telim — per-feature TDLib request managers (implementation).
//
// See managers.h: thin wrappers that build the Json request and call
// TdClient::send(). Field names and order follow td_api.tl v1.8.71.

#include "managers.h"

#include <random>

namespace telim::api {
namespace {

// {"@type": <type>}
Json req(const char *type) {
    Json j = Json::makeObj();
    j.set("@type", Json::makeStr(type));
    return j;
}

// Plain text wrapped as a formattedText object (text + empty entities).
Json formattedText(const std::string &text) {
    Json j = req("formattedText");
    j.set("text", Json::makeStr(text));
    j.set("entities", Json::makeArr());
    return j;
}

// {"@type": <type>} — for enum-style objects passed by @type string.
Json typed(const std::string &type) { return req(type.c_str()); }

Json int32Array(const std::vector<int32_t> &values) {
    Json a = Json::makeArr();
    for (int32_t v : values) a.push(Json::makeInt(v));
    return a;
}

Json int64Array(const std::vector<int64_t> &values) {
    Json a = Json::makeArr();
    for (int64_t v : values) a.push(Json::makeInt(v));
    return a;
}

Json jsonArray(const std::vector<Json> &values) {
    Json a = Json::makeArr();
    for (const Json &v : values) a.push(v);
    return a;
}

// messageSendOptions with a random non-zero int32 sending_id (app-specified
// per td_api.tl, echoed in messageSendingStatePending). All other fields
// are the plain defaults.
Json messageSendOptions() {
    std::random_device rd;
    int32_t sendingId = static_cast<int32_t>(rd());
    if (sendingId == 0) sendingId = 1;
    Json o = req("messageSendOptions");
    o.set("suggested_post_info", Json());
    o.set("disable_notification", Json::makeBool(false));
    o.set("from_background", Json::makeBool(false));
    o.set("protect_content", Json::makeBool(false));
    o.set("allow_paid_broadcast", Json::makeBool(false));
    o.set("paid_message_star_count", Json::makeInt(0));
    o.set("update_order_of_installed_sticker_sets", Json::makeBool(false));
    o.set("scheduling_state", Json());
    o.set("effect_id", Json::makeInt(0));
    o.set("sending_id", Json::makeInt(sendingId));
    o.set("only_preview", Json::makeBool(false));
    return o;
}

}  // namespace

// ---------------------------------------------------------------- polls
// tdesktop api/api_polls.*

int64_t PollsManager::setPollAnswer(int64_t chatId, int64_t messageId,
                                    const std::vector<int32_t> &optionIds) {
    Json r = req("setPollAnswer");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("message_id", Json::makeInt(messageId));
    r.set("option_ids", int32Array(optionIds));
    return td_.send(r);
}

int64_t PollsManager::getPollVoters(int64_t chatId, int64_t messageId,
                                    int32_t optionId, int32_t offset,
                                    int32_t limit) {
    Json r = req("getPollVoters");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("message_id", Json::makeInt(messageId));
    r.set("option_id", Json::makeInt(optionId));
    r.set("offset", Json::makeInt(offset));
    r.set("limit", Json::makeInt(limit));
    return td_.send(r);
}

int64_t PollsManager::stopPoll(int64_t chatId, int64_t messageId,
                               const Json &replyMarkup) {
    Json r = req("stopPoll");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("message_id", Json::makeInt(messageId));
    r.set("reply_markup", replyMarkup);
    return td_.send(r);
}

// ---------------------------------------------------------------- stickers
// tdesktop api/api_stickers.*

int64_t StickersManager::getStickerSet(int64_t setId) {
    Json r = req("getStickerSet");
    r.set("set_id", Json::makeInt(setId));
    return td_.send(r);
}

int64_t StickersManager::searchStickerSet(const std::string &name,
                                          bool ignoreCache) {
    Json r = req("searchStickerSet");
    r.set("name", Json::makeStr(name));
    r.set("ignore_cache", Json::makeBool(ignoreCache));
    return td_.send(r);
}

int64_t StickersManager::getStickers(const std::string &stickerType,
                                     const std::string &query, int32_t limit,
                                     int64_t chatId) {
    Json r = req("getStickers");
    r.set("sticker_type", typed(stickerType));
    r.set("query", Json::makeStr(query));
    r.set("limit", Json::makeInt(limit));
    r.set("chat_id", Json::makeInt(chatId));
    return td_.send(r);
}

int64_t StickersManager::getInstalledStickerSets(const std::string &stickerType) {
    Json r = req("getInstalledStickerSets");
    r.set("sticker_type", typed(stickerType));
    return td_.send(r);
}

int64_t StickersManager::getArchivedStickerSets(const std::string &stickerType,
                                                int64_t offsetStickerSetId,
                                                int32_t limit) {
    Json r = req("getArchivedStickerSets");
    r.set("sticker_type", typed(stickerType));
    r.set("offset_sticker_set_id", Json::makeInt(offsetStickerSetId));
    r.set("limit", Json::makeInt(limit));
    return td_.send(r);
}

int64_t StickersManager::getTrendingStickerSets(const std::string &stickerType,
                                                int32_t offset, int32_t limit) {
    Json r = req("getTrendingStickerSets");
    r.set("sticker_type", typed(stickerType));
    r.set("offset", Json::makeInt(offset));
    r.set("limit", Json::makeInt(limit));
    return td_.send(r);
}

int64_t StickersManager::getAttachedStickerSets(int32_t fileId) {
    Json r = req("getAttachedStickerSets");
    r.set("file_id", Json::makeInt(fileId));
    return td_.send(r);
}

int64_t StickersManager::getRecentStickers(bool isAttached) {
    Json r = req("getRecentStickers");
    r.set("is_attached", Json::makeBool(isAttached));
    return td_.send(r);
}

int64_t StickersManager::getFavoriteStickers() {
    return td_.send(req("getFavoriteStickers"));
}

int64_t StickersManager::getSavedAnimations() {
    return td_.send(req("getSavedAnimations"));
}

int64_t StickersManager::getCustomEmojiStickers(
    const std::vector<int64_t> &customEmojiIds) {
    Json r = req("getCustomEmojiStickers");
    r.set("custom_emoji_ids", int64Array(customEmojiIds));
    return td_.send(r);
}

int64_t StickersManager::getPremiumStickers(int32_t limit) {
    Json r = req("getPremiumStickers");
    r.set("limit", Json::makeInt(limit));
    return td_.send(r);
}

int64_t StickersManager::getGreetingStickers() {
    return td_.send(req("getGreetingStickers"));
}

int64_t StickersManager::createNewStickerSet(int64_t userId,
                                              const std::string &title,
                                              const std::string &name,
                                              const std::string &stickerType,
                                              bool needsRepainting,
                                              const std::vector<Json> &stickers,
                                              const std::string &source) {
    Json r = req("createNewStickerSet");
    r.set("user_id", Json::makeInt(userId));
    r.set("title", Json::makeStr(title));
    r.set("name", Json::makeStr(name));
    r.set("sticker_type", typed(stickerType));
    r.set("needs_repainting", Json::makeBool(needsRepainting));
    r.set("stickers", jsonArray(stickers));
    r.set("source", Json::makeStr(source));
    return td_.send(r);
}

int64_t StickersManager::addStickerToSet(int64_t userId, const std::string &name,
                                         const Json &sticker) {
    Json r = req("addStickerToSet");
    r.set("user_id", Json::makeInt(userId));
    r.set("name", Json::makeStr(name));
    r.set("sticker", sticker);
    return td_.send(r);
}

int64_t StickersManager::deleteStickerSet(const std::string &name) {
    Json r = req("deleteStickerSet");
    r.set("name", Json::makeStr(name));
    return td_.send(r);
}

int64_t StickersManager::changeStickerSet(int64_t setId, bool isInstalled,
                                          bool isArchived) {
    Json r = req("changeStickerSet");
    r.set("set_id", Json::makeInt(setId));
    r.set("is_installed", Json::makeBool(isInstalled));
    r.set("is_archived", Json::makeBool(isArchived));
    return td_.send(r);
}

int64_t StickersManager::reorderInstalledStickerSets(
    const std::string &stickerType, const std::vector<int64_t> &stickerSetIds) {
    Json r = req("reorderInstalledStickerSets");
    r.set("sticker_type", typed(stickerType));
    r.set("sticker_set_ids", int64Array(stickerSetIds));
    return td_.send(r);
}

int64_t StickersManager::addFavoriteSticker(const Json &sticker) {
    Json r = req("addFavoriteSticker");
    r.set("sticker", sticker);
    return td_.send(r);
}

int64_t StickersManager::removeFavoriteSticker(const Json &sticker) {
    Json r = req("removeFavoriteSticker");
    r.set("sticker", sticker);
    return td_.send(r);
}

int64_t StickersManager::addRecentSticker(bool isAttached, const Json &sticker) {
    Json r = req("addRecentSticker");
    r.set("is_attached", Json::makeBool(isAttached));
    r.set("sticker", sticker);
    return td_.send(r);
}

// ---------------------------------------------------------------- chat filters
// tdesktop api/api_chat_filters.*

int64_t ChatFiltersManager::createChatFolder(const Json &folder) {
    Json r = req("createChatFolder");
    r.set("folder", folder);
    return td_.send(r);
}

int64_t ChatFiltersManager::getChatFolder(int32_t folderId) {
    Json r = req("getChatFolder");
    r.set("chat_folder_id", Json::makeInt(folderId));
    return td_.send(r);
}

int64_t ChatFiltersManager::deleteChatFolder(
    int32_t folderId, const std::vector<int64_t> &leaveChatIds) {
    Json r = req("deleteChatFolder");
    r.set("chat_folder_id", Json::makeInt(folderId));
    r.set("leave_chat_ids", int64Array(leaveChatIds));
    return td_.send(r);
}

int64_t ChatFiltersManager::reorderChatFolders(
    const std::vector<int32_t> &folderIds, int32_t mainChatListPosition) {
    Json r = req("reorderChatFolders");
    r.set("chat_folder_ids", int32Array(folderIds));
    r.set("main_chat_list_position", Json::makeInt(mainChatListPosition));
    return td_.send(r);
}

int64_t ChatFiltersManager::getRecommendedChatFolders() {
    return td_.send(req("getRecommendedChatFolders"));
}

int64_t ChatFiltersManager::createChatFolderInviteLink(
    int32_t folderId, const std::string &name,
    const std::vector<int64_t> &chatIds) {
    Json r = req("createChatFolderInviteLink");
    r.set("chat_folder_id", Json::makeInt(folderId));
    r.set("name", Json::makeStr(name));
    r.set("chat_ids", int64Array(chatIds));
    return td_.send(r);
}

int64_t ChatFiltersManager::getChatFolderInviteLinks(int32_t folderId) {
    Json r = req("getChatFolderInviteLinks");
    r.set("chat_folder_id", Json::makeInt(folderId));
    return td_.send(r);
}

int64_t ChatFiltersManager::editChatFolderInviteLink(
    int32_t folderId, const std::string &inviteLink, const std::string &name,
    const std::vector<int64_t> &chatIds) {
    Json r = req("editChatFolderInviteLink");
    r.set("chat_folder_id", Json::makeInt(folderId));
    r.set("invite_link", Json::makeStr(inviteLink));
    r.set("name", Json::makeStr(name));
    r.set("chat_ids", int64Array(chatIds));
    return td_.send(r);
}

int64_t ChatFiltersManager::deleteChatFolderInviteLink(
    int32_t folderId, const std::string &inviteLink) {
    Json r = req("deleteChatFolderInviteLink");
    r.set("chat_folder_id", Json::makeInt(folderId));
    r.set("invite_link", Json::makeStr(inviteLink));
    return td_.send(r);
}

int64_t ChatFiltersManager::getChatsForChatFolderInviteLink(int32_t folderId) {
    Json r = req("getChatsForChatFolderInviteLink");
    r.set("chat_folder_id", Json::makeInt(folderId));
    return td_.send(r);
}

int64_t ChatFiltersManager::toggleChatFolderTags(bool areTagsEnabled) {
    Json r = req("toggleChatFolderTags");
    r.set("are_tags_enabled", Json::makeBool(areTagsEnabled));
    return td_.send(r);
}

int64_t ChatFiltersManager::getChatFolderNewChats(int32_t folderId) {
    Json r = req("getChatFolderNewChats");
    r.set("chat_folder_id", Json::makeInt(folderId));
    return td_.send(r);
}

int64_t ChatFiltersManager::getChatFolderChatCount(const Json &folder) {
    Json r = req("getChatFolderChatCount");
    r.set("folder", folder);
    return td_.send(r);
}

// ---------------------------------------------------------------- invites
// tdesktop api/api_invites.*

int64_t InvitesManager::createChatInviteLink(int64_t chatId,
                                             const std::string &name,
                                             int32_t expirationDate,
                                             int32_t memberLimit,
                                             bool createsJoinRequest) {
    Json r = req("createChatInviteLink");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("name", Json::makeStr(name));
    r.set("expiration_date", Json::makeInt(expirationDate));
    r.set("member_limit", Json::makeInt(memberLimit));
    r.set("creates_join_request", Json::makeBool(createsJoinRequest));
    return td_.send(r);
}

int64_t InvitesManager::editChatInviteLink(int64_t chatId,
                                           const std::string &inviteLink,
                                           const std::string &name,
                                           int32_t expirationDate,
                                           int32_t memberLimit,
                                           bool createsJoinRequest) {
    Json r = req("editChatInviteLink");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("invite_link", Json::makeStr(inviteLink));
    r.set("name", Json::makeStr(name));
    r.set("expiration_date", Json::makeInt(expirationDate));
    r.set("member_limit", Json::makeInt(memberLimit));
    r.set("creates_join_request", Json::makeBool(createsJoinRequest));
    return td_.send(r);
}

int64_t InvitesManager::revokeChatInviteLink(int64_t chatId,
                                             const std::string &inviteLink) {
    Json r = req("revokeChatInviteLink");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("invite_link", Json::makeStr(inviteLink));
    return td_.send(r);
}

int64_t InvitesManager::deleteRevokedChatInviteLink(
    int64_t chatId, const std::string &inviteLink) {
    Json r = req("deleteRevokedChatInviteLink");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("invite_link", Json::makeStr(inviteLink));
    return td_.send(r);
}

int64_t InvitesManager::getChatInviteLink(int64_t chatId,
                                          const std::string &inviteLink) {
    Json r = req("getChatInviteLink");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("invite_link", Json::makeStr(inviteLink));
    return td_.send(r);
}

int64_t InvitesManager::getChatInviteLinkMembers(
    int64_t chatId, const std::string &inviteLink,
    bool onlyWithExpiredSubscription, const Json &offsetMember, int32_t limit) {
    Json r = req("getChatInviteLinkMembers");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("invite_link", Json::makeStr(inviteLink));
    r.set("only_with_expired_subscription",
          Json::makeBool(onlyWithExpiredSubscription));
    r.set("offset_member", offsetMember);
    r.set("limit", Json::makeInt(limit));
    return td_.send(r);
}

int64_t InvitesManager::checkChatInviteLink(const std::string &inviteLink) {
    Json r = req("checkChatInviteLink");
    r.set("invite_link", Json::makeStr(inviteLink));
    return td_.send(r);
}

int64_t InvitesManager::joinChatByInviteLink(const std::string &inviteLink) {
    Json r = req("joinChatByInviteLink");
    r.set("invite_link", Json::makeStr(inviteLink));
    return td_.send(r);
}

int64_t InvitesManager::createChatSubscriptionInviteLink(
    int64_t chatId, const std::string &name, const Json &subscriptionPricing) {
    Json r = req("createChatSubscriptionInviteLink");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("name", Json::makeStr(name));
    r.set("subscription_pricing", subscriptionPricing);
    return td_.send(r);
}

int64_t InvitesManager::getChatJoinRequests(int64_t chatId,
                                            const std::string &inviteLink,
                                            const std::string &query,
                                            const Json &offsetRequest,
                                            int32_t limit) {
    Json r = req("getChatJoinRequests");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("invite_link", Json::makeStr(inviteLink));
    r.set("query", Json::makeStr(query));
    r.set("offset_request", offsetRequest);
    r.set("limit", Json::makeInt(limit));
    return td_.send(r);
}

// ---------------------------------------------------------------- premium
// tdesktop api/api_premium.*

int64_t PremiumManager::checkPremiumGiftCode(const std::string &code) {
    Json r = req("checkPremiumGiftCode");
    r.set("code", Json::makeStr(code));
    return td_.send(r);
}

int64_t PremiumManager::applyPremiumGiftCode(const std::string &code) {
    Json r = req("applyPremiumGiftCode");
    r.set("code", Json::makeStr(code));
    return td_.send(r);
}

int64_t PremiumManager::getGiveawayInfo(int64_t chatId, int64_t messageId) {
    Json r = req("getGiveawayInfo");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("message_id", Json::makeInt(messageId));
    return td_.send(r);
}

int64_t PremiumManager::launchPrepaidGiveaway(int64_t chatId, int64_t giveawayId,
                                              const Json &parameters,
                                              int32_t winnerCount,
                                              int64_t starCount) {
    Json r = req("launchPrepaidGiveaway");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("giveaway_id", Json::makeInt(giveawayId));
    r.set("parameters", parameters);
    r.set("winner_count", Json::makeInt(winnerCount));
    r.set("star_count", Json::makeInt(starCount));
    return td_.send(r);
}

int64_t PremiumManager::giftPremiumWithStars(int64_t userId, int64_t starCount,
                                             int32_t monthCount,
                                             const std::string &text) {
    Json r = req("giftPremiumWithStars");
    r.set("user_id", Json::makeInt(userId));
    r.set("star_count", Json::makeInt(starCount));
    r.set("month_count", Json::makeInt(monthCount));
    r.set("text", formattedText(text));
    return td_.send(r);
}

int64_t PremiumManager::refundStarPayment(
    int64_t userId, const std::string &telegramPaymentChargeId) {
    Json r = req("refundStarPayment");
    r.set("user_id", Json::makeInt(userId));
    r.set("telegram_payment_charge_id", Json::makeStr(telegramPaymentChargeId));
    return td_.send(r);
}

// ---------------------------------------------------------------- stars
// tdesktop api/api_stars.*

int64_t StarsManager::getStarTransactions(const Json &ownerId,
                                          const std::string &subscriptionId,
                                          const std::string &direction,
                                          const std::string &offset,
                                          int32_t limit) {
    Json r = req("getStarTransactions");
    r.set("owner_id", ownerId);
    r.set("subscription_id", Json::makeStr(subscriptionId));
    r.set("direction", typed(direction));
    r.set("offset", Json::makeStr(offset));
    r.set("limit", Json::makeInt(limit));
    return td_.send(r);
}

int64_t StarsManager::getStarPaymentOptions() {
    return td_.send(req("getStarPaymentOptions"));
}

int64_t StarsManager::getStarGiftPaymentOptions(int64_t userId) {
    Json r = req("getStarGiftPaymentOptions");
    r.set("user_id", Json::makeInt(userId));
    return td_.send(r);
}

int64_t StarsManager::getStarGiveawayPaymentOptions() {
    return td_.send(req("getStarGiveawayPaymentOptions"));
}

int64_t StarsManager::getStarRevenueStatistics(const Json &ownerId, bool isDark) {
    Json r = req("getStarRevenueStatistics");
    r.set("owner_id", ownerId);
    r.set("is_dark", Json::makeBool(isDark));
    return td_.send(r);
}

int64_t StarsManager::getStarSubscriptions(bool onlyExpiring,
                                           const std::string &offset) {
    Json r = req("getStarSubscriptions");
    r.set("only_expiring", Json::makeBool(onlyExpiring));
    r.set("offset", Json::makeStr(offset));
    return td_.send(r);
}

int64_t StarsManager::editStarSubscription(const std::string &subscriptionId,
                                           bool isCanceled) {
    Json r = req("editStarSubscription");
    r.set("subscription_id", Json::makeStr(subscriptionId));
    r.set("is_canceled", Json::makeBool(isCanceled));
    return td_.send(r);
}

int64_t StarsManager::getStarWithdrawalUrl(const Json &ownerId, int64_t starCount,
                                           const std::string &password) {
    Json r = req("getStarWithdrawalUrl");
    r.set("owner_id", ownerId);
    r.set("star_count", Json::makeInt(starCount));
    r.set("password", Json::makeStr(password));
    return td_.send(r);
}

// ---------------------------------------------------------------- stories
// tdesktop api/api_stories.*

int64_t StoriesManager::postStory(int64_t chatId, const Json &content,
                                  const Json &areas, const Json &caption,
                                  const Json &music,
                                  const Json &privacySettings,
                                  const std::vector<int32_t> &albumIds,
                                  int32_t activePeriod,
                                  const Json &fromStoryFullId,
                                  bool isPostedToChatPage,
                                  bool protectContent) {
    Json r = req("postStory");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("content", content);
    r.set("areas", areas);
    r.set("caption", caption);
    r.set("music", music);
    r.set("privacy_settings", privacySettings);
    r.set("album_ids", int32Array(albumIds));
    r.set("active_period", Json::makeInt(activePeriod));
    r.set("from_story_full_id", fromStoryFullId);
    r.set("is_posted_to_chat_page", Json::makeBool(isPostedToChatPage));
    r.set("protect_content", Json::makeBool(protectContent));
    return td_.send(r);
}

int64_t StoriesManager::editStory(int64_t chatId, int32_t storyId,
                                  const Json &content, const Json &areas,
                                  const Json &caption) {
    Json r = req("editStory");
    r.set("story_poster_chat_id", Json::makeInt(chatId));
    r.set("story_id", Json::makeInt(storyId));
    r.set("content", content);
    r.set("areas", areas);
    r.set("caption", caption);
    return td_.send(r);
}

int64_t StoriesManager::deleteStory(int64_t chatId, int32_t storyId) {
    Json r = req("deleteStory");
    r.set("story_poster_chat_id", Json::makeInt(chatId));
    r.set("story_id", Json::makeInt(storyId));
    return td_.send(r);
}

int64_t StoriesManager::canPostStory(int64_t chatId) {
    Json r = req("canPostStory");
    r.set("chat_id", Json::makeInt(chatId));
    return td_.send(r);
}

int64_t StoriesManager::getChatActiveStories(int64_t chatId) {
    Json r = req("getChatActiveStories");
    r.set("chat_id", Json::makeInt(chatId));
    return td_.send(r);
}

int64_t StoriesManager::getStory(int64_t chatId, int32_t storyId,
                                 bool onlyLocal) {
    Json r = req("getStory");
    r.set("story_poster_chat_id", Json::makeInt(chatId));
    r.set("story_id", Json::makeInt(storyId));
    r.set("only_local", Json::makeBool(onlyLocal));
    return td_.send(r);
}

int64_t StoriesManager::activateStoryStealthMode() {
    return td_.send(req("activateStoryStealthMode"));
}

int64_t StoriesManager::setStoryReaction(int64_t chatId, int32_t storyId,
                                         const Json &reactionType,
                                         bool updateRecentReactions) {
    Json r = req("setStoryReaction");
    r.set("story_poster_chat_id", Json::makeInt(chatId));
    r.set("story_id", Json::makeInt(storyId));
    r.set("reaction_type", reactionType);
    r.set("update_recent_reactions", Json::makeBool(updateRecentReactions));
    return td_.send(r);
}

int64_t StoriesManager::getChatStoryInteractions(int64_t chatId, int32_t storyId,
                                                 const Json &reactionType,
                                                 bool preferForwards,
                                                 const std::string &offset,
                                                 int32_t limit) {
    Json r = req("getChatStoryInteractions");
    r.set("story_poster_chat_id", Json::makeInt(chatId));
    r.set("story_id", Json::makeInt(storyId));
    r.set("reaction_type", reactionType);
    r.set("prefer_forwards", Json::makeBool(preferForwards));
    r.set("offset", Json::makeStr(offset));
    r.set("limit", Json::makeInt(limit));
    return td_.send(r);
}

int64_t StoriesManager::getStoryPublicForwards(int64_t chatId, int32_t storyId,
                                               const std::string &offset,
                                               int32_t limit) {
    Json r = req("getStoryPublicForwards");
    r.set("story_poster_chat_id", Json::makeInt(chatId));
    r.set("story_id", Json::makeInt(storyId));
    r.set("offset", Json::makeStr(offset));
    r.set("limit", Json::makeInt(limit));
    return td_.send(r);
}

int64_t StoriesManager::getChatArchivedStories(int64_t chatId, int32_t fromStoryId,
                                               int32_t limit) {
    Json r = req("getChatArchivedStories");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("from_story_id", Json::makeInt(fromStoryId));
    r.set("limit", Json::makeInt(limit));
    return td_.send(r);
}

// ---------------------------------------------------------------- bots
// tdesktop api/api_bots.*

int64_t BotsManager::answerCallbackQuery(int64_t callbackQueryId,
                                         const std::string &text, bool showAlert,
                                         const std::string &url,
                                         int32_t cacheTime) {
    Json r = req("answerCallbackQuery");
    r.set("callback_query_id", Json::makeInt(callbackQueryId));
    r.set("text", Json::makeStr(text));
    r.set("show_alert", Json::makeBool(showAlert));
    r.set("url", Json::makeStr(url));
    r.set("cache_time", Json::makeInt(cacheTime));
    return td_.send(r);
}

int64_t BotsManager::getCallbackQueryAnswer(int64_t chatId, int64_t messageId,
                                           const Json &payload) {
    Json r = req("getCallbackQueryAnswer");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("message_id", Json::makeInt(messageId));
    r.set("payload", payload);
    return td_.send(r);
}

int64_t BotsManager::sendBotStartMessage(int64_t botUserId, int64_t chatId,
                                         const std::string &parameter) {
    Json r = req("sendBotStartMessage");
    r.set("bot_user_id", Json::makeInt(botUserId));
    r.set("chat_id", Json::makeInt(chatId));
    r.set("parameter", Json::makeStr(parameter));
    return td_.send(r);
}

int64_t BotsManager::getInlineQueryResults(int64_t botUserId, int64_t chatId,
                                           const Json &userLocation,
                                           const std::string &query,
                                           const std::string &offset) {
    Json r = req("getInlineQueryResults");
    r.set("bot_user_id", Json::makeInt(botUserId));
    r.set("chat_id", Json::makeInt(chatId));
    r.set("user_location", userLocation);
    r.set("query", Json::makeStr(query));
    r.set("offset", Json::makeStr(offset));
    return td_.send(r);
}

int64_t BotsManager::answerInlineQuery(int64_t inlineQueryId, bool isPersonal,
                                       const Json &button,
                                       const std::vector<Json> &results,
                                       int32_t cacheTime,
                                       const std::string &nextOffset) {
    Json r = req("answerInlineQuery");
    r.set("inline_query_id", Json::makeInt(inlineQueryId));
    r.set("is_personal", Json::makeBool(isPersonal));
    r.set("button", button);
    r.set("results", jsonArray(results));
    r.set("cache_time", Json::makeInt(cacheTime));
    r.set("next_offset", Json::makeStr(nextOffset));
    return td_.send(r);
}

int64_t BotsManager::sendInlineQueryResultMessage(
    int64_t chatId, const Json &topicId, const Json &replyTo, int64_t queryId,
    const std::string &resultId, bool hideViaBot) {
    Json r = req("sendInlineQueryResultMessage");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("topic_id", topicId);
    r.set("reply_to", replyTo);
    r.set("options", messageSendOptions());
    r.set("query_id", Json::makeInt(queryId));
    r.set("result_id", Json::makeStr(resultId));
    r.set("hide_via_bot", Json::makeBool(hideViaBot));
    return td_.send(r);
}

int64_t BotsManager::getBotInfoDescription(int64_t botUserId,
                                           const std::string &languageCode) {
    Json r = req("getBotInfoDescription");
    r.set("bot_user_id", Json::makeInt(botUserId));
    r.set("language_code", Json::makeStr(languageCode));
    return td_.send(r);
}

int64_t BotsManager::setBotInfoDescription(int64_t botUserId,
                                           const std::string &languageCode,
                                           const std::string &description) {
    Json r = req("setBotInfoDescription");
    r.set("bot_user_id", Json::makeInt(botUserId));
    r.set("language_code", Json::makeStr(languageCode));
    r.set("description", Json::makeStr(description));
    return td_.send(r);
}

int64_t BotsManager::getBotInfoShortDescription(
    int64_t botUserId, const std::string &languageCode) {
    Json r = req("getBotInfoShortDescription");
    r.set("bot_user_id", Json::makeInt(botUserId));
    r.set("language_code", Json::makeStr(languageCode));
    return td_.send(r);
}

int64_t BotsManager::setBotInfoShortDescription(
    int64_t botUserId, const std::string &languageCode,
    const std::string &shortDescription) {
    Json r = req("setBotInfoShortDescription");
    r.set("bot_user_id", Json::makeInt(botUserId));
    r.set("language_code", Json::makeStr(languageCode));
    r.set("short_description", Json::makeStr(shortDescription));
    return td_.send(r);
}

int64_t BotsManager::getBotName(int64_t botUserId,
                                const std::string &languageCode) {
    Json r = req("getBotName");
    r.set("bot_user_id", Json::makeInt(botUserId));
    r.set("language_code", Json::makeStr(languageCode));
    return td_.send(r);
}

int64_t BotsManager::setBotName(int64_t botUserId,
                                const std::string &languageCode,
                                const std::string &name) {
    Json r = req("setBotName");
    r.set("bot_user_id", Json::makeInt(botUserId));
    r.set("language_code", Json::makeStr(languageCode));
    r.set("name", Json::makeStr(name));
    return td_.send(r);
}

int64_t BotsManager::getBotMediaPreviews(int64_t botUserId) {
    Json r = req("getBotMediaPreviews");
    r.set("bot_user_id", Json::makeInt(botUserId));
    return td_.send(r);
}

int64_t BotsManager::addBotMediaPreview(int64_t botUserId,
                                        const std::string &languageCode,
                                        const Json &content) {
    Json r = req("addBotMediaPreview");
    r.set("bot_user_id", Json::makeInt(botUserId));
    r.set("language_code", Json::makeStr(languageCode));
    r.set("content", content);
    return td_.send(r);
}

int64_t BotsManager::editBotMediaPreview(int64_t botUserId,
                                         const std::string &languageCode,
                                         int32_t fileId, const Json &content) {
    Json r = req("editBotMediaPreview");
    r.set("bot_user_id", Json::makeInt(botUserId));
    r.set("language_code", Json::makeStr(languageCode));
    r.set("file_id", Json::makeInt(fileId));
    r.set("content", content);
    return td_.send(r);
}

int64_t BotsManager::reorderBotMediaPreviews(int64_t botUserId,
                                             const std::string &languageCode,
                                             const std::vector<int32_t> &fileIds) {
    Json r = req("reorderBotMediaPreviews");
    r.set("bot_user_id", Json::makeInt(botUserId));
    r.set("language_code", Json::makeStr(languageCode));
    r.set("file_ids", int32Array(fileIds));
    return td_.send(r);
}

int64_t BotsManager::getBotSimilarBots(int64_t botUserId) {
    Json r = req("getBotSimilarBots");
    r.set("bot_user_id", Json::makeInt(botUserId));
    return td_.send(r);
}

// ---------------------------------------------------------------- reactions
// tdesktop api/api_reactions.*

int64_t ReactionsManager::setMessageReactions(
    int64_t chatId, int64_t messageId, const std::vector<Json> &reactions,
    bool isBig) {
    Json r = req("setMessageReactions");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("message_id", Json::makeInt(messageId));
    r.set("reaction_types", jsonArray(reactions));
    r.set("is_big", Json::makeBool(isBig));
    return td_.send(r);
}

int64_t ReactionsManager::addMessageReaction(int64_t chatId, int64_t messageId,
                                             const Json &reaction, bool isBig,
                                             bool updateRecentReactions) {
    Json r = req("addMessageReaction");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("message_id", Json::makeInt(messageId));
    r.set("reaction_type", reaction);
    r.set("is_big", Json::makeBool(isBig));
    r.set("update_recent_reactions", Json::makeBool(updateRecentReactions));
    return td_.send(r);
}

int64_t ReactionsManager::removeMessageReaction(int64_t chatId, int64_t messageId,
                                                const Json &reaction) {
    Json r = req("removeMessageReaction");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("message_id", Json::makeInt(messageId));
    r.set("reaction_type", reaction);
    return td_.send(r);
}

int64_t ReactionsManager::getMessageAddedReactions(int64_t chatId,
                                                   int64_t messageId,
                                                   const Json &reaction,
                                                   const std::string &offset,
                                                   int32_t limit) {
    Json r = req("getMessageAddedReactions");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("message_id", Json::makeInt(messageId));
    r.set("reaction_type", reaction);
    r.set("offset", Json::makeStr(offset));
    r.set("limit", Json::makeInt(limit));
    return td_.send(r);
}

int64_t ReactionsManager::getMessageViewers(int64_t chatId, int64_t messageId) {
    Json r = req("getMessageViewers");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("message_id", Json::makeInt(messageId));
    return td_.send(r);
}

int64_t ReactionsManager::viewMessages(int64_t chatId,
                                       const std::vector<int64_t> &messageIds,
                                       const Json &source, bool forceRead) {
    Json r = req("viewMessages");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("message_ids", int64Array(messageIds));
    r.set("source", source);
    r.set("force_read", Json::makeBool(forceRead));
    return td_.send(r);
}

// ---------------------------------------------------------------- files
int64_t FilesManager::downloadFile(int32_t fileId, int32_t priority,
                                   int64_t offset, int64_t limit,
                                   bool synchronous) {
    Json r = req("downloadFile");
    r.set("file_id", Json::makeInt(fileId));
    r.set("priority", Json::makeInt(priority));
    r.set("offset", Json::makeInt(offset));
    r.set("limit", Json::makeInt(limit));
    r.set("synchronous", Json::makeBool(synchronous));
    return td_.send(r);
}

int64_t FilesManager::cancelDownloadFile(int32_t fileId, bool onlyIfPending) {
    Json r = req("cancelDownloadFile");
    r.set("file_id", Json::makeInt(fileId));
    r.set("only_if_pending", Json::makeBool(onlyIfPending));
    return td_.send(r);
}

int64_t FilesManager::getFile(int32_t fileId) {
    Json r = req("getFile");
    r.set("file_id", Json::makeInt(fileId));
    return td_.send(r);
}

int64_t FilesManager::getRemoteFile(const std::string &remoteFileId,
                                    const std::string &fileType) {
    Json r = req("getRemoteFile");
    r.set("remote_file_id", Json::makeStr(remoteFileId));
    r.set("file_type", typed(fileType));
    return td_.send(r);
}

int64_t FilesManager::addFileToDownloads(int32_t fileId, int64_t chatId,
                                         int64_t messageId, int32_t priority) {
    Json r = req("addFileToDownloads");
    r.set("file_id", Json::makeInt(fileId));
    r.set("chat_id", Json::makeInt(chatId));
    r.set("message_id", Json::makeInt(messageId));
    r.set("priority", Json::makeInt(priority));
    return td_.send(r);
}

// NOTE: shared-media search is ApiWrap::searchChatMessages (apiwrap),
// which already takes a SearchMessagesFilter @type string — the
// inspector uses it directly, so FilesManager does not duplicate it.

}  // namespace telim::api
