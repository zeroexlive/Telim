// Telim — news/ MTProto request builders + stub transport.

#include "news/news_requests.h"

namespace telim::news {

namespace {

// Flag-bit helper: builds the TL `flags` int from (bit, present)
// pairs. The bit numbers come from api.tl (see the header).
int flagsOf(std::initializer_list<std::pair<int, bool>> bits) {
    int flags = 0;
    for (const auto &b : bits)
        if (b.second) flags |= (1 << b.first);
    return flags;
}

Json strArr(const std::vector<std::string> &v) {
    Json a = Json::makeArr();
    for (const auto &s : v) a.push(Json::makeStr(s));
    return a;
}

Json intArr(const std::vector<int> &v) {
    Json a = Json::makeArr();
    for (int x : v) a.push(Json::makeInt(x));
    return a;
}

MtProtoRequest makeReq(const char *method, const char *ctor,
                       Json params, const char *expected) {
    MtProtoRequest r;
    r.method = method;
    r.tlConstructor = ctor;
    r.params = std::move(params);
    r.expectedResult = expected;
    return r;
}

}  // namespace

// ------------------------------------------------------------ transport
bool StubNewsTransport::send(const MtProtoRequest &request, Json &outResult,
                             std::string &outError) {
    (void)outResult;
    outError = "custom MTProto transport not available: " + request.method +
               " has no TDLib equivalent (see src/news/news_requests.h); "
               "the feed_* family needs a custom MTProto transport "
               "before live News can load";
    return false;
}

bool newsSend(NewsTransport *transport, const MtProtoRequest &request,
              Json &outResult, std::string &outError) {
    if (!transport) {
        StubNewsTransport stub;
        return stub.send(request, outResult, outError);
    }
    return transport->send(request, outResult, outError);
}

// ------------------------------------------------------------ primitives
Json inputChannelJson(int64_t channelId) {
    Json j = Json::makeObj();
    j.set("_", Json::makeStr("inputChannel"));
    j.set("channel_id", Json::makeInt(channelId));
    // Placeholder: the transport MUST resolve the real access hash
    // from the session's channel cache (see the header note) and
    // MUST refuse the request if it cannot.
    j.set("access_hash", Json::makeInt(0));
    return j;
}

Json inputPeerChannelJson(int64_t channelId) {
    Json j = Json::makeObj();
    j.set("_", Json::makeStr("inputPeerChannel"));
    j.set("channel_id", Json::makeInt(channelId));
    // Placeholder access hash — same rule as inputChannelJson().
    j.set("access_hash", Json::makeInt(0));
    return j;
}

Json peerChannelJson(int64_t channelId) {
    Json j = Json::makeObj();
    j.set("_", Json::makeStr("peerChannel"));
    j.set("channel_id", Json::makeInt(channelId));
    return j;
}

Json feedPositionJson(const NewsPosition &pos) {
    Json j = Json::makeObj();
    j.set("date", Json::makeInt(pos.date));
    j.set("peer", peerChannelJson(pos.channelId));
    j.set("id", Json::makeInt(pos.id));
    return j;
}

Json feedSourcesSettingsJson(const NewsSettingsValues &values) {
    Json j = Json::makeObj();
    j.set("_", Json::makeStr("feedSourcesSettings"));
    j.set("exclude_archive", Json::makeBool(values.excludeArchive));
    j.set("filter_ids", intArr(values.filterIds));
    return j;
}

// -------------------------------------------------------------- builders
MtProtoRequest buildGetFeed(int filterId, const NewsPosition *offsetPosition,
                            int addOffset, int limit, int64_t hash,
                            bool offsetToMaxRead,
                            const NewsSettingsValues *sources) {
    Json p = Json::makeObj();
    p.set("flags", Json::makeInt(flagsOf({
                       {0, offsetPosition != nullptr},
                       {3, offsetToMaxRead},
                       {4, sources != nullptr},
                   })));
    if (offsetToMaxRead)
        p.set("offset_to_max_read", Json::makeBool(true));
    p.set("filter_id", Json::makeInt(filterId));
    if (sources) p.set("settings", feedSourcesSettingsJson(*sources));
    if (offsetPosition)
        p.set("offset_position", feedPositionJson(*offsetPosition));
    p.set("add_offset", Json::makeInt(addOffset));
    p.set("limit", Json::makeInt(limit));
    p.set("hash", Json::makeInt(hash));
    return makeReq("feed.getFeed", "feed.getFeed#9be28f71", std::move(p),
                   "feed.FeedMessages");
}

MtProtoRequest buildGetForYou(int limit, const std::string &query,
                              bool refresh) {
    Json p = Json::makeObj();
    p.set("flags", Json::makeInt(flagsOf({{0, !query.empty()}, {1, refresh}})));
    if (!query.empty()) p.set("query", Json::makeStr(query));
    if (refresh) p.set("refresh", Json::makeBool(true));
    p.set("limit", Json::makeInt(limit));
    return makeReq("feed.getForYou", "feed.getForYou#33b8e5eb",
                   std::move(p), "feed.ForYouFeed");
}

MtProtoRequest buildReadFeed(int filterId, const NewsPosition &maxPosition) {
    Json p = Json::makeObj();
    p.set("filter_id", Json::makeInt(filterId));
    p.set("max_position", feedPositionJson(maxPosition));
    return makeReq("feed.readFeed", "feed.readFeed#b436c1ff", std::move(p),
                   "Updates");
}

MtProtoRequest buildGetSponsoredMessages(bool forYou) {
    Json p = Json::makeObj();
    p.set("flags", Json::makeInt(flagsOf({{0, forYou}})));
    if (forYou) p.set("for_you", Json::makeBool(true));
    return makeReq("feed.getSponsoredMessages",
                   "feed.getSponsoredMessages#87af16d4", std::move(p),
                   "messages.SponsoredMessages");
}

MtProtoRequest buildGetInterestCategories(int64_t hash) {
    Json p = Json::makeObj();
    p.set("hash", Json::makeInt(hash));
    return makeReq("feed.getInterestCategories",
                   "feed.getInterestCategories#ba7a1dba", std::move(p),
                   "feed.InterestCategories");
}

MtProtoRequest buildSetInterestCategories(
    const std::vector<int> &categoryIds) {
    Json p = Json::makeObj();
    p.set("category_ids", intArr(categoryIds));
    return makeReq("feed.setInterestCategories",
                   "feed.setInterestCategories#9f2958dc", std::move(p),
                   "Bool");
}

MtProtoRequest buildGetSettings() {
    return makeReq("feed.getSettings", "feed.getSettings#c840bdc7",
                   Json::makeObj(), "FeedSettings");
}

MtProtoRequest buildSetForYouSettings(
    const std::string &translateTo,
    const std::vector<std::string> &doNotTranslate, bool replaceExceptions) {
    Json p = Json::makeObj();
    p.set("flags", Json::makeInt(flagsOf({
                       {0, !translateTo.empty()},
                       {1, replaceExceptions},
                   })));
    if (!translateTo.empty())
        p.set("translate_to_lang", Json::makeStr(translateTo));
    if (replaceExceptions)
        p.set("do_not_translate_langs", strArr(doNotTranslate));
    return makeReq("feed.setForYouSettings",
                   "feed.setForYouSettings#de270467", std::move(p),
                   "FeedSettings");
}

MtProtoRequest buildSetSelectedTab(bool openAdded) {
    Json p = Json::makeObj();
    p.set("open_added", Json::makeBool(openAdded));
    return makeReq("feed.setSelectedTab", "feed.setSelectedTab#fc22dbd8",
                   std::move(p), "FeedSettings");
}

MtProtoRequest buildSetExpandedView(bool expandedView) {
    Json p = Json::makeObj();
    p.set("expanded_view", Json::makeBool(expandedView));
    return makeReq("feed.setExpandedView", "feed.setExpandedView#d09bf9b7",
                   std::move(p), "FeedSettings");
}

MtProtoRequest buildGetHiddenChannels(const std::string &query,
                                      const std::string &offset, int limit) {
    Json p = Json::makeObj();
    p.set("flags", Json::makeInt(flagsOf({{0, !query.empty()}})));
    if (!query.empty()) p.set("query", Json::makeStr(query));
    p.set("offset", Json::makeStr(offset));
    p.set("limit", Json::makeInt(limit));
    return makeReq("feed.getHiddenChannels",
                   "feed.getHiddenChannels#ed7bf82b", std::move(p),
                   "feed.HiddenChannels");
}

MtProtoRequest buildSetChannelHidden(int64_t channelId, bool hidden) {
    Json p = Json::makeObj();
    p.set("channel", inputChannelJson(channelId));
    p.set("hidden", Json::makeBool(hidden));
    return makeReq("feed.setChannelHidden",
                   "feed.setChannelHidden#1e9646f1", std::move(p), "Bool");
}

MtProtoRequest buildLikePost(int64_t channelId, int64_t msgId) {
    Json p = Json::makeObj();
    p.set("peer", inputPeerChannelJson(channelId));
    p.set("msg_id", Json::makeInt(msgId));
    return makeReq("feed.likePost", "feed.likePost#1b4b627e", std::move(p),
                   "Bool");
}

MtProtoRequest buildDislikePost(int64_t channelId, int64_t msgId) {
    Json p = Json::makeObj();
    p.set("peer", inputPeerChannelJson(channelId));
    p.set("msg_id", Json::makeInt(msgId));
    return makeReq("feed.dislikePost", "feed.dislikePost#4d70175c",
                   std::move(p), "Bool");
}

MtProtoRequest buildTranslatePosts(
    const std::vector<std::pair<int64_t, int64_t>> &posts,
    const std::string &toLang) {
    Json arr = Json::makeArr();
    for (const auto &post : posts) {
        Json item = Json::makeObj();
        item.set("_", Json::makeStr("inputFeedPost"));
        item.set("peer", inputPeerChannelJson(post.first));
        item.set("msg_id", Json::makeInt(post.second));
        arr.push(std::move(item));
    }
    Json p = Json::makeObj();
    p.set("posts", std::move(arr));
    p.set("to_lang", Json::makeStr(toLang));
    return makeReq("feed.translatePosts", "feed.translatePosts#e6d7795e",
                   std::move(p), "messages.TranslatedText");
}

MtProtoRequest buildReportFeedEvents(const std::vector<FeedEvent> &events) {
    Json arr = Json::makeArr();
    for (const auto &e : events) {
        Json item = Json::makeObj();
        item.set("_", Json::makeStr("inputFeedEvent"));
        item.set("peer", inputPeerChannelJson(e.channelId));
        item.set("msg_id", Json::makeInt(e.postId));
        item.set("action", Json::makeStr(feedEventAction(e.kind)));
        item.set("surface", Json::makeStr(e.surface));
        item.set("flags", Json::makeInt(flagsOf({
                               {5, e.eventTime != 0},
                               {6, e.randomId != 0},
                           })));
        if (e.eventTime != 0)
            item.set("event_time", Json::makeInt(e.eventTime));
        if (e.randomId != 0)
            item.set("random_id", Json::makeInt(e.randomId));
        arr.push(std::move(item));
    }
    Json p = Json::makeObj();
    p.set("events", std::move(arr));
    return makeReq("messages.reportFeedEvents",
                   "messages.reportFeedEvents#e4a2d5d0", std::move(p),
                   "Bool");
}

Json readMetricJson(const ReadMetricInput &m) {
    Json j = Json::makeObj();
    j.set("_", Json::makeStr("inputMessageReadMetric"));
    j.set("msg_id", Json::makeInt(m.msgId));
    j.set("view_id", Json::makeInt(m.viewId));
    j.set("time_in_view_ms", Json::makeInt(m.timeInViewMs));
    j.set("active_time_in_view_ms", Json::makeInt(m.activeTimeInViewMs));
    j.set("height_to_viewport_ratio_permille", Json::makeInt(0));
    j.set("seen_range_ratio_permille", Json::makeInt(0));
    j.set("flags", Json::makeInt(0));
    return j;
}

MtProtoRequest buildReportReadMetrics(
    int64_t channelId, const std::vector<ReadMetricInput> &metrics) {
    Json arr = Json::makeArr();
    for (const auto &m : metrics) arr.push(readMetricJson(m));
    Json p = Json::makeObj();
    p.set("peer", inputPeerChannelJson(channelId));
    p.set("metrics", std::move(arr));
    return makeReq("messages.reportReadMetrics",
                   "messages.reportReadMetrics#4067c5e6", std::move(p),
                   "Bool");
}

MtProtoRequest buildGetPeerDialogs(const std::vector<int64_t> &channelIds) {
    Json arr = Json::makeArr();
    for (int64_t id : channelIds) {
        Json item = Json::makeObj();
        item.set("_", Json::makeStr("inputDialogPeer"));
        item.set("peer", inputPeerChannelJson(id));
        arr.push(std::move(item));
    }
    Json p = Json::makeObj();
    p.set("peers", std::move(arr));
    return makeReq("messages.getPeerDialogs",
                   "messages.getPeerDialogs#e470bcfd", std::move(p),
                   "messages.PeerDialogs");
}

MtProtoRequest buildGetDialogFilters() {
    return makeReq("messages.getDialogFilters",
                   "messages.getDialogFilters#efd48c89", Json::makeObj(),
                   "messages.DialogFilters");
}

MtProtoRequest buildMoveChannelToNews(int64_t channelId) {
    Json p = Json::makeObj();
    p.set("channel", inputChannelJson(channelId));
    p.set("news", Json::makeBool(true));
    return makeReq("channels.editChannelNews",
                   "channels.editChannelNews#d704f985", std::move(p),
                   "Updates");
}

}  // namespace telim::news
