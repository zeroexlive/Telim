// Telim — Boxes group C: story boxes, reactions settings, star-gift /
// sticker-creator clusters, select-future-owner box.
//
// Behaviour reference (describe-then-implement only; tdesktop is GPLv3,
// no code copied): tdesktop `boxes/` as documented in
// ~/workspace/analysis/tdesktop-review/boxes-part-r-z.md:
//   §1  reactions_settings_box.cpp (996 lines) — quick-reaction strip
//       picker; favourite + extras stored locally, no server call.
//   §4  select_future_owner_box.cpp (511 lines) — two-step owner pick
//       (admins then members) + confirm; transfer itself lives in
//       boxes/peers/channel_ownership_transfer.h.
//   §9  send_story_box.cpp (829 lines) — post-story sheet: post-as,
//       privacy, screenshots/keep toggles, albums.
//   §12 star gifts cluster (13 files) — storefront, auctions, crafting,
//       on-chain buy/offer/sale, resale, transfer.
//   §13 stickers cluster — set viewer, manager, sticker_creator_box
//       (1,075 lines), destination/pack picker, pack creator, set cover.
//   §14 story_drafts_box.cpp (258) + story_privacy_box.cpp (235) —
//       draft list, close-friends / blocklist / post-as peer choosers.
//
// TDLib verification against td_api.tl v1.8.71 (this repo's
// ../tdlib/td/generate/scheme/td_api.tl) — done 9 Dec 2026:
//   * postStory (:15470), editStory (:15487), deleteStory,
//     canPostStory, getChatActiveStories — VERIFIED (already in
//     StoriesManager). setStoryPrivacySettings (:15504) takes
//     story_id ONLY (no chat id) — VERIFIED, new in this tranche.
//   * StoryPrivacySettings types (:10075-:10085): Everyone / Contacts /
//     CloseFriends / SelectedUsers — VERIFIED.
//   * setCloseFriends (:16340) / getCloseFriends (:16343) — VERIFIED.
//   * createStoryAlbum (:15629, name 1-12 chars) / getChatStoryAlbums
//     (:15616) / deleteStoryAlbum / setStoryAlbumName — VERIFIED.
//   * setDefaultReactionType (:14498) — VERIFIED; this is the favourite
//     (quick) reaction setter. getMessageAvailableReactions (:14430)
//     — VERIFIED. getStoryAvailableReactions — VERIFIED (stories row).
//   * setReactionNotificationSettings (:15421) — VERIFIED (already in
//     SettingsManager). UNVERIFIED → ABSENT: there is NO
//     getReactionNotificationSettings function in td_api.tl 1.8.71
//     (grep finds only the setter + updateReactionNotificationSettings
//     :11973). Current values arrive only via that update, so Telim
//     keeps the last-seen settings locally and never claims a fetch.
//   * UNVERIFIED → ABSENT: there is NO getAvailableReactions function
//     (only getMessageAvailableReactions / getStoryAvailableReactions
//     and the AvailableReactions type :8343). The review note's claim
//     that the strip fills from "Top/Recent/Active" lists is a
//     tdesktop client-side list, not a TDLib fetch.
//   * getAvailableGifts (:17188), canSendGift (:17194),
//     sendGift (:17201, gift_id/owner_id/text/is_private/
//     pay_for_upgrade) — VERIFIED. Gift text is
//     0-getOption("gift_text_length_max"); the option value is fetched
//     at runtime, so the 255-char cap below is a Telim default,
//     documented UNVERIFIED. transferGift (:17288) is the OWNED-gift
//     transfer (business_connection_id/received_gift_id/new_owner_id/
//     star_count) — NOT the send path; do not confuse them.
//   * Auctions / crafting / on-chain buy-offer-sale: TDLib has the
//     auction state/bid functions and the on-chain offer transaction
//     builders, but the TON wallet signing itself is custom P3 work
//     (see src/wallet/). This tranche builds the regular star-gift
//     send flow only; auction/craft/on-chain boxes are honest
//     "not available in this build" states, never faked.
//   * uploadStickerFile (:18161), createNewStickerSet (:18179, title
//     1-64 chars, name 0-64, 1-120 stickers / 1-200 custom emoji),
//     addStickerToSet (:18185), replaceStickerInSet,
//     setStickerSetThumbnail (:18199), setStickerSetTitle,
//     deleteStickerSet, setStickerPositionInSet (:18215),
//     removeStickerFromSet (:18218), setStickerEmojis (:18223, 1-20
//     emoji), getSuggestedStickerSetName (:18164),
//     checkStickerSetName — all VERIFIED. newSticker (:11391):
//     sticker/format/emojis/mask_position/keywords — VERIFIED.
//     StickerFormat webp/tgs/webm (:442-:448), StickerType
//     regular/mask/customEmoji (:454-:460) — VERIFIED.
//   * transferChatOwnership (:15362, chat_id/user_id/password) —
//     VERIFIED. canTransferOwnership (:15355) returns
//     canTransferOwnershipResultOk / PasswordNeeded /
//     PasswordTooFresh / SessionTooFresh (:9698-:9707) — VERIFIED.
//     getChatOwnerAfterLeaving (:15367) — VERIFIED.
//     getSupergroupMembers (:17128) — VERIFIED (already in InfoManager).
//   * Story caption limit is getOption("story_caption_length_max")
//     (:15462); the value is runtime-fetched, so the 1024-char cap
//     below is a Telim default, documented UNVERIFIED.
//
// Live data cannot load in this sandbox (egress gateway intercepts
// direct TCP to Telegram). All draw functions take `mock` and render
// seeded mock data when true; request functions go through
// TdClient::send and are only called when !mock. No real gift is ever
// sent, no real set is ever created, no real ownership is ever
// transferred from a mock run: in mock mode every submit button ends
// in an honest "not sent — mock mode" state.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <cui/cui.h>

#include "apiwrap/api_wrap.h"
#include "data/model.h"
#include "json.h"
#include "tdlib_client.h"

namespace telim::boxes_c {

// ---------------------------------------------------------------- helpers
// Pure request builders (testable without TDLib or a display). Each
// returns the exact Json object a manager would send.
Json buildStoryPrivacySettingsJson(const std::string &kind,
                                   const std::vector<int64_t> &userIds);
Json buildSetStoryPrivacySettingsRequest(int32_t storyId, const Json &privacy);
Json buildSetCloseFriendsRequest(const std::vector<int64_t> &userIds);
Json buildCreateStoryAlbumRequest(int64_t chatId, const std::string &name,
                                  const std::vector<int32_t> &storyIds);
Json buildSetDefaultReactionTypeRequest(const std::string &emoji);
Json buildReactionNotificationSettingsJson(const std::string &messageSource,
                                           const std::string &storySource,
                                           const std::string &pollSource,
                                           int64_t soundId, bool showPreview);
Json buildGetMessageAvailableReactionsRequest(int64_t chatId, int64_t messageId,
                                              int32_t rowSize);
Json buildGetAvailableGiftsRequest();
Json buildCanSendGiftRequest(int64_t giftId);
Json buildSendGiftRequest(int64_t giftId, int64_t ownerId,
                          const std::string &text, bool isPrivate,
                          bool payForUpgrade);
Json buildTransferGiftRequest(const std::string &receivedGiftId,
                              int64_t newOwnerId, int64_t starCount);
Json buildUploadStickerFileRequest(int64_t userId, const std::string &format,
                                   const std::string &localPath);
Json buildNewStickerJson(const std::string &localPath,
                         const std::string &format, const std::string &emojis);
Json buildCreateNewStickerSetRequest(int64_t userId, const std::string &title,
                                     const std::string &name,
                                     const std::string &stickerType,
                                     bool needsRepainting,
                                     const std::vector<Json> &stickers);
Json buildAddStickerToSetRequest(int64_t userId, const std::string &name,
                                 const Json &sticker);
Json buildSetStickerSetThumbnailRequest(int64_t userId, const std::string &name,
                                       const std::string &localPath,
                                       const std::string &format);
Json buildCanTransferOwnershipRequest();
Json buildTransferChatOwnershipRequest(int64_t chatId, int64_t userId,
                                       const std::string &password);
Json buildGetChatOwnerAfterLeavingRequest(int64_t chatId);

// ---------------------------------------------------------------- stories
// Story privacy kind, mirroring StoryPrivacySettings (:10075-:10085).
enum class StoryPrivacyKind { Everyone, Contacts, CloseFriends, SelectedUsers };

struct StoryPrivacy {
    StoryPrivacyKind kind = StoryPrivacyKind::Everyone;
    std::vector<int64_t> exceptUserIds;  // Everyone / Contacts
    std::vector<int64_t> userIds;        // SelectedUsers only
    std::string label() const;
};

// A local story draft (tdesktop story_drafts_box.cpp:162 — drafts are
// client-side storage; Telim persists them in-memory for the session,
// P3 to write them to disk). Media itself is a local file path.
struct StoryDraft {
    int id = 0;
    std::string mediaKind;  // "photo" | "video"
    std::string mediaPath;
    std::string caption;
    StoryPrivacy privacy;
    int activePeriodHours = 24;  // 6 / 12 / 24 / 48 (tdesktop keep options)
    bool protectContent = false;  // screenshots/forwards off
    bool isPostedToChatPage = false;  // "Keep" — visible after expiry
};

// Caption cap: getOption("story_caption_length_max") is runtime-fetched;
// 1024 is a Telim default, UNVERIFIED against the live option value.
constexpr int kStoryCaptionMaxChars = 1024;
std::string validateStoryDraft(const StoryDraft &d);
bool storyCaptionTooLong(const std::string &caption);

// Close-friends / blocklist peer chooser state (story_privacy_box.cpp).
struct StoryPeersState {
    bool open = false;
    std::string title;  // "Close friends" | "Story blocklist" | ...
    std::vector<int64_t> selected;  // user ids
    std::vector<std::string> names;  // parallel mock names
    bool dirty = false;
};

// ---------------------------------------------------------------- reactions
// Reaction-notification source, mirroring ReactionNotificationSource
// (:2975-:2984): "none" | "contacts" | "all".
std::string reactionNotificationSourceType(const std::string &source);
bool isValidReactionSource(const std::string &source);

struct ReactionNotificationSettings {
    std::string messageSource = "all";
    std::string storySource = "all";
    std::string pollSource = "all";
    int64_t soundId = 0;
    bool showPreview = true;
};

// Quick-reaction strip (reactions_settings_box.cpp): favourite first,
// then extras. Strip size is a Telim default (tdesktop's exact cap was
// not verified in the review) — UNVERIFIED.
constexpr int kMaxQuickReactions = 8;

struct QuickReactions {
    std::string favourite;               // "" = none chosen yet
    std::vector<std::string> extras;     // in strip order, favourite excluded
    int total() const { return (favourite.empty() ? 0 : 1) + (int)extras.size(); }
};

enum class QuickToggleResult {
    AddedAsFavourite,
    AddedAsExtra,
    Removed,
    PromotedToFavourite,  // clicked favourite: next extra promoted
    RejectedPaid,         // paid reactions cannot be quick reactions
    RejectedCustomEmoji,  // custom-emoji reactions need Premium
    RejectedFull,         // strip is full
    NoChange,
};

// Toggle logic from reactions_settings_box.cpp:905-955, re-implemented
// from the review note's description (no tdesktop code).
QuickToggleResult toggleQuickReaction(QuickReactions &qr, const std::string &emoji,
                                      bool isPaid, bool isCustomEmoji,
                                      bool isPremium);
bool isQuickReactionSelected(const QuickReactions &qr, const std::string &emoji);

// ---------------------------------------------------------------- star gifts
struct GiftOption {
    int64_t id = 0;
    std::string name;       // gift title from AvailableGifts
    int64_t starCount = 0;
    bool isLimited = false;
    int32_t remainingCount = 0;  // 0 = unknown / unlimited
    int32_t resaleCount = 0;
    bool isSoldOut() const { return isLimited && remainingCount == 0; }
};

// Gift text cap: 0-getOption("gift_text_length_max"); 255 is a Telim
// default, UNVERIFIED against the live option value.
constexpr int kGiftTextMaxChars = 255;
std::string validateSendGift(int64_t giftId, int64_t ownerId,
                             const std::string &text);
std::vector<GiftOption> parseAvailableGifts(const Json &availableGifts);

// ---------------------------------------------------------------- stickers
// Sticker format / type @type strings (td_api.tl:442-460).
std::string stickerFormatType(const std::string &format);  // "webp"|"tgs"|"webm"
std::string stickerTypeRegular();
std::string stickerTypeCustomEmoji();

struct StickerDraft {
    std::string title;     // set title, 1-64 chars
    std::string name;      // set name, 0-64 chars; letters/digits/_
    std::string emoji;     // at least one emoji for the sticker
    std::string filePath;  // local image/video file
    std::string format = "webp";  // "webp" | "tgs" | "webm"
    bool isCustomEmoji = false;
    bool needsRepainting = false;
    std::string error;  // last validation error, "" = valid
};

std::string validateStickerDraft(const StickerDraft &d);
std::string validateStickerSetName(const std::string &name);

// ---------------------------------------------------------------- future owner
struct OwnerCandidate {
    int64_t userId = 0;
    std::string name;
    bool isAdmin = false;
    bool isBot = false;
    bool isSelf = false;
    bool isCreator = false;
    std::string status;  // "promoted <date>" / "joined <date>"
};

// select_future_owner_box.cpp:160-186 — bots and the current creator
// are excluded; admins first, then members.
std::vector<OwnerCandidate> filterOwnerCandidates(
    const std::vector<OwnerCandidate> &members, int64_t selfUserId);

enum class CanTransferResult { Ok, PasswordNeeded, PasswordTooFresh, SessionTooFresh, Unknown };
struct CanTransferParsed {
    CanTransferResult result = CanTransferResult::Unknown;
    int32_t retryAfterSeconds = 0;
};
CanTransferParsed parseCanTransferOwnership(const Json &result);

enum class OwnerTransferState {
    Idle,
    Picking,        // step 2 peer list open
    Confirming,     // confirm box open (password field when needed)
    Submitting,     // transferChatOwnership in flight
    Done,
    Failed,
    LeftWithoutTransfer,  // user chose Leave without picking a successor
};

struct OwnerTransfer {
    OwnerTransferState state = OwnerTransferState::Idle;
    int64_t chatId = 0;
    std::string chatTitle;
    bool isChannel = false;
    int64_t selectedUserId = 0;
    std::string selectedUserName;
    std::string error;
    bool passwordNeeded = false;
    int32_t retryAfterSeconds = 0;
    bool canLeaveWithoutTransfer = true;  // tdesktop allows it
};

void ownerTransferBegin(OwnerTransfer &t, int64_t chatId,
                        const std::string &chatTitle, bool isChannel);
void ownerTransferSelect(OwnerTransfer &t, int64_t userId,
                         const std::string &userName);
bool ownerTransferCanSubmit(const OwnerTransfer &t, bool passwordProvided);
void ownerTransferSubmit(OwnerTransfer &t);
void ownerTransferFinish(OwnerTransfer &t, bool ok, const std::string &error);

// ---------------------------------------------------------------- UI state
struct StoryDraftBoxState {
    bool open = false;
    std::vector<StoryDraft> drafts;
    int selected = -1;  // index into drafts, -1 = new draft
    StoryDraft editing;  // draft being composed
    char captionBuf[1024] = {};
    char mediaPathBuf[256] = {};
    int privacyIdx = 0;  // 0 Everyone, 1 Contacts, 2 Close friends, 3 Selected
    bool deleteConfirm = false;
    std::string notice;  // honest mock-mode / error note
};

struct StoryPrivacyBoxState {
    bool open = false;
    StoryPrivacy privacy;
    int32_t storyId = 0;  // 0 = applies to the next posted story
    StoryPeersState peers;  // close-friends / blocklist chooser
    std::string notice;
};

struct ReactionsSettingsBoxState {
    bool open = false;
    QuickReactions quick;
    ReactionNotificationSettings notify;
    bool isPremium = false;
    std::string notice;
    // Built-in reaction palette (emoji values + display names). The CUI
    // font has no colour-emoji glyphs (same wart as the call fingerprint
    // emoji row), so buttons and the strip preview show the NAME; the
    // stored value is still the emoji, sent via setDefaultReactionType.
    static const char *kPalette[6];
    static const char *kPaletteNames[6];
};

struct StarGiftBoxState {
    bool open = false;
    std::vector<GiftOption> gifts;
    int selected = -1;
    std::string recipientName = "Alice";
    int64_t recipientId = -2;  // mock Alice chat id
    char messageBuf[256] = {};
    bool isPrivate = false;
    bool payForUpgrade = false;
    std::string notice;
    bool catalogueLoaded = false;  // mock catalogue seeded, not live
};

struct StickerCreatorBoxState {
    bool open = false;
    StickerDraft draft;
    char titleBuf[128] = {};
    char nameBuf[128] = {};
    char emojiBuf[64] = {};
    char pathBuf[256] = {};
    int formatIdx = 0;  // 0 webp, 1 tgs, 2 webm
    int targetIdx = 0;  // 0 new set, 1 existing set
    std::string notice;
    bool uploadStarted = false;
};

struct FutureOwnerBoxState {
    bool open = false;
    OwnerTransfer transfer;
    std::vector<OwnerCandidate> candidates;  // mock members
    int selectedIdx = -1;
    char passwordBuf[128] = {};
    bool showConfirm = false;
    std::string notice;
};

struct BoxesCState {
    StoryDraftBoxState storyDraft;
    StoryPrivacyBoxState storyPrivacy;
    ReactionsSettingsBoxState reactions;
    StarGiftBoxState starGift;
    StickerCreatorBoxState stickerCreator;
    FutureOwnerBoxState futureOwner;
};

// Seed mock data (mock mode only) and open one box each.
void seedMockStoryDrafts(StoryDraftBoxState &st);
void seedMockStoryPrivacy(StoryPrivacyBoxState &st);
void seedMockReactionsSettings(ReactionsSettingsBoxState &st);
void seedMockStarGifts(StarGiftBoxState &st);
void seedMockStickerCreator(StickerCreatorBoxState &st);
void seedMockFutureOwner(FutureOwnerBoxState &st);

// Draw every open Boxes-C dialog. `api` may be null in mock mode.
// Returns true when any box was closed this frame.
bool drawBoxesC(cui_ctx *ui, BoxesCState &st, telim::ApiWrap *api, bool mock);

}  // namespace telim::boxes_c
