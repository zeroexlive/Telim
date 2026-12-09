// Telim — news/ UI (News feed track, P3).
//
// Behaviour reference: tdesktop `dialogs/dialogs_news_section.*`,
// `dialogs/dialogs_news_list.*`, `dialogs/dialogs_news_ad.*`,
// `dialogs/dialogs_news_hidden_card.*`, `dialogs/dialogs_news_interests.*`,
// `dialogs/dialogs_news_sources.*`, `dialogs/dialogs_news_translate.*`,
// `ui/dialogs_news_row.*` and `settings/sections/settings_news.*`,
// `settings_news_hidden_channels.*` as documented in
// ~/workspace/analysis/tdesktop-review/dialogs.md §2.12/§3.12 and
// settings.md §2.24 (behaviour reference only — tdesktop is GPLv3,
// no code copied).
//
// Structure (dialogs.md §2.12): News is NOT part of the chat list —
// it is a separate section (own window, `Window::SeparateType::News`)
// opened from the main menu item "News" via
// `SessionController::openNews`. The section has two feed tabs,
// For You and Added, a top bar with settings, rows that render news
// posts with source, translation, interests settings, a hidden-posts
// card, ads as inline rows and a sources manager. The feed is gated
// by `Api::NewsAvailable` (see newsAvailable() in news_model.h).
// News settings are reached from the feed's settings entry — NOT
// from Main settings (settings.md §2.24, §7).
//
// UNVERIFIED (dialogs.md §3.12): the per-row menu/button inventory
// inside `ui/dialogs_news_row.cpp` (1,958 lines) was NOT enumerated
// in the review note. This UI builds only the row actions the notes
// DO name — open the post, hide it via the hidden card, translate
// it — and marks the rest UNVERIFIED rather than inventing it.
//
// Mock mode: the feed shows labelled mock items (seedMockNews),
// each row carrying a "MOCK" badge. Sponsored rows are labelled as
// ads. Live mode with no transport shows an honest empty state, not
// fake feed content.

#pragma once

#include <cstdint>
#include <string>

#include <cui/cui.h>

#include "news/news_model.h"
#include "news/news_requests.h"

namespace telim::newsui {

// Per-section view state (what the user is looking at right now).
// The data lives in telim::news::NewsController; this is only view.
struct NewsUiState {
    bool sectionOpen = false;
    bool postOpen = false;      // a single post is open (detail view)
    int64_t openChannelId = 0;  // the open post's source channel
    int64_t openPostId = 0;     // the open post's message id
    bool hiddenCardExpanded = false;
    std::string toast;          // last toast text (shown + cleared)
    bool toastIsError = false;
    bool toastShown = false;    // the current toast was already queued
    char translateToBuf[16] = "en";   // settings "Translate to" input
    char addLangBuf[16] = "";         // do-not-translate add input
    char addSourceBuf[16] = "";       // sources manager add input
    char hiddenQueryBuf[64] = "";     // hidden channels search input
};

// Opens the News section (mirrors SessionController::openNews).
// The coordinator calls this from the main menu "News" entry and
// from the TELIM_DEBUG_NEWS trigger (see applyNewsDebugTrigger).
// Does nothing when the feed is not available (newsAvailable()).
void openNewsSection(telim::news::NewsController &news, NewsUiState &ui,
                     bool mockMode, bool transportReady);
void closeNewsSection(telim::news::NewsController &news, NewsUiState &ui);

// The News section itself (tabs, top bar, feed list, hidden card).
// Returns false when the section was closed. Drawn only while
// sectionOpen; the coordinator owns the single NewsController.
bool drawNewsSection(cui_ctx *ui, telim::news::NewsController &news,
                     NewsUiState &state, bool mock);

// News settings screen (settings.md §2.24), reached from the feed's
// settings entry — NOT from Main settings. Returns false when closed.
bool drawNewsSettings(cui_ctx *ui, telim::news::NewsController &news,
                      NewsUiState &state, bool mock);

// Interests configuration (first-run/onboarding picker). Quitting
// mid-save is blocked, not lost: while a save is in flight the
// dialog cannot be closed (NewsInterests::isQuitPrevent).
bool drawNewsInterests(cui_ctx *ui, telim::news::NewsController &news,
                       NewsUiState &state, bool mock);

// Sources manager (added sources list with add/remove).
bool drawNewsSources(cui_ctx *ui, telim::news::NewsController &news,
                     NewsUiState &state, bool mock);

// Hidden channels screen (list with unhide actions).
bool drawNewsHiddenChannels(cui_ctx *ui, telim::news::NewsController &news,
                            NewsUiState &state, bool mock);

// Runtime pump: drives the debounced settings save, the interests
// save, the batched feed events, the read-metrics flush and the
// read-mark send/retry. The coordinator calls it regularly (once a
// second is enough — all deadlines are second-granular). In mock
// mode sends are acked locally; in live mode they go through the
// transport (the stub refuses, which schedules the documented
// silent retries — never a user-visible error, except the interests
// save failure toast and the hidden-channel limit toast).
void tickNews(telim::news::NewsController &news, NewsUiState &state,
              telim::news::NewsTransport *transport, int64_t now, bool mock);

// ---------------------------------------------------------------- debug
// TELIM_DEBUG_NEWS trigger (follows the existing TELIM_DEBUG_*
// pattern in main.cpp): TELIM_DEBUG_NEWS=1 (or =for-you / =added)
// seeds mock News and opens the section; =settings opens the News
// settings screen; =interests opens the onboarding interests picker.
// The coordinator calls applyNewsDebugTrigger() from main() after
// the mock session is seeded; newsDebugEnvSet() reports whether the
// variable is set at all.
bool newsDebugEnvSet();
void applyNewsDebugTrigger(telim::news::NewsController &news,
                           NewsUiState &state);

}  // namespace telim::newsui
