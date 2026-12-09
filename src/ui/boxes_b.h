// Telim — Boxes B tranche: ringtones, account/self-destruction TTL,
// username, translate, URL auth.
//
// Behaviour reference: tdesktop `boxes/` as documented in
// ~/workspace/analysis/tdesktop-review/boxes-part-r-z.md §3 (ringtones),
// §5 (self-destruction), §15 (translate), §17 (URL auth), §18
// (username) — own words; tdesktop is GPLv3, no code copied. TDLib
// names verified by grep against td_api.tl v1.8.71 before use:
//   * getSavedNotificationSounds / addSavedNotificationSound /
//     removeSavedNotificationSound / getSavedNotificationSound
//     :15393-15404 (the review's "no ringtone management API" claim
//     was wrong); sound choice applies via setScopeNotificationSettings
//     (sound_id -1 = default, 0 = disabled, :2964) or
//     setChatNotificationSettings (use_default_sound, :2946-2947).
//   * getAccountTtl / setAccountTtl :17681/:17678, deleteAccount
//     :17687; setInactiveSessionTtl :16999 (Sessions object carries
//     inactive_session_ttl_days, :10304); confirmSession :16985.
//   * checkChatUsername :13129, setUsername :16651,
//     setSupergroupUsername :17015, checkBotUsername :16869.
//   * translateMessageText :13699, translateText :13685 (tone "",
//     "formal", "neutral", "casual").
//   * getLoginUrlInfo :14642 (loginUrlInfoOpen /
//     loginUrlInfoRequestConfirmation, :4651/:4658), getLoginUrl
//     :14650, getExternalLinkInfo :14959, sharePhoneNumber :16386.
//     The match-codes anti-phishing step has NO TDLib surface —
//     the box says so instead of showing invented codes.
//
// This module never calls ApiWrap or TDLib itself for live data: the
// pure helpers build values / state, the draw functions return
// actions, and main.cpp executes them (same split as completion.h).
// Nothing here invents server data: live results arrive only through
// the response routers below; mock mode uses seeded rows and clearly
// labelled mock results.

#pragma once

#include <cui/cui.h>

#include <cstdint>
#include <string>
#include <vector>

#include "api/managers.h"
#include "apiwrap/api_wrap.h"
#include "json.h"

namespace telim::boxesb {

// ---------------------------------------------------------------- ringtones
// One row in the ringtones box: the built-ins are indices 0 (Default)
// and 1 (No sound) in the radio group; custom rows follow.
struct RingtoneRow {
    int64_t id = 0;
    std::string name;
    int32_t duration = 0;  // seconds
    bool mock = false;     // seeded mock row, not a server sound
};

struct RingtonesState {
    bool open = false;
    // 0 = default scope (all chats of this type); otherwise a chat id
    // whose per-chat settings the choice applies to.
    int64_t chatId = 0;
    // Scope object @type for the default scope, e.g.
    // "notificationSettingsScopePrivateChats".
    std::string scopeType = "notificationSettingsScopePrivateChats";
    std::vector<RingtoneRow> sounds;  // custom sounds only
    int selected = 0;  // radio index: 0 Default, 1 No sound, 2+ sounds[i-2]
    bool loaded = false;
    int64_t pendingExtra = 0;
    float volume = 80.0f;  // preview volume 0..100
    std::string status;    // error / info line ("" = none)
    bool deleteArmed = false;  // delete-confirm step for the selection
    // Live upload / delete requests (issued by main.cpp, which owns
    // the ApiWrap handle — same split as completion.h).
    char uploadPath[512] = "";
    bool uploadPending = false;
    int64_t uploadExtra = 0;   // @extra of the in-flight upload
    int64_t deletePendingId = 0;  // id main.cpp should remove (0 = none)
};

// Pure: the sound id the selection means for a scope settings object:
// -1 = app default, 0 = no sound, else the saved sound's id. The
// settings objects themselves are built by
// api::buildScopeSoundSettings / api::buildChatSoundSettings
// (managers.h — pure request builders, same home as
// buildSetProfilePhotoRequest).
int64_t ringtonesSelectedSoundId(const RingtonesState &state);
// Issue getSavedNotificationSounds through ApiWrap and record the
// @extra in the state. Returns the @extra (0 when already in flight).
int64_t requestRingtones(ApiWrap &api, RingtonesState &state);
// Route one TDLib frame into the state. Consumes the
// notificationSounds response whose @extra matches pendingExtra
// (fills sounds, loaded=true) and the matching `error` frame (status
// line, loaded=true so the box still renders). Returns true when
// consumed.
bool applyRingtonesResponse(RingtonesState &state, const Json &frame);
// Mock seeding (mock mode only): three labelled MOCK rows.
void seedMockRingtones(RingtonesState &state);
// Draw the box. Returns 1 on Save (main.cpp applies the choice via
// setScopeNotificationSettings / setChatNotificationSettings),
// -1 on cancel, 0 while open. In mock mode Save only updates the
// local state (nothing is sent anywhere).
int drawRingtonesBox(cui_ctx *ui, RingtonesState &state, bool mock);

// ------------------------------------------------------- self-destruction
// The two dialogs in one class (boxes-part-r-z.md §5): account TTL
// ("Delete my account if away for…") and sessions TTL ("Terminate
// old sessions after…").
enum class SelfDestructKind { Account = 0, Sessions };

struct SelfDestructState {
    bool open = false;
    SelfDestructKind kind = SelfDestructKind::Account;
    bool loading = true;      // current value not arrived yet
    int currentDays = -1;     // server value (-1 = unknown)
    int selected = 0;         // index into selfDestructOptions(kind)
    std::string status;       // error / info line
    // "Delete account now" flow (Account kind only): 0 = idle,
    // 1 = password confirm shown, 2 = confirmed (main.cpp deletes).
    int deleteStep = 0;
    char deletePassword[128] = "";
    std::string deleteError;
};

// Pure: the offered periods in days (tdesktop: account 30/90/180/
// 365/548/720; sessions 7/30/90/180/365).
std::vector<int> selfDestructOptions(SelfDestructKind kind);
// Pure: the option label — months when > 25 days, weeks otherwise
// (tdesktop DaysLabel; years deliberately not used).
std::string selfDestructDaysLabel(int days);
// Pure: index of the offered option nearest to `days` (-1 when none).
int selfDestructNearestOption(SelfDestructKind kind, int days);
// Mock seeding: account 90 days, sessions 30 days, loading=false.
void seedMockSelfDestruct(SelfDestructState &state);
// Draw the box. Returns 1 on Save (state.selected is the chosen
// option index; main.cpp sends setAccountTtl /
// setInactiveSessionTtl), 2 on "Delete account now" confirmed
// (main.cpp sends deleteAccount("Manual", password)), -1 on cancel,
// 0 while open. In mock mode Save only updates currentDays locally.
int drawSelfDestructBox(cui_ctx *ui, SelfDestructState &state, bool mock);

// ---------------------------------------------------------------- username
// Live-check status shown under the field (boxes-part-r-z.md §18).
enum class UsernameStatus {
    Idle = 0,       // nothing typed / not checked yet
    Checking,       // request in flight
    Available,      // green
    Occupied,       // red
    Invalid,        // red (server: USERNAME_INVALID)
    TooShort,       // red (local pre-check)
    TooLong,        // red (local pre-check)
    BadSymbols,     // red (local pre-check)
    Purchasable,    // buyable on Fragment (web flow, link shown)
    Error           // raw error text in statusText
};

struct UsernameState {
    bool open = false;
    // Target: Self (own username via setUsername) or Supergroup
    // (setSupergroupUsername with supergroupId). Bots are read-only
    // (isBot=true: editor disabled, Fragment note only).
    bool isSupergroup = false;
    int64_t chatId = 0;        // chat id for checkChatUsername
    int64_t supergroupId = 0;  // supergroup id for setSupergroupUsername
    bool isBot = false;
    std::string currentUsername;  // shown above the field
    std::vector<std::string> otherUsernames;  // peer's other usernames
    char field[64] = "";
    std::string fieldPrev;  // field text as of the last frame (debounce)
    UsernameStatus status = UsernameStatus::Idle;
    std::string statusText;  // human status line
    std::string lastChecked;  // field text of the last issued check
    int64_t lastEditMs = 0;   // when the field last changed
    int64_t pendingExtra = 0;
    bool checkRequested = false;  // debounce fired: main.cpp issues
                                  // requestUsernameCheck, then clears it
    bool savePending = false;  // save request in flight
    std::string error;         // save error line
};

// Pure: status line text for a check result.
std::string usernameStatusText(UsernameStatus status,
                               const std::string &name);
// Pure: mock-mode verdict for a name (seeded occupied set; anything
// else available when it passes the local pre-check).
UsernameStatus mockUsernameCheck(const std::string &name);
// Mock seeding: current username "telim_user", one other username.
void seedMockUsername(UsernameState &state);
// Issue a live check through ApiWrap when the field passes the local
// pre-check (records @extra, status=Checking). Returns the @extra
// (0 when nothing was sent — local error shown instead).
int64_t requestUsernameCheck(ApiWrap &api, UsernameState &state);
// Route one TDLib frame into the state. Consumes the
// CheckChatUsernameResult response whose @extra matches pendingExtra
// and the matching `error` frame (USERNAME_INVALID /
// USERNAME_OCCUPIED mapped, anything else raw). Returns true when
// consumed.
bool applyUsernameCheckResponse(UsernameState &state, const Json &frame);
// Draw the box. Returns 1 on Save (main.cpp sends setUsername /
// setSupergroupUsername with field), -1 on cancel, 0 while open.
// Save is disabled while checking or when the name is not available
// (or unchanged). In mock mode Save updates currentUsername locally.
int drawUsernameBox(cui_ctx *ui, UsernameState &state, bool mock);

// ---------------------------------------------------------------- translate
struct TranslateState {
    bool open = false;
    int64_t chatId = 0;
    int64_t messageId = 0;
    std::string originalText;
    bool showOriginal = true;  // collapsible original (long texts)
    std::string toLanguage = "fr";  // target language code
    int langIdx = 5;  // index of toLanguage in supportedTranslateLanguages()
    std::string tone = "neutral";
    bool loading = false;
    std::string translatedText;  // result ("" while loading)
    std::string error;           // failure line ("" = none)
    int64_t pendingExtra = 0;
    bool retranslateRequested = false;  // language changed: main.cpp
                                       // issues requestTranslate, then
                                       // clears it
    bool mockResult = false;  // result came from the mock table
    // "Don't translate these languages" list (local only).
    std::vector<std::string> skipLanguages;
    char skipBuf[16] = "";
};

// Pure: mock translation for the seeded mock texts (labelled MOCK);
// anything else gets a clearly-labelled mock rendering, never a
// claimed real translation.
std::string mockTranslateText(const std::string &text,
                              const std::string &toLanguage);
// Pure: add/remove a code from the skip list (dedupe; "" rejected).
bool translateSkipAdd(TranslateState &state, const std::string &code);
bool translateSkipRemove(TranslateState &state, const std::string &code);
// Mock seeding: the Alice mock message + its canned French result.
void seedMockTranslate(TranslateState &state, int64_t chatId,
                       int64_t messageId, const std::string &text);
// Issue translateMessageText through ApiWrap and record the @extra.
// Returns the @extra (0 when the text is empty).
int64_t requestTranslate(ApiWrap &api, TranslateState &state);
// Route one TDLib frame into the state. Consumes the formattedText
// response whose @extra matches pendingExtra (fills translatedText)
// and the matching `error` frame. Returns true when consumed.
bool applyTranslateResponse(TranslateState &state, const Json &frame);
// Draw the box. Returns 1 when closed via OK, -1 on cancel, 0 while
// open. The Copy button copies the translated text to the clipboard.
int drawTranslateBox(cui_ctx *ui, TranslateState &state, bool mock);

// ----------------------------------------------------------------- URL auth
// The three flows in one state machine (boxes-part-r-z.md §17):
// login confirm, phone-share confirm, open-link confirm.
enum class UrlAuthVariant { LoginConfirm = 0, PhoneShare, OpenLink };
enum class UrlAuthStep {
    Confirm = 0,  // showing the confirm screen
    Loading,      // a request is in flight
    Done,         // authorised / shared / opened (result shown)
    Failed        // error line shown, can retry / close
};

struct UrlAuthState {
    bool open = false;
    UrlAuthVariant variant = UrlAuthVariant::LoginConfirm;
    // Login-confirm inputs (from the button / link that opened it).
    int64_t chatId = 0;
    int64_t messageId = 0;
    int64_t buttonId = 0;
    std::string url;       // raw URL (open-link variant / fallback)
    std::string botName;   // bot/app display name (mock: "ExampleBot")
    api::LoginUrlInfo info;  // parsed getLoginUrlInfo result
    bool infoLoaded = false;
    int64_t pendingExtra = 0;
    bool allowWriteAccess = false;  // "allow messages" checkbox
    UrlAuthStep step = UrlAuthStep::Confirm;
    std::string resultUrl;   // authorised URL from getLoginUrl
    std::string status;      // error / info line
    // Phone-share inputs.
    int64_t phoneUserId = 0;
    std::string phoneUserName;
};

// Mock seeding for each variant (labelled MOCK throughout).
void seedMockUrlAuthLogin(UrlAuthState &state);
void seedMockUrlAuthPhone(UrlAuthState &state, const std::string &userName);
void seedMockUrlAuthLink(UrlAuthState &state, const std::string &url);
// Issue getLoginUrlInfo through ApiWrap (login variant). Returns the
// @extra (0 when already in flight).
int64_t requestUrlAuthInfo(ApiWrap &api, UrlAuthState &state);
// Route one TDLib frame into the state. Consumes the LoginUrlInfo /
// HttpUrl responses whose @extra matches pendingExtra (fills info /
// resultUrl, step=Done) and the matching `error` frame (step=Failed).
// Returns true when consumed.
bool applyUrlAuthResponse(UrlAuthState &state, const Json &frame);
// Draw the box. Returns 1 when the flow completed and the box was
// closed via its primary button, -1 on cancel/deny, 0 while open.
// The Log in button's request is issued by main.cpp (the draw only
// reports the intent via the return code 2 = "log in pressed"):
//   0 open, 1 closed/done, -1 cancelled/denied, 2 log-in pressed,
//   3 phone-share allowed, 4 open-link pressed.
int drawUrlAuthBox(cui_ctx *ui, UrlAuthState &state, bool mock);

}  // namespace telim::boxesb
