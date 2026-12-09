// Boxes B tranche tests: ringtones (parse/display-name/sound-id
// mapping), self-destruction TTL labels + option snapping, username
// local validation + check-result parsing + mock verdicts, translate
// request/response parsing + mock table + skip list, URL-auth
// LoginUrlInfo parsing + response routing. Pure logic only — no CUI
// calls are executed here (render functions are link-checked via the
// linked translation units, as in the other suites).
// Compile: g++ -std=c++17 -Wall -Wextra -I src -I build/_deps/cui-src/include
//          tests/test_boxes_b.cpp src/ui/boxes_b.cpp src/api/managers.cpp
//          src/apiwrap/api_wrap.cpp src/data/model.cpp
//          src/data/secret_chat.cpp src/data/profile.cpp
//          src/tdlib_client.cpp build/_deps/cui-build/libcui.a
//          -o /tmp/test_boxes_b && /tmp/test_boxes_b

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "api/managers.h"
#include "ui/boxes_b.h"

static int failures = 0;
static int checks = 0;
#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } \
} while (0)

namespace {

using telim::Json;
namespace api = telim::api;
namespace bb = telim::boxesb;

Json obj(const char *type) {
    Json j = Json::makeObj();
    j.set("@type", Json::makeStr(type));
    return j;
}

Json withExtra(Json j, int64_t extra) {
    j.set("@extra", Json::makeInt(extra));
    return j;
}

Json errorFrame(const std::string &msg, int64_t extra) {
    Json j = obj("error");
    j.set("code", Json::makeInt(400));
    j.set("message", Json::makeStr(msg));
    return withExtra(j, extra);
}

Json soundJson(int64_t id, int32_t duration, int32_t date,
               const std::string &title) {
    Json s = obj("notificationSound");
    s.set("id", Json::makeInt(id));
    s.set("duration", Json::makeInt(duration));
    s.set("date", Json::makeInt(date));
    s.set("title", Json::makeStr(title));
    s.set("data", Json::makeStr(""));
    return s;
}

}  // namespace

int main() {
    // ------------------------------------------------------- ringtones
    {
        Json s = soundJson(11, 2, 1700000000, "Chime.mp3");
        api::NotificationSoundInfo info = api::parseNotificationSound(s);
        CHECK(info.id == 11);
        CHECK(info.duration == 2);
        CHECK(info.date == 1700000000);
        CHECK(info.title == "Chime.mp3");
        CHECK(api::ringtoneDisplayName(info) == "Chime");
        // No title: "Audio" + date fallback.
        Json s2 = soundJson(12, 1, 1700049600, "");
        api::NotificationSoundInfo info2 = api::parseNotificationSound(s2);
        CHECK(api::ringtoneDisplayName(info2) == "Audio 2023-11-15");
        CHECK(api::ringtoneDisplayName(info2, true) ==
              "Voice message 2023-11-15");
        // Non-sound object parses to an empty info.
        CHECK(api::parseNotificationSound(obj("ok")).id == 0);
        // notificationSounds list.
        Json list = obj("notificationSounds");
        Json arr = Json::makeArr();
        arr.push(soundJson(11, 2, 1700000000, "Chime.mp3"));
        arr.push(soundJson(12, 1, 1700049600, ""));
        list.set("notification_sounds", arr);
        std::vector<api::NotificationSoundInfo> sounds =
            api::parseNotificationSounds(list);
        CHECK(sounds.size() == 2);
        CHECK(sounds[0].id == 11 && sounds[1].id == 12);
        CHECK(api::parseNotificationSounds(obj("ok")).empty());
    }
    {
        bb::RingtonesState st;
        st.sounds = {{1001, "Morning Chime", 2, true},
                     {1002, "Soft Bell", 3, true}};
        st.selected = 0;
        CHECK(bb::ringtonesSelectedSoundId(st) == -1);  // Default
        st.selected = 1;
        CHECK(bb::ringtonesSelectedSoundId(st) == 0);  // No sound
        st.selected = 2;
        CHECK(bb::ringtonesSelectedSoundId(st) == 1001);
        st.selected = 3;
        CHECK(bb::ringtonesSelectedSoundId(st) == 1002);
        st.selected = 9;  // out of range -> Default
        CHECK(bb::ringtonesSelectedSoundId(st) == -1);
        // Scope settings: sound_id -1 = default, 0 = disabled.
        Json scope = api::buildScopeSoundSettings(-1);
        CHECK(scope.tdType() == "scopeNotificationSettings");
        CHECK(scope.find("sound_id")->asInt() == -1);
        CHECK(api::buildScopeSoundSettings(0).find("sound_id")->asInt() ==
              0);
        CHECK(api::buildScopeSoundSettings(1001)
                  .find("sound_id")
                  ->asInt() == 1001);
        // Chat settings: Default -> use_default_sound=true;
        // No sound -> use_default_sound=false, sound_id=0.
        Json chat = api::buildChatSoundSettings(-1);
        CHECK(chat.tdType() == "chatNotificationSettings");
        CHECK(chat.find("use_default_sound")->asBool());
        Json chatNone = api::buildChatSoundSettings(0);
        CHECK(!chatNone.find("use_default_sound")->asBool());
        CHECK(chatNone.find("sound_id")->asInt() == 0);
        CHECK(api::buildChatSoundSettings(1001)
                  .find("sound_id")
                  ->asInt() == 1001);
    }
    {
        // Response routing: list response + error + wrong extra.
        bb::RingtonesState st;
        st.pendingExtra = 123;
        Json list = obj("notificationSounds");
        Json arr = Json::makeArr();
        arr.push(soundJson(11, 2, 1700000000, "Chime.mp3"));
        list.set("notification_sounds", arr);
        CHECK(!bb::applyRingtonesResponse(st, withExtra(list, 999)));
        CHECK(bb::applyRingtonesResponse(st, withExtra(list, 123)));
        CHECK(st.loaded);
        CHECK(st.sounds.size() == 1);
        CHECK(st.sounds[0].name == "Chime");
        CHECK(st.pendingExtra == 0);
        // Upload response: a single notificationSound on uploadExtra.
        st.uploadExtra = 124;
        Json up = soundJson(13, 4, 1700000000, "New.mp3");
        CHECK(bb::applyRingtonesResponse(st, withExtra(up, 124)));
        CHECK(st.sounds.size() == 2);
        CHECK(st.sounds[1].id == 13);
        CHECK(st.selected == 3);  // auto-selected
        CHECK(st.uploadExtra == 0);
        // Error response on the list request.
        bb::RingtonesState st2;
        st2.pendingExtra = 55;
        CHECK(bb::applyRingtonesResponse(
            st2, errorFrame("SOMETHING_WRONG", 55)));
        CHECK(st2.loaded);
        CHECK(st2.sounds.empty());
        CHECK(!st2.status.empty());
        // Mock seeding.
        bb::RingtonesState mock;
        bb::seedMockRingtones(mock);
        CHECK(mock.loaded);
        CHECK(mock.sounds.size() == 3);
        CHECK(mock.selected == 2);
        CHECK(mock.sounds[0].mock);
    }

    // ------------------------------------------------- self-destruction
    {
        CHECK(bb::selfDestructOptions(bb::SelfDestructKind::Account) ==
              (std::vector<int>{30, 90, 180, 365, 548, 720}));
        CHECK(bb::selfDestructOptions(bb::SelfDestructKind::Sessions) ==
              (std::vector<int>{7, 30, 90, 180, 365}));
        CHECK(bb::selfDestructDaysLabel(7) == "1 week");
        CHECK(bb::selfDestructDaysLabel(14) == "2 weeks");
        CHECK(bb::selfDestructDaysLabel(30) == "1 month");
        CHECK(bb::selfDestructDaysLabel(90) == "3 months");
        CHECK(bb::selfDestructDaysLabel(180) == "6 months");
        CHECK(bb::selfDestructDaysLabel(365) == "12 months");
        CHECK(bb::selfDestructDaysLabel(548) == "18 months");
        CHECK(bb::selfDestructDaysLabel(720) == "24 months");
        CHECK(bb::selfDestructNearestOption(
                  bb::SelfDestructKind::Account, 100) == 1);  // 90
        CHECK(bb::selfDestructNearestOption(
                  bb::SelfDestructKind::Account, 400) == 3);  // 365
        CHECK(bb::selfDestructNearestOption(
                  bb::SelfDestructKind::Account, 30) == 0);
        CHECK(bb::selfDestructNearestOption(
                  bb::SelfDestructKind::Sessions, 45) == 1);  // 30
        CHECK(bb::selfDestructNearestOption(
                  bb::SelfDestructKind::Sessions, 700) == 4);  // 365
        bb::SelfDestructState acc;
        acc.kind = bb::SelfDestructKind::Account;
        bb::seedMockSelfDestruct(acc);
        CHECK(!acc.loading && acc.currentDays == 90 && acc.selected == 1);
        bb::SelfDestructState sess;
        sess.kind = bb::SelfDestructKind::Sessions;
        bb::seedMockSelfDestruct(sess);
        CHECK(!sess.loading && sess.currentDays == 30 && sess.selected == 1);
    }

    // ---------------------------------------------------------- username
    {
        CHECK(api::validateUsernameLocal("valid_name1") ==
              api::UsernameLocalCheck::Ok);
        CHECK(api::validateUsernameLocal("abc") ==
              api::UsernameLocalCheck::TooShort);
        CHECK(api::validateUsernameLocal("abcd") ==
              api::UsernameLocalCheck::TooShort);
        CHECK(api::validateUsernameLocal("abcde") ==
              api::UsernameLocalCheck::Ok);
        CHECK(api::validateUsernameLocal(std::string(32, 'a')) ==
              api::UsernameLocalCheck::Ok);
        CHECK(api::validateUsernameLocal(std::string(33, 'a')) ==
              api::UsernameLocalCheck::TooLong);
        CHECK(api::validateUsernameLocal("bad name") ==
              api::UsernameLocalCheck::BadSymbols);
        CHECK(api::validateUsernameLocal("bad-name") ==
              api::UsernameLocalCheck::BadSymbols);
        CHECK(api::validateUsernameLocal("1abcde") ==
              api::UsernameLocalCheck::BadSymbols);
        CHECK(api::validateUsernameLocal("_abcde") ==
              api::UsernameLocalCheck::BadSymbols);
        CHECK(api::parseUsernameCheckResult(
                  obj("checkChatUsernameResultOk")) ==
              api::UsernameCheckResult::Ok);
        CHECK(api::parseUsernameCheckResult(
                  obj("checkChatUsernameResultUsernameInvalid")) ==
              api::UsernameCheckResult::Invalid);
        CHECK(api::parseUsernameCheckResult(
                  obj("checkChatUsernameResultUsernameOccupied")) ==
              api::UsernameCheckResult::Occupied);
        CHECK(api::parseUsernameCheckResult(
                  obj("checkChatUsernameResultUsernamePurchasable")) ==
              api::UsernameCheckResult::Purchasable);
        CHECK(api::parseUsernameCheckResult(
                  obj("checkChatUsernameResultPublicChatsTooMany")) ==
              api::UsernameCheckResult::PublicChatsTooMany);
        CHECK(api::parseUsernameCheckResult(
                  obj("checkChatUsernameResultPublicGroupsUnavailable")) ==
              api::UsernameCheckResult::PublicGroupsUnavailable);
        CHECK(api::parseUsernameCheckResult(obj("ok")) ==
              api::UsernameCheckResult::Unknown);
        // Mock verdicts.
        CHECK(bb::mockUsernameCheck("alice") ==
              bb::UsernameStatus::Occupied);
        CHECK(bb::mockUsernameCheck("Telegram") ==
              bb::UsernameStatus::Occupied);
        CHECK(bb::mockUsernameCheck("premium") ==
              bb::UsernameStatus::Purchasable);
        CHECK(bb::mockUsernameCheck("newname123") ==
              bb::UsernameStatus::Available);
        CHECK(bb::mockUsernameCheck("ab") == bb::UsernameStatus::TooShort);
        CHECK(bb::mockUsernameCheck("bad name") ==
              bb::UsernameStatus::BadSymbols);
        // Status lines.
        CHECK(bb::usernameStatusText(bb::UsernameStatus::Available,
                                     "newname") ==
              "✓ @newname is available");
        CHECK(bb::usernameStatusText(bb::UsernameStatus::Occupied,
                                     "alice") ==
              "✗ @alice is already taken");
        CHECK(bb::usernameStatusText(bb::UsernameStatus::TooShort, "ab")
                  .find("too short") != std::string::npos);
        CHECK(bb::usernameStatusText(bb::UsernameStatus::Purchasable,
                                     "premium")
                  .find("Fragment") != std::string::npos);
        CHECK(bb::usernameStatusText(bb::UsernameStatus::Idle, "").empty());
    }
    {
        // Response routing for the username check.
        bb::UsernameState st;
        st.pendingExtra = 77;
        st.lastChecked = "newname";
        CHECK(!bb::applyUsernameCheckResponse(
            st, withExtra(obj("checkChatUsernameResultOk"), 999)));
        CHECK(bb::applyUsernameCheckResponse(
            st, withExtra(obj("checkChatUsernameResultOk"), 77)));
        CHECK(st.status == bb::UsernameStatus::Available);
        CHECK(st.statusText == "✓ @newname is available");
        CHECK(st.pendingExtra == 0);
        bb::UsernameState st2;
        st2.pendingExtra = 78;
        st2.lastChecked = "alice";
        CHECK(bb::applyUsernameCheckResponse(
            st2,
            withExtra(obj("checkChatUsernameResultUsernameOccupied"),
                      78)));
        CHECK(st2.status == bb::UsernameStatus::Occupied);
        bb::UsernameState st3;
        st3.pendingExtra = 79;
        st3.lastChecked = "bad!";
        CHECK(bb::applyUsernameCheckResponse(
            st3, errorFrame("USERNAME_INVALID", 79)));
        CHECK(st3.status == bb::UsernameStatus::Invalid);
        bb::UsernameState st4;
        st4.pendingExtra = 80;
        st4.lastChecked = "alice";
        CHECK(bb::applyUsernameCheckResponse(
            st4, errorFrame("USERNAME_OCCUPIED", 80)));
        CHECK(st4.status == bb::UsernameStatus::Occupied);
        bb::UsernameState st5;
        st5.pendingExtra = 81;
        st5.lastChecked = "weird";
        CHECK(bb::applyUsernameCheckResponse(
            st5, errorFrame("FLOOD_WAIT_10", 81)));
        CHECK(st5.status == bb::UsernameStatus::Error);
        CHECK(st5.statusText.find("FLOOD_WAIT_10") != std::string::npos);
        // Mock seeding.
        bb::UsernameState mock;
        bb::seedMockUsername(mock);
        CHECK(mock.currentUsername == "telim_user");
        CHECK(mock.otherUsernames.size() == 1);
        CHECK(std::string(mock.field) == "telim_user");
    }

    // ---------------------------------------------------------- translate
    {
        const std::vector<std::string> &langs =
            api::supportedTranslateLanguages();
        CHECK(!langs.empty());
        bool hasEn = false, hasFr = false, hasFa = false;
        for (const std::string &l : langs) {
            if (l == "en") hasEn = true;
            if (l == "fr") hasFr = true;
            if (l == "fa") hasFa = true;
        }
        CHECK(hasEn && hasFr && hasFa);
        CHECK(api::translateLanguageName("fr") == "French");
        CHECK(api::translateLanguageName("fa") == "Persian");
        CHECK(api::translateLanguageName("xx").empty());
        CHECK(api::isValidTranslateTone(""));
        CHECK(api::isValidTranslateTone("formal"));
        CHECK(api::isValidTranslateTone("neutral"));
        CHECK(api::isValidTranslateTone("casual"));
        CHECK(!api::isValidTranslateTone("angry"));
        Json ft = obj("formattedText");
        ft.set("text", Json::makeStr("Bonjour"));
        Json ents = Json::makeArr();
        ft.set("entities", ents);
        CHECK(api::parseTranslatedText(ft) == "Bonjour");
        CHECK(api::parseTranslatedText(obj("ok")).empty());
        // Mock table: canned French + Persian for the seeded texts.
        CHECK(bb::mockTranslateText(
                  "The chat component looks perfect for Telim", "fr") ==
              "Le composant de chat est parfait pour Telim");
        CHECK(bb::mockTranslateText(
                  "The chat component looks perfect for Telim", "fa") ==
              "مولفه چت برای تلیم عالی به نظر می‌رسد");
        CHECK(bb::mockTranslateText("Something else entirely", "de") ==
              "[MOCK de] Something else entirely");
        // Skip list.
        bb::TranslateState st;
        CHECK(bb::translateSkipAdd(st, "fa"));
        CHECK(!bb::translateSkipAdd(st, "fa"));  // dedupe
        CHECK(!bb::translateSkipAdd(st, ""));
        CHECK(bb::translateSkipAdd(st, "ar"));
        CHECK(st.skipLanguages.size() == 2);
        CHECK(bb::translateSkipRemove(st, "fa"));
        CHECK(!bb::translateSkipRemove(st, "fa"));
        CHECK(st.skipLanguages.size() == 1);
        // Mock seeding + response routing.
        bb::TranslateState mock;
        bb::seedMockTranslate(mock, -2, 2,
                              "The chat component looks perfect for Telim");
        CHECK(!mock.loading);
        CHECK(mock.mockResult);
        CHECK(mock.translatedText ==
              "Le composant de chat est parfait pour Telim");
        CHECK(mock.skipLanguages.size() == 1);
        bb::TranslateState live;
        live.pendingExtra = 91;
        Json res = obj("formattedText");
        res.set("text", Json::makeStr("Bonjour le monde"));
        res.set("entities", Json::makeArr());
        CHECK(!bb::applyTranslateResponse(
            live, withExtra(res, 999)));
        CHECK(bb::applyTranslateResponse(live, withExtra(res, 91)));
        CHECK(!live.loading);
        CHECK(live.translatedText == "Bonjour le monde");
        CHECK(live.error.empty());
        bb::TranslateState err;
        err.pendingExtra = 92;
        CHECK(bb::applyTranslateResponse(
            err, errorFrame("MESSAGE_NOT_FOUND", 92)));
        CHECK(!err.loading);
        CHECK(err.translatedText.empty());
        CHECK(err.error.find("MESSAGE_NOT_FOUND") != std::string::npos);
    }

    // ---------------------------------------------------------- URL auth
    {
        Json open = obj("loginUrlInfoOpen");
        open.set("url", Json::makeStr("https://example.com/login"));
        open.set("skip_confirmation", Json::makeBool(true));
        api::LoginUrlInfo info = api::parseLoginUrlInfo(open);
        CHECK(info.kind == api::LoginUrlInfoKind::Open);
        CHECK(info.url == "https://example.com/login");
        CHECK(info.skipConfirmation);
        Json req = obj("loginUrlInfoRequestConfirmation");
        req.set("url", Json::makeStr("https://example.com/login"));
        req.set("domain", Json::makeStr("example.com"));
        req.set("bot_user_id", Json::makeInt(123456));
        req.set("request_write_access", Json::makeBool(true));
        api::LoginUrlInfo info2 = api::parseLoginUrlInfo(req);
        CHECK(info2.kind == api::LoginUrlInfoKind::RequestConfirmation);
        CHECK(info2.domain == "example.com");
        CHECK(info2.botUserId == 123456);
        CHECK(info2.requestWriteAccess);
        CHECK(api::parseLoginUrlInfo(obj("ok")).kind ==
              api::LoginUrlInfoKind::Unknown);
        // Response routing.
        bb::UrlAuthState st;
        st.pendingExtra = 101;
        CHECK(!bb::applyUrlAuthResponse(
            st, withExtra(req, 999)));
        CHECK(bb::applyUrlAuthResponse(st, withExtra(req, 101)));
        CHECK(st.infoLoaded);
        CHECK(st.info.domain == "example.com");
        CHECK(st.step == bb::UrlAuthStep::Confirm);
        CHECK(st.pendingExtra == 0);
        bb::UrlAuthState st2;
        st2.pendingExtra = 102;
        Json http = obj("httpUrl");
        http.set("url", Json::makeStr("https://example.com/auth?x=1"));
        CHECK(bb::applyUrlAuthResponse(st2, withExtra(http, 102)));
        CHECK(st2.step == bb::UrlAuthStep::Done);
        CHECK(st2.resultUrl == "https://example.com/auth?x=1");
        bb::UrlAuthState st3;
        st3.pendingExtra = 103;
        CHECK(bb::applyUrlAuthResponse(
            st3, errorFrame("URL_INVALID", 103)));
        CHECK(st3.step == bb::UrlAuthStep::Failed);
        CHECK(st3.status.find("URL_INVALID") != std::string::npos);
        // Mock seeding for each variant.
        bb::UrlAuthState login;
        bb::seedMockUrlAuthLogin(login);
        CHECK(login.variant == bb::UrlAuthVariant::LoginConfirm);
        CHECK(login.infoLoaded);
        CHECK(login.info.domain == "example.com");
        CHECK(login.info.requestWriteAccess);
        bb::UrlAuthState phone;
        bb::seedMockUrlAuthPhone(phone, "ExampleBot");
        CHECK(phone.variant == bb::UrlAuthVariant::PhoneShare);
        CHECK(phone.phoneUserName == "ExampleBot");
        bb::UrlAuthState link;
        bb::seedMockUrlAuthLink(link, "https://example.com/login");
        CHECK(link.variant == bb::UrlAuthVariant::OpenLink);
        CHECK(link.url == "https://example.com/login");
    }

    std::printf("boxes_b: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
