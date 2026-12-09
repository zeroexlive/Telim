// Telim calls tests: pure logic only (1:1 + group-call state machines,
// request builders, update parsing, emoji fingerprint, rating,
// participants/volume, transport loopback, conference honesty, history
// formatting, mock seeding). No CUI calls are executed here — rendering
// is verified by screenshot, not by unit test — but the module's
// translation unit is compiled and linked (with libcui.a) so the render
// functions are at least link-checked.
// Compile: g++ -std=c++17 -Wall -Wextra -I src -I build/_deps/cui-src/include
//          tests/test_calls.cpp src/ui/calls.cpp src/data/model.cpp
//          src/tdlib_client.cpp build/_deps/cui-build/libcui.a
//          -o /tmp/test_calls && /tmp/test_calls

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "data/model.h"
#include "tdlib_client.h"
#include "ui/calls.h"

static int failures = 0;
static int checks = 0;
#define CHECK(cond)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(cond)) {                                                 \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                \
        }                                                              \
    } while (0)

namespace {

using telim::Json;
using telim::calls::Call;
using telim::calls::CallProblem;
using telim::calls::CallState;
using telim::calls::GroupCall;
using telim::calls::GroupCallState;
using telim::calls::GroupMuteState;
using telim::calls::GroupParticipant;

Json obj(const char *type) {
    Json j = Json::makeObj();
    j.set("@type", Json::makeStr(type));
    return j;
}

std::string typeOf(const Json &j) {
    const Json *t = j.find("@type");
    return t ? t->asString() : std::string();
}
int64_t fieldInt(const Json &j, const char *key) {
    const Json *v = j.find(key);
    return v ? v->asInt() : -9999;
}
std::string fieldStr(const Json &j, const char *key) {
    const Json *v = j.find(key);
    return v ? v->asString() : std::string("<missing>");
}
bool fieldBool(const Json &j, const char *key) {
    const Json *v = j.find(key);
    return v ? v->asBool(false) : false;
}

Json callStateObj(const char *type) { return obj(type); }

Json makeCallJson(const char *stateType) {
    Json c = obj("call");
    c.set("id", Json::makeInt(7));
    c.set("user_id", Json::makeInt(42));
    c.set("is_video", Json::makeBool(true));
    c.set("is_outgoing", Json::makeBool(true));
    c.set("duration", Json::makeInt(30));
    c.set("state", callStateObj(stateType));
    return c;
}

// ---------------------------------------------------------- 1:1 state machine
void testCallStateMachine() {
    CallState s = CallState::Idle;
    CHECK(telim::calls::transitionCall(s, CallState::Pending));
    CHECK(s == CallState::Pending);
    CHECK(telim::calls::transitionCall(s, CallState::WaitingConfirmation));
    CHECK(!telim::calls::transitionCall(s, CallState::Ready));  // skip keys
    CHECK(s == CallState::WaitingConfirmation);
    CHECK(telim::calls::transitionCall(s, CallState::ExchangingKeys));
    CHECK(telim::calls::transitionCall(s, CallState::Ready));
    CHECK(telim::calls::callIsLive(s));
    CHECK(!telim::calls::transitionCall(s, CallState::Pending));  // no rewind
    CHECK(telim::calls::transitionCall(s, CallState::HangingUp));
    CHECK(telim::calls::transitionCall(s, CallState::Discarded));
    CHECK(telim::calls::transitionCall(s, CallState::Idle));
    CHECK(!telim::calls::transitionCall(s, CallState::Discarded));  // from Idle
    CHECK(!telim::calls::transitionCall(s, CallState::Ready));

    // Incoming path.
    CallState in = CallState::Idle;
    CHECK(telim::calls::transitionCall(in, CallState::Ringing));
    CHECK(telim::calls::callIsLive(in));
    CHECK(telim::calls::transitionCall(in, CallState::ExchangingKeys));
    CHECK(telim::calls::transitionCall(in, CallState::Ready));

    // Busy + redial.
    CallState busy = CallState::Pending;
    CHECK(telim::calls::transitionCall(busy, CallState::Busy));
    CHECK(!telim::calls::callIsLive(busy));
    CHECK(telim::calls::transitionCall(busy, CallState::Pending));

    CHECK(std::string(telim::calls::callStateName(CallState::Ready)) == "Ready");
    CHECK(std::string(telim::calls::callStateName(CallState::Discarded)) ==
          "Discarded");
    CHECK(!telim::calls::callIsLive(CallState::Idle));
    CHECK(!telim::calls::callIsLive(CallState::Discarded));
    CHECK(!telim::calls::callIsLive(CallState::Error));
    CHECK(telim::calls::callIsLive(CallState::Ringing));
}

// ---------------------------------------------------------- 1:1 builders
void testCallBuilders() {
    Json create = telim::calls::buildCreateCall(42, true);
    CHECK(typeOf(create) == "createCall");
    CHECK(fieldInt(create, "user_id") == 42);
    CHECK(fieldBool(create, "is_video"));
    const Json *proto = create.find("protocol");
    CHECK(proto && typeOf(*proto) == "callProtocol");
    CHECK(proto && fieldBool(*proto, "udp_p2p"));
    CHECK(proto && fieldInt(*proto, "min_layer") == 65);
    CHECK(proto && fieldInt(*proto, "max_layer") == 92);

    Json accept = telim::calls::buildAcceptCall(7);
    CHECK(typeOf(accept) == "acceptCall");
    CHECK(fieldInt(accept, "call_id") == 7);

    std::vector<uint8_t> sig = {1, 2, 3, 4};
    Json sigReq = telim::calls::buildSendCallSignalingData(7, sig);
    CHECK(typeOf(sigReq) == "sendCallSignalingData");
    CHECK(fieldInt(sigReq, "call_id") == 7);
    CHECK(fieldStr(sigReq, "data").size() == 4);

    Json disc = telim::calls::buildDiscardCall(7, false, "", 137, true, 0);
    CHECK(typeOf(disc) == "discardCall");
    CHECK(fieldInt(disc, "duration") == 137);
    CHECK(fieldBool(disc, "is_video"));
    CHECK(fieldInt(disc, "connection_id") == 0);

    Json rating = telim::calls::buildSendCallRating(
        7, 5, "great", {"callProblemEcho"});
    CHECK(typeOf(rating) == "sendCallRating");
    CHECK(fieldInt(rating, "rating") == 5);
    CHECK(fieldStr(rating, "comment") == "great");
    const Json *cid = rating.find("call_id");
    CHECK(cid && typeOf(*cid) == "inputCallDiscarded");
    CHECK(cid && fieldInt(*cid, "call_id") == 7);
    const Json *probs = rating.find("problems");
    CHECK(probs && probs->isArray() && probs->arr.size() == 1);
    CHECK(probs && typeOf(probs->arr[0]) == "callProblemEcho");

    Json dbg = telim::calls::buildSendCallDebugInformation(7, "debug-blob");
    CHECK(typeOf(dbg) == "sendCallDebugInformation");
    CHECK(fieldStr(dbg, "debug_information") == "debug-blob");
    Json log = telim::calls::buildSendCallLog(7, "/tmp/call.log");
    CHECK(typeOf(log) == "sendCallLog");
    const Json *file = log.find("log_file");
    CHECK(file && typeOf(*file) == "inputFileLocal");
    CHECK(file && fieldStr(*file, "path") == "/tmp/call.log");

    // Senders with an unavailable (stub) client return 0, never crash.
    telim::TdClient td;
    CHECK(!td.available());
    CHECK(telim::calls::sendCreateCall(td, 42, true) == 0);
    CHECK(telim::calls::sendAcceptCall(td, 7) == 0);
    CHECK(telim::calls::sendCallSignalingData(td, 7, sig) == 0);
    CHECK(telim::calls::sendDiscardCall(td, 7, false, "", 0, true, 0) == 0);
    CHECK(telim::calls::sendCallRating(td, 7, 5, "", {}) == 0);
}

// ---------------------------------------------------------- 1:1 update parse
void testCallUpdateParse() {
    // Incoming pending -> Ringing.
    Json pending = makeCallJson("callStatePending");
    Json *st = const_cast<Json *>(pending.find("state"));
    st->set("is_created", Json::makeBool(false));
    st->set("is_received", Json::makeBool(true));
    Call c;
    CHECK(telim::calls::applyCallObject(c, pending));
    CHECK(c.id == 7 && c.userId == 42 && c.isVideo && c.isOutgoing);
    CHECK(c.state == CallState::Ringing);

    // Ready with emojis.
    Json ready = makeCallJson("callStateReady");
    Json *rs = const_cast<Json *>(ready.find("state"));
    Json emojis = Json::makeArr();
    emojis.push(Json::makeStr("😀"));
    emojis.push(Json::makeStr("🦊"));
    emojis.push(Json::makeStr("🚀"));
    emojis.push(Json::makeStr("🍕"));
    rs->set("emojis", std::move(emojis));
    rs->set("allow_p2p", Json::makeBool(true));
    rs->set("is_group_call_supported", Json::makeBool(true));
    Call c2;
    c2.state = CallState::ExchangingKeys;
    CHECK(telim::calls::applyCallObject(c2, ready));
    CHECK(c2.state == CallState::Ready);
    CHECK(c2.emojis.size() == 4 && c2.emojis[1] == "🦊");
    CHECK(c2.allowP2p && c2.isGroupCallSupported);
    CHECK(c2.startedAt != 0);

    // updateCall wrapper.
    Json upd = obj("updateCall");
    upd.set("call", ready);
    Call c3;
    c3.state = CallState::ExchangingKeys;
    CHECK(telim::calls::applyUpdateCall(c3, upd));
    CHECK(c3.state == CallState::Ready);
    Json notUpd = obj("updateGroupCall");
    CHECK(!telim::calls::applyUpdateCall(c3, notUpd));
    Json notCall = obj("groupCall");
    CHECK(!telim::calls::applyCallObject(c3, notCall));

    // Discarded with the rating gate.
    Json disc = makeCallJson("callStateDiscarded");
    Json *ds = const_cast<Json *>(disc.find("state"));
    Json reason = obj("callDiscardReasonHungUp");
    ds->set("reason", std::move(reason));
    ds->set("need_rating", Json::makeBool(true));
    ds->set("need_debug_information", Json::makeBool(false));
    ds->set("need_log", Json::makeBool(true));
    Call c4;
    c4.state = CallState::Ready;
    CHECK(telim::calls::applyCallObject(c4, disc));
    CHECK(c4.state == CallState::Discarded);
    CHECK(c4.needRating && !c4.needDebugInformation && c4.needLog);
    CHECK(c4.discardReason == "callDiscardReasonHungUp");

    // Error with a busy message -> Busy.
    Json err = makeCallJson("callStateError");
    Json *es = const_cast<Json *>(err.find("state"));
    Json eobj = obj("error");
    eobj.set("message", Json::makeStr("user is busy"));
    es->set("error", std::move(eobj));
    Call c5;
    c5.state = CallState::Pending;
    CHECK(telim::calls::applyCallObject(c5, err));
    CHECK(c5.state == CallState::Busy);
    CHECK(c5.error == "user is busy");

    // parseReadyEmojis on a non-ready object is empty.
    CHECK(telim::calls::parseReadyEmojis(callStateObj("callStatePending")).empty());
}

// ---------------------------------------------------------- fingerprint/rating
void testFingerprintAndRating() {
    std::vector<uint8_t> key(32);
    for (int i = 0; i < 32; i++) key[i] = (uint8_t)(i * 7 + 1);
    auto fp = telim::calls::fingerprintFromKeyBytes(key);
    CHECK(fp.size() == 4);
    auto fp2 = telim::calls::fingerprintFromKeyBytes(key);
    CHECK(fp == fp2);  // deterministic
    std::vector<uint8_t> keyB(32, 9);
    auto fpB = telim::calls::fingerprintFromKeyBytes(keyB);
    CHECK(fpB.size() == 4);
    CHECK(fp != fpB);  // different key -> (almost surely) different print
    CHECK(telim::calls::fingerprintFromKeyBytes({1, 2, 3}).empty());
    CHECK(telim::calls::fingerprintMatches(fp, fp2));
    CHECK(!telim::calls::fingerprintMatches(fp, fpB));
    CHECK(!telim::calls::fingerprintMatches(fp, {"😀"}));

    CHECK(telim::calls::ratingValid(1) && telim::calls::ratingValid(5));
    CHECK(!telim::calls::ratingValid(0) && !telim::calls::ratingValid(6));
    CHECK(telim::calls::ratingShowsBurst(5));
    CHECK(!telim::calls::ratingShowsBurst(4));  // threshold is 5 (UNVERIFIED)
    CHECK(!telim::calls::ratingShowsBurst(0));
    CHECK(std::string(telim::calls::callProblemTlType(CallProblem::Echo)) ==
          "callProblemEcho");
    CHECK(std::string(telim::calls::callProblemTlType(CallProblem::PixelatedVideo)) ==
          "callProblemPixelatedVideo");
    auto types = telim::calls::callProblemTypes(
        {CallProblem::Noise, CallProblem::Dropped});
    CHECK(types.size() == 2 && types[0] == "callProblemNoise" &&
          types[1] == "callProblemDropped");
}

// ---------------------------------------------------------- group state machine
void testGroupStateMachine() {
    GroupCallState s = GroupCallState::Idle;
    CHECK(telim::calls::transitionGroupCall(s, GroupCallState::Creating));
    CHECK(telim::calls::transitionGroupCall(s, GroupCallState::Waiting));
    CHECK(telim::calls::transitionGroupCall(s, GroupCallState::Joining));
    CHECK(!telim::calls::transitionGroupCall(s, GroupCallState::Joined));  // via Connecting
    CHECK(telim::calls::transitionGroupCall(s, GroupCallState::Connecting));
    CHECK(telim::calls::transitionGroupCall(s, GroupCallState::Joined));
    CHECK(!telim::calls::transitionGroupCall(s, GroupCallState::Creating));
    CHECK(telim::calls::transitionGroupCall(s, GroupCallState::HangingUp));
    CHECK(telim::calls::transitionGroupCall(s, GroupCallState::Ended));
    CHECK(telim::calls::transitionGroupCall(s, GroupCallState::Idle));
    CHECK(std::string(telim::calls::groupCallStateName(GroupCallState::Joined)) ==
          "Joined");
    CHECK(std::string(telim::calls::groupMuteStateName(GroupMuteState::ForceMuted)) ==
          "ForceMuted");

    // Big mute button labels (calls.md §3.3).
    CHECK(telim::calls::bigMuteButtonLabel(GroupCallState::Waiting,
                                           GroupMuteState::Muted, true, false,
                                           false) == "Set reminder");
    CHECK(telim::calls::bigMuteButtonLabel(GroupCallState::Waiting,
                                           GroupMuteState::Muted, true, true,
                                           false) == "Cancel reminder");
    CHECK(telim::calls::bigMuteButtonLabel(GroupCallState::Joining,
                                           GroupMuteState::Muted, false, false,
                                           false) == "Connecting");
    CHECK(telim::calls::bigMuteButtonLabel(GroupCallState::Waiting,
                                           GroupMuteState::Muted, false, false,
                                           false) == "Start now");
    CHECK(telim::calls::bigMuteButtonLabel(GroupCallState::Joined,
                                           GroupMuteState::ForceMuted, false,
                                           false, false) == "Force muted");
    CHECK(telim::calls::bigMuteButtonLabel(GroupCallState::Joined,
                                           GroupMuteState::RaisedHand, false,
                                           false, false) == "Raised hand");
    CHECK(telim::calls::bigMuteButtonLabel(GroupCallState::Joined,
                                           GroupMuteState::Muted, false, false,
                                           false) == "Unmute");
    CHECK(telim::calls::bigMuteButtonLabel(GroupCallState::Joined,
                                           GroupMuteState::Active, false, false,
                                           true) == "You are live");
    CHECK(telim::calls::bigMuteButtonLabel(GroupCallState::Joined,
                                           GroupMuteState::Active, false, false,
                                           false) == "Mute");
}

// ---------------------------------------------------------- participants/volume
void testParticipantsAndVolume() {
    CHECK(telim::calls::clampVolumeLevel(-5) == 0);
    CHECK(telim::calls::clampVolumeLevel(25000) == 20000);
    CHECK(telim::calls::clampVolumeLevel(12345) == 12345);
    CHECK(telim::calls::volumeLevelPercent(10000) == 100);
    CHECK(telim::calls::volumeLevelPercent(20000) == 200);
    CHECK(telim::calls::volumeLevelPercent(0) == 0);
    CHECK(telim::calls::percentToVolumeLevel(100) == 10000);
    CHECK(telim::calls::percentToVolumeLevel(200) == 20000);
    CHECK(telim::calls::percentToVolumeLevel(250) == 20000);
    CHECK(telim::calls::percentToVolumeLevel(-10) == 0);
    CHECK(telim::calls::percentToVolumeLevel(
              telim::calls::volumeLevelPercent(7500)) == 7500);

    GroupParticipant p;
    p.isSpeaking = true;
    CHECK(telim::calls::participantRowState(p, false, false) ==
          telim::calls::ParticipantRowState::Active);
    p.isSpeaking = false;
    p.isHandRaised = true;
    CHECK(telim::calls::participantRowState(p, false, false) ==
          telim::calls::ParticipantRowState::RaisedHand);
    p.isHandRaised = false;
    p.isMutedForAll = true;
    CHECK(telim::calls::participantRowState(p, false, false) ==
          telim::calls::ParticipantRowState::Muted);
    p.isMutedForAll = false;
    CHECK(telim::calls::participantRowState(p, true, false) ==
          telim::calls::ParticipantRowState::Invited);
    CHECK(telim::calls::participantRowState(p, false, true) ==
          telim::calls::ParticipantRowState::Calling);
    GroupParticipant idle;
    CHECK(telim::calls::participantRowState(idle, false, false) ==
          telim::calls::ParticipantRowState::Inactive);
}

// ---------------------------------------------------------- group builders
void testGroupBuilders() {
    Json vc = telim::calls::buildCreateVideoChat(-3, "Weekly", 0, false);
    CHECK(typeOf(vc) == "createVideoChat");
    CHECK(fieldInt(vc, "chat_id") == -3);
    CHECK(fieldStr(vc, "title") == "Weekly");
    CHECK(fieldInt(vc, "start_date") == 0);
    CHECK(!fieldBool(vc, "is_rtmp_stream"));

    Json gc = telim::calls::buildCreateGroupCall(true, false);
    CHECK(typeOf(gc) == "createGroupCall");
    const Json *jp = gc.find("join_parameters");
    CHECK(jp && typeOf(*jp) == "groupCallJoinParameters");
    CHECK(jp && fieldBool(*jp, "is_muted"));
    CHECK(jp && !fieldBool(*jp, "is_my_video_enabled"));

    Json join = telim::calls::buildJoinGroupCallByLink("https://t.me/+x", false, true);
    CHECK(typeOf(join) == "joinGroupCall");
    const Json *in = join.find("input_group_call");
    CHECK(in && typeOf(*in) == "inputGroupCallLink");
    CHECK(in && fieldStr(*in, "link") == "https://t.me/+x");
    Json joinMsg = telim::calls::buildJoinGroupCallByMessage(-3, 99, true, false);
    const Json *in2 = joinMsg.find("input_group_call");
    CHECK(in2 && typeOf(*in2) == "inputGroupCallMessage");
    CHECK(in2 && fieldInt(*in2, "message_id") == 99);

    Json jv = telim::calls::buildJoinVideoChat(201, 42, true, false, "hash");
    CHECK(typeOf(jv) == "joinVideoChat");
    CHECK(fieldInt(jv, "group_call_id") == 201);
    CHECK(fieldStr(jv, "invite_hash") == "hash");
    const Json *pid = jv.find("participant_id");
    CHECK(pid && typeOf(*pid) == "messageSenderUser");
    CHECK(pid && fieldInt(*pid, "user_id") == 42);

    CHECK(typeOf(telim::calls::buildGetGroupCall(201)) == "getGroupCall");
    CHECK(typeOf(telim::calls::buildStartScheduledVideoChat(201)) ==
          "startScheduledVideoChat");
    Json notif = telim::calls::buildToggleVideoChatEnabledStartNotification(201, true);
    CHECK(fieldBool(notif, "enabled_start_notification"));
    Json ss = telim::calls::buildStartGroupCallScreenSharing(201, 5, "payload");
    CHECK(typeOf(ss) == "startGroupCallScreenSharing");
    CHECK(fieldInt(ss, "audio_source_id") == 5);
    CHECK(fieldStr(ss, "payload") == "payload");
    CHECK(typeOf(telim::calls::buildToggleGroupCallScreenSharingIsPaused(201, true)) ==
          "toggleGroupCallScreenSharingIsPaused");
    CHECK(typeOf(telim::calls::buildEndGroupCallScreenSharing(201)) ==
          "endGroupCallScreenSharing");
    Json title = telim::calls::buildSetVideoChatTitle(201, "New title");
    CHECK(fieldStr(title, "title") == "New title");
    CHECK(typeOf(telim::calls::buildToggleVideoChatMuteNewParticipants(201, true)) ==
          "toggleVideoChatMuteNewParticipants");
    CHECK(typeOf(telim::calls::buildToggleGroupCallAreMessagesAllowed(201, false)) ==
          "toggleGroupCallAreMessagesAllowed");
    Json stars = telim::calls::buildSetGroupCallPaidMessageStarCount(201, 50);
    CHECK(fieldInt(stars, "paid_message_star_count") == 50);
    Json msg = telim::calls::buildSendGroupCallMessage(201, "hello", 10);
    CHECK(typeOf(msg) == "sendGroupCallMessage");
    CHECK(fieldInt(msg, "paid_message_star_count") == 10);
    const Json *ft = msg.find("text");
    CHECK(ft && typeOf(*ft) == "formattedText");
    CHECK(ft && fieldStr(*ft, "text") == "hello");
    Json inv = telim::calls::buildInviteGroupCallParticipant(201, 42, true);
    CHECK(fieldInt(inv, "user_id") == 42 && fieldBool(inv, "is_video"));
    CHECK(typeOf(telim::calls::buildDeclineGroupCallInvitation(-3, 99)) ==
          "declineGroupCallInvitation");
    Json ban = telim::calls::buildBanGroupCallParticipants(201, {1, 2});
    const Json *ids = ban.find("user_ids");
    CHECK(ids && ids->arr.size() == 2);
    Json invV = telim::calls::buildInviteVideoChatParticipants(201, {3});
    CHECK(typeOf(invV) == "inviteVideoChatParticipants");
    Json link = telim::calls::buildGetVideoChatInviteLink(201, true);
    CHECK(fieldBool(link, "can_self_unmute"));
    CHECK(typeOf(telim::calls::buildRevokeGroupCallInviteLink(201)) ==
          "revokeGroupCallInviteLink");
    Json rec = telim::calls::buildStartGroupCallRecording(201, "T", true, false);
    CHECK(fieldStr(rec, "title") == "T" && fieldBool(rec, "record_video"));
    CHECK(!fieldBool(rec, "use_portrait_orientation"));
    CHECK(typeOf(telim::calls::buildEndGroupCallRecording(201)) ==
          "endGroupCallRecording");
    CHECK(typeOf(telim::calls::buildToggleGroupCallIsMyVideoPaused(201, true)) ==
          "toggleGroupCallIsMyVideoPaused");
    CHECK(typeOf(telim::calls::buildToggleGroupCallIsMyVideoEnabled(201, true)) ==
          "toggleGroupCallIsMyVideoEnabled");
    Json mute = telim::calls::buildToggleGroupCallParticipantIsMuted(201, 42, true);
    CHECK(fieldBool(mute, "is_muted"));
    Json hand = telim::calls::buildToggleGroupCallParticipantIsHandRaised(201, 42, true);
    CHECK(fieldBool(hand, "is_hand_raised"));
    Json vol = telim::calls::buildSetGroupCallParticipantVolumeLevel(201, 42, 99999);
    CHECK(fieldInt(vol, "volume_level") == 20000);  // clamped
    Json parts = telim::calls::buildGetGroupCallParticipantsByLink("https://t.me/+x", 100);
    CHECK(fieldInt(parts, "limit") == 100);
    CHECK(typeOf(telim::calls::buildLoadGroupCallParticipants(201, 50)) ==
          "loadGroupCallParticipants");
    CHECK(typeOf(telim::calls::buildLeaveGroupCall(201)) == "leaveGroupCall");
    CHECK(typeOf(telim::calls::buildEndGroupCall(201)) == "endGroupCall");
    CHECK(typeOf(telim::calls::buildGetGroupCallStreams(201)) ==
          "getGroupCallStreams");
    Json seg = telim::calls::buildGetGroupCallStreamSegment(
        201, 1000, 1, 2, "groupCallVideoQualityMedium");
    CHECK(typeOf(seg) == "getGroupCallStreamSegment");
    CHECK(fieldInt(seg, "time_offset") == 1000);
    const Json *q = seg.find("video_quality");
    CHECK(q && typeOf(*q) == "groupCallVideoQualityMedium");
    Json rtmp = telim::calls::buildGetVideoChatRtmpUrl(-3);
    CHECK(typeOf(rtmp) == "getVideoChatRtmpUrl");
    CHECK(typeOf(telim::calls::buildReplaceVideoChatRtmpUrl(-3)) ==
          "replaceVideoChatRtmpUrl");
    std::vector<uint8_t> data = {9, 8, 7};
    Json enc = telim::calls::buildEncryptGroupCallData(
        201, "groupCallDataChannelMain", data, 2);
    CHECK(typeOf(enc) == "encryptGroupCallData");
    CHECK(fieldInt(enc, "unencrypted_prefix_size") == 2);
    Json dec = telim::calls::buildDecryptGroupCallData(
        201, 42, "groupCallDataChannelScreenSharing", data);
    CHECK(typeOf(dec) == "decryptGroupCallData");
}

// ---------------------------------------------------------- group update parse
Json makeGroupCallJson() {
    Json g = obj("groupCall");
    g.set("id", Json::makeInt(201));
    g.set("title", Json::makeStr("Weekly"));
    g.set("invite_link", Json::makeStr("https://t.me/+x"));
    g.set("scheduled_start_date", Json::makeInt(0));
    g.set("is_active", Json::makeBool(true));
    g.set("is_video_chat", Json::makeBool(true));
    g.set("is_joined", Json::makeBool(true));
    g.set("is_owned", Json::makeBool(true));
    g.set("can_be_managed", Json::makeBool(true));
    g.set("participant_count", Json::makeInt(3));
    g.set("is_my_video_enabled", Json::makeBool(true));
    g.set("mute_new_participants", Json::makeBool(false));
    g.set("are_messages_allowed", Json::makeBool(true));
    g.set("record_duration", Json::makeInt(42));
    g.set("is_video_recorded", Json::makeBool(true));
    g.set("duration", Json::makeInt(0));
    return g;
}

Json makeParticipantJson(int64_t userId, const std::string &order,
                         bool speaking, bool handRaised) {
    Json p = obj("groupCallParticipant");
    Json sender = obj("messageSenderUser");
    sender.set("user_id", Json::makeInt(userId));
    p.set("participant_id", std::move(sender));
    p.set("audio_source_id", Json::makeInt(11));
    p.set("is_speaking", Json::makeBool(speaking));
    p.set("is_hand_raised", Json::makeBool(handRaised));
    p.set("is_muted_for_all_users", Json::makeBool(false));
    p.set("is_muted_for_current_user", Json::makeBool(false));
    p.set("volume_level", Json::makeInt(10000));
    p.set("order", Json::makeStr(order));
    return p;
}

void testGroupUpdateParse() {
    GroupCall g;
    CHECK(telim::calls::applyGroupCallObject(g, makeGroupCallJson()));
    CHECK(g.id == 201 && g.title == "Weekly");
    CHECK(g.isVideoChat && g.isJoined && g.isOwned && g.canBeManaged);
    CHECK(g.participantCount == 3 && g.recordDuration == 42);
    CHECK(g.isVideoRecorded && g.areMessagesAllowed);
    CHECK(g.state == GroupCallState::Joined);
    Json notGroup = obj("call");
    CHECK(!telim::calls::applyGroupCallObject(g, notGroup));

    Json upd = obj("updateGroupCall");
    upd.set("group_call", makeGroupCallJson());
    GroupCall g2;
    CHECK(telim::calls::applyUpdateGroupCall(g2, upd));
    CHECK(g2.id == 201);

    // Participant upsert / update / remove-via-empty-order / sort.
    GroupCall g3;
    g3.id = 201;
    CHECK(telim::calls::upsertGroupParticipant(g3, makeParticipantJson(1, "a", false, false)));
    CHECK(telim::calls::upsertGroupParticipant(g3, makeParticipantJson(2, "z", true, false)));
    CHECK(telim::calls::upsertGroupParticipant(g3, makeParticipantJson(3, "m", false, true)));
    CHECK(g3.participants.size() == 3);
    CHECK(g3.participants[0].userId == 2);  // "z" sorts first
    CHECK(g3.participants[2].userId == 1);  // "a" sorts last
    CHECK(g3.participants[0].isSpeaking);
    CHECK(g3.participants[1].isHandRaised);
    // Update in place keeps the list sorted and size stable.
    CHECK(telim::calls::upsertGroupParticipant(g3, makeParticipantJson(2, "b", false, false)));
    CHECK(g3.participants.size() == 3);
    CHECK(!g3.participants[2].isSpeaking);
    // Empty order removes.
    CHECK(telim::calls::upsertGroupParticipant(g3, makeParticipantJson(2, "", false, false)));
    CHECK(g3.participants.size() == 2);
    CHECK(!telim::calls::removeGroupParticipant(g3, 999));
    CHECK(telim::calls::removeGroupParticipant(g3, 1));
    CHECK(g3.participants.size() == 1);
    Json bad = obj("user");
    CHECK(!telim::calls::upsertGroupParticipant(g3, bad));

    // updateGroupCallParticipant with a mismatched call id is ignored.
    Json updP = obj("updateGroupCallParticipant");
    updP.set("group_call_id", Json::makeInt(999));
    updP.set("participant", makeParticipantJson(9, "q", false, false));
    CHECK(!telim::calls::applyUpdateGroupCallParticipant(g3, updP));
    updP.set("group_call_id", Json::makeInt(201));
    CHECK(telim::calls::applyUpdateGroupCallParticipant(g3, updP));
    CHECK(g3.participants.size() == 2);

    // Verification state.
    Json ver = obj("updateGroupCallVerificationState");
    ver.set("group_call_id", Json::makeInt(201));
    Json em = Json::makeArr();
    em.push(Json::makeStr("😀"));
    em.push(Json::makeStr("🦊"));
    ver.set("emojis", std::move(em));
    CHECK(telim::calls::applyUpdateGroupCallVerificationState(g3, ver));
    CHECK(g3.verificationEmojis.size() == 2);

    // Speaking levels fold into flags.
    telim::calls::applySpeakingLevels(
        g3, {{3, 0.8}, {9, 0.0}});
    bool threeSpeaking = false, nineSpeaking = false;
    for (const auto &p : g3.participants) {
        if (p.userId == 3) threeSpeaking = p.isSpeaking;
        if (p.userId == 9) nineSpeaking = p.isSpeaking;
    }
    CHECK(threeSpeaking && !nineSpeaking);
}

// ---------------------------------------------------------- conference/history
void testConferenceAndHistory() {
    CHECK(!telim::calls::conferenceCreateSupported());
    std::string reason;
    Json req = telim::calls::buildCreateConferenceCall(reason);
    CHECK(req.isNull());
    CHECK(!reason.empty());
    CHECK(reason.find("MTProto") != std::string::npos);

    telim::calls::ConferenceJoinInfo info;
    info.inviterName = "Alice";
    CHECK(telim::calls::conferenceJoinTitle(info).find("Alice") !=
          std::string::npos);
    info.alreadyJoined = true;
    info.alreadyJoinedNames = {"Bob", "Carol"};
    std::string t = telim::calls::conferenceJoinTitle(info);
    CHECK(t.find("Already") != std::string::npos);
    CHECK(t.find("Bob") != std::string::npos);

    CHECK(telim::calls::formatCallDuration(0) == "00:00");
    CHECK(telim::calls::formatCallDuration(65) == "01:05");
    CHECK(telim::calls::formatCallDuration(3661) == "1:01:01");
    CHECK(telim::calls::formatCallDuration(-5) == "00:00");
    CHECK(telim::calls::formatCallDurationShort(30) == "30 s");
    CHECK(telim::calls::formatCallDurationShort(90) == "1 min");
    CHECK(telim::calls::formatCallDurationShort(3600) == "1 h 0 min");

    int64_t now = 1765200000;  // a fixed "now" for date labels
    CHECK(telim::calls::callHistoryDateLabel(now, now) == "Today");
    CHECK(telim::calls::callHistoryDateLabel(now - 86400, now) == "Yesterday");
    std::string older = telim::calls::callHistoryDateLabel(now - 5 * 86400, now);
    CHECK(older != "Today" && older != "Yesterday" && !older.empty());
}

// ---------------------------------------------------------- transport
void testTransport() {
    telim::calls::LoopbackTransport lb;
    CHECK(std::string(lb.name()) == "loopback");
    CHECK(lb.state() == telim::calls::TransportState::Idle);
    std::vector<uint8_t> out;
    CHECK(!lb.produceSignaling(out));  // not started
    std::vector<int16_t> pcm = {1, 2, 3};
    CHECK(!lb.sendAudioFrame(pcm));
    lb.start();
    CHECK(lb.state() == telim::calls::TransportState::Connected);
    CHECK(lb.stats().signalBars == 4);
    std::vector<uint8_t> sig = {10, 20, 30};
    CHECK(lb.consumeSignaling(sig));
    CHECK(lb.produceSignaling(out));
    CHECK(out == sig);  // loopback: what went in comes out
    CHECK(lb.stats().signalingBytesReceived == 3);
    CHECK(lb.stats().signalingBytesSent == 3);
    CHECK(lb.sendAudioFrame(pcm));
    std::vector<int16_t> back;
    CHECK(lb.receiveAudioFrame(back));
    CHECK(back == pcm);
    CHECK(!lb.receiveAudioFrame(back));  // queue drained
    CHECK(lb.stats().audioFramesSent == 1);
    CHECK(lb.stats().audioFramesReceived == 1);
    lb.stop();
    CHECK(lb.state() == telim::calls::TransportState::Disconnected);
    CHECK(!lb.sendAudioFrame(pcm));

    telim::calls::LiveTransport live;
    CHECK(std::string(live.name()) == "live-todo-p3");
    CHECK(live.state() == telim::calls::TransportState::Failed);
    CHECK(live.lastError().find("TODO(P3)") != std::string::npos);
    CHECK(!live.produceSignaling(out));
    CHECK(!live.consumeSignaling(sig));
    CHECK(!live.sendAudioFrame(pcm));
    CHECK(!live.receiveAudioFrame(back));
}

// ---------------------------------------------------------- mock seed
void testMockSeed() {
    telim::calls::CallsState state;
    telim::calls::seedMockCalls(state);
    CHECK(state.activeCall.state == CallState::Ready);
    CHECK(state.activeCall.peerName == "Alice");
    CHECK(state.activeCall.emojis.size() == 4);
    CHECK(state.activeCall.isVideo);
    CHECK(state.activeGroupCall.state == GroupCallState::Joined);
    CHECK(state.activeGroupCall.participants.size() == 3);
    CHECK(state.activeGroupCall.messages.size() == 1);
    CHECK(state.history.size() == 3);
    CHECK(state.history[1].missed);
    CHECK(state.history[2].isGroup);
    CHECK(state.transport != nullptr);
    CHECK(state.transport->state() == telim::calls::TransportState::Connected);
    CHECK(state.showTopBar);

    telim::data::Session session;
    telim::calls::seedMockCalls(session);
    CHECK(session.chat(-2) != nullptr);
    CHECK(session.chat(-3) != nullptr);
    telim::calls::seedMockCalls(session);  // safe to call twice
    CHECK(session.chat(-2) != nullptr);
}

}  // namespace

int main() {
    testCallStateMachine();
    testCallBuilders();
    testCallUpdateParse();
    testFingerprintAndRating();
    testGroupStateMachine();
    testParticipantsAndVolume();
    testGroupBuilders();
    testGroupUpdateParse();
    testConferenceAndHistory();
    testTransport();
    testMockSeed();
    std::printf("test_calls: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
