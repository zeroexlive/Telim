// Telim — per-feature TDLib request managers (implementation).
//
// See managers.h: thin wrappers that build the Json request and call
// TdClient::send(). Field names and order follow td_api.tl v1.8.71.

#include "managers.h"

#include <cstdio>
#include <ctime>
#include <random>
#include <utility>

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

// Boxes C: sticker-creator cluster (upload / cover / reorder / remove /
// emoji mapping). `sticker`/`thumbnail` are InputFile objects.
int64_t StickersManager::uploadStickerFile(int64_t userId,
                                           const std::string &format,
                                           const Json &sticker) {
    Json r = req("uploadStickerFile");
    r.set("user_id", Json::makeInt(userId));
    r.set("sticker_format", typed(format));
    r.set("sticker", sticker);
    return td_.send(r);
}

int64_t StickersManager::setStickerSetThumbnail(int64_t userId,
                                                const std::string &name,
                                                const Json &thumbnail,
                                                const std::string &format) {
    Json r = req("setStickerSetThumbnail");
    r.set("user_id", Json::makeInt(userId));
    r.set("name", Json::makeStr(name));
    r.set("thumbnail", thumbnail);
    r.set("format", typed(format));
    return td_.send(r);
}

int64_t StickersManager::setStickerPositionInSet(const Json &sticker,
                                                 int32_t position) {
    Json r = req("setStickerPositionInSet");
    r.set("sticker", sticker);
    r.set("position", Json::makeInt(position));
    return td_.send(r);
}

int64_t StickersManager::removeStickerFromSet(const Json &sticker) {
    Json r = req("removeStickerFromSet");
    r.set("sticker", sticker);
    return td_.send(r);
}

int64_t StickersManager::setStickerEmojis(const Json &sticker,
                                          const std::string &emojis) {
    Json r = req("setStickerEmojis");
    r.set("sticker", sticker);
    r.set("emojis", Json::makeStr(emojis));
    return td_.send(r);
}

// ---------------------------------------------------------------- chat filters
// tdesktop api/api_chat_filters.*

int64_t ChatFiltersManager::createChatFolder(const Json &folder) {
    Json r = req("createChatFolder");
    r.set("folder", folder);
    return td_.send(r);
}

int64_t ChatFiltersManager::editChatFolder(int32_t folderId,
                                           const Json &folder) {
    Json r = req("editChatFolder");
    r.set("chat_folder_id", Json::makeInt(folderId));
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

// Boxes C: story privacy (story_id only — no chat id in the scheme),
// close friends, story albums.
int64_t StoriesManager::setStoryPrivacySettings(int32_t storyId,
                                                const Json &privacySettings) {
    Json r = req("setStoryPrivacySettings");
    r.set("story_id", Json::makeInt(storyId));
    r.set("privacy_settings", privacySettings);
    return td_.send(r);
}

int64_t StoriesManager::setCloseFriends(const std::vector<int64_t> &userIds) {
    Json r = req("setCloseFriends");
    r.set("user_ids", int64Array(userIds));
    return td_.send(r);
}

int64_t StoriesManager::getCloseFriends() {
    return td_.send(req("getCloseFriends"));
}

int64_t StoriesManager::createStoryAlbum(int64_t chatId, const std::string &name,
                                         const std::vector<int32_t> &storyIds) {
    Json r = req("createStoryAlbum");
    r.set("story_poster_chat_id", Json::makeInt(chatId));
    r.set("name", Json::makeStr(name));
    r.set("story_ids", int32Array(storyIds));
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

// Boxes C: favourite (quick) reaction + per-message available reactions.
int64_t ReactionsManager::setDefaultReactionType(const std::string &emoji) {
    Json r = req("setDefaultReactionType");
    if (emoji.empty()) {
        r.set("reaction_type", Json());  // null clears the default
    } else {
        Json t = req("reactionTypeEmoji");
        t.set("emoji", Json::makeStr(emoji));
        r.set("reaction_type", t);
    }
    return td_.send(r);
}

int64_t ReactionsManager::getMessageAvailableReactions(int64_t chatId,
                                                       int64_t messageId,
                                                       int32_t rowSize) {
    Json r = req("getMessageAvailableReactions");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("message_id", Json::makeInt(messageId));
    r.set("row_size", Json::makeInt(rowSize));
    return td_.send(r);
}

// ---------------------------------------------------------------- gifts
// tdesktop boxes/ star-gift cluster — Boxes C.

int64_t GiftsManager::getAvailableGifts() {
    return td_.send(req("getAvailableGifts"));
}

int64_t GiftsManager::canSendGift(int64_t giftId) {
    Json r = req("canSendGift");
    r.set("gift_id", Json::makeInt(giftId));
    return td_.send(r);
}

int64_t GiftsManager::sendGift(int64_t giftId, int64_t ownerId, bool ownerIsChat,
                               const std::string &text, bool isPrivate,
                               bool payForUpgrade) {
    Json r = req("sendGift");
    r.set("gift_id", Json::makeInt(giftId));
    Json owner;
    if (ownerIsChat) {
        owner = req("messageSenderChat");
        owner.set("chat_id", Json::makeInt(ownerId));
    } else {
        owner = req("messageSenderUser");
        owner.set("user_id", Json::makeInt(ownerId));
    }
    r.set("owner_id", owner);
    r.set("text", formattedText(text));
    r.set("is_private", Json::makeBool(isPrivate));
    r.set("pay_for_upgrade", Json::makeBool(payForUpgrade));
    return td_.send(r);
}

int64_t GiftsManager::transferGift(const std::string &receivedGiftId,
                                   int64_t newOwnerId, int64_t starCount) {
    Json r = req("transferGift");
    r.set("business_connection_id", Json::makeStr(""));
    r.set("received_gift_id", Json::makeStr(receivedGiftId));
    Json owner = req("messageSenderUser");
    owner.set("user_id", Json::makeInt(newOwnerId));
    r.set("new_owner_id", owner);
    r.set("star_count", Json::makeInt(starCount));
    return td_.send(r);
}

int64_t GiftsManager::getGiftCollections(const Json &ownerId) {
    Json r = req("getGiftCollections");
    r.set("owner_id", ownerId);
    return td_.send(r);
}

// ---------------------------------------------------------------- ownership
// tdesktop boxes/select_future_owner_box.cpp — Boxes C.

int64_t OwnershipManager::canTransferOwnership() {
    return td_.send(req("canTransferOwnership"));
}

int64_t OwnershipManager::transferChatOwnership(int64_t chatId, int64_t userId,
                                                const std::string &password) {
    Json r = req("transferChatOwnership");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("user_id", Json::makeInt(userId));
    r.set("password", Json::makeStr(password));
    return td_.send(r);
}

int64_t OwnershipManager::getChatOwnerAfterLeaving(int64_t chatId) {
    Json r = req("getChatOwnerAfterLeaving");
    r.set("chat_id", Json::makeInt(chatId));
    return td_.send(r);
}

// ---------------------------------------------------------------- info
// tdesktop info/ + statistics/.

int64_t InfoManager::getUserFullInfo(int64_t userId) {
    Json r = req("getUserFullInfo");
    r.set("user_id", Json::makeInt(userId));
    return td_.send(r);
}

int64_t InfoManager::getSupergroupMembers(int64_t supergroupId,
                                          const Json &filter, int32_t offset,
                                          int32_t limit) {
    Json r = req("getSupergroupMembers");
    r.set("supergroup_id", Json::makeInt(supergroupId));
    r.set("filter", filter);
    r.set("offset", Json::makeInt(offset));
    r.set("limit", Json::makeInt(limit));
    return td_.send(r);
}

int64_t InfoManager::searchChatMembers(int64_t chatId,
                                       const std::string &query, int32_t limit,
                                       const Json &filter) {
    Json r = req("searchChatMembers");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("query", Json::makeStr(query));
    r.set("limit", Json::makeInt(limit));
    r.set("filter", filter);
    return td_.send(r);
}

int64_t InfoManager::getChatMember(int64_t chatId, const Json &memberId) {
    Json r = req("getChatMember");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("member_id", memberId);
    return td_.send(r);
}

int64_t InfoManager::getChatAdministrators(int64_t chatId) {
    Json r = req("getChatAdministrators");
    r.set("chat_id", Json::makeInt(chatId));
    return td_.send(r);
}

int64_t InfoManager::getGroupsInCommon(int64_t userId, int64_t offsetChatId,
                                       int32_t limit) {
    Json r = req("getGroupsInCommon");
    r.set("user_id", Json::makeInt(userId));
    r.set("offset_chat_id", Json::makeInt(offsetChatId));
    r.set("limit", Json::makeInt(limit));
    return td_.send(r);
}

int64_t InfoManager::getChatSimilarChats(int64_t chatId) {
    Json r = req("getChatSimilarChats");
    r.set("chat_id", Json::makeInt(chatId));
    return td_.send(r);
}

int64_t InfoManager::getChatSimilarChatCount(int64_t chatId,
                                             bool returnLocal) {
    Json r = req("getChatSimilarChatCount");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("return_local", Json::makeBool(returnLocal));
    return td_.send(r);
}

int64_t InfoManager::getChatStatistics(int64_t chatId, bool isDark) {
    Json r = req("getChatStatistics");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("is_dark", Json::makeBool(isDark));
    return td_.send(r);
}

int64_t InfoManager::getMessageStatistics(int64_t chatId, int64_t messageId,
                                          bool isDark) {
    Json r = req("getMessageStatistics");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("message_id", Json::makeInt(messageId));
    r.set("is_dark", Json::makeBool(isDark));
    return td_.send(r);
}

int64_t InfoManager::getStatisticalGraph(int64_t chatId,
                                         const std::string &token, int64_t x) {
    Json r = req("getStatisticalGraph");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("token", Json::makeStr(token));
    r.set("x", Json::makeInt(x));
    return td_.send(r);
}

int64_t InfoManager::getChatRevenueStatistics(int64_t chatId, bool isDark) {
    Json r = req("getChatRevenueStatistics");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("is_dark", Json::makeBool(isDark));
    return td_.send(r);
}

int64_t InfoManager::getGramRevenueStatistics(bool isDark) {
    Json r = req("getGramRevenueStatistics");
    r.set("is_dark", Json::makeBool(isDark));
    return td_.send(r);
}

int64_t InfoManager::getChatBoosts(int64_t chatId, bool onlyGiftCodes,
                                   const std::string &offset, int32_t limit) {
    Json r = req("getChatBoosts");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("only_gift_codes", Json::makeBool(onlyGiftCodes));
    r.set("offset", Json::makeStr(offset));
    r.set("limit", Json::makeInt(limit));
    return td_.send(r);
}

int64_t InfoManager::getChatBoostStatus(int64_t chatId) {
    Json r = req("getChatBoostStatus");
    r.set("chat_id", Json::makeInt(chatId));
    return td_.send(r);
}

int64_t InfoManager::getChatBoostLink(int64_t chatId) {
    Json r = req("getChatBoostLink");
    r.set("chat_id", Json::makeInt(chatId));
    return td_.send(r);
}

int64_t InfoManager::getChatBoostLevelFeatures(bool isChannel, int32_t level) {
    Json r = req("getChatBoostLevelFeatures");
    r.set("is_channel", Json::makeBool(isChannel));
    r.set("level", Json::makeInt(level));
    return td_.send(r);
}

int64_t InfoManager::processChatJoinRequest(int64_t chatId, int64_t userId,
                                            bool approve) {
    Json r = req("processChatJoinRequest");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("user_id", Json::makeInt(userId));
    r.set("approve", Json::makeBool(approve));
    return td_.send(r);
}

int64_t InfoManager::getChatStoryAlbums(int64_t chatId) {
    Json r = req("getChatStoryAlbums");
    r.set("chat_id", Json::makeInt(chatId));
    return td_.send(r);
}

int64_t InfoManager::getStoryAlbumStories(int64_t chatId, int32_t storyAlbumId,
                                          int32_t offset, int32_t limit) {
    Json r = req("getStoryAlbumStories");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("story_album_id", Json::makeInt(storyAlbumId));
    r.set("offset", Json::makeInt(offset));
    r.set("limit", Json::makeInt(limit));
    return td_.send(r);
}

int64_t InfoManager::setMainProfileTab(const Json &mainProfileTab) {
    Json r = req("setMainProfileTab");
    r.set("main_profile_tab", mainProfileTab);
    return td_.send(r);
}

int64_t InfoManager::setSupergroupMainProfileTab(int64_t supergroupId,
                                                  const Json &mainProfileTab) {
    Json r = req("setSupergroupMainProfileTab");
    r.set("supergroup_id", Json::makeInt(supergroupId));
    r.set("main_profile_tab", mainProfileTab);
    return td_.send(r);
}

int64_t InfoManager::loadSavedMessagesTopics(int32_t limit) {
    Json r = req("loadSavedMessagesTopics");
    r.set("limit", Json::makeInt(limit));
    return td_.send(r);
}

int64_t InfoManager::getSavedMessagesTags(int64_t savedMessagesTopicId) {
    Json r = req("getSavedMessagesTags");
    r.set("saved_messages_topic_id", Json::makeInt(savedMessagesTopicId));
    return td_.send(r);
}

int64_t InfoManager::joinChat(int64_t chatId) {
    Json r = req("joinChat");
    r.set("chat_id", Json::makeInt(chatId));
    return td_.send(r);
}

int64_t InfoManager::leaveChat(int64_t chatId) {
    Json r = req("leaveChat");
    r.set("chat_id", Json::makeInt(chatId));
    return td_.send(r);
}

int64_t InfoManager::setBio(const std::string &bio) {
    Json r = req("setBio");
    r.set("bio", Json::makeStr(bio));
    return td_.send(r);
}

std::string passwordHintFromState(const Json &passwordState) {
    if (!passwordState.isObject()) return "";
    const Json *hint = passwordState.find("password_hint");
    return hint ? hint->asString() : "";
}

// setProfilePhoto photo:InputChatPhoto is_public:Bool = Ok
// (td_api.tl:16622). inputChatPhotoStatic photo:InputFile
// (td_api.tl:1164); inputFileLocal path:string (td_api.tl:361).
Json buildSetProfilePhotoRequest(const std::string &localPath,
                                bool isPublic) {
    Json photo = req("inputChatPhotoStatic");
    Json file = req("inputFileLocal");
    file.set("path", Json::makeStr(localPath));
    photo.set("photo", file);
    Json r = req("setProfilePhoto");
    r.set("photo", photo);
    r.set("is_public", Json::makeBool(isPublic));
    return r;
}

int64_t InfoManager::setProfilePhoto(const std::string &localPath,
                                     bool isPublic) {
    return td_.send(buildSetProfilePhotoRequest(localPath, isPublic));
}

int64_t InfoManager::setChatMemberStatus(int64_t chatId, const Json &memberId,
                                         const Json &status) {
    Json r = req("setChatMemberStatus");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("member_id", memberId);
    r.set("status", status);
    return td_.send(r);
}

int64_t InfoManager::setChatAccentColor(int64_t chatId, int32_t accentColorId,
                                        int64_t backgroundCustomEmojiId) {
    Json r = req("setChatAccentColor");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("accent_color_id", Json::makeInt(accentColorId));
    r.set("background_custom_emoji_id", Json::makeInt(backgroundCustomEmojiId));
    return td_.send(r);
}

int64_t InfoManager::setProfileAccentColor(int32_t profileAccentColorId,
                                           int64_t profileBackgroundCustomEmojiId) {
    Json r = req("setProfileAccentColor");
    r.set("profile_accent_color_id", Json::makeInt(profileAccentColorId));
    r.set("profile_background_custom_emoji_id",
          Json::makeInt(profileBackgroundCustomEmojiId));
    return td_.send(r);
}

int64_t InfoManager::addChatToList(int64_t chatId, const Json &chatList) {
    Json r = req("addChatToList");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("chat_list", chatList);
    return td_.send(r);
}

int64_t InfoManager::setChatMessageAutoDeleteTime(
    int64_t chatId, int32_t messageAutoDeleteTime) {
    Json r = req("setChatMessageAutoDeleteTime");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("message_auto_delete_time", Json::makeInt(messageAutoDeleteTime));
    return td_.send(r);
}

// ---------------------------------------------------------------- settings
// tdesktop settings/.

int64_t SettingsManager::getActiveSessions() {
    return td_.send(req("getActiveSessions"));
}

int64_t SettingsManager::terminateSession(int64_t sessionId) {
    Json r = req("terminateSession");
    r.set("session_id", Json::makeInt(sessionId));
    return td_.send(r);
}

int64_t SettingsManager::terminateAllOtherSessions() {
    return td_.send(req("terminateAllOtherSessions"));
}

int64_t SettingsManager::toggleSessionCanAcceptCalls(int64_t sessionId,
                                                     bool canAcceptCalls) {
    Json r = req("toggleSessionCanAcceptCalls");
    r.set("session_id", Json::makeInt(sessionId));
    r.set("can_accept_calls", Json::makeBool(canAcceptCalls));
    return td_.send(r);
}

int64_t SettingsManager::getConnectedWebsites() {
    return td_.send(req("getConnectedWebsites"));
}

int64_t SettingsManager::disconnectWebsite(int64_t websiteId) {
    Json r = req("disconnectWebsite");
    r.set("website_id", Json::makeInt(websiteId));
    return td_.send(r);
}

int64_t SettingsManager::disconnectAllWebsites() {
    return td_.send(req("disconnectAllWebsites"));
}

int64_t SettingsManager::getPasswordState() {
    return td_.send(req("getPasswordState"));
}

int64_t SettingsManager::setPassword(const std::string &oldPassword,
                                     const std::string &newPassword,
                                     const std::string &newHint,
                                     bool setRecoveryEmailAddress,
                                     const std::string &newRecoveryEmailAddress) {
    Json r = req("setPassword");
    r.set("old_password", Json::makeStr(oldPassword));
    r.set("new_password", Json::makeStr(newPassword));
    r.set("new_hint", Json::makeStr(newHint));
    r.set("set_recovery_email_address", Json::makeBool(setRecoveryEmailAddress));
    r.set("new_recovery_email_address",
          Json::makeStr(newRecoveryEmailAddress));
    return td_.send(r);
}

int64_t SettingsManager::checkAuthenticationPassword(
    const std::string &password) {
    Json r = req("checkAuthenticationPassword");
    r.set("password", Json::makeStr(password));
    return td_.send(r);
}

int64_t SettingsManager::requestPasswordRecovery() {
    return td_.send(req("requestPasswordRecovery"));
}

int64_t SettingsManager::recoverPassword(const std::string &recoveryCode,
                                         const std::string &newPassword,
                                         const std::string &newHint) {
    Json r = req("recoverPassword");
    r.set("recovery_code", Json::makeStr(recoveryCode));
    r.set("new_password", Json::makeStr(newPassword));
    r.set("new_hint", Json::makeStr(newHint));
    return td_.send(r);
}

int64_t SettingsManager::resetPassword() {
    return td_.send(req("resetPassword"));
}

int64_t SettingsManager::cancelPasswordReset() {
    return td_.send(req("cancelPasswordReset"));
}

int64_t SettingsManager::getDefaultMessageAutoDeleteTime() {
    return td_.send(req("getDefaultMessageAutoDeleteTime"));
}

int64_t SettingsManager::setDefaultMessageAutoDeleteTime(const Json &time) {
    Json r = req("setDefaultMessageAutoDeleteTime");
    r.set("message_auto_delete_time", time);
    return td_.send(r);
}

int64_t SettingsManager::getAccountTtl() {
    return td_.send(req("getAccountTtl"));
}

int64_t SettingsManager::setAccountTtl(const Json &ttl) {
    Json r = req("setAccountTtl");
    r.set("ttl", ttl);
    return td_.send(r);
}

int64_t SettingsManager::setInactiveSessionTtl(int32_t days) {
    Json r = req("setInactiveSessionTtl");
    r.set("inactive_session_ttl_days", Json::makeInt(days));
    return td_.send(r);
}

int64_t SettingsManager::deleteAccount(const std::string &reason,
                                       const std::string &password) {
    Json r = req("deleteAccount");
    r.set("reason", Json::makeStr(reason));
    r.set("password", Json::makeStr(password));
    return td_.send(r);
}

int64_t SettingsManager::confirmSession(int64_t sessionId) {
    Json r = req("confirmSession");
    r.set("session_id", Json::makeInt(sessionId));
    return td_.send(r);
}

// ------------------------------------------------------------- boxes B
// Ringtones (td_api.tl:15393-15404), username (td_api.tl:13129,
// 16651, 16869, 17015), translate (td_api.tl:13685-13699), URL auth
// (td_api.tl:14642-14650, 14959).

NotificationSoundInfo parseNotificationSound(const Json &sound) {
    NotificationSoundInfo info;
    if (!sound.isObject() || sound.tdType() != "notificationSound")
        return info;
    if (const Json *v = sound.find("id")) info.id = v->asInt();
    if (const Json *v = sound.find("duration")) info.duration = (int32_t)v->asInt();
    if (const Json *v = sound.find("date")) info.date = (int32_t)v->asInt();
    if (const Json *v = sound.find("title")) info.title = v->asString();
    if (const Json *v = sound.find("data")) info.data = v->asString();
    return info;
}

std::vector<NotificationSoundInfo> parseNotificationSounds(
    const Json &sounds) {
    std::vector<NotificationSoundInfo> out;
    if (!sounds.isObject() || sounds.tdType() != "notificationSounds")
        return out;
    const Json *arr = sounds.find("notification_sounds");
    if (!arr || !arr->isArray()) return out;
    for (const Json &s : arr->arr) {
        NotificationSoundInfo info = parseNotificationSound(s);
        if (info.id != 0) out.push_back(info);
    }
    return out;
}

std::string ringtoneDisplayName(const NotificationSoundInfo &sound,
                                bool isVoice) {
    // tdesktop ExtractRingtoneName: file name without extension; when
    // there is no usable name, "Audio" (or "Voice message") + date.
    std::string name = sound.title;
    size_t slash = name.find_last_of("/\\");
    if (slash != std::string::npos) name = name.substr(slash + 1);
    size_t dot = name.find_last_of('.');
    if (dot != std::string::npos && dot > 0) name = name.substr(0, dot);
    if (!name.empty()) return name;
    std::string label = isVoice ? "Voice message" : "Audio";
    if (sound.date > 0) {
        std::time_t t = sound.date;
        std::tm tmv{};
        if (localtime_r(&t, &tmv)) {
            char buf[32];
            std::snprintf(buf, sizeof buf, "%04d-%02d-%02d",
                          tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday);
            label += " ";
            label += buf;
        }
    }
    return label;
}

Json buildScopeSoundSettings(int64_t soundId) {
    Json ns = Json::makeObj();
    ns.set("@type", Json::makeStr("scopeNotificationSettings"));
    ns.set("mute_for", Json::makeInt(0));
    ns.set("sound_id", Json::makeInt(soundId));
    ns.set("show_preview", Json::makeBool(true));
    ns.set("use_default_mute_stories", Json::makeBool(true));
    ns.set("mute_stories", Json::makeBool(false));
    ns.set("story_sound_id", Json::makeInt(-1));
    ns.set("show_story_poster", Json::makeBool(true));
    ns.set("disable_pinned_message_notifications", Json::makeBool(false));
    ns.set("disable_mention_notifications", Json::makeBool(false));
    return ns;
}

Json buildChatSoundSettings(int64_t soundId) {
    Json ns = Json::makeObj();
    ns.set("@type", Json::makeStr("chatNotificationSettings"));
    ns.set("use_default_mute_for", Json::makeBool(true));
    ns.set("mute_for", Json::makeInt(0));
    // Default (-1) is "use the scope value": use_default_sound=true.
    // No sound (0) and a custom id are explicit values.
    ns.set("use_default_sound", Json::makeBool(soundId == -1));
    ns.set("sound_id", Json::makeInt(soundId == -1 ? 0 : soundId));
    ns.set("use_default_show_preview", Json::makeBool(true));
    ns.set("show_preview", Json::makeBool(true));
    ns.set("use_default_mute_stories", Json::makeBool(true));
    ns.set("mute_stories", Json::makeBool(false));
    ns.set("use_default_story_sound", Json::makeBool(true));
    ns.set("story_sound_id", Json::makeInt(0));
    ns.set("use_default_show_story_poster", Json::makeBool(true));
    ns.set("show_story_poster", Json::makeBool(true));
    ns.set("use_default_disable_pinned_message_notifications",
           Json::makeBool(true));
    ns.set("disable_pinned_message_notifications", Json::makeBool(false));
    ns.set("use_default_disable_mention_notifications",
           Json::makeBool(true));
    ns.set("disable_mention_notifications", Json::makeBool(false));
    return ns;
}

int64_t RingtonesManager::getSavedNotificationSounds() {
    return td_.send(req("getSavedNotificationSounds"));
}

int64_t RingtonesManager::getSavedNotificationSound(int64_t soundId) {
    Json r = req("getSavedNotificationSound");
    r.set("notification_sound_id", Json::makeInt(soundId));
    return td_.send(r);
}

int64_t RingtonesManager::addSavedNotificationSound(const Json &sound) {
    Json r = req("addSavedNotificationSound");
    r.set("sound", sound);
    return td_.send(r);
}

int64_t RingtonesManager::removeSavedNotificationSound(int64_t soundId) {
    Json r = req("removeSavedNotificationSound");
    r.set("notification_sound_id", Json::makeInt(soundId));
    return td_.send(r);
}

UsernameLocalCheck validateUsernameLocal(const std::string &username) {
    if (username.size() < 5) return UsernameLocalCheck::TooShort;
    if (username.size() > 32) return UsernameLocalCheck::TooLong;
    if (!((username[0] >= 'a' && username[0] <= 'z') ||
          (username[0] >= 'A' && username[0] <= 'Z')))
        return UsernameLocalCheck::BadSymbols;
    for (char c : username) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '_';
        if (!ok) return UsernameLocalCheck::BadSymbols;
    }
    return UsernameLocalCheck::Ok;
}

UsernameCheckResult parseUsernameCheckResult(const Json &result) {
    if (!result.isObject()) return UsernameCheckResult::Unknown;
    std::string t = result.tdType();
    if (t == "checkChatUsernameResultOk") return UsernameCheckResult::Ok;
    if (t == "checkChatUsernameResultUsernameInvalid")
        return UsernameCheckResult::Invalid;
    if (t == "checkChatUsernameResultUsernameOccupied")
        return UsernameCheckResult::Occupied;
    if (t == "checkChatUsernameResultUsernamePurchasable")
        return UsernameCheckResult::Purchasable;
    if (t == "checkChatUsernameResultPublicChatsTooMany")
        return UsernameCheckResult::PublicChatsTooMany;
    if (t == "checkChatUsernameResultPublicGroupsUnavailable")
        return UsernameCheckResult::PublicGroupsUnavailable;
    return UsernameCheckResult::Unknown;
}

int64_t UsernameManager::checkChatUsername(int64_t chatId,
                                           const std::string &username) {
    Json r = req("checkChatUsername");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("username", Json::makeStr(username));
    return td_.send(r);
}

int64_t UsernameManager::setUsername(const std::string &username) {
    Json r = req("setUsername");
    r.set("username", Json::makeStr(username));
    return td_.send(r);
}

int64_t UsernameManager::setSupergroupUsername(int64_t supergroupId,
                                               const std::string &username) {
    Json r = req("setSupergroupUsername");
    r.set("supergroup_id", Json::makeInt(supergroupId));
    r.set("username", Json::makeStr(username));
    return td_.send(r);
}

int64_t UsernameManager::checkBotUsername(const std::string &username,
                                          bool isSecondary) {
    Json r = req("checkBotUsername");
    r.set("username", Json::makeStr(username));
    r.set("is_secondary", Json::makeBool(isSecondary));
    return td_.send(r);
}

const std::vector<std::string> &supportedTranslateLanguages() {
    // Curated subset of the td_api.tl:13680-13681 list (the full list
    // is ~100 codes); the box offers these in its language picker.
    static const std::vector<std::string> kLangs = {
        "en", "fa", "ar", "de", "es", "fr", "it", "pt", "ru", "uk",
        "tr", "nl", "sv", "pl", "ja", "ko", "zh-CN", "zh-TW", "hi",
        "id", "ms", "th", "vi", "he", "ur", "ps", "ku", "az", "ka",
        "hy", "cs", "da", "fi", "el", "hu", "ro", "sr", "bg", "hr",
    };
    return kLangs;
}

std::string translateLanguageName(const std::string &code) {
    static const std::pair<const char *, const char *> kNames[] = {
        {"en", "English"}, {"fa", "Persian"}, {"ar", "Arabic"},
        {"de", "German"}, {"es", "Spanish"}, {"fr", "French"},
        {"it", "Italian"}, {"pt", "Portuguese"}, {"ru", "Russian"},
        {"uk", "Ukrainian"}, {"tr", "Turkish"}, {"nl", "Dutch"},
        {"sv", "Swedish"}, {"pl", "Polish"}, {"ja", "Japanese"},
        {"ko", "Korean"}, {"zh-CN", "Chinese (Simplified)"},
        {"zh-TW", "Chinese (Traditional)"}, {"hi", "Hindi"},
        {"id", "Indonesian"}, {"ms", "Malay"}, {"th", "Thai"},
        {"vi", "Vietnamese"}, {"he", "Hebrew"}, {"ur", "Urdu"},
        {"ps", "Pashto"}, {"ku", "Kurdish"}, {"az", "Azerbaijani"},
        {"ka", "Georgian"}, {"hy", "Armenian"}, {"cs", "Czech"},
        {"da", "Danish"}, {"fi", "Finnish"}, {"el", "Greek"},
        {"hu", "Hungarian"}, {"ro", "Romanian"}, {"sr", "Serbian"},
        {"bg", "Bulgarian"}, {"hr", "Croatian"},
    };
    for (const auto &p : kNames)
        if (code == p.first) return p.second;
    return "";
}

bool isValidTranslateTone(const std::string &tone) {
    return tone.empty() || tone == "formal" || tone == "neutral" ||
           tone == "casual";
}

std::string parseTranslatedText(const Json &result) {
    if (!result.isObject() || result.tdType() != "formattedText")
        return "";
    const Json *t = result.find("text");
    return t ? t->asString() : std::string();
}

int64_t TranslateManager::translateMessageText(
    int64_t chatId, int64_t messageId, const std::string &toLanguageCode,
    const std::string &tone) {
    Json r = req("translateMessageText");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("message_id", Json::makeInt(messageId));
    r.set("to_language_code", Json::makeStr(toLanguageCode));
    r.set("tone", Json::makeStr(tone));
    return td_.send(r);
}

int64_t TranslateManager::translateText(const Json &text,
                                        const std::string &toLanguageCode,
                                        const std::string &tone) {
    Json r = req("translateText");
    r.set("text", text);
    r.set("to_language_code", Json::makeStr(toLanguageCode));
    r.set("tone", Json::makeStr(tone));
    return td_.send(r);
}

LoginUrlInfo parseLoginUrlInfo(const Json &info) {
    LoginUrlInfo out;
    if (!info.isObject()) return out;
    std::string t = info.tdType();
    if (t == "loginUrlInfoOpen") {
        out.kind = LoginUrlInfoKind::Open;
        if (const Json *v = info.find("url")) out.url = v->asString();
        if (const Json *v = info.find("skip_confirmation"))
            out.skipConfirmation = v->asBool();
    } else if (t == "loginUrlInfoRequestConfirmation") {
        out.kind = LoginUrlInfoKind::RequestConfirmation;
        if (const Json *v = info.find("url")) out.url = v->asString();
        if (const Json *v = info.find("domain"))
            out.domain = v->asString();
        if (const Json *v = info.find("bot_user_id"))
            out.botUserId = v->asInt();
        if (const Json *v = info.find("request_write_access"))
            out.requestWriteAccess = v->asBool();
    }
    return out;
}

int64_t UrlAuthManager::getLoginUrlInfo(int64_t chatId, int64_t messageId,
                                        int64_t buttonId) {
    Json r = req("getLoginUrlInfo");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("message_id", Json::makeInt(messageId));
    r.set("button_id", Json::makeInt(buttonId));
    return td_.send(r);
}

int64_t UrlAuthManager::getLoginUrl(int64_t chatId, int64_t messageId,
                                    int64_t buttonId, bool allowWriteAccess) {
    Json r = req("getLoginUrl");
    r.set("chat_id", Json::makeInt(chatId));
    r.set("message_id", Json::makeInt(messageId));
    r.set("button_id", Json::makeInt(buttonId));
    r.set("allow_write_access", Json::makeBool(allowWriteAccess));
    return td_.send(r);
}

int64_t UrlAuthManager::getExternalLinkInfo(const std::string &link) {
    Json r = req("getExternalLinkInfo");
    r.set("link", Json::makeStr(link));
    return td_.send(r);
}

int64_t UrlAuthManager::sharePhoneNumber(int64_t userId) {
    Json r = req("sharePhoneNumber");
    r.set("user_id", Json::makeInt(userId));
    return td_.send(r);
}

int64_t SettingsManager::getScopeNotificationSettings(const Json &scope) {
    Json r = req("getScopeNotificationSettings");
    r.set("scope", scope);
    return td_.send(r);
}

int64_t SettingsManager::setScopeNotificationSettings(
    const Json &scope, const Json &notificationSettings) {
    Json r = req("setScopeNotificationSettings");
    r.set("scope", scope);
    r.set("notification_settings", notificationSettings);
    return td_.send(r);
}

int64_t SettingsManager::setReactionNotificationSettings(const Json &settings) {
    Json r = req("setReactionNotificationSettings");
    r.set("notification_settings", settings);
    return td_.send(r);
}

int64_t SettingsManager::getUserPrivacySettingRules(const Json &setting) {
    Json r = req("getUserPrivacySettingRules");
    r.set("setting", setting);
    return td_.send(r);
}

int64_t SettingsManager::setUserPrivacySettingRules(const Json &setting,
                                                    const Json &rules) {
    Json r = req("setUserPrivacySettingRules");
    r.set("setting", setting);
    r.set("rules", rules);
    return td_.send(r);
}

int64_t SettingsManager::getArchiveChatListSettings() {
    return td_.send(req("getArchiveChatListSettings"));
}

int64_t SettingsManager::setArchiveChatListSettings(const Json &settings) {
    Json r = req("setArchiveChatListSettings");
    r.set("settings", settings);
    return td_.send(r);
}

int64_t SettingsManager::getPremiumState() {
    return td_.send(req("getPremiumState"));
}

int64_t SettingsManager::getAuthenticationPasskeyParameters() {
    return td_.send(req("getAuthenticationPasskeyParameters"));
}

int64_t SettingsManager::addLoginPasskey(const std::string &clientData,
                                         const std::string &attestationObject) {
    Json r = req("addLoginPasskey");
    r.set("client_data", Json::makeStr(clientData));
    r.set("attestation_object", Json::makeStr(attestationObject));
    return td_.send(r);
}

int64_t SettingsManager::getLoginPasskeys() {
    return td_.send(req("getLoginPasskeys"));
}

int64_t SettingsManager::removeLoginPasskey(const std::string &passkeyId) {
    Json r = req("removeLoginPasskey");
    r.set("passkey_id", Json::makeStr(passkeyId));
    return td_.send(r);
}

int64_t SettingsManager::getBusinessChatLinks() {
    return td_.send(req("getBusinessChatLinks"));
}

int64_t SettingsManager::createBusinessChatLink(const Json &linkInfo) {
    Json r = req("createBusinessChatLink");
    r.set("link_info", linkInfo);
    return td_.send(r);
}

int64_t SettingsManager::editBusinessChatLink(const std::string &link,
                                              const Json &linkInfo) {
    Json r = req("editBusinessChatLink");
    r.set("link", Json::makeStr(link));
    r.set("link_info", linkInfo);
    return td_.send(r);
}

int64_t SettingsManager::deleteBusinessChatLink(const std::string &link) {
    Json r = req("deleteBusinessChatLink");
    r.set("link", Json::makeStr(link));
    return td_.send(r);
}

int64_t SettingsManager::getBusinessConnectedBot() {
    return td_.send(req("getBusinessConnectedBot"));
}

int64_t SettingsManager::setBusinessConnectedBot(const Json &bot) {
    Json r = req("setBusinessConnectedBot");
    r.set("bot", bot);
    return td_.send(r);
}

int64_t SettingsManager::deleteBusinessConnectedBot(int64_t botUserId) {
    Json r = req("deleteBusinessConnectedBot");
    r.set("bot_user_id", Json::makeInt(botUserId));
    return td_.send(r);
}

int64_t SettingsManager::setBusinessLocation(const Json &location) {
    Json r = req("setBusinessLocation");
    r.set("location", location);
    return td_.send(r);
}

int64_t SettingsManager::setBusinessOpeningHours(const Json &openingHours) {
    Json r = req("setBusinessOpeningHours");
    r.set("opening_hours", openingHours);
    return td_.send(r);
}

int64_t SettingsManager::setBusinessGreetingMessageSettings(
    const Json &settings) {
    Json r = req("setBusinessGreetingMessageSettings");
    r.set("greeting_message_settings", settings);
    return td_.send(r);
}

int64_t SettingsManager::setBusinessAwayMessageSettings(const Json &settings) {
    Json r = req("setBusinessAwayMessageSettings");
    r.set("away_message_settings", settings);
    return td_.send(r);
}

int64_t SettingsManager::setBusinessStartPage(const Json &startPage) {
    Json r = req("setBusinessStartPage");
    r.set("start_page", startPage);
    return td_.send(r);
}

int64_t SettingsManager::getBusinessFeatures(const Json &source) {
    Json r = req("getBusinessFeatures");
    r.set("source", source);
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

// ---------------------------------------------------------------- TonWallet
int64_t TonWalletManager::loadTonWalletState() {
    return td_.send(req("loadTonWalletState"));
}

int64_t TonWalletManager::loadTonWalletGaslessTransfersInfo() {
    return td_.send(req("loadTonWalletGaslessTransfersInfo"));
}

int64_t TonWalletManager::getTonWalletTransactions(
    const std::string &direction, const std::string &offset,
    int32_t limit) {
    Json r = req("getTonWalletTransactions");
    if (direction == "incoming") {
        r.set("direction", typed("transactionDirectionIncoming"));
    } else if (direction == "outgoing") {
        r.set("direction", typed("transactionDirectionOutgoing"));
    } else {
        r.set("direction", Json());  // null = all (td_api.tl:17751)
    }
    r.set("offset", Json::makeStr(offset));
    r.set("limit", Json::makeInt(limit));
    return td_.send(r);
}

int64_t TonWalletManager::getTonWalletTransaction(
    const std::string &transactionId) {
    Json r = req("getTonWalletTransaction");
    r.set("transaction_id", Json::makeStr(transactionId));
    return td_.send(r);
}

int64_t TonWalletManager::getTonWalletTransactionByMsgHash(
    const std::string &msgHashBase64) {
    Json r = req("getTonWalletTransactionByMsgHash");
    r.set("msg_hash", Json::makeStr(msgHashBase64));
    return td_.send(r);
}

int64_t TonWalletManager::createUserTonWallet(int64_t userId) {
    Json r = req("createUserTonWallet");
    r.set("user_id", Json::makeInt(userId));
    return td_.send(r);
}

int64_t TonWalletManager::getAddressTonWallet(const std::string &address) {
    Json r = req("getAddressTonWallet");
    r.set("address", Json::makeStr(address));
    return td_.send(r);
}

int64_t TonWalletManager::getTonWalletSecretPhrase(
    const std::string &password) {
    Json r = req("getTonWalletSecretPhrase");
    r.set("password", Json::makeStr(password));
    return td_.send(r);
}

int64_t TonWalletManager::deleteTonWallet(const std::string &password) {
    Json r = req("deleteTonWallet");
    r.set("password", Json::makeStr(password));
    return td_.send(r);
}

Json buildSendTonWalletTransactionRequest(
    const std::string &regularDataBase64,
    const std::string &gaslessDataBase64) {
    Json r = req("sendTonWalletTransaction");
    r.set("regular_transaction_data", Json::makeStr(regularDataBase64));
    r.set("gasless_transaction_data", Json::makeStr(gaslessDataBase64));
    return r;
}

int64_t TonWalletManager::sendTonWalletTransaction(
    const std::string &regularDataBase64,
    const std::string &gaslessDataBase64) {
    return td_.send(buildSendTonWalletTransactionRequest(
        regularDataBase64, gaslessDataBase64));
}

Json buildSendTonWalletTransferRequest(
    int64_t userId, const std::string &address, int64_t amountNano,
    const std::string &comment, bool isCommentEncrypted, int32_t sendingId,
    const std::string &regularDataBase64,
    const std::string &gaslessDataBase64) {
    Json r = req("sendTonWalletTransfer");
    r.set("user_id", Json::makeInt(userId));
    r.set("address", Json::makeStr(address));
    r.set("amount", Json::makeInt(amountNano));
    r.set("comment", Json::makeStr(comment));
    r.set("is_comment_encrypted", Json::makeBool(isCommentEncrypted));
    r.set("sending_id", Json::makeInt(sendingId));
    r.set("regular_transfer_data", Json::makeStr(regularDataBase64));
    r.set("gasless_transfer_data", Json::makeStr(gaslessDataBase64));
    return r;
}

int64_t TonWalletManager::sendTonWalletTransfer(
    int64_t userId, const std::string &address, int64_t amountNano,
    const std::string &comment, bool isCommentEncrypted, int32_t sendingId,
    const std::string &regularDataBase64,
    const std::string &gaslessDataBase64) {
    return td_.send(buildSendTonWalletTransferRequest(
        userId, address, amountNano, comment, isCommentEncrypted, sendingId,
        regularDataBase64, gaslessDataBase64));
}

int64_t TonWalletManager::sendTonCenterApiRequest(
    const std::string &endpoint, bool isPost,
    const std::string &queryOrPayload) {
    Json r = req("sendTonCenterApiRequest");
    r.set("endpoint", Json::makeStr(endpoint));
    Json type = req(isPost ? "tonCenterApiRequestTypePost"
                          : "tonCenterApiRequestTypeGet");
    type.set(isPost ? "payload" : "query", Json::makeStr(queryOrPayload));
    r.set("type", std::move(type));
    return td_.send(r);
}

int64_t TonWalletManager::getTonCenterStreamingApiUrl() {
    return td_.send(req("getTonCenterStreamingApiUrl"));
}

int64_t TonWalletManager::getTonWalletNfts(const std::string &offset,
                                           int32_t limit) {
    Json r = req("getTonWalletNfts");
    r.set("offset", Json::makeStr(offset));
    r.set("limit", Json::makeInt(limit));
    return td_.send(r);
}

}  // namespace telim::api
