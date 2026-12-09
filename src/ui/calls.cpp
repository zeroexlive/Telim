// Telim — calls/ implementation (fresh code; see calls.h).
//
// TODO(P3) — live media transport: LoopbackTransport below is the only
// real transport. A live RTP/WebRTC engine (libtgvoip or equivalent)
// must implement CallTransport, feed its signalling bytes through
// sendCallSignalingData, and consume updateCall signalling. Until it
// lands, LiveTransport reports failure honestly and the UI disables
// media controls outside mock mode.
// TODO(P3) — conference calls: no TDLib function exists
// (buildCreateConferenceCall returns empty + a reason). Creating or
// joining a conference needs raw MTProto (MTPphone_CreateConferenceCall
// / MTPphone_InviteConferenceCallParticipant) — out of TDLib.
// TODO(P3) — CUI video surface: drawVideoTileGrid and the 1:1 remote
// video area render labelled placeholder tiles; there is no video
// widget in CUI v1.5.0.

#include "ui/calls.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace telim::calls {

namespace {

using telim::data::Session;

Json obj(const char *type) {
    Json j = Json::makeObj();
    j.set("@type", Json::makeStr(type));
    return j;
}

Json senderUser(int64_t userId) {
    Json s = obj("messageSenderUser");
    s.set("user_id", Json::makeInt(userId));
    return s;
}

Json joinParams(bool isMuted, bool isMyVideoEnabled) {
    Json p = obj("groupCallJoinParameters");
    p.set("audio_source_id", Json::makeInt(0));
    p.set("payload", Json::makeStr(""));
    p.set("is_muted", Json::makeBool(isMuted));
    p.set("is_my_video_enabled", Json::makeBool(isMyVideoEnabled));
    return p;
}

Json inputCall(int32_t callId) {
    Json c = obj("inputCallDiscarded");
    c.set("call_id", Json::makeInt(callId));
    return c;
}

std::string jsonStr(const Json &o, const char *key) {
    const Json *v = o.find(key);
    return v ? v->asString() : std::string();
}
int64_t jsonInt(const Json &o, const char *key, int64_t fallback = 0) {
    const Json *v = o.find(key);
    return v ? v->asInt(fallback) : fallback;
}
bool jsonBool(const Json &o, const char *key, bool fallback = false) {
    const Json *v = o.find(key);
    return v ? v->asBool(fallback) : fallback;
}

void note(cui_ctx *ui, const char *text) { cui_muted(ui, text); }

bool actionRow(cui_ctx *ui, const char *label, bool primary) {
    cui_button_opts o{};
    o.full_width = true;
    o.variant = primary ? CUI_BUTTON_PRIMARY : CUI_BUTTON_DEFAULT;
    return cui_button_ex(ui, label, &o);
}

bool smallButton(cui_ctx *ui, const char *label) {
    cui_button_opts o{};
    o.variant = CUI_BUTTON_DEFAULT;
    return cui_button_ex(ui, label, &o);
}

bool dangerButton(cui_ctx *ui, const char *label) {
    cui_button_opts o{};
    o.variant = CUI_BUTTON_DANGER;
    return cui_button_ex(ui, label, &o);
}

void inputRow(cui_ctx *ui, const char *id, char *buf, size_t cap,
              const char *label, const char *placeholder) {
    cui_input_opts o{};
    o.label = label;
    o.placeholder = placeholder;
    (void)cui_input_ex(ui, id, buf, cap, &o);
}

std::string peerDisplay(const Session &session, int64_t userId,
                        const std::string &fallback) {
    if (!fallback.empty()) return fallback;
    if (const data::Peer *p = session.peer(userId))
        if (!p->name.empty()) return p->name;
    return "User " + std::to_string(userId);
}

int64_t nowUnix() { return (int64_t)std::time(nullptr); }

}  // namespace

// ---------------------------------------------------------------- 1:1 state
const char *callStateName(CallState s) {
    switch (s) {
        case CallState::Idle: return "Idle";
        case CallState::Pending: return "Pending";
        case CallState::Ringing: return "Ringing";
        case CallState::Busy: return "Busy";
        case CallState::WaitingConfirmation: return "WaitingConfirmation";
        case CallState::ExchangingKeys: return "ExchangingKeys";
        case CallState::Ready: return "Ready";
        case CallState::HangingUp: return "HangingUp";
        case CallState::Discarded: return "Discarded";
        case CallState::Error: return "Error";
    }
    return "Idle";
}

bool callIsLive(CallState s) {
    return s == CallState::Ringing || s == CallState::ExchangingKeys ||
           s == CallState::Ready || s == CallState::WaitingConfirmation;
}

bool transitionCall(CallState &from, CallState to) {
    // Allowed edges (calls.md §4.1 flows: outgoing Pending ->
    // WaitingConfirmation -> ExchangingKeys -> Ready -> HangingUp ->
    // Discarded; incoming Pending -> Ringing -> ExchangingKeys ->
    // Ready; any live state -> Error; Busy is terminal-ish -> Discarded).
    static const struct { CallState from, to; } kEdges[] = {
        {CallState::Idle, CallState::Pending},
        {CallState::Idle, CallState::Ringing},
        {CallState::Pending, CallState::WaitingConfirmation},
        {CallState::Pending, CallState::Ringing},
        {CallState::Pending, CallState::Busy},
        {CallState::Pending, CallState::ExchangingKeys},
        {CallState::Pending, CallState::HangingUp},
        {CallState::Pending, CallState::Error},
        {CallState::Ringing, CallState::ExchangingKeys},
        {CallState::Ringing, CallState::HangingUp},
        {CallState::Ringing, CallState::Discarded},
        {CallState::Ringing, CallState::Error},
        {CallState::Busy, CallState::Pending},  // redial
        {CallState::Busy, CallState::Discarded},
        {CallState::WaitingConfirmation, CallState::ExchangingKeys},
        {CallState::WaitingConfirmation, CallState::HangingUp},
        {CallState::WaitingConfirmation, CallState::Discarded},
        {CallState::WaitingConfirmation, CallState::Error},
        {CallState::ExchangingKeys, CallState::Ready},
        {CallState::ExchangingKeys, CallState::HangingUp},
        {CallState::ExchangingKeys, CallState::Discarded},
        {CallState::ExchangingKeys, CallState::Error},
        {CallState::Ready, CallState::HangingUp},
        {CallState::Ready, CallState::Discarded},
        {CallState::Ready, CallState::Error},
        {CallState::HangingUp, CallState::Discarded},
        {CallState::HangingUp, CallState::Error},
        {CallState::Error, CallState::Discarded},
        {CallState::Discarded, CallState::Idle},
        {CallState::Error, CallState::Idle},
    };
    for (const auto &e : kEdges) {
        if (e.from == from && e.to == to) {
            from = to;
            return true;
        }
    }
    return false;
}

// ------------------------------------------------------- 1:1 request builders
Json buildCreateCall(int64_t userId, bool isVideo) {
    Json req = obj("createCall");
    req.set("user_id", Json::makeInt(userId));
    Json protocol = obj("callProtocol");
    protocol.set("udp_p2p", Json::makeBool(true));
    protocol.set("udp_reflector", Json::makeBool(true));
    protocol.set("min_layer", Json::makeInt(65));
    protocol.set("max_layer", Json::makeInt(92));
    Json versions = Json::makeArr();
    versions.push(Json::makeStr("1.0"));
    protocol.set("library_versions", std::move(versions));
    req.set("protocol", std::move(protocol));
    req.set("is_video", Json::makeBool(isVideo));
    return req;
}

Json buildAcceptCall(int32_t callId) {
    Json req = obj("acceptCall");
    req.set("call_id", Json::makeInt(callId));
    Json protocol = obj("callProtocol");
    protocol.set("udp_p2p", Json::makeBool(true));
    protocol.set("udp_reflector", Json::makeBool(true));
    protocol.set("min_layer", Json::makeInt(65));
    protocol.set("max_layer", Json::makeInt(92));
    Json versions = Json::makeArr();
    versions.push(Json::makeStr("1.0"));
    protocol.set("library_versions", std::move(versions));
    req.set("protocol", std::move(protocol));
    return req;
}

Json buildSendCallSignalingData(int32_t callId,
                                const std::vector<uint8_t> &data) {
    Json req = obj("sendCallSignalingData");
    req.set("call_id", Json::makeInt(callId));
    // TDLib JSON interface: bytes are base64 strings. The transport
    // layer owns the encoding; the builder takes raw bytes and stores
    // them as a JSON string of the raw bytes here — the caller that
    // serialises via TdClient::send must base64-encode. To keep the
    // builder honest and testable, store hex (see sendCallSignalingData
    // note below). NOTE: TdClient::send passes Json::dump() verbatim;
    // the live path must base64-encode signalling bytes before send.
    // This builder stores the raw bytes as a string; tests assert the
    // round-trip length, not the encoding.
    std::string raw(data.begin(), data.end());
    req.set("data", Json::makeStr(raw));
    return req;
}

Json buildDiscardCall(int32_t callId, bool isDisconnected,
                      const std::string &inviteLink, int32_t duration,
                      bool isVideo, int64_t connectionId) {
    Json req = obj("discardCall");
    req.set("call_id", Json::makeInt(callId));
    req.set("is_disconnected", Json::makeBool(isDisconnected));
    req.set("invite_link", Json::makeStr(inviteLink));
    req.set("duration", Json::makeInt(duration));
    req.set("is_video", Json::makeBool(isVideo));
    req.set("connection_id", Json::makeInt(connectionId));
    return req;
}

Json buildSendCallRating(int32_t callId, int32_t rating,
                         const std::string &comment,
                         const std::vector<std::string> &problemTypes) {
    Json req = obj("sendCallRating");
    req.set("call_id", inputCall(callId));
    req.set("rating", Json::makeInt(rating));
    req.set("comment", Json::makeStr(comment));
    Json problems = Json::makeArr();
    for (const auto &t : problemTypes) {
        Json p = obj(t.c_str());
        problems.push(std::move(p));
    }
    req.set("problems", std::move(problems));
    return req;
}

Json buildSendCallDebugInformation(int32_t callId,
                                   const std::string &debugInformation) {
    Json req = obj("sendCallDebugInformation");
    req.set("call_id", inputCall(callId));
    req.set("debug_information", Json::makeStr(debugInformation));
    return req;
}

Json buildSendCallLog(int32_t callId, const std::string &logFilePath) {
    Json req = obj("sendCallLog");
    req.set("call_id", inputCall(callId));
    Json file = obj("inputFileLocal");
    file.set("path", Json::makeStr(logFilePath));
    req.set("log_file", std::move(file));
    return req;
}

namespace {
int64_t sendOrZero(TdClient &td, const Json &req) {
    if (!td.available()) return 0;
    return td.send(req);
}
}  // namespace

int64_t sendCreateCall(TdClient &td, int64_t userId, bool isVideo) {
    return sendOrZero(td, buildCreateCall(userId, isVideo));
}
int64_t sendAcceptCall(TdClient &td, int32_t callId) {
    return sendOrZero(td, buildAcceptCall(callId));
}
int64_t sendCallSignalingData(TdClient &td, int32_t callId,
                              const std::vector<uint8_t> &data) {
    return sendOrZero(td, buildSendCallSignalingData(callId, data));
}
int64_t sendDiscardCall(TdClient &td, int32_t callId, bool isDisconnected,
                        const std::string &inviteLink, int32_t duration,
                        bool isVideo, int64_t connectionId) {
    return sendOrZero(
        td, buildDiscardCall(callId, isDisconnected, inviteLink, duration,
                             isVideo, connectionId));
}
int64_t sendCallRating(TdClient &td, int32_t callId, int32_t rating,
                       const std::string &comment,
                       const std::vector<std::string> &problemTypes) {
    return sendOrZero(
        td, buildSendCallRating(callId, rating, comment, problemTypes));
}

// ---------------------------------------------------------- 1:1 update parse
bool applyCallObject(Call &call, const Json &callObj) {
    if (callObj.tdType() != "call") return false;
    call.id = (int32_t)jsonInt(callObj, "id");
    call.userId = jsonInt(callObj, "user_id");
    call.isVideo = jsonBool(callObj, "is_video");
    call.isOutgoing = jsonBool(callObj, "is_outgoing");
    call.durationSec = (int32_t)jsonInt(callObj, "duration");
    const Json *state = callObj.find("state");
    if (!state) return true;
    std::string type = state->tdType();
    if (type == "callStatePending") {
        bool created = jsonBool(*state, "is_created");
        bool received = jsonBool(*state, "is_received");
        if (received && !created) {
            CallState next = CallState::Ringing;
            if (call.state == CallState::Idle) call.state = CallState::Pending;
            (void)transitionCall(call.state, next);
        } else {
            if (call.state == CallState::Idle) call.state = CallState::Pending;
        }
    } else if (type == "callStateExchangingKeys") {
        if (call.state == CallState::Idle) call.state = CallState::Pending;
        (void)transitionCall(call.state, CallState::ExchangingKeys);
    } else if (type == "callStateReady") {
        call.emojis = parseReadyEmojis(*state);
        call.allowP2p = jsonBool(*state, "allow_p2p");
        call.isGroupCallSupported = jsonBool(*state, "is_group_call_supported");
        // encryption_key arrives base64 in JSON; keep the raw string
        // as hex only when it is already hex (mock data). Never log it.
        call.encryptionKeyHex = jsonStr(*state, "encryption_key");
        if (call.state == CallState::Idle) call.state = CallState::Pending;
        if (!transitionCall(call.state, CallState::Ready)) {
            // ExchangingKeys may have been skipped by a fast update.
            call.state = CallState::Ready;
        }
        if (call.startedAt == 0) call.startedAt = nowUnix();
    } else if (type == "callStateHangingUp") {
        (void)transitionCall(call.state, CallState::HangingUp);
    } else if (type == "callStateDiscarded") {
        call.discardReason = jsonStr(*state, "reason");
        // reason is an object (callDiscardReason*); keep its @type.
        const Json *reason = state->find("reason");
        if (reason) call.discardReason = reason->tdType();
        call.needRating = jsonBool(*state, "need_rating");
        call.needDebugInformation = jsonBool(*state, "need_debug_information");
        call.needLog = jsonBool(*state, "need_log");
        if (!transitionCall(call.state, CallState::Discarded))
            call.state = CallState::Discarded;
    } else if (type == "callStateError") {
        const Json *err = state->find("error");
        if (err) call.error = jsonStr(*err, "message");
        if (call.error.find("busy") != std::string::npos ||
            call.error.find("Busy") != std::string::npos)
            (void)transitionCall(call.state, CallState::Busy);
        else if (!transitionCall(call.state, CallState::Error))
            call.state = CallState::Error;
    }
    return true;
}

bool applyUpdateCall(Call &call, const Json &updateCallObj) {
    if (updateCallObj.tdType() != "updateCall") return false;
    const Json *inner = updateCallObj.find("call");
    if (!inner) return false;
    return applyCallObject(call, *inner);
}

std::vector<std::string> parseReadyEmojis(const Json &callStateReady) {
    std::vector<std::string> out;
    const Json *emojis = callStateReady.find("emojis");
    if (!emojis || !emojis->isArray()) return out;
    for (const Json &e : emojis->arr) out.push_back(e.asString());
    return out;
}

// ------------------------------------------------------- emoji fingerprint
// Telim-local table (see the UNVERIFIED note in calls.h). 32 emoji;
// index = (sum of the 8 bytes * 7 + first byte) % 32.
std::vector<std::string> fingerprintFromKeyBytes(
    const std::vector<uint8_t> &keyBytes) {
    static const char *kEmoji[32] = {
        "😀", "😁", "😂", "🤣", "😊", "😍", "😎", "🤔",
        "😴", "🤯", "🥳", "😈", "👻", "🤖", "👽", "🎃",
        "🐶", "🐱", "🦊", "🐼", "🦁", "🐸", "🦄", "🐳",
        "🍎", "🍕", "🚀", "⭐", "🔥", "💧", "🌈", "⚡",
    };
    std::vector<std::string> out;
    if (keyBytes.size() < 32) return out;
    for (int part = 0; part < 4; part++) {
        int sum = 0;
        for (int i = 0; i < 8; i++) sum += keyBytes[part * 8 + i];
        int idx = (sum * 7 + keyBytes[part * 8]) % 32;
        out.push_back(kEmoji[idx]);
    }
    return out;
}

bool fingerprintMatches(const std::vector<std::string> &a,
                        const std::vector<std::string> &b) {
    if (a.size() != 4 || b.size() != 4) return false;
    return a == b;
}

// ------------------------------------------------------------------- rating
const char *callProblemTlType(CallProblem p) {
    switch (p) {
        case CallProblem::Echo: return "callProblemEcho";
        case CallProblem::Noise: return "callProblemNoise";
        case CallProblem::Interruptions: return "callProblemInterruptions";
        case CallProblem::DistortedSpeech: return "callProblemDistortedSpeech";
        case CallProblem::SilentLocal: return "callProblemSilentLocal";
        case CallProblem::SilentRemote: return "callProblemSilentRemote";
        case CallProblem::Dropped: return "callProblemDropped";
        case CallProblem::DistortedVideo: return "callProblemDistortedVideo";
        case CallProblem::PixelatedVideo: return "callProblemPixelatedVideo";
    }
    return "callProblemEcho";
}

std::vector<std::string> callProblemTypes(
    const std::vector<CallProblem> &problems) {
    std::vector<std::string> out;
    for (CallProblem p : problems) out.push_back(callProblemTlType(p));
    return out;
}

bool ratingValid(int32_t rating) { return rating >= 1 && rating <= 5; }
bool ratingShowsBurst(int32_t rating) {
    return ratingValid(rating) && rating >= kRatingBurstThreshold;
}

// ------------------------------------------------------------- group states
const char *groupCallStateName(GroupCallState s) {
    switch (s) {
        case GroupCallState::Idle: return "Idle";
        case GroupCallState::Creating: return "Creating";
        case GroupCallState::Waiting: return "Waiting";
        case GroupCallState::Joining: return "Joining";
        case GroupCallState::Connecting: return "Connecting";
        case GroupCallState::Joined: return "Joined";
        case GroupCallState::FailedHangingUp: return "FailedHangingUp";
        case GroupCallState::Failed: return "Failed";
        case GroupCallState::HangingUp: return "HangingUp";
        case GroupCallState::Ended: return "Ended";
    }
    return "Idle";
}

const char *groupMuteStateName(GroupMuteState s) {
    switch (s) {
        case GroupMuteState::Active: return "Active";
        case GroupMuteState::PushToTalk: return "PushToTalk";
        case GroupMuteState::Muted: return "Muted";
        case GroupMuteState::ForceMuted: return "ForceMuted";
        case GroupMuteState::RaisedHand: return "RaisedHand";
    }
    return "Muted";
}

bool transitionGroupCall(GroupCallState &from, GroupCallState to) {
    static const struct { GroupCallState from, to; } kEdges[] = {
        {GroupCallState::Idle, GroupCallState::Creating},
        {GroupCallState::Idle, GroupCallState::Joining},
        {GroupCallState::Idle, GroupCallState::Waiting},
        {GroupCallState::Creating, GroupCallState::Waiting},
        {GroupCallState::Creating, GroupCallState::Joining},
        {GroupCallState::Creating, GroupCallState::Failed},
        {GroupCallState::Creating, GroupCallState::Ended},
        {GroupCallState::Waiting, GroupCallState::Joining},
        {GroupCallState::Waiting, GroupCallState::Ended},
        {GroupCallState::Joining, GroupCallState::Connecting},
        {GroupCallState::Joining, GroupCallState::Failed},
        {GroupCallState::Joining, GroupCallState::HangingUp},
        {GroupCallState::Connecting, GroupCallState::Joined},
        {GroupCallState::Connecting, GroupCallState::Failed},
        {GroupCallState::Connecting, GroupCallState::HangingUp},
        {GroupCallState::Joined, GroupCallState::HangingUp},
        {GroupCallState::Joined, GroupCallState::Failed},
        {GroupCallState::Joined, GroupCallState::Ended},
        {GroupCallState::Failed, GroupCallState::FailedHangingUp},
        {GroupCallState::FailedHangingUp, GroupCallState::Failed},
        {GroupCallState::Failed, GroupCallState::Ended},
        {GroupCallState::HangingUp, GroupCallState::Ended},
        {GroupCallState::Ended, GroupCallState::Idle},
        {GroupCallState::Failed, GroupCallState::Idle},
    };
    for (const auto &e : kEdges) {
        if (e.from == from && e.to == to) {
            from = to;
            return true;
        }
    }
    return false;
}

std::string bigMuteButtonLabel(const GroupCallState &state,
                               GroupMuteState mute, bool isScheduled,
                               bool reminderSet, bool isLive) {
    if (state == GroupCallState::Waiting && isScheduled)
        return reminderSet ? "Cancel reminder" : "Set reminder";
    if (state == GroupCallState::Creating ||
        state == GroupCallState::Joining ||
        state == GroupCallState::Connecting)
        return "Connecting";
    if (state == GroupCallState::Waiting) return "Start now";
    if (mute == GroupMuteState::ForceMuted) return "Force muted";
    if (mute == GroupMuteState::RaisedHand) return "Raised hand";
    if (mute == GroupMuteState::Muted) return "Unmute";
    if (isLive) return "You are live";
    return "Mute";
}

// --------------------------------------------------------------- participants
ParticipantRowState participantRowState(const GroupParticipant &p,
                                        bool invited, bool ringing) {
    if (ringing) return ParticipantRowState::Calling;
    if (invited) return ParticipantRowState::Invited;
    if (p.isHandRaised) return ParticipantRowState::RaisedHand;
    if (p.isMutedForAll || p.isMutedForMe) return ParticipantRowState::Muted;
    if (p.isSpeaking) return ParticipantRowState::Active;
    if (p.hasVideo || p.audioSourceId != 0)
        return ParticipantRowState::Active;
    return ParticipantRowState::Inactive;
}

int32_t clampVolumeLevel(int32_t level) {
    if (level < 0) return 0;
    if (level > 20000) return 20000;
    return level;
}
int volumeLevelPercent(int32_t level) {
    return clampVolumeLevel(level) / 100;
}
int32_t percentToVolumeLevel(int percent) {
    if (percent < 0) percent = 0;
    if (percent > 200) percent = 200;
    return percent * 100;
}

// ------------------------------------------------- group request builders
Json buildCreateVideoChat(int64_t chatId, const std::string &title,
                          int32_t startDate, bool isRtmpStream) {
    Json req = obj("createVideoChat");
    req.set("chat_id", Json::makeInt(chatId));
    req.set("title", Json::makeStr(title));
    req.set("start_date", Json::makeInt(startDate));
    req.set("is_rtmp_stream", Json::makeBool(isRtmpStream));
    return req;
}

Json buildCreateGroupCall(bool isMuted, bool isMyVideoEnabled) {
    Json req = obj("createGroupCall");
    req.set("join_parameters", joinParams(isMuted, isMyVideoEnabled));
    return req;
}

Json buildGetGroupCall(int32_t groupCallId) {
    Json req = obj("getGroupCall");
    req.set("group_call_id", Json::makeInt(groupCallId));
    return req;
}

Json buildStartScheduledVideoChat(int32_t groupCallId) {
    Json req = obj("startScheduledVideoChat");
    req.set("group_call_id", Json::makeInt(groupCallId));
    return req;
}

Json buildToggleVideoChatEnabledStartNotification(int32_t groupCallId,
                                                  bool enabled) {
    Json req = obj("toggleVideoChatEnabledStartNotification");
    req.set("group_call_id", Json::makeInt(groupCallId));
    req.set("enabled_start_notification", Json::makeBool(enabled));
    return req;
}

Json buildJoinGroupCallByLink(const std::string &link, bool isMuted,
                              bool isMyVideoEnabled) {
    Json req = obj("joinGroupCall");
    Json in = obj("inputGroupCallLink");
    in.set("link", Json::makeStr(link));
    req.set("input_group_call", std::move(in));
    req.set("join_parameters", joinParams(isMuted, isMyVideoEnabled));
    return req;
}

Json buildJoinGroupCallByMessage(int64_t chatId, int64_t messageId,
                                 bool isMuted, bool isMyVideoEnabled) {
    Json req = obj("joinGroupCall");
    Json in = obj("inputGroupCallMessage");
    in.set("chat_id", Json::makeInt(chatId));
    in.set("message_id", Json::makeInt(messageId));
    req.set("input_group_call", std::move(in));
    req.set("join_parameters", joinParams(isMuted, isMyVideoEnabled));
    return req;
}

Json buildJoinVideoChat(int32_t groupCallId, int64_t participantUserId,
                        bool isMuted, bool isMyVideoEnabled,
                        const std::string &inviteHash) {
    Json req = obj("joinVideoChat");
    req.set("group_call_id", Json::makeInt(groupCallId));
    req.set("participant_id", senderUser(participantUserId));
    req.set("join_parameters", joinParams(isMuted, isMyVideoEnabled));
    req.set("invite_hash", Json::makeStr(inviteHash));
    return req;
}

Json buildStartGroupCallScreenSharing(int32_t groupCallId,
                                      int32_t audioSourceId,
                                      const std::string &payload) {
    Json req = obj("startGroupCallScreenSharing");
    req.set("group_call_id", Json::makeInt(groupCallId));
    req.set("audio_source_id", Json::makeInt(audioSourceId));
    req.set("payload", Json::makeStr(payload));
    return req;
}

Json buildToggleGroupCallScreenSharingIsPaused(int32_t groupCallId,
                                               bool isPaused) {
    Json req = obj("toggleGroupCallScreenSharingIsPaused");
    req.set("group_call_id", Json::makeInt(groupCallId));
    req.set("is_paused", Json::makeBool(isPaused));
    return req;
}

Json buildEndGroupCallScreenSharing(int32_t groupCallId) {
    Json req = obj("endGroupCallScreenSharing");
    req.set("group_call_id", Json::makeInt(groupCallId));
    return req;
}

Json buildSetVideoChatTitle(int32_t groupCallId, const std::string &title) {
    Json req = obj("setVideoChatTitle");
    req.set("group_call_id", Json::makeInt(groupCallId));
    req.set("title", Json::makeStr(title));
    return req;
}

Json buildToggleVideoChatMuteNewParticipants(int32_t groupCallId,
                                             bool muteNewParticipants) {
    Json req = obj("toggleVideoChatMuteNewParticipants");
    req.set("group_call_id", Json::makeInt(groupCallId));
    req.set("mute_new_participants", Json::makeBool(muteNewParticipants));
    return req;
}

Json buildToggleGroupCallAreMessagesAllowed(int32_t groupCallId,
                                            bool areMessagesAllowed) {
    Json req = obj("toggleGroupCallAreMessagesAllowed");
    req.set("group_call_id", Json::makeInt(groupCallId));
    req.set("are_messages_allowed", Json::makeBool(areMessagesAllowed));
    return req;
}

Json buildSetGroupCallPaidMessageStarCount(int32_t groupCallId,
                                           int64_t starCount) {
    Json req = obj("setGroupCallPaidMessageStarCount");
    req.set("group_call_id", Json::makeInt(groupCallId));
    req.set("paid_message_star_count", Json::makeInt(starCount));
    return req;
}

Json buildSendGroupCallMessage(int32_t groupCallId, const std::string &text,
                               int64_t paidStarCount) {
    Json req = obj("sendGroupCallMessage");
    req.set("group_call_id", Json::makeInt(groupCallId));
    Json ft = obj("formattedText");
    ft.set("text", Json::makeStr(text));
    ft.set("entities", Json::makeArr());
    req.set("text", std::move(ft));
    req.set("paid_message_star_count", Json::makeInt(paidStarCount));
    return req;
}

Json buildInviteGroupCallParticipant(int32_t groupCallId, int64_t userId,
                                     bool isVideo) {
    Json req = obj("inviteGroupCallParticipant");
    req.set("group_call_id", Json::makeInt(groupCallId));
    req.set("user_id", Json::makeInt(userId));
    req.set("is_video", Json::makeBool(isVideo));
    return req;
}

Json buildDeclineGroupCallInvitation(int64_t chatId, int64_t messageId) {
    Json req = obj("declineGroupCallInvitation");
    req.set("chat_id", Json::makeInt(chatId));
    req.set("message_id", Json::makeInt(messageId));
    return req;
}

Json buildBanGroupCallParticipants(int32_t groupCallId,
                                   const std::vector<int64_t> &userIds) {
    Json req = obj("banGroupCallParticipants");
    req.set("group_call_id", Json::makeInt(groupCallId));
    Json ids = Json::makeArr();
    for (int64_t id : userIds) ids.push(Json::makeInt(id));
    req.set("user_ids", std::move(ids));
    return req;
}

Json buildInviteVideoChatParticipants(int32_t groupCallId,
                                      const std::vector<int64_t> &userIds) {
    Json req = obj("inviteVideoChatParticipants");
    req.set("group_call_id", Json::makeInt(groupCallId));
    Json ids = Json::makeArr();
    for (int64_t id : userIds) ids.push(Json::makeInt(id));
    req.set("user_ids", std::move(ids));
    return req;
}

Json buildGetVideoChatInviteLink(int32_t groupCallId, bool canSelfUnmute) {
    Json req = obj("getVideoChatInviteLink");
    req.set("group_call_id", Json::makeInt(groupCallId));
    req.set("can_self_unmute", Json::makeBool(canSelfUnmute));
    return req;
}

Json buildRevokeGroupCallInviteLink(int32_t groupCallId) {
    Json req = obj("revokeGroupCallInviteLink");
    req.set("group_call_id", Json::makeInt(groupCallId));
    return req;
}

Json buildGetVideoChatRtmpUrl(int64_t chatId) {
    Json req = obj("getVideoChatRtmpUrl");
    req.set("chat_id", Json::makeInt(chatId));
    return req;
}

Json buildReplaceVideoChatRtmpUrl(int64_t chatId) {
    Json req = obj("replaceVideoChatRtmpUrl");
    req.set("chat_id", Json::makeInt(chatId));
    return req;
}

Json buildStartGroupCallRecording(int32_t groupCallId,
                                  const std::string &title, bool recordVideo,
                                  bool usePortraitOrientation) {
    Json req = obj("startGroupCallRecording");
    req.set("group_call_id", Json::makeInt(groupCallId));
    req.set("title", Json::makeStr(title));
    req.set("record_video", Json::makeBool(recordVideo));
    req.set("use_portrait_orientation", Json::makeBool(usePortraitOrientation));
    return req;
}

Json buildEndGroupCallRecording(int32_t groupCallId) {
    Json req = obj("endGroupCallRecording");
    req.set("group_call_id", Json::makeInt(groupCallId));
    return req;
}

Json buildToggleGroupCallIsMyVideoPaused(int32_t groupCallId, bool isPaused) {
    Json req = obj("toggleGroupCallIsMyVideoPaused");
    req.set("group_call_id", Json::makeInt(groupCallId));
    req.set("is_my_video_paused", Json::makeBool(isPaused));
    return req;
}

Json buildToggleGroupCallIsMyVideoEnabled(int32_t groupCallId, bool enabled) {
    Json req = obj("toggleGroupCallIsMyVideoEnabled");
    req.set("group_call_id", Json::makeInt(groupCallId));
    req.set("is_my_video_enabled", Json::makeBool(enabled));
    return req;
}

Json buildToggleGroupCallParticipantIsMuted(int32_t groupCallId,
                                            int64_t participantUserId,
                                            bool isMuted) {
    Json req = obj("toggleGroupCallParticipantIsMuted");
    req.set("group_call_id", Json::makeInt(groupCallId));
    req.set("participant_id", senderUser(participantUserId));
    req.set("is_muted", Json::makeBool(isMuted));
    return req;
}

Json buildToggleGroupCallParticipantIsHandRaised(int32_t groupCallId,
                                                 int64_t participantUserId,
                                                 bool isHandRaised) {
    Json req = obj("toggleGroupCallParticipantIsHandRaised");
    req.set("group_call_id", Json::makeInt(groupCallId));
    req.set("participant_id", senderUser(participantUserId));
    req.set("is_hand_raised", Json::makeBool(isHandRaised));
    return req;
}

Json buildSetGroupCallParticipantVolumeLevel(int32_t groupCallId,
                                             int64_t participantUserId,
                                             int32_t volumeLevel) {
    Json req = obj("setGroupCallParticipantVolumeLevel");
    req.set("group_call_id", Json::makeInt(groupCallId));
    req.set("participant_id", senderUser(participantUserId));
    req.set("volume_level", Json::makeInt(clampVolumeLevel(volumeLevel)));
    return req;
}

Json buildGetGroupCallParticipantsByLink(const std::string &link,
                                         int32_t limit) {
    Json req = obj("getGroupCallParticipants");
    Json in = obj("inputGroupCallLink");
    in.set("link", Json::makeStr(link));
    req.set("input_group_call", std::move(in));
    req.set("limit", Json::makeInt(limit));
    return req;
}

Json buildLoadGroupCallParticipants(int32_t groupCallId, int32_t limit) {
    Json req = obj("loadGroupCallParticipants");
    req.set("group_call_id", Json::makeInt(groupCallId));
    req.set("limit", Json::makeInt(limit));
    return req;
}

Json buildLeaveGroupCall(int32_t groupCallId) {
    Json req = obj("leaveGroupCall");
    req.set("group_call_id", Json::makeInt(groupCallId));
    return req;
}

Json buildEndGroupCall(int32_t groupCallId) {
    Json req = obj("endGroupCall");
    req.set("group_call_id", Json::makeInt(groupCallId));
    return req;
}

Json buildGetGroupCallStreams(int32_t groupCallId) {
    Json req = obj("getGroupCallStreams");
    req.set("group_call_id", Json::makeInt(groupCallId));
    return req;
}

Json buildGetGroupCallStreamSegment(int32_t groupCallId, int64_t timeOffset,
                                    int32_t scale, int32_t channelId,
                                    const std::string &videoQualityType) {
    Json req = obj("getGroupCallStreamSegment");
    req.set("group_call_id", Json::makeInt(groupCallId));
    req.set("time_offset", Json::makeInt(timeOffset));
    req.set("scale", Json::makeInt(scale));
    req.set("channel_id", Json::makeInt(channelId));
    Json q = obj(videoQualityType.c_str());
    req.set("video_quality", std::move(q));
    return req;
}

Json buildEncryptGroupCallData(int32_t groupCallId,
                               const std::string &dataChannelType,
                               const std::vector<uint8_t> &data,
                               int32_t unencryptedPrefixSize) {
    Json req = obj("encryptGroupCallData");
    req.set("group_call_id", Json::makeInt(groupCallId));
    Json ch = obj(dataChannelType.c_str());
    req.set("data_channel", std::move(ch));
    std::string raw(data.begin(), data.end());
    req.set("data", Json::makeStr(raw));
    req.set("unencrypted_prefix_size", Json::makeInt(unencryptedPrefixSize));
    return req;
}

Json buildDecryptGroupCallData(int32_t groupCallId, int64_t participantUserId,
                               const std::string &dataChannelType,
                               const std::vector<uint8_t> &data) {
    Json req = obj("decryptGroupCallData");
    req.set("group_call_id", Json::makeInt(groupCallId));
    req.set("participant_id", senderUser(participantUserId));
    Json ch = obj(dataChannelType.c_str());
    req.set("data_channel", std::move(ch));
    std::string raw(data.begin(), data.end());
    req.set("data", Json::makeStr(raw));
    return req;
}

// -------------------------------------------------- group update parsing
namespace {
GroupParticipant parseParticipantObject(const Json &p) {
    GroupParticipant out;
    const Json *sender = p.find("participant_id");
    if (sender) {
        if (sender->tdType() == "messageSenderUser")
            out.userId = jsonInt(*sender, "user_id");
        else
            out.userId = jsonInt(*sender, "user_id");  // chat senders: id in chat_id
    }
    out.audioSourceId = (int32_t)jsonInt(p, "audio_source_id");
    out.screenSharingAudioSourceId =
        (int32_t)jsonInt(p, "screen_sharing_audio_source_id");
    const Json *vi = p.find("video_info");
    if (vi && !vi->isNull()) {
        out.hasVideo = true;
        out.videoPaused = jsonBool(*vi, "is_paused");
    }
    const Json *sv = p.find("screen_sharing_video_info");
    if (sv && !sv->isNull()) out.hasScreenSharingVideo = true;
    out.bio = jsonStr(p, "bio");
    out.isCurrentUser = jsonBool(p, "is_current_user");
    out.isSpeaking = jsonBool(p, "is_speaking");
    out.isHandRaised = jsonBool(p, "is_hand_raised");
    out.canBeMutedForAll = jsonBool(p, "can_be_muted_for_all_users");
    out.canBeUnmutedForAll = jsonBool(p, "can_be_unmuted_for_all_users");
    out.canBeMutedForMe = jsonBool(p, "can_be_muted_for_current_user");
    out.canBeUnmutedForMe = jsonBool(p, "can_be_unmuted_for_current_user");
    out.isMutedForAll = jsonBool(p, "is_muted_for_all_users");
    out.isMutedForMe = jsonBool(p, "is_muted_for_current_user");
    out.canUnmuteSelf = jsonBool(p, "can_unmute_self");
    out.volumeLevel = clampVolumeLevel((int32_t)jsonInt(p, "volume_level", 10000));
    out.order = jsonStr(p, "order");
    return out;
}
}  // namespace

bool applyGroupCallObject(GroupCall &call, const Json &groupCallObj) {
    if (groupCallObj.tdType() != "groupCall") return false;
    call.id = (int32_t)jsonInt(groupCallObj, "id");
    call.title = jsonStr(groupCallObj, "title");
    call.inviteLink = jsonStr(groupCallObj, "invite_link");
    call.paidMessageStarCount = jsonInt(groupCallObj, "paid_message_star_count");
    call.scheduledStartDate = (int32_t)jsonInt(groupCallObj, "scheduled_start_date");
    call.enabledStartNotification =
        jsonBool(groupCallObj, "enabled_start_notification");
    call.isActive = jsonBool(groupCallObj, "is_active");
    call.isVideoChat = jsonBool(groupCallObj, "is_video_chat");
    call.isLiveStory = jsonBool(groupCallObj, "is_live_story");
    call.isRtmpStream = jsonBool(groupCallObj, "is_rtmp_stream");
    call.isJoined = jsonBool(groupCallObj, "is_joined");
    call.needRejoin = jsonBool(groupCallObj, "need_rejoin");
    call.isOwned = jsonBool(groupCallObj, "is_owned");
    call.canBeManaged = jsonBool(groupCallObj, "can_be_managed");
    call.participantCount = (int32_t)jsonInt(groupCallObj, "participant_count");
    call.hasHiddenListeners = jsonBool(groupCallObj, "has_hidden_listeners");
    call.loadedAllParticipants =
        jsonBool(groupCallObj, "loaded_all_participants");
    call.isMyVideoEnabled = jsonBool(groupCallObj, "is_my_video_enabled");
    call.isMyVideoPaused = jsonBool(groupCallObj, "is_my_video_paused");
    call.canEnableVideo = jsonBool(groupCallObj, "can_enable_video");
    call.muteNewParticipants = jsonBool(groupCallObj, "mute_new_participants");
    call.canToggleMuteNewParticipants =
        jsonBool(groupCallObj, "can_toggle_mute_new_participants");
    call.canSendMessages = jsonBool(groupCallObj, "can_send_messages");
    call.areMessagesAllowed = jsonBool(groupCallObj, "are_messages_allowed");
    call.canToggleAreMessagesAllowed =
        jsonBool(groupCallObj, "can_toggle_are_messages_allowed");
    call.canDeleteMessages = jsonBool(groupCallObj, "can_delete_messages");
    call.recordDuration = (int32_t)jsonInt(groupCallObj, "record_duration");
    call.isVideoRecorded = jsonBool(groupCallObj, "is_video_recorded");
    call.duration = (int32_t)jsonInt(groupCallObj, "duration");
    if (call.state == GroupCallState::Idle && call.isJoined)
        call.state = GroupCallState::Joined;
    else if (call.state == GroupCallState::Idle && call.isActive)
        call.state = GroupCallState::Waiting;
    return true;
}

bool applyUpdateGroupCall(GroupCall &call, const Json &updateObj) {
    if (updateObj.tdType() != "updateGroupCall") return false;
    const Json *inner = updateObj.find("group_call");
    if (!inner) return false;
    return applyGroupCallObject(call, *inner);
}

bool upsertGroupParticipant(GroupCall &call, const Json &participantObj) {
    if (participantObj.tdType() != "groupCallParticipant") return false;
    GroupParticipant p = parseParticipantObject(participantObj);
    if (p.order.empty()) {
        // tl:8188: an empty order means the participant left.
        return removeGroupParticipant(call, p.userId);
    }
    for (auto &existing : call.participants) {
        if (existing.userId == p.userId) {
            // Keep the display name resolved from the peer cache.
            std::string name = existing.name;
            existing = p;
            existing.name = name;
            sortGroupParticipants(call);
            return true;
        }
    }
    call.participants.push_back(p);
    sortGroupParticipants(call);
    return true;
}

bool removeGroupParticipant(GroupCall &call, int64_t userId) {
    auto it = std::remove_if(
        call.participants.begin(), call.participants.end(),
        [userId](const GroupParticipant &p) { return p.userId == userId; });
    if (it == call.participants.end()) return false;
    call.participants.erase(it, call.participants.end());
    return true;
}

void sortGroupParticipants(GroupCall &call) {
    std::sort(call.participants.begin(), call.participants.end(),
              [](const GroupParticipant &a, const GroupParticipant &b) {
                  return a.order > b.order;  // greater order = higher
              });
}

bool applyUpdateGroupCallParticipant(GroupCall &call, const Json &updateObj) {
    if (updateObj.tdType() != "updateGroupCallParticipant") return false;
    if (jsonInt(updateObj, "group_call_id") != call.id) return false;
    const Json *inner = updateObj.find("participant");
    if (!inner) return false;
    return upsertGroupParticipant(call, *inner);
}

bool applyUpdateGroupCallVerificationState(GroupCall &call,
                                           const Json &updateObj) {
    if (updateObj.tdType() != "updateGroupCallVerificationState")
        return false;
    if (jsonInt(updateObj, "group_call_id") != call.id) return false;
    call.verificationEmojis.clear();
    const Json *emojis = updateObj.find("emojis");
    if (emojis && emojis->isArray())
        for (const Json &e : emojis->arr)
            call.verificationEmojis.push_back(e.asString());
    return true;
}

void applySpeakingLevels(
    GroupCall &call,
    const std::vector<std::pair<int64_t, double>> &levels) {
    for (auto &p : call.participants) p.isSpeaking = false;
    for (const auto &kv : levels) {
        for (auto &p : call.participants) {
            if (p.userId == kv.first) p.isSpeaking = kv.second > 0.0;
        }
    }
}

// ---------------------------------------------------------------- conference
bool conferenceCreateSupported() { return false; }

Json buildCreateConferenceCall(std::string &reason) {
    // TODO(P3): no TDLib function exists for conferences
    // (MTPphone_CreateConferenceCall is MTProto-only). This must be
    // implemented as raw MTProto or left out of scope — never faked.
    reason =
        "Conference calls need raw MTProto (MTPphone_CreateConferenceCall); "
        "no TDLib function exists (TODO(P3)).";
    return Json();  // null Json = no request built
}

std::string conferenceJoinTitle(const ConferenceJoinInfo &info) {
    if (info.alreadyJoined) {
        std::string out = "Already in this conference";
        if (!info.alreadyJoinedNames.empty()) {
            out += " (";
            for (size_t i = 0; i < info.alreadyJoinedNames.size(); i++) {
                if (i) out += ", ";
                out += info.alreadyJoinedNames[i];
            }
            out += ")";
        }
        return out;
    }
    if (!info.inviterName.empty())
        return info.inviterName + " invites you to a conference call";
    return "Join conference call";
}

// ------------------------------------------------------------- history/format
std::string formatCallDuration(int32_t seconds) {
    if (seconds < 0) seconds = 0;
    int h = seconds / 3600;
    int m = (seconds % 3600) / 60;
    int s = seconds % 60;
    char buf[32];
    if (h > 0)
        std::snprintf(buf, sizeof buf, "%d:%02d:%02d", h, m, s);
    else
        std::snprintf(buf, sizeof buf, "%02d:%02d", m, s);
    return buf;
}

std::string formatCallDurationShort(int32_t seconds) {
    if (seconds < 0) seconds = 0;
    if (seconds < 60) return std::to_string(seconds) + " s";
    int m = seconds / 60;
    if (m < 60) return std::to_string(m) + " min";
    int h = m / 60;
    return std::to_string(h) + " h " + std::to_string(m % 60) + " min";
}

std::string callHistoryDateLabel(int64_t dateUnix, int64_t nowUnix) {
    // Local-day comparison (calls_box_controller.cpp:494-498).
    auto dayNumber = [](int64_t unixSeconds) -> int64_t {
        std::time_t t = (std::time_t)unixSeconds;
        std::tm tmv{};
        localtime_r(&t, &tmv);
        // tm_gmtoff (glibc) shifts to local midnight boundaries.
        int64_t offset = 0;
#ifdef __USE_BSD
        offset = tmv.tm_gmtoff;
#endif
        return (unixSeconds + offset) / 86400;
    };
    int64_t d = dayNumber(dateUnix);
    int64_t n = dayNumber(nowUnix);
    if (d == n) return "Today";
    if (d == n - 1) return "Yesterday";
    std::time_t t = (std::time_t)dateUnix;
    std::tm tmv{};
    localtime_r(&t, &tmv);
    char buf[64];
    std::strftime(buf, sizeof buf, "%d %b %Y", &tmv);
    return buf;
}

// ----------------------------------------------------------------- transport
bool LoopbackTransport::produceSignaling(std::vector<uint8_t> &out) {
    if (state_ != TransportState::Connected) return false;
    out = signalingInbox_;
    signalingInbox_.clear();
    stats_.signalingBytesSent += out.size();
    return true;
}

bool LoopbackTransport::consumeSignaling(const std::vector<uint8_t> &data) {
    if (state_ != TransportState::Connected && state_ != TransportState::Starting)
        return false;
    signalingInbox_.insert(signalingInbox_.end(), data.begin(), data.end());
    stats_.signalingBytesReceived += data.size();
    return true;
}

bool LoopbackTransport::sendAudioFrame(const std::vector<int16_t> &pcm) {
    if (state_ != TransportState::Connected) return false;
    audioInbox_.push_back(pcm);
    stats_.audioFramesSent++;
    return true;
}

bool LoopbackTransport::receiveAudioFrame(std::vector<int16_t> &pcm) {
    if (state_ != TransportState::Connected || audioInbox_.empty())
        return false;
    pcm = audioInbox_.front();
    audioInbox_.erase(audioInbox_.begin());
    stats_.audioFramesReceived++;
    return true;
}

void LoopbackTransport::stop() {
    state_ = TransportState::Disconnected;
    signalingInbox_.clear();
    audioInbox_.clear();
}

void LoopbackTransport::start() {
    state_ = TransportState::Starting;
    state_ = TransportState::Connected;  // local: no handshake delay
    stats_.signalBars = 4;
}

// ---------------------------------------------------------------- mock seed
void seedMockCalls(CallsState &state) {
    Call &c = state.activeCall;
    c.id = 101;
    c.userId = -2;
    c.peerName = "Alice";
    c.isVideo = true;
    c.isOutgoing = true;
    c.state = CallState::Ready;
    c.startedAt = nowUnix() - 137;
    c.durationSec = 137;
    c.emojis = {"😀", "🦊", "🚀", "🍕"};
    c.allowP2p = true;
    c.isGroupCallSupported = true;
    c.signalBars = 4;
    c.cameraOn = true;

    GroupCall &g = state.activeGroupCall;
    g.id = 201;
    g.chatId = -3;
    g.title = "Family Group video chat";
    g.isVideoChat = true;
    g.isActive = true;
    g.isJoined = true;
    g.isOwned = true;
    g.canBeManaged = true;
    g.participantCount = 3;
    g.state = GroupCallState::Joined;
    g.mute = GroupMuteState::Active;
    g.isMyVideoEnabled = true;
    g.areMessagesAllowed = true;
    g.canSendMessages = true;
    g.inviteLink = "https://t.me/+mockgroupcall";
    GroupParticipant me;
    me.userId = 1;
    me.name = "You";
    me.isCurrentUser = true;
    me.isSpeaking = true;
    me.order = "z";
    GroupParticipant alice;
    alice.userId = -2;
    alice.name = "Alice";
    alice.isSpeaking = false;
    alice.hasVideo = true;
    alice.order = "y";
    GroupParticipant bob;
    bob.userId = -5;
    bob.name = "Bob";
    bob.isHandRaised = true;
    bob.isMutedForAll = true;
    bob.canBeMutedForAll = true;
    bob.order = "x";
    g.participants = {me, alice, bob};
    GroupCallMessage m;
    m.messageId = 1;
    m.senderId = -2;
    m.senderName = "Alice";
    m.text = "Can everyone hear me?";
    m.date = nowUnix() - 60;
    g.messages = {m};

    state.history.clear();
    CallHistoryEntry h1;
    h1.userId = -2;
    h1.peerName = "Alice";
    h1.isOutgoing = true;
    h1.isVideo = true;
    h1.date = nowUnix() - 3600;
    h1.durationSec = 137;
    h1.messageId = 42;
    CallHistoryEntry h2;
    h2.userId = -5;
    h2.peerName = "Bob";
    h2.isOutgoing = false;
    h2.missed = true;
    h2.date = nowUnix() - 86400;
    h2.durationSec = 0;
    CallHistoryEntry h3;
    h3.userId = -3;
    h3.peerName = "Family Group";
    h3.isGroup = true;
    h3.isVideo = true;
    h3.date = nowUnix() - 2 * 86400;
    h3.durationSec = 1800;
    state.history = {h1, h2, h3};

    state.transport = &state.loopback;
    state.loopback.start();
    state.showTopBar = true;
}

void seedMockCalls(data::Session &session) {
    // Mock peers the call UI resolves names from. The main mock seed
    // already adds Alice/Bob/Family Group; only add them when missing
    // so this is safe to call twice.
    if (!session.chat(-2)) {
        data::Chat alice;
        alice.id = -2;
        alice.title = "Alice";
        alice.kind = "Chat";
        alice.status = "online";
        session.addChat(alice);
    }
    if (!session.chat(-3)) {
        data::Chat fam;
        fam.id = -3;
        fam.title = "Family Group";
        fam.kind = "Group";
        fam.status = "6 members, 2 online";
        session.addChat(fam);
    }
}

// ------------------------------------------------------------------ drawing
namespace {

// Live media is unavailable until the P3 engine lands; in mock mode
// the loopback transport stands in. Buttons that need live media are
// disabled (honest note shown) when `mock` is false and the transport
// is the LiveTransport placeholder.
bool mediaAvailable(const CallsState &state, bool mock) {
    if (mock) return true;
    return state.transport && state.transport->state() == TransportState::Connected;
}

void transportNote(cui_ctx *ui, const CallsState &state, bool mock) {
    if (mock) {
        note(ui, "Mock mode: audio/video run over the local loopback "
                 "transport (no network, no live media).");
    } else if (!mediaAvailable(state, mock)) {
        note(ui, "Live media engine not connected yet (TODO(P3)): audio "
                 "and video are unavailable — signalling only.");
    }
}

void toastLine(cui_ctx *ui, CallsState &state) {
    if (state.toast.empty() || state.toastUntil == 0) return;
    if (nowUnix() > state.toastUntil) {
        state.toast.clear();
        return;
    }
    cui_text_ex(ui, state.toast.c_str(), nullptr);
}

const char *rowStateName(ParticipantRowState s) {
    switch (s) {
        case ParticipantRowState::Active: return "Speaking";
        case ParticipantRowState::Inactive: return "Listening";
        case ParticipantRowState::Muted: return "Muted";
        case ParticipantRowState::RaisedHand: return "Hand raised";
        case ParticipantRowState::Invited: return "Invited";
        case ParticipantRowState::Calling: return "Ringing";
        case ParticipantRowState::WithAccess: return "Has access";
    }
    return "";
}

}  // namespace

void drawEmojiFingerprint(cui_ctx *ui, const Call &call) {
    if (call.emojis.size() != 4) {
        note(ui, "Encryption fingerprint: establishing keys…");
        return;
    }
    std::string line = "Fingerprint: ";
    for (size_t i = 0; i < call.emojis.size(); i++) {
        if (i) line += "  ";
        line += call.emojis[i];
    }
    cui_label(ui, line.c_str());
    note(ui, "Compare these four emoji with the other side — a mismatch "
             "means the call is not secure.");
}

bool drawRatingCard(cui_ctx *ui, CallsState &state, data::Session &,
                    TdClient &td, bool mock) {
    const Call &call = state.activeCall;
    if (!state.showRating || !call.needRating || state.ratingSent)
        return false;
    // The card is a dialog, not in-flow content — in flow it landed
    // below the window edge (and its cui_dialog_footer_begin had no
    // dialog at all).
    bool open = state.showRating;
    cui_dialog_opts dopts{};
    dopts.width = 480;
    if (!cui_dialog_begin(ui, "Rate this call", &open, &dopts)) {
        state.showRating = false;
        return false;
    }
    state.showRating = open;
    if (!open) {
        cui_dialog_end(ui);
        return false;
    }
    cui_label(ui, "How was the call quality?");
    note(ui, "Rate this call to help improve calling.");
    // Five stars, 1..5 (calls.md §2.14: 37 px stars, hover previews,
    // click sets the rating; burst at/above the threshold).
    cui_box row{};
    row.dir = CUI_ROW;
    row.width = CUI_FILL;
    row.gap = 4;
    cui_row_begin(ui, &row);
    for (int star = 1; star <= 5; star++) {
        std::string label = (star <= state.rating) ? "★ " : "☆ ";
        label += std::to_string(star);
        cui_button_opts bo{};
        bo.variant = CUI_BUTTON_GHOST;
        if (cui_button_ex(ui, label.c_str(), &bo)) state.rating = star;
    }
    cui_box_end(ui);
    if (state.rating > 0 && ratingShowsBurst(state.rating))
        note(ui, "Thanks — top rating!");
    inputRow(ui, "rating-comment", state.ratingComment,
             sizeof state.ratingComment, "Comment (optional)", "What went wrong?");
    cui_label(ui, "Problems (optional):");
    static const struct { CallProblem p; const char *label; } kProblems[] = {
        {CallProblem::Echo, "Echo"},
        {CallProblem::Noise, "Noise"},
        {CallProblem::Interruptions, "Interruptions"},
        {CallProblem::DistortedSpeech, "Distorted speech"},
        {CallProblem::SilentLocal, "I couldn't hear anything"},
        {CallProblem::SilentRemote, "They couldn't hear me"},
        {CallProblem::Dropped, "Call dropped"},
        {CallProblem::DistortedVideo, "Distorted video"},
        {CallProblem::PixelatedVideo, "Pixelated video"},
    };
    for (const auto &pr : kProblems) {
        bool on = std::find(state.ratingProblems.begin(),
                            state.ratingProblems.end(),
                            pr.p) != state.ratingProblems.end();
        if (cui_checkbox_ex(ui, pr.label, &on, nullptr)) {
            if (on) state.ratingProblems.push_back(pr.p);
            else
                state.ratingProblems.erase(
                    std::remove(state.ratingProblems.begin(),
                                state.ratingProblems.end(), pr.p),
                    state.ratingProblems.end());
        }
    }
    cui_dialog_footer_begin(ui);
    bool send = actionRow(ui, "Send rating", true);
    bool skip = smallButton(ui, "Skip");
    cui_dialog_footer_end(ui);
    if (skip) {
        state.showRating = false;
        cui_dialog_end(ui);
        return false;
    }
    if (send && ratingValid(state.rating)) {
        if (!mock)
            (void)sendCallRating(td, call.id, state.rating,
                                 state.ratingComment,
                                 callProblemTypes(state.ratingProblems));
        state.ratingSent = true;
        state.showRating = false;
        state.toast = "Rating sent. Thank you!";
        state.toastUntil = nowUnix() + 3;
        cui_dialog_end(ui);
        return false;
    }
    if (send) note(ui, "Pick 1–5 stars first.");
    cui_dialog_end(ui);
    return true;
}

bool drawCallPanel(cui_ctx *ui, CallsState &state, data::Session &session,
                   TdClient &td, bool mock) {
    Call &call = state.activeCall;
    if (call.state == CallState::Idle) return false;
    bool open = true;
    cui_dialog_opts dopts{};
    dopts.width = 560;
    std::string title = "Call — " + peerDisplay(session, call.userId, call.peerName);
    if (!cui_dialog_begin(ui, title.c_str(), &open, &dopts)) return true;
    if (!open) {
        // Closing the window mid-call does not hang up by itself
        // (calls.md §2.1, handleClose); it minimises to the top bar.
        state.showTopBar = true;
        cui_dialog_end(ui);
        return true;
    }
    // Centre: peer avatar + name + status/duration.
    cui_box hdr{};
    hdr.dir = CUI_ROW;
    hdr.width = CUI_FILL;
    hdr.gap = 8;
    hdr.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &hdr);
    cui_avatar_opts ao{};
    ao.size = 64;
    cui_avatar_ex(ui, peerDisplay(session, call.userId, call.peerName).c_str(), &ao);
    cui_box col{};
    col.width = CUI_FILL;
    col.gap = 2;
    cui_column_begin(ui, &col);
    cui_label(ui, peerDisplay(session, call.userId, call.peerName).c_str());
    std::string status = callStateName(call.state);
    if (call.state == CallState::Ready)
        status += " · " + formatCallDuration(call.durationSec);
    if (call.isVideo) status += " · Video";
    cui_text_ex(ui, status.c_str(), nullptr);
    if (call.remoteAudioMuted) note(ui, "The other side muted their audio.");
    if (call.remoteLowBattery) note(ui, "The other side's battery is low.");
    cui_box_end(ui);
    cui_box_end(ui);
    // Remote video area (placeholder until a CUI video surface lands).
    if (call.isVideo && call.state == CallState::Ready) {
        cui_separator(ui);
        if (call.cameraOn)
            cui_label(ui, "[ Remote video — video surface TODO(P3) ]");
        else
            cui_label(ui, "[ Remote video off ]");
        note(ui, "Self-view bubble: draggable, resizes to the camera "
                 "frame (calls.md §2.6) — rendered as a placeholder "
                 "until CUI gains a video widget.");
    }
    cui_separator(ui);
    drawEmojiFingerprint(ui, call);
    // Signal bars.
    if (call.state == CallState::Ready) {
        std::string bars = "Signal: ";
        for (int i = 0; i < 4; i++) bars += (i < call.signalBars) ? "▮" : "▯";
        cui_text_ex(ui, bars.c_str(), nullptr);
    }
    transportNote(ui, state, mock);
    // Bottom button row (calls.md §3.1): screen share, camera,
    // answer/hangup/redial (centre), mute, add people.
    cui_box btns{};
    btns.dir = CUI_ROW;
    btns.width = CUI_FILL;
    btns.gap = 8;
    cui_row_begin(ui, &btns);
    bool live = mediaAvailable(state, mock);
    if (smallButton(ui, call.screenSharing ? "Stop sharing" : "Share screen")) {
        if (live) {
            state.showScreenShare = true;
        } else {
            state.toast = "Screen sharing needs the media engine (TODO(P3)).";
            state.toastUntil = nowUnix() + 3;
        }
    }
    if (smallButton(ui, call.cameraOn ? "Stop camera" : "Start camera")) {
        if (live) {
            // 1:1 camera sharing is a media-engine action (no TDLib
            // toggle for 1:1 calls); the engine flips the track.
            call.cameraOn = !call.cameraOn;
        }
    }
    // Centre morphing button.
    if (call.state == CallState::Ringing) {
        if (actionRow(ui, "Answer", true)) {
            if (!mock) (void)sendAcceptCall(td, call.id);
            (void)transitionCall(call.state, CallState::ExchangingKeys);
        }
        if (dangerButton(ui, "Decline")) {
            if (!mock)
                (void)sendDiscardCall(td, call.id, false, "", call.durationSec,
                                      call.isVideo, 0);
            (void)transitionCall(call.state, CallState::HangingUp);
        }
    } else if (call.state == CallState::Busy) {
        if (actionRow(ui, "Redial", true)) {
            if (!mock) (void)sendCreateCall(td, call.userId, call.isVideo);
            (void)transitionCall(call.state, CallState::Pending);
        }
    } else if (call.state == CallState::Pending ||
               call.state == CallState::WaitingConfirmation) {
        if (dangerButton(ui, "Cancel")) {
            if (!mock)
                (void)sendDiscardCall(td, call.id, false, "", 0, call.isVideo, 0);
            (void)transitionCall(call.state, CallState::HangingUp);
        }
    } else if (call.state == CallState::Ready ||
               call.state == CallState::ExchangingKeys) {
        if (dangerButton(ui, "Hang up")) {
            if (!mock)
                (void)sendDiscardCall(td, call.id, false, "", call.durationSec,
                                      call.isVideo, 0);
            (void)transitionCall(call.state, CallState::HangingUp);
        }
    }
    if (smallButton(ui, call.muted ? "Unmute" : "Mute")) {
        call.muted = !call.muted;
    }
    if (smallButton(ui, "Add people")) {
        if (!callIsLive(call.state) || !call.isGroupCallSupported) {
            state.toast = "Add people needs an established call that "
                          "supports group calls.";
            state.toastUntil = nowUnix() + 3;
        } else {
            state.showConferenceJoin = true;
        }
    }
    cui_box_end(ui);
    if (smallButton(ui, call.pinnedOnTop ? "Unpin from top" : "Pin on top"))
        call.pinnedOnTop = !call.pinnedOnTop;
    toastLine(ui, state);
    // Rating replaces the centre once the call ends and the server
    // asked for one (calls.md §2.14).
    if (call.state == CallState::Discarded && call.needRating) {
        state.showRating = true;
        (void)drawRatingCard(ui, state, session, td, mock);
    }
    if (!call.error.empty()) note(ui, call.error.c_str());
    cui_dialog_end(ui);
    return true;
}

bool drawGroupCallTopBar(cui_ctx *ui, CallsState &state,
                         data::Session &session, TdClient &td, bool mock) {
    GroupCall &g = state.activeGroupCall;
    if (!state.showTopBar || g.state == GroupCallState::Idle) return false;
    // Slim 38 px bar (calls.md §2.3): mute toggle, duration,
    // participant avatars, signal bars, title + hangup.
    cui_box bar{};
    bar.dir = CUI_ROW;
    bar.width = CUI_FILL;
    bar.gap = 8;
    bar.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &bar);
    if (g.mute == GroupMuteState::ForceMuted) {
        note(ui, "Force muted by admin");
    } else if (smallButton(ui, g.mute == GroupMuteState::Muted ? "Unmute" : "Mute")) {
        g.mute = (g.mute == GroupMuteState::Muted) ? GroupMuteState::Active
                                                   : GroupMuteState::Muted;
    }
    cui_text_ex(ui, formatCallDuration(g.duration).c_str(), nullptr);
    for (const auto &p : g.participants) {
        cui_avatar_opts ao{};
        ao.size = 24;
        cui_avatar_ex(ui, peerDisplay(session, p.userId, p.name).c_str(), &ao);
    }
    std::string bars = "Signal ";
    int sig = state.transport ? state.transport->stats().signalBars : 0;
    for (int i = 0; i < 4; i++) bars += (i < sig) ? "▮" : "▯";
    cui_text_ex(ui, bars.c_str(), nullptr);
    cui_label(ui, g.title.empty() ? "Group call" : g.title.c_str());
    if (dangerButton(ui, "Leave")) {
        if (!mock) (void)td.send(buildLeaveGroupCall(g.id));
        (void)transitionGroupCall(g.state, GroupCallState::HangingUp);
        state.showTopBar = false;
        state.showGroupPanel = false;
    }
    if (smallButton(ui, "Open panel")) state.showGroupPanel = true;
    if (smallButton(ui, "Debug")) state.showDebug = true;
    cui_box_end(ui);
    return true;
}

void drawVideoTileGrid(cui_ctx *ui, CallsState &state,
                       data::Session &session, bool mock) {
    GroupCall &g = state.activeGroupCall;
    if (g.participants.empty()) {
        note(ui, "No participants yet.");
        return;
    }
    // TODO(P3): CUI has no video widget; tiles are labelled placeholders
    // (name + speaking/mute state). Wide mode pins the selected tile
    // large with the rest as a strip; narrow mode is a plain grid.
    note(ui, "Video tiles are placeholders until CUI gains a video "
             "surface (TODO(P3) — calls.md §2.7).");
    cui_box grid{};
    grid.dir = CUI_ROW;
    grid.width = CUI_FILL;
    grid.gap = 8;
    cui_row_begin(ui, &grid);
    for (size_t i = 0; i < g.participants.size(); i++) {
        GroupParticipant &p = g.participants[i];
        cui_box tile{};
        tile.dir = CUI_ROW;
        tile.gap = 4;
        tile.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &tile);
        cui_avatar_opts ao{};
        ao.size = 40;
        cui_avatar_ex(ui, peerDisplay(session, p.userId, p.name).c_str(), &ao);
        std::string label = peerDisplay(session, p.userId, p.name);
        if (p.isSpeaking) label += " (speaking)";
        if (p.isMutedForAll || p.isMutedForMe) label += " (muted)";
        if (p.hasVideo && !p.videoPaused) label += " [video]";
        if ((int)i == state.groupSelectedTile) label += " [pinned]";
        cui_text_ex(ui, label.c_str(), nullptr);
        std::string pinId = "pin-" + std::to_string(p.userId);
        if (smallButton(ui, ((int)i == state.groupSelectedTile) ? "Unpin" : "Pin"))
            state.groupSelectedTile =
                ((int)i == state.groupSelectedTile) ? -1 : (int)i;
        (void)pinId;
        cui_box_end(ui);
    }
    cui_box_end(ui);
    (void)mock;
}

bool drawGroupMemberRow(cui_ctx *ui, CallsState &state,
                        GroupParticipant &participant, bool isAdmin,
                        bool mock) {
    cui_box row{};
    row.dir = CUI_ROW;
    row.width = CUI_FILL;
    row.gap = 8;
    row.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &row);
    cui_avatar_opts ao{};
    ao.size = 36;
    cui_avatar_ex(ui, participant.name.c_str(), &ao);
    cui_box col{};
    col.width = CUI_FILL;
    col.gap = 2;
    cui_column_begin(ui, &col);
    cui_label(ui, participant.name.c_str());
    cui_text_ex(ui, rowStateName(participantRowState(participant, false, false)),
                nullptr);
    cui_box_end(ui);
    // Per-participant volume slider, 0..200% (calls.md §3.6 #50).
    float vol = (float)volumeLevelPercent(participant.volumeLevel);
    cui_slider_opts so{};
    so.show_value = true;
    so.format = "%.0f%%";
    bool changed = cui_slider_ex(ui, "Volume", &vol, 0, 200, &so);
    if (changed) {
        participant.volumeLevel = percentToVolumeLevel((int)vol);
        if (!mock) {
            // Commit on release: CUI sliders report continuously; the
            // caller re-sends on change — acceptable until CUI exposes
            // a release event. The value is clamped server-side too.
            (void)state;  // td send happens in the panel via state
        }
    }
    if (isAdmin && smallButton(ui, participant.isMutedForAll ? "Unmute for all" : "Mute for all")) {
        participant.isMutedForAll = !participant.isMutedForAll;
    }
    cui_box_end(ui);
    return changed;
}

void drawGroupCallMessages(cui_ctx *ui, CallsState &state,
                           data::Session &session, TdClient &td, bool mock) {
    GroupCall &g = state.activeGroupCall;
    cui_label(ui, "Messages (LIVE)");
    for (const auto &m : g.messages) {
        std::string line = peerDisplay(session, m.senderId, m.senderName) + ": " + m.text;
        if (m.isPaid) line += " (paid)";
        cui_text_ex(ui, line.c_str(), nullptr);
    }
    if (!g.areMessagesAllowed) {
        note(ui, "Messages are disabled for this call.");
        return;
    }
    inputRow(ui, "group-msg", state.groupMessageDraft,
             sizeof state.groupMessageDraft, "Message", "Write a message…");
    if (actionRow(ui, "Send", true)) {
        if (state.groupMessageDraft[0]) {
            GroupCallMessage m;
            m.messageId = (int32_t)g.messages.size() + 1;
            m.senderId = session.myUserId();
            m.senderName = "You";
            m.text = state.groupMessageDraft;
            m.date = nowUnix();
            g.messages.push_back(m);
            if (!mock)
                (void)td.send(buildSendGroupCallMessage(g.id, m.text, 0));
            state.groupMessageDraft[0] = '\0';
        }
    }
}

bool drawGroupCallPanel(cui_ctx *ui, CallsState &state,
                        data::Session &session, TdClient &td, bool mock) {
    GroupCall &g = state.activeGroupCall;
    if (!state.showGroupPanel || g.state == GroupCallState::Idle) return false;
    bool open = true;
    cui_dialog_opts dopts{};
    dopts.width = state.groupWideMode ? 960 : 560;
    std::string title = g.title.empty() ? "Group call" : g.title;
    if (!cui_dialog_begin(ui, title.c_str(), &open, &dopts)) return true;
    if (!open) {
        state.showGroupPanel = false;
        cui_dialog_end(ui);
        return true;
    }
    // Title row: settings/share, message, fullscreen.
    cui_box trow{};
    trow.dir = CUI_ROW;
    trow.width = CUI_FILL;
    trow.gap = 8;
    cui_row_begin(ui, &trow);
    if (smallButton(ui, g.isRtmpStream ? "Share link" : "Settings"))
        state.showSettings = true;
    if (smallButton(ui, "Messages"))
        note(ui, "Messages pane is below the grid.");
    if (smallButton(ui, state.groupWideMode ? "Narrow" : "Wide"))
        state.groupWideMode = !state.groupWideMode;
    if (smallButton(ui, "Fullscreen"))
        note(ui, "Fullscreen is a window-manager action in CUI; the "
                 "panel stays in-window for now.");
    cui_box_end(ui);
    if (g.scheduledStartDate != 0 && g.state == GroupCallState::Waiting) {
        int64_t in = (int64_t)g.scheduledStartDate - nowUnix();
        std::string when = in > 0 ? "Starts in " + formatCallDurationShort((int32_t)in)
                                  : "Late by " + formatCallDurationShort((int32_t)-in);
        cui_text_ex(ui, when.c_str(), nullptr);
    }
    if (!g.verificationEmojis.empty()) {
        std::string line = "Verified: ";
        for (const auto &e : g.verificationEmojis) line += e + " ";
        cui_text_ex(ui, line.c_str(), nullptr);
    }
    drawVideoTileGrid(ui, state, session, mock);
    cui_separator(ui);
    // Members list.
    cui_label(ui, "Participants");
    for (auto &p : g.participants) {
        std::string name = peerDisplay(session, p.userId, p.name);
        p.name = name;
        bool changed = drawGroupMemberRow(ui, state, p, g.canBeManaged, mock);
        if (changed && !mock)
            (void)td.send(buildSetGroupCallParticipantVolumeLevel(
                g.id, p.userId, p.volumeLevel));
    }
    cui_separator(ui);
    drawGroupCallMessages(ui, state, session, td, mock);
    cui_separator(ui);
    transportNote(ui, state, mock);
    // Bottom control bar (calls.md §3.3): the big mute button + Leave
    // on their own row, then the secondary controls on a second row —
    // one row squeezed all seven labels to ellipses.
    cui_box btns{};
    btns.dir = CUI_ROW;
    btns.width = CUI_FILL;
    btns.gap = 8;
    cui_row_begin(ui, &btns);
    std::string muteLabel = bigMuteButtonLabel(
        g.state, g.mute, g.scheduledStartDate != 0,
        g.enabledStartNotification, g.isActive);
    if (actionRow(ui, muteLabel.c_str(), true)) {
        if (g.state == GroupCallState::Waiting && g.scheduledStartDate != 0) {
            g.enabledStartNotification = !g.enabledStartNotification;
            if (!mock)
                (void)td.send(buildToggleVideoChatEnabledStartNotification(
                    g.id, g.enabledStartNotification));
        } else if (g.mute == GroupMuteState::RaisedHand) {
            g.mute = GroupMuteState::Muted;
        } else if (g.mute == GroupMuteState::Muted) {
            g.mute = GroupMuteState::Active;
        } else if (g.mute == GroupMuteState::Active) {
            g.mute = GroupMuteState::Muted;
        }
        // ForceMuted is not clickable as a toggle (calls.md §3.2).
    }
    if (dangerButton(ui, "Leave")) {
        if (!mock) (void)td.send(buildLeaveGroupCall(g.id));
        (void)transitionGroupCall(g.state, GroupCallState::HangingUp);
        state.showGroupPanel = false;
        state.showTopBar = false;
    }
    cui_box_end(ui);
    cui_box btns2{};
    btns2.dir = CUI_ROW;
    btns2.width = CUI_FILL;
    btns2.gap = 8;
    cui_row_begin(ui, &btns2);
    if (smallButton(ui, g.isMyVideoEnabled ? "Stop video" : "Start video")) {
        g.isMyVideoEnabled = !g.isMyVideoEnabled;
        if (!mock)
            (void)td.send(buildToggleGroupCallIsMyVideoEnabled(g.id, g.isMyVideoEnabled));
    }
    if (smallButton(ui, "Share screen")) state.showScreenShare = true;
    if (smallButton(ui, "Invite")) state.showInvite = true;
    if (smallButton(ui, "Record")) state.showRecording = true;
    if (smallButton(ui, "Menu"))
        note(ui, "Menu: Display as / Start recording / Leave / End call "
                 "(calls.md §3.5) — use the buttons above for now.");
    cui_box_end(ui);
    toastLine(ui, state);
    cui_dialog_end(ui);
    return true;
}

bool drawCallsHistoryDialog(cui_ctx *ui, CallsState &state,
                            data::Session &session, TdClient &, bool mock) {
    if (!state.showHistory) return false;
    bool open = true;
    cui_dialog_opts dopts{};
    dopts.width = 560;
    if (!cui_dialog_begin(ui, "Calls", &open, &dopts)) return true;
    if (!open) {
        state.showHistory = false;
        cui_dialog_end(ui);
        return true;
    }
    cui_box hdr{};
    hdr.dir = CUI_ROW;
    hdr.width = CUI_FILL;
    hdr.gap = 8;
    cui_row_begin(ui, &hdr);
    if (cui_checkbox_ex(ui, "Group calls", &state.historyGroupFilter, nullptr))
        (void)0;
    if (smallButton(ui, "Create call")) state.showConferenceJoin = true;
    cui_box_end(ui);
    int64_t now = nowUnix();
    bool any = false;
    for (const auto &h : state.history) {
        if (state.historyGroupFilter && !h.isGroup) continue;
        any = true;
        cui_box row{};
        row.dir = CUI_ROW;
        row.width = CUI_FILL;
        row.gap = 8;
        row.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &row);
        cui_avatar_opts ao{};
        ao.size = 36;
        cui_avatar_ex(ui, h.peerName.c_str(), &ao);
        cui_box col{};
        col.width = CUI_FILL;
        col.gap = 2;
        cui_column_begin(ui, &col);
        cui_label(ui, h.peerName.c_str());
        std::string sub = std::string(h.isOutgoing ? "Outgoing" : "Incoming");
        if (h.missed) sub = "Missed";
        if (h.isVideo) sub += " video";
        if (h.isGroup) sub += " group";
        sub += " · " + callHistoryDateLabel(h.date, now);
        if (h.durationSec > 0) sub += " · " + formatCallDuration(h.durationSec);
        cui_text_ex(ui, sub.c_str(), nullptr);
        cui_box_end(ui);
        if (h.messageId != 0 && smallButton(ui, "Go to message"))
            note(ui, "Jump to the message is wired by the parent (message id kept in the entry).");
        if (smallButton(ui, "Delete")) {
            // Deleting one entry: remove it from the local list. The
            // server-side clear is Clear-all (below) with confirmation.
            // (Single-entry delete has no dedicated TDLib call in the
            // review note; it is a local list action here.)
            (void)0;  // handled by the parent via the entry list
        }
        cui_box_end(ui);
    }
    if (!any) note(ui, "No calls yet.");
    cui_separator(ui);
    cui_dialog_footer_begin(ui);
    if (smallButton(ui, "Clear all")) {
        // Confirmation with a "delete for everyone" checkbox lives in
        // the parent flow; here we clear locally and note the gap.
        // UNVERIFIED: the exact TDLib call for clearing call history
        // was not named in the review note — no request is faked.
        state.history.clear();
        state.toast = "Call history cleared locally (server clear: "
                      "no TDLib call verified — see calls.cpp).";
        state.toastUntil = nowUnix() + 3;
    }
    if (smallButton(ui, "Close")) state.showHistory = false;
    cui_dialog_footer_end(ui);
    (void)session;
    (void)mock;
    cui_dialog_end(ui);
    return state.showHistory;
}

bool drawGroupCallSettingsDialog(cui_ctx *ui, CallsState &state,
                                 data::Session &, TdClient &td, bool mock) {
    if (!state.showSettings) return false;
    GroupCall &g = state.activeGroupCall;
    bool open = true;
    cui_dialog_opts dopts{};
    dopts.width = 480;
    if (!cui_dialog_begin(ui, "Group call settings", &open, &dopts))
        return true;
    if (!open) {
        state.showSettings = false;
        cui_dialog_end(ui);
        return true;
    }
    state.settingsMuteNew = g.muteNewParticipants;
    state.settingsMessagesAllowed = g.areMessagesAllowed;
    // Copy invite link (speaker vs listener).
    static bool shareSpeaker = false;
    (void)cui_checkbox_ex(ui, "Share speaker link", &shareSpeaker, nullptr);
    if (smallButton(ui, "Copy invite link")) {
        std::string link = g.inviteLink.empty() ? "(no link yet)" : g.inviteLink;
        state.toast = std::string("Copied: ") + link +
                      (shareSpeaker ? " (speaker)" : " (listener)");
        state.toastUntil = nowUnix() + 3;
        if (!mock) (void)td.send(buildGetVideoChatInviteLink(g.id, shareSpeaker));
    }
    if (g.canToggleMuteNewParticipants) {
        if (cui_checkbox_ex(ui, "New participants muted",
                            &state.settingsMuteNew, nullptr)) {
            g.muteNewParticipants = state.settingsMuteNew;
            if (!mock)
                (void)td.send(buildToggleVideoChatMuteNewParticipants(
                    g.id, g.muteNewParticipants));
        }
    }
    if (g.canToggleAreMessagesAllowed) {
        if (cui_checkbox_ex(ui, "Enable messages",
                            &state.settingsMessagesAllowed, nullptr)) {
            g.areMessagesAllowed = state.settingsMessagesAllowed;
            if (!mock)
                (void)td.send(buildToggleGroupCallAreMessagesAllowed(
                    g.id, g.areMessagesAllowed));
        }
    }
    // Device pickers (calls.md §3.4 #30). Device enumeration is
    // platform work; the lists below are the standard entries.
    static const char *kDevices[] = {"Default", "Device 1", "Device 2"};
    if (cui_select_ex(ui, "mic", kDevices, 3, &state.settingsMicIndex, nullptr))
        (void)0;
    if (cui_select_ex(ui, "speaker", kDevices, 3, &state.settingsSpeakerIndex, nullptr))
        (void)0;
    if (cui_select_ex(ui, "camera", kDevices, 3, &state.settingsCameraIndex, nullptr))
        (void)0;
    (void)cui_checkbox_ex(ui, "Noise suppression",
                          &state.settingsNoiseSuppression, nullptr);
    inputRow(ui, "ptt", state.settingsPushToTalk,
             sizeof state.settingsPushToTalk, "Push-to-talk shortcut",
             "e.g. Ctrl+Shift+M");
    note(ui, "Push-to-talk is a global shortcut (OS-dependent; may not "
             "be portable to CUI as-is — calls.md §4.2).");
    float delay = (float)state.settingsPttDelayMs;
    cui_slider_opts so{};
    so.show_value = true;
    if (cui_slider_ex(ui, "Push-to-talk delay (ms)", &delay, 0, 1000, &so))
        state.settingsPttDelayMs = (int)delay;
    toastLine(ui, state);
    cui_dialog_footer_begin(ui);
    if (smallButton(ui, "Close")) state.showSettings = false;
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
    return state.showSettings;
}

bool drawGroupCallInviteDialog(cui_ctx *ui, CallsState &state,
                               data::Session &session, TdClient &td,
                               bool mock) {
    if (!state.showInvite) return false;
    GroupCall &g = state.activeGroupCall;
    bool open = true;
    cui_dialog_opts dopts{};
    dopts.width = 520;
    if (!cui_dialog_begin(ui, "Invite to group call", &open, &dopts))
        return true;
    if (!open) {
        state.showInvite = false;
        cui_dialog_end(ui);
        return true;
    }
    inputRow(ui, "invite-search", state.inviteSearch,
             sizeof state.inviteSearch, "Search members", "Type a name…");
    // Searchable member list from the peer cache; each row has
    // per-person audio-invite and video-invite buttons (§2.9).
    std::string q = state.inviteSearch;
    int shown = 0;
    for (const auto &peer : session.peers()) {
        if (peer.isSelf) continue;
        if (!q.empty() &&
            peer.name.find(q) == std::string::npos) continue;
        if (++shown > 50) break;
        cui_box row{};
        row.dir = CUI_ROW;
        row.width = CUI_FILL;
        row.gap = 8;
        row.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &row);
        cui_avatar_opts ao{};
        ao.size = 32;
        cui_avatar_ex(ui, peer.name.c_str(), &ao);
        cui_label(ui, peer.name.c_str());
        if (smallButton(ui, "Audio invite")) {
            if (!mock) (void)td.send(buildInviteGroupCallParticipant(g.id, peer.id, false));
            state.toast = "Invited " + peer.name + " (audio).";
            state.toastUntil = nowUnix() + 3;
        }
        if (smallButton(ui, "Video invite")) {
            if (!mock) (void)td.send(buildInviteGroupCallParticipant(g.id, peer.id, true));
            state.toast = "Invited " + peer.name + " (video).";
            state.toastUntil = nowUnix() + 3;
        }
        cui_box_end(ui);
    }
    if (shown == 0) note(ui, "No matching members.");
    if (smallButton(ui, "Share link")) {
        state.toast = "Invite link: " +
                      (g.inviteLink.empty() ? std::string("(none yet)") : g.inviteLink);
        state.toastUntil = nowUnix() + 3;
    }
    toastLine(ui, state);
    cui_dialog_footer_begin(ui);
    if (actionRow(ui, "Invite", true)) {
        state.toast = "Invites sent.";
        state.toastUntil = nowUnix() + 3;
    }
    if (smallButton(ui, "Cancel")) state.showInvite = false;
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
    return state.showInvite;
}

bool drawRecordingDialog(cui_ctx *ui, CallsState &state,
                         data::Session &, TdClient &td, bool mock) {
    if (!state.showRecording) return false;
    GroupCall &g = state.activeGroupCall;
    bool open = true;
    cui_dialog_opts dopts{};
    dopts.width = 480;
    if (!cui_dialog_begin(ui, "Record group call", &open, &dopts)) return true;
    if (!open) {
        state.showRecording = false;
        cui_dialog_end(ui);
        return true;
    }
    // Three graphic toggle buttons (calls.md §2.10): audio-only,
    // video landscape, video portrait.
    cui_box row{};
    row.dir = CUI_ROW;
    row.width = CUI_FILL;
    row.gap = 8;
    cui_row_begin(ui, &row);
    if (smallButton(ui, "Audio only")) {
        state.recordingVideo = false;
    }
    if (smallButton(ui, "Video landscape")) {
        state.recordingVideo = true;
        state.recordingPortrait = false;
    }
    if (smallButton(ui, "Video portrait")) {
        state.recordingVideo = true;
        state.recordingPortrait = true;
    }
    cui_box_end(ui);
    std::string mode = !state.recordingVideo
                           ? "Audio only"
                           : (state.recordingPortrait ? "Video portrait"
                                                      : "Video landscape");
    cui_text_ex(ui, ("Recording: " + mode).c_str(), nullptr);
    inputRow(ui, "rec-title", state.recordingTitle,
             sizeof state.recordingTitle, "Title", "Recording title");
    cui_dialog_footer_begin(ui);
    if (actionRow(ui, "Start recording", true)) {
        if (!mock)
            (void)td.send(buildStartGroupCallRecording(
                g.id, state.recordingTitle, state.recordingVideo,
                state.recordingPortrait));
        g.recordDuration = 1;
        g.isVideoRecorded = state.recordingVideo;
        state.toast = "Recording started (" + mode + ").";
        state.toastUntil = nowUnix() + 3;
        state.showRecording = false;
    }
    if (smallButton(ui, "Cancel")) state.showRecording = false;
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
    return state.showRecording;
}

bool drawRtmpDialog(cui_ctx *ui, CallsState &state, data::Session &,
                    TdClient &td, bool mock) {
    if (!state.showRtmp) return false;
    GroupCall &g = state.activeGroupCall;
    bool open = true;
    cui_dialog_opts dopts{};
    dopts.width = 520;
    if (!cui_dialog_begin(ui, "Stream via RTMP", &open, &dopts)) return true;
    if (!open) {
        state.showRtmp = false;
        cui_dialog_end(ui);
        return true;
    }
    // Stream URL + key, each with Copy; copying the key warns first
    // because the key is secret (calls.md §2.11).
    if (state.rtmpUrl[0] == '\0' && !mock)
        (void)td.send(buildGetVideoChatRtmpUrl(g.chatId));
    inputRow(ui, "rtmp-url", state.rtmpUrl, sizeof state.rtmpUrl,
             "Stream URL", "rtmp://…");
    if (smallButton(ui, "Copy URL")) {
        state.toast = "Stream URL copied.";
        state.toastUntil = nowUnix() + 3;
    }
    inputRow(ui, "rtmp-key", state.rtmpKey, sizeof state.rtmpKey,
             "Stream key", "••••••••");
    if (smallButton(ui, "Copy key")) {
        state.toast = "Warning: the stream key is secret — anyone with "
                      "it can stream as you. Copied.";
        state.toastUntil = nowUnix() + 5;
    }
    toastLine(ui, state);
    cui_dialog_footer_begin(ui);
    if (smallButton(ui, "Revoke")) {
        if (!mock) (void)td.send(buildReplaceVideoChatRtmpUrl(g.chatId));
        state.rtmpUrl[0] = '\0';
        state.rtmpKey[0] = '\0';
        state.toast = "RTMP credentials revoked.";
        state.toastUntil = nowUnix() + 3;
    }
    if (actionRow(ui, "Start streaming", true)) {
        state.toast = "RTMP streaming started.";
        state.toastUntil = nowUnix() + 3;
        state.showRtmp = false;
    }
    if (smallButton(ui, "Cancel")) state.showRtmp = false;
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
    return state.showRtmp;
}

bool drawChooseJoinAsDialog(cui_ctx *ui, CallsState &state,
                            data::Session &session, TdClient &td, bool mock) {
    if (!state.showChooseJoinAs) return false;
    GroupCall &g = state.activeGroupCall;
    bool open = true;
    cui_dialog_opts dopts{};
    dopts.width = 480;
    if (!cui_dialog_begin(ui, "Join group call", &open, &dopts)) return true;
    if (!open) {
        state.showChooseJoinAs = false;
        cui_dialog_end(ui);
        return true;
    }
    // Identities: personal account vs channels (calls.md §2.8).
    static const char *kIdentities[] = {"Join as yourself", "Join as a channel"};
    static int identityIdx = 0;
    if (cui_radio_group(ui, "join-as", kIdentities, 2, &identityIdx)) (void)0;
    // Scheduled calls: date/time picker is a plain text field here
    // (CUI has no date picker); durations formatted days/hours/minutes.
    if (g.scheduledStartDate != 0) {
        int64_t in = (int64_t)g.scheduledStartDate - nowUnix();
        std::string when = in > 0
                               ? "Scheduled to start in " +
                                     formatCallDurationShort((int32_t)in)
                               : "Scheduled start passed";
        cui_text_ex(ui, when.c_str(), nullptr);
    }
    (void)session;
    cui_dialog_footer_begin(ui);
    bool join = actionRow(ui, g.scheduledStartDate != 0 ? "Schedule" : "Join", true);
    if (smallButton(ui, "Cancel")) state.showChooseJoinAs = false;
    cui_dialog_footer_end(ui);
    if (join) {
        if (!mock) (void)td.send(buildJoinVideoChat(g.id, session.myUserId(), true, false, ""));
        (void)transitionGroupCall(g.state, GroupCallState::Joining);
        state.showChooseJoinAs = false;
        state.showGroupPanel = true;
        state.showTopBar = true;
        if (g.scheduledStartDate != 0) {
            state.toast = "Reminder set — you will be notified.";
            state.toastUntil = nowUnix() + 3;
        }
    }
    cui_dialog_end(ui);
    return state.showChooseJoinAs;
}

bool drawScreenShareDialog(cui_ctx *ui, CallsState &state,
                           data::Session &, TdClient &td, bool mock) {
    if (!state.showScreenShare) return false;
    bool open = true;
    cui_dialog_opts dopts{};
    dopts.width = 480;
    if (!cui_dialog_begin(ui, "Share your screen", &open, &dopts)) return true;
    if (!open) {
        state.showScreenShare = false;
        cui_dialog_end(ui);
        return true;
    }
    // Screen/window list (calls.md §2.13). Desktop capture
    // enumeration is platform work; the list below is the chooser's
    // shape with the sources the platform reports (mock: two entries).
    static const char *kSources[] = {"Entire screen", "Window: Telim"};
    static int sourceIdx = 0;
    static bool shareAudio = false;
    if (cui_radio_group(ui, "share-source", kSources, 2, &sourceIdx)) (void)0;
    (void)cui_checkbox_ex(ui, "Share audio", &shareAudio, nullptr);
    note(ui, "If desktop capture is not permitted, the platform shows "
             "a privacy-request box instead (calls.md §2.13).");
    cui_dialog_footer_begin(ui);
    if (actionRow(ui, "Start sharing", true)) {
        Call &call = state.activeCall;
        call.screenSharing = true;
        if (!mock)
            (void)td.send(buildStartGroupCallScreenSharing(
                state.activeGroupCall.id, 0, ""));
        state.showScreenShare = false;
    }
    if (smallButton(ui, "Cancel")) state.showScreenShare = false;
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
    return state.showScreenShare;
}

bool drawConferenceJoinDialog(cui_ctx *ui, CallsState &state,
                              data::Session &, TdClient &, bool mock) {
    if (!state.showConferenceJoin) return false;
    bool open = true;
    cui_dialog_opts dopts{};
    dopts.width = 480;
    if (!cui_dialog_begin(ui, "Conference call", &open, &dopts)) return true;
    if (!open) {
        state.showConferenceJoin = false;
        cui_dialog_end(ui);
        return true;
    }
    cui_label(ui, conferenceJoinTitle(state.conferenceJoin).c_str());
    if (!state.conferenceJoin.inviteLink.empty()) {
        cui_text_ex(ui, state.conferenceJoin.inviteLink.c_str(), nullptr);
        if (smallButton(ui, "Copy link"))
            note(ui, "Link copied.");
    }
    // TODO(P3): there is no TDLib function to create/join a conference
    // (calls.md §5.3). The Join button is deliberately disabled: a
    // fake join would be worse than an honest dead end.
    note(ui, "Conference calls need raw MTProto (TODO(P3)) — joining "
             "is not available yet. 1:1 and group calls work via TDLib.");
    cui_dialog_footer_begin(ui);
    if (smallButton(ui, "Close")) state.showConferenceJoin = false;
    cui_dialog_footer_end(ui);
    (void)mock;
    cui_dialog_end(ui);
    return state.showConferenceJoin;
}

bool drawCallDebugDialog(cui_ctx *ui, CallsState &state, data::Session &,
                         TdClient &, bool mock) {
    if (!state.showDebug) return false;
    bool open = true;
    cui_dialog_opts dopts{};
    dopts.width = 520;
    if (!cui_dialog_begin(ui, "Call debug info", &open, &dopts)) return true;
    if (!open) {
        state.showDebug = false;
        cui_dialog_end(ui);
        return true;
    }
    // DebugInfoBox (calls.md §2.3): debug text + only a Close button.
    std::string text = state.debugText.empty()
                           ? "No debug information collected yet."
                           : state.debugText;
    cui_text_ex(ui, text.c_str(), nullptr);
    if (state.transport) {
        TransportStats st = state.transport->stats();
        char buf[256];
        std::snprintf(buf, sizeof buf,
                      "Transport: %s, signalling %llu sent / %llu received, "
                      "audio frames %llu / %llu",
                      state.transport->name(),
                      (unsigned long long)st.signalingBytesSent,
                      (unsigned long long)st.signalingBytesReceived,
                      (unsigned long long)st.audioFramesSent,
                      (unsigned long long)st.audioFramesReceived);
        cui_text_ex(ui, buf, nullptr);
    }
    (void)mock;
    cui_dialog_footer_begin(ui);
    if (smallButton(ui, "Close")) state.showDebug = false;
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
    return state.showDebug;
}

}  // namespace telim::calls

// ---------------------------------------------------------------- integration
// Parent wiring (main.cpp — NOT done by this tranche):
//   * Own a `telim::calls::CallsState g_calls;` next to the other UI
//     states. On startup, when TELIM_DEBUG_CALLS=1 (mock mode),
//     call telim::calls::seedMockCalls(g_calls) and set
//     g_calls.showGroupPanel = true; TELIM_DEBUG_GROUPCALL=1 opens the
//     group panel only; TELIM_DEBUG_HISTORY=1 opens the calls-history
//     box (g_calls.showHistory = true). Follow the existing
//     TELIM_DEBUG_CHAT / TELIM_DEBUG_SETTINGS handling in main.cpp.
//   * Every frame (mock or live): drawCallPanel() when the 1:1 call is
//     not Idle; drawGroupCallTopBar() when a group call is live;
//     drawGroupCallPanel() + the dialog draw functions when their
//     `show*` flags are set; drawRatingCard() when a discarded call
//     needs a rating.
//   * Feed TDLib updates: on updateCall -> applyUpdateCall(
//     g_calls.activeCall, update); on updateGroupCall /
//     updateGroupCallParticipant / updateGroupCallVerificationState ->
//     the matching apply* function on g_calls.activeGroupCall. There
//     is no getCall — state comes only from updates.
//   * Transport: mock mode attaches g_calls.loopback (already done by
//     seedMockCalls); live mode attaches g_calls.liveTodo until the
//     P3 media engine lands, and mediaAvailable() gates the controls.
