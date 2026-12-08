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
    WaitOtherDevice,      // QR login: waiting for the phone to confirm
    WaitPassword,         // 2FA
    WaitRegistration,     // new account: first/last name
    Ready,
    LoggingOut,
    Closed,
    Error,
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
    int64_t myUserId() const {
        std::lock_guard<std::mutex> lk(mu_);
        return myUserId_;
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
    int64_t checkPassword(const std::string &password);
    int64_t registerUser(const std::string &firstName, const std::string &lastName);
    int64_t requestChats();   // getChats(chatListMain, limit 100)
    int64_t requestChat(int64_t chatId);  // getChat(chatId)
    int64_t requestHistory(int64_t chatId, int64_t fromMessageId, int limit);
    int64_t sendTextMessage(int64_t chatId, const std::string &text);
    int64_t markChatRead(int64_t chatId, int64_t lastMessageId);
    int64_t logout();

    // Low-level send (used by the requests above). Returns the @extra id.
    int64_t send(const Json &request);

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
    int64_t myUserId_ = 0;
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

}  // namespace telim
