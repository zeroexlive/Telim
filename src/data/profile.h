// Telim — info/ + statistics/ parsing + list helpers (profiles +
// settings tranche). The structs live in the foundation model
// (data/model.h); this module parses TDLib objects into them.
//
// Behaviour reference: tdesktop `info/` and `statistics/` as documented
// in ~/workspace/analysis/tdesktop-review/info.md and statistics.md
// (behaviour reference only — tdesktop is GPLv3, no code copied).
// The notes' §5 is the spec; every TDLib function named here was
// re-verified by grep against td_api.tl v1.8.71 on 2026-12-09 (see
// the verification list in the tranche report). Where the note flagged
// a function as unverified and the grep came back empty, the gap is
// recorded with an explicit TODO(P2/P3) marker — never faked:
//
//   * Saved star gifts / gift collections: NO getSavedStarGifts /
//     getStarGiftCollections / create|update|deleteStarGiftCollection
//     in td_api.tl 1.8.71 (only getStarGiftPaymentOptions exists).
//     TODO(P3): the gifts pane shows an honest empty state until a
//     TDLib version exposes them.
//   * Top peers: NO toggleTopPeers / getTopPeers function at all.
//     TODO(P3): the "Suggest frequent contacts" row is disabled with
//     an honest note.
//   * News interests: NO news* function at all. TODO(P3): custom
//     MTProto; the news settings screen is a deferred placeholder.
//   * Ringtones: NO ringtone function; notification sounds are int64
//     sound ids with no management API. TODO(P3): tone rows show
//     "Default" and are disabled with an honest note.
//   * renameLoginPasskey: absent (getLoginPasskeys / addLoginPasskey /
//     removeLoginPasskey / getAuthenticationPasskeyParameters exist).
//     TODO(P3): rename is offered as remove + re-add, not faked.
//   * getBusinessAccount: absent; business info arrives inside
//     userFullInfo.business_info. getBusinessChatLinks /
//     setBusiness* exist and are used.
//   * suggestChatPhoto: absent (only suggestUserProfilePhoto exists).
//     TODO(P3): suggesting a photo for a chat is disabled.
//   * Contact-signup-silent: no function and no documented option.
//     TODO(P3): the "Contact joined Telegram" toggle is disabled.
//   * setChatMainProfileTab does NOT exist; the real names are
//     setMainProfileTab / setSupergroupMainProfileTab (td_api.tl
//     16665 / 17051) — the note's name guess was wrong, the behaviour
//     is covered.
//   * Blocked users: the note guessed getBlockedUsers; the real name
//     is getBlockedMessageSenders (td_api.tl:16303).
//   * Saved-messages topics: the note guessed getSavedMessagesTopics;
//     the real name is loadSavedMessagesTopics (td_api.tl:13229).
//   * terminateAllSessions does not exist; the real name is
//     terminateAllOtherSessions (td_api.tl:16982).
//   * Story albums: covered — getChatStoryAlbums,
//     getStoryAlbumStories, createStoryAlbum, deleteStoryAlbum,
//     reorderStoryAlbums, setStoryAlbumName, add/remove/
//     reorderStoryAlbumStories (td_api.tl 15616-15668).
//   * Bot media previews: covered — getBotMediaPreviews,
//     getBotMediaPreviewInfo, add/edit/reorder/deleteBotMediaPreview
//     (td_api.tl 16831-16863).
//   * Folders: covered — createChatFolder / editChatFolder /
//     deleteChatFolder / reorderChatFolders / toggleChatFolderTags /
//     create|get|edit|deleteChatFolderInviteLink (td_api.tl 15058+).
//     The note's createChatFilter-style names were wrong.
//   * Peer colours: covered — setChatAccentColor,
//     setProfileAccentColor (td_api.tl 15160 / 16639).
//   * Reactions notifications: covered —
//     setReactionNotificationSettings (td_api.tl:15421).
//   * Archive-and-mute unknown senders: covered —
//     get/setArchiveChatListSettings (td_api.tl 15139 / 15142).
//   * Calls-disabled-here: covered — toggleSessionCanAcceptCalls
//     (td_api.tl:16990).
//   * Sensitive content: covered via setOption
//     ("ignore_sensitive_content_restrictions", td_api.tl:3092).
//   * Poll voters: covered — getPollVoters (td_api.tl; also already
//     in PollsManager).
//   * Join requests: covered — getChatJoinRequests,
//     processChatJoinRequest(s) (td_api.tl).
//   * Boosts: covered — getChatBoosts, getChatBoostStatus,
//     getChatBoostLink, getChatBoostLevelFeatures, launchPrepaidGiveaway.
//   * Statistics: covered — getChatStatistics, getMessageStatistics,
//     getStatisticalGraph, getChatRevenueStatistics,
//     getStarRevenueStatistics, getGramRevenueStatistics.
//   * Link preview: covered — getLinkPreview (td_api.tl:16611).
//   * Sticker install/reorder: covered — changeStickerSet
//     (td_api.tl:16503).
//   * Archive toggle: covered — addChatToList(chatListArchive /
//     chatListMain) (td_api.tl:15050); there is no
//     toggleChatIsArchived.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "data/model.h"
#include "json.h"

namespace telim::profile {

// ---------------------------------------------------------------- full info
// Parse a TDLib `userFullInfo` object (td_api.tl:3231).
data::PeerFull peerFullFromUserFullInfo(int64_t userId, const Json &fullInfo);
// Parse a TDLib `supergroupFullInfo` object (td_api.tl:3573).
data::PeerFull peerFullFromSupergroupFullInfo(int64_t chatId,
                                              const Json &fullInfo);
// Parse a TDLib `basicGroupFullInfo` object (td_api.tl).
data::PeerFull peerFullFromBasicGroupFullInfo(int64_t chatId,
                                              const Json &fullInfo);

// ---------------------------------------------------------------- members
// The member's role from a TDLib `chatMemberStatus` object.
data::Member::Role roleFromMemberStatus(const Json &status);
// One member row from a TDLib `chatMember` object (td_api.tl:3292);
// the peer name/status come from the Session peer cache.
data::Member memberFromChatMember(const Json &chatMember,
                                  const data::Session &session);

// Inline members block (info.md §2.7): at most kMembersInlineMax = 5
// members are shown inline; above that the rest moves into the Members
// tab. Returns the inline slice (first 5) of `members`.
inline constexpr int kMembersInlineMax = 5;
std::vector<data::Member> inlineMembers(
    const std::vector<data::Member> &members);
// Member search appears only at >= 20 members
// (kEnableSearchMembersAfterCount = 20, info.md §2.7) — same
// threshold for common groups.
inline constexpr int kEnableSearchMembersAfterCount = 20;
bool membersNeedSearch(int64_t totalCount);
// Filter members by a search query (name substring, ASCII-folded like
// the dialogs list filter).
std::vector<data::Member> filterMembers(
    const std::vector<data::Member> &members, const std::string &query);

// ---------------------------------------------------------------- statistics
// Parse one TDLib `statisticalGraph` object (statisticalGraphData:
// json_data + zoom_token, td_api.tl:11410). Returns false when the
// JSON is malformed (statistics.md §4: bad JSON is logged and yields
// an empty chart — never a crash).
bool parseStatisticalGraph(const Json &graph, const std::string &title,
                           data::StatChart &out);
// Parse a TDLib `chatStatistics` object (getChatStatistics response:
// chatStatisticsChannel / chatStatisticsSupergroup, td_api.tl 11473 /
// 11498). `graphTitles` gives the chart titles in the note's order
// (channel: 12 charts; group: 8 charts).
data::ChatStatistics statisticsFromChatStatistics(
    const Json &stats, const std::vector<std::string> &graphTitles);
// Parse a TDLib `messageStatistics` object (getMessageStatistics,
// td_api.tl:11519).
data::ChatStatistics statisticsFromMessageStatistics(const Json &stats);

// Segment tree over one line's values: range min/max in O(log n) so
// the Y-axis rescales as the footer window moves (statistics.md §4).
// Fresh implementation of the described behaviour; not copied.
class SegmentTree {
public:
    SegmentTree() = default;
    explicit SegmentTree(const std::vector<int64_t> &values);
    // Inclusive range [lo, hi]; returns {min, max}; empty range or
    // empty tree returns {0, 0}.
    std::pair<int64_t, int64_t> rangeMinMax(int lo, int hi) const;

private:
    int n_ = 0;
    std::vector<int64_t> mins_;
    std::vector<int64_t> maxs_;
    void build(int node, int l, int r, const std::vector<int64_t> &v);
    std::pair<int64_t, int64_t> query(int node, int l, int r, int ql,
                                      int qr) const;
};

// ---------------------------------------------------------------- misc
data::StoryAlbum storyAlbumFromTl(const Json &album);
data::JoinRequest joinRequestFromTl(const Json &request,
                                    const data::Session &session);
data::SavedTopic savedTopicFromTl(const Json &topic);

}  // namespace telim::profile
