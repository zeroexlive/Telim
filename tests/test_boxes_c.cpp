// Boxes C tests: story-draft/privacy state machines, reactions-settings
// model, gift/creator request building, owner-transfer state machine.
// Pure logic only — no CUI calls are executed here (rendering is
// verified by screenshot), but the module's translation unit is
// compiled and linked (with libcui.a) so the render functions are at
// least link-checked. Manager methods are exercised against the stub
// TdClient (no TDLib linked — send() returns an @extra id only).
// Compile: g++ -std=c++17 -Wall -Wextra -I src -I build/_deps/cui-src/include
//          tests/test_boxes_c.cpp src/ui/boxes_c.cpp
//          src/data/model.cpp src/data/secret_chat.cpp src/data/profile.cpp
//          src/api/managers.cpp src/apiwrap/api_wrap.cpp
//          src/tdlib_client.cpp build/_deps/cui-build/libcui.a
//          -o /tmp/test_boxes_c && /tmp/test_boxes_c

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "apiwrap/api_wrap.h"
#include "data/model.h"
#include "json.h"
#include "tdlib_client.h"
#include "ui/boxes_c.h"

static int failures = 0;
static int checks = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        checks++;                                                       \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                 \
        }                                                               \
    } while (0)

namespace {

using telim::Json;
using namespace telim::boxes_c;

Json obj(const char *type) {
    Json j = Json::makeObj();
    j.set("@type", Json::makeStr(type));
    return j;
}

std::string typeOf(const Json &j) { return j.tdType(); }
std::string strField(const Json &j, const char *key) {
    const Json *v = j.find(key);
    return v ? v->asString() : std::string();
}
int64_t intField(const Json &j, const char *key) {
    const Json *v = j.find(key);
    return v ? v->asInt(0) : 0;
}
bool boolField(const Json &j, const char *key) {
    const Json *v = j.find(key);
    return v ? v->asBool(false) : false;
}
const Json *field(const Json &j, const char *key) { return j.find(key); }

void testStoryPrivacyBuilders() {
    Json everyone = buildStoryPrivacySettingsJson("everyone", {});
    CHECK(typeOf(everyone) == "storyPrivacySettingsEveryone");
    CHECK(field(everyone, "except_user_ids") != nullptr);

    Json contacts = buildStoryPrivacySettingsJson("contacts", {11, 22});
    CHECK(typeOf(contacts) == "storyPrivacySettingsContacts");
    CHECK(field(contacts, "except_user_ids")->arr.size() == 2);
    CHECK(field(contacts, "except_user_ids")->arr[0].asInt() == 11);

    Json close = buildStoryPrivacySettingsJson("closeFriends", {});
    CHECK(typeOf(close) == "storyPrivacySettingsCloseFriends");
    CHECK(field(close, "except_user_ids") == nullptr);

    Json selected = buildStoryPrivacySettingsJson("selected", {33});
    CHECK(typeOf(selected) == "storyPrivacySettingsSelectedUsers");
    CHECK(field(selected, "user_ids")->arr.size() == 1);

    // Unknown kind falls back to Everyone (never emits an invalid type).
    CHECK(typeOf(buildStoryPrivacySettingsJson("bogus", {})) ==
          "storyPrivacySettingsEveryone");

    Json req = buildSetStoryPrivacySettingsRequest(42, everyone);
    CHECK(typeOf(req) == "setStoryPrivacySettings");
    CHECK(intField(req, "story_id") == 42);
    CHECK(typeOf(*field(req, "privacy_settings")) ==
          "storyPrivacySettingsEveryone");

    Json cf = buildSetCloseFriendsRequest({5, 6, 7});
    CHECK(typeOf(cf) == "setCloseFriends");
    CHECK(field(cf, "user_ids")->arr.size() == 3);

    Json album = buildCreateStoryAlbumRequest(-100, "Highlights", {1, 2});
    CHECK(typeOf(album) == "createStoryAlbum");
    CHECK(intField(album, "story_poster_chat_id") == -100);
    CHECK(strField(album, "name") == "Highlights");
    CHECK(field(album, "story_ids")->arr.size() == 2);

    StoryPrivacy p;
    p.kind = StoryPrivacyKind::CloseFriends;
    CHECK(p.label() == "Close friends");
    p.kind = StoryPrivacyKind::SelectedUsers;
    CHECK(p.label() == "Selected users");
}

void testStoryDraftValidation() {
    StoryDraft d;
    CHECK(!validateStoryDraft(d).empty());  // no media kind
    d.mediaKind = "photo";
    CHECK(!validateStoryDraft(d).empty());  // no media path
    d.mediaPath = "/tmp/x.jpg";
    CHECK(validateStoryDraft(d).empty());
    d.caption = std::string(kStoryCaptionMaxChars + 1, 'x');
    CHECK(storyCaptionTooLong(d.caption));
    CHECK(!validateStoryDraft(d).empty());
    d.caption = std::string(kStoryCaptionMaxChars, 'x');
    CHECK(!storyCaptionTooLong(d.caption));
    CHECK(validateStoryDraft(d).empty());
    d.mediaKind = "sticker";
    CHECK(!validateStoryDraft(d).empty());

    StoryDraftBoxState st;
    seedMockStoryDrafts(st);
    CHECK(st.open);
    CHECK(st.drafts.size() == 2);
    CHECK(st.drafts[0].mediaKind == "photo");
    CHECK(st.drafts[1].privacy.kind == StoryPrivacyKind::CloseFriends);
    CHECK(st.selected == 0);

    StoryPrivacyBoxState ps;
    seedMockStoryPrivacy(ps);
    CHECK(ps.open);
    CHECK(ps.privacy.kind == StoryPrivacyKind::Contacts);
    CHECK(ps.storyId == 42);
}

void testReactionsSettings() {
    // Notification-source mapping (td_api.tl:2975-2984).
    CHECK(reactionNotificationSourceType("none") ==
          "reactionNotificationSourceNone");
    CHECK(reactionNotificationSourceType("contacts") ==
          "reactionNotificationSourceContacts");
    CHECK(reactionNotificationSourceType("all") ==
          "reactionNotificationSourceAll");
    CHECK(reactionNotificationSourceType("bogus") ==
          "reactionNotificationSourceNone");
    CHECK(isValidReactionSource("contacts"));
    CHECK(!isValidReactionSource("everyone"));

    Json s = buildReactionNotificationSettingsJson("all", "contacts", "none",
                                                   7, false);
    CHECK(typeOf(s) == "reactionNotificationSettings");
    CHECK(typeOf(*field(s, "message_reaction_source")) ==
          "reactionNotificationSourceAll");
    CHECK(typeOf(*field(s, "story_reaction_source")) ==
          "reactionNotificationSourceContacts");
    CHECK(typeOf(*field(s, "poll_vote_source")) ==
          "reactionNotificationSourceNone");
    CHECK(intField(s, "sound_id") == 7);
    CHECK(!boolField(s, "show_preview"));

    Json def = buildSetDefaultReactionTypeRequest("❤️");
    CHECK(typeOf(def) == "setDefaultReactionType");
    CHECK(typeOf(*field(def, "reaction_type")) == "reactionTypeEmoji");
    CHECK(strField(*field(def, "reaction_type"), "emoji") == "❤️");
    Json cleared = buildSetDefaultReactionTypeRequest("");
    CHECK(field(cleared, "reaction_type")->isNull());

    Json avail = buildGetMessageAvailableReactionsRequest(-2, 9, 8);
    CHECK(typeOf(avail) == "getMessageAvailableReactions");
    CHECK(intField(avail, "row_size") == 8);

    // Quick-reaction strip toggle machine (review §1:905-955).
    QuickReactions qr;
    CHECK(toggleQuickReaction(qr, "❤️", false, false, false) ==
          QuickToggleResult::AddedAsFavourite);
    CHECK(qr.favourite == "❤️");
    CHECK(toggleQuickReaction(qr, "👍", false, false, false) ==
          QuickToggleResult::AddedAsExtra);
    CHECK(qr.extras.size() == 1);
    CHECK(isQuickReactionSelected(qr, "👍"));
    CHECK(!isQuickReactionSelected(qr, "🔥"));
    // Paid reactions are rejected outright.
    CHECK(toggleQuickReaction(qr, "⭐", true, false, true) ==
          QuickToggleResult::RejectedPaid);
    CHECK(qr.total() == 2);
    // Custom-emoji reactions need Premium.
    CHECK(toggleQuickReaction(qr, "custom", false, true, false) ==
          QuickToggleResult::RejectedCustomEmoji);
    CHECK(toggleQuickReaction(qr, "custom", false, true, true) ==
          QuickToggleResult::AddedAsExtra);
    // Clicking an extra removes it.
    CHECK(toggleQuickReaction(qr, "👍", false, false, false) ==
          QuickToggleResult::Removed);
    CHECK(!isQuickReactionSelected(qr, "👍"));
    // Clicking the favourite promotes the next extra.
    CHECK(toggleQuickReaction(qr, "❤️", false, false, false) ==
          QuickToggleResult::PromotedToFavourite);
    CHECK(qr.favourite == "custom");
    // Clicking the last favourite removes it.
    qr.extras.clear();
    CHECK(toggleQuickReaction(qr, "custom", false, false, false) ==
          QuickToggleResult::Removed);
    CHECK(qr.favourite.empty());
    // Empty emoji is a no-op.
    CHECK(toggleQuickReaction(qr, "", false, false, false) ==
          QuickToggleResult::NoChange);
    // Full strip refuses new reactions.
    qr.favourite = "❤️";
    for (int i = 0; i < kMaxQuickReactions - 1; i++)
        qr.extras.push_back("e" + std::to_string(i));
    CHECK(qr.total() == kMaxQuickReactions);
    CHECK(toggleQuickReaction(qr, "new", false, false, false) ==
          QuickToggleResult::RejectedFull);

    ReactionsSettingsBoxState rs;
    seedMockReactionsSettings(rs);
    CHECK(rs.open);
    CHECK(rs.quick.favourite == "❤️");
    CHECK(rs.quick.extras.size() == 3);
    CHECK(!rs.isPremium);
}

void testStarGifts() {
    CHECK(typeOf(buildGetAvailableGiftsRequest()) == "getAvailableGifts");
    Json can = buildCanSendGiftRequest(101);
    CHECK(typeOf(can) == "canSendGift");
    CHECK(intField(can, "gift_id") == 101);

    Json send = buildSendGiftRequest(101, -2, "Happy birthday!", true, false);
    CHECK(typeOf(send) == "sendGift");
    CHECK(intField(send, "gift_id") == 101);
    CHECK(typeOf(*field(send, "owner_id")) == "messageSenderUser");
    CHECK(intField(*field(send, "owner_id"), "user_id") == -2);
    CHECK(strField(*field(send, "text"), "text") == "Happy birthday!");
    CHECK(boolField(send, "is_private"));
    CHECK(!boolField(send, "pay_for_upgrade"));

    Json tr = buildTransferGiftRequest("recv-9", -3, 100);
    CHECK(typeOf(tr) == "transferGift");
    CHECK(strField(tr, "received_gift_id") == "recv-9");
    CHECK(intField(tr, "star_count") == 100);

    CHECK(!validateSendGift(101, -2, "hi").empty() == false);
    CHECK(!validateSendGift(0, -2, "").empty());
    CHECK(!validateSendGift(101, 0, "").empty());
    CHECK(!validateSendGift(101, -2, std::string(kGiftTextMaxChars + 1, 'x'))
               .empty());
    CHECK(validateSendGift(101, -2, std::string(kGiftTextMaxChars, 'x'))
              .empty());

    // Parse an AvailableGifts payload (gift :1775, giftPurchaseLimits
    // :1628, availableGift :1921).
    Json payload = obj("availableGifts");
    Json gifts = Json::makeArr();
    Json entry = obj("availableGift");
    Json gift = obj("gift");
    gift.set("id", Json::makeInt(101));
    gift.set("star_count", Json::makeInt(500));
    Json limits = obj("giftPurchaseLimits");
    limits.set("total_count", Json::makeInt(1000));
    limits.set("remaining_count", Json::makeInt(37));
    gift.set("overall_limits", limits);
    entry.set("gift", gift);
    entry.set("title", Json::makeStr("Plush Bear"));
    entry.set("resale_count", Json::makeInt(4));
    gifts.push(entry);
    Json entry2 = obj("availableGift");
    Json gift2 = obj("gift");
    gift2.set("id", Json::makeInt(102));
    gift2.set("star_count", Json::makeInt(5000));
    Json limits2 = obj("giftPurchaseLimits");
    limits2.set("total_count", Json::makeInt(100));
    limits2.set("remaining_count", Json::makeInt(0));
    gift2.set("overall_limits", limits2);
    entry2.set("gift", gift2);
    entry2.set("title", Json::makeStr("Diamond Ring"));
    gifts.push(entry2);
    payload.set("gifts", gifts);
    std::vector<GiftOption> parsed = parseAvailableGifts(payload);
    CHECK(parsed.size() == 2);
    CHECK(parsed[0].id == 101);
    CHECK(parsed[0].starCount == 500);
    CHECK(parsed[0].isLimited);
    CHECK(parsed[0].remainingCount == 37);
    CHECK(!parsed[0].isSoldOut());
    CHECK(parsed[1].isSoldOut());
    CHECK(parseAvailableGifts(obj("availableGifts")).empty());

    StarGiftBoxState gs;
    seedMockStarGifts(gs);
    CHECK(gs.open);
    CHECK(gs.gifts.size() == 4);
    CHECK(gs.gifts[2].isSoldOut());  // Diamond Ring, 0 left
    CHECK(!gs.gifts[1].isSoldOut());
}

void testStickerCreator() {
    CHECK(stickerFormatType("webp") == "stickerFormatWebp");
    CHECK(stickerFormatType("tgs") == "stickerFormatTgs");
    CHECK(stickerFormatType("webm") == "stickerFormatWebm");
    CHECK(stickerFormatType("png") == "stickerFormatWebp");  // default
    CHECK(stickerTypeRegular() == "stickerTypeRegular");
    CHECK(stickerTypeCustomEmoji() == "stickerTypeCustomEmoji");

    CHECK(validateStickerSetName("").empty());  // server suggests one
    CHECK(validateStickerSetName("my_set_1").empty());
    CHECK(!validateStickerSetName("has space").empty());
    CHECK(!validateStickerSetName("has-dash").empty());
    CHECK(!validateStickerSetName(std::string(65, 'a')).empty());

    StickerDraft d;
    CHECK(!validateStickerDraft(d).empty());  // no title
    d.title = "My Stickers";
    CHECK(!validateStickerDraft(d).empty());  // no emoji
    d.emoji = "😀";
    CHECK(!validateStickerDraft(d).empty());  // no file
    d.filePath = "/tmp/s.png";
    CHECK(validateStickerDraft(d).empty());
    d.title = std::string(65, 'x');
    CHECK(!validateStickerDraft(d).empty());
    d.title = "My Stickers";
    d.format = "gif";
    CHECK(!validateStickerDraft(d).empty());

    Json up = buildUploadStickerFileRequest(0, "webp", "/tmp/s.png");
    CHECK(typeOf(up) == "uploadStickerFile");
    CHECK(typeOf(*field(up, "sticker_format")) == "stickerFormatWebp");
    CHECK(typeOf(*field(up, "sticker")) == "inputFileLocal");
    CHECK(strField(*field(up, "sticker"), "path") == "/tmp/s.png");

    Json ns = buildNewStickerJson("/tmp/s.png", "webp", "😀");
    CHECK(typeOf(ns) == "newSticker");
    CHECK(strField(ns, "emojis") == "😀");
    CHECK(field(ns, "mask_position")->isNull());

    Json create = buildCreateNewStickerSetRequest(0, "My Stickers", "my_set",
                                                  "stickerTypeRegular", false,
                                                  {ns});
    CHECK(typeOf(create) == "createNewStickerSet");
    CHECK(strField(create, "title") == "My Stickers");
    CHECK(field(create, "stickers")->arr.size() == 1);

    Json add = buildAddStickerToSetRequest(0, "my_set", ns);
    CHECK(typeOf(add) == "addStickerToSet");

    Json thumb = buildSetStickerSetThumbnailRequest(0, "my_set", "/tmp/t.png",
                                                    "webp");
    CHECK(typeOf(thumb) == "setStickerSetThumbnail");

    StickerCreatorBoxState ss;
    seedMockStickerCreator(ss);
    CHECK(ss.open);
    CHECK(validateStickerDraft(ss.draft).empty());
}

void testFutureOwner() {
    CHECK(typeOf(buildCanTransferOwnershipRequest()) == "canTransferOwnership");
    Json tr = buildTransferChatOwnershipRequest(-4, -2, "hunter2");
    CHECK(typeOf(tr) == "transferChatOwnership");
    CHECK(intField(tr, "chat_id") == -4);
    CHECK(intField(tr, "user_id") == -2);
    CHECK(strField(tr, "password") == "hunter2");
    Json after = buildGetChatOwnerAfterLeavingRequest(-4);
    CHECK(typeOf(after) == "getChatOwnerAfterLeaving");

    // canTransferOwnership result parsing (:9698-9707).
    CHECK(parseCanTransferOwnership(obj("canTransferOwnershipResultOk"))
              .result == CanTransferResult::Ok);
    CHECK(parseCanTransferOwnership(
              obj("canTransferOwnershipResultPasswordNeeded"))
              .result == CanTransferResult::PasswordNeeded);
    Json fresh = obj("canTransferOwnershipResultPasswordTooFresh");
    fresh.set("retry_after", Json::makeInt(3600));
    CanTransferParsed p = parseCanTransferOwnership(fresh);
    CHECK(p.result == CanTransferResult::PasswordTooFresh);
    CHECK(p.retryAfterSeconds == 3600);
    CHECK(parseCanTransferOwnership(
              obj("canTransferOwnershipResultSessionTooFresh"))
              .result == CanTransferResult::SessionTooFresh);
    CHECK(parseCanTransferOwnership(obj("ok")).result ==
          CanTransferResult::Unknown);

    // Member filtering: bots, creator and self excluded; admins first.
    std::vector<OwnerCandidate> members = {
        OwnerCandidate{-5, "Carol", false, false, false, false, "joined"},
        OwnerCandidate{-2, "Alice", true, false, false, false, "promoted"},
        OwnerCandidate{-7, "Bot", false, true, false, false, ""},
        OwnerCandidate{-1, "Me", true, false, true, true, ""},
        OwnerCandidate{-3, "Bob", true, false, false, false, "promoted"},
    };
    std::vector<OwnerCandidate> filtered =
        filterOwnerCandidates(members, -1);
    CHECK(filtered.size() == 3);
    CHECK(filtered[0].name == "Alice");  // admins first
    CHECK(filtered[1].name == "Bob");
    CHECK(filtered[2].name == "Carol");

    // Transfer state machine.
    OwnerTransfer t;
    ownerTransferBegin(t, -4, "Weekend Group", false);
    CHECK(t.state == OwnerTransferState::Picking);
    CHECK(t.chatId == -4);
    CHECK(!ownerTransferCanSubmit(t, true));  // nobody selected yet
    ownerTransferSelect(t, -2, "Alice");
    CHECK(t.state == OwnerTransferState::Confirming);
    CHECK(ownerTransferCanSubmit(t, false));  // no password needed
    t.passwordNeeded = true;
    CHECK(!ownerTransferCanSubmit(t, false));
    CHECK(ownerTransferCanSubmit(t, true));
    ownerTransferSubmit(t);
    CHECK(t.state == OwnerTransferState::Submitting);
    ownerTransferFinish(t, false, "PASSWORD_HASH_INVALID");
    CHECK(t.state == OwnerTransferState::Failed);
    CHECK(t.error == "PASSWORD_HASH_INVALID");
    ownerTransferFinish(t, true, "");  // not submitting: no-op
    CHECK(t.state == OwnerTransferState::Failed);
    t.state = OwnerTransferState::Submitting;
    ownerTransferFinish(t, true, "");
    CHECK(t.state == OwnerTransferState::Done);
    CHECK(t.error.empty());

    FutureOwnerBoxState fs;
    seedMockFutureOwner(fs);
    CHECK(fs.open);
    CHECK(fs.transfer.state == OwnerTransferState::Picking);
    CHECK(fs.candidates.size() == 4);
}

void testManagersSend() {
    // Manager calls go through the stub TdClient: each returns a
    // distinct @extra id and never touches the network.
    telim::TdClient td;
    telim::data::Session session;
    telim::ApiWrap api(td, session);
    int64_t a = api.stories().setStoryPrivacySettings(
        42, buildStoryPrivacySettingsJson("everyone", {}));
    int64_t b = api.stories().setCloseFriends({1, 2});
    int64_t c = api.stories().getCloseFriends();
    int64_t d = api.stories().createStoryAlbum(-100, "Hi", {1});
    int64_t e = api.reactions().setDefaultReactionType("❤️");
    int64_t f = api.reactions().getMessageAvailableReactions(-2, 9, 8);
    int64_t g = api.gifts().getAvailableGifts();
    int64_t h = api.gifts().canSendGift(101);
    int64_t i = api.gifts().sendGift(101, -2, false, "hi", false, false);
    int64_t j = api.gifts().transferGift("recv-9", -3, 0);
    int64_t k = api.ownership().canTransferOwnership();
    int64_t l = api.ownership().transferChatOwnership(-4, -2, "pw");
    int64_t m = api.ownership().getChatOwnerAfterLeaving(-4);
    int64_t n = api.stickers().uploadStickerFile(
        0, "stickerFormatWebp", obj("inputFileLocal"));
    int64_t o = api.stickers().setStickerPositionInSet(obj("inputFileLocal"), 2);
    int64_t p = api.stickers().removeStickerFromSet(obj("inputFileLocal"));
    int64_t q = api.stickers().setStickerEmojis(obj("inputFileLocal"), "😀");
    CHECK(a != 0 && a != b && b != c && c != d && d != e && e != f && f != g &&
          g != h && h != i && i != j && j != k && k != l && l != m && m != n &&
          n != o && o != p && p != q);
}

}  // namespace

int main() {
    testStoryPrivacyBuilders();
    testStoryDraftValidation();
    testReactionsSettings();
    testStarGifts();
    testStickerCreator();
    testFutureOwner();
    testManagersSend();
    std::printf("test_boxes_c: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
