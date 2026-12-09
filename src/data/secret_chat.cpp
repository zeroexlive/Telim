// Telim — secret chats. See secret_chat.h.

#include "data/secret_chat.h"

namespace telim::data {

namespace {

Json req(const char *type) {
    Json j = Json::makeObj();
    j.set("@type", Json::makeStr(type));
    return j;
}

}  // namespace

SecretChatState secretChatStateFromTl(const std::string &type) {
    if (type == "secretChatStatePending") return SecretChatState::Pending;
    if (type == "secretChatStateReady") return SecretChatState::Ready;
    if (type == "secretChatStateClosed") return SecretChatState::Closed;
    return SecretChatState::Unknown;
}

const char *secretChatStateName(SecretChatState s) {
    switch (s) {
        case SecretChatState::Pending: return "Pending";
        case SecretChatState::Ready: return "Ready";
        case SecretChatState::Closed: return "Closed";
        case SecretChatState::Unknown: return "Unknown";
    }
    return "Unknown";
}

std::optional<SecretChat> parseSecretChat(const Json &obj) {
    if (obj.tdType() != "secretChat") return std::nullopt;
    const Json *id = obj.find("id");
    if (!id) return std::nullopt;
    SecretChat sc;
    sc.id = (int32_t)id->asInt();
    if (const Json *u = obj.find("user_id")) sc.userId = u->asInt();
    if (const Json *st = obj.find("state"))
        sc.state = secretChatStateFromTl(st->tdType());
    if (const Json *ob = obj.find("is_outbound")) sc.outbound = ob->asBool();
    if (const Json *kh = obj.find("key_hash")) sc.keyHash = kh->asString();
    if (const Json *ly = obj.find("layer")) sc.layer = (int32_t)ly->asInt();
    return sc;
}

std::string secretChatEncryptionLabel(const SecretChat &sc) {
    switch (sc.state) {
        case SecretChatState::Ready:
            return "Secret chat — end-to-end encrypted";
        case SecretChatState::Pending:
            return "Secret chat — waiting for the other device to "
                   "accept (not encrypted yet)";
        case SecretChatState::Closed:
            return "Secret chat — closed";
        case SecretChatState::Unknown:
            return "Secret chat — encryption state unknown";
    }
    return "Secret chat — encryption state unknown";
}

std::string secretChatKeyFingerprint(const SecretChat &sc) {
    if (sc.keyHash.size() < 8) return "";
    return sc.keyHash.substr(0, 8);
}

Json buildCreateNewSecretChatRequest(int64_t userId) {
    Json r = req("createNewSecretChat");
    r.set("user_id", Json::makeInt(userId));
    return r;
}

Json buildGetSecretChatRequest(int32_t secretChatId) {
    Json r = req("getSecretChat");
    r.set("secret_chat_id", Json::makeInt(secretChatId));
    return r;
}

Json buildCloseSecretChatRequest(int32_t secretChatId) {
    Json r = req("closeSecretChat");
    r.set("secret_chat_id", Json::makeInt(secretChatId));
    return r;
}

}  // namespace telim::data
