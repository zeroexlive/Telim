// Telim — news/ UI implementation.

#include "ui/news.h"

#include <cstdlib>
#include <ctime>

namespace telim::newsui {

namespace {

using telim::news::FeedEvent;
using telim::news::NewsController;
using telim::news::NewsFeed;
using telim::news::NewsMediaKind;
using telim::news::NewsPost;
using telim::news::NewsTab;

void note(cui_ctx *ui, const char *text) { cui_muted(ui, text); }

bool smallButton(cui_ctx *ui, const char *label) {
    cui_button_opts o{};
    o.size = CUI_SIZE_SM;
    return cui_button_ex(ui, label, &o);
}

bool primaryButton(cui_ctx *ui, const char *label) {
    cui_button_opts o{};
    o.variant = CUI_BUTTON_PRIMARY;
    return cui_button_ex(ui, label, &o);
}

void setToast(NewsUiState &state, const std::string &text, bool isError) {
    state.toast = text;
    state.toastIsError = isError;
    state.toastShown = false;
}

void showToast(cui_ctx *ui, NewsUiState &state) {
    if (state.toast.empty() || state.toastShown) return;
    cui_toast_opts to{};
    to.tone = state.toastIsError ? CUI_TONE_DANGER : CUI_TONE_SUCCESS;
    (void)cui_toast_ex(ui, state.toast.c_str(), &to);
    state.toastShown = true;
}

const char *mediaKindLabel(NewsMediaKind kind) {
    switch (kind) {
        case NewsMediaKind::Photo: return "Photo";
        case NewsMediaKind::Video: return "Video";
        case NewsMediaKind::Document: return "Document";
        case NewsMediaKind::Album: return "Album";
        case NewsMediaKind::None: return nullptr;
    }
    return nullptr;
}

// Short relative date label ("5m ago", "2h ago", "3d ago").
std::string dateLabel(int64_t date, int64_t now) {
    if (date <= 0) return "";
    const int64_t age = now - date;
    if (age < 60) return "just now";
    if (age < 3600) return std::to_string(age / 60) + "m ago";
    if (age < 86400) return std::to_string(age / 3600) + "h ago";
    return std::to_string(age / 86400) + "d ago";
}

int64_t nowUnix() { return static_cast<int64_t>(std::time(nullptr)); }

// Mock paging: one extra mock page, then the feed is full. The mock
// feed never pretends to have live pages behind it.
void mockAppendPage(NewsFeed &feed) {
    const int64_t now = nowUnix();
    NewsPost p;
    p.mock = true;
    p.channelId = -1002;
    p.channelName = "Tech Daily (mock)";
    p.title = "Mock page 2 item";
    p.text = "A second mock page, appended by the Load more button. "
             "After this page the mock feed reports full.";
    p.mediaKind = NewsMediaKind::None;
    p.date = now - 20000;
    p.id = 1000 + feed.pagesLoaded;
    feed.applyPage({p}, true);
}

// One feed row. The actions built here are exactly the ones the
// review notes name (dialogs.md §3.12): open the post, hide it via
// the hidden card, translate it. UNVERIFIED: the per-row menu/button
// inventory inside ui/dialogs_news_row.cpp was NOT enumerated in the
// review note — no further row controls are invented here.
void drawPostRow(cui_ctx *ui, NewsController &news, NewsUiState &state,
                 const NewsPost &post, bool mock) {
    const int64_t now = nowUnix();
    if (post.sponsored) {
        cui_muted(ui, "Sponsored · Ad");
    }
    cui_box row{};
    row.dir = CUI_ROW;
    row.width = CUI_FILL;
    row.gap = 8;
    row.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &row);
    cui_box col{};
    col.width = CUI_FILL;
    col.gap = 2;
    cui_column_begin(ui, &col);
    std::string head = post.channelName;
    const std::string when = dateLabel(post.date, now);
    if (!when.empty()) head += " · " + when;
    if (post.mock) head += " · MOCK";
    cui_label(ui, head.c_str());
    if (!post.title.empty()) cui_text_ex(ui, post.title.c_str(), nullptr);
    if (!post.text.empty()) cui_muted(ui, post.text.c_str());
    if (const char *kind = mediaKindLabel(post.mediaKind)) {
        std::string m = "[";
        m += kind;
        m += "]";
        cui_muted(ui, m.c_str());
    }
    if (post.translated && !post.translatedText.empty())
        cui_muted(ui, post.translatedText.c_str());
    cui_box_end(ui);
    cui_box_end(ui);

    cui_box actions{};
    actions.dir = CUI_ROW;
    actions.width = CUI_FILL;
    actions.gap = 8;
    cui_row_begin(ui, &actions);
    if (smallButton(ui, "Open")) {
        state.postOpen = true;
        state.openChannelId = post.channelId;
        state.openPostId = post.id;
        // Opening a post counts as reading up to it.
        news.readMark.read(
            telim::news::NewsPosition{post.date, post.channelId, post.id});
        news.events.add(FeedEvent{telim::news::FeedEventKind::View,
                                  post.channelId, post.id, "", "feed", now,
                                  post.id});
    }
    if (smallButton(ui, "Hide")) {
        // Hide the post: it moves to the hidden-posts card.
        for (auto &p : news.currentFeed().posts) {
            if (p.id == post.id && p.channelId == post.channelId)
                p.hidden = true;
        }
        setToast(state, "Post hidden — see the hidden-posts card below.",
                 false);
    }
    if (smallButton(ui, post.translated ? "Show original" : "Translate")) {
        for (auto &p : news.currentFeed().posts) {
            if (p.id == post.id && p.channelId == post.channelId) {
                if (p.translated) {
                    p.translated = false;
                } else if (mock) {
                    // Mock translation: labelled, local only.
                    p.translated = true;
                    p.translatedText =
                        "[MOCK translation to " +
                        news.settings.values.translateTo + "] " + p.text;
                } else {
                    setToast(state,
                             "Translation needs the custom MTProto "
                             "transport (feed.translatePosts).",
                             true);
                }
            }
        }
    }
    cui_box_end(ui);
    cui_separator(ui);
}

void drawPostDetail(cui_ctx *ui, NewsController &news, NewsUiState &state,
                    bool mock) {
    if (!state.postOpen) return;
    const NewsPost *found = nullptr;
    for (const auto &p : news.currentFeed().posts) {
        if (p.id == state.openPostId && p.channelId == state.openChannelId)
            found = &p;
    }
    bool open = true;
    cui_dialog_opts dopts{};
    dopts.width = 520;
    if (!cui_dialog_begin(ui, "Post", &open, &dopts)) return;
    if (!open) {
        state.postOpen = false;
        cui_dialog_end(ui);
        return;
    }
    if (!found) {
        note(ui, "This post is no longer in the feed.");
    } else {
        std::string head = found->channelName;
        if (found->mock) head += " · MOCK";
        cui_label(ui, head.c_str());
        if (!found->title.empty())
            cui_heading(ui, found->title.c_str(), 3);
        if (!found->text.empty()) cui_text_ex(ui, found->text.c_str(), nullptr);
        if (found->sponsored) note(ui, "Sponsored · Ad");
        if (!mock) {
            note(ui, "Live post actions (reactions, comments, sharing) "
                     "need the custom MTProto transport.");
        }
        cui_box actions{};
        actions.dir = CUI_ROW;
        actions.width = CUI_FILL;
        actions.gap = 8;
        cui_row_begin(ui, &actions);
        if (smallButton(ui, found->liked ? "Liked" : "Like")) {
            for (auto &p : news.currentFeed().posts) {
                if (p.id == found->id && p.channelId == found->channelId) {
                    p.liked = !p.liked;
                    if (p.liked) p.disliked = false;
                }
            }
            news.events.add(
                FeedEvent{telim::news::FeedEventKind::Like, found->channelId,
                          found->id, "", "feed", nowUnix(), found->id});
        }
        if (smallButton(ui, found->disliked ? "Disliked" : "Dislike")) {
            for (auto &p : news.currentFeed().posts) {
                if (p.id == found->id && p.channelId == found->channelId) {
                    p.disliked = !p.disliked;
                    if (p.disliked) p.liked = false;
                }
            }
            news.events.add(
                FeedEvent{telim::news::FeedEventKind::Dislike,
                          found->channelId, found->id, "", "feed", nowUnix(),
                          found->id});
        }
        if (smallButton(ui, "Report")) {
            news.events.add(
                FeedEvent{telim::news::FeedEventKind::Report,
                          found->channelId, found->id, "spam", "feed",
                          nowUnix(), found->id});
            setToast(state, "Report queued — it is sent batched, like "
                            "other feed events.",
                     false);
        }
        cui_box_end(ui);
    }
    cui_dialog_end(ui);
}

void drawHiddenCard(cui_ctx *ui, NewsController &news, NewsUiState &state) {
    int hiddenCount = 0;
    for (const auto &p : news.currentFeed().posts)
        if (p.hidden) hiddenCount++;
    cui_box row{};
    row.dir = CUI_ROW;
    row.width = CUI_FILL;
    row.gap = 8;
    row.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &row);
    std::string label = "Hidden posts (" + std::to_string(hiddenCount) + ")";
    cui_label(ui, label.c_str());
    if (smallButton(ui, state.hiddenCardExpanded ? "Hide" : "Show"))
        state.hiddenCardExpanded = !state.hiddenCardExpanded;
    cui_box_end(ui);
    if (!state.hiddenCardExpanded) return;
    if (hiddenCount == 0) {
        note(ui, "No hidden posts in this tab.");
        return;
    }
    for (auto &p : news.currentFeed().posts) {
        if (!p.hidden) continue;
        cui_box hrow{};
        hrow.dir = CUI_ROW;
        hrow.width = CUI_FILL;
        hrow.gap = 8;
        hrow.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &hrow);
        cui_muted(ui, p.title.empty() ? p.channelName.c_str()
                                      : p.title.c_str());
        if (smallButton(ui, "Unhide")) p.hidden = false;
        cui_box_end(ui);
    }
}

}  // namespace

// ------------------------------------------------------------------ open
void openNewsSection(NewsController &news, NewsUiState &ui, bool mockMode,
                     bool transportReady) {
    (void)ui;
    if (!telim::news::newsAvailable(
            mockMode ? telim::news::NewsMode::Mock
                     : telim::news::NewsMode::Live,
            transportReady))
        return;
    news.sectionOpen = true;
}

void closeNewsSection(NewsController &news, NewsUiState &ui) {
    (void)ui;
    news.sectionOpen = false;
    news.settingsOpen = false;
    news.interestsOpen = false;
    news.sourcesOpen = false;
    news.hiddenListOpen = false;
}

// --------------------------------------------------------------- section
bool drawNewsSection(cui_ctx *ui, NewsController &news, NewsUiState &state,
                     bool mock) {
    if (!news.sectionOpen) return false;
    bool open = true;
    cui_dialog_opts dopts{};
    dopts.width = 600;
    if (!cui_dialog_begin(ui, "News", &open, &dopts)) {
        news.sectionOpen = false;
        return false;
    }
    if (!open) {
        news.sectionOpen = false;
        cui_dialog_end(ui);
        return false;
    }

    showToast(ui, state);

    // Top bar: tabs + settings entry (dialogs.md §2.12).
    const char *const tabItems[] = {"For You", "Added"};
    int tabIndex = news.selectedTab == NewsTab::ForYou ? 0 : 1;
    if (cui_tabs_ex(ui, "news-tabs", tabItems, 2, &tabIndex, nullptr)) {
        news.switchTab(tabIndex == 0 ? NewsTab::ForYou : NewsTab::Added);
    }
    cui_box top{};
    top.dir = CUI_ROW;
    top.width = CUI_FILL;
    top.gap = 8;
    cui_row_begin(ui, &top);
    if (smallButton(ui, "Settings")) news.settingsOpen = true;
    if (smallButton(ui, "Interests")) news.interestsOpen = true;
    if (smallButton(ui, "Sources")) news.sourcesOpen = true;
    if (smallButton(ui, "Hidden channels")) news.hiddenListOpen = true;
    cui_box_end(ui);

    if (mock) {
        note(ui, "Mock feed — labelled mock items, not live Telegram "
                 "content. Live News needs the custom MTProto transport.");
    } else {
        note(ui, "Live News is not available in this build: the feed_* "
                 "methods have no TDLib equivalent and the custom "
                 "MTProto transport has not landed yet.");
    }

    NewsFeed &feed = news.currentFeed();
    cui_scroll_opts sco{};
    cui_scroll_begin(ui, &sco);
    if (feed.posts.empty() && !feed.loading()) {
        if (mock) {
            note(ui, "No mock posts in this tab.");
        } else {
            note(ui, "The feed is empty.");
        }
    }
    for (const auto &post : feed.posts) {
        if (post.hidden) continue;
        drawPostRow(ui, news, state, post, mock);
    }
    // Paging on scroll: a Load more row at the end (the scroll
    // container has no end-reached signal in CUI, so the button is
    // the explicit paging control; requestNext() enforces the
    // loading()/full() state machine).
    if (!feed.full()) {
        if (feed.loading()) {
            note(ui, "Loading…");
        } else if (smallButton(ui, "Load more")) {
            if (feed.requestNext()) {
                if (mock) {
                    mockAppendPage(feed);
                } else {
                    // Live: the coordinator builds feed.getFeed /
                    // feed.getForYou from the request builders and
                    // sends it; on failure feed.failPage() restores
                    // the state. Nothing is faked here.
                    feed.failPage();
                    setToast(state,
                             "Paging needs the custom MTProto transport.",
                             true);
                }
            }
        }
    } else {
        note(ui, "End of feed.");
    }
    cui_scroll_end(ui);

    cui_separator(ui);
    drawHiddenCard(ui, news, state);

    // Unread count + read-mark state (best-effort, never an error).
    std::string status = std::to_string(feed.unreadCount()) + " unread";
    if (news.readMark.hasPending()) status += " · marking read…";
    cui_muted(ui, status.c_str());

    drawPostDetail(ui, news, state, mock);
    cui_dialog_end(ui);
    return true;
}

// -------------------------------------------------------------- settings
bool drawNewsSettings(cui_ctx *ui, NewsController &news, NewsUiState &state,
                      bool mock) {
    if (!news.settingsOpen) return false;
    bool open = true;
    cui_dialog_opts dopts{};
    dopts.width = 560;
    if (!cui_dialog_begin(ui, "News settings", &open, &dopts)) {
        news.settingsOpen = false;
        return false;
    }
    if (!open) {
        // Leaving the screen saves the draft (settings.md §2.24:
        // changes are drafts until the screen is left/saved).
        if (news.settings.dirty())
            news.settings.requestSave(nowUnix());
        news.settingsOpen = false;
        cui_dialog_end(ui);
        return false;
    }

    showToast(ui, state);
    auto &values = news.settings.values;

    if (!news.settings.loaded) {
        note(ui, "Loading…");
        if (mock) {
            news.settings.markRefreshed(nowUnix());
            news.settings.expandedViewSupported = true;
        }
    }

    cui_heading(ui, "For You", 3);
    if (cui_checkbox_ex(ui, "Translate posts", &values.translateEnabled,
                        nullptr))
        news.settings.requestSave(nowUnix());
    if (values.translateEnabled) {
        cui_input_opts io{};
        (void)cui_input_ex(ui, "news-translate-to", state.translateToBuf,
                           sizeof state.translateToBuf, &io);
        cui_muted(ui, "Translate to (language code, e.g. en, fa, de)");
        if (std::string(state.translateToBuf) != values.translateTo) {
            values.translateTo = state.translateToBuf;
            news.settings.requestSave(nowUnix());
        }
        cui_label(ui, "Don't translate:");
        for (const auto &lang : values.doNotTranslate) {
            cui_box lrow{};
            lrow.dir = CUI_ROW;
            lrow.width = CUI_FILL;
            lrow.gap = 8;
            lrow.align = CUI_ALIGN_CENTER;
            cui_row_begin(ui, &lrow);
            cui_muted(ui, lang.c_str());
            if (smallButton(ui, "Remove")) {
                values.removeDoNotTranslate(lang);
                news.settings.requestSave(nowUnix());
            }
            cui_box_end(ui);
        }
        cui_input_opts ao{};
        (void)cui_input_ex(ui, "news-add-lang", state.addLangBuf,
                           sizeof state.addLangBuf, &ao);
        if (smallButton(ui, "Add language")) {
            if (state.addLangBuf[0] != '\0') {
                values.addDoNotTranslate(state.addLangBuf);
                state.addLangBuf[0] = '\0';
                news.settings.requestSave(nowUnix());
            }
        }
    }

    cui_separator(ui);
    cui_heading(ui, "Sources", 3);
    {
        std::string src = std::to_string(values.filterIds.size()) +
                          " source folder(s) added";
        cui_muted(ui, src.c_str());
    }
    if (smallButton(ui, "Manage sources")) news.sourcesOpen = true;

    cui_separator(ui);
    cui_heading(ui, "Feed", 3);
    const char *const tabItems[] = {"For You", "Added"};
    int tabIndex = values.openAdded ? 1 : 0;
    if (cui_tabs_ex(ui, "news-settings-tab", tabItems, 2, &tabIndex,
                    nullptr)) {
        values.openAdded = tabIndex == 1;
        news.settings.requestSave(nowUnix());
    }
    // Expanded view is shown only when the server reports the setting.
    if (news.settings.expandedViewSupported) {
        if (cui_checkbox_ex(ui, "Expanded view", &values.expandedView,
                            nullptr))
            news.settings.requestSave(nowUnix());
    }

    cui_separator(ui);
    {
        std::string hc = "Hidden channels (" +
                         std::to_string(news.hidden.channels.size()) + ")";
        if (smallButton(ui, hc.c_str())) news.hiddenListOpen = true;
    }

    cui_separator(ui);
    cui_box actions{};
    actions.dir = CUI_ROW;
    actions.width = CUI_FILL;
    actions.gap = 8;
    cui_row_begin(ui, &actions);
    if (primaryButton(ui, "Save")) {
        news.settings.requestSave(nowUnix());
        if (mock) news.settings.onSaveDone();
        news.settingsOpen = false;
    }
    if (smallButton(ui, "Cancel")) {
        values = news.settings.baseline;  // restore the pre-edit draft
        news.settingsOpen = false;
    }
    cui_box_end(ui);
    if (news.settings.saveFailed)
        note(ui, "The last save failed; it will be retried silently.");
    (void)mock;
    cui_dialog_end(ui);
    return true;
}

// ------------------------------------------------------------- interests
bool drawNewsInterests(cui_ctx *ui, NewsController &news, NewsUiState &state,
                       bool mock) {
    if (!news.interestsOpen) return false;
    bool open = true;
    cui_dialog_opts dopts{};
    dopts.width = 520;
    if (!cui_dialog_begin(ui, "Interests", &open, &dopts)) {
        news.interestsOpen = false;
        return false;
    }
    // Quitting mid-save is blocked, not lost: while a save is in
    // flight the dialog cannot be closed.
    if (news.interests.isQuitPrevent()) open = true;
    if (!open) {
        news.interestsOpen = false;
        cui_dialog_end(ui);
        return false;
    }

    showToast(ui, state);
    note(ui, "Pick what you want to see in For You. This is the "
             "first-run/onboarding picker.");
    if (!news.interests.loaded) {
        note(ui, "Loading…");
        if (mock && news.interests.categories.empty()) {
            // Mock load: the seeded categories are already in place;
            // an empty mock list means nothing was seeded.
            note(ui, "No interest categories were loaded.");
        }
    }
    if (news.interests.loadFailed)
        note(ui, "Could not load interests — the list is hidden until "
                 "it loads.");

    for (auto &cat : news.interests.categories) {
        bool sel = cat.selected;
        std::string label = cat.title;
        if (!cat.emoji.empty()) {
            label += " ";
            label += cat.emoji;
        }
        if (cui_checkbox_ex(ui, label.c_str(), &sel, nullptr))
            cat.selected = sel;
    }

    if (news.interests.saving) {
        note(ui, "Saving… (closing is blocked until the save finishes)");
    } else if (primaryButton(ui, "Save interests")) {
        if (news.interests.beginSave()) {
            // The send itself happens in tickNews(); in mock mode the
            // tick acks immediately.
            if (mock) news.interests.endSave(true);
        }
    }
    if (news.interests.saveFailed)
        note(ui, "Could not save interests — please try again.");
    cui_dialog_end(ui);
    return true;
}

// --------------------------------------------------------------- sources
bool drawNewsSources(cui_ctx *ui, NewsController &news, NewsUiState &state,
                     bool mock) {
    if (!news.sourcesOpen) return false;
    bool open = true;
    cui_dialog_opts dopts{};
    dopts.width = 520;
    if (!cui_dialog_begin(ui, "Sources", &open, &dopts)) {
        news.sourcesOpen = false;
        return false;
    }
    if (!open) {
        news.sourcesOpen = false;
        cui_dialog_end(ui);
        return false;
    }
    showToast(ui, state);
    note(ui, "Channels and folders added as feed sources.");
    auto &values = news.settings.values;
    if (values.filterIds.empty()) {
        note(ui, "No sources added yet.");
    }
    for (int id : values.filterIds) {
        cui_box srow{};
        srow.dir = CUI_ROW;
        srow.width = CUI_FILL;
        srow.gap = 8;
        srow.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &srow);
        std::string label = "Source folder " + std::to_string(id);
        if (mock) label += " (mock)";
        cui_muted(ui, label.c_str());
        if (smallButton(ui, "Remove")) {
            values.removeSourceFilter(id);
            news.settings.requestSave(nowUnix());
        }
        cui_box_end(ui);
    }
    cui_input_opts io{};
    (void)cui_input_ex(ui, "news-add-source", state.addSourceBuf,
                       sizeof state.addSourceBuf, &io);
    if (smallButton(ui, "Add source")) {
        if (state.addSourceBuf[0] != '\0') {
            const int id = std::atoi(state.addSourceBuf);
            if (id > 0) {
                values.addSourceFilter(id);
                news.settings.requestSave(nowUnix());
            }
            state.addSourceBuf[0] = '\0';
        }
    }
    (void)mock;
    cui_dialog_end(ui);
    return true;
}

// -------------------------------------------------------- hidden channels
bool drawNewsHiddenChannels(cui_ctx *ui, NewsController &news,
                            NewsUiState &state, bool mock) {
    if (!news.hiddenListOpen) return false;
    bool open = true;
    cui_dialog_opts dopts{};
    dopts.width = 520;
    if (!cui_dialog_begin(ui, "Hidden channels", &open, &dopts)) {
        news.hiddenListOpen = false;
        return false;
    }
    if (!open) {
        news.hiddenListOpen = false;
        cui_dialog_end(ui);
        return false;
    }
    showToast(ui, state);
    if (news.hidden.limitHit)
        note(ui, "Hidden-channel limit reached (server limit).");
    if (news.hidden.channels.empty()) {
        note(ui, "No hidden channels.");
    }
    for (const auto &ch : news.hidden.channels) {
        cui_box hrow{};
        hrow.dir = CUI_ROW;
        hrow.width = CUI_FILL;
        hrow.gap = 8;
        hrow.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &hrow);
        std::string label = ch.name;
        if (mock) label += " (mock)";
        cui_muted(ui, label.c_str());
        if (smallButton(ui, "Unhide")) {
            // Optimistic local unhide (like the other toggles in the
            // codebase); the next list refresh reconciles it.
            news.hidden.unhide(ch.channelId);
            if (!mock) {
                telim::Json out;
                std::string err;
                (void)telim::news::newsSend(
                    nullptr,
                    telim::news::buildSetChannelHidden(ch.channelId, false),
                    out, err);
                // Live unhide goes through the transport; the stub
                // refuses, and the next feed_GetHiddenChannels
                // refresh restores the server truth.
            }
        }
        cui_box_end(ui);
    }
    cui_dialog_end(ui);
    return true;
}

// ------------------------------------------------------------------ tick
void tickNews(NewsController &news, NewsUiState &state,
              telim::news::NewsTransport *transport, int64_t now, bool mock) {
    using namespace telim::news;
    // --- settings: debounced save, retried silently on failure.
    if (news.settings.saveDue(now)) {
        if (mock) {
            news.settings.onSaveDone();
        } else {
            Json out;
            std::string err;
            bool ok = newsSend(transport,
                               buildSetForYouSettings(
                                   news.settings.values.translateTo,
                                   news.settings.values.doNotTranslate, true),
                               out, err);
            if (ok)
                ok = newsSend(transport,
                              buildSetSelectedTab(
                                  news.settings.values.openAdded),
                              out, err);
            if (ok)
                ok = newsSend(transport,
                              buildSetExpandedView(
                                  news.settings.values.expandedView),
                              out, err);
            if (ok)
                news.settings.onSaveDone();
            else
                news.settings.onSaveFailed(now);
        }
    }

    // --- interests save (quit-prevent while in flight).
    if (news.interests.saving) {
        if (mock) {
            news.interests.endSave(true);
        } else {
            Json out;
            std::string err;
            const bool ok = newsSend(
                transport,
                buildSetInterestCategories(news.interests.selectedIds()), out,
                err);
            news.interests.endSave(ok);
            if (!ok)
                setToast(state, "Could not save interests — please try "
                                "again.",
                         true);
        }
    }

    // --- read mark: best-effort, retried with backoff, never an error.
    if (news.readMark.sendDue(now)) {
        const auto toSend = news.readMark.beginSend();
        if (toSend) {
            if (mock) {
                news.readMark.onSendDone();
            } else {
                Json out;
                std::string err;
                const bool ok =
                    newsSend(transport,
                             buildReadFeed(kAddedFeedFilterId, *toSend), out,
                             err);
                if (ok)
                    news.readMark.onSendDone();
                else
                    news.readMark.onSendFailed(now);
            }
        }
    }

    // --- feed events: batched send, 5 s timeout, 2 s retry.
    news.events.prune(now);
    if (news.events.dueToSend(now)) {
        news.events.beginSend();
        const int count = news.events.sending;
        std::vector<FeedEvent> batch(
            news.events.pending.begin(),
            news.events.pending.begin() + count);
        if (mock) {
            news.events.onSendDone();
        } else {
            Json out;
            std::string err;
            const bool ok = newsSend(transport, buildReportFeedEvents(batch),
                                     out, err);
            if (ok)
                news.events.onSendDone();
            else
                news.events.onSendFailed(now);
        }
    }

    // --- read metrics: flush (quit-prevent until flushed).
    if (!news.metrics.pending.empty()) {
        if (mock) {
            (void)news.metrics.takeBatch();
        } else {
            // One request per peer; on failure the batch goes back
            // (a read is sent at most once per flush attempt — the
            // flood path re-queues ahead of newer entries).
            auto batch = news.metrics.takeBatch();
            bool allOk = true;
            size_t failedAt = batch.size();
            for (size_t i = 0; i < batch.size(); i++) {
                Json out;
                std::string err;
                ReadMetricInput m;
                m.timeInViewMs =
                    static_cast<int>(batch[i].seconds * 1000);
                m.activeTimeInViewMs = m.timeInViewMs;
                const bool ok = newsSend(
                    transport,
                    buildReportReadMetrics(batch[i].peerId, {m}), out, err);
                if (!ok) {
                    allOk = false;
                    failedAt = i;
                    break;
                }
            }
            if (!allOk) {
                for (size_t i = failedAt; i < batch.size(); i++)
                    news.metrics.add(batch[i].peerId, batch[i].seconds, now);
            }
        }
    }
}

// ------------------------------------------------------------------ debug
bool newsDebugEnvSet() {
    return std::getenv("TELIM_DEBUG_NEWS") != nullptr;
}

void applyNewsDebugTrigger(NewsController &news, NewsUiState &state) {
    const char *env = std::getenv("TELIM_DEBUG_NEWS");
    if (!env) return;
    telim::news::seedMockNews(news);
    const std::string value = env;
    news.sectionOpen = true;
    if (value == "settings") {
        news.settingsOpen = true;
    } else if (value == "interests") {
        news.interestsOpen = true;
    } else if (value == "added") {
        news.switchTab(NewsTab::Added);
    }
    // "1" / "for-you" / anything else: plain feed on For You.
    (void)state;
}

}  // namespace telim::newsui
