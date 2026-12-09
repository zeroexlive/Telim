// Telim — data model (foundation tranche, after the full tdesktop review).
//
// This is Telim's `data/` layer: the in-memory model fed by TDLib objects,
// plus the event bus. Behaviour reference: tdesktop `Telegram/SourceFiles/
// data/` as documented in ~/workspace/analysis/tdesktop-review/data.md
// (all behaviour described in own words; no tdesktop code copied, and
// tdesktop is GPLv3). The review's §7 finding #1 drives the design:
// `data/` IS the event bus, not just a model — the session exposes
// observable change streams, and the UI subscribes instead of re-reading
// everything ad hoc. Telim's bus is deliberately small: one Event struct,
// one subscribe/publish mechanism, all mutations on the UI thread (the
// same single-threaded rule P1 set for TdClient: the background receive
// thread only queues raw JSON; Session is only ever touched from the UI
// thread).
//
// What this implements, per the review notes:
//   * Peers (data.md §4.2): UserData/ChatData/ChannelData collapsed into
//     one Peer struct; chats carry the peer info TDLib exposes.
//   * Threads/histories/messages (data.md §4.3): Chat holds the message
//     window; unread is FOUR separate counters (messages, mentions,
//     reactions, poll votes) — a single badge count is insufficient.
//   * Drafts (data.md §4.4): the 7-way DraftKey space (Local / LocalEdit /
//     Cloud / Scheduled / ScheduledEdit / Welcome / WelcomeEdit) x topic /
//     monoforum. A naive "one draft per chat" loses edit drafts.
//   * Folders/filters (data.md §4.5): ChatFolder model; folder id 1 is
//     the Archive list (server convention; the note marks this UNVERIFIED
//     as a stated rule, but TDLib's chatListArchive type confirms the
//     list exists — the id-1 convention itself is not relied on here).
//   * Notification settings (data.md §4.6): mute is a duration with an
//     "unknown" third state, not a boolean; stories have a separate mute.
//   * Polls, reactions, stories, stickers, premium limits, bots, boosts,
//     gifts: model structs with the fields the notes identify as
//     load-bearing; filled from TDLib objects where P1 already fetches
//     them, and by the per-feature managers (src/api/) from P2 on.
//   * PtsWaiter is deliberately NOT ported (data.md §5): TDLib owns
//     update sequencing; re-implementing it would be dead code.
//   * Local echo (review INDEX finding 12 + apiwrap.md §4): every send
//     inserts the message locally first, keyed by an app-chosen random
//     sending_id (int32, specified by the application in
//     messageSendOptions — td_api.tl:6907), then maps it via TDLib's
//     updateMessageSendSucceeded / updateMessageSendFailed. The echo's
//     temporary message id is negative, so it can never collide with a
//     server id.
//
// TDLib function names used here were verified by grep against
// td_api.tl v1.8.71 (9 Dec 2026). Where the review flagged a function as
// unverified and the grep came back empty, the gap is recorded in a
// comment marked UNVERIFIED — never invented:
//   * No `getChatDraftMessage`: cloud drafts arrive via
//     updateChatDraftMessage / the chat.draft_message field only; the
//     client can only SET them (setChatDraftMessage).
//   * No archive function (`toggleChatIsArchived` / `setChatPosition`
//     absent): archive state is read-only from updateChatPosition
//     (chatListArchive); the archive ACTION is a P2 gap, see ApiWrap.
//   * No `migrateChat`: group migration is server-automatic.
//   * No `getChatFolders` plural / `setChatFolder`: folders arrive via
//     getChatFolder per id + updateChatFolders.
//   * No `getBlockedUsers`: the blocked list is getBlockedMessageSenders.

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "json.h"

namespace telim::data {

// ---------------------------------------------------------------- event bus
// One event type per mutation the UI (or a later feature) may need to
// react to. Payloads are ids only; the subscriber reads the fresh state
// from Session.
enum class EventType {
    ChatAdded,
    ChatUpdated,          // title / kind / status / last-read changed
    ChatRemoved,
    ChatPositionChanged,  // pinned / archived / order changed
    ChatLastMessage,      // last message preview changed (also reorders)
    ChatRead,             // unread counts changed
    MessageAdded,
    MessageUpdated,       // content edited, status changed
    MessageRemoved,
    MessageSendSucceeded,  // local echo replaced by the server message
    MessageSendFailed,     // local echo marked failed (text = error)
    PeerUpdated,
    DraftChanged,
    FolderChanged,
    FolderListChanged,
    StickerSetUpdated,
    StoryUpdated,
    FileUpdated,        // a download/upload progressed or finished
                        // (messageId = file id, text = local path or "")
    SharedMediaUpdated,  // shared-media search results arrived for a chat
                         // (messageId = tab index)
    OptionChanged,  // a TDLib option (app config / premium limit) changed
    SessionCleared,  // logout / account switch: all state dropped
};

struct Event {
    EventType type = EventType::ChatUpdated;
    int64_t chatId = 0;
    int64_t messageId = 0;  // server id, or negative temp id for echoes
    int32_t sendingId = 0;  // app-chosen sending_id while a send is live
    std::string text;       // error text (MessageSendFailed) or option name
};

// Synchronous, UI-thread-only observer list. subscribe() returns a token;
// unsubscribe(token) removes the handler. Handlers must not mutate the
// Session while an event is being published (publish copies the list).
class EventBus {
public:
    using Handler = std::function<void(const Event &)>;

    int subscribe(Handler handler);
    void unsubscribe(int token);
    void publish(const Event &event);

private:
    std::map<int, Handler> handlers_;
    int nextToken_ = 1;
};

// ---------------------------------------------------------------- entities
struct Peer {
    int64_t id = 0;
    enum class Kind { User, Chat, Channel } kind = Kind::User;
    std::string name;       // display name (first+last, or chat title)
    std::string username;   // active username, if any
    bool isBot = false;
    bool isSelf = false;
    bool isVerified = false;
    bool isPremium = false;
    bool isContact = false;
    std::string status;  // presence text: "online", "last seen recently", …
    int64_t accentColorId = 0;
};

// One message in a chat's window. `id` is the server id once confirmed;
// while sending it is a negative temporary id. `sendingId` is the
// app-chosen random int32 passed to TDLib in messageSendOptions.
struct Message {
    int64_t id = 0;
    int32_t sendingId = 0;
    int64_t chatId = 0;
    int64_t senderId = 0;
    bool mine = false;
    std::string text;
    std::string kind;  // "Text" | "Photo" | "Document" | "Voice" | …
    int64_t date = 0;  // unix seconds
    enum class Status { Sending, Sent, Read, Failed } status = Status::Sent;
    std::string failError;  // set when status == Failed
    int64_t replyToId = 0;
    // Raw JSON of the TDLib `reply_markup` object (td_api.tl:3970), or
    // empty when the message has none. Stored raw (not parsed) so the
    // chat_helpers bot-keyboard renderer can read both inline keyboards
    // (replyMarkupInlineKeyboard) and custom keyboards
    // (replyMarkupShowKeyboard) without a second fetch. The JSON is the
    // TDLib object as received (with "@type"); use
    // chathelpers::parseReplyMarkup() to read it.
    std::string replyMarkupJson;
    // Forwarded-from display name ("" when not forwarded), edit flag,
    // and reactions — parsed from the TDLib `message` object
    // (forward_info.origin, edit_date, interaction_info.reactions;
    // td_api.tl:3740, 3762, 3777). Emoji reactions only: custom-emoji
    // and paid reactions have no renderable glyph in this tranche.
    std::string forwardedFrom;
    bool edited = false;
    struct Reaction {
        std::string emoji;
        int count = 0;
        bool mine = false;
    };
    std::vector<Reaction> reactions;
    // Media attachment, parsed from the content object (P2 media
    // tranche). Empty (kind == "") for text-only messages. fileId is
    // the TDLib file id used by downloadFile / the streaming loader;
    // localPath is set once the file is fully downloaded into the
    // TDLib cache.
    struct Media {
        std::string kind;  // "photo"|"video"|"document"|"audio"|"voice"|
                           // "animation"|"sticker"|"videoNote"|""
        std::string caption;  // formatted caption text (no entities kept)
        int32_t fileId = 0;   // TDLib file id (0 = none)
        std::string localPath;  // TDLib cache path once downloaded
        bool isLocal = false;   // fully downloaded locally
        std::string remoteId;   // remote file id (for sharing / re-send)
        int64_t size = 0;       // total bytes (0 = unknown)
        int64_t expectedSize = 0;
        int64_t downloadedSize = 0;  // current download progress
        int64_t downloadedPrefixSize = 0;  // contiguous prefix on disk
        bool isDownloadingActive = false;
        bool isDownloadingCompleted = false;
        bool isUploadingActive = false;
        int width = 0, height = 0;    // photo/video/sticker dimensions
        int duration = 0;             // seconds (video/audio/voice)
        std::string mimeType;         // document/audio mime type
        std::string fileName;         // document/audio file name
        bool supportsStreaming = false;  // video: progressive playback
        bool isRound = false;            // video note
        bool isSecret = false;
        // Thumbnail (smallest photoSize): same fields as the main file.
        int32_t thumbFileId = 0;
        std::string thumbLocalPath;
        int thumbWidth = 0, thumbHeight = 0;
        int64_t thumbSize = 0;
        bool thumbDownloaded = false;
        // Sticker extras.
        std::string stickerEmoji;
        bool isAnimatedSticker = false;
        bool isVideoSticker = false;
        // Voice-note waveform (messageVoiceNote.waveform, 5-bit samples
        // packed into bytes) — the viewer draws it with cui_waveform_ex.
        std::vector<uint8_t> waveform;
        // Audio performer/title (messageAudio).
        std::string performer;
        std::string title;
    };
    Media media;
    bool hasMedia() const { return !media.kind.empty(); }
    bool isPhoto() const { return media.kind == "photo"; }
    bool isVideo() const { return media.kind == "video"; }
    bool isVoice() const { return media.kind == "voice"; }
    bool isAudio() const { return media.kind == "audio"; }
};

struct Chat {
    int64_t id = 0;
    std::string title;
    std::string kind;  // "Chat" | "Group" | "Channel" | "Bot" | "Saved"
    std::string lastText;
    std::string lastTime;  // display string, e.g. "10:41"
    // Unread is four separate things (data.md §4.3): a single badge
    // count cannot represent them.
    int unread = 0;
    int unreadMentions = 0;
    int unreadReactions = 0;
    int unreadPollVotes = 0;
    bool pinned = false;
    bool archived = false;  // position list is chatListArchive
    int64_t order = 0;      // chat position order, higher = higher
    std::string status;     // presence text, e.g. "online"
    int64_t lastReadOutbox = 0;
    int64_t lastReadInbox = 0;
    bool historyLoaded = false;
    bool typing = false;  // set from chatAction updates (P2)
    // Mute is a duration with an "unknown" third state (data.md §4.6).
    enum class Mute { Unknown, Unmuted, Muted } mute = Mute::Unknown;
    int64_t muteUntil = 0;  // unix seconds; 0 = forever while Muted
    bool storiesMuted = false;  // stories have their own mute flag
    std::string cloudDraftText;  // rendered cloud-draft preview text
    std::vector<Message> messages;  // oldest first, capped at kMaxMessages
};

// The 7-way draft key space (data.md §4.4). Each key is further split by
// topic root id / monoforum peer id (0 = the chat itself).
enum class DraftKind {
    Local,
    LocalEdit,
    Cloud,
    Scheduled,
    ScheduledEdit,
    Welcome,
    WelcomeEdit,
};

struct DraftKey {
    DraftKind kind = DraftKind::Local;
    int64_t topicId = 0;
    int64_t monoforumPeerId = 0;
    bool operator<(const DraftKey &o) const {
        if ((int)kind != (int)o.kind) return (int)kind < (int)o.kind;
        if (topicId != o.topicId) return topicId < o.topicId;
        return monoforumPeerId < o.monoforumPeerId;
    }
    bool operator==(const DraftKey &o) const {
        return kind == o.kind && topicId == o.topicId &&
               monoforumPeerId == o.monoforumPeerId;
    }
};

struct Draft {
    std::string text;
    int64_t replyToId = 0;  // for edit drafts: the edited message id
    int64_t date = 0;       // unix seconds
};

struct ChatFolder {
    int32_t id = 0;
    std::string name;
    std::string iconEmoji;
    int32_t colorId = 0;
    bool isShareable = false;
    std::vector<int64_t> pinnedChatIds;
    std::vector<int64_t> includedChatIds;
    std::vector<int64_t> excludedChatIds;
    bool excludeMuted = false;
    bool excludeRead = false;
    bool excludeArchived = false;
    bool includeContacts = false;
    bool includeNonContacts = false;
    bool includeBots = false;
    bool includeGroups = false;
    bool includeChannels = false;

    bool contains(int64_t chatId) const;
};

struct StickerSet {
    int64_t id = 0;
    std::string title;
    std::string name;
    std::string stickerType;  // "stickerTypeRegular" | "stickerTypeMask" | …
    bool isInstalled = false;
    bool isArchived = false;
    bool isOfficial = false;
    int count = 0;
};

// One story in a chat's active-stories list (data.md §4.9: stories carry
// albums, stealth mode, per-source read-till — this struct holds the
// fields the chat list needs; the full viewer model arrives in P2).
struct Story {
    int32_t id = 0;
    int64_t chatId = 0;
    int64_t date = 0;
    int64_t expiresAt = 0;
    bool isRead = false;
    std::string mediaKind;  // "Photo" | "Video"
    // Full story media (filled by applyStory from a `story` object;
    // applyActiveStories only fills the header fields above).
    std::string caption;
    int32_t fileId = 0;
    std::string localPath;  // TDLib cache path once downloaded
    bool isLocal = false;
    int64_t size = 0;
    int width = 0, height = 0;
    int duration = 0;  // seconds (video stories)
};

struct StealthMode {
    int64_t enabledTill = 0;  // unix seconds; 0 = not enabled
    int64_t cooldownTill = 0;
    bool enabled() const { return enabledTill != 0; }
};

// Premium limits (data.md part 2 §4.5): every cap is read from the
// server-sent app config (TDLib `updateOption` / `getOption`) with a
// hardcoded fallback. Current() picks default vs Premium by whether the
// session is Premium. Option names are the app-config keys from the
// review table, e.g. "channels_limit_default" / "channels_limit_premium".
struct PremiumLimits {
    int64_t value(const std::string &defaultKey, const std::string &premiumKey,
                  int64_t defaultFallback, int64_t premiumFallback,
                  bool isPremium) const;
    // Backed by Session::options(); set by Session::applyOption().
    const std::map<std::string, Json> *options = nullptr;

    int64_t channels(bool isPremium) const;
    int64_t savedGifs(bool isPremium) const;
    int64_t favedStickers(bool isPremium) const;
    int64_t dialogFilters(bool isPremium) const;
    int64_t pinnedDialogs(bool isPremium) const;
    int64_t captionLength(bool isPremium) const;
    int64_t messageLength(bool isPremium) const;
    int64_t aboutLength(bool isPremium) const;
    int64_t storyCaptionLength(bool isPremium) const;
    int64_t storiesSentWeekly(bool isPremium) const;
    int64_t storiesSentMonthly(bool isPremium) const;
};

// Bot info, split per field (NAME TRAP: there is no single
// getBotInfo/setBotInfo in td_api.tl; see api/managers.h).
struct BotInfo {
    std::string name;
    std::string description;
    std::string shortDescription;
};

// ---------------------------------------------------------------- session
// One Session per logged-in account. Owns the peer cache, the chat list,
// per-chat message windows, drafts, folders, sticker sets, stories,
// premium options — and the event bus. All methods are UI-thread-only.
class Session {
public:
    static constexpr int kMaxMessages = 100;  // per-chat window cap (P1)

    Session();  // wires PremiumLimits to the options map

    EventBus &bus() { return bus_; }
    const EventBus &bus() const { return bus_; }

    // --- identity ------------------------------------------------------
    int64_t myUserId() const { return myUserId_; }
    void setMyUserId(int64_t id) { myUserId_ = id; }
    bool isPremium() const { return isPremium_; }
    void setPremium(bool v) { isPremium_ = v; }

    // --- peers ---------------------------------------------------------
    const Peer *peer(int64_t id) const;
    // All known peers (copy, in id order) — the PeerListBox controller
    // and the composer autocomplete enumerate them; the map itself
    // stays private.
    std::vector<Peer> peers() const;
    // All tracked sticker-set ids — the emoji/sticker picker enumerates
    // them; the map itself stays private.
    std::vector<int64_t> stickerSetIds() const;
    void applyUser(const Json &user);  // TDLib `user` object
    void applyUserStatus(int64_t userId, const Json &status);  // updateUserStatus
    void applyPeerFromChat(const Json &chat);  // peer fields of a `chat`

    // --- chats ---------------------------------------------------------
    const std::vector<Chat> &chats() const { return chats_; }
    Chat *chat(int64_t id);
    const Chat *chat(int64_t id) const;
    void addChat(Chat c);  // mock seeding / tests: inserts or replaces
    void upsertChat(const Json &chat);  // TDLib `chat` object
    void applyChatPosition(int64_t chatId, const Json &position);
    void applyLastMessage(int64_t chatId, const Json &lastMessage,
                          const Json &positions);
    void applyChatReadInbox(int64_t chatId, int64_t lastReadInboxId,
                            int unreadCount);
    void applyChatReadOutbox(int64_t chatId, int64_t lastReadOutboxId);
    void applyChatUnreadCounts(int64_t chatId, int unread, int mentions,
                               int reactions, int pollVotes);
    void setUnreadMentions(int64_t chatId, int count);
    void setUnreadReactions(int64_t chatId, int count);
    void setUnreadPollVotes(int64_t chatId, int count);
    void setChatTitle(int64_t chatId, const std::string &title);
    void moveChatToTop(int64_t chatId);
    void removeChat(int64_t chatId);

    // --- messages ------------------------------------------------------
    // A local echo, inserted BEFORE the request is sent. Returns the
    // temp id (negative) and the app-chosen sending_id (int32).
    struct LocalEcho {
        int64_t tempId = 0;
        int32_t sendingId = 0;
    };
    LocalEcho insertLocalMessage(int64_t chatId, const std::string &text,
                                 const std::string &kind = "Text");
    // Album support: adopt the temporary server ids of a
    // sendMessageAlbum response, in order, onto the echoes listed by
    // temp id. Returns false on a length mismatch / missing echo.
    bool adoptEchoIds(int64_t chatId, const std::vector<int64_t> &tempIds,
                      const std::vector<int64_t> &serverIds);
    // Mark one local echo failed (album preparation failure / request
    // error). By temp id, or by sending_id.
    bool failLocalMessage(int64_t tempId, const std::string &error);
    bool failLocalMessageBySendingId(int32_t sendingId,
                                     const std::string &error);
    // The immediate `message` response to sendMessage: match by
    // sending_state.pending.sending_id, adopt the temporary server id.
    // Returns false when no echo matches.
    bool applySentMessageResponse(const Json &message);
    // updateMessageSendSucceeded: old_message_id is the temp id from the
    // immediate response; the message is the real server message.
    // Returns the echo's sending_id (0 when no echo matched), so the
    // caller can drop its in-flight send tracking.
    int32_t applyMessageSendSucceeded(int64_t oldMessageId,
                                      const Json &message);
    int32_t applyMessageSendFailed(int64_t oldMessageId, const Json &message,
                                   const Json &error);
    // updateNewMessage / updateMessageContent / updateDeleteMessages /
    // updateMessageEdited. `chatOpen` = the chat is currently on screen:
    // an incoming message then does not raise the unread count (the
    // caller marks it read instead).
    void applyNewMessage(const Json &message, bool chatOpen);
    void applyMessageContent(int64_t chatId, int64_t messageId,
                             const Json &newContent);
    void applyDeleteMessages(int64_t chatId, const std::vector<int64_t> &ids);
    void applyMessageEdited(int64_t chatId, int64_t messageId,
                            const Json &content);
    // Full history page (getChatHistory response): replaces the window.
    void applyHistoryPage(int64_t chatId, const Json &messages);
    // Append a message to a chat's window directly (mock seeding and
    // tests). Updates the last-message preview; caps the window.
    void addMessage(int64_t chatId, Message m);

    // --- drafts --------------------------------------------------------
    void setDraft(int64_t chatId, const DraftKey &key, Draft draft);
    const Draft *draft(int64_t chatId, const DraftKey &key) const;
    void clearDraft(int64_t chatId, const DraftKey &key);
    // Cloud draft from updateChatDraftMessage / chat.draft_message.
    void applyCloudDraft(int64_t chatId, const Json &draftMessage);
    void clearCloudDraft(int64_t chatId);

    // --- folders -------------------------------------------------------
    void setFolder(ChatFolder folder);
    const ChatFolder *folder(int32_t id) const;
    const std::map<int32_t, ChatFolder> &folders() const { return folders_; }
    void applyChatFolder(const Json &folderObj);  // TDLib `chatFolder`

    // --- stickers / stories / bots -------------------------------------
    void setStickerSet(const Json &setObj);  // TDLib `stickerSet`
    const StickerSet *stickerSet(int64_t id) const;
    void applyActiveStories(int64_t chatId, const Json &activeStories);
    // Apply a full `story` object (getStory response): fills the
    // media fields above and publishes StoryUpdated.
    void applyStory(int64_t chatId, const Json &storyObj);
    const Story *story(int64_t chatId, int32_t storyId) const;
    // All active stories known for a chat (chronological). P2 media
    // tranche: the stories viewer builds its list from this.
    std::vector<Story> storiesForChat(int64_t chatId) const;
    const StealthMode &stealthMode() const { return stealth_; }
    void setStealthMode(int64_t enabledTill, int64_t cooldownTill);
    void setBotInfo(int64_t userId, BotInfo info);
    const BotInfo *botInfo(int64_t userId) const;

    // --- files / shared media (P2 media tranche) -----------------------
    // Download/upload progress for one TDLib file, from updateFile.
    struct FileProgress {
        int32_t fileId = 0;
        std::string localPath;  // set once fully downloaded
        int64_t size = 0;
        int64_t downloadedSize = 0;
        // Contiguous downloaded prefix on disk (local.downloaded_
        // prefix_size). The live range watcher uses this — not
        // downloadedSize — to decide which in-flight ranges have
        // actually landed in the TDLib cache file.
        int64_t downloadedPrefixSize = 0;
        bool isDownloadingActive = false;
        bool isDownloadingCompleted = false;
        bool isUploadingActive = false;
    };
    // Apply an updateFile object (its `file` field). Publishes
    // FileUpdated. Also updates the matching Message::media in the
    // open chats so history rows can show progress.
    void applyFileUpdate(const Json &updateFile);
    const FileProgress *fileProgress(int32_t fileId) const;
    // Shared-media search results for the inspector tabs
    // (tab 0 = PhotoAndVideo, 1 = Document, 2 = Url, 3 =
    // VoiceAndVideoNote). Replaces the tab's list; publishes
    // SharedMediaUpdated. The messages are parsed with messageFromTl,
    // so their Message::media is populated.
    void applySharedMedia(int64_t chatId, int tab, const Json &messages);
    const std::vector<Message> &sharedMedia(int64_t chatId, int tab) const;
    bool sharedMediaLoaded(int64_t chatId, int tab) const;

    // --- options / premium limits --------------------------------------
    void applyOption(const std::string &name, const Json &value);
    int64_t optionInt(const std::string &name, int64_t fallback) const;
    const PremiumLimits &limits() const { return limits_; }
    const PremiumLimits &premiumLimits() const { return limits_; }

    // --- lifecycle -----------------------------------------------------
    void clear();  // logout / account switch: drop everything

private:
    Chat *findChat(int64_t id);
    int32_t nextSendingId();  // random non-zero int32
    int64_t nextTempId();     // decreasing negative temp ids
    Message messageFromTl(const Json &m);
    void updateLastFromMessage(Chat &c, const Message &m);

    EventBus bus_;
    int64_t myUserId_ = 0;
    bool isPremium_ = false;
    std::map<int64_t, Peer> peers_;
    std::vector<Chat> chats_;
    std::map<int64_t, std::map<DraftKey, Draft>> drafts_;
    std::map<int32_t, ChatFolder> folders_;
    std::map<int64_t, StickerSet> stickerSets_;
    std::map<int64_t, std::map<int32_t, Story>> stories_;
    StealthMode stealth_;
    std::map<int64_t, BotInfo> bots_;
    std::map<std::string, Json> options_;
    PremiumLimits limits_;
    std::map<int32_t, int64_t> sendingToTemp_;  // sending_id -> temp id
    int64_t nextTempId_ = -1;
    std::map<int32_t, FileProgress> fileProgress_;
    // chatId -> tab -> messages (shared-media search results)
    std::map<int64_t, std::map<int, std::vector<Message>>> sharedMedia_;
};

}  // namespace telim::data
