// Telim — news/ MTProto request builders + transport interface.
//
// Behaviour reference: tdesktop `api/api_news_feed.*`,
// `api/api_news_settings.*`, `api/api_news_interests.*`,
// `api/api_news_hidden_channels.*`, `api/api_feed_events.*`,
// `api/api_read_metrics.*`, `apiwrap.cpp:2102` (moveChannelToNews)
// as documented in ~/workspace/analysis/tdesktop-review/api.md
// §3.12 (behaviour reference only — tdesktop is GPLv3, no code
// copied). Every constructor below is grounded in the TL scheme at
// ~/workspace/telim/tdesktop/Telegram/SourceFiles/mtproto/scheme/api.tl
// (tdesktop dev HEAD 0dd1acb): the constructor id and the exact
// parameter names/types are copied from the scheme lines cited per
// builder. `td_api.tl` v1.8.71 has NO equivalent for any of these
// (verified by grep 9 Dec 2026 — "feed" occurs only inside "line
// feeds"/"feedback", "news" only inside newSticker/newSecretChat/
// newSupergroupChat and similar); that is why these are data, not
// transport.
//
// These builders are DATA, not transport: a builder returns a typed
// request (method name, TL constructor id, parameters as JSON,
// expected result type). Sending is the NewsTransport interface's
// job. The only implementation in this tranche is StubNewsTransport,
// which honestly refuses — the custom-MTProto transport path is the
// open P3 item, never a fake server answer.
//
// Two transport-time resolutions are intentionally left to the
// transport (documented at each site, never silently defaulted):
//   * InputPeer / InputChannel need an access_hash. Builders emit
//     access_hash 0 as an explicit placeholder; the transport MUST
//     resolve the real access hash from the session's channel cache
//     before serialising, and MUST refuse the request if it cannot.
//   * feed.getFeed's `settings` (FeedSourcesSettings) is emitted
//     from NewsSettingsValues by buildGetFeedSettings().

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "json.h"
#include "news/news_model.h"

namespace telim::news {

// One built MTProto request: method name, TL constructor id from
// api.tl, parameters (TL field names, JSON values), and the expected
// result type (TL type name from api.tl).
struct MtProtoRequest {
    std::string method;          // e.g. "feed.getFeed"
    std::string tlConstructor;   // e.g. "feed.getFeed#9be28f71"
    Json params;                 // TL-shaped parameter object
    std::string expectedResult;  // e.g. "feed.FeedMessages"
};

// Transport interface: takes a built request, returns true + the
// result on success, false + a human-readable error otherwise.
// The result is the decoded TL response object (JSON-shaped).
struct NewsTransport {
    virtual ~NewsTransport() = default;
    virtual bool send(const MtProtoRequest &request, Json &outResult,
                      std::string &outError) = 0;
};

// Honest stub: the custom MTProto transport does not exist yet.
// Every send fails with a visible refusal — never a fake answer.
class StubNewsTransport : public NewsTransport {
public:
    bool send(const MtProtoRequest &request, Json &outResult,
              std::string &outError) override;
};

// Convenience: sends through `transport` (null transport = stub
// refusal), returns false + error on failure.
bool newsSend(NewsTransport *transport, const MtProtoRequest &request,
              Json &outResult, std::string &outError);

// ------------------------------------------------------------ primitives
// InputChannel placeholder: {"channel_id": id, "access_hash": 0}.
// The transport MUST fill in the real access hash (see header note).
Json inputChannelJson(int64_t channelId);
// InputPeer (channel) placeholder, same access-hash rule.
Json inputPeerChannelJson(int64_t channelId);
// TL peerChannel.
Json peerChannelJson(int64_t channelId);
// TL feedPosition {date, peer, id}.
Json feedPositionJson(const NewsPosition &pos);
// TL feedSourcesSettings {exclude_archive?, filter_ids?}.
Json feedSourcesSettingsJson(const NewsSettingsValues &values);

// -------------------------------------------------------------- builders
// feed.getFeed#9be28f71 (api.tl:3414):
//   flags:# offset_to_max_read:flags.3?true filter_id:int
//   settings:flags.4?FeedSourcesSettings offset_position:flags.0?
//   FeedPosition add_offset:int limit:int max_position:flags.1?
//   FeedPosition min_position:flags.2?FeedPosition hash:long
//   = feed.FeedMessages
// tdesktop pages the Added feed with filter_id = 0
// (kAddedFeedFilterId) and offset_position = the last seen position.
MtProtoRequest buildGetFeed(int filterId, const NewsPosition *offsetPosition,
                            int addOffset, int limit, int64_t hash = 0,
                            bool offsetToMaxRead = false,
                            const NewsSettingsValues *sources = nullptr);
// feed.getForYou#33b8e5eb (api.tl:3416):
//   flags:# refresh:flags.1?true query:flags.0?string limit:int
//   = feed.ForYouFeed
MtProtoRequest buildGetForYou(int limit, const std::string &query = "",
                              bool refresh = false);
// feed.readFeed#b436c1ff (api.tl:3415):
//   filter_id:int max_position:FeedPosition = Updates
MtProtoRequest buildReadFeed(int filterId, const NewsPosition &maxPosition);
// feed.getSponsoredMessages#87af16d4 (api.tl:3421):
//   flags:# for_you:flags.0?true = messages.SponsoredMessages
MtProtoRequest buildGetSponsoredMessages(bool forYou);
// feed.getInterestCategories#ba7a1dba (api.tl:3417):
//   hash:long = feed.InterestCategories
MtProtoRequest buildGetInterestCategories(int64_t hash = 0);
// feed.setInterestCategories#9f2958dc (api.tl:3418):
//   category_ids:Vector<int> = Bool
MtProtoRequest buildSetInterestCategories(
    const std::vector<int> &categoryIds);
// feed.getSettings#c840bdc7 (api.tl:3422): = FeedSettings
MtProtoRequest buildGetSettings();
// feed.setForYouSettings#de270467 (api.tl:3425):
//   flags:# translate_to_lang:flags.0?string
//   do_not_translate_langs:flags.1?Vector<string> = FeedSettings
// tdesktop sends do_not_translate_langs only when replacing the
// exception list (replaceExceptions).
MtProtoRequest buildSetForYouSettings(const std::string &translateTo,
                                      const std::vector<std::string> &doNotTranslate,
                                      bool replaceExceptions);
// feed.setSelectedTab#fc22dbd8 (api.tl:3423):
//   open_added:Bool = FeedSettings
MtProtoRequest buildSetSelectedTab(bool openAdded);
// feed.setExpandedView#d09bf9b7 (api.tl:3424):
//   expanded_view:Bool = FeedSettings
MtProtoRequest buildSetExpandedView(bool expandedView);
// feed.getHiddenChannels#ed7bf82b (api.tl:3427):
//   flags:# query:flags.0?string offset:string limit:int
//   = feed.HiddenChannels
MtProtoRequest buildGetHiddenChannels(const std::string &query = "",
                                      const std::string &offset = "",
                                      int limit = 100);
// feed.setChannelHidden#1e9646f1 (api.tl:3428):
//   channel:InputChannel hidden:Bool = Bool
// Over the server-side limit the server answers
// HIDDEN_CHANNELS_LIMIT (api_news_hidden_channels.cpp:114).
MtProtoRequest buildSetChannelHidden(int64_t channelId, bool hidden);
// feed.likePost#1b4b627e (api.tl:3419):
//   peer:InputPeer msg_id:int = Bool
MtProtoRequest buildLikePost(int64_t channelId, int64_t msgId);
// feed.dislikePost#4d70175c (api.tl:3420):
//   peer:InputPeer msg_id:int = Bool
MtProtoRequest buildDislikePost(int64_t channelId, int64_t msgId);
// feed.translatePosts#e6d7795e (api.tl:3426):
//   posts:Vector<InputFeedPost> to_lang:string = messages.TranslatedText
// InputFeedPost (api.tl:2479): peer:InputPeer msg_id:int.
MtProtoRequest buildTranslatePosts(
    const std::vector<std::pair<int64_t, int64_t>> &posts,
    const std::string &toLang);
// messages.reportFeedEvents#e4a2d5d0 (api.tl:2977):
//   events:Vector<InputFeedEvent> = Bool
// InputFeedEvent (api.tl:2453): peer:InputPeer msg_id:int
// action:string surface:string flags:# recommendation_id:flags.0?long
// recommendation_rank:flags.1?int recommendation_role:flags.2?string
// kind:flags.3?string duration_ms:flags.4?int event_time:flags.5?int
// random_id:flags.6?long
MtProtoRequest buildReportFeedEvents(const std::vector<FeedEvent> &events);
// messages.reportReadMetrics#4067c5e6 (api.tl:2951):
//   peer:InputPeer metrics:Vector<InputMessageReadMetric> = Bool
// InputMessageReadMetric (api.tl:2210): msg_id:int view_id:long
// time_in_view_ms:int active_time_in_view_ms:int
// height_to_viewport_ratio_permille:int seen_range_ratio_permille:int
// flags:# recommendation_id:flags.0?long recommendation_rank:flags.1?int
// recommendation_role:flags.2?string surface:flags.3?string
// event_time:flags.4?int
// Telim's read-metric entries carry only peer + seconds (the note
// records "how long the user spent reading per peer"); the per-message
// fields are filled with 0 / the peer's latest post by the transport
// when it has that context — see buildReadMetricJson().
struct ReadMetricInput {
    int64_t msgId = 0;
    int64_t viewId = 0;
    int timeInViewMs = 0;
    int activeTimeInViewMs = 0;
};
Json readMetricJson(const ReadMetricInput &m);
MtProtoRequest buildReportReadMetrics(
    int64_t channelId, const std::vector<ReadMetricInput> &metrics);
// messages.getPeerDialogs#e470bcfd (api.tl:2766):
//   peers:Vector<InputDialogPeer> = messages.PeerDialogs
// Used by the read-mark refresh path (api_news_feed.cpp:684).
MtProtoRequest buildGetPeerDialogs(const std::vector<int64_t> &channelIds);
// messages.getDialogFilters#efd48c89 (api.tl:2822):
//   = messages.DialogFilters
// Used by NewsSettings to resolve source folders
// (api_news_settings.cpp:327).
MtProtoRequest buildGetDialogFilters();
// channels.editChannelNews#d704f985 (api.tl:3084):
//   channel:InputChannel news:Bool = Updates
// ApiWrap::moveChannelToNews (apiwrap.cpp:2102) moves a broadcast
// channel the user is in (but did not create) into News. Shares the
// custom-MTProto gap — same transport marking as the feed_* family.
MtProtoRequest buildMoveChannelToNews(int64_t channelId);

}  // namespace telim::news
