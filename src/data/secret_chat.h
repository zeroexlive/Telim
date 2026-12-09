// Telim — secret chats (TDLib-only; tdesktop has none).
//
// Behaviour reference: tdesktop has NO secret chats anywhere in v7.5.1
// (review INDEX finding; `tde2e/` is conference-call E2E, not secret
// chats), so there is no Desktop UI to copy. The whole feature is
// TDLib's `createNewSecretChat` / `getSecretChat` / `closeSecretChat`
// (td_api.tl:15041, 12946, 17132 — all verified by grep against
// v1.8.71) plus the `secretChat` object (td_api.tl:3599) and the
// `chatTypeSecret` chat type (td_api.tl:4207) and `updateSecretChat`
// (td_api.tl:12049).
//
// Encryption honesty: TDLib reports the secret chat's state
// (secretChatStatePending / Ready / Closed, td_api.tl:3579-3585).
// Telim shows "end-to-end encrypted" ONLY for Ready. A Pending chat
// is shown as waiting for the other device, never as encrypted — the
// key exchange has not completed yet. The `key_hash` is the fingerprint
// of the exchanged key (TDLib JSON carries `bytes` as a base64 string);
// it is displayed truncated, never invented.

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "json.h"

namespace telim::data {

enum class SecretChatState { Unknown, Pending, Ready, Closed };

// One TDLib secret chat (td_api.tl:3599: id, user_id, state,
// is_outbound, key_hash, layer).
struct SecretChat {
    int32_t id = 0;      // secret_chat_id; the chat's type carries it
    int64_t userId = 0;  // the other user
    SecretChatState state = SecretChatState::Unknown;
    bool outbound = false;  // true when this device created the chat
    // Key fingerprint as received from TDLib (base64 of the key hash
    // bytes in the JSON interface); "" when TDLib sent none.
    std::string keyHash;
    int32_t layer = 0;  // secret-chat protocol layer
};

// Parse a TDLib `secretChat` object. Returns nullopt when the object
// is not a secretChat (wrong @type / missing id).
std::optional<SecretChat> parseSecretChat(const Json &obj);

// "secretChatStatePending" -> Pending, etc. Unknown for anything else.
SecretChatState secretChatStateFromTl(const std::string &type);

const char *secretChatStateName(SecretChatState s);

// Honest encryption label for the chat header / dialogs. Only Ready
// claims end-to-end encryption.
std::string secretChatEncryptionLabel(const SecretChat &sc);

// Short key fingerprint for display ("aB3d…9xQz" style): first 8 chars
// of the received hash, or "" when there is no hash to show.
std::string secretChatKeyFingerprint(const SecretChat &sc);

// --- TDLib request builders (pure; the caller sends them) -------------
// createNewSecretChat user_id:int53 = Chat (td_api.tl:15041).
Json buildCreateNewSecretChatRequest(int64_t userId);
// getSecretChat secret_chat_id:int32 = SecretChat (td_api.tl:12946).
Json buildGetSecretChatRequest(int32_t secretChatId);
// closeSecretChat secret_chat_id:int32 = Ok (td_api.tl:17132).
Json buildCloseSecretChatRequest(int32_t secretChatId);

}  // namespace telim::data
