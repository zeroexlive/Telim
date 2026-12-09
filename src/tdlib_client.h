// Telim — TDLib client wrapper (P1).
//
// Owns one TDLib JSON client (td_json_client.h: td_create_client_id /
// td_send / td_receive). The receive loop runs on a background thread and
// only copies raw JSON strings into a mutex-protected queue; ALL state
// mutation happens on the UI thread, which drains the queue once per frame
// via pollUpdates(). That keeps the CUI frame loop single-threaded.
//
// Auth state machine (driven by updateAuthorizationState):
//   WaitTdlibParameters -> WaitPhoneNumber -> WaitCode -> WaitPassword
//   (2FA) -> WaitRegistration -> Ready. (TDLib 1.8.71 has no separate
//   WaitEncryptionKey step: the database key is a field of
//   setTdlibParameters.)
// QR login goes through authorizationStateWaitOtherDeviceConfirmation.
//
// Credentials: api_id / api_hash are read ONLY from the environment
// (TELIM_API_ID / TELIM_API_HASH) or from ~/.config/telim/api.env
// (lines KEY=VALUE). They are NEVER hard-coded, NEVER logged, and the
// config file must stay untracked (see .gitignore). Without credentials
// the client reports MissingCredentials and the UI shows setup help.
//
// Session persistence: TDLib's own encrypted database in the data
// directory persists the session, so a second launch goes straight to
// Ready after the encryption key is applied. The encryption key itself is
// a random 32-byte file (dbDir/key) created on first launch.
//
// When TELIM_ENABLE_TDLIB is off (TDLib not linked), every method is a
// no-op stub and available() is false, so the app still builds and runs
// in --mock mode.

#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>

#include "json.h"

namespace telim {

struct TlMessage {
    int64_t id = 0;
    int64_t chatId = 0;
    bool mine = false;
    std::string text;
    int64_t date = 0;  // unix seconds
    std::string status;  // "Sent" / "Read" for own messages
};

struct TlChat {
    int64_t id = 0;
    std::string title;
    std::string kind;  // "Chat", "Group", "Channel", "Bot", "Saved"
    std::string lastText;
    std::string lastTime;  // display string, e.g. "10:41"
    int unread = 0;
    bool pinned = false;
    int64_t order = 0;  // chat position order, higher = higher in the list
    std::string status;  // presence text, e.g. "online"
};

enum class AuthState {
    Unstarted,            // client not created / no credentials
    MissingCredentials,   // no api_id / api_hash found anywhere
    WaitTdlibParameters,
    WaitEncryptionKey,
    WaitPhoneNumber,
    WaitCode,
    WaitEmailAddress,     // login by email address (TDLib 1.8.71)
    WaitEmailCode,        // code sent to the login email address
    WaitOtherDevice,      // QR login: waiting for the phone to confirm
    WaitPassword,         // 2FA
    WaitRegistration,     // new account: first/last name
    Ready,
    LoggingOut,
    Closed,
    Error,
};

// What TDLib told us about the login code it sent (from
// authorizationStateWaitCode.code_info, td_api.tl:79). The UI picks one
// of the four code-screen variants from `type`: TelegramMessage,
// Sms (+ Call countdown via nextType/timeout), Fragment (open the URL),
// Firebase* (same digit boxes as Sms). Email codes arrive as a separate
// state (WaitEmailCode) with `emailPattern` instead.
struct CodeInfo {
    std::string phoneNumber;
    std::string type;        // e.g. "authenticationCodeTypeTelegramMessage"
    std::string typeShort;   // "TelegramMessage" / "Sms" / "Call" / "Fragment" / ...
    int length = 0;          // digits expected (0 = unknown)
    int timeout = 0;         // seconds before the code can be re-sent
    std::string nextType;    // short name of next_type, "" when none
    std::string fragmentUrl; // set when type is Fragment
    std::string emailPattern;  // set for WaitEmailCode ("j***@example.com")
};

// Terms of service attached to a state (WaitRegistration) or pushed later
// (updateTermsOfService). Plain text only; entities are dropped.
struct TermsInfo {
    std::string id;          // terms_of_service_id (empty for registration)
    std::string text;
    int minUserAge = 0;
    bool showPopup = false;
};

// TDLib connection state (updateConnectionState, td_api.tl:12300).
enum class ConnectionState {
    Unknown,
    WaitingForNetwork,
    ConnectingToProxy,
    Connecting,
    Updating,
    Ready,
};

const char *authStateName(AuthState s);

struct Credentials {
    int32_t apiId = 0;
    std::string apiHash;
    bool present = false;
};

// Reads TELIM_API_ID / TELIM_API_HASH, else ~/.config/telim/api.env.
// Never logs the values.
Credentials readCredentials();

// Directory TDLib stores its database in (created if missing).
std::string defaultDataDir();

class TdClient {
public:
    TdClient();
    ~TdClient();

    TdClient(const TdClient &) = delete;
    TdClient &operator=(const TdClient &) = delete;

    bool available() const { return available_; }

    // Start the client with credentials. Returns false when credentials
    // are missing (state becomes MissingCredentials) or TDLib is off.
    bool start(const Credentials &creds, const std::string &dataDir);
    void stop();  // sends close, joins the receive thread

    AuthState authState() const {
        std::lock_guard<std::mutex> lk(mu_);
        return auth_;
    }
    std::string lastError() const {
        std::lock_guard<std::mutex> lk(mu_);
        return lastError_;
    }
    std::string qrLink() const {
        std::lock_guard<std::mutex> lk(mu_);
        return qrLink_;
    }
    CodeInfo codeInfo() const {
        std::lock_guard<std::mutex> lk(mu_);
        return codeInfo_;
    }
    TermsInfo registrationTerms() const {
        std::lock_guard<std::mutex> lk(mu_);
        return registrationTerms_;
    }
    // Terms pushed by the server after login (updateTermsOfService).
    // Empty id means none pending. Cleared when accepted/declined.
    TermsInfo pendingTerms() const {
        std::lock_guard<std::mutex> lk(mu_);
        return pendingTerms_;
    }
    ConnectionState connectionState() const {
        std::lock_guard<std::mutex> lk(mu_);
        return connection_;
    }
    // Updates queued by the receive thread, not yet drained by
    // pollUpdates(). Lets the UI decide whether a wakeup is needed.
    size_t pendingUpdateCount() const {
        std::lock_guard<std::mutex> lk(mu_);
        return inbox_.size();
    }
    int64_t myUserId() const {
        std::lock_guard<std::mutex> lk(mu_);
        return myUserId_;
    }
    // 2FA password hint from authorizationStateWaitPassword
    // (td_api.tl:267: password_hint — "may be empty"). Shown on the
    // password screen; "" when TDLib sent no hint. NOTE: this corrects
    // an earlier claim in main.cpp that the auth state carries no hint
    // — it does; getPasswordState is only needed for the Settings
    // screen (which shows the hint state, not the login flow).
    std::string passwordHint() const {
        std::lock_guard<std::mutex> lk(mu_);
        return passwordHint_;
    }

    // Drain all queued updates received since the last call. The caller
    // (UI thread) applies them to its store. Each item is one parsed
    // TDLib JSON object (an update or a request response).
    std::vector<Json> pollUpdates();

    // --- requests (thread-safe; may be called from the UI thread).
    // Each returns the @extra id of the request, so the UI can match the
    // response when it arrives in pollUpdates(). ---
    int64_t sendPhoneNumber(const std::string &phone);
    int64_t requestQrCode();  // -> WaitOtherDevice with a link
    int64_t checkCode(const std::string &code);
    // Re-sends the login code (the "Didn't get the code?" link, and the
    // voice-call trigger when the SMS timeout expires).
    int64_t resendCode();
    int64_t setEmailAddress(const std::string &email);
    int64_t checkEmailCode(const std::string &code);
    int64_t checkPassword(const std::string &password);
    // 2FA recovery: request the recovery code by email, then check it.
    int64_t requestPasswordRecovery();
    int64_t checkPasswordRecoveryCode(const std::string &code);
    int64_t registerUser(const std::string &firstName, const std::string &lastName);
    // Reset (delete) the account — the password screen's "Reset account"
    // flow. TDLib deletes it after a week; reason "Forgot password".
    int64_t deleteAccount(const std::string &reason, const std::string &password);
    // Accept server-pushed terms of service (updateTermsOfService).
    int64_t acceptTerms(const std::string &termsId);
    // Post-login "set up a login email" flow (setup-email lock):
    // send a verification code to the address, then check it.
    // The send returns EmailAddressAuthenticationCodeInfo (length + pattern).
    int64_t sendLoginEmailCode(const std::string &email);
    int64_t checkLoginEmailCode(const std::string &code);
    int64_t requestChats();   // getChats(chatListMain, limit 100)
    int64_t requestChat(int64_t chatId);  // getChat(chatId)
    int64_t requestHistory(int64_t chatId, int64_t fromMessageId, int limit);
    int64_t logout();

    // --- secret chats (TDLib-only; Desktop has none) --------------------
    // createNewSecretChat / getSecretChat / closeSecretChat
    // (td_api.tl:15041/12946/17132). Each returns the @extra id so the
    // caller can match the response in pollUpdates().
    int64_t createNewSecretChat(int64_t userId);
    int64_t getSecretChat(int32_t secretChatId);
    int64_t closeSecretChat(int32_t secretChatId);

    // Low-level send (used by the requests above). Returns the @extra id.
    int64_t send(const Json &request);
    std::string dataDir() const {
        std::lock_guard<std::mutex> lk(mu_);
        return dataDir_;
    }

    // Discards the pending (unauthorized) auth state and restarts fresh.
    // Needed for QR -> phone: TDLib 1.8.71 has NO call that returns from
    // authorizationStateWaitOtherDeviceConfirmation to WaitPhoneNumber —
    // setAuthenticationPhoneNumber rejects it there (AuthManager.cpp), and
    // the QR state persists in the binlog across restarts. The only way
    // back is a fresh database. Safe only while not Ready (no authorized
    // session exists yet); returns false when Ready. Keeps the `key` file.
    bool resetAuth(const Credentials &creds);

private:
    void receiveLoop();
    void onUpdate(const Json &update);  // auth-state machine + error capture
    void handleAuthState(const Json &state);  // one authorization_state object
    void sendRaw(const std::string &json);
    void sendParameters();       // setTdlibParameters (flat fields, 1.8.71)
    std::string loadOrCreateKey(const std::string &dataDir);

    bool available_ = false;
    int clientId_ = 0;
    std::atomic<bool> running_{false};
    bool paramsSent_ = false;  // setTdlibParameters sent at most once
    std::thread thread_;
    mutable std::mutex mu_;
    std::queue<std::string> inbox_;
    AuthState auth_ = AuthState::Unstarted;
    std::string lastError_;
    std::string qrLink_;
    CodeInfo codeInfo_;
    TermsInfo registrationTerms_;
    TermsInfo pendingTerms_;
    ConnectionState connection_ = ConnectionState::Unknown;
    int64_t myUserId_ = 0;
    std::string passwordHint_;  // from authorizationStateWaitPassword
    int64_t nextExtra_ = 1;
    Credentials creds_;
    std::string dataDir_;
    std::string dbKey_;
};

// --- helpers shared with the UI ------------------------------------------
// Plain-text summary of a message content object (messageText -> text,
// messagePhoto -> "[Photo]", ...). Unknown types fall back to "[...]".
std::string messageContentText(const Json &content);
// "10:41" / "Yesterday" / "Mon" style display time for a unix timestamp.
std::string displayTime(int64_t unixSeconds);
// The 2FA password hint carried by an
// authorizationStateWaitPassword object (td_api.tl:267), or "" when
// the state is not WaitPassword or carries no hint. Pure — used by
// TdClient::handleAuthState and by the test suite.
std::string authPasswordHint(const Json &authState);

}  // namespace telim
