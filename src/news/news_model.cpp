// Telim — news/ feed model implementation (mock seeding only; the
// state machines live inline in news_model.h).

#include "news/news_model.h"

namespace telim::news {

namespace {

// Fixed mock clock so mock dates are stable across runs.
inline constexpr int64_t kMockNow = 1796000000;  // 2026-12-09-ish

NewsPost mockPost(int64_t id, int64_t channelId, const char *channel,
                  const char *title, const char *text, NewsMediaKind kind,
                  int64_t ageSec, bool sponsored = false) {
    NewsPost p;
    p.id = id;
    p.channelId = channelId;
    p.channelName = channel;
    p.title = title;
    p.text = text;
    p.mediaKind = kind;
    p.date = kMockNow - ageSec;
    p.sponsored = sponsored;
    p.mock = true;  // labelled mock item, never live feed content
    return p;
}

}  // namespace

void seedMockNews(NewsController &news) {
    news.forYou.tab = NewsTab::ForYou;
    news.forYou.posts = {
        mockPost(101, -1001, "Telegram News (mock)",
                 "Telim News feed — mock item 1",
                 "This is a labelled mock post for the For You tab. "
                 "Live feed content needs the custom MTProto transport.",
                 NewsMediaKind::Photo, 3600),
        mockPost(102, -1002, "Tech Daily (mock)",
                 "Mock post with video",
                 "A second mock item, this one with a video attachment, "
                 "to exercise the media-kind row rendering.",
                 NewsMediaKind::Video, 7200),
        mockPost(103, -1003, "Sponsored (mock)",
                 "Sponsored mock row",
                 "Sponsored rows are labelled as ads and never mixed "
                 "into the unread count.",
                 NewsMediaKind::None, 10800, true),
        mockPost(104, -1001, "Telegram News (mock)",
                 "Mock post with a document",
                 "A third mock item carrying a document attachment.",
                 NewsMediaKind::Document, 14400),
    };
    news.forYou.full_ = false;
    news.forYou.pagesLoaded = 1;

    news.added.tab = NewsTab::Added;
    news.added.posts = {
        mockPost(201, -1004, "Added Source (mock)",
                 "Added-tab mock item",
                 "Posts from channels the user added as sources appear "
                 "here, in the Added tab.",
                 NewsMediaKind::None, 5400),
    };
    news.added.pagesLoaded = 1;

    // Note: mock categories carry no emoji — the CUI font lacks
    // colour-emoji glyphs (known wart from the Features tranche),
    // so an emoji here would render blank in screenshots.
    news.interests.applyServer(
        {
            {1, "Technology", "", true},
            {2, "Science", "", false},
            {3, "Sports", "", true},
            {4, "Culture", "", false},
            {5, "Business", "", false},
        },
        {1, 3});

    news.settings.values.translateTo = "en";
    news.settings.values.translateEnabled = true;
    news.settings.values.doNotTranslate = {"fa"};
    news.settings.values.filterIds = {1, 2};
    news.settings.values.openAdded = false;
    news.settings.values.expandedView = false;
    news.settings.commitBaseline();
    news.settings.markRefreshed(kMockNow);
    news.settings.expandedViewSupported = true;  // mock server reports it

    news.hidden.applyServerList(
        {{-1005, "Hidden Channel (mock)", kMockNow - 86400}}, 1, "");
}

}  // namespace telim::news
