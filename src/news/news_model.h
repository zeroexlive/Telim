// Telim — news/ feed model (News feed track, P3).
//
// Behaviour reference: tdesktop `api/api_news_feed.*`,
// `api/api_news_settings.*`, `api/api_news_interests.*`,
// `api/api_news_hidden_channels.*`, `api/api_feed_events.*`,
// `api/api_read_metrics.*` as documented in
// ~/workspace/analysis/tdesktop-review/api.md §3.12 (behaviour
// reference only — tdesktop is GPLv3, no code copied). Constants
// below are the tdesktop values from those files; the review note's
// §3.12 is the spec. Where the note leaves a value unspecified, the
// choice is Telim's own and is marked TELIM CHOICE.
//
// The data layer has NO transport: requests are built by
// news_requests.h and sent through the NewsTransport interface
// there. Until a custom MTProto transport lands, the stub transport
// honestly refuses — the feed in live mode is empty, never faked.
// In mock mode the feed shows labelled mock items (see
// seedMockNews()).

#pragma once

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

namespace telim::news {

// ---------------------------------------------------------------- constants
// api_news_feed.cpp:29-33.
inline constexpr int kAddedFeedFilterId = 0;
inline constexpr int kReadRetryDelaySec = 5;      // first retry after 5 s
inline constexpr int kReadRetryDelayMaxSec = 600;  // up to 10 min
inline constexpr int kVisitBackgroundTimeoutSec = 300;  // 5 min
// api_news_settings.cpp:22.
inline constexpr int kSettingsRefreshEachSec = 3600;  // refresh at most hourly
// api_feed_events.cpp:24-31, api_read_metrics.h:19,28.
inline constexpr int kFeedEventsSendTimeoutSec = 5;
inline constexpr int kFeedEventsRetryDelaySec = 2;
inline constexpr int kFeedEventsMaxRetryShift = 7;  // 2 s << 7 = 256 s cap
inline constexpr int kFeedEventsMaxPerRequest = 100;
inline constexpr int kFeedEventsMaxAgeSec = 3600;  // events older than 1 h drop
// api_read_metrics.cpp:19.
inline constexpr int kReadMetricsSendTimeoutSec = 5;
// TELIM CHOICE: the review note says settings saves are debounced
// but gives no delay; 1 s groups a burst of toggle clicks into one
// save. A failed save is retried silently after 5 s (also Telim's
// choice — the note only says the retry is silent).
inline constexpr int kSettingsSaveDebounceSec = 1;
inline constexpr int kSettingsSaveRetrySec = 5;
// TELIM CHOICE: read-metric entries older than 1 h are pruned; the
// note records dropAged() but no age.
inline constexpr int kReadMetricsMaxAgeSec = 3600;

// ------------------------------------------------------------------ types
enum class NewsTab { ForYou, Added };

enum class NewsMediaKind { None, Photo, Video, Document, Album };

inline const char *newsTabName(NewsTab tab) {
    return tab == NewsTab::ForYou ? "For You" : "Added";
}

// One feed post. `mock` marks the labelled mock items shown in mock
// mode — never present them as live feed content.
struct NewsPost {
    int64_t id = 0;             // message id within the source channel
    int64_t channelId = 0;      // source channel id
    std::string channelName;    // source channel title
    std::string title;          // post title / first line
    std::string text;           // post body
    NewsMediaKind mediaKind = NewsMediaKind::None;
    int64_t date = 0;           // unix seconds
    bool read = false;
    bool liked = false;
    bool disliked = false;
    bool hidden = false;        // hidden via the hidden-posts card
    bool sponsored = false;     // ad row (labelled as an ad in the UI)
    bool translated = false;    // a translation is currently shown
    std::string translatedText;
    bool mock = false;          // labelled mock item
};

// A position in the feed (TL feedPosition: date + peer + id).
struct NewsPosition {
    int64_t date = 0;
    int64_t channelId = 0;
    int64_t id = 0;
    bool valid() const { return id != 0; }
};

// Strictly-before ordering on positions (by date, then id), as used
// by the read-mark logic (api_news_feed.cpp: NewsFeedBefore).
inline bool newsPositionBefore(const NewsPosition &a, const NewsPosition &b) {
    if (a.date != b.date) return a.date < b.date;
    return a.id < b.id;
}

// ------------------------------------------------------------------- feed
// One tab's paged list. Mirrors Api::NewsFeed: requestNext() pages,
// loading()/full() report state, pages arrive through applyPage().
struct NewsFeed {
    NewsTab tab = NewsTab::ForYou;
    std::vector<NewsPost> posts;
    bool loading_ = false;
    bool full_ = false;
    NewsPosition nextOffset;  // paging cursor; invalid on the first page
    int pagesLoaded = 0;

    bool loading() const { return loading_; }
    bool full() const { return full_; }

    // Starts a page request. False when already loading or full
    // (nothing is sent); true means the caller should now build and
    // send the request (buildGetFeed / buildGetForYou).
    bool requestNext() {
        if (loading_ || full_) return false;
        loading_ = true;
        return true;
    }

    // Folds one received page in. `isFull` is true when the server
    // says there is nothing more (empty page / no next offset).
    void applyPage(std::vector<NewsPost> page, bool isFull,
                   NewsPosition next = NewsPosition{}) {
        loading_ = false;
        for (auto &p : page) posts.push_back(std::move(p));
        nextOffset = next;
        if (isFull) full_ = true;
        pagesLoaded++;
    }

    void failPage() { loading_ = false; }

    void switchTab(NewsTab next) {
        tab = next;
        posts.clear();
        loading_ = false;
        full_ = false;
        nextOffset = NewsPosition{};
        pagesLoaded = 0;
    }

    int unreadCount() const {
        int n = 0;
        for (const auto &p : posts)
            if (!p.read && !p.hidden) n++;
        return n;
    }
};

// -------------------------------------------------------------- read mark
// Mirrors Api::NewsFeed's NewsReadMark (api_news_feed.cpp:494-551):
// marks feed posts read up to a position; pending marks can be
// dropped/revoked (e.g. when the user leaves the tab quickly); a
// visit that stays in the background for 5 min times out. Read marks
// are best-effort: a failed mark is retried, never shown as an error.
struct NewsReadMark {
    NewsPosition mark;      // last server-confirmed read position
    NewsPosition pending;   // pending, not yet sent
    NewsPosition sent;      // in flight (awaiting the server answer)
    int retries = 0;
    int retryDelaySec = 0;  // current backoff step (0 = none yet)
    int64_t nextRetryAt = 0;
    int64_t backgroundSince = 0;  // 0 = in foreground

    // Records a read up to `upTo` (only moves forward).
    void read(const NewsPosition &upTo) {
        if (!pending.valid() || newsPositionBefore(pending, upTo))
            pending = upTo;
    }

    bool hasPending() const { return pending.valid(); }

    // Drops the pending mark (user left the tab quickly).
    bool dropPending() {
        if (!pending.valid()) return false;
        pending = NewsPosition{};
        return true;
    }

    // Revokes the pending mark and rolls an in-flight mark back to
    // unconfirmed (the server answer is no longer awaited).
    bool revokePending() {
        const bool had = pending.valid() || sent.valid();
        pending = NewsPosition{};
        sent = NewsPosition{};
        return had;
    }

    bool sendDue(int64_t now) const {
        return pending.valid() && !sent.valid() && now >= nextRetryAt;
    }

    // Moves the pending mark into flight. Returns the position to
    // send, or nothing when there is nothing to send.
    std::optional<NewsPosition> beginSend() {
        if (!pending.valid() || sent.valid()) return std::nullopt;
        sent = pending;
        pending = NewsPosition{};
        return sent;
    }

    // Server confirmed the sent mark.
    void onSendDone() {
        if (sent.valid()) mark = sent;
        sent = NewsPosition{};
        retries = 0;
        retryDelaySec = 0;
        nextRetryAt = 0;
    }

    // Server (or transport) failed the sent mark: keep it pending
    // and schedule a retry with doubling backoff, 5 s first, 10 min
    // cap (api_news_feed.cpp:647-648).
    void onSendFailed(int64_t now) {
        if (sent.valid()) pending = sent;
        sent = NewsPosition{};
        retries++;
        retryDelaySec = retryDelaySec == 0
            ? kReadRetryDelaySec
            : std::min(retryDelaySec * 2, kReadRetryDelayMaxSec);
        nextRetryAt = now + retryDelaySec;
    }

    void setBackground(int64_t now) {
        if (backgroundSince == 0) backgroundSince = now;
    }
    void setForeground() { backgroundSince = 0; }

    bool backgroundTimedOut(int64_t now) const {
        return backgroundSince != 0 &&
               now - backgroundSince > kVisitBackgroundTimeoutSec;
    }
};

// --------------------------------------------------------------- settings
// The settable content of the feed settings (TL feedSettings:
// exclude_archive, open_added, expanded_view, filter_ids,
// for_you_translate_to_lang, for_you_do_not_translate_langs).
struct NewsSettingsValues {
    bool excludeArchive = false;
    bool openAdded = false;  // selected tab is Added (else For You)
    bool expandedView = false;
    std::vector<int> filterIds;        // source folder filter ids
    std::string translateTo;           // empty = server default
    bool translateEnabled = true;
    std::vector<std::string> doNotTranslate;  // language codes

    bool operator==(const NewsSettingsValues &o) const {
        return excludeArchive == o.excludeArchive &&
               openAdded == o.openAdded && expandedView == o.expandedView &&
               filterIds == o.filterIds && translateTo == o.translateTo &&
               translateEnabled == o.translateEnabled &&
               doNotTranslate == o.doNotTranslate;
    }
    bool operator!=(const NewsSettingsValues &o) const {
        return !(*this == o);
    }

    void addDoNotTranslate(const std::string &lang) {
        for (const auto &l : doNotTranslate)
            if (l == lang) return;
        doNotTranslate.push_back(lang);
    }
    void removeDoNotTranslate(const std::string &lang) {
        for (auto it = doNotTranslate.begin(); it != doNotTranslate.end(); ++it) {
            if (*it == lang) { doNotTranslate.erase(it); return; }
        }
    }
    void addSourceFilter(int filterId) {
        for (int f : filterIds)
            if (f == filterId) return;
        filterIds.push_back(filterId);
    }
    void removeSourceFilter(int filterId) {
        for (auto it = filterIds.begin(); it != filterIds.end(); ++it) {
            if (*it == filterId) { filterIds.erase(it); return; }
        }
    }
    // Drops sources whose folder was deleted (dropDeletedFolders).
    void dropDeletedFolders(const std::vector<int> &liveFilterIds) {
        for (auto it = filterIds.begin(); it != filterIds.end();) {
            bool live = false;
            for (int f : liveFilterIds)
                if (f == *it) { live = true; break; }
            it = live ? std::next(it) : filterIds.erase(it);
        }
    }
};

struct NewsSettings {
    NewsSettingsValues values;
    // Draft tracking (settings.md §2.24: changes are drafts until
    // the screen is left/saved, _baseline / _chosen diffing).
    NewsSettingsValues baseline;

    bool loaded = false;
    // The "Expanded view" toggle is shown only when the server
    // reports the setting (settings.md §2.24); mock mode reports it.
    bool expandedViewSupported = false;
    int64_t lastRefreshAt = 0;
    bool savePending = false;
    int64_t saveDueAt = 0;
    bool saveFailed = false;  // retried silently, never shown

    bool dirty() const { return values != baseline; }
    void commitBaseline() { baseline = values; }

    // Settings refresh at most hourly (kRefreshEach).
    bool needsRefresh(int64_t now) const {
        return !loaded || now - lastRefreshAt >= kSettingsRefreshEachSec;
    }
    void markRefreshed(int64_t now) {
        loaded = true;
        lastRefreshAt = now;
    }

    // Debounced save: a change schedules a save, later changes push
    // the deadline out again.
    void requestSave(int64_t now) {
        savePending = true;
        saveDueAt = now + kSettingsSaveDebounceSec;
    }
    bool saveDue(int64_t now) const {
        return savePending && now >= saveDueAt;
    }
    void onSaveDone() {
        savePending = false;
        saveFailed = false;
        commitBaseline();
    }
    // Failed save is retried silently (never shown as an error).
    void onSaveFailed(int64_t now) {
        saveFailed = true;
        savePending = true;
        saveDueAt = now + kSettingsSaveRetrySec;
    }
};

// -------------------------------------------------------------- interests
// Mirrors Api::NewsInterests (api_news_interests.cpp): interest
// categories, save, quit-prevent while a save is in flight, failed
// save shows an error toast. TL feedInterestCategory: id, title,
// optional emoji / emoji_document_id.
struct InterestCategory {
    int id = 0;
    std::string title;
    std::string emoji;  // optional
    bool selected = false;
};

struct NewsInterests {
    std::vector<InterestCategory> categories;
    bool loaded = false;
    bool loadFailed = false;  // error text shown, pills hidden
    bool saving = false;
    bool saveFailed = false;  // error toast on save failure

    // Holds quit while a save is in flight (isQuitPrevent).
    bool isQuitPrevent() const { return saving; }

    bool beginSave() {
        if (saving) return false;
        saving = true;
        saveFailed = false;
        return true;
    }
    void endSave(bool ok) {
        saving = false;
        saveFailed = !ok;
    }

    void toggle(int id) {
        for (auto &c : categories)
            if (c.id == id) { c.selected = !c.selected; return; }
    }
    std::vector<int> selectedIds() const {
        std::vector<int> out;
        for (const auto &c : categories)
            if (c.selected) out.push_back(c.id);
        return out;
    }
    void applyServer(const std::vector<InterestCategory> &cats,
                     const std::vector<int> &selected) {
        categories = cats;
        for (auto &c : categories) {
            c.selected = false;
            for (int s : selected)
                if (s == c.id) { c.selected = true; break; }
        }
        loaded = true;
        loadFailed = false;
    }
};

// --------------------------------------------------------- hidden channels
// Mirrors api_news_hidden_channels.cpp: lists channels hidden from
// the feed (feed_GetHiddenChannels) and hides/unhides one
// (feed_SetChannelHidden). Hiding has a server-side limit — over it
// the server answers HIDDEN_CHANNELS_LIMIT and the UI shows a toast.
// The numeric limit is server-side and not exposed to the client, so
// Telim records the refusal (limitHit) instead of inventing a number.
struct HiddenChannel {
    int64_t channelId = 0;
    std::string name;
    int64_t hiddenAt = 0;
};

struct NewsHiddenChannels {
    std::vector<HiddenChannel> channels;
    int64_t serverTotalCount = 0;  // `count` from feed.hiddenChannels
    std::string nextOffset;        // paging cursor from the server
    bool limitHit = false;         // server refused with HIDDEN_CHANNELS_LIMIT

    bool contains(int64_t channelId) const {
        for (const auto &c : channels)
            if (c.channelId == channelId) return true;
        return false;
    }
    // Local hide. Returns false when the server-side limit was hit
    // (caller shows the limit toast) or the channel is already hidden.
    bool hide(int64_t channelId, const std::string &name, int64_t now) {
        if (limitHit || contains(channelId)) return false;
        channels.push_back(HiddenChannel{channelId, name, now});
        return true;
    }
    bool unhide(int64_t channelId) {
        for (auto it = channels.begin(); it != channels.end(); ++it) {
            if (it->channelId == channelId) {
                channels.erase(it);
                return true;
            }
        }
        return false;
    }
    // The server refused a hide with HIDDEN_CHANNELS_LIMIT.
    void noteLimitError() { limitHit = true; }
    // A successful list refresh clears a stale limit flag: the limit
    // is re-evaluated by the server on the next hide.
    void applyServerList(std::vector<HiddenChannel> list,
                         int64_t totalCount, std::string offset) {
        channels = std::move(list);
        serverTotalCount = totalCount;
        nextOffset = std::move(offset);
        limitHit = false;
    }
};

// ------------------------------------------------------------ feed events
// Mirrors Api::FeedEvents (api_feed_events.cpp): batched
// like/dislike/report of feed posts. Events are sent batched after
// 5 s, retried after 2 s (doubling, shift capped at 7), duplicate
// events are suppressed, events older than 1 h are dropped, a
// refused event (server rejects the rating) is dropped, not retried
// forever. Events are held at most kMaxHold.
enum class FeedEventKind { View, Like, Dislike, Report };

struct FeedEvent {
    FeedEventKind kind = FeedEventKind::View;
    int64_t channelId = 0;
    int64_t postId = 0;
    std::string reason;      // report reason, empty otherwise
    std::string surface;     // TELIM CHOICE: "feed" / "for_you";
                             // the review note does not enumerate
                             // the surface strings.
    int64_t eventTime = 0;   // unix seconds
    int64_t randomId = 0;    // dedupe id
};

// TL action strings for InputFeedEvent (api_feed_events.cpp sends
// "like_post"; the view/report strings are Telim's choice — the note
// does not enumerate them).
inline const char *feedEventAction(FeedEventKind kind) {
    switch (kind) {
        case FeedEventKind::Like: return "like_post";
        case FeedEventKind::Dislike: return "dislike_post";
        case FeedEventKind::Report: return "report_post";
        case FeedEventKind::View: return "view_post";
    }
    return "view_post";
}

struct NewsFeedEvents {
    std::vector<FeedEvent> pending;
    int sending = 0;  // events currently in flight (prefix of pending)
    int retries = 0;
    int64_t nextSendAt = 0;

    // Adds an event; duplicate events (same post + kind) are
    // suppressed. Returns false when suppressed.
    bool add(const FeedEvent &e) {
        for (const auto &p : pending)
            if (p.channelId == e.channelId && p.postId == e.postId &&
                p.kind == e.kind)
                return false;
        pending.push_back(e);
        return true;
    }

    bool dueToSend(int64_t now) const {
        return sending == 0 && !pending.empty() && now >= nextSendAt;
    }

    int batchSize() const {
        return std::min<int>(static_cast<int>(pending.size()) - sending,
                             kFeedEventsMaxPerRequest);
    }

    // Marks the next batch as in flight.
    void beginSend() { sending = batchSize(); }

    // The batch was accepted: drop it.
    void onSendDone() {
        if (sending > 0)
            pending.erase(pending.begin(), pending.begin() + sending);
        sending = 0;
        retries = 0;
    }

    // The batch failed: retry after 2 s, doubling, shift capped at 7.
    void onSendFailed(int64_t now) {
        sending = 0;
        const int shift = std::min(retries++, kFeedEventsMaxRetryShift);
        nextSendAt = now + (kFeedEventsRetryDelaySec << shift);
    }

    // The server refused (e.g. rejected the rating): drop the
    // refused event, do not retry it forever.
    void onRefused(int64_t channelId, int64_t postId) {
        for (auto it = pending.begin(); it != pending.end();) {
            if (it->channelId == channelId && it->postId == postId)
                it = pending.erase(it);
            else
                ++it;
        }
        if (sending > static_cast<int>(pending.size())) sending = 0;
    }

    // Drops events older than 1 h (not the ones in flight).
    // Returns how many were dropped.
    int prune(int64_t now) {
        const int64_t oldest = now - kFeedEventsMaxAgeSec;
        int dropped = 0;
        for (auto it = pending.begin() + sending; it != pending.end();) {
            if (it->eventTime <= oldest) {
                it = pending.erase(it);
                dropped++;
            } else {
                ++it;
            }
        }
        return dropped;
    }
};

// ------------------------------------------------------------ read metrics
// Mirrors Api::ReadMetrics (api_read_metrics.cpp): batched read-time
// metrics per peer, reported via messages_ReportReadMetrics after
// 5 s; aged metrics are pruned; isQuitPrevent holds quit until the
// pending batch is flushed. Metrics are anonymous aggregates.
struct NewsReadMetrics {
    struct Entry {
        int64_t peerId = 0;
        int64_t seconds = 0;
        int64_t at = 0;  // unix seconds, for ageing
    };
    std::vector<Entry> pending;

    bool isQuitPrevent() const { return !pending.empty(); }

    void add(int64_t peerId, int64_t seconds, int64_t now) {
        for (auto &e : pending) {
            if (e.peerId == peerId) {
                e.seconds += seconds;
                e.at = now;
                return;
            }
        }
        pending.push_back(Entry{peerId, seconds, now});
    }

    // Takes the pending batch for sending (the caller sends it via
    // the transport and drops it on success; on flood it goes back).
    std::vector<Entry> takeBatch() {
        std::vector<Entry> out = pending;
        pending.clear();
        return out;
    }

    int prune(int64_t now) {
        const int64_t oldest = now - kReadMetricsMaxAgeSec;
        int dropped = 0;
        for (auto it = pending.begin(); it != pending.end();) {
            if (it->at <= oldest) {
                it = pending.erase(it);
                dropped++;
            } else {
                ++it;
            }
        }
        return dropped;
    }
};

// ------------------------------------------------------------- availability
// Mirrors the reference gate Api::NewsAvailable(session) used by the
// main menu (window_main_menu.cpp:770): the News entry is shown only
// when the feed is available. Rule in this build: true in mock mode,
// false-pending-transport in live mode (no custom MTProto transport
// exists yet, so a live feed would have no data source).
enum class NewsMode { Mock, Live };

inline bool newsAvailable(NewsMode mode, bool transportReady) {
    if (mode == NewsMode::Mock) return true;
    return transportReady;
}

// --------------------------------------------------------------- controller
// Owns one News section's data. The UI (src/ui/news.cpp) renders
// this; main.cpp owns the single instance and the transport.
struct NewsController {
    NewsFeed forYou;   // For You tab
    NewsFeed added;    // Added tab
    NewsReadMark readMark;
    NewsSettings settings;
    NewsInterests interests;
    NewsHiddenChannels hidden;
    NewsFeedEvents events;
    NewsReadMetrics metrics;
    NewsTab selectedTab = NewsTab::ForYou;
    bool sectionOpen = false;
    bool settingsOpen = false;    // News settings screen
    bool interestsOpen = false;   // first-run/onboarding picker
    bool sourcesOpen = false;     // sources manager
    bool hiddenListOpen = false;  // hidden channels screen

    NewsFeed &currentFeed() {
        return selectedTab == NewsTab::ForYou ? forYou : added;
    }
    const NewsFeed &currentFeed() const {
        return selectedTab == NewsTab::ForYou ? forYou : added;
    }

    void switchTab(NewsTab tab) {
        // Each tab owns its own NewsFeed, so switching tabs only
        // changes which feed is shown — loaded pages are kept.
        selectedTab = tab;
    }

    // Quit prevention: interests save in flight, or read metrics
    // pending a flush (api.md §4).
    bool isQuitPrevent() const {
        return interests.isQuitPrevent() || metrics.isQuitPrevent();
    }
};

// Seeds labelled mock content (mock mode only). Every post carries
// mock=true and the UI renders a "MOCK" badge — mock items are never
// presented as live feed content.
void seedMockNews(NewsController &news);

}  // namespace telim::news
