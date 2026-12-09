// Telim — export/ data export tool (features tranche).
//
// Behaviour reference: tdesktop `export/` as documented in
// ~/workspace/analysis/tdesktop-review/export.md (behaviour
// reference only — tdesktop is GPLv3, no code copied). The note's
// §5 is the spec; every TDLib function named here was re-verified
// by grep against td_api.tl v1.8.71:
//
//   * getChatHistory chat_id from_message_id offset limit only_local
//     = Messages (td_api.tl:13368); getChatMessageByDate
//     (td_api.tl:13514); getContacts (td_api.tl:16318);
//     getActiveSessions (td_api.tl:16976); downloadFile
//     (td_api.tl:15754); getStory (td_api.tl:15449).
//   * There is NO initTakeoutSession / finishTakeoutSession (and no
//     "takeout" function at all) in td_api.tl 1.8.71 — grep for
//     "takeout" returns nothing. The takeout session, its server
//     delay (TAKEOUT_INIT_DELAY_*) and the "notify all devices"
//     security flow therefore have NO TDLib equivalent (export.md
//     §5). Product decision needed before building takeout: this
//     tranche builds the history-read export only and marks takeout
//     explicitly as pending that decision (TODO(P3) in code and an
//     honest note in the UI) — never a fake takeout, never a fake
//     delay. Plain history reads have no delay and no device
//     notification; that is a deliberate, documented behaviour
//     difference from Desktop.
//   * The cloud-password step is commented out in tdesktop v7.5.1
//     (export.md §4) and is NOT re-implemented.
//
// Data is fetched through TdClient::send directly (request helpers
// below) — ApiWrap and the managers are NOT modified for this
// tranche. Live loading cannot be verified here: this VM's egress
// gateway intercepts direct TCP to Telegram, so the tool is built
// and tested against mock data; do not claim live verification.
//
// Output compatibility (export.md §4): JSON writes one result.json
// with the same top-level keys in the same order (about,
// personal_information, profile_pictures, stories, profile_music,
// contacts, frequent_contacts, other_data, sessions, web_sessions,
// chats, left_chats); HTML writes export_results.html at the root,
// one messages.html per chat under chats/, media under per-type
// subfolders (photos/, stories/, music/).

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <cui/cui.h>

#include "data/model.h"
#include "json.h"
#include "tdlib_client.h"

namespace telim::exporter {

// ---------------------------------------------------------------- options
enum class ExportFormat { Html, Json, Both };
enum class ExportScope { Full, SingleChat, SingleTopic };

struct ExportOptions {
    // Account data (full export only — export.md §2.3.1). The
    // "Account information" checkbox toggles PersonalInfo + Userpics
    // together.
    bool personalInfo = true;
    bool userpics = true;
    bool contacts = true;
    bool stories = true;
    bool profileMusic = true;
    // Chat types (export.md §2.3.2).
    bool personalChats = true;
    bool botChats = false;
    bool privateGroups = true;
    bool privateChannels = false;
    bool publicGroups = false;
    bool publicChannels = false;
    // "Only my messages" per group/channel kind. For public groups
    // and public channels this is FORCED on and disabled (export.md
    // §2.3.2) — public groups/channels export only the user's own
    // messages, always. onlyMyPublicGroups/onlyMyPublicChannels must
    // stay true; enforcePublicOnlyMy() restores that invariant.
    bool onlyMyPersonal = false;
    bool onlyMyBot = false;
    bool onlyMyPrivateGroups = false;
    bool onlyMyPrivateChannels = false;
    bool onlyMyPublicGroups = true;
    bool onlyMyPublicChannels = true;
    // Media types (export.md §2.3.3). The media block is shown only
    // while at least one chat type (or profile music) is selected.
    bool mediaPhotos = true;
    bool mediaVideos = true;
    bool mediaVoice = false;
    bool mediaVideoNotes = false;
    bool mediaStickers = false;
    bool mediaGifs = false;
    bool mediaFiles = false;
    // Size limit (export.md §2.3.4): pseudo-discrete slider, 1 MB –
    // 4000 MB, default 8 MB.
    int sizeLimitMb = 8;
    int sizeLimitIndex = 7;  // sizeLimitMbByIndex(7) == 8
    // "Other" (full export only — export.md §2.3.5).
    bool sessions = false;
    bool otherData = false;
    ExportFormat format = ExportFormat::Html;
    // "" = the account's default download folder (a "Telegram
    // Desktop" subfolder is forced inside it — export.md §4).
    std::string path;
    // Single-chat / single-topic date limits (export.md §2.3.7):
    // unix seconds, 0 = no limit. Defaults are "the oldest message"
    // -> "present".
    int64_t fromDate = 0;
    int64_t tillDate = 0;
    int64_t singleChatId = 0;
    std::string singleChatTitle;
    int64_t topicRootId = 0;
    std::string topicTitle;
};

// Defaults when nothing is stored (export.md §2.3): PersonalInfo,
// Userpics, Contacts, Stories, ProfileMusic, PersonalChats,
// PrivateGroups selected; full (not only-my) for PersonalChats and
// BotChats.
ExportOptions defaultExportOptions();
// Restore the public-groups/channels forced-only-my invariant.
void enforcePublicOnlyMy(ExportOptions &options);
// Size-limit slider mapping (export.md §2.3.4). Index 0 -> 1 MB,
// index 99 -> 4000 MB. NOTE (UNVERIFIED): the note's step list
// (1-10 by 1, 12-30 by 2, 35-100 by 5, 110-300 by 10, 320-500 by
// 20, 550-1000 by 50, 1100-2000 by 100, 2200-4000 by 200) yields 94
// distinct values, not the 100 steps the note claims for the slider;
// indices past the last distinct value clamp to 4000 MB. The mapping
// below implements the note's ranges exactly; the 100-step count
// itself could not be reconciled from the note alone.
int sizeLimitMbByIndex(int index);
int sizeLimitIndexByMb(int mb);
// True when at least one option is selected (the Export button is
// hidden — not greyed — when nothing is selected, export.md §3 #27).
bool anyExportSelected(const ExportOptions &options);
bool exportButtonVisible(const ExportOptions &options, ExportScope scope);
// The media block is shown only while at least one chat type (or
// profile music) is selected (export.md §2.3.3).
bool mediaBlockVisible(const ExportOptions &options);
// Date-range rule (export.md §2.3.7): from < till, enforced by
// shifting the other end by 10 minutes (600 s) when inverted.
// Returns true when it changed anything.
bool enforceExportRange(int64_t &fromDate, int64_t &tillDate);
bool messageInExportRange(int64_t date, int64_t fromDate, int64_t tillDate);

// ---------------------------------------------------------------- data
struct ExportMessage {
    int64_t id = 0;
    int64_t date = 0;  // unix seconds
    int64_t senderId = 0;
    std::string senderName;
    std::string text;
    std::string forwardedFrom;  // "" when not forwarded
    int64_t replyToId = 0;
    bool mine = false;
    std::string mediaKind;  // "photo"|"video"|"voice"|"videoNote"|
                            // "sticker"|"gif"|"file"|""
    std::string mediaPath;  // relative path inside the export folder
    int64_t mediaSize = 0;  // bytes, 0 = unknown
};

struct ExportChat {
    int64_t id = 0;
    std::string name;
    std::string type;  // "personal"|"bot"|"group"|"channel"|"saved"
    std::vector<ExportMessage> messages;
};

// One message's inclusion decision: date range, only-my filtering
// (per-message sender filtering happens on the Telim side — TDLib
// returns whole histories, export.md §5), media-type selection and
// the size limit (a download filter, not a server flag).
bool messageIncluded(const ExportMessage &message,
                     const ExportOptions &options,
                     const std::string &chatType, bool isPublic);

// Everything the writers need. `about` is the result.json "about"
// text; the remaining free-text fields are written verbatim.
struct ExportData {
    std::string about;
    std::string personalInformation;  // JSON object text, "" = omit
    std::vector<std::string> profilePictures;  // relative paths
    std::vector<std::string> stories;  // relative paths
    std::vector<std::string> profileMusic;  // relative paths
    std::vector<std::string> contacts;  // "Name — phone" lines
    std::vector<std::string> frequentContacts;
    std::string otherData;
    std::vector<std::string> sessions;  // "device — date" lines
    std::vector<std::string> webSessions;
    std::vector<ExportChat> chats;
    std::vector<ExportChat> leftChats;
};

// Escaping helpers (pure, unit-tested). exportJsonString returns the
// fully quoted JSON string literal; exportHtmlEscape returns text
// safe to embed in HTML body content.
std::string exportJsonString(const std::string &s);
std::string exportHtmlEscape(const std::string &s);
// File-name sanitiser for the per-chat HTML subfolders.
std::string sanitizeExportFileName(const std::string &name);

// ---------------------------------------------------------------- writers
// Write result.json at `path` (export.md §4: top-level keys in write
// order: about, personal_information, profile_pictures, stories,
// profile_music, contacts, frequent_contacts, other_data, sessions,
// web_sessions, chats, left_chats). Returns false + `error` on
// failure.
bool writeExportJson(const std::string &path, const ExportData &data,
                     std::string &error);
// Write the HTML tree under `dir`: export_results.html at the root,
// one chats/<name>/messages.html per chat. Media files themselves
// are linked by relative path (photos/, stories/, music/); this
// writer does not download them. Returns false + `error` on failure.
bool writeExportHtml(const std::string &dir, const ExportData &data,
                     std::string &error);
// Base folder for the run: the chosen path, or the default download
// folder with a "Telegram Desktop" subfolder forced inside it
// (export.md §4, forceSubPath).
std::string exportOutputDir(const ExportOptions &options,
                            const std::string &defaultDownloadDir);

// ---------------------------------------------------------------- run state
// Processing steps, in order (export.md §4). PasswordCheck is NOT a
// step: the password check is commented out in v7.5.1.
enum class ExportStep {
    Initializing,
    DialogsList,
    PersonalInfo,
    Userpics,
    Stories,
    ProfileMusic,
    Contacts,
    Sessions,
    OtherData,
    Dialogs,  // per chat
    Topic,  // single-topic mode only
    Finished,
    Cancelled,
    Error,
};
const char *exportStepLabel(ExportStep step);

struct ExportRunState {
    ExportStep step = ExportStep::Initializing;
    bool running = false;
    int doneChats = 0;
    int totalChats = 0;
    std::string currentChat;  // chat name being exported now
    int64_t currentChatDone = 0;
    int64_t currentChatTotal = 0;
    std::string currentFile;  // file currently downloading, "" = none
    int64_t fileDoneBytes = 0;
    int64_t fileTotalBytes = 0;
    int64_t fileDownloadStartedAt = 0;  // unix seconds; the "Skip this
                                        // file" link appears 5 s after
                                        // a file download starts
    bool skipRequested = false;
    int64_t totalFiles = 0;
    int64_t totalBytes = 0;
    std::string error;
    // Overall progress 0..1 across the step list + per-chat progress.
    float progress() const;
    bool skipFileVisible(int64_t now) const;
};
// Advance to the next processing step (Dialogs -> Finished when the
// last chat is done). Returns false when already terminal.
bool advanceExportStep(ExportRunState &run);
// Stop/cancel: the run is cancelled fast; partial output stays on
// disk (no cleanup in the stop path, export.md §4).
void cancelExportRun(ExportRunState &run);
// The "Skip this file" link (export.md §2.4/§3 #29).
void skipExportFile(ExportRunState &run);

// ---------------------------------------------------------------- requests
// getChatHistory (td_api.tl:13368). Returns the @extra id.
int64_t requestChatHistory(TdClient &td, int64_t chatId,
                           int64_t fromMessageId, int32_t offset,
                           int32_t limit, bool onlyLocal = false);
// getContacts (td_api.tl:16318). Returns the @extra id.
int64_t requestExportContacts(TdClient &td);
// getActiveSessions (td_api.tl:16976). Returns the @extra id.
int64_t requestExportSessions(TdClient &td);
// getChatMessageByDate (td_api.tl:13514) — used to resolve the
// from/till date limits to message ids. Returns the @extra id.
int64_t requestChatMessageByDate(TdClient &td, int64_t chatId, int32_t date);

// ---------------------------------------------------------------- dates
// Parse "YYYY-MM-DD" into unix seconds (local midnight). False on
// bad input. The calendar box's range is 2013-08-01 .. today
// (export.md §2.3.7: "Telegram was launched in August 2013").
bool parseExportDate(const std::string &text, int64_t &out);
bool exportDateInRange(int64_t date);  // 2013-08-01 .. today

// ---------------------------------------------------------------- state + UI
struct ExportState {
    ExportOptions options = defaultExportOptions();
    ExportScope scope = ExportScope::Full;
    ExportRunState run;
    bool showProgress = false;
    bool confirmStop = false;  // stop-confirmation dialog is open
    char pathBuf[512] = "";
    char fromBuf[32] = "";
    char tillBuf[32] = "";
    std::string lastError;
    std::string lastOutputPath;
    bool open = false;  // panel window (dialog)
};

// Fill the state with mock chats/messages so the parent can wire
// headless screenshots (mock mode, no network).
void seedMockExport(ExportState &state);

// Draw the export panel: settings screen (account / chat / media /
// size-limit / other / location+format, or the single-chat variant
// with format + From:/to: limits) and, once started, the progress
// screen (rows, skip-file link, Stop / Show my data). `mock` = mock
// data (no live requests).
//
// TODO(P3): takeout has no TDLib equivalent — product decision
// needed before building it. The panel shows an honest note to that
// effect and never offers a takeout session.
void drawExportPanel(cui_ctx *ui, ExportState &state,
                     data::Session &session, TdClient &td, bool mock);

}  // namespace telim::exporter
