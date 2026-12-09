// Telim — per-feature TDLib request managers.
//
// Thin wrappers only: each method builds the Json request object for one
// TDLib function and calls TdClient::send(), returning the @extra id.
// Nothing here blocks or waits — responses arrive asynchronously via
// TdClient::pollUpdates() and are matched by @extra elsewhere.
//
// Every function signature below was verified against
// tdlib/td/generate/scheme/td_api.tl (TDLib v1.8.71). Where the scheme
// requires fields beyond the short brief, the extra parameters are kept
// and noted on the method; where the brief named a field the scheme does
// not have, it is omitted and noted instead. Complex TDLib objects
// (formattedText, inputStoryContent, reply markup, ...) are taken as
// const Json & already built by the caller, except plain text, which the
// manager wraps into a formattedText object (text + empty entities).
//
// Fresh code only. Telegram Desktop is a behaviour reference (GPLv3) —
// no code is copied from it.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "../json.h"
#include "../tdlib_client.h"

namespace telim::api {

// tdesktop api/api_polls.* — poll voting/results.
class PollsManager {
public:
    explicit PollsManager(telim::TdClient &td) : td_(td) {}

    int64_t setPollAnswer(int64_t chatId, int64_t messageId,
                          const std::vector<int32_t> &optionIds);
    int64_t getPollVoters(int64_t chatId, int64_t messageId, int32_t optionId,
                          int32_t offset, int32_t limit);
    int64_t stopPoll(int64_t chatId, int64_t messageId, const Json &replyMarkup);

private:
    telim::TdClient &td_;
};

// NOTE: adding/removing a poll option has NO TDLib function in 1.8.71 —
// not implemented.

// tdesktop api/api_stickers.* — sticker sets, favourites, recent, custom emoji.
class StickersManager {
public:
    explicit StickersManager(telim::TdClient &td) : td_(td) {}

    int64_t getStickerSet(int64_t setId);
    int64_t searchStickerSet(const std::string &name, bool ignoreCache);
    // stickerType is the @type string, e.g. "stickerTypeRegular".
    int64_t getStickers(const std::string &stickerType, const std::string &query,
                        int32_t limit, int64_t chatId);
    int64_t getInstalledStickerSets(const std::string &stickerType);
    int64_t getArchivedStickerSets(const std::string &stickerType,
                                   int64_t offsetStickerSetId, int32_t limit);
    int64_t getTrendingStickerSets(const std::string &stickerType, int32_t offset,
                                   int32_t limit);
    int64_t getAttachedStickerSets(int32_t fileId);
    int64_t getRecentStickers(bool isAttached);
    int64_t getFavoriteStickers();
    // Saved GIFs = getSavedAnimations.
    int64_t getSavedAnimations();
    int64_t getCustomEmojiStickers(const std::vector<int64_t> &customEmojiIds);
    int64_t getPremiumStickers(int32_t limit);
    int64_t getGreetingStickers();
    // stickers are newSticker objects (td_api.tl), not inputSticker.
    // needs_repainting and source are required by the scheme.
    int64_t createNewStickerSet(int64_t userId, const std::string &title,
                                const std::string &name,
                                const std::string &stickerType,
                                bool needsRepainting,
                                const std::vector<Json> &stickers,
                                const std::string &source = "");
    int64_t addStickerToSet(int64_t userId, const std::string &name,
                            const Json &sticker);
    int64_t deleteStickerSet(const std::string &name);
    int64_t changeStickerSet(int64_t setId, bool isInstalled, bool isArchived);
    int64_t reorderInstalledStickerSets(const std::string &stickerType,
                                        const std::vector<int64_t> &stickerSetIds);
    // sticker is an InputFile object.
    int64_t addFavoriteSticker(const Json &sticker);
    int64_t removeFavoriteSticker(const Json &sticker);
    int64_t addRecentSticker(bool isAttached, const Json &sticker);

private:
    telim::TdClient &td_;
};

// tdesktop api/api_chat_filters.* — chat folders (filters).
class ChatFiltersManager {
public:
    explicit ChatFiltersManager(telim::TdClient &td) : td_(td) {}

    int64_t createChatFolder(const Json &folder);
    int64_t getChatFolder(int32_t folderId);
    // leave_chat_ids is required by the scheme; pass empty to keep chats.
    int64_t deleteChatFolder(int32_t folderId,
                             const std::vector<int64_t> &leaveChatIds = {});
    int64_t reorderChatFolders(const std::vector<int32_t> &folderIds,
                               int32_t mainChatListPosition);
    int64_t getRecommendedChatFolders();
    int64_t createChatFolderInviteLink(int32_t folderId, const std::string &name,
                                       const std::vector<int64_t> &chatIds);
    int64_t getChatFolderInviteLinks(int32_t folderId);
    int64_t editChatFolderInviteLink(int32_t folderId, const std::string &inviteLink,
                                     const std::string &name,
                                     const std::vector<int64_t> &chatIds);
    int64_t deleteChatFolderInviteLink(int32_t folderId,
                                       const std::string &inviteLink);
    int64_t getChatsForChatFolderInviteLink(int32_t folderId);
    int64_t toggleChatFolderTags(bool areTagsEnabled);
    int64_t getChatFolderNewChats(int32_t folderId);
    int64_t getChatFolderChatCount(const Json &folder);

private:
    telim::TdClient &td_;
};

// NOTE: folder import/join via invite has NO TDLib function in 1.8.71
// (no joinChatFolder / joinChatlistInvite). getChatFolderInviteLink
// (singular) does not exist either — use getChatFolderInviteLinks.

// tdesktop api/api_invites.* — chat invite links and join requests.
class InvitesManager {
public:
    explicit InvitesManager(telim::TdClient &td) : td_(td) {}

    int64_t createChatInviteLink(int64_t chatId, const std::string &name,
                                 int32_t expirationDate, int32_t memberLimit,
                                 bool createsJoinRequest);
    int64_t editChatInviteLink(int64_t chatId, const std::string &inviteLink,
                               const std::string &name, int32_t expirationDate,
                               int32_t memberLimit, bool createsJoinRequest);
    int64_t revokeChatInviteLink(int64_t chatId, const std::string &inviteLink);
    int64_t deleteRevokedChatInviteLink(int64_t chatId,
                                        const std::string &inviteLink);
    int64_t getChatInviteLink(int64_t chatId, const std::string &inviteLink);
    // Scheme: offset is a chatInviteLinkMember object, and there is an
    // only_with_expired_subscription flag — no plain integer offset.
    int64_t getChatInviteLinkMembers(int64_t chatId, const std::string &inviteLink,
                                     bool onlyWithExpiredSubscription,
                                     const Json &offsetMember, int32_t limit);
    int64_t checkChatInviteLink(const std::string &inviteLink);
    int64_t joinChatByInviteLink(const std::string &inviteLink);
    // subscription_pricing (starSubscriptionPricing) is required by the scheme.
    int64_t createChatSubscriptionInviteLink(int64_t chatId,
                                             const std::string &name,
                                             const Json &subscriptionPricing);
    // Scheme: offset is a chatJoinRequest object, plus a query string.
    int64_t getChatJoinRequests(int64_t chatId, const std::string &inviteLink,
                                const std::string &query,
                                const Json &offsetRequest, int32_t limit);

private:
    telim::TdClient &td_;
};

// NOTE: subscription joins go through the payment form
// (getPaymentForm / sendPaymentForm), not a manager call.

// tdesktop api/api_premium.* — Premium gift codes, giveaways, Stars gifts.
class PremiumManager {
public:
    explicit PremiumManager(telim::TdClient &td) : td_(td) {}

    int64_t checkPremiumGiftCode(const std::string &code);
    int64_t applyPremiumGiftCode(const std::string &code);
    int64_t getGiveawayInfo(int64_t chatId, int64_t messageId);
    // winner_count and star_count are required by the scheme.
    int64_t launchPrepaidGiveaway(int64_t chatId, int64_t giveawayId,
                                  const Json &parameters, int32_t winnerCount,
                                  int64_t starCount);
    // month_count is required by the scheme; text is plain text, wrapped
    // into a formattedText object inside the manager.
    int64_t giftPremiumWithStars(int64_t userId, int64_t starCount,
                                 int32_t monthCount, const std::string &text);
    int64_t refundStarPayment(int64_t userId,
                              const std::string &telegramPaymentChargeId);

private:
    telim::TdClient &td_;
};

// NOTE: NAME TRAP — the real names carry the `Premium` infix;
// checkGiftCode / applyGiftCode do NOT exist. getPremiumGiftCodeOptions
// does NOT exist — options come from the payment form.

// tdesktop api/api_stars.* — Stars (credits): transactions, subscriptions.
class StarsManager {
public:
    explicit StarsManager(telim::TdClient &td) : td_(td) {}

    // ownerId is a MessageSender object. direction is the @type string:
    // "transactionDirectionIncoming" or "transactionDirectionOutgoing".
    // subscription_id is required by the scheme (pass "" for all).
    int64_t getStarTransactions(const Json &ownerId,
                                const std::string &subscriptionId,
                                const std::string &direction,
                                const std::string &offset, int32_t limit);
    int64_t getStarPaymentOptions();
    // user_id is required by the scheme.
    int64_t getStarGiftPaymentOptions(int64_t userId);
    int64_t getStarGiveawayPaymentOptions();
    int64_t getStarRevenueStatistics(const Json &ownerId, bool isDark);
    // Scheme has only_expiring + offset — no limit parameter.
    int64_t getStarSubscriptions(bool onlyExpiring, const std::string &offset);
    int64_t editStarSubscription(const std::string &subscriptionId,
                                 bool isCanceled);
    int64_t getStarWithdrawalUrl(const Json &ownerId, int64_t starCount,
                                 const std::string &password);

private:
    telim::TdClient &td_;
};

// NOTE: NAME TRAP — getStarTopupOptions does NOT exist, use
// getStarPaymentOptions. changeStarSubscription does NOT exist, use
// editStarSubscription. Stars withdrawal is a URL
// (getStarWithdrawalUrl), not a call.

// tdesktop api/api_stories.* — stories.
class StoriesManager {
public:
    explicit StoriesManager(telim::TdClient &td) : td_(td) {}

    // Scheme: music (inputAudio) and album_ids are required; the story
    // being reposted is from_story_full_id (a storyFullId object), not a
    // bare album id.
    int64_t postStory(int64_t chatId, const Json &content, const Json &areas,
                      const Json &caption, const Json &music,
                      const Json &privacySettings,
                      const std::vector<int32_t> &albumIds, int32_t activePeriod,
                      const Json &fromStoryFullId, bool isPostedToChatPage,
                      bool protectContent);
    // Scheme has NO privacy_settings field on editStory — it is not sent.
    int64_t editStory(int64_t chatId, int32_t storyId, const Json &content,
                      const Json &areas, const Json &caption);
    int64_t deleteStory(int64_t chatId, int32_t storyId);
    int64_t canPostStory(int64_t chatId);
    int64_t getChatActiveStories(int64_t chatId);
    int64_t getStory(int64_t chatId, int32_t storyId, bool onlyLocal = false);
    int64_t activateStoryStealthMode();
    int64_t getChatStoryInteractions(int64_t chatId, int32_t storyId,
                                     const Json &reactionType,
                                     bool preferForwards,
                                     const std::string &offset, int32_t limit);
    int64_t getStoryPublicForwards(int64_t chatId, int32_t storyId,
                                   const std::string &offset, int32_t limit);
    int64_t getChatArchivedStories(int64_t chatId, int32_t fromStoryId,
                                   int32_t limit);
    // Reaction on a story (reactionType is a ReactionType object, e.g.
    // reactionTypeEmoji). Added by the P2 media tranche for the stories
    // viewer (td_api.tl:15572).
    int64_t setStoryReaction(int64_t chatId, int32_t storyId,
                             const Json &reactionType,
                             bool updateRecentReactions = true);

private:
    telim::TdClient &td_;
};

// NOTE: upload/transcode of story media is Telim/CUI work, not a manager call.

// tdesktop api/api_bots.* — bots, inline queries, bot info.
class BotsManager {
public:
    explicit BotsManager(telim::TdClient &td) : td_(td) {}

    int64_t answerCallbackQuery(int64_t callbackQueryId, const std::string &text,
                                bool showAlert, const std::string &url,
                                int32_t cacheTime);
    int64_t getCallbackQueryAnswer(int64_t chatId, int64_t messageId,
                                   const Json &payload);
    // NOTE: sendBotStartMessage has NO options field in 1.8.71, so no
    // sending_id is attached here (unlike sendInlineQueryResultMessage).
    int64_t sendBotStartMessage(int64_t botUserId, int64_t chatId,
                                const std::string &parameter);
    int64_t getInlineQueryResults(int64_t botUserId, int64_t chatId,
                                  const Json &userLocation,
                                  const std::string &query,
                                  const std::string &offset);
    int64_t answerInlineQuery(int64_t inlineQueryId, bool isPersonal,
                              const Json &button,
                              const std::vector<Json> &results,
                              int32_t cacheTime, const std::string &nextOffset);
    // topicId is a MessageTopic object (e.g. messageTopicThread), not a
    // raw thread id. options are built inside with a random sending_id.
    int64_t sendInlineQueryResultMessage(int64_t chatId, const Json &topicId,
                                         const Json &replyTo, int64_t queryId,
                                         const std::string &resultId,
                                         bool hideViaBot);
    int64_t getBotInfoDescription(int64_t botUserId,
                                  const std::string &languageCode);
    int64_t setBotInfoDescription(int64_t botUserId,
                                  const std::string &languageCode,
                                  const std::string &description);
    int64_t getBotInfoShortDescription(int64_t botUserId,
                                       const std::string &languageCode);
    int64_t setBotInfoShortDescription(int64_t botUserId,
                                       const std::string &languageCode,
                                       const std::string &shortDescription);
    // language_code is required by the scheme.
    int64_t getBotName(int64_t botUserId, const std::string &languageCode);
    int64_t setBotName(int64_t botUserId, const std::string &languageCode,
                       const std::string &name);
    int64_t getBotMediaPreviews(int64_t botUserId);
    int64_t addBotMediaPreview(int64_t botUserId, const std::string &languageCode,
                               const Json &content);
    int64_t editBotMediaPreview(int64_t botUserId,
                                const std::string &languageCode, int32_t fileId,
                                const Json &content);
    int64_t reorderBotMediaPreviews(int64_t botUserId,
                                    const std::string &languageCode,
                                    const std::vector<int32_t> &fileIds);
    int64_t getBotSimilarBots(int64_t botUserId);

private:
    telim::TdClient &td_;
};

// NOTE: NAME TRAP — there is no single getBotInfo / setBotInfo; bot info
// is split per field. deleteBotMediaPreview does NOT exist.
// getBotRecommendations does NOT exist — use getBotSimilarBots.
// The Web App host itself is custom P3 work, not a manager call.

// tdesktop api/api_reactions.* — message reactions and views.
class ReactionsManager {
public:
    explicit ReactionsManager(telim::TdClient &td) : td_(td) {}

    // Scheme has NO update_recent_reactions field on setMessageReactions.
    int64_t setMessageReactions(int64_t chatId, int64_t messageId,
                                const std::vector<Json> &reactions, bool isBig);
    int64_t addMessageReaction(int64_t chatId, int64_t messageId,
                               const Json &reaction, bool isBig,
                               bool updateRecentReactions);
    int64_t removeMessageReaction(int64_t chatId, int64_t messageId,
                                  const Json &reaction);
    int64_t getMessageAddedReactions(int64_t chatId, int64_t messageId,
                                     const Json &reaction,
                                     const std::string &offset, int32_t limit);
    int64_t getMessageViewers(int64_t chatId, int64_t messageId);
    // Scheme: source is a MessageSource object; there is no thread id.
    int64_t viewMessages(int64_t chatId,
                         const std::vector<int64_t> &messageIds,
                         const Json &source, bool forceRead);

private:
    telim::TdClient &td_;
};

// NOTE: NAME TRAP — getMessageReactionsList does NOT exist, use
// getMessageAddedReactions. messages_SetTyping (tdesktop) is TDLib
// sendChatAction — typing lives in the ApiWrap facade, not here.

// tdesktop media/ + file_manager — file downloads and shared-media search.
// P2 media tranche. downloadFile is the transport under the streaming
// loader (src/media/streaming.h): offset/limit let the loader fetch a
// byte range of a file at a chosen priority, which is how Telim does
// range-priority loading without an MTProto streaming API.
class FilesManager {
public:
    explicit FilesManager(telim::TdClient &td) : td_(td) {}

    // Download a file (or a byte range of it — offset/limit). priority
    // 1 = low, 32 = high; the streaming loader uses 1..16 by distance
    // from the playhead. synchronous=false: progress arrives via
    // updateFile. Returns the @extra id of the request.
    int64_t downloadFile(int32_t fileId, int32_t priority, int64_t offset,
                         int64_t limit, bool synchronous = false);
    int64_t cancelDownloadFile(int32_t fileId, bool onlyIfPending = true);
    // Returns the File object (cached info + local path if downloaded).
    int64_t getFile(int32_t fileId);
    // Resolve a remote file id (e.g. from a forwarded message) to a
    // File; fileType is the @type string, e.g. "fileTypePhoto".
    int64_t getRemoteFile(const std::string &remoteFileId,
                          const std::string &fileType);
    int64_t addFileToDownloads(int32_t fileId, int64_t chatId,
                               int64_t messageId, int32_t priority);

private:
    telim::TdClient &td_;
};

// TODO(P3): News feed — custom MTProto, no TDLib equivalent
// Missing feed_* functions in td_api.tl 1.8.71: there is no getNewsFeed /
// getNewsFeedStories / searchNewsFeed / readNewsFeed / hideNewsFeedStory
// or any feed_* function at all — the News feed has no TDLib coverage
// and must be implemented over custom MTProto in P3. No NewsManager.

}  // namespace telim::api
