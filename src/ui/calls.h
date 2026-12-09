// Telim — calls/ (1:1 + group calls).
//
// Behaviour reference: tdesktop `calls/` as documented in
// ~/workspace/analysis/tdesktop-review/calls.md (behaviour reference
// only — tdesktop is GPLv3, no code copied). The note's §5 is the spec:
// signalling is TDLib-covered, media transport is custom, conference
// calls have NO TDLib function at all.
//
// TDLib verification (td_api.tl v1.8.71, grepped 9 Dec 2026):
//   * 1:1: createCall tl:16005, acceptCall tl:16008,
//     sendCallSignalingData tl:16011, discardCall tl:16020,
//     sendCallRating tl:16027, sendCallDebugInformation tl:16030,
//     sendCallLog tl:16033. State arrives ONLY as updateCall tl:12131
//     (there is NO getCall function); callStateReady tl:8069 carries
//     protocol/servers/config/encryption_key/emojis/allow_p2p/
//     is_group_call_supported, callStateDiscarded tl:8079 carries
//     need_rating/need_debug_information/need_log (the rating gate).
//   * Group: createVideoChat tl:16050, createGroupCall tl:16053,
//     getVideoChatRtmpUrl tl:16056, replaceVideoChatRtmpUrl tl:16059,
//     getGroupCall tl:16068, startScheduledVideoChat tl:16071,
//     toggleVideoChatEnabledStartNotification tl:16076,
//     joinGroupCall tl:16079, joinVideoChat tl:16086,
//     startGroupCallScreenSharing tl:16097,
//     toggleGroupCallScreenSharingIsPaused tl:16102,
//     endGroupCallScreenSharing tl:16105, setVideoChatTitle tl:16108,
//     toggleVideoChatMuteNewParticipants tl:16111,
//     toggleGroupCallAreMessagesAllowed tl:16114,
//     setGroupCallPaidMessageStarCount tl:16115,
//     sendGroupCallMessage tl:16138, inviteGroupCallParticipant tl:16172,
//     declineGroupCallInvitation tl:16177, banGroupCallParticipants
//     tl:16182, inviteVideoChatParticipants tl:16187,
//     getVideoChatInviteLink tl:16191, revokeGroupCallInviteLink tl:16195,
//     startGroupCallRecording tl:16203, endGroupCallRecording tl:16206,
//     toggleGroupCallIsMyVideoPaused tl:16209,
//     toggleGroupCallIsMyVideoEnabled tl:16212,
//     toggleGroupCallParticipantIsMuted tl:16229,
//     toggleGroupCallParticipantIsHandRaised tl:16233,
//     setGroupCallParticipantVolumeLevel tl:16236,
//     getGroupCallParticipants tl:16247, loadGroupCallParticipants
//     tl:16253, leaveGroupCall tl:16256, endGroupCall tl:16259,
//     getGroupCallStreams tl:16262, getGroupCallStreamSegment tl:16270,
//     encryptGroupCallData tl:16273, decryptGroupCallData tl:16276.
//     State arrives as updateGroupCall tl:12134,
//     updateGroupCallParticipant tl:12139,
//     updateGroupCallVerificationState tl:12151.
//   * Conference: NO createConferenceCall / joinConferenceCall /
//     inviteConferenceCallParticipant in td_api.tl (grep, 9 Dec 2026).
//     tdesktop uses MTPphone_CreateConferenceCall (MTProto-only).
//     conferenceCreateSupported() below is false by design; see
//     TODO(P3) in calls.cpp — never a fake join.
//
// Custom P3 work, marked TODO(P3) and never faked:
//   * Live media transport (RTP/WebRTC/tgvoip equivalent): the
//     Transport interface below + a real in-memory LoopbackTransport
//     (signalling bytes + frame counters, usable in tests and mock
//     mode). A live engine must implement Transport and feed
//     sendCallSignalingData; until then the UI shows an honest
//     "media engine not connected" note and audio/video controls are
//     disabled outside mock mode.
//   * CUI has no video widget: the remote-video area and the tile grid
//     render as labelled placeholder tiles (participant name + state)
//     until a CUI video surface lands — a design decision, flagged in
//     the UI text, not an assumption.
//   * Broadcast playback UI: tdesktop's broadcast/ is an engine with
//     no buttons/strings (calls.md §2.15, UNVERIFIED hosting UI).
//     getGroupCallStreams/getGroupCallStreamSegment request builders
//     are provided; no player UI is faked here.

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <cui/cui.h>

#include "data/model.h"
#include "json.h"
#include "tdlib_client.h"

namespace telim::calls {

// ---------------------------------------------------------------- 1:1 calls
// TDLib call states (callState* in td_api.tl) plus the display states
// tdesktop's panel distinguishes (calls.md §4.1): an incoming call
// waits in Ringing, a busy peer in Busy, an outgoing call that needs
// the user to confirm in WaitingConfirmation.
enum class CallState {
    Idle,                // no call
    Pending,             // callStatePending (created / received)
    Ringing,             // incoming, waiting for answer (display state)
    Busy,                // peer busy (display state, from callStateError)
    WaitingConfirmation, // outgoing, waiting for user confirmation
    ExchangingKeys,      // callStateExchangingKeys
    Ready,               // callStateReady — media may start
    HangingUp,           // callStateHangingUp
    Discarded,           // callStateDiscarded
    Error,               // callStateError
};

const char *callStateName(CallState s);
// True when the call is live enough to show the in-call controls
// (mute/camera/screen-share/add-people).
bool callIsLive(CallState s);
// Allowed transitions of the 1:1 state machine (calls.md §4.1).
// Returns false (and leaves `call` untouched) on an illegal move.
bool transitionCall(CallState &from, CallState to);

struct Call {
    int32_t id = 0;          // TDLib call id (0 = not yet created)
    int64_t userId = 0;      // peer user id
    std::string peerName;    // peer display name
    bool isVideo = false;
    bool isOutgoing = false;
    CallState state = CallState::Idle;
    int64_t startedAt = 0;   // unix seconds, 0 = not started
    int32_t durationSec = 0; // live duration while Ready
    // callStateReady fields (tl:8069).
    std::vector<std::string> emojis;  // 4 emoji fingerprint, "" until Ready
    bool allowP2p = false;
    bool isGroupCallSupported = false;
    std::string encryptionKeyHex;  // hex of encryption_key bytes (never logged)
    // callStateDiscarded fields (tl:8079) — the rating gate.
    std::string discardReason;  // e.g. "callDiscardReasonHungUp"
    bool needRating = false;
    bool needDebugInformation = false;
    bool needLog = false;
    std::string error;  // callStateError text
    // Local media state (driven by the transport, not by TDLib).
    bool muted = false;
    bool cameraOn = false;
    bool screenSharing = false;
    bool pinnedOnTop = false;
    int signalBars = 0;  // 0..4, from the media controller
    bool remoteAudioMuted = false;
    bool remoteLowBattery = false;
};

// --- request builders (pure Json; the caller sends via TdClient::send).
// Field names verified against td_api.tl (see the header comment).
Json buildCreateCall(int64_t userId, bool isVideo);
Json buildAcceptCall(int32_t callId);
Json buildSendCallSignalingData(int32_t callId,
                                const std::vector<uint8_t> &data);
Json buildDiscardCall(int32_t callId, bool isDisconnected,
                      const std::string &inviteLink, int32_t duration,
                      bool isVideo, int64_t connectionId);
Json buildSendCallRating(int32_t callId, int32_t rating,
                         const std::string &comment,
                         const std::vector<std::string> &problemTypes);
Json buildSendCallDebugInformation(int32_t callId,
                                   const std::string &debugInformation);
Json buildSendCallLog(int32_t callId, const std::string &logFilePath);

// Convenience senders: build + TdClient::send, returning the @extra id
// (0 when the client is unavailable — mock/stub mode).
int64_t sendCreateCall(TdClient &td, int64_t userId, bool isVideo);
int64_t sendAcceptCall(TdClient &td, int32_t callId);
int64_t sendCallSignalingData(TdClient &td, int32_t callId,
                              const std::vector<uint8_t> &data);
int64_t sendDiscardCall(TdClient &td, int32_t callId, bool isDisconnected,
                        const std::string &inviteLink, int32_t duration,
                        bool isVideo, int64_t connectionId);
int64_t sendCallRating(TdClient &td, int32_t callId, int32_t rating,
                       const std::string &comment,
                       const std::vector<std::string> &problemTypes);

// --- update parsing (updateCall tl:12131; there is no getCall).
// Applies one `call` object (or one updateCall object) to `call`.
// Returns false when the JSON is not a call/updateCall object.
bool applyCallObject(Call &call, const Json &callObj);
bool applyUpdateCall(Call &call, const Json &updateCallObj);
// Parses the `callStateReady.emojis` field (tl:8069).
std::vector<std::string> parseReadyEmojis(const Json &callStateReady);

// --- emoji fingerprint (calls.md §4.3).
// The real fingerprint is the `emojis` field of callStateReady —
// parseReadyEmojis() above. fingerprintFromKeyBytes() is the Telim-local
// deterministic fallback for mock mode: it splits the key bytes into
// 8-byte parts and maps each part to one emoji, giving four emoji.
// UNVERIFIED: tdesktop's exact byte->emoji table was not in the review
// note (calls.md §4.3 describes the split, not the table), so the
// mapping below is Telim's own and must NOT be compared against a
// peer's fingerprint for security decisions — only TDLib's `emojis`
// field is authoritative.
std::vector<std::string> fingerprintFromKeyBytes(
    const std::vector<uint8_t> &keyBytes);
bool fingerprintMatches(const std::vector<std::string> &a,
                        const std::vector<std::string> &b);

// --- rating (calls.md §2.14). Rating is server-gated: only offered
// when callStateDiscarded.need_rating is true.
enum class CallProblem {
    Echo, Noise, Interruptions, DistortedSpeech, SilentLocal,
    SilentRemote, Dropped, DistortedVideo, PixelatedVideo,
};
const char *callProblemTlType(CallProblem p);  // e.g. "callProblemEcho"
std::vector<std::string> callProblemTypes(
    const std::vector<CallProblem> &problems);
bool ratingValid(int32_t rating);  // 1..5
// Burst threshold: UNVERIFIED — the review note records that a rating
// at or above the threshold plays a particle burst
// (calls_rate_call.cpp:371-400) but not the threshold value.
inline constexpr int kRatingBurstThreshold = 5;
bool ratingShowsBurst(int32_t rating);

// ---------------------------------------------------------------- group calls
enum class GroupCallState {
    Idle,
    Creating,    // createVideoChat / createGroupCall sent
    Waiting,     // scheduled, not started yet
    Joining,     // joinGroupCall sent
    Connecting,  // media handshake (chain blocks / join payload)
    Joined,
    FailedHangingUp,
    Failed,
    HangingUp,
    Ended,
};

enum class GroupMuteState {
    Active,
    PushToTalk,  // displayed as Active (calls.md §4.2)
    Muted,
    ForceMuted,  // admin-muted; not clickable as a toggle
    RaisedHand,
};

const char *groupCallStateName(GroupCallState s);
const char *groupMuteStateName(GroupMuteState s);
bool transitionGroupCall(GroupCallState &from, GroupCallState to);
// The big mute button's label (calls.md §2.2/§3.3): Start now /
// Connecting / Set reminder / Cancel reminder / Force muted /
// Raised hand / Unmute / You are live.
std::string bigMuteButtonLabel(const GroupCallState &state,
                               GroupMuteState mute, bool isScheduled,
                               bool reminderSet, bool isLive);

// One participant (groupCallParticipant tl:8188).
struct GroupParticipant {
    int64_t userId = 0;  // participant_id.messageSender user id
    std::string name;    // from the peer cache ("" = unknown yet)
    int32_t audioSourceId = 0;
    int32_t screenSharingAudioSourceId = 0;
    bool hasVideo = false;
    bool videoPaused = false;
    bool hasScreenSharingVideo = false;
    std::string bio;
    bool isCurrentUser = false;
    bool isSpeaking = false;
    bool isHandRaised = false;
    bool canBeMutedForAll = false;
    bool canBeUnmutedForAll = false;
    bool canBeMutedForMe = false;
    bool canBeUnmutedForMe = false;
    bool isMutedForAll = false;
    bool isMutedForMe = false;
    bool canUnmuteSelf = false;
    // TDLib volume_level: 1..20000 in hundredths of a percent
    // (10000 = 100%). 0 here means "unset / default 100%".
    int32_t volumeLevel = 10000;
    std::string order;  // lexicographic order; "" = remove from list
};

// Row state icon (calls.md §3.6): Active / Inactive / Muted /
// Raised hand / Invited / Calling / With access.
enum class ParticipantRowState {
    Active, Inactive, Muted, RaisedHand, Invited, Calling, WithAccess,
};
ParticipantRowState participantRowState(const GroupParticipant &p,
                                        bool invited, bool ringing);

// Volume helpers (calls.md §3.6 #50): slider range 0..200%, mute
// cross-line at zero; release commits the cloud volume.
int32_t clampVolumeLevel(int32_t level);       // to 0..20000
int volumeLevelPercent(int32_t level);         // 10000 -> 100
int32_t percentToVolumeLevel(int percent);     // 100 -> 10000

struct GroupCallMessage {
    int32_t messageId = 0;
    int64_t senderId = 0;
    std::string senderName;
    std::string text;
    int64_t date = 0;
    bool isPaid = false;
    int64_t paidStarCount = 0;
};

// One group call (groupCall tl:8155).
struct GroupCall {
    int32_t id = 0;
    int64_t chatId = 0;  // 0 = not bound to a chat (link call)
    std::string title;
    std::string inviteLink;
    int64_t paidMessageStarCount = 0;
    int32_t scheduledStartDate = 0;  // unix seconds, 0 = not scheduled
    bool enabledStartNotification = false;  // reminder set
    bool isActive = false;
    bool isVideoChat = false;
    bool isLiveStory = false;
    bool isRtmpStream = false;
    bool isJoined = false;
    bool needRejoin = false;
    bool isOwned = false;
    bool canBeManaged = false;
    int32_t participantCount = 0;
    bool hasHiddenListeners = false;
    bool loadedAllParticipants = false;
    bool isMyVideoEnabled = false;
    bool isMyVideoPaused = false;
    bool canEnableVideo = false;
    bool muteNewParticipants = false;
    bool canToggleMuteNewParticipants = false;
    bool canSendMessages = false;
    bool areMessagesAllowed = false;
    bool canToggleAreMessagesAllowed = false;
    bool canDeleteMessages = false;
    int32_t recordDuration = 0;  // seconds, 0 = not recording
    bool isVideoRecorded = false;
    int32_t duration = 0;        // seconds, ended calls only
    GroupCallState state = GroupCallState::Idle;
    GroupMuteState mute = GroupMuteState::Muted;
    std::vector<GroupParticipant> participants;
    std::vector<GroupCallMessage> messages;
    std::vector<std::string> verificationEmojis;  // updateGroupCallVerificationState
    std::string joinPayload;  // GroupCallInfo.join_payload (for tgcalls)
};

// --- group-call request builders (pure Json, tl line numbers above).
Json buildCreateVideoChat(int64_t chatId, const std::string &title,
                          int32_t startDate, bool isRtmpStream);
Json buildCreateGroupCall(bool isMuted, bool isMyVideoEnabled);
Json buildGetGroupCall(int32_t groupCallId);
Json buildStartScheduledVideoChat(int32_t groupCallId);
Json buildToggleVideoChatEnabledStartNotification(int32_t groupCallId,
                                                  bool enabled);
Json buildJoinGroupCallByLink(const std::string &link, bool isMuted,
                              bool isMyVideoEnabled);
Json buildJoinGroupCallByMessage(int64_t chatId, int64_t messageId,
                                 bool isMuted, bool isMyVideoEnabled);
Json buildJoinVideoChat(int32_t groupCallId, int64_t participantUserId,
                        bool isMuted, bool isMyVideoEnabled,
                        const std::string &inviteHash);
Json buildStartGroupCallScreenSharing(int32_t groupCallId,
                                      int32_t audioSourceId,
                                      const std::string &payload);
Json buildToggleGroupCallScreenSharingIsPaused(int32_t groupCallId,
                                               bool isPaused);
Json buildEndGroupCallScreenSharing(int32_t groupCallId);
Json buildSetVideoChatTitle(int32_t groupCallId, const std::string &title);
Json buildToggleVideoChatMuteNewParticipants(int32_t groupCallId,
                                             bool muteNewParticipants);
Json buildToggleGroupCallAreMessagesAllowed(int32_t groupCallId,
                                            bool areMessagesAllowed);
Json buildSetGroupCallPaidMessageStarCount(int32_t groupCallId,
                                           int64_t starCount);
Json buildSendGroupCallMessage(int32_t groupCallId, const std::string &text,
                               int64_t paidStarCount);
Json buildInviteGroupCallParticipant(int32_t groupCallId, int64_t userId,
                                     bool isVideo);
Json buildDeclineGroupCallInvitation(int64_t chatId, int64_t messageId);
Json buildBanGroupCallParticipants(int32_t groupCallId,
                                   const std::vector<int64_t> &userIds);
Json buildInviteVideoChatParticipants(int32_t groupCallId,
                                      const std::vector<int64_t> &userIds);
Json buildGetVideoChatInviteLink(int32_t groupCallId, bool canSelfUnmute);
Json buildRevokeGroupCallInviteLink(int32_t groupCallId);
Json buildGetVideoChatRtmpUrl(int64_t chatId);
Json buildReplaceVideoChatRtmpUrl(int64_t chatId);
Json buildStartGroupCallRecording(int32_t groupCallId,
                                  const std::string &title, bool recordVideo,
                                  bool usePortraitOrientation);
Json buildEndGroupCallRecording(int32_t groupCallId);
Json buildToggleGroupCallIsMyVideoPaused(int32_t groupCallId, bool isPaused);
Json buildToggleGroupCallIsMyVideoEnabled(int32_t groupCallId, bool enabled);
Json buildToggleGroupCallParticipantIsMuted(int32_t groupCallId,
                                            int64_t participantUserId,
                                            bool isMuted);
Json buildToggleGroupCallParticipantIsHandRaised(int32_t groupCallId,
                                                 int64_t participantUserId,
                                                 bool isHandRaised);
Json buildSetGroupCallParticipantVolumeLevel(int32_t groupCallId,
                                             int64_t participantUserId,
                                             int32_t volumeLevel);
Json buildGetGroupCallParticipantsByLink(const std::string &link,
                                         int32_t limit);
Json buildLoadGroupCallParticipants(int32_t groupCallId, int32_t limit);
Json buildLeaveGroupCall(int32_t groupCallId);
Json buildEndGroupCall(int32_t groupCallId);
Json buildGetGroupCallStreams(int32_t groupCallId);
Json buildGetGroupCallStreamSegment(int32_t groupCallId, int64_t timeOffset,
                                    int32_t scale, int32_t channelId,
                                    const std::string &videoQualityType);
// Conference E2E primitives (tl:16273/16276) — the only TDLib-covered
// part of conferences; creation/join have no TDLib function (below).
Json buildEncryptGroupCallData(int32_t groupCallId,
                               const std::string &dataChannelType,
                               const std::vector<uint8_t> &data,
                               int32_t unencryptedPrefixSize);
Json buildDecryptGroupCallData(int32_t groupCallId, int64_t participantUserId,
                               const std::string &dataChannelType,
                               const std::vector<uint8_t> &data);

// --- group-call update parsing.
bool applyGroupCallObject(GroupCall &call, const Json &groupCallObj);
bool applyUpdateGroupCall(GroupCall &call, const Json &updateObj);
bool applyUpdateGroupCallParticipant(GroupCall &call, const Json &updateObj);
bool applyUpdateGroupCallVerificationState(GroupCall &call,
                                           const Json &updateObj);
// Participant list maintenance: upsert by user id; an empty `order`
// removes the participant (tl:8188). Returns false on a bad object.
bool upsertGroupParticipant(GroupCall &call, const Json &participantObj);
bool removeGroupParticipant(GroupCall &call, int64_t userId);
// Order participants by `order` descending (lexicographic, tl:8188:
// the greater the order, the higher in the list).
void sortGroupParticipants(GroupCall &call);
// Speaking levels arrive via updateGroupCallMessageLevels; this folds
// a (userId -> audio level 0..1) map into is_speaking flags.
void applySpeakingLevels(GroupCall &call,
                         const std::vector<std::pair<int64_t, double>> &levels);

// --- conference calls (calls.md §4.4 / §5.3).
// There is NO TDLib function for conferences. These helpers exist so
// the UI can show the honest state and the MTProto work has a single
// landing point; they never pretend a join happened.
bool conferenceCreateSupported();  // false: needs raw MTProto (TODO(P3))
// Builds nothing: returns an empty Json and sets `reason` to the
// explanation shown in the UI. Kept as a function (not a comment) so a
// future MTProto implementation has one call site to replace.
Json buildCreateConferenceCall(std::string &reason);
struct ConferenceJoinInfo {
    std::string inviteLink;
    std::string inviterName;
    std::vector<std::string> alreadyJoinedNames;  // "" = not yet joined
    bool alreadyJoined = false;
};
std::string conferenceJoinTitle(const ConferenceJoinInfo &info);

// --- calls history (calls.md §2.4).
struct CallHistoryEntry {
    int64_t userId = 0;
    std::string peerName;
    bool isOutgoing = false;
    bool isVideo = false;
    bool isGroup = false;
    bool missed = false;
    int64_t date = 0;      // unix seconds
    int32_t durationSec = 0;
    int64_t messageId = 0;  // jump-to-message target, 0 = none
};
// "Today" / "Yesterday" / full date (calls_box_controller.cpp:494-498).
std::string callHistoryDateLabel(int64_t dateUnix, int64_t nowUnix);
std::string formatCallDuration(int32_t seconds);  // "04:32" / "1:02:15"
std::string formatCallDurationShort(int32_t seconds);  // "4 min" / "32 s"

// --- media transport (calls.md §5.2: custom P3, no TDLib equivalent).
// Transport is the seam between the call controller and the media
// engine (tdesktop: tgcalls::State / GroupInstanceInterface). The
// signalling bytes produced/consumed here travel through
// sendCallSignalingData; the engine's state drives signal bars and
// the speaking levels.
enum class TransportState {
    Idle,          // no engine attached
    Starting,      // engine created, handshake pending
    Connected,     // media flowing
    Failed,        // engine error (see lastError)
    Disconnected,  // engine stopped cleanly
};

struct TransportStats {
    uint64_t signalingBytesSent = 0;
    uint64_t signalingBytesReceived = 0;
    uint64_t audioFramesSent = 0;
    uint64_t audioFramesReceived = 0;
    uint64_t videoFramesSent = 0;
    uint64_t videoFramesReceived = 0;
    int signalBars = 0;  // 0..4
};

class CallTransport {
public:
    virtual ~CallTransport() = default;
    virtual const char *name() const = 0;
    virtual TransportState state() const = 0;
    virtual std::string lastError() const = 0;
    // Outgoing signalling bytes for sendCallSignalingData. Returns
    // false when the transport cannot produce any (not started).
    virtual bool produceSignaling(std::vector<uint8_t> &out) = 0;
    // Incoming signalling bytes from updateCall / handleSignalingData.
    virtual bool consumeSignaling(const std::vector<uint8_t> &data) = 0;
    // One decoded audio frame (20 ms of PCM, opaque here). Returns
    // false when the transport drops it.
    virtual bool sendAudioFrame(const std::vector<int16_t> &pcm) = 0;
    virtual bool receiveAudioFrame(std::vector<int16_t> &pcm) = 0;
    virtual TransportStats stats() const = 0;
    virtual void stop() = 0;
};

// LoopbackTransport: a REAL transport, but local only — signalling
// bytes and audio frames written to it are readable back from it, in
// order, with byte/frame counters. It proves the controller <->
// transport seam and the signalling path end to end in tests and mock
// mode. It is NOT a live call: no network, no codec, no capture.
// TODO(P3): replace with a live RTP/WebRTC engine (libtgvoip or
// equivalent) implementing CallTransport; the live engine must also
// supply Opus, echo cancellation and camera/mic capture, none of
// which TDLib provides.
class LoopbackTransport : public CallTransport {
public:
    const char *name() const override { return "loopback"; }
    TransportState state() const override { return state_; }
    std::string lastError() const override { return lastError_; }
    bool produceSignaling(std::vector<uint8_t> &out) override;
    bool consumeSignaling(const std::vector<uint8_t> &data) override;
    bool sendAudioFrame(const std::vector<int16_t> &pcm) override;
    bool receiveAudioFrame(std::vector<int16_t> &pcm) override;
    TransportStats stats() const override { return stats_; }
    void stop() override;
    void start();  // Idle -> Starting -> Connected (immediate, local)

private:
    TransportState state_ = TransportState::Idle;
    std::string lastError_;
    std::vector<uint8_t> signalingInbox_;
    std::vector<std::vector<int16_t>> audioInbox_;
    TransportStats stats_;
};

// LiveTransport: the placeholder for the real engine. Every method
// reports the honest TODO(P3) state; constructing it never claims a
// live call. The UI checks transport()->state() and disables media
// controls while this is the active transport outside mock mode.
class LiveTransport : public CallTransport {
public:
    const char *name() const override { return "live-todo-p3"; }
    TransportState state() const override { return TransportState::Failed; }
    std::string lastError() const override {
        return "TODO(P3): live RTP/WebRTC media engine not landed — "
               "no audio/video transport yet";
    }
    bool produceSignaling(std::vector<uint8_t> &) override { return false; }
    bool consumeSignaling(const std::vector<uint8_t> &) override {
        return false;
    }
    bool sendAudioFrame(const std::vector<int16_t> &) override {
        return false;
    }
    bool receiveAudioFrame(std::vector<int16_t> &) override { return false; }
    TransportStats stats() const override { return TransportStats{}; }
    void stop() override {}
};

// ---------------------------------------------------------------- state
// Everything the draw functions need, owned by the caller (main.cpp).
struct CallsState {
    Call activeCall;                 // 1:1 call (Idle = none)
    GroupCall activeGroupCall;       // group call (Idle = none)
    std::vector<CallHistoryEntry> history;
    bool historyGroupFilter = false;  // history box "group calls" toggle
    bool showHistory = false;
    bool showGroupPanel = false;   // full group-call panel open
    bool showTopBar = false;       // slim in-window bar (group call live)
    bool showSettings = false;     // group-call settings box
    bool showInvite = false;       // group-call invite box
    bool showRecording = false;    // recording start box
    bool showRtmp = false;         // RTMP stream box
    bool showChooseJoinAs = false; // choose-join-as / schedule box
    bool showScreenShare = false;  // screen-share source chooser
    bool showConferenceJoin = false;  // conference join-confirm box
    bool showDebug = false;        // DebugInfoBox (top bar)
    bool showRating = false;       // rating card visible
    int32_t rating = 0;            // 1..5, 0 = not set
    char ratingComment[256] = "";
    std::vector<CallProblem> ratingProblems;
    bool ratingSent = false;
    // Group panel / settings fields.
    bool groupWideMode = false;    // wide (>= 600px) vs narrow panel
    int groupSelectedTile = -1;    // pinned/focused participant index
    char groupMessageDraft[512] = "";
    char groupTitleDraft[128] = "";
    char inviteSearch[128] = "";
    bool settingsMuteNew = false;
    bool settingsMessagesAllowed = true;
    bool settingsNoiseSuppression = true;
    int settingsPttDelayMs = 0;
    char settingsPushToTalk[64] = "";
    int settingsMicIndex = 0;
    int settingsSpeakerIndex = 0;
    int settingsCameraIndex = 0;
    bool recordingVideo = false;
    bool recordingPortrait = false;
    char recordingTitle[128] = "";
    char rtmpUrl[256] = "";
    char rtmpKey[256] = "";
    std::string debugText;
    std::string toast;  // one-line status shown at the panel bottom
    int64_t toastUntil = 0;  // unix seconds, 0 = no toast
    ConferenceJoinInfo conferenceJoin;
    // The active media transport. Owned here; nullptr = none attached.
    // Mock mode attaches a LoopbackTransport; live mode attaches a
    // LiveTransport (TODO(P3)) until the real engine lands.
    CallTransport *transport = nullptr;
    LoopbackTransport loopback;  // the mock-mode transport instance
    LiveTransport liveTodo;      // the live-mode placeholder instance
};

// Mock seeding for headless screenshots (parent wires via
// TELIM_DEBUG_CALLS=1 / TELIM_DEBUG_GROUPCALL=1, see the integration
// note at the bottom of calls.cpp). Fills an active 1:1 call (Ready,
// with fingerprint), an active group call with participants, and
// history entries. Never touches the network.
void seedMockCalls(CallsState &state);
void seedMockCalls(data::Session &session);

// ---------------------------------------------------------------- drawing
// Draw functions follow the info/ pattern: (cui_ctx*, State&, Session&,
// TdClient&, bool mock). Each returns true while its surface is open.
// `mock` disables live sends (buttons still exercise the state
// machines against the loopback transport).
bool drawCallPanel(cui_ctx *ui, CallsState &state, data::Session &session,
                   TdClient &td, bool mock);
bool drawGroupCallTopBar(cui_ctx *ui, CallsState &state,
                         data::Session &session, TdClient &td, bool mock);
bool drawGroupCallPanel(cui_ctx *ui, CallsState &state,
                        data::Session &session, TdClient &td, bool mock);
bool drawCallsHistoryDialog(cui_ctx *ui, CallsState &state,
                            data::Session &session, TdClient &td, bool mock);
bool drawGroupCallSettingsDialog(cui_ctx *ui, CallsState &state,
                                 data::Session &session, TdClient &td,
                                 bool mock);
bool drawGroupCallInviteDialog(cui_ctx *ui, CallsState &state,
                               data::Session &session, TdClient &td,
                               bool mock);
bool drawRecordingDialog(cui_ctx *ui, CallsState &state,
                         data::Session &session, TdClient &td, bool mock);
bool drawRtmpDialog(cui_ctx *ui, CallsState &state, data::Session &session,
                    TdClient &td, bool mock);
bool drawChooseJoinAsDialog(cui_ctx *ui, CallsState &state,
                            data::Session &session, TdClient &td, bool mock);
bool drawScreenShareDialog(cui_ctx *ui, CallsState &state,
                           data::Session &session, TdClient &td, bool mock);
bool drawConferenceJoinDialog(cui_ctx *ui, CallsState &state,
                              data::Session &session, TdClient &td,
                              bool mock);
bool drawCallDebugDialog(cui_ctx *ui, CallsState &state,
                         data::Session &session, TdClient &td, bool mock);
// Rating card (embedded in the 1:1 panel when need_rating; standalone
// box fallback when the panel is gone). Returns true while visible.
bool drawRatingCard(cui_ctx *ui, CallsState &state, data::Session &session,
                    TdClient &td, bool mock);
// Emoji fingerprint strip (display-only verification).
void drawEmojiFingerprint(cui_ctx *ui, const Call &call);
// Video tile grid for the group panel (placeholder tiles until a CUI
// video surface lands — see the header comment).
void drawVideoTileGrid(cui_ctx *ui, CallsState &state,
                       data::Session &session, bool mock);
// One members-list row (avatar + name + state icon + volume slider).
// Returns true when the row's volume slider changed.
bool drawGroupMemberRow(cui_ctx *ui, CallsState &state,
                        GroupParticipant &participant, bool isAdmin,
                        bool mock);
// In-call messages pane (list + composer) inside the group panel.
void drawGroupCallMessages(cui_ctx *ui, CallsState &state,
                           data::Session &session, TdClient &td, bool mock);

}  // namespace telim::calls
