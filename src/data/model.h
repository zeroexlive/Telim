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

#include "data/secret_chat.h"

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
    ProfileUpdated,   // getUserFullInfo / getSupergroupFullInfo landed
                      // (chatId = peer/chat id)
    MembersUpdated,   // getSupergroupMembers / searchChatMembers landed
                      // (chatId = chat id, messageId = total count)
    StatisticsUpdated,  // getChatStatistics / getMessageStatistics landed
                        // (chatId = chat id)
    SavedTopicsUpdated,  // loadSavedMessagesTopics: a saved-messages
                         // topic arrived (updateSavedMessagesTopic)
    SecretChatUpdated,  // updateSecretChat landed (chatId = chat id,
                        // messageId = secret_chat_id)
    SavedAnimationsUpdated,  // getSavedAnimations landed (boxes-A)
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
    // Pinned in this chat (td_api.tl:7232 `message.is_pinned`; the
    // per-message state updateMessageIsPinned :11705 flips it live).
    // Boxes-A: the message menu shows "Unpin" when this is true.
    bool isPinned = false;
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
    std::string kind;  // "Chat" | "Group" | "Channel" | "Bot" | "Saved" |
                       // "Secret" (chatTypeSecret — TDLib only, Desktop
                       // has no secret chats)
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
    // Secret chats (kind == "Secret"): the TDLib secret_chat_id from
    // chatTypeSecret (td_api.tl:4207); 0 for every other chat.
    int32_t secretChatId = 0;
    bool isSecret() const { return kind == "Secret"; }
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
    // One sticker inside a set (td_api.tl:636 `sticker`: id is the
    // TDLib file id used to send it; `sticker.file.id` is the same id
    // — the top-level `id` is the canonical one). Boxes-A: Session
    // used to carry only a count, so the picker could only hand the
    // caller the set; the cells carry the ids now.
    struct Cell {
        int64_t fileId = 0;  // sticker.id (== sticker.file.id)
        std::string emoji;   // sticker.emoji ("" when unset)
        int width = 0, height = 0;
        std::string format;  // "stickerFormatWebp" | "…Tgs" | "…Webm"
        bool isAnimated = false;  // format Tgs
        bool isVideo = false;     // format Webm
    };
    int64_t id = 0;
    std::string title;
    std::string name;
    std::string stickerType;  // "stickerTypeRegular" | "stickerTypeMask" | …
    bool isInstalled = false;
    bool isArchived = false;
    bool isOfficial = false;
    int count = 0;
    std::vector<Cell> stickers;  // per-sticker ids (may be empty when
                                 // only the header arrived, e.g. from
                                 // getInstalledStickerSets)
};

// One saved animation (GIF) from getSavedAnimations (td_api.tl:16583
// -> `animations` :8372, each `animation` :585). Boxes-A: the GIF tab
// shows these above the inline-bot results when the picker search is
// empty. fileId is animation.animation.id (the file id to re-send).
struct SavedAnimation {
    int32_t fileId = 0;
    std::string fileName;
    std::string mimeType;  // "image/gif" | "video/mp4"
    int width = 0, height = 0;
    int duration = 0;  // seconds
    int32_t thumbFileId = 0;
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

// --- profiles + settings tranche (info/ + statistics/) -----------------
// One peer's full info (info.md §2.4/§4.1): the fields the profile
// details block shows, from getUserFullInfo / getSupergroupFullInfo /
// getBasicGroupFullInfo.
struct PeerFull {
    int64_t peerId = 0;
    std::string bio;              // user: bio; channel: description
    std::string phone;            // user phone, "" when hidden
    bool phoneHidden = false;
    std::vector<std::string> usernames;  // all usernames (active first)
    std::string link;             // public t.me/ link, "" when none
    std::string location;         // channel location address
    std::string birthday;         // "2000-01-15" or "" (birthdate)
    int64_t personalChatId = 0;   // user's personal channel
    int64_t memberCount = 0;      // supergroup: member_count
    int64_t adminCount = 0;       // supergroup: administrator_count
    int64_t onlineCount = 0;      // from members list, 0 = unknown
    int64_t giftCount = 0;        // userFullInfo.gift_count
    int64_t groupInCommonCount = 0;
    bool canSendGift = false;
    bool canGetStatistics = false;
    bool canGetRevenueStatistics = false;
    std::string mainProfileTab;   // "profileTabPosts"|"Gifts"|"Media"|… ("" = none)
    bool isCommunity = false;     // supergroupFullInfo.community_id != 0
    int64_t linkedChatId = 0;     // supergroup linked (discussion) chat
    int64_t directMessagesChatId = 0;
    std::string businessLocation;  // business_info.location.address
    std::string businessHours;     // "09:00–18:00" summary, "" when none
    bool hasBusinessInfo = false;
};

// One member row (info.md §2.7): userpic + name + status + tag pill +
// optional kick. Built from getSupergroupMembers / searchChatMembers
// (`chatMember` objects); the peer name/status come from the peer cache.
struct Member {
    int64_t userId = 0;
    std::string name;       // from the peer cache ("" = unknown yet)
    std::string status;     // presence text from the peer cache
    bool isBot = false;
    enum class Role { Member, Admin, Owner } role = Role::Member;
    std::string customRank;  // admin custom title / member tag
    bool canRemove = false;  // viewer can kick this member (caller-gated)
    bool canEditTag = false;
};

// One chart from a `statisticalGraph` (statistics.md §4): parsed from
// the graph's `json_data` string field — same field names as tdesktop's
// parser (x, y, subchart.show, subchart.defaultZoom).
struct StatChart {
    std::string title;
    std::string kind;  // "line" | "bar" | "stacked-bar" | "double-line"
    std::vector<std::string> lineNames;
    std::vector<std::vector<int64_t>> lineValues;  // per line, per point
    std::vector<int64_t> x;                        // timestamps (ms)
    std::string zoomToken;                         // "" = no server zoom
    bool hasSubchart = false;
    double defaultZoomFrom = 0.0;  // fraction 0..1 of the x range
    double defaultZoomTo = 1.0;
};

struct StatOverviewTile {
    std::string name;
    int64_t value = 0;
    int64_t previous = 0;  // 0 when the server sent no previous value
};

struct StatRankedRow {
    int64_t peerId = 0;
    std::string name;
    int64_t messages = 0;
    int64_t characters = 0;
    int64_t deletions = 0;
    int64_t bans = 0;
    int64_t restrictions = 0;
    int64_t invitations = 0;
};

struct StatRecentPost {
    int64_t messageId = 0;
    std::string preview;
    int64_t views = 0;
    int64_t forwards = 0;
    int64_t reactions = 0;
};

// One statistics pane (info/statistics/): overview tiles, charts in
// channel/group order, ranked lists, recent posts (10 first, 30/page).
struct ChatStatistics {
    bool loaded = false;
    std::string period;  // e.g. "Last 30 days" (from the response)
    std::vector<StatOverviewTile> overview;
    std::vector<StatChart> charts;
    // Ranked lists, keyed by list title ("Members" / "Admins" /
    // "Inviters").
    std::vector<std::pair<std::string, std::vector<StatRankedRow>>> ranked;
    std::vector<StatRecentPost> recentPosts;
    bool recentPostsHasMore = false;
};

// One received star gift tile (info/peer_gifts/). No TDLib function
// exposes saved gifts in 1.8.71, so the struct exists for the pane's
// mock data and the future wire-up; the pane shows an honest empty
// state until then (see data/profile.h).
struct GiftEntry {
    std::string name;
    int64_t stars = 0;
    bool isUnique = false;
    bool isLimited = false;
    std::string collection;  // collection name, "" = All
};

// One story album (info/stories/): covered by getChatStoryAlbums etc.
struct StoryAlbum {
    int32_t id = 0;
    std::string name;
    int32_t storyCount = 0;
};

// One pending join request (info/requests_list/ + community_requests/).
struct JoinRequest {
    int64_t userId = 0;
    std::string name;
    std::string bio;
    int64_t date = 0;
    bool hidden = false;  // invite-only chat (community requests)
};

// One Saved Messages sublist topic (info/saved/): covered by
// loadSavedMessagesTopics (td_api.tl:13229).
struct SavedTopic {
    int64_t id = 0;
    std::string title;
    int64_t messageCount = 0;
};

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
    // Reactions (completion tranche): apply the server's
    // updateMessageInteractionInfo payload (the `interaction_info`
    // object) to one message's Reaction list — emoji reactions only,
    // same filter as messageFromTl. Also used optimistically right
    // after sending a reaction, before the server echoes it back.
    void applyMessageReactions(int64_t chatId, int64_t messageId,
                               const Json &interactionInfo);
    // Optimistic local toggle of one emoji reaction on a message
    // (mine=true adds/increments, mine=false removes/decrements;
    // count never drops below 0, an entry at 0 with mine=false is
    // dropped). Returns false when the message is not in the window.
    bool applyLocalReaction(int64_t chatId, int64_t messageId,
                            const std::string &emoji, bool mine);
    void applyDeleteMessages(int64_t chatId, const std::vector<int64_t> &ids);
    void applyMessageEdited(int64_t chatId, int64_t messageId,
                            const Json &content);
    // updateMessageIsPinned (td_api.tl:11705): flip one message's
    // isPinned in the window and publish MessageUpdated. Returns
    // false when the message is not in the window (the pinned bar is
    // owned by HistoryState, not here — the caller clears it).
    bool applyMessageIsPinned(int64_t chatId, int64_t messageId,
                              bool isPinned);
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
    const std::map<int64_t, StickerSet> &stickerSetsAll() const {
        return stickerSets_;
    }
    // getSavedAnimations response (TDLib `animations`): replaces the
    // saved-GIF list and publishes SavedAnimationsUpdated.
    void setSavedAnimations(const Json &animationsObj);
    const std::vector<SavedAnimation> &savedAnimations() const {
        return savedAnimations_;
    }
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
    // Unwrapped option string ("" when absent / not a string).
    // Used for "animation_search_bot_username" (GIF search bot).
    std::string optionString(const std::string &name,
                             const std::string &fallback = "") const;
    const PremiumLimits &limits() const { return limits_; }
    const PremiumLimits &premiumLimits() const { return limits_; }

    // --- profiles / members / statistics (info/ + statistics/) ---------
    // Full info for one peer (getUserFullInfo / getSupergroupFullInfo /
    // getBasicGroupFullInfo responses, parsed by data/profile.h).
    void setPeerFull(PeerFull full);
    const PeerFull *peerFull(int64_t peerId) const;
    // Member list for one chat (getSupergroupMembers /
    // searchChatMembers responses). Replaces the list; totalCount is
    // the server total (may exceed the list when paging).
    void setMembers(int64_t chatId, std::vector<Member> members,
                    int64_t totalCount);
    const std::vector<Member> &members(int64_t chatId) const;
    int64_t memberTotalCount(int64_t chatId) const;
    bool membersLoaded(int64_t chatId) const;
    // Statistics for one chat/message (getChatStatistics /
    // getMessageStatistics responses, parsed by data/profile.h).
    void setChatStatistics(int64_t chatId, ChatStatistics stats);
    const ChatStatistics *chatStatistics(int64_t chatId) const;
    // Saved-messages topics (loadSavedMessagesTopics): topics arrive
    // as updateSavedMessagesTopic updates, parsed by data/profile.h.
    void addSavedTopic(SavedTopic topic);
    const std::vector<SavedTopic> &savedTopics() const;
    // --- secret chats (TDLib-only; Desktop has none) ------------------
    // Store one `secretChat` object (from getSecretChat responses /
    // updateSecretChat). Publishes SecretChatUpdated.
    void setSecretChat(const SecretChat &sc);
    const SecretChat *secretChat(int32_t id) const;
    std::vector<SecretChat> secretChats() const;
    // Apply an updateSecretChat object (its `secret_chat` field).
    void applySecretChatUpdate(const Json &update);
    // Mark a secret chat closed locally (after closeSecretChat
    // succeeds); the server also sends updateSecretChat.
    void closeSecretChatLocal(int32_t id);
    // All tracked file downloads/uploads (the Downloads pane reads
    // this; per-file access is fileProgress()).
    std::vector<FileProgress> allFileProgress() const;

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
    std::vector<SavedAnimation> savedAnimations_;  // getSavedAnimations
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
    // Profiles / members / statistics (info/ + statistics/ tranche).
    std::map<int64_t, PeerFull> peerFull_;
    std::map<int64_t, std::vector<Member>> members_;
    std::map<int64_t, int64_t> memberTotalCounts_;
    std::map<int64_t, ChatStatistics> statistics_;
    std::vector<SavedTopic> savedTopics_;
    // Secret chats by secret_chat_id (TDLib-only; see secret_chat.h).
    std::map<int32_t, SecretChat> secretChats_;
};

}  // namespace telim::data
