// Telim — TDLib client wrapper implementation (P1).
//
// See tdlib_client.h for the design: background receive thread, raw JSON
// strings queued, all state mutation on the UI thread.

#include "tdlib_client.h"

#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>

#ifdef TELIM_ENABLE_TDLIB
#include <td/telegram/td_json_client.h>
#endif

namespace telim {

const char *authStateName(AuthState s) {
    switch (s) {
        case AuthState::Unstarted: return "Unstarted";
        case AuthState::MissingCredentials: return "MissingCredentials";
        case AuthState::WaitTdlibParameters: return "WaitTdlibParameters";
        case AuthState::WaitEncryptionKey: return "WaitEncryptionKey";
        case AuthState::WaitPhoneNumber: return "WaitPhoneNumber";
        case AuthState::WaitCode: return "WaitCode";
        case AuthState::WaitEmailAddress: return "WaitEmailAddress";
        case AuthState::WaitEmailCode: return "WaitEmailCode";
        case AuthState::WaitOtherDevice: return "WaitOtherDevice";
        case AuthState::WaitPassword: return "WaitPassword";
        case AuthState::WaitRegistration: return "WaitRegistration";
        case AuthState::Ready: return "Ready";
        case AuthState::LoggingOut: return "LoggingOut";
        case AuthState::Closed: return "Closed";
        case AuthState::Error: return "Error";
    }
    return "?";
}

namespace {

// --- credential / path helpers (no credential is ever logged) ---
std::string homeDir() {
    const char *h = std::getenv("HOME");
    return h ? h : ".";
}

std::string trim(const std::string &s) {
    size_t a = s.find_first_not_of(" \t\r\n\"'");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n\"'");
    return s.substr(a, b - a + 1);
}

void parseEnvFile(const std::string &path, Credentials &out) {
    std::ifstream in(path);
    if (!in) return;
    std::string line;
    while (std::getline(in, line)) {
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = trim(line.substr(0, eq));
        std::string value = trim(line.substr(eq + 1));
        if (key == "TELIM_API_ID") {
            try { out.apiId = (int32_t)std::stol(value); } catch (...) {}
        } else if (key == "TELIM_API_HASH") {
            out.apiHash = value;
        }
    }
    out.present = out.apiId != 0 && !out.apiHash.empty();
}

Json obj(const char *type) {
    Json j = Json::makeObj();
    j.set("@type", Json::makeStr(type));
    return j;
}

std::string formatDate(int64_t unixSeconds) {
    std::time_t t = (std::time_t)unixSeconds;
    std::tm tmv{};
    localtime_r(&t, &tmv);
    std::time_t now = std::time(nullptr);
    std::tm nowTm{};
    localtime_r(&now, &nowTm);
    char buf[32];
    bool sameDay = tmv.tm_year == nowTm.tm_year && tmv.tm_yday == nowTm.tm_yday;
    bool yesterday = (now - unixSeconds) < 48 * 3600 && !sameDay &&
                     (nowTm.tm_yday - tmv.tm_yday == 1 ||
                      (nowTm.tm_yday == 0 && tmv.tm_yday >= 364));
    if (sameDay) {
        std::strftime(buf, sizeof buf, "%H:%M", &tmv);
    } else if (yesterday) {
        return "Yesterday";
    } else if ((now - unixSeconds) < 7 * 24 * 3600) {
        std::strftime(buf, sizeof buf, "%a", &tmv);
    } else {
        std::strftime(buf, sizeof buf, "%d.%m.%y", &tmv);
    }
    return buf;
}

}  // namespace

namespace {
// Temporary P1 diagnostics: when TELIM_DEBUG_LOG is set, appends one line
// per TDLib event (type names only — never request/response bodies, so no
// credential can ever appear in the log).
void debugLog(const std::string &line) {
    const char *path = std::getenv("TELIM_DEBUG_LOG");
    if (!path || !*path) return;
    std::ofstream out(path, std::ios::app);
    if (out) out << line << '\n';
}
}  // namespace

Credentials readCredentials() {
    Credentials c;
    const char *id = std::getenv("TELIM_API_ID");
    const char *hash = std::getenv("TELIM_API_HASH");
    if (id && hash && *id && *hash) {
        try { c.apiId = (int32_t)std::stol(id); } catch (...) { c.apiId = 0; }
        c.apiHash = hash;
        c.present = c.apiId != 0 && !c.apiHash.empty();
        if (c.present) return c;
    }
    // Local untracked config file: ~/.config/telim/api.env
    parseEnvFile(homeDir() + "/.config/telim/api.env", c);
    return c;
}

std::string defaultDataDir() {
    const char *d = std::getenv("TELIM_DATA_DIR");
    if (d && *d) return d;
    return homeDir() + "/.local/share/telim/tdlib";
}

std::string messageContentText(const Json &content) {
    std::string t = content.tdType();
    auto caption = [&](const char *field) {
        const Json *c = content.find(field);
        if (!c) return std::string();
        const Json *txt = c->find("text");
        return txt ? txt->asString() : std::string();
    };
    if (t == "messageText") {
        const Json *txt = content.find("text");
        if (!txt) return "";
        const Json *inner = txt->find("text");
        return inner ? inner->asString() : std::string();
    }
    if (t == "messagePhoto") {
        std::string cap = caption("caption");
        return cap.empty() ? "[Photo]" : "[Photo] " + cap;
    }
    if (t == "messageVideo") {
        std::string cap = caption("caption");
        return cap.empty() ? "[Video]" : "[Video] " + cap;
    }
    if (t == "messageAnimation") return "[GIF]";
    if (t == "messageAudio") return "[Audio]";
    if (t == "messageVoiceNote") return "[Voice message]";
    if (t == "messageVideoNote") return "[Video message]";
    if (t == "messageDocument") {
        const Json *doc = content.find("document");
        std::string name = doc ? doc->find("file_name") ? doc->find("file_name")->asString() : "" : "";
        return name.empty() ? "[File]" : "[File] " + name;
    }
    if (t == "messageSticker") {
        const Json *st = content.find("sticker");
        std::string e = st ? st->find("emoji") ? st->find("emoji")->asString() : "" : "";
        return e.empty() ? "[Sticker]" : "[Sticker] " + e;
    }
    if (t == "messageLocation") return "[Location]";
    if (t == "messageContact") return "[Contact]";
    if (t == "messagePoll") {
        const Json *p = content.find("poll");
        std::string q = p ? p->find("question") ? p->find("question")->asString() : "" : "";
        return q.empty() ? "[Poll]" : "[Poll] " + q;
    }
    if (t == "messageCall") return "[Call]";
    if (t == "messageChatAddMembers") return "joined the chat";
    if (t == "messageChatJoinByLink") return "joined via invite link";
    if (t == "messageChatDeleteMember") return "left the chat";
    if (t == "messageChatChangeTitle") return "changed the chat title";
    if (t == "messagePinMessage") return "pinned a message";
    if (t == "messageChatUpgradeTo" || t == "messageChatUpgradeFrom") return "upgraded the chat";
    return "[...]";
}

std::string displayTime(int64_t unixSeconds) {
    if (unixSeconds <= 0) return "";
    return formatDate(unixSeconds);
}

// ---------------------------------------------------------------- TdClient
TdClient::TdClient() {
#ifdef TELIM_ENABLE_TDLIB
    available_ = true;
#else
    available_ = false;
#endif
}

TdClient::~TdClient() { stop(); }

bool TdClient::start(const Credentials &creds, const std::string &dataDir) {
    if (!available_) return false;
    if (!creds.present) {
        std::lock_guard<std::mutex> lk(mu_);
        auth_ = AuthState::MissingCredentials;
        return false;
    }
    creds_ = creds;
    dataDir_ = dataDir;
    std::error_code ec;
    std::filesystem::create_directories(dataDir_, ec);
    std::filesystem::create_directories(dataDir_ + "/files", ec);
    dbKey_ = loadOrCreateKey(dataDir);
#ifdef TELIM_ENABLE_TDLIB
    // Keep TDLib quiet (verbosity 1 = errors only); never log credentials.
    td_execute("{\"@type\":\"setLogVerbosityLevel\",\"new_verbosity_level\":1}");
    clientId_ = td_create_client_id();
    running_ = true;
    thread_ = std::thread(&TdClient::receiveLoop, this);
    {
        std::lock_guard<std::mutex> lk(mu_);
        auth_ = AuthState::WaitTdlibParameters;
    }
    // Kick the state machine: TDLib sends no updates until the first
    // request is sent. getAuthorizationState triggers the
    // updateAuthorizationState flow (WaitTdlibParameters -> ...), and
    // onUpdate() then sends the parameters / encryption key automatically.
    Json kick = obj("getAuthorizationState");
    send(kick);
    return true;
#else
    return false;
#endif
}

void TdClient::stop() {
    if (!running_) return;
#ifdef TELIM_ENABLE_TDLIB
    Json closeReq = obj("close");
    send(closeReq);
    debugLog("stop: close sent, waiting for authorizationStateClosed");
    // Wait until TDLib confirms the client is closed (it sends
    // authorizationStateClosed). td_receive must not be called after the
    // client instance is destroyed — that aborts the process — and the
    // receive loop itself stops on Closed, so this also bounds the join.
    for (int i = 0; i < 100; ++i) {
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (auth_ == AuthState::Closed) break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    {
        std::lock_guard<std::mutex> lk(mu_);
        debugLog(std::string("stop: wait done, closedSeen=") +
                 (auth_ == AuthState::Closed ? "yes" : "no") + ", joining receive thread");
    }
    running_ = false;
    if (thread_.joinable()) thread_.join();
    debugLog("stop: receive thread joined");
#endif
    std::lock_guard<std::mutex> lk(mu_);
    auth_ = AuthState::Closed;
}

void TdClient::receiveLoop() {
#ifdef TELIM_ENABLE_TDLIB
    while (running_) {
        const char *result = td_receive(1.0);
        if (!result) continue;  // timeout, loop again (checks running_)
        std::string raw(result);
        Json parsed;
        if (jsonParse(raw, parsed)) {
            debugLog(std::string("recv ") + parsed.tdType());
            onUpdate(parsed);
        } else {
            debugLog("recv <unparsable>");
        }
        std::lock_guard<std::mutex> lk(mu_);
        inbox_.push(std::move(raw));
        if (auth_ == AuthState::Closed) { debugLog("recv loop: Closed, stopping"); break; }
    }
#endif
}

// Runs on the receive thread. td_send is thread-safe, so the automatic
// auth steps (parameters, encryption key) are sent from here; the UI only
// drives the user steps (phone, code, password, registration).
void TdClient::onUpdate(const Json &update) {
    std::string type = update.tdType();
    if (type == "error") {
        const Json *msg = update.find("message");
        const Json *code = update.find("code");
        // Error texts are generic TDLib messages (e.g. "Wrong API ID");
        // they never echo credential values.
        const Json *extra = update.find("@extra");
        debugLog(std::string("error detail code=") +
                 (code ? std::to_string((long long)code->asInt()) : std::string("?")) +
                 " extra=" + (extra ? std::to_string((long long)extra->asInt()) : std::string("?")) +
                 " msg=" + (msg ? msg->asString() : std::string("?")));
        std::lock_guard<std::mutex> lk(mu_);
        if (msg) lastError_ = msg->asString();
        return;
    }
    if (type == "updateOption") {
        const Json *name = update.find("name");
        const Json *value = update.find("value");
        if (name && value && name->asString() == "my_id") {
            const Json *v = value->find("value");
            if (v) {
                std::lock_guard<std::mutex> lk(mu_);
                myUserId_ = v->asInt();
            }
        }
        return;
    }
    if (type == "updateConnectionState") {
        const Json *state = update.find("state");
        if (state) {
            std::string cs = state->tdType();
            ConnectionState next = ConnectionState::Unknown;
            if (cs == "connectionStateWaitingForNetwork")
                next = ConnectionState::WaitingForNetwork;
            else if (cs == "connectionStateConnectingToProxy")
                next = ConnectionState::ConnectingToProxy;
            else if (cs == "connectionStateConnecting")
                next = ConnectionState::Connecting;
            else if (cs == "connectionStateUpdating")
                next = ConnectionState::Updating;
            else if (cs == "connectionStateReady")
                next = ConnectionState::Ready;
            std::lock_guard<std::mutex> lk(mu_);
            connection_ = next;
        }
        return;
    }
    if (type == "updateTermsOfService") {
        const Json *id = update.find("terms_of_service_id");
        const Json *tos = update.find("terms_of_service");
        if (tos) {
            TermsInfo t;
            if (id) t.id = id->asString();
            if (const Json *txt = tos->find("text"))
                if (const Json *plain = txt->find("text")) t.text = plain->asString();
            if (const Json *age = tos->find("min_user_age"))
                t.minUserAge = (int)age->asInt();
            if (const Json *pop = tos->find("show_popup"))
                t.showPopup = pop->asBool();
            std::lock_guard<std::mutex> lk(mu_);
            pendingTerms_ = t;
        }
        return;
    }
    if (type == "updateAuthorizationState") {
        const Json *state = update.find("authorization_state");
        if (state) handleAuthState(*state);
        return;
    }
    // A getAuthorizationState response IS the state object itself
    // (e.g. {"@type":"authorizationStateWaitTdlibParameters"}), not an
    // update wrapping one — handle it the same way.
    if (type.rfind("authorizationState", 0) == 0) {
        handleAuthState(update);
        return;
    }
}

void TdClient::handleAuthState(const Json &state) {
    std::string st = state.tdType();
    debugLog(std::string("auth -> ") + st);
    AuthState next = AuthState::Error;
    std::string error;
    bool sendParams = false;
    if (st == "authorizationStateWaitTdlibParameters") {
        next = AuthState::WaitTdlibParameters;
        {   // setTdlibParameters may be sent only once per client.
            std::lock_guard<std::mutex> lk(mu_);
            if (!paramsSent_) { paramsSent_ = true; sendParams = true; }
        }
    } else if (st == "authorizationStateWaitPhoneNumber") {
        next = AuthState::WaitPhoneNumber;
    } else if (st == "authorizationStateWaitCode") {
        next = AuthState::WaitCode;
        // Parse code_info (td_api.tl:79): phone_number, type, next_type,
        // timeout. The UI picks a code-screen variant from the type.
        if (const Json *info = state.find("code_info")) {
            CodeInfo ci;
            if (const Json *p = info->find("phone_number")) ci.phoneNumber = p->asString();
            if (const Json *t = info->find("type")) {
                ci.type = t->tdType();
                static const char *prefix = "authenticationCodeType";
                ci.typeShort = ci.type.rfind(prefix, 0) == 0
                                   ? ci.type.substr(std::strlen(prefix))
                                   : ci.type;
                if (const Json *len = t->find("length")) ci.length = (int)len->asInt();
                if (const Json *url = t->find("url")) ci.fragmentUrl = url->asString();
            }
            if (const Json *to = info->find("timeout")) ci.timeout = (int)to->asInt();
            if (const Json *nt = info->find("next_type")) {
                std::string full = nt->tdType();
                static const char *prefix = "authenticationCodeType";
                ci.nextType = full.rfind(prefix, 0) == 0
                                  ? full.substr(std::strlen(prefix))
                                  : full;
            }
            std::lock_guard<std::mutex> lk(mu_);
            codeInfo_ = ci;
        }
    } else if (st == "authorizationStateWaitEmailAddress") {
        next = AuthState::WaitEmailAddress;
    } else if (st == "authorizationStateWaitEmailCode") {
        next = AuthState::WaitEmailCode;
        if (const Json *info = state.find("code_info")) {
            CodeInfo ci;
            ci.type = "authenticationCodeTypeEmail";
            ci.typeShort = "Email";
            if (const Json *pat = info->find("email_address_pattern"))
                ci.emailPattern = pat->asString();
            if (const Json *len = info->find("length")) ci.length = (int)len->asInt();
            std::lock_guard<std::mutex> lk(mu_);
            codeInfo_ = ci;
        }
    } else if (st == "authorizationStateWaitOtherDeviceConfirmation") {
        next = AuthState::WaitOtherDevice;
        const Json *link = state.find("link");
        std::lock_guard<std::mutex> lk(mu_);
        if (link) qrLink_ = link->asString();
    } else if (st == "authorizationStateWaitPassword") {
        next = AuthState::WaitPassword;
        {
            std::lock_guard<std::mutex> lk(mu_);
            passwordHint_ = authPasswordHint(state);
        }
    } else if (st == "authorizationStateWaitRegistration") {
        next = AuthState::WaitRegistration;
        if (const Json *tos = state.find("terms_of_service")) {
            TermsInfo t;
            if (const Json *txt = tos->find("text"))
                if (const Json *plain = txt->find("text")) t.text = plain->asString();
            if (const Json *age = tos->find("min_user_age"))
                t.minUserAge = (int)age->asInt();
            if (const Json *pop = tos->find("show_popup"))
                t.showPopup = pop->asBool();
            std::lock_guard<std::mutex> lk(mu_);
            registrationTerms_ = t;
        }
    } else if (st == "authorizationStateReady") {
        next = AuthState::Ready;
    } else if (st == "authorizationStateLoggingOut") {
        next = AuthState::LoggingOut;
    } else if (st == "authorizationStateClosed") {
        next = AuthState::Closed;
    } else {
        next = AuthState::Error;
        error = "Unexpected authorization state: " + st;
    }
    {
        std::lock_guard<std::mutex> lk(mu_);
        auth_ = next;
        if (!error.empty()) lastError_ = error;
    }
    if (sendParams) sendParameters();
}

std::vector<Json> TdClient::pollUpdates() {
    std::queue<std::string> q;
    {
        std::lock_guard<std::mutex> lk(mu_);
        q.swap(inbox_);
    }
    std::vector<Json> out;
    while (!q.empty()) {
        Json v;
        if (jsonParse(q.front(), v)) out.push_back(std::move(v));
        q.pop();
    }
    return out;
}

int64_t TdClient::send(const Json &request) {
    debugLog(std::string("send ") + request.tdType());
    Json req = request;
    int64_t extra;
    {
        std::lock_guard<std::mutex> lk(mu_);
        extra = nextExtra_++;
    }
    req.set("@extra", Json::makeInt(extra));
    sendRaw(req.dump());
    return extra;
}

void TdClient::sendRaw(const std::string &json) {
    (void)json;  // unused when TDLib is not linked (stub build)
#ifdef TELIM_ENABLE_TDLIB
    if (clientId_ != 0) td_send(clientId_, json.c_str());
#endif
}

// TDLib 1.8.71's JSON interface encodes `bytes` fields as standard
// base64. The database key is stored as hex; decode it, then base64 it.
std::string base64Encode(const std::string &bytes) {
    static const char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < bytes.size(); i += 3) {
        uint32_t v = (uint8_t)bytes[i] << 16;
        if (i + 1 < bytes.size()) v |= (uint8_t)bytes[i + 1] << 8;
        if (i + 2 < bytes.size()) v |= (uint8_t)bytes[i + 2];
        out += kAlphabet[(v >> 18) & 63];
        out += kAlphabet[(v >> 12) & 63];
        out += (i + 1 < bytes.size()) ? kAlphabet[(v >> 6) & 63] : '=';
        out += (i + 2 < bytes.size()) ? kAlphabet[v & 63] : '=';
    }
    return out;
}

std::string hexDecode(const std::string &hex) {
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::string out;
    for (size_t i = 0; i + 1 < hex.size(); i += 2) {
        int hi = nibble(hex[i]), lo = nibble(hex[i + 1]);
        if (hi < 0 || lo < 0) return std::string();
        out += (char)((hi << 4) | lo);
    }
    return out;
}

void TdClient::sendParameters() {
    // TDLib 1.8.71: setTdlibParameters takes flat fields (there is no
    // tdlibParameters wrapper type in this version) and the database
    // encryption key is one of them — there is no separate
    // checkDatabaseEncryptionKey / WaitEncryptionKey step.
    Json req = obj("setTdlibParameters");
    req.set("use_test_dc", Json::makeBool(false));
    req.set("database_directory", Json::makeStr(dataDir_));
    req.set("files_directory", Json::makeStr(dataDir_ + "/files"));
    req.set("database_encryption_key",
            Json::makeStr(base64Encode(hexDecode(dbKey_))));
    req.set("use_file_database", Json::makeBool(true));
    req.set("use_chat_info_database", Json::makeBool(true));
    req.set("use_message_database", Json::makeBool(true));
    req.set("use_secret_chats", Json::makeBool(false));  // P3 custom item
    req.set("api_id", Json::makeInt(creds_.apiId));
    req.set("api_hash", Json::makeStr(creds_.apiHash));
    req.set("system_language_code", Json::makeStr("en"));
    req.set("device_model", Json::makeStr("Desktop"));
    req.set("system_version", Json::makeStr("Linux"));
    req.set("application_version", Json::makeStr("0.2.0"));
    {
        // Diagnostic only: log the exact request with the api_id, api_hash
        // and key values masked, so a parameter problem can be seen
        // without leaking any of them. (The api_id used to be logged
        // unmasked here — fixed 2026-12-09.)
        std::string dumped = req.dump();
        for (const std::string &key :
             {std::string("\"api_hash\":\""), std::string("\"database_encryption_key\":\"")}) {
            size_t pos = dumped.find(key);
            if (pos != std::string::npos) {
                size_t begin = pos + key.size();
                size_t end = dumped.find('"', begin);
                if (end != std::string::npos) dumped.replace(begin, end - begin, "***");
            }
        }
        {
            const std::string key = "\"api_id\":";
            size_t pos = dumped.find(key);
            if (pos != std::string::npos) {
                size_t begin = pos + key.size();
                size_t end = dumped.find_first_not_of("0123456789", begin);
                dumped.replace(begin, end - begin, "***");
            }
        }
        debugLog("send-params " + dumped);
    }
    send(req);
}


std::string TdClient::loadOrCreateKey(const std::string &dataDir) {
    std::string path = dataDir + "/key";
    {
        std::ifstream in(path);
        std::string key;
        if (in && std::getline(in, key) && key.size() == 64) return key;
    }
    // 32 random bytes, hex-encoded (valid UTF-8 for the JSON string).
    unsigned char bytes[32];
    std::ifstream urandom("/dev/urandom", std::ios::binary);
    if (urandom) {
        urandom.read(reinterpret_cast<char *>(bytes), sizeof bytes);
    } else {
        for (int i = 0; i < 32; i++) bytes[i] = (unsigned char)(std::rand() % 256);
    }
    static const char *hex = "0123456789abcdef";
    std::string key;
    for (int i = 0; i < 32; i++) {
        key += hex[bytes[i] >> 4];
        key += hex[bytes[i] & 0xF];
    }
    std::ofstream out(path);
    if (out) out << key << '\n';
    return key;
}

// --- requests -------------------------------------------------------------
int64_t TdClient::sendPhoneNumber(const std::string &phone) {
    Json req = obj("setAuthenticationPhoneNumber");
    req.set("phone_number", Json::makeStr(phone));
    return send(req);
}

int64_t TdClient::requestQrCode() {
    Json req = obj("requestQrCodeAuthentication");
    Json empty = Json::makeArr();
    req.set("other_user_ids", std::move(empty));
    return send(req);
}

int64_t TdClient::checkCode(const std::string &code) {
    Json req = obj("checkAuthenticationCode");
    req.set("code", Json::makeStr(code));
    return send(req);
}

int64_t TdClient::resendCode() {
    Json req = obj("resendAuthenticationCode");
    Json reason = obj("resendCodeReasonUserRequest");
    req.set("reason", std::move(reason));
    return send(req);
}

int64_t TdClient::setEmailAddress(const std::string &email) {
    Json req = obj("setAuthenticationEmailAddress");
    req.set("email_address", Json::makeStr(email));
    return send(req);
}

int64_t TdClient::checkEmailCode(const std::string &code) {
    Json req = obj("checkAuthenticationEmailCode");
    Json auth = obj("emailAddressAuthenticationCode");
    auth.set("code", Json::makeStr(code));
    req.set("code", std::move(auth));
    return send(req);
}

int64_t TdClient::requestPasswordRecovery() {
    Json req = obj("requestAuthenticationPasswordRecovery");
    return send(req);
}

int64_t TdClient::checkPasswordRecoveryCode(const std::string &code) {
    Json req = obj("checkAuthenticationPasswordRecoveryCode");
    req.set("recovery_code", Json::makeStr(code));
    return send(req);
}

int64_t TdClient::deleteAccount(const std::string &reason, const std::string &password) {
    Json req = obj("deleteAccount");
    req.set("reason", Json::makeStr(reason));
    req.set("password", Json::makeStr(password));
    return send(req);
}

int64_t TdClient::acceptTerms(const std::string &termsId) {
    Json req = obj("acceptTermsOfService");
    req.set("terms_of_service_id", Json::makeStr(termsId));
    {
        std::lock_guard<std::mutex> lk(mu_);
        pendingTerms_ = TermsInfo{};
    }
    return send(req);
}

int64_t TdClient::sendLoginEmailCode(const std::string &email) {
    Json req = obj("sendEmailAddressVerificationCode");
    req.set("email_address", Json::makeStr(email));
    return send(req);
}

int64_t TdClient::checkLoginEmailCode(const std::string &code) {
    Json req = obj("checkEmailAddressVerificationCode");
    req.set("code", Json::makeStr(code));
    return send(req);
}

int64_t TdClient::checkPassword(const std::string &password) {
    Json req = obj("checkAuthenticationPassword");
    req.set("password", Json::makeStr(password));
    return send(req);
}

int64_t TdClient::registerUser(const std::string &firstName, const std::string &lastName) {
    Json req = obj("registerUser");
    req.set("first_name", Json::makeStr(firstName));
    req.set("last_name", Json::makeStr(lastName));
    return send(req);
}

int64_t TdClient::requestChats() {
    Json list = obj("chatListMain");
    Json req = obj("getChats");
    req.set("chat_list", std::move(list));
    req.set("limit", Json::makeInt(100));
    return send(req);
}

int64_t TdClient::requestChat(int64_t chatId) {
    Json req = obj("getChat");
    req.set("chat_id", Json::makeInt(chatId));
    return send(req);
}

int64_t TdClient::requestHistory(int64_t chatId, int64_t fromMessageId, int limit) {
    Json req = obj("getChatHistory");
    req.set("chat_id", Json::makeInt(chatId));
    req.set("from_message_id", Json::makeInt(fromMessageId));
    req.set("offset", Json::makeInt(0));
    req.set("limit", Json::makeInt(limit));
    req.set("only_local", Json::makeBool(false));
    return send(req);
}

int64_t TdClient::logout() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        auth_ = AuthState::LoggingOut;
    }
    Json req = obj("logOut");
    return send(req);
}

int64_t TdClient::createNewSecretChat(int64_t userId) {
    Json req = obj("createNewSecretChat");
    req.set("user_id", Json::makeInt(userId));
    return send(req);
}

int64_t TdClient::getSecretChat(int32_t secretChatId) {
    Json req = obj("getSecretChat");
    req.set("secret_chat_id", Json::makeInt(secretChatId));
    return send(req);
}

int64_t TdClient::closeSecretChat(int32_t secretChatId) {
    Json req = obj("closeSecretChat");
    req.set("secret_chat_id", Json::makeInt(secretChatId));
    return send(req);
}

std::string authPasswordHint(const Json &authState) {
    if (authState.tdType() != "authorizationStateWaitPassword") return "";
    const Json *hint = authState.find("password_hint");
    return hint ? hint->asString() : "";
}

bool TdClient::resetAuth(const Credentials &creds) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (auth_ == AuthState::Ready) return false;
    }
    stop();
    // Delete the TDLib database files (binlog holds the saved QR auth
    // state); keep the `key` file so the new database reuses it.
    std::error_code ec;
    if (std::filesystem::exists(dataDir_)) {
        for (const auto &entry : std::filesystem::directory_iterator(dataDir_, ec)) {
            std::string name = entry.path().filename().string();
            if (name == "key") continue;
            std::filesystem::remove_all(entry.path(), ec);
        }
    }
    {
        std::lock_guard<std::mutex> lk(mu_);
        paramsSent_ = false;
        qrLink_.clear();
        codeInfo_ = CodeInfo{};
        registrationTerms_ = TermsInfo{};
        lastError_.clear();
    }
    return start(creds, dataDir_);
}

}  // namespace telim
