// Telim — ApiWrap: the session-level API facade (foundation tranche).
//
// Mirrors tdesktop `apiwrap.cpp/h` (7,206 lines) as documented in
// ~/workspace/analysis/tdesktop-review/apiwrap.md — behaviour reference
// only (GPLv3, no code copied). Where tdesktop's facade speaks MTProto,
// Telim's speaks TDLib through TdClient::send(); the MTProto/update
// machinery (api_updates.cpp, pts/seq, getDifference) is deleted, not
// ported: TDLib pushes updates and owns sync (api.md §5.2).
//
// The facade does four jobs, same as tdesktop's (§1 of the note):
//   1. Own the sub-managers — the nine per-feature managers in src/api/
//      (polls, stickers, chat filters, invites, premium, stars, stories,
//      bots, reactions), one accessor each. News has no manager: see the
//      TODO(P3) marker in src/api/managers.h.
//   2. Load the session's data — dialogs, full peers, history slices,
//      shared media, pinned messages, sticker sets, file references.
//   3. Send things — text, files, albums, forwards, edits, actions —
//      including the local-echo contract and the album pipeline.
//   4. Apply server output — handleUpdates() consumes TDLib updates and
//      request responses into the Session (the TDLib-side equivalent of
//      tdesktop's applyUpdates/applyAffectedMessages).
//
// The two contracts (review INDEX finding 12, apiwrap.md §4):
//   * Local echo: every send inserts the message locally FIRST, keyed by
//     an app-chosen random sending_id (int32, messageSendOptions.
//     sending_id — td_api.tl:6907), then maps it via TDLib's
//     updateMessageSendSucceeded / updateMessageSendFailed. See
//     Session::insertLocalMessage / applyMessageSendSucceeded.
//   * Albums: two-phase — prepare ALL items first, then ONE
//     sendMessageAlbum call, never one call per item. TDLib v1.8.71 has
//     no uploadFile function (grep-verified): files are handed to
//     sendMessageAlbum as inputFileLocal and TDLib uploads them
//     internally as part of the single call, failing the whole album if
//     one upload fails. Telim's preparation phase (file existence +
//     input-content building, AlbumSend) preserves the observable shape:
//     nothing is sent until every item is ready; one failed item fails
//     the whole album before any network call.
//
// TDLib function names below were verified by grep against td_api.tl
// v1.8.71 (9 Dec 2026). Gaps are marked UNVERIFIED, never invented:
//   * No archive function (no toggleChatIsArchived / setChatPosition):
//     archive state is read-only from updateChatPosition
//     (chatListArchive). There is deliberately NO toggleChatArchived
//     method here — the P2 archive action must verify against a newer
//     TDLib first.
//   * No migrateChat: group migration is server-automatic; no method.
//   * No getChatDraftMessage: cloud drafts arrive via
//     updateChatDraftMessage only; setChatDraftMessage is the only call.
//   * No setChatFolder / getChatFolders plural: folders arrive per id.
//   * No getBlockedUsers: use getBlockedMessageSenders.
//   * No deleteChatPhoto: deletion is setChatPhoto with an empty photo
//     (verify at build time — no method here).
//   * No getWebPagePreview: link previews are generated server-side on
//     send (link_preview_options); getLinkPreview exists and is exposed.
//   * viewMessages takes `source`, not message_thread_id (P1 passed the
//     wrong field; TDLib ignored it — fixed here).

#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "api/managers.h"
#include "data/model.h"
#include "json.h"
#include "tdlib_client.h"

namespace telim {

// Options shared by the send* methods. Mirrors messageSendOptions
// (td_api.tl:6909) for the fields the UI sets.
struct SendOptions {
    int64_t replyToMessageId = 0;
    bool disableNotification = false;
    bool protectContent = false;
    int64_t effectId = 0;
    int32_t scheduleDate = 0;  // unix seconds; 0 = send now
    int32_t scheduleRepeatPeriod = 0;
    bool sendWhenOnline = false;  // messageSchedulingStateSendWhenOnline
    bool clearDraft = false;
    int64_t paidStarCount = 0;
};

// One item of an album send.
struct AlbumItemInput {
    std::string path;
    std::string caption;
    bool isPhoto = true;
};

// The album pipeline state machine (apiwrap.md §3.9). Pure logic —
// no TDLib calls — so unit tests can drive it without a client.
//   Preparing -> Ready (all items prepared) -> Sent
//   Preparing -> Failed (any item failed: cancel-one-cancels-the-album)
//   any state -> Cancelled (user cancelled)
class AlbumSend {
public:
    enum class State { Preparing, Ready, Sent, Failed, Cancelled };

    struct Item {
        AlbumItemInput input;
        bool ready = false;
        Json content;  // inputMessagePhoto / inputMessageDocument
    };

    void addItem(AlbumItemInput input);
    // Mark one item prepared with its built input content. Returns false
    // for a bad index. The last preparation flips the state to Ready.
    bool prepareItem(size_t index, Json content);
    // One item failed: the whole album fails (nothing is sent).
    void failItem(size_t index);
    void cancel();
    void markSent();
    bool allReady() const;
    State state() const { return state_; }
    const std::vector<Item> &items() const { return items_; }

private:
    std::vector<Item> items_;
    State state_ = State::Preparing;
};

class ApiWrap {
public:
    ApiWrap(TdClient &td, data::Session &session);

    // --- sub-managers (one accessor per feature, apiwrap.md §7.7) ---
    api::PollsManager &polls() { return *polls_; }
    api::StickersManager &stickers() { return *stickers_; }
    api::ChatFiltersManager &chatFilters() { return *chatFilters_; }
    api::InvitesManager &invites() { return *invites_; }
    api::PremiumManager &premium() { return *premium_; }
    api::StarsManager &stars() { return *stars_; }
    api::StoriesManager &stories() { return *stories_; }
    api::BotsManager &bots() { return *bots_; }
    api::ReactionsManager &reactions() { return *reactions_; }
    // Boxes C: star gifts + chat-ownership transfer.
    api::GiftsManager &gifts() { return *gifts_; }
    api::OwnershipManager &ownership() { return *ownership_; }
    api::FilesManager &files() { return *files_; }
    // Profiles + settings tranche (info/ + settings/).
    api::InfoManager &info() { return *info_; }
    api::SettingsManager &settings() { return *settings_; }
    // Boxes B tranche (ringtones, username, translate, URL auth).
    api::RingtonesManager &ringtones() { return *ringtones_; }
    api::UsernameManager &usernames() { return *usernames_; }
    api::TranslateManager &translate() { return *translate_; }
    api::UrlAuthManager &urlAuth() { return *urlAuth_; }
    // Wallet (P3): TON wallet requests (sendTonWalletTransfer /
    // sendTonWalletTransaction, history, NFTs, toncenter).
    api::TonWalletManager &tonWallet() { return *tonWallet_; }

    data::Session &session() { return session_; }
    TdClient &client() { return td_; }

    // --- update routing ------------------------------------------------
    // Consume one frame's TdClient::pollUpdates() output: TDLib updates
    // and request responses, folded into the Session. Call on the UI
    // thread only. `openChatId` is the chat currently on screen (0 =
    // none): a new message there does not raise its unread count.
    void handleUpdates(const std::vector<Json> &updates, int64_t openChatId);

    // Quit prevention (apiwrap.md §4): true while a send or a tracked
    // modification is in flight; the app defers quitting until clear.
    bool hasInflightWork() const;
    void registerModifyRequest(const std::string &key);
    void clearModifyRequest(const std::string &key);

    // --- dialogs (chat list) -------------------------------------------
    int64_t requestChats();  // getChats(chatListMain, limit 100)
    int64_t requestChat(int64_t chatId);
    int64_t requestMoreChats(int limit);  // getChats is limit-based
    int64_t toggleChatIsPinned(int64_t chatId, bool isPinned);
    int64_t setPinnedChats(const std::vector<int64_t> &chatIds);

    // Mute a chat for `muteForSeconds` (0 = unmute, -1 = forever,
    // mapped to INT32_MAX). Uses setChatNotificationSettings
    // (td_api.tl:15225); there is no separate mute call. All other
    // settings stay at their defaults.
    int64_t setChatMute(int64_t chatId, int64_t muteForSeconds);

    // Set a chat's notification sound (-1 = default, 0 = no sound,
    // else a saved sound id). Uses setChatNotificationSettings
    // (td_api.tl:15225) with the sound-only object built by
    // boxesb::buildChatSoundSettings. Boxes B tranche.
    int64_t setChatNotificationSound(int64_t chatId, int64_t soundId);

    // --- peers ----------------------------------------------------------
    int64_t requestFullInfo(int64_t chatId);  // getChat (+ full info)
    int64_t requestSupergroupFullInfo(int64_t supergroupId);
    int64_t requestBasicGroupFullInfo(int64_t basicGroupId);
    // Profiles + settings tranche: tagged requests whose responses
    // land in the Session (full info / members / statistics) or in
    // LiveInfo below (settings lists). Tags: "fullinfo:user:<id>" /
    // "fullinfo:sg:<id>" / "fullinfo:bg:<id>" / "members:<chatId>" /
    // "stats:<chatId>" / "msgstats:<chatId>:<msgId>" /
    // "joinreq:<chatId>" / "sessions" / "blocked" / "websites" /
    // "password" / "privacy:<setting>" / "notif:<scope>" /
    // "archive" / "ttl" / "accountttl" / "premium" / "passkeys" /
    // "bizlinks" / "bizbot" / "common:<userId>" / "similar:<chatId>" /
    // "boosts:<chatId>" / "booststatus:<chatId>" / "albums:<chatId>" /
    // "savedtopics" / "pollvoters:<chatId>:<msgId>:<optionId>".
    int64_t requestUserFullInfo(int64_t userId);
    int64_t requestSupergroupMembers(int64_t chatId, int32_t offset = 0,
                                     int32_t limit = 200);
    int64_t requestChatMembersSearch(int64_t chatId, const std::string &query,
                                     int32_t limit = 50);
    int64_t requestChatStatistics(int64_t chatId, bool isDark = false);
    int64_t requestMessageStatistics(int64_t chatId, int64_t messageId);
    int64_t requestChatJoinRequests(int64_t chatId);
    int64_t requestSessions();
    int64_t requestBlockedSenders();
    int64_t requestWebsites();
    int64_t requestPasswordState();
    // setting is a UserPrivacySetting @type string, e.g.
    // "userPrivacySettingShowStatus".
    int64_t requestPrivacyRules(const std::string &settingType);
    // scope is a NotificationSettingsScope @type string, e.g.
    // "notificationSettingsScopePrivateChats".
    int64_t requestScopeNotificationSettings(const std::string &scopeType);
    int64_t requestArchiveSettings();
    int64_t requestDefaultTtl();
    int64_t requestAccountTtl();
    int64_t requestPremiumState();
    int64_t requestPasskeys();
    int64_t requestBusinessChatLinks();
    int64_t requestBusinessBot();
    int64_t requestGroupsInCommon(int64_t userId);
    int64_t requestSimilarChats(int64_t chatId);
    int64_t requestChatBoostStatus(int64_t chatId);
    int64_t requestStoryAlbums(int64_t chatId);
    int64_t requestSavedTopics();
    // direction: "transactionDirectionIncoming" /
    // "transactionDirectionOutgoing" — there is no "all" direction in
    // td_api.tl, so the Credits screen fetches both and merges.
    int64_t requestStarTransactions(const std::string &direction);
    int64_t requestPollVoters(int64_t chatId, int64_t messageId,
                              int32_t optionId, int32_t offset = 0,
                              int32_t limit = 50);

    // Last live responses for the settings/info panes (async: a
    // request fills its field; the UI reads it and shows Loading…
    // until the field is set). Mock mode seeds these from mock data
    // in main.cpp, so the screens render identically offline.
    struct LiveInfo {
        Json sessions;              // "sessions" object or null
        Json blocked;               // "messageSenders" object or null
        Json websites;              // "connectedWebsites" or null
        Json passwordState;         // "passwordState" or null
        Json privacyRules;          // "userPrivacySettingRules" or null
        std::string privacyRulesSetting;  // the setting just fetched
        Json scopeNotificationSettings;   // "scopeNotificationSettings"
        std::string scopeSettingsScope;   // the scope just fetched
        Json archiveSettings;       // "archiveChatListSettings" or null
        Json defaultTtl;            // "messageAutoDeleteTime" or null
        Json accountTtl;            // "accountTtl" or null
        Json premiumState;          // "premiumState" or null
        Json passkeys;              // "passkeys" or null
        Json businessChatLinks;     // "businessChatLinks" or null
        Json businessBot;           // "businessConnectedBotInfo" or null
        Json joinRequests;          // "chatJoinRequests" or null
        int64_t joinRequestsChatId = 0;
        Json groupsInCommon;        // "chats" or null
        Json similarChats;          // "chats" or null
        Json boostStatus;           // "chatBoostStatus" or null
        Json storyAlbums;           // "storyAlbums" or null
        Json starTransactionsIn;    // "starTransactions" (incoming)
        Json starTransactionsOut;   // "starTransactions" (outgoing)
        Json pollVoters;            // "chatMembers" or null
        int64_t pollVotersChatId = 0;
        int64_t pollVotersMessageId = 0;
        int32_t pollVotersOptionId = 0;
        // Last error text of a failed info/settings request ("" = none).
        std::string lastError;
        int64_t lastErrorExtra = 0;
    };
    const LiveInfo &liveInfo() const { return liveInfo_; }
    LiveInfo &liveInfo() { return liveInfo_; }

    // --- history --------------------------------------------------------
    int64_t requestHistory(int64_t chatId, int64_t fromMessageId, int limit);
    int64_t requestMessage(int64_t chatId, int64_t messageId);
    int64_t getChatMessageByDate(int64_t chatId, int32_t date);
    int64_t searchChatMessages(int64_t chatId, const std::string &query,
                               const std::string &filterType,
                               int64_t fromMessageId, int limit);
    // Shared-media search for one inspector tab (0 = PhotoAndVideo,
    // 1 = Document, 2 = Url, 3 = VoiceAndVideoNote). Empty query lists
    // all matching messages, newest first. Results arrive as
    // foundChatMessages and land in Session::sharedMedia (tab index).
    int64_t requestSharedMedia(int64_t chatId, int tab, int limit = 50);
    // Fetch one full story (getStory): the response lands in
    // Session::applyStory via the "story" branch of handleUpdates.
    int64_t requestStory(int64_t chatId, int32_t storyId);
    int64_t getChatPinnedMessage(int64_t chatId);
    int64_t getChatMessageCalendar(int64_t chatId,
                                   const std::string &filterType,
                                   int64_t fromMessageId);
    // Report a chat (boxes-A): reportChat (td_api.tl:17706) returns a
    // ReportChatResult — Ok / OptionRequired / TextRequired /
    // MessagesRequired — which the caller parses; there is NO
    // getChatReportOptions. `optionId` is the option's bytes id (the
    // base64 string TDLib returns), "" for the initial request.
    // `messageIds` is empty except when the server asked for messages.
    int64_t reportChat(int64_t chatId, const std::string &optionId,
                       const std::vector<int64_t> &messageIds,
                       const std::string &text);
    // Saved GIFs (boxes-A): getSavedAnimations (td_api.tl:16583). The
    // `animations` response is routed in handleUpdates into
    // Session::setSavedAnimations.
    int64_t requestSavedAnimations();
    int64_t getSavedMessagesTopicHistory(int64_t topicId,
                                         int64_t fromMessageId, int limit);
    int64_t getForumTopic(int64_t chatId, int32_t forumTopicId);
    int64_t getChatEventLog(int64_t chatId, int64_t fromEventId, int limit);

    // --- sending (local echo first, always) ----------------------------
    // Returns the @extra id. The echo's sending_id is chosen by the
    // Session; the immediate `message` response and the
    // updateMessageSendSucceeded/Failed updates resolve it.
    int64_t sendText(int64_t chatId, const std::string &text,
                     const SendOptions &opts = SendOptions());
    int64_t sendFile(int64_t chatId, const std::string &path,
                     const std::string &caption, bool isPhoto,
                     const SendOptions &opts = SendOptions());
    // Two-phase album: prepare all items, then ONE sendMessageAlbum.
    // Returns 0 and fails all echoes when preparation fails.
    int64_t sendAlbum(int64_t chatId,
                      const std::vector<AlbumItemInput> &items,
                      const SendOptions &opts = SendOptions());
    int64_t forwardMessages(int64_t chatId, int64_t fromChatId,
                            const std::vector<int64_t> &messageIds,
                            const SendOptions &opts, bool sendCopy,
                            bool removeCaption);
    int64_t editMessageText(int64_t chatId, int64_t messageId,
                            const std::string &text);
    int64_t editMessageCaption(int64_t chatId, int64_t messageId,
                               const std::string &caption);
    int64_t editMessageMedia(int64_t chatId, int64_t messageId,
                             const std::string &path, bool isPhoto,
                             const std::string &caption);

    // --- message actions -------------------------------------------------
    int64_t deleteMessages(int64_t chatId, const std::vector<int64_t> &ids,
                           bool revoke);
    int64_t deleteChatHistory(int64_t chatId, bool removeFromChatList,
                              bool revoke);
    int64_t deleteChatMessagesBySender(int64_t chatId, int64_t senderId);
    int64_t viewMessages(int64_t chatId, const std::vector<int64_t> &ids,
                         bool forceRead = true);
    int64_t readAllChatMentions(int64_t chatId);
    int64_t pinChatMessage(int64_t chatId, int64_t messageId,
                           bool disableNotification, bool onlyForSelf);
    int64_t unpinChatMessage(int64_t chatId, int64_t messageId);
    int64_t unpinAllChatMessages(int64_t chatId);
    // Send one sticker / saved animation by TDLib file id (boxes-A):
    // sendMessage with inputMessageSticker (td_api.tl:7097, sticker is
    // inputSticker :6816 wrapping inputFileId :352) / inputMessageAnimation
    // (:7068, animation is inputAnimation :6786). Local echo first,
    // like sendText; the echo text is the sticker emoji / "GIF".
    int64_t sendSticker(int64_t chatId, int32_t fileId,
                        const std::string &emoji);
    int64_t sendAnimation(int64_t chatId, int32_t fileId);
    // NAME TRAP: tdesktop's messages_SetTyping is TDLib sendChatAction.
    int64_t sendChatAction(int64_t chatId, const std::string &actionType,
                           int32_t progress = 0);
    int64_t setChatDraftMessage(int64_t chatId, const std::string &text,
                                int64_t replyToMessageId = 0);
    int64_t getMessageLink(int64_t chatId, int64_t messageId,
                           bool forAlbum = false);
    int64_t getLinkPreview(const std::string &text);
    int64_t getChatSponsoredMessages(int64_t chatId);

    // --- channels / contacts / profile ----------------------------------
    int64_t joinChat(int64_t chatId);
    int64_t leaveChat(int64_t chatId);
    int64_t setBio(const std::string &bio);
    int64_t getGroupsInCommon(int64_t userId, int64_t offsetChatId,
                              int32_t limit);
    int64_t getContacts();
    int64_t getUserProfilePhotos(int64_t userId, int32_t offset,
                                 int32_t limit);
    int64_t setSupergroupStickerSet(int64_t supergroupId,
                                    int64_t stickerSetId);
    int64_t getBlockedMessageSenders(const std::string &blockList,
                                     int32_t offset, int32_t limit);
    int64_t setMessageSenderBlockList(int64_t senderId,
                                      const std::string &blockList);

private:
    // --- request plumbing ------------------------------------------------
    Json sendOptions(const SendOptions &opts, int32_t sendingId);
    Json formattedText(const std::string &text);
    Json messageThreadTopic();  // messageTopicThread{0} for normal chats
    Json inputReplyTo(int64_t messageId);
    Json inputPhotoContent(const std::string &path,
                           const std::string &caption);
    Json inputDocumentContent(const std::string &path,
                              const std::string &caption);
    int64_t trackSend(const Json &request, int32_t sendingId);
    void forgetSend(int32_t sendingId);  // drop in-flight tracking
    void handleErrorResponse(const Json &error);

    TdClient &td_;
    data::Session &session_;

    std::unique_ptr<api::PollsManager> polls_;
    std::unique_ptr<api::StickersManager> stickers_;
    std::unique_ptr<api::ChatFiltersManager> chatFilters_;
    std::unique_ptr<api::InvitesManager> invites_;
    std::unique_ptr<api::PremiumManager> premium_;
    std::unique_ptr<api::StarsManager> stars_;
    std::unique_ptr<api::StoriesManager> stories_;
    std::unique_ptr<api::BotsManager> bots_;
    std::unique_ptr<api::ReactionsManager> reactions_;
    std::unique_ptr<api::GiftsManager> gifts_;
    std::unique_ptr<api::OwnershipManager> ownership_;
    std::unique_ptr<api::FilesManager> files_;
    std::unique_ptr<api::InfoManager> info_;
    std::unique_ptr<api::SettingsManager> settings_;
    // Boxes B tranche.
    std::unique_ptr<api::RingtonesManager> ringtones_;
    std::unique_ptr<api::UsernameManager> usernames_;
    std::unique_ptr<api::TranslateManager> translate_;
    std::unique_ptr<api::UrlAuthManager> urlAuth_;
    // Wallet (P3).
    std::unique_ptr<api::TonWalletManager> tonWallet_;

    // @extra -> tag: "chats" | "chat" | "history:<id>" |
    // "album:<albumId>" | "send:<sendingId>" | "folder:<id>" | ...
    std::map<int64_t, std::string> pending_;
    LiveInfo liveInfo_;  // last info/settings responses (see above)
    std::map<int64_t, std::string> pendingSends_;  // @extra -> sendingId
    struct AlbumRecord {
        int64_t chatId = 0;
        std::vector<int64_t> tempIds;  // echoes, in item order
    };
    std::map<int64_t, AlbumRecord> albums_;  // albumId -> record
    int64_t nextAlbumId_ = 1;
    std::map<std::string, bool> modifyRequests_;  // in-flight edits/deletes
};

}  // namespace telim
