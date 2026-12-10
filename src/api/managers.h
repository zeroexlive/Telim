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
#include <utility>
#include <vector>

#include "../json.h"
#include "../tdlib_client.h"

namespace telim::api {

// --- pure request builders / parsers (testable without TDLib) --------
// setProfilePhoto request for a local file (td_api.tl:16622;
// inputChatPhotoStatic td_api.tl:1164; inputFileLocal td_api.tl:361).
Json buildSetProfilePhotoRequest(const std::string &localPath,
                                bool isPublic = false);
// The 2FA password hint from a `passwordState` object
// (td_api.tl:303: password_hint — "may be empty"). "" when the state
// is absent or carries no hint.
std::string passwordHintFromState(const Json &passwordState);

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
    // Boxes C (sticker-creator cluster): upload + cover + reorder +
    // remove + emoji mapping. All VERIFIED against td_api.tl 1.8.71:
    // uploadStickerFile :18161, setStickerSetThumbnail :18199,
    // setStickerPositionInSet :18215, removeStickerFromSet :18218,
    // setStickerEmojis :18223. `sticker` is an InputFile object
    // (inputFileLocal / inputFileId); `format` is the @type string,
    // e.g. "stickerFormatWebp".
    int64_t uploadStickerFile(int64_t userId, const std::string &format,
                              const Json &sticker);
    int64_t setStickerSetThumbnail(int64_t userId, const std::string &name,
                                   const Json &thumbnail,
                                   const std::string &format);
    int64_t setStickerPositionInSet(const Json &sticker, int32_t position);
    int64_t removeStickerFromSet(const Json &sticker);
    int64_t setStickerEmojis(const Json &sticker, const std::string &emojis);

private:
    telim::TdClient &td_;
};

// tdesktop api/api_chat_filters.* — chat folders (filters).
class ChatFiltersManager {
public:
    explicit ChatFiltersManager(telim::TdClient &td) : td_(td) {}

    int64_t createChatFolder(const Json &folder);
    int64_t editChatFolder(int32_t folderId, const Json &folder);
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
    // Boxes C: story privacy + close friends + albums. VERIFIED:
    // setStoryPrivacySettings :15504 (story_id ONLY, no chat id),
    // setCloseFriends :16340, getCloseFriends :16343,
    // createStoryAlbum :15629 (name 1-12 chars). privacySettings is a
    // StoryPrivacySettings object.
    int64_t setStoryPrivacySettings(int32_t storyId, const Json &privacySettings);
    int64_t setCloseFriends(const std::vector<int64_t> &userIds);
    int64_t getCloseFriends();
    int64_t createStoryAlbum(int64_t chatId, const std::string &name,
                             const std::vector<int32_t> &storyIds);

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
    // Boxes C (reactions-settings box): the favourite/quick reaction
    // (setDefaultReactionType :14498) and the per-message available
    // reactions (getMessageAvailableReactions :14430). There is NO
    // getAvailableReactions function and NO
    // getReactionNotificationSettings function in td_api.tl 1.8.71 —
    // the notify settings are write-only (setReactionNotificationSettings
    // in SettingsManager) and current values arrive via
    // updateReactionNotificationSettings.
    int64_t setDefaultReactionType(const std::string &emoji);
    int64_t getMessageAvailableReactions(int64_t chatId, int64_t messageId,
                                         int32_t rowSize);

private:
    telim::TdClient &td_;
};

// tdesktop boxes/ star-gift cluster (storefront + transfer) — Boxes C.
// VERIFIED against td_api.tl 1.8.71: getAvailableGifts :17188,
// canSendGift :17194, sendGift :17201, transferGift :17288 (owned-gift
// transfer, NOT the send path), getGiftCollections :17463.
// Auctions / crafting / on-chain flows are intentionally NOT here:
// the TON signing engine is custom P3 work (see src/wallet/).
class GiftsManager {
public:
    explicit GiftsManager(telim::TdClient &td) : td_(td) {}

    int64_t getAvailableGifts();
    int64_t canSendGift(int64_t giftId);
    // ownerId is a user id (messageSenderUser) or channel chat id
    // (messageSenderChat — pass via ownerIsChat). text is plain text,
    // wrapped into formattedText inside the manager.
    int64_t sendGift(int64_t giftId, int64_t ownerId, bool ownerIsChat,
                     const std::string &text, bool isPrivate,
                     bool payForUpgrade);
    // receivedGiftId is the string id of an owned upgraded gift.
    int64_t transferGift(const std::string &receivedGiftId, int64_t newOwnerId,
                         int64_t starCount);
    int64_t getGiftCollections(const Json &ownerId);

private:
    telim::TdClient &td_;
};

// tdesktop boxes/select_future_owner_box.cpp — Boxes C. VERIFIED:
// canTransferOwnership :15355, transferChatOwnership :15362
// (chat_id/user_id/password — the 2FA password is required when the
// session demands it), getChatOwnerAfterLeaving :15367.
class OwnershipManager {
public:
    explicit OwnershipManager(telim::TdClient &td) : td_(td) {}

    int64_t canTransferOwnership();
    int64_t transferChatOwnership(int64_t chatId, int64_t userId,
                                  const std::string &password);
    int64_t getChatOwnerAfterLeaving(int64_t chatId);

private:
    telim::TdClient &td_;
};

// NOTE: NAME TRAP — getMessageReactionsList does NOT exist, use
// getMessageAddedReactions. messages_SetTyping (tdesktop) is TDLib
// sendChatAction — typing lives in the ApiWrap facade, not here.

// tdesktop info/ + statistics/ — profile panes, members, statistics,
// join requests, stories albums, boosts, saved topics. All function
// names re-verified against td_api.tl v1.8.71 on 2026-12-09 (see
// data/profile.h for the verdict list, including the corrected names:
// setMainProfileTab / setSupergroupMainProfileTab, not
// setChatMainProfileTab; getBlockedMessageSenders is in ApiWrap).
class InfoManager {
public:
    explicit InfoManager(telim::TdClient &td) : td_(td) {}

    int64_t getUserFullInfo(int64_t userId);
    int64_t getSupergroupMembers(int64_t supergroupId,
                                 const Json &filter, int32_t offset,
                                 int32_t limit);
    int64_t searchChatMembers(int64_t chatId, const std::string &query,
                              int32_t limit, const Json &filter);
    int64_t getChatMember(int64_t chatId, const Json &memberId);
    int64_t getChatAdministrators(int64_t chatId);
    int64_t getGroupsInCommon(int64_t userId, int64_t offsetChatId,
                              int32_t limit);
    int64_t getChatSimilarChats(int64_t chatId);
    int64_t getChatSimilarChatCount(int64_t chatId, bool returnLocal);
    int64_t getChatStatistics(int64_t chatId, bool isDark);
    int64_t getMessageStatistics(int64_t chatId, int64_t messageId,
                                 bool isDark);
    int64_t getStatisticalGraph(int64_t chatId, const std::string &token,
                                int64_t x);
    int64_t getChatRevenueStatistics(int64_t chatId, bool isDark);
    int64_t getGramRevenueStatistics(bool isDark);
    int64_t getChatBoosts(int64_t chatId, bool onlyGiftCodes,
                          const std::string &offset, int32_t limit);
    int64_t getChatBoostStatus(int64_t chatId);
    int64_t getChatBoostLink(int64_t chatId);
    int64_t getChatBoostLevelFeatures(bool isChannel, int32_t level);
    int64_t processChatJoinRequest(int64_t chatId, int64_t userId,
                                   bool approve);
    int64_t getChatStoryAlbums(int64_t chatId);
    int64_t getStoryAlbumStories(int64_t chatId, int32_t storyAlbumId,
                                 int32_t offset, int32_t limit);
    // mainProfileTab is a ProfileTab object ({"@type":
    // "profileTabPosts"} etc.); supergroupId is the chat id.
    int64_t setMainProfileTab(const Json &mainProfileTab);
    int64_t setSupergroupMainProfileTab(int64_t supergroupId,
                                        const Json &mainProfileTab);
    int64_t loadSavedMessagesTopics(int32_t limit);
    int64_t getSavedMessagesTags(int64_t savedMessagesTopicId);
    int64_t joinChat(int64_t chatId);
    int64_t leaveChat(int64_t chatId);
    int64_t setBio(const std::string &bio);
    // Set the own profile photo from a local file (intro.md §5:
    // `registerUser` + `setProfilePhoto` after login, td_api.tl:16622).
    // `localPath` is the file the user picked; `isPublic` false keeps
    // the photo visible to contacts only (the Telegram default for a
    // freshly set photo). The file must exist — TDLib reads it when
    // the request is sent; a missing file fails server-side with an
    // error the caller surfaces.
    int64_t setProfilePhoto(const std::string &localPath,
                            bool isPublic = false);
    // memberId is a MessageSender object; status is a
    // ChatMemberStatus object.
    int64_t setChatMemberStatus(int64_t chatId, const Json &memberId,
                                const Json &status);
    int64_t setChatAccentColor(int64_t chatId, int32_t accentColorId,
                               int64_t backgroundCustomEmojiId);
    int64_t setProfileAccentColor(int32_t profileAccentColorId,
                                  int64_t profileBackgroundCustomEmojiId);
    // chatList is a ChatList object ({"@type": "chatListMain"} /
    // "chatListArchive" / "chatListFolder" + chat_folder_id).
    int64_t addChatToList(int64_t chatId, const Json &chatList);
    int64_t setChatMessageAutoDeleteTime(int64_t chatId,
                                         int32_t messageAutoDeleteTime);

private:
    telim::TdClient &td_;
};

// tdesktop settings/ — sessions, cloud password, passkeys, privacy,
// notifications, TTL, archive settings, business, premium state.
// TODO(P3) — no TDLib function in 1.8.71, so NOT implemented here:
// top peers (no toggleTopPeers/getTopPeers), news interests (no
// news* function), renameLoginPasskey (absent; use remove + re-add),
// contact-signup silent (no function/option found). Ringtones were
// listed here until the Boxes B tranche verified them: they DO exist
// (getSavedNotificationSounds etc., td_api.tl:15393-15404) — see
// RingtonesManager below. The settings screens show the remaining
// rows disabled with an honest note instead of faking them.
class SettingsManager {
public:
    explicit SettingsManager(telim::TdClient &td) : td_(td) {}

    int64_t getActiveSessions();
    int64_t terminateSession(int64_t sessionId);
    int64_t terminateAllOtherSessions();
    // td_api.tl:16990. Shares the server flag with the per-type
    // "Accept calls" toggle on the Calls screen.
    int64_t toggleSessionCanAcceptCalls(int64_t sessionId,
                                        bool canAcceptCalls);
    int64_t getConnectedWebsites();
    int64_t disconnectWebsite(int64_t websiteId);
    int64_t disconnectAllWebsites();
    int64_t getPasswordState();
    int64_t setPassword(const std::string &oldPassword,
                        const std::string &newPassword,
                        const std::string &newHint,
                        bool setRecoveryEmailAddress,
                        const std::string &newRecoveryEmailAddress);
    int64_t checkAuthenticationPassword(const std::string &password);
    int64_t requestPasswordRecovery();
    int64_t recoverPassword(const std::string &recoveryCode,
                            const std::string &newPassword,
                            const std::string &newHint);
    int64_t resetPassword();
    int64_t cancelPasswordReset();
    int64_t getDefaultMessageAutoDeleteTime();
    // messageAutoDeleteTime is a MessageAutoDeleteTime object.
    int64_t setDefaultMessageAutoDeleteTime(const Json &time);
    int64_t getAccountTtl();
    // ttl is an AccountTtl object ({"@type": "accountTtl", "days": N}).
    int64_t setAccountTtl(const Json &ttl);
    // Sessions half of the self-destruction box
    // (boxes-part-r-z.md §5): setInactiveSessionTtl
    // (td_api.tl:16999); the current value arrives inside the
    // Sessions object (inactive_session_ttl_days, :10304).
    int64_t setInactiveSessionTtl(int32_t days);
    // Delete the account now (self_destruction_box AddDeleteAccount):
    // deleteAccount (td_api.tl:17687). The caller passes the cloud
    // password ("" when none is set); the box gates on it first.
    int64_t deleteAccount(const std::string &reason,
                          const std::string &password);
    // Confirm an unconfirmed session (td_api.tl:16985; the Sessions
    // screen offers it for sessions with is_unconfirmed=true).
    int64_t confirmSession(int64_t sessionId);
    // scope is a NotificationSettingsScope object; notificationSettings
    // is a ScopeNotificationSettings object.
    int64_t getScopeNotificationSettings(const Json &scope);
    int64_t setScopeNotificationSettings(const Json &scope,
                                         const Json &notificationSettings);
    int64_t setReactionNotificationSettings(const Json &settings);
    // setting is a UserPrivacySetting object; rules is a
    // UserPrivacySettingRules object.
    int64_t getUserPrivacySettingRules(const Json &setting);
    int64_t setUserPrivacySettingRules(const Json &setting,
                                       const Json &rules);
    int64_t getArchiveChatListSettings();
    int64_t setArchiveChatListSettings(const Json &settings);
    int64_t getPremiumState();
    int64_t getAuthenticationPasskeyParameters();
    int64_t addLoginPasskey(const std::string &clientData,
                            const std::string &attestationObject);
    int64_t getLoginPasskeys();
    int64_t removeLoginPasskey(const std::string &passkeyId);
    int64_t getBusinessChatLinks();
    int64_t createBusinessChatLink(const Json &linkInfo);
    int64_t editBusinessChatLink(const std::string &link,
                                 const Json &linkInfo);
    int64_t deleteBusinessChatLink(const std::string &link);
    int64_t getBusinessConnectedBot();
    int64_t setBusinessConnectedBot(const Json &bot);
    int64_t deleteBusinessConnectedBot(int64_t botUserId);
    int64_t setBusinessLocation(const Json &location);
    int64_t setBusinessOpeningHours(const Json &openingHours);
    int64_t setBusinessGreetingMessageSettings(const Json &settings);
    int64_t setBusinessAwayMessageSettings(const Json &settings);
    int64_t setBusinessStartPage(const Json &startPage);
    int64_t getBusinessFeatures(const Json &source);

private:
    telim::TdClient &td_;
};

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

// ------------------------------------------------------- boxes B tranche
// Ringtones, account/self-destruction TTL, username, translate, URL
// auth — boxes-part-r-z.md §3/§5/§15/§17/§18. Every function below
// was grep-verified in td_api.tl v1.8.71 before use (see the line
// numbers on each method). Two review claims turned out wrong:
//   * The review + settings.md said ringtones have "no TDLib
//     management API" — wrong: getSavedNotificationSounds /
//     addSavedNotificationSound / removeSavedNotificationSound /
//     getSavedNotificationSound all exist (td_api.tl:15393-15404).
//   * The self-destruction box's sessions half was "unverified" —
//     setInactiveSessionTtl exists (td_api.tl:16999) and the
//     Sessions object carries inactive_session_ttl_days (:10304).

// One saved notification sound (td_api.tl:10004 notificationSound).
struct NotificationSoundInfo {
    int64_t id = 0;
    int32_t duration = 0;  // seconds
    int32_t date = 0;      // unix time the sound was added
    std::string title;     // file name, if any
    std::string data;      // opaque sound data (unused by Telim)
};
// Pure: parse one notificationSound object ({} when not one).
NotificationSoundInfo parseNotificationSound(const Json &sound);
// Pure: parse a notificationSounds object into its list (empty when
// not one).
std::vector<NotificationSoundInfo> parseNotificationSounds(
    const Json &sounds);
// Pure: the display name tdesktop's ExtractRingtoneName computes:
// the file name without extension, else "Audio" / "Voice message" +
// the date. `isVoice` distinguishes the fallback label.
std::string ringtoneDisplayName(const NotificationSoundInfo &sound,
                                bool isVoice = false);

// Pure: a ScopeNotificationSettings object (td_api.tl:2972) carrying
// only the sound choice (other fields at their defaults). Sound id:
// -1 = app default, 0 = no sound, else a saved sound id.
Json buildScopeSoundSettings(int64_t soundId);
// Pure: a ChatNotificationSettings object (td_api.tl:2960) carrying
// only the sound choice (other fields at their defaults).
Json buildChatSoundSettings(int64_t soundId);

// tdesktop boxes/ringtones_box.* — cloud ringtones.
class RingtonesManager {
public:
    explicit RingtonesManager(telim::TdClient &td) : td_(td) {}

    int64_t getSavedNotificationSounds();
    int64_t getSavedNotificationSound(int64_t soundId);
    // sound is an InputFile object (td_api.tl:361), e.g. inputFileLocal.
    int64_t addSavedNotificationSound(const Json &sound);
    int64_t removeSavedNotificationSound(int64_t soundId);

private:
    telim::TdClient &td_;
};

// Local username validation, mirroring the username box's own checks
// (boxes-part-r-z.md §18: bad symbols -> lng_username_bad_symbols;
// too short -> lng_username_too_short). Telegram's rules as the box
// enforces them: 5..32 chars, letters/digits/underscore only, must
// start with a letter. This is the client-side pre-check only — the
// server verdict comes from checkChatUsername.
enum class UsernameLocalCheck { Ok = 0, TooShort, TooLong, BadSymbols };
UsernameLocalCheck validateUsernameLocal(const std::string &username);
// Result of checkChatUsername / checkBotUsername
// (td_api.tl:9710-9728 CheckChatUsernameResult).
enum class UsernameCheckResult {
    Ok = 0,
    Invalid,
    Occupied,
    Purchasable,  // buyable on Fragment (web flow, not in-app)
    PublicChatsTooMany,
    PublicGroupsUnavailable,
    Unknown
};
// Pure: map a CheckChatUsernameResult object's @type to the enum.
UsernameCheckResult parseUsernameCheckResult(const Json &result);

// tdesktop boxes/username_box.* — username check + set.
class UsernameManager {
public:
    explicit UsernameManager(telim::TdClient &td) : td_(td) {}

    // Own username (user) — checkChatUsername needs a chat id; for
    // the current user the chat id is the user id.
    int64_t checkChatUsername(int64_t chatId, const std::string &username);
    // Set the current user's username (td_api.tl:16651).
    int64_t setUsername(const std::string &username);
    // Set a supergroup/channel username (td_api.tl:17015).
    int64_t setSupergroupUsername(int64_t supergroupId,
                                  const std::string &username);
    // Bot usernames (td_api.tl:16869).
    int64_t checkBotUsername(const std::string &username,
                             bool isSecondary);

private:
    telim::TdClient &td_;
};

// tdesktop boxes/translate_box.* — message translation.
// translateMessageText (td_api.tl:13699) is the message variant the
// Completion tranche resolved from history §5's UNVERIFIED item;
// translateText (:13685) is the plain-text variant; tone must be
// "", "formal", "neutral" or "casual" (td_api.tl:13684 comment).
// Pure helpers: the supported language codes are the list in the
// td_api.tl translateText comment (:13680-13681) — a curated subset
// of the most common codes is listed here, with "en" first.
const std::vector<std::string> &supportedTranslateLanguages();
// Human name for a translate language code ("" when unknown).
std::string translateLanguageName(const std::string &code);
// True when tone is one of "", "formal", "neutral", "casual".
bool isValidTranslateTone(const std::string &tone);
// Pure: plain text of a formattedText result ("" when not one).
std::string parseTranslatedText(const Json &result);

class TranslateManager {
public:
    explicit TranslateManager(telim::TdClient &td) : td_(td) {}

    int64_t translateMessageText(int64_t chatId, int64_t messageId,
                                 const std::string &toLanguageCode,
                                 const std::string &tone = "neutral");
    // text is a formattedText object.
    int64_t translateText(const Json &text,
                          const std::string &toLanguageCode,
                          const std::string &tone = "neutral");

private:
    telim::TdClient &td_;
};

// URL-auth info from getLoginUrlInfo (td_api.tl:4648-4658).
enum class LoginUrlInfoKind { Open = 0, RequestConfirmation, Unknown };
struct LoginUrlInfo {
    LoginUrlInfoKind kind = LoginUrlInfoKind::Unknown;
    std::string url;
    bool skipConfirmation = false;  // Open variant only
    std::string domain;             // RequestConfirmation variant only
    int64_t botUserId = 0;
    bool requestWriteAccess = false;
};
// Pure: parse a LoginUrlInfo object ({} / Unknown when not one).
LoginUrlInfo parseLoginUrlInfo(const Json &info);

// tdesktop boxes/url_auth_box.* — "Log in with Telegram" confirm.
// The flow is getLoginUrlInfo -> (confirm in-app) -> getLoginUrl.
// NOTE: tdesktop's match-codes anti-phishing step has NO TDLib
// surface in 1.8.71 (boxes-part-r-z.md §17 U20) — Telim does not
// fake it; the box says so instead of showing invented codes.
class UrlAuthManager {
public:
    explicit UrlAuthManager(telim::TdClient &td) : td_(td) {}

    int64_t getLoginUrlInfo(int64_t chatId, int64_t messageId,
                            int64_t buttonId);
    int64_t getLoginUrl(int64_t chatId, int64_t messageId, int64_t buttonId,
                        bool allowWriteAccess);
    int64_t getExternalLinkInfo(const std::string &link);
    // Share the user's phone number with a bot/user after the
    // phone-share confirm (td_api.tl:16386).
    int64_t sharePhoneNumber(int64_t userId);

private:
    telim::TdClient &td_;
};

// Telim wallet (P3) — TON wallet TDLib requests.
//
// VERIFIED against td_api.tl 1.8.71. All `bytes` parameters are
// standard padded base64 strings — the form TDLib's JSON interface
// expects for `bytes` fields, and the form the wallet BOC builder
// (src/wallet/boc_build.h) and signer (ISigner) produce. The manager
// passes them through verbatim; it never re-encodes or fabricates
// transaction data.
//
// Two send functions exist in the scheme and they are NOT
// interchangeable:
//   * sendTonWalletTransfer (td_api.tl:17809) — sends TON to a user /
//     address, with amount, comment and sending_id. This is the
//     wallet-panel send function; the transfer is recorded in chat
//     history. regular_transfer_data / gasless_transfer_data are the
//     serialized (signed) transfer request datas; pass "" for the
//     gasless data to force a regular transfer.
//   * sendTonWalletTransaction (td_api.tl:17817) — sends an
//     application-signed transaction with NO chat message attached.
//     For gift deposits / on-chain purchases / sales only — NOT the
//     user send path.
// Responses (TonWalletTransferResult) arrive asynchronously and are
// matched by @extra in ui/wallet.cpp (applyTonWalletResponse); the
// transaction field may be null when the transfer is still pending —
// that is the third outcome (unknown/pending), never success.
class TonWalletManager {
public:
    explicit TonWalletManager(telim::TdClient &td) : td_(td) {}

    // Triggers updateTonWalletState (td_api.tl:17761) /
    // updateTonWalletGaslessTransfersInfo (td_api.tl:17764).
    int64_t loadTonWalletState();
    int64_t loadTonWalletGaslessTransfersInfo();
    // direction: "" = all (null), "incoming", "outgoing"
    // (transactionDirectionIncoming/Outgoing, td_api.tl:2140/2143).
    // offset "" starts from the first chunk.
    int64_t getTonWalletTransactions(const std::string &direction,
                                     const std::string &offset,
                                     int32_t limit);
    int64_t getTonWalletTransaction(const std::string &transactionId);
    // msgHashBase64 is the base64 msg_hash from a
    // TonWalletTransferResult; errors while the transaction is not
    // finalized yet (td_api.tl:17757).
    int64_t getTonWalletTransactionByMsgHash(
        const std::string &msgHashBase64);
    int64_t createUserTonWallet(int64_t userId);
    int64_t getAddressTonWallet(const std::string &address);
    int64_t getTonWalletSecretPhrase(const std::string &password);
    int64_t deleteTonWallet(const std::string &password);
    // datas are standard padded base64 BOCs (see class note).
    int64_t sendTonWalletTransaction(
        const std::string &regularDataBase64,
        const std::string &gaslessDataBase64);
    // userId 0 = unknown (address-only send, td_api.tl:17809).
    // sendingId is the non-persistent id echoed in
    // messageSendingStatePending.
    int64_t sendTonWalletTransfer(
        int64_t userId, const std::string &address, int64_t amountNano,
        const std::string &comment, bool isCommentEncrypted,
        int32_t sendingId, const std::string &regularDataBase64,
        const std::string &gaslessDataBase64);
    // type: tonCenterApiRequestTypeGet{query} when isPost is false,
    // tonCenterApiRequestTypePost{payload} when true
    // (td_api.tl:2427/2430). Used for fee quotes / balance reads
    // through TDLib's MTProto-proxied toncenter.
    int64_t sendTonCenterApiRequest(const std::string &endpoint,
                                    bool isPost,
                                    const std::string &queryOrPayload);
    int64_t getTonCenterStreamingApiUrl();
    // offset "" starts from the first chunk; limit 1..20
    // (td_api.tl:17836).
    int64_t getTonWalletNfts(const std::string &offset, int32_t limit);

private:
    telim::TdClient &td_;
};

// Pure builders for the two send requests (testable without a
// TdClient). Field names follow td_api.tl:17809/17817; `bytes`
// fields carry the given base64 strings verbatim.
Json buildSendTonWalletTransactionRequest(
    const std::string &regularDataBase64,
    const std::string &gaslessDataBase64);
Json buildSendTonWalletTransferRequest(
    int64_t userId, const std::string &address, int64_t amountNano,
    const std::string &comment, bool isCommentEncrypted, int32_t sendingId,
    const std::string &regularDataBase64,
    const std::string &gaslessDataBase64);

}  // namespace telim::api
