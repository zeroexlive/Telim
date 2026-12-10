// Telim Fluid — Telegram Fluid redesign on top of P1 (TDLib wiring).
//
// Shell: Fluid 4-column layout (rail 76 / chat list 320 / message area
// / inspector 306 at 1440x900, with the responsive rules in
// DESIGN_SYSTEM.md), Fluid light/dark themes from tokens.json, stories
// row omitted (no stories backend in P1 — see README "Not yet built"),
// pinned strip omitted (no pinned-message data in P1).
//
// Data: unchanged from P1. Two sources feed the same display model:
//   * --mock mode: the P0 hard-coded chats (dev only, clearly labelled).
//   * live mode (default): telim::TdClient over TDLib's JSON interface.
// Login screens (phone -> code -> 2FA -> registration, plus QR) are
// shown until authorizationStateReady; the session persists in TDLib's
// database. Credentials come ONLY from TELIM_API_ID / TELIM_API_HASH or
// ~/.config/telim/api.env — never hard-coded, never logged, never entered
// in the UI. Without them the app shows setup help instead of logging in.
//
// UI state (theme, filter, inspector, split ratios) lives in
// fluid::FluidState (src/ui/fluid/state.h) and persists to
// ~/.config/telim/fluid.conf. UI intents reach TDLib through ApiWrap
// (src/apiwrap/api_wrap.h); no network calls happen in paint callbacks.
//
// UI: CUI v1.5.0 (immediate-mode C99). This file is C++17, so it uses
// CUI's _ex / _begin / _end functions with options structs filled in
// by hand. Fluid modules live in src/ui/fluid/ (theme, layout, state,
// widgets, screens).

#include <cui/cui.h>
#include <cui/cui_app.h>
#include <cui/cui_icons.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "apiwrap/api_wrap.h"
#include "data/accounts.h"
#include "data/model.h"
#include "data/profile.h"
#include "data/secret_chat.h"
#include "data/settings_store.h"
#include "media/audio.h"
#include "media/demo_media.h"
#include "media/ffmpeg_util.h"
#include "media/mpris.h"
#include "news/news_model.h"
#include "tdlib_client.h"
#include "ui/boxes/peer_list_box.h"
#include "ui/boxes_b.h"
#include "ui/boxes_c.h"
#include "ui/calls.h"
#include "ui/chat_helpers.h"
#include "ui/completion.h"
#include "ui/dialogs.h"
#include "ui/editor.h"
#include "ui/export.h"
#include "ui/fluid/layout.h"
#include "ui/fluid/screens.h"
#include "ui/fluid/state.h"
#include "ui/fluid/theme.h"
#include "ui/fluid/widgets.h"
#include "ui/fluid_assets.h"
#include "ui/history.h"
#include "ui/info.h"
#include "ui/info_stats.h"
#include "ui/inline_bots.h"
#include "ui/iv.h"
#include "ui/kit.h"
#include "ui/live_stream.h"
#include "ui/live_stream_feeder.h"
#include "ui/media_viewer.h"
#include "ui/menu.h"
#include "ui/news.h"
#include "ui/passport.h"
#include "ui/payments.h"
#include "ui/player_bar.h"
#include "ui/qr.h"
#include "ui/settings.h"
#include "ui/shell.h"
#include "ui/stories.h"
#include "ui/tgw.h"
#include "ui/tray.h"
#include "ui/wallet.h"
#include "ui/webauthn.h"
#include "ui/window_icon.h"

namespace {

using telim::AuthState;
using telim::Json;
using telim::TdClient;
using fluid::FluidShell;
using fluid::InspectorMode;

// Client, session and facade. Construction order matters: ApiWrap holds
// references to both, so it is declared last.
telim::TdClient g_td;
telim::data::Session g_session;
telim::ApiWrap g_api(g_td, g_session);

// ---------------------------------------------------------------- display model
// The display model IS the data model now (foundation tranche): the
// Session in src/data/model.h owns peers, chats, messages, drafts,
// folders, stickers, stories and options, fed by TDLib via ApiWrap
// (src/apiwrap/api_wrap.h). Mock mode seeds the same Session with
// local data, so the UI cannot tell the two apart.

// ---------------------------------------------------------------- mock data (P0)
int64_t mockDate(int daysAgo, int hour, int minute) {
    std::time_t now = std::time(nullptr);
    std::tm local = *std::localtime(&now);
    local.tm_hour = hour;
    local.tm_min = minute;
    local.tm_sec = 0;
    local.tm_mday -= daysAgo;
    return (int64_t)std::mktime(&local);
}

// Days back to the most recent weekday (0=Sun..6=Sat), at least 2 so the
// list shows the weekday name instead of a time.
int daysSinceWeekday(int targetWday) {
    std::time_t now = std::time(nullptr);
    std::tm local = *std::localtime(&now);
    int ago = (local.tm_wday - targetWday + 7) % 7;
    if (ago < 2) ago += 7;
    return ago;
}

telim::data::Message mockMsg(int64_t id, const char *text, bool mine,
                             int64_t date, const char *status) {
    telim::data::Message m;
    m.id = id;
    m.text = text;
    m.mine = mine;
    m.date = date;
    m.status = (std::string(status) == "Read")
                   ? telim::data::Message::Status::Read
                   : telim::data::Message::Status::Sent;
    return m;
}

void addMockChat(int64_t id, const char *title, const char *kind,
                 const char *status, int unread, bool pinned, bool typing,
                 std::vector<telim::data::Message> msgs) {
    telim::data::Chat c;
    c.id = id;
    c.title = title;
    c.kind = kind;
    c.status = status;
    c.unread = unread;
    c.pinned = pinned;
    c.typing = typing;
    c.historyLoaded = true;
    g_session.addChat(c);
    for (auto &m : msgs) g_session.addMessage(id, m);
}

// P2 media tranche: mock fixtures (tests/fixtures — photo.png,
// photo2.jpg, video.mp4, voice.wav, audio.mp3, anim.gif, doc.txt).
// The binary fixtures were removed from the repo (tests generate
// their media in-test now, see tests/media_gen.h); the dir is found
// via $TELIM_FIXTURES_DIR, ./tests/fixtures, or the workspace
// checkout. A dir without the media files counts as absent —
// seedMockData() then falls back to the runtime-generated demo media
// (src/media/demo_media.*), so the Media chat still appears in a
// plain checkout.
std::string g_fixturesDir;

std::string findFixturesDir() {
    std::string dir;
    if (const char *e = std::getenv("TELIM_FIXTURES_DIR")) {
        if (std::filesystem::is_directory(e)) dir = e;
    }
    if (dir.empty()) {
        for (const char *cand : {"tests/fixtures", "Telim/tests/fixtures",
                                 "/home/hatch/workspace/telim/Telim/tests/fixtures"}) {
            if (std::filesystem::is_directory(cand)) {
                dir = cand;
                break;
            }
        }
    }
    if (!dir.empty() &&
        !std::filesystem::is_regular_file(dir + "/photo.png"))
        return "";
    return dir;
}

// One mock message carrying a media attachment. `kind` is the
// Message::Media kind ("photo"|"video"|"voice"|"audio"|"document"|
// "animation"); `tlKind` is the TDLib content @type.
telim::data::Message mockMediaMsg(int64_t id, const char *kind,
                                  const char *tlKind,
                                  const std::string &path, bool mine,
                                  int64_t date, const char *caption,
                                  int width, int height, int duration,
                                  const char *fileName, const char *mime) {
    telim::data::Message m;
    m.id = id;
    m.kind = tlKind;
    m.mine = mine;
    m.date = date;
    m.status = telim::data::Message::Status::Sent;
    m.media.kind = kind;
    m.media.localPath = path;
    m.media.isLocal = !path.empty();
    if (!path.empty()) {
        std::error_code ec;
        m.media.size = (int64_t)std::filesystem::file_size(path, ec);
        m.media.isDownloadingCompleted = true;
    }
    m.media.caption = caption ? caption : "";
    m.media.width = width;
    m.media.height = height;
    m.media.duration = duration;
    m.media.fileName = fileName ? fileName : "";
    m.media.mimeType = mime ? mime : "";
    if (std::string(kind) == "voice") {
        // 5-bit waveform samples (0..31), a simple swell.
        for (int i = 0; i < 40; i++)
            m.media.waveform.push_back(
                (uint8_t)(8 + 20 * (i < 20 ? i : 40 - i) / 20));
    }
    std::string label = std::string(kind) == "photo"      ? "[Photo]"
                        : std::string(kind) == "video"    ? "[Video]"
                        : std::string(kind) == "voice"    ? "[Voice message]"
                        : std::string(kind) == "audio"    ? "[Audio]"
                        : std::string(kind) == "document" ? "[File]"
                        : std::string(kind) == "animation" ? "[GIF]"
                                                          : "[Media]";
    m.text = label + (m.media.caption.empty()
                          ? std::string()
                          : " " + m.media.caption);
    return m;
}

void seedMockData() {
    int64_t mon = daysSinceWeekday(1);  // Monday
    int64_t sun = daysSinceWeekday(0);  // Sunday
    addMockChat(-1, "Saved Messages", "Saved", "Cloud storage", 0, false,
                false,
                { mockMsg(1, "Note to self: pick up the design tokens", true,
                          mockDate(0, 9, 12), "Read"),
                  mockMsg(2, "And the Telim roadmap draft", true,
                          mockDate(0, 9, 13), "Read") });
    addMockChat(-2, "Alice", "Chat", "online", 0, false, false,
                { mockMsg(11, "Sent you the tokens file", false,
                          mockDate(9, 11, 5), ""),
                  mockMsg(12, "Weekend plans?", true, mockDate(5, 18, 30),
                          "Read"),
                  mockMsg(13, "The old CUI demo still holds up", false,
                          mockDate(2, 9, 15), ""),
                  mockMsg(1, "Did you see the new CUI release?", false,
                          mockDate(0, 10, 32), ""),
                  mockMsg(2, "The chat component looks perfect for Telim",
                          false, mockDate(0, 10, 33), ""),
                  mockMsg(3, "Yes! The composer grows as you type, too",
                          true, mockDate(0, 10, 40), "Read"),
                  mockMsg(4, "Sounds good — see you at 6!", true,
                          mockDate(0, 10, 41), "Read") });
    addMockChat(-3, "Family Group", "Group", "6 members, 2 online", 3, true,
                true,
                { mockMsg(1, "Sunday lunch is at 1pm, don't be late", false,
                          mockDate(0, 9, 58), ""),
                  mockMsg(2, "I can bring the salad", true,
                          mockDate(0, 10, 2), "Read"),
                  mockMsg(3, "Who is bringing dessert?", false,
                          mockDate(0, 10, 15), "") });
    addMockChat(-4, "Telegram News", "Channel", "1.2M subscribers", 12, true,
                false,
                { mockMsg(1, "Telegram Desktop 7.5 is out", false,
                          mockDate(0, 8, 0), ""),
                  mockMsg(2,
                          "New: collectible gifts, improved stories and "
                          "faster media",
                          false, mockDate(0, 8, 1), "") });
    addMockChat(-5, "Bob", "Chat", "last seen recently", 1, false, false,
                { mockMsg(1,
                          "Can you review the draft when you get a chance?",
                          false, mockDate(1, 10, 0), ""),
                  mockMsg(2, "Of course — sending the file now", true,
                          mockDate(1, 10, 5), "Sent") });
    addMockChat(-6, "Design Team", "Group", "12 members", 5, false, false,
                { mockMsg(1, "New mockups are in Figma", false,
                          mockDate(1, 9, 0), ""),
                  mockMsg(2, "The chat list needs tighter spacing", false,
                          mockDate(1, 9, 5), ""),
                  mockMsg(3, "Agreed, I'll try 8px gaps", true,
                          mockDate(1, 9, 10), "Read") });
    addMockChat(-7, "BotFather", "Bot", "bot", 0, false, false,
                { mockMsg(1, "Choose a bot to manage", false,
                          mockDate(mon, 9, 0), ""),
                  mockMsg(2, "/newbot — create a new bot", false,
                          mockDate(mon, 9, 1), "") });
    addMockChat(-8, "Carol", "Chat", "online", 0, false, false,
                { mockMsg(1, "Happy birthday!", true, mockDate(mon, 10, 0),
                          "Read"),
                  mockMsg(2, "Thank you!!", false, mockDate(mon, 10, 1),
                          "") });
    addMockChat(-9, "Music Channel", "Channel", "48K subscribers", 0, false,
                false,
                { mockMsg(1, "New track: Midnight Drive", false,
                          mockDate(sun, 9, 0), ""),
                  mockMsg(2, "Full album drops Friday", false,
                          mockDate(sun, 9, 1), "") });
    addMockChat(-10, "Dave", "Chat", "last seen 2 hours ago", 2, false, false,
                { mockMsg(1, "Call me when you're free", false,
                          mockDate(sun, 10, 0), ""),
                  mockMsg(2, "Will do — after lunch", true,
                          mockDate(sun, 10, 5), "Read") });

    // Core-messaging demo data, so the history view shows the reply
    // quote, edited mark and forwarded header in mock mode: a reply
    // and a forwarded message in the Alice chat, and one archived
    // chat (Music Channel) so the archive band renders.
    if (telim::data::Chat *alice = g_session.chat(-2)) {
        telim::data::Message reply;
        reply.id = 5;
        reply.text = "The composer part is my favourite";
        reply.mine = true;
        reply.date = mockDate(0, 10, 42);
        reply.status = telim::data::Message::Status::Read;
        reply.replyToId = 2;  // replies to "The chat component..."
        g_session.addMessage(-2, reply);
        telim::data::Message fwd;
        fwd.id = 6;
        fwd.text = "Forwarded: Telegram Desktop 7.5 is out";
        fwd.mine = false;
        fwd.date = mockDate(0, 10, 43);
        fwd.forwardedFrom = "Telegram News";
        g_session.addMessage(-2, fwd);
        for (telim::data::Message &m : alice->messages)
            if (m.id == 3) m.edited = true;
    }
    if (telim::data::Chat *mc = g_session.chat(-9)) mc->archived = true;

    // Boxes-A mock data: a sticker set with per-sticker ids for the
    // picker cells, and saved GIFs for the GIF tab. All labelled MOCK
    // in the UI; live mode fills these from TDLib instead. (Older
    // messages for the calendar jump live in the Alice chat above.)
    {
        // One mock sticker set (ids are mock file ids, not TDLib's).
        telim::Json set = telim::Json::makeObj();
        set.set("@type", telim::Json::makeStr("stickerSet"));
        set.set("id", telim::Json::makeInt(9001));
        set.set("title", telim::Json::makeStr("Mock Stickers"));
        set.set("name", telim::Json::makeStr("mock_stickers"));
        telim::Json st = telim::Json::makeObj();
        st.set("@type", telim::Json::makeStr("stickerTypeRegular"));
        set.set("sticker_type", st);
        set.set("is_owned", telim::Json::makeBool(false));
        set.set("is_installed", telim::Json::makeBool(true));
        set.set("is_archived", telim::Json::makeBool(false));
        set.set("is_official", telim::Json::makeBool(false));
        set.set("needs_repainting", telim::Json::makeBool(false));
        set.set("is_allowed_as_chat_emoji_status",
                telim::Json::makeBool(false));
        set.set("is_viewed", telim::Json::makeBool(true));
        telim::Json stickers = telim::Json::makeArr();
        auto mockSticker = [](int64_t fileId, const char *emoji) {
            telim::Json s = telim::Json::makeObj();
            s.set("@type", telim::Json::makeStr("sticker"));
            s.set("id", telim::Json::makeInt(fileId));
            s.set("set_id", telim::Json::makeInt(9001));
            s.set("width", telim::Json::makeInt(512));
            s.set("height", telim::Json::makeInt(512));
            s.set("emoji", telim::Json::makeStr(emoji));
            telim::Json fmt = telim::Json::makeObj();
            fmt.set("@type", telim::Json::makeStr("stickerFormatWebp"));
            s.set("format", fmt);
            telim::Json ft = telim::Json::makeObj();
            ft.set("@type", telim::Json::makeStr("stickerFullTypeRegular"));
            s.set("full_type", ft);
            telim::Json file = telim::Json::makeObj();
            file.set("@type", telim::Json::makeStr("file"));
            file.set("id", telim::Json::makeInt((int32_t)fileId));
            s.set("sticker", file);
            return s;
        };
        stickers.push(mockSticker(1001, "😀"));
        stickers.push(mockSticker(1002, "😂"));
        stickers.push(mockSticker(1003, "❤️"));
        stickers.push(mockSticker(1004, "👍"));
        set.set("stickers", stickers);
        set.set("emojis", telim::Json::makeArr());
        g_session.setStickerSet(set);
        // Mock saved GIFs (getSavedAnimations shape).
        telim::Json anims = telim::Json::makeObj();
        anims.set("@type", telim::Json::makeStr("animations"));
        telim::Json arr = telim::Json::makeArr();
        auto mockAnim = [](int32_t fileId, const char *name, int dur) {
            telim::Json a = telim::Json::makeObj();
            a.set("@type", telim::Json::makeStr("animation"));
            a.set("duration", telim::Json::makeInt(dur));
            a.set("width", telim::Json::makeInt(480));
            a.set("height", telim::Json::makeInt(270));
            a.set("file_name", telim::Json::makeStr(name));
            a.set("mime_type", telim::Json::makeStr("image/gif"));
            a.set("has_stickers", telim::Json::makeBool(false));
            telim::Json file = telim::Json::makeObj();
            file.set("@type", telim::Json::makeStr("file"));
            file.set("id", telim::Json::makeInt(fileId));
            a.set("animation", file);
            return a;
        };
        arr.push(mockAnim(2001, "celebration.gif", 2));
        arr.push(mockAnim(2002, "thumbs-up.gif", 1));
        arr.push(mockAnim(2003, "cat.gif", 3));
        anims.set("animations", arr);
        g_session.setSavedAnimations(anims);
    }

    // P2 media tranche: a "Media" chat with one message of each media
    // kind, backed by the generated fixtures, so the history media
    // rows, the viewer, the editor, the player bar and the inspector
    // tabs can all be exercised in mock mode. Skipped when the
    // fixtures dir is absent (e.g. a bare checkout without tests/).
    g_fixturesDir = findFixturesDir();
    if (g_fixturesDir.empty()) {
        // Completion C: no fixtures in the repo any more — generate
        // the demo media at runtime into the per-user cache dir
        // (src/media/demo_media.*) instead of hiding the Media chat.
        // A real fixtures dir (TELIM_FIXTURES_DIR) still wins above.
        std::string demoDir, demoErr;
        if (telim::media::ensureDemoMedia(demoDir, &demoErr))
            g_fixturesDir = demoDir;
    }
    if (!g_fixturesDir.empty()) {
        std::string F = g_fixturesDir + "/";
        addMockChat(-11, "Media", "Chat", "test fixtures", 0, false, false,
                    { mockMediaMsg(1, "photo", "messagePhoto", F + "photo.png",
                                   false, mockDate(0, 11, 0),
                                   "Sunset over the test pattern", 640, 480, 0,
                                   "", "image/png"),
                      mockMediaMsg(2, "video", "messageVideo", F + "video.mp4",
                                   false, mockDate(0, 11, 1),
                                   "Three seconds of testsrc", 320, 240, 3, "",
                                   "video/mp4"),
                      mockMediaMsg(3, "voice", "messageVoiceNote",
                                   F + "voice.wav", false, mockDate(0, 11, 2),
                                   "", 0, 0, 2, "", "audio/wav"),
                      mockMediaMsg(4, "audio", "messageAudio", F + "audio.mp3",
                                   false, mockDate(0, 11, 3), "", 0, 0, 3,
                                   "audio.mp3", "audio/mpeg"),
                      mockMediaMsg(5, "document", "messageDocument",
                                   F + "doc.txt", false, mockDate(0, 11, 4), "",
                                   0, 0, 0, "doc.txt", "text/plain"),
                      mockMediaMsg(6, "animation", "messageAnimation",
                                   F + "anim.gif", false, mockDate(0, 11, 5),
                                   "", 160, 120, 1, "anim.gif", "image/gif") });
        // A second photo in the Alice chat, so the main history view
        // shows a media row without opening the Media chat.
        if (g_session.chat(-2)) {
            g_session.addMessage(
                -2, mockMediaMsg(7, "photo", "messagePhoto", F + "photo2.jpg",
                                 false, mockDate(0, 10, 44),
                                 "The new colour bars", 640, 480, 0, "",
                                 "image/jpeg"));
        }
        // Mock stories for the Alice chat (photo + video), via the
        // same applyStory path the live getStory responses use.
        auto mockStory = [&](int32_t id, const char *contentType,
                             const std::string &path, const char *caption,
                             int w, int h, int dur) {
            telim::Json s = telim::Json::makeObj();
            s.set("@type", telim::Json::makeStr("story"));
            s.set("id", telim::Json::makeInt(id));
            s.set("poster_chat_id", telim::Json::makeInt(-2));
            s.set("date", telim::Json::makeInt(mockDate(0, 10, 0)));
            s.set("expires_at",
                  telim::Json::makeInt(mockDate(0, 10, 0) + 86400));
            telim::Json cap = telim::Json::makeObj();
            cap.set("@type", telim::Json::makeStr("formattedText"));
            cap.set("text", telim::Json::makeStr(caption));
            cap.set("entities", telim::Json::makeArr());
            s.set("caption", cap);
            telim::Json content = telim::Json::makeObj();
            content.set("@type", telim::Json::makeStr(contentType));
            if (std::string(contentType) == "storyContentPhoto") {
                telim::Json photo = telim::Json::makeObj();
                photo.set("@type", telim::Json::makeStr("photo"));
                telim::Json sizes = telim::Json::makeArr();
                telim::Json sz = telim::Json::makeObj();
                sz.set("@type", telim::Json::makeStr("photoSize"));
                sz.set("type", telim::Json::makeStr("x"));
                sz.set("width", telim::Json::makeInt(w));
                sz.set("height", telim::Json::makeInt(h));
                telim::Json file = telim::Json::makeObj();
                file.set("@type", telim::Json::makeStr("file"));
                file.set("id", telim::Json::makeInt(0));
                std::error_code ec;
                file.set("size", telim::Json::makeInt(
                                     (int64_t)std::filesystem::file_size(path, ec)));
                telim::Json local = telim::Json::makeObj();
                local.set("@type", telim::Json::makeStr("localFile"));
                local.set("path", telim::Json::makeStr(path));
                local.set("is_downloading_completed",
                          telim::Json::makeBool(true));
                file.set("local", local);
                sz.set("photo", file);
                sizes.push(sz);
                photo.set("sizes", sizes);
                content.set("photo", photo);
            } else {
                telim::Json video = telim::Json::makeObj();
                video.set("@type", telim::Json::makeStr("storyVideo"));
                video.set("width", telim::Json::makeInt(w));
                video.set("height", telim::Json::makeInt(h));
                video.set("duration", telim::Json::makeInt(dur));
                telim::Json file = telim::Json::makeObj();
                file.set("@type", telim::Json::makeStr("file"));
                file.set("id", telim::Json::makeInt(0));
                std::error_code ec;
                file.set("size", telim::Json::makeInt(
                                     (int64_t)std::filesystem::file_size(path, ec)));
                telim::Json local = telim::Json::makeObj();
                local.set("@type", telim::Json::makeStr("localFile"));
                local.set("path", telim::Json::makeStr(path));
                local.set("is_downloading_completed",
                          telim::Json::makeBool(true));
                file.set("local", local);
                video.set("file", file);
                content.set("video", video);
            }
            s.set("content", content);
            g_session.applyStory(-2, s);
        };
        mockStory(1, "storyContentPhoto", F + "photo.png",
                  "Morning story", 640, 480, 0);
        mockStory(2, "storyContentVideo", F + "video.mp4",
                  "Three-second clip", 320, 240, 3);
    }

    // Profiles + settings tranche mock data: members, full info,
    // statistics and the LiveInfo values the settings screens read.
    // (Live data cannot load here — the VM's egress gateway blocks
    // direct TCP to Telegram — so the screens render from these seeds
    // in mock mode and from TDLib responses when live.)
    auto mockMember = [](int64_t userId, const char *name,
                         const char *status, telim::data::Member::Role role,
                         const char *rank) {
        telim::data::Member m;
        m.userId = userId;
        m.name = name;
        m.status = status;
        m.role = role;
        m.customRank = rank;
        m.canRemove = role != telim::data::Member::Role::Owner;
        return m;
    };
    g_session.setMembers(
        -3,
        {mockMember(101, "Mum", "online", telim::data::Member::Role::Owner,
                    ""),
         mockMember(102, "Dad", "last seen recently",
                    telim::data::Member::Role::Admin, "Admin"),
         mockMember(103, "Sara", "online", telim::data::Member::Role::Member,
                    ""),
         mockMember(104, "Omid", "last seen 1 hour ago",
                    telim::data::Member::Role::Member, ""),
         mockMember(105, "Nina", "online", telim::data::Member::Role::Member,
                    ""),
         mockMember(106, "Kian", "last seen yesterday",
                    telim::data::Member::Role::Member, "")},
        6);
    g_session.setMembers(
        -6,
        {mockMember(201, "Layla", "online", telim::data::Member::Role::Owner,
                    ""),
         mockMember(202, "Ramin", "online", telim::data::Member::Role::Admin,
                    "Lead"),
         mockMember(203, "Mina", "online", telim::data::Member::Role::Member,
                    ""),
         mockMember(204, "Arman", "last seen recently",
                    telim::data::Member::Role::Member, ""),
         mockMember(205, "Diba", "online", telim::data::Member::Role::Member,
                    ""),
         mockMember(206, "Sina", "last seen 2 hours ago",
                    telim::data::Member::Role::Member, ""),
         mockMember(207, "Tara", "online", telim::data::Member::Role::Member,
                    ""),
         mockMember(208, "Nima", "last seen yesterday",
                    telim::data::Member::Role::Member, ""),
         mockMember(209, "Elham", "online", telim::data::Member::Role::Member,
                    ""),
         mockMember(210, "Kaveh", "last seen recently",
                    telim::data::Member::Role::Member, ""),
         mockMember(211, "Roya", "online", telim::data::Member::Role::Member,
                    ""),
         mockMember(212, "Parsa", "last seen 3 hours ago",
                    telim::data::Member::Role::Member, "")},
        12);
    // Full info for Alice (-2) + the two groups + the mock account.
    {
        telim::data::PeerFull alice;
        alice.peerId = -2;
        alice.bio = "Design systems, CUI and way too many side projects.";
        alice.usernames = {"alice"};
        alice.phoneHidden = true;
        g_session.setPeerFull(alice);
        telim::data::PeerFull family;
        family.peerId = -3;
        family.bio = "Sunday lunch is at 1pm, don't be late.";
        family.memberCount = 6;
        g_session.setPeerFull(family);
        telim::data::PeerFull news;
        news.peerId = -4;
        news.bio = "Official Telegram news and updates.";
        news.memberCount = 1200000;
        news.canGetStatistics = true;
        g_session.setPeerFull(news);
        // The mock account (my user): the AccountInfo screen reads
        // peerFull(myUserId) + peer(myUserId).
        g_session.setMyUserId(1000);
        telim::Json me = telim::Json::makeObj();
        me.set("@type", telim::Json::makeStr("user"));
        me.set("id", telim::Json::makeInt(1000));
        me.set("first_name", telim::Json::makeStr("Demo"));
        me.set("last_name", telim::Json::makeStr("User"));
        me.set("username", telim::Json::makeStr("demo"));
        me.set("phone_number", telim::Json::makeStr(""));
        telim::Json utype = telim::Json::makeObj();
        utype.set("@type", telim::Json::makeStr("userTypeRegular"));
        me.set("type", utype);
        telim::Json ustatus = telim::Json::makeObj();
        ustatus.set("@type", telim::Json::makeStr("userStatusOnline"));
        ustatus.set("expires", telim::Json::makeInt(0));
        me.set("status", ustatus);
        g_session.applyUser(me);
        telim::data::PeerFull meFull;
        meFull.peerId = 1000;
        meFull.bio = "Mock account — no live connection.";
        meFull.usernames = {"demo"};
        meFull.phoneHidden = true;
        g_session.setPeerFull(meFull);
    }
    // Statistics for Telegram News (-4): overview tiles + two charts
    // + a ranked list + recent posts.
    {
        telim::data::ChatStatistics stats;
        stats.loaded = true;
        stats.period = "Last 30 days";
        stats.overview = {{"Members", 1200000, 1195000},
                          {"Mean views per post", 840000, 810000},
                          {"Mean shares per post", 12000, 11000},
                          {"Mean reactions per post", 45000, 42000}};
        int64_t nowMs = (int64_t)std::time(nullptr) * 1000;
        telim::data::StatChart views;
        views.title = "Views";
        views.kind = "line";
        views.lineNames = {"Views"};
        std::vector<int64_t> viewVals;
        for (int i = 29; i >= 0; i--) {
            views.x.push_back(nowMs - (int64_t)i * 86400000);
            viewVals.push_back(800000 + (int64_t)((i * 1371) % 90000));
        }
        views.lineValues = {viewVals};
        telim::data::StatChart members;
        members.title = "Members";
        members.kind = "bar";
        members.lineNames = {"Joined", "Left"};
        std::vector<int64_t> joined, left;
        for (int i = 29; i >= 0; i--) {
            members.x.push_back(nowMs - (int64_t)i * 86400000);
            joined.push_back(1200 + (int64_t)((i * 53) % 400));
            left.push_back(300 + (int64_t)((i * 29) % 200));
        }
        members.lineValues = {joined, left};
        stats.charts = {views, members};
        telim::data::StatRankedRow top;
        top.peerId = 301;
        top.name = "Top poster";
        top.messages = 48;
        top.invitations = 12;
        stats.ranked = {{"Members", {top}}};
        telim::data::StatRecentPost post;
        post.messageId = 2;
        post.preview = "New: collectible gifts, improved stories and "
                       "faster media";
        post.views = 912000;
        post.forwards = 15400;
        post.reactions = 48200;
        stats.recentPosts = {post};
        g_session.setChatStatistics(-4, stats);
    }
    // Mock LiveInfo values the settings screens read.
    {
        telim::ApiWrap::LiveInfo &li = g_api.liveInfo();
        auto makeSession = [](int64_t id, bool current, const char *app,
                              const char *device, const char *platform,
                              const char *ip) {
            telim::Json s = telim::Json::makeObj();
            s.set("@type", telim::Json::makeStr("session"));
            s.set("id", telim::Json::makeInt(id));
            s.set("is_current", telim::Json::makeBool(current));
            s.set("api_id", telim::Json::makeInt(0));
            s.set("application_name", telim::Json::makeStr(app));
            s.set("application_version", telim::Json::makeStr("0.1.0"));
            s.set("is_official_application", telim::Json::makeBool(false));
            s.set("device_model", telim::Json::makeStr(device));
            s.set("platform", telim::Json::makeStr(platform));
            s.set("system_version", telim::Json::makeStr("Linux"));
            s.set("log_in_date", telim::Json::makeInt(1700000000));
            s.set("last_active_date", telim::Json::makeInt(1700000000));
            s.set("ip", telim::Json::makeStr(ip));
            s.set("country", telim::Json::makeStr("—"));
            s.set("region", telim::Json::makeStr("—"));
            s.set("can_accept_calls", telim::Json::makeBool(true));
            s.set("can_accept_secret_chats", telim::Json::makeBool(false));
            return s;
        };
        telim::Json sessions = telim::Json::makeObj();
        sessions.set("@type", telim::Json::makeStr("sessions"));
        telim::Json sessArr = telim::Json::makeArr();
        sessArr.push(makeSession(123456, true, "Telim", "Linux Desktop",
                                 "Linux", "127.0.0.1"));
        sessArr.push(makeSession(789012, false, "Telegram Android",
                                 "Pixel 8", "Android", "10.0.0.2"));
        sessions.set("sessions", sessArr);
        sessions.set("inactive_session_ttl_days", telim::Json::makeInt(90));
        li.sessions = sessions;

        telim::Json blocked = telim::Json::makeObj();
        blocked.set("@type", telim::Json::makeStr("messageSenders"));
        blocked.set("total_count", telim::Json::makeInt(1));
        telim::Json blockedArr = telim::Json::makeArr();
        telim::Json sender = telim::Json::makeObj();
        sender.set("@type", telim::Json::makeStr("messageSenderUser"));
        sender.set("user_id", telim::Json::makeInt(999));
        blockedArr.push(sender);
        blocked.set("senders", blockedArr);
        li.blocked = blocked;

        telim::Json websites = telim::Json::makeObj();
        websites.set("@type", telim::Json::makeStr("connectedWebsites"));
        telim::Json webArr = telim::Json::makeArr();
        telim::Json site = telim::Json::makeObj();
        site.set("@type", telim::Json::makeStr("connectedWebsite"));
        site.set("id", telim::Json::makeInt(1));
        site.set("domain_name", telim::Json::makeStr("example.org"));
        site.set("bot_user_id", telim::Json::makeInt(0));
        site.set("browser", telim::Json::makeStr("Firefox"));
        site.set("platform", telim::Json::makeStr("Linux"));
        site.set("log_in_date", telim::Json::makeInt(1700000000));
        site.set("last_active_date", telim::Json::makeInt(1700000000));
        site.set("ip", telim::Json::makeStr("10.0.0.3"));
        site.set("location", telim::Json::makeStr("—"));
        webArr.push(site);
        websites.set("websites", webArr);
        li.websites = websites;

        telim::Json pw = telim::Json::makeObj();
        pw.set("@type", telim::Json::makeStr("passwordState"));
        pw.set("has_password", telim::Json::makeBool(false));
        pw.set("password_hint", telim::Json::makeStr(""));
        pw.set("has_recovery_email_address", telim::Json::makeBool(false));
        pw.set("has_passport_data", telim::Json::makeBool(false));
        pw.set("recovery_email_address_code_info",
               telim::Json::makeObj());
        pw.set("login_email_address_pattern", telim::Json::makeStr(""));
        pw.set("pending_reset_date", telim::Json::makeInt(0));
        li.passwordState = pw;

        telim::Json premium = telim::Json::makeObj();
        premium.set("@type", telim::Json::makeStr("premiumState"));
        telim::Json pstate = telim::Json::makeObj();
        pstate.set("@type",
                   telim::Json::makeStr("premiumStateNoPaymentOption"));
        premium.set("state", pstate);
        li.premiumState = premium;

        telim::Json passkeys = telim::Json::makeObj();
        passkeys.set("@type", telim::Json::makeStr("passkeys"));
        passkeys.set("passkeys", telim::Json::makeArr());
        li.passkeys = passkeys;

        telim::Json arch = telim::Json::makeObj();
        arch.set("@type", telim::Json::makeStr("archiveChatListSettings"));
        arch.set("archive_and_mute_new_chats_from_unknown_users",
                 telim::Json::makeBool(true));
        arch.set("keep_unmuted_chats_archived", telim::Json::makeBool(false));
        arch.set("keep_chats_from_folders_archived",
                 telim::Json::makeBool(false));
        li.archiveSettings = arch;

        telim::Json ttl = telim::Json::makeObj();
        ttl.set("@type", telim::Json::makeStr("messageAutoDeleteTime"));
        ttl.set("time", telim::Json::makeInt(0));
        li.defaultTtl = ttl;

        telim::Json attl = telim::Json::makeObj();
        attl.set("@type", telim::Json::makeStr("accountTtl"));
        attl.set("days", telim::Json::makeInt(90));
        li.accountTtl = attl;

        telim::Json bizLinks = telim::Json::makeObj();
        bizLinks.set("@type", telim::Json::makeStr("businessChatLinks"));
        bizLinks.set("links", telim::Json::makeArr());
        li.businessChatLinks = bizLinks;
    }
    // One mock folder ("Work") so the Folders screen has a row.
    {
        telim::data::ChatFolder work;
        work.id = 1;
        work.name = "Work";
        work.includedChatIds = {-6};
        g_session.setFolder(work);
    }
}

int g_selected = 1;  // Alice (mock) / first chat (live)
int64_t g_selectedChatId = 0;

// Core-messaging state (owned here, rendered by the dialogs/history/
// boxes modules). Drafts live in the Session now (history module) —
// the old g_draft/g_drafts stash is gone.
telim::dialogs::DialogsState g_dialogsState;
telim::history::HistoryState g_historyState;
bool g_globalSearchActive = false;  // list column shows search results
telim::boxes::PeerListBoxState g_newChatBoxState;
bool g_newChatBoxOpen = false;
int64_t g_pendingSelectChatId = 0;  // select once it arrives (new chat)

// Completion tranche state (owned here, drawn by drawOverlayBoxes /
// the chat view): reaction picker, schedule + mute pickers, send-files
// + share + pin + delete boxes, and the GIF-tab query state. The old
// forward PeerListBox (g_forwardBox*) is gone: forwarding goes through
// the share box (multi-select + comment); the plain delete confirm is
// gone too (the delete box carries the revoke choice).
telim::completion::ReactionPickerState g_reactPicker;
telim::completion::SchedulePickerState g_schedulePicker;
telim::completion::MutePickerState g_mutePicker;
telim::completion::SendFilesState g_sendFiles;
telim::completion::ShareState g_shareBox;
telim::completion::PinMessageState g_pinBox;
telim::completion::UnpinMessageState g_unpinBox;  // boxes-A
telim::completion::ReportBoxState g_reportBox;    // boxes-A
telim::completion::DeleteMessageState g_deleteBox;
telim::completion::GifTabState g_gifTab;
// Boxes B tranche state (owned here, drawn by drawOverlayBoxes):
// ringtones, self-destruction TTL, username, translate, URL auth.
telim::boxesb::RingtonesState g_ringtonesBox;
telim::boxesb::SelfDestructState g_selfDestructBox;
telim::boxesb::UsernameState g_usernameBox;
telim::boxesb::TranslateState g_translateBox;
telim::boxesb::UrlAuthState g_urlAuthBox;
int64_t g_gifBotRequestExtra = 0;  // @extra of searchPublicChat (GIF bot)
fluid::ChatFilter g_lastSyncedFilter = fluid::ChatFilter::All;
bool g_dialogsFilterSynced = false;

// ---------------------------------------------------------------- P2 media state
// Audio engine (shared by the player bar, the voice rows and the
// video player's audio chunks), media viewer, stories viewer, player
// bar, and the photo editor (one open editor at a time).
telim::media::AudioEngine g_audio;
// Completion B: multi-account registry (per-account TDLib data dirs),
// the MPRIS service for the audio engine, and the secret-chat flow.
telim::accounts::AccountManager g_accounts;
telim::media::MprisService g_mpris;
bool g_mprisStarted = false;  // start attempted once (never retried noisily)
bool g_accountsOpen = false;  // accounts panel
telim::boxes::PeerListBoxState g_secretBoxState;
bool g_secretBoxOpen = false;  // "New secret chat" contact picker
int64_t g_secretCreateExtra = 0;  // @extra of createNewSecretChat in flight
bool g_justRegistered = false;  // set on registerUser; toast once at Ready
bool g_closeSecretConfirmOpen = false;  // close-secret-chat confirm box
int64_t g_closeSecretChatId = 0;  // chat id awaiting close confirmation
std::string g_pendingRemoveAccountId;  // account awaiting remove confirm
telim::ui::mediaviewer::ViewerState g_viewer;
// OCR packaging dev override (TELIM_DEBUG_OCR=1): run recognition
// once the viewer has loaded — set in main(), consumed after
// drawMediaViewer (see above).
bool g_ocrAutoRun = false;
telim::ui::stories::StoriesState g_stories;
telim::ui::playerbar::PlayerBarState g_playerBar;
std::optional<telim::editor::EditorState> g_editor;
std::string g_editorPath;  // file the open editor is editing
bool g_storiesDirty = false;  // a StoryUpdated event arrived: rebuild items
// Thumbnail texture cache: local path -> cui_texture. cui_image_load
// decodes from disk on every call, so the cache is load-once (capped
// at 64 entries; the oldest entry is evicted). Textures live for the
// process lifetime of the CUI context.
std::map<std::string, cui_texture> g_thumbCache;
// Inspector shared-media request state (live mode): the (chat, tab)
// already requested, and the entries built for the current frame.
int64_t g_sharedRequestedChat = 0;
int g_sharedRequestedTab = -1;
std::vector<fluid::FluidInspectorData::SharedMediaEntry> g_sharedEntries;
// Profiles + settings tranche: the local settings store (loaded from
// ~/.config/telim/settings.conf at startup, saved on change), the
// settings dialog state and the info-pane dialog state.
telim::settings::Store g_settingsStore;
telim::settingsui::SettingsUiState g_settingsUi;
telim::info::InfoState g_infoState;
// Features tranche state (calls, inline bots, tgw, Passport, payments,
// IV, export, statistics pages, WebAuthn). Drawn by draw_features()
// below; opened by the TELIM_DEBUG_* dev overrides in main().
telim::calls::CallsState g_callsState;
telim::webauthn::PasskeyState g_passkeyState;
telim::inline_bots::InlineBotsState g_inlineBotsState;
telim::tgw::TgwState g_tgwState;
telim::passport::PassportState g_passportState;
telim::payments::PaymentState g_paymentState;
telim::iv::IvState g_ivState;
telim::exporter::ExportState g_exportState;
telim::info::StatsPageState g_statsPageState;
// Wallet + News tracks (P3): wallet UI state, News controller + view
// state. Drawn by draw_features() below; opened by the main-menu rows
// (activateMenuRow) and the TELIM_DEBUG_WALLET / TELIM_DEBUG_NEWS
// dev overrides in main().
telim::walletui::WalletUiState g_walletState;
telim::news::NewsController g_news;
telim::newsui::NewsUiState g_newsUi;
// Completion C: live-stream viewer state + its mock/local player.
// Opened by the main-menu "Live Streams" row and the
// TELIM_DEBUG_LIVESTREAM dev override in main().
telim::ui::livestream::LiveStreamState g_liveStream;
telim::ui::livestream::LivePlayer g_livePlayer;
// Stream tranche: the segment feeder driving the live panel (polls
// getGroupCallStreams, fetches segments in time order, appends them
// to the player's growing RangeFile). g_liveMockSource drives it in
// TELIM_DEBUG_LIVESTREAM_SEGMENTS mode with canned TDLib-shaped
// responses; g_liveMockResponses are those replies, queued during the
// feeder tick and routed to the feeder right after (the feeder
// matches them by @extra, which is only assigned once send()
// returns — so a synchronous mock reply cannot be routed inside
// send() itself).
telim::ui::livestream::SegmentFeeder g_liveFeeder;
std::unique_ptr<telim::ui::livestream::MockSegmentSource> g_liveMockSource;
std::vector<Json> g_liveMockResponses;
int64_t g_liveMockExtra = 0;
bool g_liveFeederStarted = false;  // start once per panel opening
bool g_liveMockViewers = false;    // simulate viewer counts in mock mode
bool g_liveEnded = false;          // end-of-stream tail grace finished
int64_t g_liveEndMs = 0;           // when the feeder reported Ended
std::string g_liveTempPath;        // live RangeFile temp file
int g_liveTempCounter = 0;
// Boxes group C: story boxes, reactions settings, star-gift /
// sticker-creator clusters, select-future-owner box. Drawn by
// draw_features() below; opened by the TELIM_DEBUG_STORY_DRAFT /
// TELIM_DEBUG_STORY_PRIVACY / TELIM_DEBUG_REACTIONS_SETTINGS /
// TELIM_DEBUG_STAR_GIFT / TELIM_DEBUG_STICKER_CREATOR /
// TELIM_DEBUG_OWNER dev overrides in main().
telim::boxes_c::BoxesCState g_boxesCState;
int g_statsOpen = 0;         // TELIM_DEBUG_STATS*: 0 none, 1 stats,
// 2 message statistics, 3 revenue statistics
int64_t g_statsMessageId = 0;
int64_t g_statsRevenueChatId = 0;

// ---------------------------------------------------------------- Fluid state
fluid::FluidState g_fluid;
bool g_focusSearch = false;   // Ctrl+K: focus the chat search next frame
float g_lastViewportW = 0;    // split ratios reset from tokens on resize
float g_savedListRatio = -1;  // ratios persisted when they move
float g_savedChatRatio = -1;

// Forward declarations (defined with frame() at the end of the file;
// the rail's menu button calls activateMenuRow).
void activateMenuRow(cui_ctx *ui, const std::string &id);
void handleTrayAction(cui_ctx *ui, const telim::tray::Action &a);
void selectChat(int index);  // defined with the Fluid selection helpers
void openShareBox(int64_t fromChatId, int64_t messageId);
void openDeleteBox(int64_t chatId, int64_t messageId);
void openSharedMediaMessage(int64_t chatId, int tab, int64_t messageId);
void pumpStreamingDownloads();  // media helpers, defined below applyUpdates
void openEditorForPath(const std::string &path);  // media helpers, below

// ---------------------------------------------------------------- live mode state
bool g_mock = false;
bool g_startAttempted = false;
bool g_chatsRequested = false;
bool g_wasReady = false;
char g_phone[64] = "";
char g_code[32] = "";
char g_password[128] = "";
char g_firstName[64] = "";
char g_lastName[64] = "";
telim::Credentials g_creds;  // kept for auth resets (never logged)

// ------------------------------------------------------------- login + shell
// QR-first login (review: intro_start.cpp:34): the welcome screen goes to
// the QR screen; phone is the fallback. The local screen is separate from
// the TDLib auth state: TDLib 1.8.71 has no call to return from
// WaitOtherDeviceConfirmation to WaitPhoneNumber, so going QR -> phone
// after the token arrived uses TdClient::resetAuth() (fresh database).
telim::shell::Shell g_shell;
telim::tray::Tray g_tray;
bool g_trayStarted = false;
bool g_windowIconSet = false;  // _NET_WM_ICON set once from the brand mark
bool g_windowVisible = true;
bool g_firstFrame = true;
bool g_welcomeDone = false;    // user pressed "Start Messaging"
bool g_qrRequested = false;    // requestQrCodeAuthentication sent
bool g_phoneChosen = false;    // user picked the phone fallback
char g_countryCode[8] = "+1";  // dial code for the phone screen
char g_countryName[64] = "United States";
char g_pendingPhone[64] = "";   // phone to submit after a QR->phone reset
bool g_phonePending = false;    // reset done, submit g_pendingPhone next frame
char g_email[128] = "";
bool g_passwordRecoveryMode = false;
char g_recoveryCode[32] = "";
bool g_resetConfirmOpen = false;   // reset-account confirm box
bool g_termsOpen = false;          // terms modal (registration / pushed)
bool g_termsAgreed = false;        // registration terms agreed this run
bool g_termsDeclineOpen = false;   // terms-decline second box
bool g_termsDeleteOpen = false;    // terms-decline delete confirm
bool g_logoutConfirmOpen = false;
char g_passcodeTry[128] = "";
char g_passcodeError[128] = "";
char g_setupEmail[128] = "";
char g_setupEmailCode[32] = "";
char g_setupEmailError[128] = "";
telim::kit::QrCache g_qrCache;
telim::qr::Matrix g_qrMatrix;
std::string g_qrMatrixLink;
int g_codeLength = 5;              // from CodeInfo, default 5
int64_t g_codeDeadline = 0;        // unix time the SMS timeout ends
bool g_callTriggered = false;      // voice-call resend already sent
bool g_codeSubmitted = false;      // a code check is in flight
char g_codeError[128] = "";
// Dev-only (mock mode): TELIM_LOGIN_SCREEN=qr|phone|code|email|password|
// registration renders that login screen with fake data for screenshots.
std::string g_mockLoginScreen;

// Static country data for the phone screen (public dial-code facts,
// re-derived — not copied from tdesktop's countries/ data).
struct Country {
    const char *name;
    const char *code;
};
const Country kCountries[] = {
    {"United States", "+1"}, {"Canada", "+1"}, {"United Kingdom", "+44"},
    {"Germany", "+49"}, {"France", "+33"}, {"Italy", "+39"}, {"Spain", "+34"},
    {"Netherlands", "+31"}, {"Sweden", "+46"}, {"Poland", "+48"},
    {"Ukraine", "+380"}, {"Russia", "+7"}, {"Turkey", "+90"},
    {"Iran", "+98"}, {"India", "+91"}, {"Pakistan", "+92"},
    {"China", "+86"}, {"Japan", "+81"}, {"South Korea", "+82"},
    {"Brazil", "+55"}, {"Mexico", "+52"}, {"Australia", "+61"},
    {"United Arab Emirates", "+971"}, {"Saudi Arabia", "+966"},
    {"Israel", "+972"}, {"Egypt", "+20"}, {"Nigeria", "+234"},
    {"South Africa", "+27"},
};


void text(cui_ctx *ui, const char *s, cui_font font, float size, cui_color color,
          bool nowrap, cui_size width) {
    cui_text_opts o{};
    o.font = font;
    o.size = size;
    o.color = color;
    o.nowrap = nowrap;
    o.width = width;
    cui_text_ex(ui, s, &o);
}

float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

// ------------------------------------------------------- live store (TDLib -> UI)
// The Session (src/data/model.h) owns the store; ApiWrap (src/apiwrap/)
// routes TDLib updates into it and sends requests. This file keeps only
// the UI-side glue: which chat is selected and when to mark it read.

int findChatIndex(int64_t id) {
    const auto &chats = g_session.chats();
    for (int i = 0; i < (int)chats.size(); i++)
        if (chats[i].id == id) return i;
    return -1;
}

void onSelectChatLive(int index) {
    if (g_mock || index < 0 || index >= (int)g_session.chats().size()) return;
    telim::data::Chat *c = g_session.chat(g_session.chats()[index].id);
    if (!c || c->id == 0) return;  // placeholder rows have no live chat
    g_selectedChatId = c->id;
    c->unread = 0;
    if (!c->messages.empty())
        g_api.viewMessages(c->id, {c->messages.back().id}, true);
    if (!c->historyLoaded) {
        c->historyLoaded = true;
        g_api.requestHistory(c->id, 0, 50);
    }
    // Profiles tranche: the inspector shows the full info, the member
    // list and (for channels/groups) the statistics. Request each once
    // per chat; the responses land in Session (PeerFull / members /
    // ChatStatistics) via ApiWrap::handleUpdates.
    if (!g_session.peerFull(c->id)) {
        if (c->kind == "Group" || c->kind == "Channel") {
            if (c->kind == "Group")
                g_api.requestBasicGroupFullInfo(c->id);
            else
                g_api.requestSupergroupFullInfo(c->id);
        } else {
            g_api.requestUserFullInfo(c->id);
        }
    }
    if (c->kind == "Group" || c->kind == "Channel") {
        // Channels (supergroups) use getSupergroupMembers; basic
        // groups get their member list inside basicGroupFullInfo
        // (requested above), so no separate members request.
        if (c->kind == "Channel" && !g_session.membersLoaded(c->id))
            g_api.requestSupergroupMembers(c->id, 0, 200);
        if (!g_session.chatStatistics(c->id))
            g_api.requestChatStatistics(c->id);
    }
}

void applyUpdates(const std::vector<Json> &updates) {
    // Secret-chat create flow: the createNewSecretChat response is a
    // `chat` object carrying our @extra. Remember it for selection
    // once it lands in the Session (updateNewChat may arrive first;
    // the pending-select block below handles the ordering either way).
    if (g_secretCreateExtra != 0) {
        for (const Json &frame : updates) {
            const Json *extra = frame.find("@extra");
            if (!extra || extra->asInt() != g_secretCreateExtra) continue;
            if (frame.tdType() == "chat") {
                const Json *id = frame.find("id");
                if (id) g_pendingSelectChatId = id->asInt();
            }
            g_secretCreateExtra = 0;  // chat response or error: done
            break;
        }
    }
    // Some frames are responses owned by the core-messaging modules,
    // not updates: route them first and keep them out of handleUpdates
    // (which would ignore the pinned `message` response and has no
    // branch for foundMessages / chats).
    std::vector<Json> rest;
    rest.reserve(updates.size());
    for (const Json &frame : updates) {
        if (telim::dialogs::applyGlobalSearchResponse(
                telim::dialogs::globalSearchResults(), g_session, frame))
            continue;
        // Completion tranche: in-chat search + GIF-tab inline results.
        if (telim::completion::applyChatSearchResponse(
                g_historyState.search, g_session, frame))
            continue;
        if (telim::completion::applyGifSearchResponse(g_gifTab, frame))
            continue;
        // Boxes-A: report-box + calendar-jump responses (matched by
        // @extra in their routers; the frames never reach handleUpdates).
        if (telim::completion::applyReportResponse(g_reportBox, frame)) {
            // The server asked for messages: fill the picker choices
            // from the selected chat's window (capped at 10 rows).
            if (g_reportBox.step ==
                    telim::completion::ReportStep::Messages &&
                g_reportBox.messageChoices.empty()) {
                if (const telim::data::Chat *c =
                        g_session.chat(g_selectedChatId)) {
                    for (const auto &m : c->messages) {
                        if (g_reportBox.messageChoices.size() >= 10) break;
                        std::string label = m.text;
                        if (label.size() > 80)
                            label = label.substr(0, 80) + "…";
                        if (label.empty()) label = "(message)";
                        g_reportBox.messageChoices.push_back({m.id, label});
                    }
                    g_reportBox.messageSelected.assign(
                        g_reportBox.messageChoices.size(), false);
                }
            }
            continue;
        }
        if (telim::completion::applyCalendarResponse(
                g_historyState.calendar, frame))
            continue;
        // Boxes-A: pin/unpin echo for the open chat — keep the pinned
        // bar in sync with the message's new state. The Session flag
        // itself is flipped by ApiWrap::handleUpdates below (the frame
        // falls through to `rest`).
        if (frame.tdType() == "updateMessageIsPinned") {
            const Json *cid = frame.find("chat_id");
            const Json *mid = frame.find("message_id");
            const Json *pin = frame.find("is_pinned");
            if (cid && mid && cid->asInt() == g_selectedChatId) {
                bool pinned = pin ? pin->asBool(false) : false;
                if (!pinned &&
                    mid->asInt() == g_historyState.pinnedMessageId) {
                    g_historyState.pinnedMessageId = 0;
                    g_historyState.pinnedText.clear();
                } else if (pinned) {
                    g_historyState.pinnedMessageId = mid->asInt();
                    if (const telim::data::Chat *c =
                            g_session.chat(g_selectedChatId)) {
                        if (const auto *m =
                                telim::history::findMessageInWindow(
                                    *c, mid->asInt()))
                            g_historyState.pinnedText = m->text;
                    }
                    g_historyState.pinnedBarDismissed = false;
                }
            }
        }
        // Boxes-A: the getSavedAnimations response clears the GIF
        // tab's loading flag (the Session list itself is filled by
        // ApiWrap::handleUpdates below — the frame falls through).
        if (g_gifTab.savedPendingExtra != 0 &&
            frame.tdType() == "animations") {
            const Json *extra = frame.find("@extra");
            if (extra && extra->asInt() == g_gifTab.savedPendingExtra)
                g_gifTab.savedPendingExtra = 0;
        }
        // Boxes B tranche: ringtones list, username check,
        // translation result, URL-auth info / URL.
        if (telim::boxesb::applyRingtonesResponse(g_ringtonesBox, frame))
            continue;
        if (telim::boxesb::applyUsernameCheckResponse(g_usernameBox,
                                                      frame))
            continue;
        if (telim::boxesb::applyTranslateResponse(g_translateBox, frame))
            continue;
        if (telim::boxesb::applyUrlAuthResponse(g_urlAuthBox, frame))
            continue;
        // GIF search-bot resolution: the searchPublicChat response for
        // the animation bot username carries the bot's chat id.
        if (g_gifBotRequestExtra != 0) {
            const Json *extra = frame.find("@extra");
            if (extra && extra->asInt() == g_gifBotRequestExtra) {
                if (frame.tdType() == "chat") {
                    if (const Json *id = frame.find("id"))
                        g_gifTab.botUserId = id->asInt();
                }
                g_gifBotRequestExtra = 0;
                continue;
            }
        }
        // Features tranche: call updates go to the calls state machine
        // (updateCall / updateGroupCall / participants / verification).
        // Passport/payment responses are matched by @extra in their own
        // senders (applyPassportResponse / applyPaymentResponse) and are
        // not routed here — live flows are untestable in this sandbox.
        if (telim::calls::applyUpdateCall(g_callsState.activeCall, frame))
            continue;
        if (telim::calls::applyUpdateGroupCall(
                g_callsState.activeGroupCall, frame))
            continue;
        if (telim::calls::applyUpdateGroupCallParticipant(
                g_callsState.activeGroupCall, frame))
            continue;
        if (telim::calls::applyUpdateGroupCallVerificationState(
                g_callsState.activeGroupCall, frame))
            continue;
        // Wallet (P3): TON wallet state/gasless updates and transfer
        // results go to the wallet UI state (journal + tx hash +
        // three-way outcome). Consumed frames never reach
        // handleUpdates.
        if (telim::walletui::applyTonWalletUpdate(g_walletState, frame))
            continue;
        if (telim::walletui::applyTonWalletResponse(g_walletState, frame))
            continue;
        // Stream tranche: the live-stream feeder observes
        // updateGroupCall (viewer count, stream ended) without
        // consuming the frame — the calls state machine still owns
        // it — and consumes getGroupCallStreams /
        // getGroupCallStreamSegment responses matched by @extra.
        g_liveFeeder.observeUpdateGroupCall(frame);
        if (g_liveFeeder.onResponse(frame)) continue;
        int64_t pinnedChatId = g_selectedChatId;
        if (const Json *cid = frame.find("chat_id"))
            pinnedChatId = cid->asInt();
        if (telim::history::applyPinnedMessageResponse(
                g_historyState, pinnedChatId, frame))
            continue;
        rest.push_back(frame);
    }
    if (!rest.empty()) g_api.handleUpdates(rest, g_selectedChatId);
    // Live streaming: deliver newly-landed download ranges to the
    // media viewer's player (see pumpStreamingDownloads).
    pumpStreamingDownloads();
    if (g_selectedChatId != 0) {
        int idx = findChatIndex(g_selectedChatId);
        if (idx >= 0) g_selected = idx;
    }
    // New-chat flow: the chat we asked for has arrived — select it.
    if (g_pendingSelectChatId != 0) {
        int idx = findChatIndex(g_pendingSelectChatId);
        if (idx >= 0) {
            g_pendingSelectChatId = 0;
            selectChat(idx);
            g_fluid.singleShowChat = true;
        }
    }
}

// ------------------------------------------------------------- media helpers (P2)
// Thumbnail texture cache: load once per path (cui_image_load
// decodes from disk on every call). Falls back to the FFmpeg decoder
// for formats CUI cannot load (GIF first frame, WebP, ...).
cui_texture thumbnailTexture(cui_ctx *ui, const std::string &path) {
    if (path.empty()) return 0;
    auto it = g_thumbCache.find(path);
    if (it != g_thumbCache.end()) return it->second;
    if (g_thumbCache.size() >= 64) {
        auto first = g_thumbCache.begin();
        cui_image_destroy(ui, first->second);
        g_thumbCache.erase(first);
    }
    int w = 0, h = 0;
    cui_texture t = cui_image_load(ui, path.c_str(), &w, &h);
    if (!t) {
        telim::media::Image img;
        if (telim::media::decodeImageFile(path, img))
            t = cui_image_create(ui, img.w, img.h, img.rgba.data());
    }
    if (t) g_thumbCache[path] = t;
    return t;
}

// History thumbnail callback: the message's thumbnail file first,
// the main file when there is none.
cui_texture historyThumbnail(cui_ctx *ui, const telim::data::Message &m) {
    std::string path;
    if (!m.media.thumbLocalPath.empty()) path = m.media.thumbLocalPath;
    else if (m.media.isLocal) path = m.media.localPath;
    return thumbnailTexture(ui, path);
}

void openViewerForMessage(const telim::data::Message &m) {
    std::vector<telim::ui::mediaviewer::ViewerItem> album;
    int index = 0;
    if (const telim::data::Chat *c = g_session.chat(m.chatId)) {
        for (const auto &msg : c->messages) {
            if (!msg.hasMedia()) continue;
            if (msg.id == m.id) index = (int)album.size();
            album.push_back(telim::ui::mediaviewer::fromMessage(msg));
        }
    }
    if (album.empty())
        album.push_back(telim::ui::mediaviewer::fromMessage(m));
    g_viewer.onForward = [](int64_t, int64_t messageId) {
        openShareBox(g_selectedChatId, messageId);
    };
    g_viewer.onDelete = [](int64_t, int64_t messageId) {
        openDeleteBox(g_selectedChatId, messageId);
    };
    g_viewer.onGoToMessage = [](int64_t chatId, int64_t) {
        int idx = findChatIndex(chatId);
        if (idx >= 0) selectChat(idx);
        telim::ui::mediaviewer::closeViewer(g_viewer);
    };
    g_viewer.onEdit = [](const telim::ui::mediaviewer::ViewerItem &item) {
        openEditorForPath(item.path);
    };
    if (!g_mock && m.media.fileId != 0) {
        // Live streaming: the fetch handler issues downloadFile for
        // the range; pumpStreamingDownloads() (below) reads the
        // landed bytes out of the TDLib cache file and delivers them
        // to the player. Mock mode opens local files directly.
        int32_t fid = m.media.fileId;
        g_viewer.fetchFn = [fid](int64_t offset, int64_t limit,
                                 int32_t priority) {
            g_api.files().downloadFile(fid, priority, offset, limit, false);
        };
    } else {
        g_viewer.fetchFn = nullptr;
    }
    telim::ui::mediaviewer::openViewer(
        g_viewer, telim::ui::mediaviewer::fromMessage(m), std::move(album),
        index);
}

void playVoiceMessage(const telim::data::Message &m) {
    if (!m.media.isLocal || m.media.localPath.empty()) {
        if (!g_mock && m.media.fileId != 0)
            g_api.files().downloadFile(m.media.fileId, 16, 0, 0, false);
        return;
    }
    if (m.isAudio()) {
        // Songs play through the player bar: the queue is this chat's
        // audio messages, starting at this one.
        std::vector<telim::ui::playerbar::TrackItem> queue;
        int start = 0;
        if (const telim::data::Chat *c = g_session.chat(m.chatId)) {
            for (const auto &msg : c->messages) {
                if (!msg.isAudio() || !msg.media.isLocal) continue;
                if (msg.id == m.id) start = (int)queue.size();
                telim::ui::playerbar::TrackItem t;
                t.title = msg.media.fileName.empty()
                              ? (msg.media.title.empty() ? "Audio"
                                                        : msg.media.title)
                              : msg.media.fileName;
                t.artist = msg.media.performer;
                t.path = msg.media.localPath;
                t.chatId = msg.chatId;
                t.messageId = msg.id;
                t.duration = msg.media.duration;
                t.fileId = msg.media.fileId;
                queue.push_back(t);
            }
        }
        if (queue.empty()) {
            telim::ui::playerbar::TrackItem t;
            t.title = m.media.fileName;
            t.artist = m.media.performer;
            t.path = m.media.localPath;
            t.chatId = m.chatId;
            t.messageId = m.id;
            t.duration = m.media.duration;
            queue.push_back(t);
        }
        telim::ui::playerbar::playQueue(g_playerBar, std::move(queue),
                                        start, g_audio);
    } else {
        telim::media::TrackInfo info;
        info.title = "Voice message";
        info.duration = m.media.duration;
        info.messageId = m.id;
        info.chatId = m.chatId;
        g_audio.playFile(telim::media::AudioSlot::Voice, m.media.localPath,
                         info, 0);
    }
}

void downloadMessageMedia(const telim::data::Message &m) {
    if (g_mock) return;  // mock files are already local
    if (m.media.fileId != 0)
        g_api.files().downloadFile(m.media.fileId, 16, 0, 0, false);
}

// Live range watcher: TDLib's downloadFile(offset, limit) writes the
// range into the cache file, but the JSON `file` object only reports
// the contiguous downloaded prefix (downloaded_prefix_size) — not
// which ranges landed. A range is delivered to the player once the
// prefix covers its end; ranges beyond the prefix stay in flight and
// the player shows its waiting spinner meanwhile. This is the
// documented limitation of range-priority loading over TDLib
// (streaming.h): out-of-order ranges wait for the prefix to catch up.
void pumpStreamingDownloads() {
    if (g_mock || !g_viewer.player || g_viewer.item.isLocal) return;
    const telim::data::Session::FileProgress *prog =
        g_session.fileProgress(g_viewer.item.fileId);
    if (!prog || prog->localPath.empty()) return;
    for (const auto &r : g_viewer.player->inFlightRanges()) {
        if (prog->downloadedPrefixSize < r.end) continue;
        std::ifstream in(prog->localPath, std::ios::binary);
        if (!in) continue;
        in.seekg(r.begin);
        std::vector<uint8_t> bytes((size_t)r.size());
        in.read(reinterpret_cast<char *>(bytes.data()),
                (std::streamsize)bytes.size());
        if (in.gcount() != (std::streamsize)bytes.size()) continue;
        g_viewer.player->deliverRange(r.begin, bytes.data(), bytes.size());
    }
}

// Live-stream segment pump (Stream tranche): drives the feeder once
// per frame while the live panel is open. Called from frame() next to
// the panel draw. The feeder tick sends requests; mock replies are
// queued during the tick and routed right after (see the
// g_liveMockResponses note at the globals); a resync restarts the
// player on a fresh temp file before the feeder continues.
void pumpLiveStream() {
    using telim::ui::livestream::FeederState;
    using telim::ui::livestream::SegmentFeeder;
    if (!g_liveStream.open) {
        if (g_liveFeederStarted ||
            g_liveFeeder.state() != FeederState::Idle) {
            g_liveFeeder.stop();
            g_livePlayer.close();
            g_liveMockSource.reset();
            g_liveMockResponses.clear();
            g_liveFeederStarted = false;
            g_liveMockViewers = false;
            g_liveEnded = false;
            g_liveEndMs = 0;
            if (!g_liveTempPath.empty()) {
                std::error_code ec;
                std::filesystem::remove(g_liveTempPath, ec);
                g_liveTempPath.clear();
            }
        }
        return;
    }
    if (!g_liveStream.isSegmentTransport()) return;
    // Start the feeder once per panel opening.
    if (!g_liveFeederStarted) {
        g_liveFeederStarted = true;
        g_liveFeeder.setDeliverFn(
            [](int64_t offset, const uint8_t *data, size_t size) {
                g_livePlayer.appendLiveBytes(offset, data, size);
            });
        if (g_liveStream.groupCallId > 0) {
            if (!g_liveTempPath.empty()) {
                std::error_code ec;
                std::filesystem::remove(g_liveTempPath, ec);
            }
            g_liveTempPath =
                std::filesystem::temp_directory_path().string() +
                "/telim-live-" +
                std::to_string(g_liveTempCounter++) + ".bin";
            if (!g_livePlayer.openLiveStream(g_liveTempPath)) {
                g_liveStream.statusLine = "Could not open the live player.";
                g_liveFeeder.stop();
                return;
            }
            // Autoplay: a live stream is expected to play on open.
            // The player only accepts play() once Ready, so the pump
            // re-asserts it below when the decoders have opened.
            g_liveStream.playing = true;
            g_liveFeeder.start(g_liveStream.groupCallId);
        } else {
            // No call id (e.g. the menu placeholder): the feeder
            // reports honestly and stays Idle.
            g_liveFeeder.start(0);
        }
    }
    // Wall-clock ms for the feeder (same domain the mock source was
    // begun in).
    int64_t nowMs =
        (int64_t)std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count();
    SegmentFeeder::SendFn send = [&](const Json &req) -> int64_t {
        if (g_liveMockSource) {
            int64_t extra = ++g_liveMockExtra;
            Json resp;
            std::string type = req.tdType();
            if (type == "getGroupCallStreams") {
                resp = g_liveMockSource->streamsResponse(nowMs);
            } else if (type == "getGroupCallStreamSegment") {
                const Json *to = req.find("time_offset");
                std::optional<Json> seg =
                    to ? g_liveMockSource->segmentResponse(to->asInt(),
                                                           nowMs)
                       : std::nullopt;
                if (seg) {
                    resp = *seg;
                } else {
                    // Not recorded yet / dropped: empty Data — the
                    // feeder treats it as a gap (retry, then resync).
                    resp = Json::makeObj();
                    resp.set("@type", Json::makeStr("data"));
                    resp.set("data", Json::makeStr(""));
                }
            } else {
                return 0;  // not a request the mock answers
            }
            resp.set("@extra", Json::makeInt(extra));
            g_liveMockResponses.push_back(std::move(resp));
            return extra;
        }
        if (!g_td.available()) return 0;
        return g_td.send(req);
    };
    g_liveFeeder.tick(nowMs, send);
    // Drain the mock replies queued during the tick.
    for (const Json &resp : g_liveMockResponses)
        g_liveFeeder.onResponse(resp);
    g_liveMockResponses.clear();
    // Resync: restart the player on a fresh temp file, then let the
    // feeder re-deliver the cached init and continue at the edge.
    // The user's play/pause choice survives the restart.
    if (g_liveFeeder.resyncRequested()) {
        bool wasPlaying = g_liveStream.playing;
        g_livePlayer.close();
        if (!g_liveTempPath.empty()) {
            std::error_code ec;
            std::filesystem::remove(g_liveTempPath, ec);
        }
        g_liveTempPath =
            std::filesystem::temp_directory_path().string() +
            "/telim-live-" + std::to_string(g_liveTempCounter++) + ".bin";
        if (g_livePlayer.openLiveStream(g_liveTempPath))
            g_liveStream.playing = wasPlaying;
        else
            g_liveStream.playing = false;
        g_liveFeeder.acknowledgeResync();
    }
    // The player only accepts play() once its decoders have opened
    // (Ready); re-assert autoplay / the user's Play choice here.
    if (g_livePlayer.player && g_liveStream.playing &&
        !g_livePlayer.player->playing() &&
        g_livePlayer.player->stage() ==
            telim::media::StreamStage::Ready)
        g_livePlayer.player->play();
    // Sync feeder state into the panel.
    g_liveStream.statusLine = g_liveFeeder.statusText();
    if (g_liveFeeder.viewerCount() >= 0)
        g_liveStream.setViewerCount(g_liveFeeder.viewerCount());
    if (g_liveMockViewers) {
        // Mock viewer counts drift a little so the label visibly
        // updates while the mock stream plays.
        int64_t slot = nowMs / 2000;
        g_liveStream.setViewerCount(128 + (int32_t)(slot % 7) - 3);
    }
    if (g_liveFeeder.streamEnded()) {
        g_liveStream.streamEnded = true;
        // Mark the temp file complete so the decoders can play the
        // buffered tail, then pause once the tail has had a chance
        // to decode (2 s grace) instead of freezing mid-stream.
        if (!g_liveEnded) {
            g_liveEnded = true;
            g_liveEndMs = nowMs;
            if (g_livePlayer.player) g_livePlayer.player->finishLiveStream();
        }
        if (nowMs - g_liveEndMs >= 2000) {
            if (g_livePlayer.player) g_livePlayer.player->pause();
            g_liveStream.playing = false;
        }
    }
}

void openStoriesForChat(int64_t chatId) {
    const telim::data::Chat *chat = g_session.chat(chatId);
    std::string name = chat ? chat->title : "";
    std::vector<telim::ui::stories::StoryItem> items;
    for (const auto &s : g_session.storiesForChat(chatId)) {
        telim::ui::stories::StoryItem it;
        it.id = s.id;
        it.chatId = chatId;
        it.posterName = name;
        it.mediaKind = s.mediaKind == "Video" ? "video" : "photo";
        it.path = s.localPath;
        it.caption = s.caption;
        it.width = s.width;
        it.height = s.height;
        it.duration = s.duration;
        it.isLocal = s.isLocal;
        it.isRead = s.isRead;
        it.expiresAt = s.expiresAt;
        it.fileId = s.fileId;
        it.size = s.size;
        it.canBeReplied = true;
        items.push_back(it);
    }
    if (items.empty()) return;  // no active stories: no viewer, no toast spam
    if (!g_mock) {
        // Fetch the full story media for items that are header-only.
        for (const auto &it : items)
            if (!it.isLocal) g_api.requestStory(chatId, it.id);
    }
    telim::ui::stories::openStories(g_stories, std::move(items), 0);
}

// Rebuild the stories viewer's items from the Session (after a
// StoryUpdated event: a getStory response landed). Keeps the index.
void refreshStoriesItems() {
    if (!g_stories.open || g_stories.stories.empty()) return;
    int64_t chatId = g_stories.stories[0].chatId;
    int index = g_stories.index;
    const telim::data::Chat *chat = g_session.chat(chatId);
    std::string name = chat ? chat->title : "";
    std::vector<telim::ui::stories::StoryItem> items;
    for (const auto &s : g_session.storiesForChat(chatId)) {
        telim::ui::stories::StoryItem it;
        it.id = s.id;
        it.chatId = chatId;
        it.posterName = name;
        it.mediaKind = s.mediaKind == "Video" ? "video" : "photo";
        it.path = s.localPath;
        it.caption = s.caption;
        it.width = s.width;
        it.height = s.height;
        it.duration = s.duration;
        it.isLocal = s.isLocal;
        it.isRead = s.isRead;
        it.expiresAt = s.expiresAt;
        it.fileId = s.fileId;
        it.size = s.size;
        it.canBeReplied = true;
        items.push_back(it);
    }
    if (items.empty()) return;
    g_stories.stories = std::move(items);
    if (index >= (int)g_stories.stories.size()) index = 0;
    g_stories.index = index;
    g_stories.loaded = false;
    g_stories.error.clear();
}

// Inspector shared-media entries for one (chat, tab). Live mode
// requests the tab once per (chat, tab) and reads
// Session::sharedMedia; mock mode filters the chat window.
void buildInspectorSharedMedia(cui_ctx *ui, int64_t chatId, int tab) {
    g_sharedEntries.clear();
    auto addEntry = [&](const telim::data::Message &m) {
        fluid::FluidInspectorData::SharedMediaEntry e;
        e.messageId = m.id;
        e.kind = m.media.kind;
        e.title = m.media.fileName.empty()
                      ? (m.media.caption.empty() ? m.media.kind
                                                 : m.media.caption)
                      : m.media.fileName;
        e.localPath = m.media.localPath;
        e.isLocal = m.media.isLocal;
        e.size = m.media.size;
        e.duration = m.media.duration;
        std::string thumbPath = !m.media.thumbLocalPath.empty()
                                    ? m.media.thumbLocalPath
                                    : (m.media.isLocal ? m.media.localPath
                                                       : std::string());
        if (m.isPhoto() || m.isVideo())
            e.thumb = thumbnailTexture(ui, thumbPath);
        g_sharedEntries.push_back(std::move(e));
    };
    if (g_mock) {
        const telim::data::Chat *chat = g_session.chat(chatId);
        if (!chat) return;
        for (const auto &m : chat->messages) {
            if (!m.hasMedia()) continue;
            bool match =
                (tab == 0 && (m.isPhoto() || m.isVideo())) ||
                (tab == 1 && m.media.kind == "document") ||
                (tab == 2 && false) ||  // links: no URL messages in mock
                (tab == 3 && m.isVoice());
            if (match) addEntry(m);
        }
        return;
    }
    if (g_sharedRequestedChat != chatId || g_sharedRequestedTab != tab) {
        g_sharedRequestedChat = chatId;
        g_sharedRequestedTab = tab;
        g_api.requestSharedMedia(chatId, tab, 50);
    }
    for (const auto &m : g_session.sharedMedia(chatId, tab)) addEntry(m);
}

// Build the inspector data for a chat (profiles tranche): profile
// details from PeerFull, inline members (capped at 5) from the
// Session member list, mute state from the chat, shared media for
// the active tab.
fluid::FluidInspectorData buildInspectorData(cui_ctx *ui,
                                             const telim::data::Chat &chat) {
    fluid::FluidInspectorData d;
    d.title = chat.title.c_str();
    d.kind = chat.kind.c_str();
    d.status = chat.status.c_str();
    d.avatarName = chat.title.c_str();
    d.hasChat = true;
    buildInspectorSharedMedia(ui, chat.id, g_fluid.inspectorTab);
    d.sharedMedia = &g_sharedEntries;
    d.sharedMediaLoading =
        !g_mock &&
        !g_session.sharedMediaLoaded(chat.id, g_fluid.inspectorTab);
    const telim::data::PeerFull *full = g_session.peerFull(chat.id);
    if (full) {
        d.details = full->bio.c_str();
        if (!full->usernames.empty())
            d.username = full->usernames.front().c_str();
        // Admin/creator: the mock marks group chats as manageable.
        d.canManage = g_mock && (chat.kind == "Group" ||
                                 chat.kind == "Channel");
    }
    d.isMuted = chat.mute == telim::data::Chat::Mute::Muted;
    // Inline members (info.md §2.2, kMembersInlineMax = 5).
    static std::vector<telim::data::Member> inlineMembers;
    inlineMembers = telim::profile::inlineMembers(g_session.members(chat.id));
    d.inlineMembers = &inlineMembers;
    d.memberTotalCount = (int)g_session.memberTotalCount(chat.id);
    return d;
}

// Act on the inspector's click reports (profiles tranche).
void handleInspectorClicks(cui_ctx *ui, const fluid::FluidInspectorData &d,
                           const telim::data::Chat &chat) {
    if (d.clickedSharedMediaId != 0)
        openSharedMediaMessage(chat.id, g_fluid.inspectorTab,
                               d.clickedSharedMediaId);
    if (d.clickedMute) {
        bool muted = chat.mute == telim::data::Chat::Mute::Muted;
        if (g_mock) {
            if (telim::data::Chat *sel = g_session.chat(chat.id))
                sel->mute = muted ? telim::data::Chat::Mute::Unmuted
                                  : telim::data::Chat::Mute::Muted;
        } else {
            g_api.setChatMute(chat.id, !muted);
        }
    }
    if (d.clickedCall) {
        // Calls are the P3 track — the action row reports the tap.
        cui_toast_ex(ui, "Calls arrive in the P3 track", nullptr);
    }
    if (d.clickedManage) {
        telim::info::openPane(g_infoState, telim::info::Pane::Members,
                              chat.id);
    }
    if (d.clickedMore) {
        // "More" opens the full profile as the Members pane's parent —
        // the full panes live in the info dialogs.
        telim::info::openPane(g_infoState, telim::info::Pane::Members,
                              chat.id);
    }
    if (d.clickedInfoPane != 0) {
        telim::info::Pane pane = telim::info::Pane::None;
        switch (d.clickedInfoPane) {
            case 1: pane = telim::info::Pane::Members; break;
            case 2: pane = telim::info::Pane::Stories; break;
            case 3: pane = telim::info::Pane::Gifts; break;
            case 4: pane = telim::info::Pane::Statistics; break;
            case 5: pane = telim::info::Pane::Requests; break;
            case 6: pane = telim::info::Pane::Downloads; break;
            default: break;
        }
        if (pane != telim::info::Pane::None)
            telim::info::openPane(g_infoState, pane, chat.id);
    }
}

// Open the viewer for a shared-media entry the inspector reported
// as clicked. Live mode looks the message up in
// Session::sharedMedia; mock mode looks it up in the chat window.
void openSharedMediaMessage(int64_t chatId, int tab, int64_t messageId) {
    if (!g_mock) {
        for (const auto &m : g_session.sharedMedia(chatId, tab)) {
            if (m.id == messageId) {
                openViewerForMessage(m);
                return;
            }
        }
        return;
    }
    if (const telim::data::Chat *c = g_session.chat(chatId)) {
        for (const auto &m : c->messages) {
            if (m.id == messageId) {
                openViewerForMessage(m);
                return;
            }
        }
    }
}

// Open the photo editor for a local image file.
void openEditorForPath(const std::string &path) {
    telim::media::MediaInfo info = telim::media::probeFile(path);
    telim::media::Image img;
    if (!telim::media::decodeImageFile(path, img)) return;
    telim::editor::Image eimg;
    eimg.w = img.w;
    eimg.h = img.h;
    eimg.rgba = std::move(img.rgba);
    if (info.kind == telim::media::MediaKind::Video &&
        info.durationSeconds > 0) {
        // Video editor (editor.md §2.5): first frame as the canvas
        // plus the video/audio timelines; trim is exported on Done
        // by handleEditorOverlay().
        std::error_code ec;
        int64_t bytes = (int64_t)std::filesystem::file_size(path, ec);
        std::vector<float> peaks;
        if (info.hasAudio) peaks = telim::media::waveformPeaks(path);
        g_editor = telim::editor::makeVideoEditorState(
            eimg, info.durationSeconds, peaks, ec ? 0 : bytes);
    } else {
        g_editor = telim::editor::makeEditorState(eimg);
    }
    g_editor->hasSaveButton = true;
    g_editorPath = path;
}

void restartClient() {
    g_td.stop();
    g_startAttempted = false;
    g_chatsRequested = false;
    g_wasReady = false;
    g_session.clear();
    g_selected = 0;
    g_selectedChatId = 0;
    g_code[0] = '\0';
    g_password[0] = '\0';
}

// ------------------------------------------------- multi-account (Completion B)
// Each account has its own TDLib data dir (main-session.md §5.1: one
// TDLib client per account; switching is Telim-side client/session
// management). Switching stops the current client, clears the Session,
// and starts a fresh client on the new account's dir; dialogs/history
// reload from the new session's updates.
void clearLiveState();  // defined below (login section)
void startClientForAccount(const telim::accounts::Account &acc) {
    g_td.stop();
    clearLiveState();  // drops session + selection + request flags
    g_selected = 0;
    g_selectedChatId = 0;
    g_code[0] = '\0';
    g_password[0] = '\0';
    g_startAttempted = true;
    g_td.start(g_creds, acc.dataDir);
}

bool switchAccount(const std::string &id) {
    const telim::accounts::Account *acc = g_accounts.account(id);
    if (!acc) return false;
    if (g_accounts.activeId() == id) return true;
    g_accounts.setActive(id);
    if (g_mock) {
        // Mock mode: no client to restart; reseed the mock chats under
        // the new account.
        clearLiveState();
        g_selected = 0;
        g_selectedChatId = 0;
        seedMockData();
        return true;
    }
    if (!g_creds.present) return true;  // no login yet; dir applies on start
    startClientForAccount(*acc);
    return true;
}

// ------------------------------------------------------- Fluid selection/drafts
void clearLiveState();  // defined below (login section); used by the titlebar

bool chatMatchesFilter(const telim::data::Chat &c, fluid::ChatFilter f) {
    using fluid::ChatFilter;
    switch (f) {
        case ChatFilter::All: return true;
        case ChatFilter::Unread: return c.unread > 0;
        case ChatFilter::Groups: return c.kind == "Group";
        case ChatFilter::Channels: return c.kind == "Channel";
        case ChatFilter::Personal: return c.kind == "Chat";
        case ChatFilter::Bots: return c.kind == "Bot";
        case ChatFilter::Saved: return c.kind == "Saved";
        case ChatFilter::Archive: return c.archived;  // model carries it now
    }
    return true;
}

int unreadForFilter(fluid::ChatFilter f) {
    int total = 0;
    for (const telim::data::Chat &c : g_session.chats())
        if (chatMatchesFilter(c, f)) total += c.unread;
    return total;
}

void selectChat(int index) {
    if (index < 0 || index >= (int)g_session.chats().size() || index == g_selected) return;
    g_shell.noteActivity();  // auto-lock idle timer
    // Drafts are parked/restored by the history module through the
    // Session (per-chat Local drafts); this function only moves the
    // selection.
    g_selected = index;
    g_selectedChatId = g_session.chats()[index].id;
    if (telim::data::Chat *sel = g_session.chat(g_selectedChatId))
        sel->unread = 0;
    if (!g_mock) onSelectChatLive(index);
}

void toggleInspector() {
    g_fluid.inspectorOpen = !g_fluid.inspectorOpen;
    g_fluid.save();
}

// Map the rail filter (g_fluid.filter) into the dialogs module state
// when it changes. Tabs All/Unread/Groups/Channels map to DialogsTab;
// Personal/Bots/Saved map to a kind filter; Archive lists archived
// chats as the main list. Tab clicks inside the module persist until
// the rail filter moves again.
void syncDialogsFilter() {
    using fluid::ChatFilter;
    if (g_dialogsFilterSynced && g_fluid.filter == g_lastSyncedFilter)
        return;
    g_dialogsFilterSynced = true;
    g_lastSyncedFilter = g_fluid.filter;
    g_dialogsState.showArchiveOnly = false;
    g_dialogsState.kindFilter.clear();
    switch (g_fluid.filter) {
        case ChatFilter::All:
            g_dialogsState.tab = telim::dialogs::DialogsTab::All;
            break;
        case ChatFilter::Unread:
            g_dialogsState.tab = telim::dialogs::DialogsTab::Unread;
            break;
        case ChatFilter::Groups:
            g_dialogsState.tab = telim::dialogs::DialogsTab::Groups;
            break;
        case ChatFilter::Channels:
            g_dialogsState.tab = telim::dialogs::DialogsTab::Channels;
            break;
        case ChatFilter::Personal:
            g_dialogsState.tab = telim::dialogs::DialogsTab::All;
            g_dialogsState.kindFilter = "Chat";
            break;
        case ChatFilter::Bots:
            g_dialogsState.tab = telim::dialogs::DialogsTab::All;
            g_dialogsState.kindFilter = "Bot";
            break;
        case ChatFilter::Saved:
            g_dialogsState.tab = telim::dialogs::DialogsTab::All;
            g_dialogsState.kindFilter = "Saved";
            break;
        case ChatFilter::Archive:
            g_dialogsState.tab = telim::dialogs::DialogsTab::All;
            g_dialogsState.showArchiveOnly = true;
            break;
    }
}

// Send text, live or mock. Live: ApiWrap::sendText inserts the local
// echo first (foundation contract). Mock: append a sent message to the
// Session locally only (the old composer path, kept for --mock).
// Fresh ids for mock-mode messages created locally (mock sends and
// mock forwards). TDLib ids are positive; 1000+ never collides with
// the seeded mock ids (1..6) or with 0 ("no message" —
// findMessageInWindow refuses it and the model ignores it).
int64_t nextMockMsgId() {
    static int64_t next = 1000;
    return ++next;
}

void sendTextOrMock(int64_t chatId, const std::string &text,
                    int64_t replyToId,
                    const telim::SendOptions &extra = telim::SendOptions()) {
    if (text.empty() || chatId == 0) return;
    if (!g_mock) {
        telim::SendOptions opts = extra;
        opts.replyToMessageId = replyToId;
        g_api.sendText(chatId, text, opts);
        return;
    }
    // Mock mode cannot schedule or send silently: scheduling needs the
    // server, and silent is a server-side flag. Say so instead of
    // pretending the message was scheduled.
    if (extra.scheduleDate != 0 || extra.sendWhenOnline) {
        // The caller (schedule picker) already toasts; nothing is sent.
        return;
    }
    telim::data::Message m;
    m.id = nextMockMsgId();
    m.text = text;
    m.mine = true;
    m.date = (int64_t)std::time(nullptr);
    m.status = telim::data::Message::Status::Sent;
    m.replyToId = replyToId;
    g_session.addMessage(chatId, m);
}

// Execute one chat context-menu action (menu::MenuAction), returned by
// the dialogs module. Archive can never arrive (the item is disabled)
// but is handled defensively.
void executeChatMenuAction(cui_ctx *ui, int action, int64_t chatId) {
    using telim::menu::MenuAction;
    telim::data::Chat *chat = g_session.chat(chatId);
    if (!chat) return;
    auto act = static_cast<MenuAction>(action);
    switch (act) {
        case MenuAction::kMute:
        case MenuAction::kMuteForever:
        case MenuAction::kMute1Hour:
        case MenuAction::kMute8Hours:
        case MenuAction::kMute2Days: {
            int64_t seconds = telim::menu::muteActionSeconds(act);
            if (g_mock) {
                cui_toast_ex(ui, "Muting needs a live connection", nullptr);
                return;
            }
            g_api.setChatMute(chatId, seconds);
            chat->mute = telim::data::Chat::Mute::Muted;
            cui_toast_ex(ui, "Chat muted", nullptr);
            break;
        }
        case MenuAction::kMuteCustom:
            // "Mute for…" — the duration picker (presets + custom).
            // The choice is executed in drawOverlayBoxes.
            g_mutePicker = telim::completion::MutePickerState{};
            g_mutePicker.open = true;
            g_mutePicker.chatId = chatId;
            break;
        case MenuAction::kUnmute:
        case MenuAction::kUnmuteAction:
            if (!g_mock) g_api.setChatMute(chatId, 0);
            chat->mute = telim::data::Chat::Mute::Unmuted;
            cui_toast_ex(ui, "Chat unmuted", nullptr);
            break;
        case MenuAction::kMarkRead:
            if (!g_mock && !chat->messages.empty())
                g_api.viewMessages(chatId, {chat->messages.back().id}, true);
            chat->unread = 0;
            chat->unreadMentions = 0;
            chat->unreadReactions = 0;
            chat->unreadPollVotes = 0;
            break;
        case MenuAction::kPin:
            if (!g_mock) g_api.toggleChatIsPinned(chatId, true);
            chat->pinned = true;
            break;
        case MenuAction::kUnpin:
            if (!g_mock) g_api.toggleChatIsPinned(chatId, false);
            chat->pinned = false;
            break;
        case MenuAction::kArchive: {
            const char *reason = telim::menu::disabledReason(
                telim::menu::chatContextMenu(*chat), MenuAction::kArchive);
            cui_toast_ex(ui,
                         reason ? reason : "Archiving is not available",
                         nullptr);
            break;
        }
        case MenuAction::kCloseSecretChat: {
            // Secret chat close: confirm first (the chat and its
            // messages are gone on this device). The confirm box is
            // drawn by drawOverlayBoxes; the close itself happens
            // there, after the user confirms.
            if (chat->isSecret()) {
                g_closeSecretChatId = chatId;
                g_closeSecretConfirmOpen = true;
            }
            break;
        }
        default:
            break;
    }
}

// Completion tranche helpers: open the share box (forward), the
// delete box (revoke choice), and the reaction picker for one message.
void openShareBox(int64_t fromChatId, int64_t messageId) {
    g_shareBox = telim::completion::ShareState{};
    g_shareBox.open = true;
    g_shareBox.fromChatId = fromChatId;
    g_shareBox.messageId = messageId;
}

void openDeleteBox(int64_t chatId, int64_t messageId) {
    g_deleteBox = telim::completion::DeleteMessageState{};
    g_deleteBox.open = true;
    g_deleteBox.chatId = chatId;
    g_deleteBox.messageId = messageId;
    bool mine = false;
    if (const telim::data::Chat *c = g_session.chat(chatId)) {
        if (const telim::data::Message *m =
                telim::history::findMessageInWindow(*c, messageId))
            mine = m->mine;
    }
    g_deleteBox.mine = mine;
    // Delete-for-everyone is offered for the user's own messages; for
    // others' messages the model carries no admin rights, so the
    // checkbox is hidden and the delete is for-self only.
    g_deleteBox.revoke = mine;
    g_deleteBox.revokeOffered = mine;
}

// Boxes-A: open the report box for one message. Live: the first
// reportChat is issued by drawOverlayBoxes (requestSent == false).
// Mock: there is no server, so the box is seeded with mock reason
// options (labelled by the mock flow) and the submits below advance
// it through canned steps instead of calling TDLib.
void openReportBox(int64_t chatId, int64_t messageId) {
    g_reportBox = telim::completion::ReportBoxState{};
    g_reportBox.open = true;
    g_reportBox.chatId = chatId;
    g_reportBox.messageIds = {messageId};
    if (g_mock) {
        g_reportBox.title = "Why are you reporting this? (MOCK)";
        g_reportBox.options = {
            {"mock-spam", "Spam"},
            {"mock-violence", "Violence"},
            {"mock-other", "Other"},
        };
        g_reportBox.requestSent = true;
    }
}

// Boxes-A (mock only): advance the report box one canned step, in
// place of a server ReportChatResult. Options -> Text (details
// required) -> Done; Messages -> Done.
void mockAdvanceReport() {
    using telim::completion::ReportStep;
    if (g_reportBox.step == ReportStep::Options) {
        g_reportBox.step = ReportStep::Text;
        g_reportBox.textOptional = false;
        g_reportBox.details[0] = '\0';
        g_reportBox.detailsError = false;
    } else if (g_reportBox.step == ReportStep::Text ||
               g_reportBox.step == ReportStep::Messages) {
        g_reportBox.step = ReportStep::Done;
    }
}

// Boxes-A: open the unpin confirm box for one message.
void openUnpinBox(int64_t chatId, int64_t messageId) {
    g_unpinBox = telim::completion::UnpinMessageState{};
    g_unpinBox.open = true;
    g_unpinBox.chatId = chatId;
    g_unpinBox.messageId = messageId;
}

// Execute one message context-menu action (menu::MenuAction), returned
// by the history module. Forward opens the share box; Edit arms the
// composer's edit mode; Delete opens the delete box (drawn by
// drawOverlayBoxes); React opens the reaction picker; Pin opens the
// pin-message confirm box.
void executeMessageMenuAction(cui_ctx *ui, int action, int64_t chatId,
                              int64_t messageId) {
    using telim::menu::MenuAction;
    auto act = static_cast<MenuAction>(action);
    switch (act) {
        case MenuAction::kReply:
            g_historyState.replyToId = messageId;
            break;
        case MenuAction::kForward:
            openShareBox(chatId, messageId);
            break;
        case MenuAction::kCopy: {
            const telim::data::Message *m = nullptr;
            if (const telim::data::Chat *c = g_session.chat(chatId))
                m = telim::history::findMessageInWindow(*c, messageId);
            if (m && !m->text.empty()) {
                cui_set_clipboard_text(ui, m->text.c_str());
                cui_toast_ex(ui, "Copied", nullptr);
            }
            break;
        }
        case MenuAction::kEdit: {
            const telim::data::Message *m = nullptr;
            if (const telim::data::Chat *c = g_session.chat(chatId))
                m = telim::history::findMessageInWindow(*c, messageId);
            if (!m) break;
            // Stash the composer's current draft before loading the
            // message text (profiles tranche polish: cancel restores
            // the pre-edit draft, not the edited text).
            telim::history::beginEditDraft(g_historyState, chatId,
                                           messageId, m->text);
            break;
        }
        case MenuAction::kDelete:
            openDeleteBox(chatId, messageId);
            break;
        case MenuAction::kReact: {
            // Open the quick-reaction picker for this message. The
            // picker's choice is executed in drawOverlayBoxes (live:
            // add/removeMessageReaction + optimistic local update;
            // mock: local update only).
            g_reactPicker = telim::completion::ReactionPickerState{};
            g_reactPicker.open = true;
            g_reactPicker.chatId = chatId;
            g_reactPicker.messageId = messageId;
            if (const telim::data::Chat *c = g_session.chat(chatId)) {
                if (const telim::data::Message *m =
                        telim::history::findMessageInWindow(*c, messageId)) {
                    for (const telim::data::Message::Reaction &r :
                         m->reactions)
                        if (r.mine) g_reactPicker.mineEmoji.push_back(r.emoji);
                }
            }
            break;
        }
        case MenuAction::kPinMessage:
            g_pinBox = telim::completion::PinMessageState{};
            g_pinBox.open = true;
            g_pinBox.chatId = chatId;
            g_pinBox.messageId = messageId;
            break;
        case MenuAction::kUnpinMessage:  // boxes-A
            openUnpinBox(chatId, messageId);
            break;
        case MenuAction::kReportMessage:  // boxes-A
            openReportBox(chatId, messageId);
            break;
        case MenuAction::kTranslate: {
            // Open the translate box for this message (Boxes B).
            // Live: translateMessageText via requestTranslate (the
            // response lands via applyTranslateResponse). Mock: the
            // canned table in seedMockTranslate.
            const telim::data::Message *m = nullptr;
            if (const telim::data::Chat *c = g_session.chat(chatId))
                m = telim::history::findMessageInWindow(*c, messageId);
            if (!m || m->text.empty()) break;
            g_translateBox = telim::boxesb::TranslateState{};
            g_translateBox.open = true;
            g_translateBox.chatId = chatId;
            g_translateBox.messageId = messageId;
            g_translateBox.originalText = m->text;
            if (g_mock) {
                telim::boxesb::seedMockTranslate(g_translateBox, chatId,
                                                 messageId, m->text);
            } else {
                (void)telim::boxesb::requestTranslate(g_api,
                                                      g_translateBox);
            }
            break;
        }
        default:
            break;
    }
}

// Execute one bot-keyboard button press (chathelpers::KeyboardAction),
// returned by the history module. Callback answers go through the
// BotsManager; URLs are copied (there is no in-app browser); a custom
// keyboard's text button sends as a message.
void executeKeyboardAction(cui_ctx *ui,
                           const telim::chathelpers::KeyboardAction &ka,
                           int64_t chatId, int64_t messageId) {
    if (!ka.pressed) return;
    const telim::chathelpers::InlineButton &b = ka.button;
    if (b.type == "callback" || b.type == "callbackWithPassword") {
        if (g_mock) {
            cui_toast_ex(ui, "Bot buttons need a live connection", nullptr);
            return;
        }
        telim::Json payload = telim::Json::makeObj();
        payload.set("@type",
                    telim::Json::makeStr("callbackQueryPayloadData"));
        payload.set("data", telim::Json::makeStr(b.data));
        g_api.bots().getCallbackQueryAnswer(chatId, messageId, payload);
    } else if (b.type == "url" || b.type == "webApp") {
        if (!b.url.empty()) {
            cui_set_clipboard_text(ui, b.url.c_str());
            cui_toast_ex(ui, "Link copied to clipboard", nullptr);
        }
    } else if (b.type == "loginUrl") {
        // "Log in with Telegram" button (Boxes B): open the URL-auth
        // box instead of copying the link. Live: getLoginUrlInfo
        // first (the box shows the domain / write-access request);
        // mock: the seeded confirm screen. button_id is the button's
        // flattened row-major index in the inline keyboard (TDLib
        // counts buttons across rows in order — the same index
        // getLoginUrlInfo expects).
        int64_t buttonId = 0;
        if (const telim::data::Chat *c = g_session.chat(chatId)) {
            if (const telim::data::Message *m =
                    telim::history::findMessageInWindow(*c, messageId)) {
                telim::chathelpers::InlineKeyboard kb =
                    telim::chathelpers::parseReplyMarkup(
                        m->replyMarkupJson);
                int64_t idx = 0;
                for (size_t r = 0; r < kb.rows.size(); r++) {
                    for (size_t col = 0; col < kb.rows[r].size();
                         col++, idx++) {
                        if ((int)r == ka.row && (int)col == ka.col)
                            buttonId = idx;
                    }
                }
            }
        }
        g_urlAuthBox = telim::boxesb::UrlAuthState{};
        g_urlAuthBox.open = true;
        g_urlAuthBox.variant = telim::boxesb::UrlAuthVariant::LoginConfirm;
        g_urlAuthBox.chatId = chatId;
        g_urlAuthBox.messageId = messageId;
        g_urlAuthBox.buttonId = buttonId;
        g_urlAuthBox.url = b.url;
        if (g_mock) {
            telim::boxesb::seedMockUrlAuthLogin(g_urlAuthBox);
        } else {
            (void)telim::boxesb::requestUrlAuthInfo(g_api, g_urlAuthBox);
        }
    } else if (b.type == "text") {
        sendTextOrMock(chatId, b.text, 0);
    } else if (b.type == "copyText") {
        if (!b.data.empty()) {
            cui_set_clipboard_text(ui, b.data.c_str());
            cui_toast_ex(ui, "Copied", nullptr);
        }
    } else if (b.type == "switchInline") {
        cui_toast_ex(ui, "Inline mode arrives in P2", nullptr);
    } else if (b.type == "buy" || b.type == "game") {
        cui_toast_ex(ui, "Not available yet", nullptr);
    } else {
        cui_toast_ex(ui, "This button type is not implemented yet", nullptr);
    }
}

// Modal overlays owned by main.cpp: the PeerListBox flows (forward,
// new chat) and the delete-message confirm box. Drawn once per frame
// at the end of draw_chat_layout, so they render in both panes.
// P2 media: the photo editor is a full-screen layer (editor.md §2.1),
// not a dialog — frame() draws it instead of the chat layout (see the
// note there). On Done/Cancel it saves the result back over the source
// file and closes.
void handleEditorOverlay(cui_ctx *ui) {
    if (!g_editor) return;
    if (telim::editor::drawPhotoEditor(ui, *g_editor)) {
        if (g_editor->ok && !g_editorPath.empty()) {
            if (g_editor->hasVideo && g_editor->videoTrimChanged()) {
                // Video trim: export the trimmed range (stream-copy
                // re-mux, editor_timelines.h) next to the source
                // instead of overwriting it with a PNG still.
                std::filesystem::path src(g_editorPath);
                std::filesystem::path dst =
                    src.parent_path() /
                    (src.stem().string() + "-trimmed.mp4");
                std::string err;
                bool ok = telim::editor::exportTrimmedVideo(
                    g_editorPath, dst.string(), g_editor->videoResult,
                    &err);
                cui_toast_ex(ui,
                             ok ? ("Trimmed video saved to " + dst.string())
                                    .c_str()
                                  : ("Trim export failed: " + err).c_str(),
                             nullptr);
            } else {
                // Save the edited result back over the source file:
                // PNG-encode via the FFmpeg wrapper, then write the bytes out.
                telim::media::Image out;
                out.w = g_editor->result.w;
                out.h = g_editor->result.h;
                out.rgba = g_editor->result.rgba;
                std::vector<uint8_t> png;
                bool saved = false;
                if (telim::media::encodePng(out, png)) {
                    std::ofstream f(g_editorPath, std::ios::binary);
                    if (f) {
                        f.write(reinterpret_cast<const char *>(png.data()),
                                (std::streamsize)png.size());
                        saved = f.good();
                    }
                }
                cui_toast_ex(ui, saved ? "Photo saved" : "Save failed",
                             nullptr);
            }
        }
        g_editor.reset();
        g_editorPath.clear();
    }
}

void drawOverlayBoxes(cui_ctx *ui) {
    // Share box (forward with multi-select + comment). Live: one
    // forwardMessages per target, then the comment as a message to
    // each target when non-empty. Mock: copy the message locally into
    // each target chat, then the comment as a local message.
    if (g_shareBox.open) {
        bool send = telim::completion::drawShareBox(ui, g_session, g_shareBox);
        if (send && g_shareBox.messageId != 0 &&
            !g_shareBox.peers.selectedIds.empty()) {
            int64_t fromChat = g_shareBox.fromChatId;
            int64_t msgId = g_shareBox.messageId;
            std::string comment = g_shareBox.comment;
            bool sendCopy = g_shareBox.sendCopy;
            bool removeCaption = g_shareBox.removeCaption;
            for (int64_t target : g_shareBox.peers.selectedIds) {
                if (!g_mock) {
                    telim::SendOptions opts;
                    g_api.forwardMessages(target, fromChat, {msgId}, opts,
                                          sendCopy, removeCaption);
                    if (!comment.empty())
                        g_api.sendText(target, comment, telim::SendOptions());
                } else {
                    const telim::data::Message *m = nullptr;
                    if (const telim::data::Chat *c = g_session.chat(fromChat))
                        m = telim::history::findMessageInWindow(*c, msgId);
                    if (m) {
                        telim::data::Message copy = *m;
                        copy.id = nextMockMsgId();
                        copy.mine = true;
                        copy.date = (int64_t)std::time(nullptr);
                        copy.status = telim::data::Message::Status::Sent;
                        copy.replyToId = 0;
                        if (const telim::data::Chat *sc =
                                g_session.chat(fromChat))
                            copy.forwardedFrom = sc->title;
                        g_session.addMessage(target, copy);
                    }
                    if (!comment.empty())
                        sendTextOrMock(target, comment, 0);
                }
            }
            cui_toast_ex(ui, "Shared", nullptr);
        }
    }
    // Reaction picker: execute the pick. Toggling uses
    // add/removeMessageReaction (the single-reaction calls); the local
    // state updates optimistically and the server's
    // updateMessageInteractionInfo reconciles it (ApiWrap branch).
    if (g_reactPicker.open) {
        std::string emoji =
            telim::completion::drawReactionPicker(ui, g_reactPicker);
        if (!emoji.empty()) {
            int64_t chatId = g_reactPicker.chatId;
            int64_t msgId = g_reactPicker.messageId;
            bool mineNow =
                std::find(g_reactPicker.mineEmoji.begin(),
                          g_reactPicker.mineEmoji.end(),
                          emoji) != g_reactPicker.mineEmoji.end();
            telim::Json reaction =
                telim::completion::reactionTypeJson(emoji);
            if (!g_mock) {
                if (mineNow)
                    g_api.reactions().removeMessageReaction(chatId, msgId,
                                                            reaction);
                else
                    g_api.reactions().addMessageReaction(chatId, msgId,
                                                         reaction, false,
                                                         true);
            }
            g_session.applyLocalReaction(chatId, msgId, emoji, !mineNow);
        }
    }
    // Schedule picker: the draft snapshot is sent with the picked date.
    if (g_schedulePicker.open) {
        int64_t date =
            telim::completion::drawSchedulePicker(ui, g_schedulePicker);
        if (date != 0 && !g_schedulePicker.text.empty()) {
            int64_t chatId = g_schedulePicker.chatId;
            std::string text = g_schedulePicker.text;
            int64_t replyTo = g_schedulePicker.replyToId;
            if (g_mock) {
                cui_toast_ex(ui,
                             "Scheduled sends need a live connection",
                             nullptr);
            } else {
                telim::SendOptions opts;
                opts.scheduleDate = (int32_t)date;
                sendTextOrMock(chatId, text, replyTo, opts);
                cui_toast_ex(ui, "Message scheduled", nullptr);
            }
            // The draft was consumed by the schedule: clear it.
            telim::history::clearDraftForChat(g_session, chatId,
                                              g_historyState);
        }
    }
    // Mute picker: apply the picked duration via setChatMute.
    if (g_mutePicker.open) {
        int64_t seconds =
            telim::completion::drawMutePicker(ui, g_mutePicker);
        if (seconds >= -1) {
            int64_t chatId = g_mutePicker.chatId;
            if (!g_mock) g_api.setChatMute(chatId, seconds);
            if (telim::data::Chat *chat = g_session.chat(chatId))
                chat->mute = seconds == 0
                                 ? telim::data::Chat::Mute::Unmuted
                                 : telim::data::Chat::Mute::Muted;
            std::string label = "Chat muted for " +
                                telim::completion::muteDurationLabel(seconds);
            cui_toast_ex(ui, label.c_str(), nullptr);
        }
    }
    // Send-files box (attach button in the composer).
    if (g_sendFiles.open) {
        bool send = telim::completion::drawSendFilesBox(ui, g_sendFiles);
        if (send && !g_sendFiles.files.empty()) {
            int64_t chatId = g_sendFiles.chatId;
            telim::SendOptions opts;
            opts.replyToMessageId = g_sendFiles.replyToId;
            if (!g_mock) {
                if (g_sendFiles.grouped && g_sendFiles.files.size() > 1) {
                    g_api.sendAlbum(
                        chatId,
                        telim::completion::sendFilesAlbumItems(g_sendFiles),
                        opts);
                } else {
                    for (const telim::completion::SendFileItem &f :
                         g_sendFiles.files)
                        g_api.sendFile(chatId, f.path,
                                       g_sendFiles.caption, f.isPhoto, opts);
                }
            } else {
                // Mock: one local message per file (photo or document
                // text — the media itself cannot be produced offline).
                for (const telim::completion::SendFileItem &f :
                     g_sendFiles.files) {
                    telim::data::Message m;
                    m.id = nextMockMsgId();
                    m.text = (f.isPhoto ? "Photo: " : "File: ") + f.name;
                    if (g_sendFiles.caption[0] != '\0') {
                        m.text += "\n";
                        m.text += g_sendFiles.caption;
                    }
                    m.mine = true;
                    m.date = (int64_t)std::time(nullptr);
                    m.status = telim::data::Message::Status::Sent;
                    m.replyToId = g_sendFiles.replyToId;
                    g_session.addMessage(chatId, m);
                }
            }
            cui_toast_ex(ui, "Sent", nullptr);
        }
    }
    // Pin-message confirm box. Optimistic: flip the message's pinned
    // flag locally and show the pinned bar at once (the server echo
    // via updateMessageIsPinned confirms it); mock mode is local-only.
    if (g_pinBox.open) {
        int res = telim::completion::drawPinMessageBox(ui, g_pinBox);
        if (res == 1) {
            if (!g_mock)
                g_api.pinChatMessage(g_pinBox.chatId, g_pinBox.messageId,
                                     g_pinBox.disableNotification, false);
            g_session.applyMessageIsPinned(g_pinBox.chatId,
                                           g_pinBox.messageId, true);
            if (g_pinBox.chatId == g_selectedChatId) {
                g_historyState.pinnedMessageId = g_pinBox.messageId;
                if (const telim::data::Chat *c =
                        g_session.chat(g_pinBox.chatId)) {
                    if (const auto *m =
                            telim::history::findMessageInWindow(
                                *c, g_pinBox.messageId))
                        g_historyState.pinnedText = m->text;
                }
                g_historyState.pinnedBarDismissed = false;
            }
            cui_toast_ex(ui, "Message pinned", nullptr);
        }
    }
    // Unpin-message confirm box (boxes-A). Optimistic local flip +
    // pinned-bar clear, same as pin; the server echo confirms it.
    if (g_unpinBox.open) {
        int res = telim::completion::drawUnpinMessageBox(ui, g_unpinBox);
        if (res == 1) {
            if (!g_mock)
                g_api.unpinChatMessage(g_unpinBox.chatId,
                                       g_unpinBox.messageId);
            g_session.applyMessageIsPinned(g_unpinBox.chatId,
                                           g_unpinBox.messageId, false);
            if (g_unpinBox.messageId == g_historyState.pinnedMessageId) {
                g_historyState.pinnedMessageId = 0;
                g_historyState.pinnedText.clear();
            }
            cui_toast_ex(ui, "Message unpinned", nullptr);
        }
    }
    // Report box (boxes-A). Live: the first request goes out on open
    // and each submit re-issues reportChat for the next step. Mock:
    // canned steps (see openReportBox / mockAdvanceReport) — no
    // TDLib call is ever made offline.
    if (g_reportBox.open) {
        if (!g_reportBox.requestSent && !g_mock)
            telim::completion::requestReport(g_api, g_reportBox);
        telim::completion::ReportBoxAction ra =
            telim::completion::drawReportBox(ui, g_reportBox);
        if (ra.submit) {
            if (g_mock)
                mockAdvanceReport();
            else
                telim::completion::requestReport(g_api, g_reportBox);
        }
        if (ra.close) g_reportBox.open = false;
    }
    if (g_newChatBoxOpen) {
        telim::boxes::PeerListBoxOpts opts;
        opts.title = "New message";
        opts.confirmLabel = "Open chat";
        opts.mode = telim::boxes::PeerListMode::Single;
        telim::boxes::PeerListBoxResult r = telim::boxes::drawPeerListBox(
            ui, g_session, g_newChatBoxState, opts);
        if (r.confirmed && !r.selectedIds.empty()) {
            int64_t target = r.selectedIds[0];
            int idx = findChatIndex(target);
            if (idx >= 0) {
                selectChat(idx);
                g_fluid.singleShowChat = true;
            } else if (!g_mock) {
                // No chat row yet: ask TDLib for the chat; it arrives
                // via updateNewChat and applyUpdates selects it.
                g_api.requestChat(target);
                g_pendingSelectChatId = target;
            } else {
                cui_toast_ex(ui, "No chat with that peer yet", nullptr);
            }
            g_newChatBoxOpen = false;
        } else if (r.cancelled) {
            g_newChatBoxOpen = false;
        }
    }
    // Delete-message box (revoke choice). Live: deleteMessages with
    // the chosen revoke flag. Mock: drop the message locally.
    if (g_deleteBox.open) {
        int res = telim::completion::drawDeleteMessageBox(ui, g_deleteBox);
        if (res == 1 && g_deleteBox.messageId != 0) {
            int64_t chatId = g_deleteBox.chatId;
            int64_t msgId = g_deleteBox.messageId;
            bool revoke = g_deleteBox.revoke;
            if (!g_mock) {
                g_api.deleteMessages(chatId, {msgId}, revoke);
            } else if (g_session.chat(chatId)) {
                g_session.applyDeleteMessages(chatId, {msgId});
            }
        }
    }
    // Boxes B tranche — ringtones, self-destruction TTL, username,
    // translate, URL auth. Live requests go through ApiWrap; mock
    // mode seeds labelled mock rows and never sends anything.
    if (g_ringtonesBox.open) {
        if (!g_ringtonesBox.loaded && !g_mock)
            (void)telim::boxesb::requestRingtones(g_api, g_ringtonesBox);
        int res = telim::boxesb::drawRingtonesBox(ui, g_ringtonesBox,
                                                  g_mock);
        if (g_ringtonesBox.uploadPending && !g_mock) {
            g_ringtonesBox.uploadPending = false;
            telim::Json file = telim::Json::makeObj();
            file.set("@type", telim::Json::makeStr("inputFileLocal"));
            file.set("path",
                     telim::Json::makeStr(g_ringtonesBox.uploadPath));
            g_ringtonesBox.uploadExtra =
                g_api.ringtones().addSavedNotificationSound(file);
        }
        if (g_ringtonesBox.deletePendingId != 0) {
            int64_t id = g_ringtonesBox.deletePendingId;
            g_ringtonesBox.deletePendingId = 0;
            if (!g_mock)
                (void)g_api.ringtones().removeSavedNotificationSound(id);
            for (size_t i = 0; i < g_ringtonesBox.sounds.size(); i++) {
                if (g_ringtonesBox.sounds[i].id == id) {
                    g_ringtonesBox.sounds.erase(
                        g_ringtonesBox.sounds.begin() +
                        (std::ptrdiff_t)i);
                    break;
                }
            }
            g_ringtonesBox.selected = 0;
            cui_toast_ex(ui, "Ringtone deleted", nullptr);
        }
        if (res == 1) {
            int64_t soundId =
                telim::boxesb::ringtonesSelectedSoundId(g_ringtonesBox);
            if (!g_mock) {
                if (g_ringtonesBox.chatId != 0) {
                    (void)g_api.setChatNotificationSound(
                        g_ringtonesBox.chatId, soundId);
                } else {
                    telim::Json scope = telim::Json::makeObj();
                    scope.set("@type", telim::Json::makeStr(
                                           g_ringtonesBox.scopeType));
                    (void)g_api.settings().setScopeNotificationSettings(
                        scope,
                        telim::api::buildScopeSoundSettings(soundId));
                }
            }
            cui_toast_ex(ui, "Notification sound saved", nullptr);
        }
    }
    if (g_selfDestructBox.open) {
        // Live: the current value arrives in LiveInfo (accountTtl /
        // sessions); sync it into the box and clear the loading
        // state. Mock mode seeds the value at open time instead.
        if (g_selfDestructBox.loading && !g_mock) {
            if (g_selfDestructBox.kind ==
                telim::boxesb::SelfDestructKind::Account) {
                const telim::Json &at = g_api.liveInfo().accountTtl;
                if (at.isObject()) {
                    const telim::Json *days = at.find("days");
                    if (days) {
                        g_selfDestructBox.currentDays = (int)days->asInt();
                        g_selfDestructBox.selected =
                            telim::boxesb::selfDestructNearestOption(
                                g_selfDestructBox.kind,
                                g_selfDestructBox.currentDays);
                        g_selfDestructBox.loading = false;
                    }
                }
            } else {
                const telim::Json &s = g_api.liveInfo().sessions;
                if (s.isObject()) {
                    const telim::Json *ttl =
                        s.find("inactive_session_ttl_days");
                    if (ttl) {
                        g_selfDestructBox.currentDays = (int)ttl->asInt();
                        g_selfDestructBox.selected =
                            telim::boxesb::selfDestructNearestOption(
                                g_selfDestructBox.kind,
                                g_selfDestructBox.currentDays);
                        g_selfDestructBox.loading = false;
                    }
                }
            }
        }
        int res = telim::boxesb::drawSelfDestructBox(ui, g_selfDestructBox,
                                                     g_mock);
        if (res == 1) {
            std::vector<int> opts = telim::boxesb::selfDestructOptions(
                g_selfDestructBox.kind);
            int days = opts[(size_t)g_selfDestructBox.selected];
            if (!g_mock) {
                if (g_selfDestructBox.kind ==
                    telim::boxesb::SelfDestructKind::Account) {
                    telim::Json ttl = telim::Json::makeObj();
                    ttl.set("@type", telim::Json::makeStr("accountTtl"));
                    ttl.set("days", telim::Json::makeInt(days));
                    (void)g_api.settings().setAccountTtl(ttl);
                } else {
                    (void)g_api.settings().setInactiveSessionTtl(days);
                }
            }
            g_selfDestructBox.currentDays = days;
            cui_toast_ex(ui, "Saved", nullptr);
        } else if (res == 2) {
            // "Delete my account now" confirmed (live only — mock
            // mode never reaches here; the box refuses first).
            if (!g_mock) {
                (void)g_api.settings().deleteAccount(
                    "Manual", g_selfDestructBox.deletePassword);
                cui_toast_ex(ui, "Account deletion requested", nullptr);
            }
        }
    }
    if (g_usernameBox.open) {
        if (g_usernameBox.checkRequested) {
            g_usernameBox.checkRequested = false;
            if (!g_mock)
                (void)telim::boxesb::requestUsernameCheck(g_api,
                                                          g_usernameBox);
        }
        int res = telim::boxesb::drawUsernameBox(ui, g_usernameBox, g_mock);
        if (res == 1) {
            std::string name = g_usernameBox.field;
            if (!g_mock) {
                if (g_usernameBox.isSupergroup)
                    (void)g_api.usernames().setSupergroupUsername(
                        g_usernameBox.supergroupId, name);
                else
                    (void)g_api.usernames().setUsername(name);
            }
            g_usernameBox.currentUsername = name;
            cui_toast_ex(ui, "Username saved", nullptr);
        }
    }
    if (g_translateBox.open) {
        if (g_translateBox.retranslateRequested) {
            g_translateBox.retranslateRequested = false;
            if (!g_mock)
                (void)telim::boxesb::requestTranslate(g_api,
                                                      g_translateBox);
        }
        (void)telim::boxesb::drawTranslateBox(ui, g_translateBox, g_mock);
    }
    if (g_urlAuthBox.open) {
        if (g_urlAuthBox.variant ==
                telim::boxesb::UrlAuthVariant::LoginConfirm &&
            !g_urlAuthBox.infoLoaded && !g_mock)
            (void)telim::boxesb::requestUrlAuthInfo(g_api, g_urlAuthBox);
        int res = telim::boxesb::drawUrlAuthBox(ui, g_urlAuthBox, g_mock);
        if (res == 2 && !g_mock) {
            // Log in pressed: getLoginUrl (the response lands via
            // applyUrlAuthResponse, step=Done, resultUrl shown).
            g_urlAuthBox.pendingExtra = g_api.urlAuth().getLoginUrl(
                g_urlAuthBox.chatId, g_urlAuthBox.messageId,
                g_urlAuthBox.buttonId, g_urlAuthBox.allowWriteAccess);
            g_urlAuthBox.step = telim::boxesb::UrlAuthStep::Loading;
        } else if (res == 3 && !g_mock) {
            (void)g_api.urlAuth().sharePhoneNumber(
                g_urlAuthBox.phoneUserId);
            g_urlAuthBox.step = telim::boxesb::UrlAuthStep::Done;
            cui_toast_ex(ui, "Phone number shared", nullptr);
        } else if (res == 4) {
            cui_toast_ex(ui, "Link copied to clipboard", nullptr);
        }
    }
    // Completion B — "New secret chat": pick a contact, then
    // createNewSecretChat (td_api.tl:15041). The picked row id is the
    // peer id: for a private chat the chat id IS the user id in
    // TDLib, so it is passed straight through. The created chat is
    // selected by applyUpdates once the response lands. Mock mode has
    // no TDLib, so it seeds a local Pending secret chat instead —
    // clearly labelled mock, never claimed as encrypted.
    if (g_secretBoxOpen) {
        telim::boxes::PeerListBoxOpts opts;
        opts.title = "New secret chat";
        opts.confirmLabel = "Start secret chat";
        opts.mode = telim::boxes::PeerListMode::Single;
        telim::boxes::PeerListBoxResult r = telim::boxes::drawPeerListBox(
            ui, g_session, g_secretBoxState, opts);
        if (r.confirmed && !r.selectedIds.empty()) {
            int64_t userId = r.selectedIds[0];
            // Secret chats are 1:1 with a person: createNewSecretChat
            // takes a user id. Groups, channels, bots and Saved
            // Messages cannot have one — TDLib would reject the call,
            // so refuse here with a toast and keep the picker open.
            const telim::data::Chat *picked = g_session.chat(userId);
            if (!picked || picked->kind != "Chat") {
                cui_toast_ex(ui,
                             "Secret chats can only be started with a "
                             "person, not a group or channel",
                             nullptr);
                // Picker stays open (g_secretBoxOpen untouched).
            } else if (!g_mock) {
                g_secretCreateExtra = g_td.createNewSecretChat(userId);
                g_secretBoxOpen = false;
            } else {
                telim::data::Chat c;
                c.id = -1000 - (int64_t)g_session.chats().size();
                const telim::data::Chat *src = g_session.chat(userId);
                c.title = src ? src->title : "Secret chat";
                c.kind = "Secret";
                c.secretChatId = (int32_t)(1000 + g_session.chats().size());
                c.historyLoaded = true;
                g_session.addChat(c);
                telim::data::SecretChat sc;
                sc.id = c.secretChatId;
                sc.userId = userId;
                sc.state = telim::data::SecretChatState::Pending;
                sc.outbound = true;
                g_session.setSecretChat(sc);
                // Live mode selects the new chat via applyUpdates'
                // pending-select (the create response carries our
                // @extra). Mock mode has no updates, so select it
                // directly — otherwise the picker closes but the old
                // chat stays selected.
                int sidx = findChatIndex(c.id);
                if (sidx >= 0) {
                    selectChat(sidx);
                    g_fluid.singleShowChat = true;
                }
                cui_toast_ex(ui,
                             "Mock secret chat (Pending — not encrypted)",
                             nullptr);
                g_secretBoxOpen = false;
            }
        } else if (r.cancelled) {
            g_secretBoxOpen = false;
        }
    }
    // Completion B — close secret chat (confirm first).
    if (g_closeSecretConfirmOpen) {
        int res = telim::kit::confirmBox(
            ui, "Close secret chat?",
            "Closing ends the secret chat. Its messages are gone on "
            "this device.",
            "Close secret chat", "Cancel", true, false,
            &g_closeSecretConfirmOpen);
        if (res == 1 && g_closeSecretChatId != 0) {
            const telim::data::Chat *chat =
                g_session.chat(g_closeSecretChatId);
            if (chat && chat->isSecret()) {
                if (!g_mock) {
                    (void)g_td.closeSecretChat(chat->secretChatId);
                }
                g_session.closeSecretChatLocal(chat->secretChatId);
            }
            g_closeSecretChatId = 0;
            g_closeSecretConfirmOpen = false;
        } else if (res == -1) {
            g_closeSecretChatId = 0;
            g_closeSecretConfirmOpen = false;
        }
    }
    // P2 media overlays: the media viewer (photo/video/audio/document)
    // and the stories viewer. The viewer gets the live ApiWrap (null in
    // mock mode — local files only). The photo editor is NOT drawn here:
    // it is a full-screen layer handled by frame() (see handleEditorOverlay
    // above) — drawing it at the end of the flow only gave it the leftover
    // strip below the body.
    if (g_storiesDirty) {
        g_storiesDirty = false;
        refreshStoriesItems();
    }
    if (g_viewer.open) {
        telim::ui::mediaviewer::drawMediaViewer(
            ui, g_viewer, g_audio, g_mock ? nullptr : &g_api);
    }
    // OCR packaging dev override (TELIM_DEBUG_OCR=1): run recognition
    // once the viewer has loaded its item. loadItem() resets the OCR
    // state per item, so running it at startup — before the first
    // frame — would be wiped before it could ever draw.
    if (g_ocrAutoRun && g_viewer.open && g_viewer.loaded &&
        !g_viewer.item.path.empty()) {
        g_ocrAutoRun = false;
        telim::media::startOcr(g_viewer.ocr, g_viewer.item.path);
        g_viewer.ocr.panelOpen = true;
    }
    if (g_stories.open) {
        telim::ui::stories::drawStoriesViewer(
            ui, g_stories, g_mock ? nullptr : &g_api);
    }
}

// ------------------------------------------------------------- Fluid titlebar
void draw_titlebar(cui_ctx *ui) {
    cui_box top{};
    top.dir = CUI_ROW;
    top.gap = 10;
    top.pad_x = 16;
    top.height = CUI_PX(44);
    top.width = CUI_FILL;
    top.align = CUI_ALIGN_CENTER;
    top.bg = CUI_COLOR_SURFACE;
    cui_row_begin(ui, &top);
    cui_heading(ui, "Telim", 3);
    cui_spacer(ui);
    if (g_mock) {
        text(ui, "MOCK MODE (dev only, --mock)", CUI_FONT_BODY, 12,
             CUI_COLOR_TEXT_SECONDARY, true, CUI_FIT);
    } else if (g_td.available() && g_td.authState() == AuthState::Ready) {
        text(ui, "LIVE — Telegram", CUI_FONT_BODY, 12, CUI_COLOR_TEXT_SECONDARY, true, CUI_FIT);
        cui_button_opts bo{};
        if (cui_button_ex(ui, "Log out", &bo)) {
            g_td.logout();
            clearLiveState();
        }
    } else if (g_td.available()) {
        text(ui, "Log in to Telegram", CUI_FONT_BODY, 12, CUI_COLOR_TEXT_SECONDARY, true, CUI_FIT);
    } else {
        text(ui, "TDLib not linked — mock mode only", CUI_FONT_BODY, 12,
             CUI_COLOR_TEXT_SECONDARY, true, CUI_FIT);
    }
    cui_box_end(ui);
    cui_separator(ui);
}

// ---------------------------------------------------------------- Fluid rail
void draw_rail(cui_ctx *ui, const FluidShell &shell) {
    const fluid::FluidPalette &pal = fluid::fluid_palette(g_fluid.dark);
    cui_box rail{};
    rail.width = CUI_PX(shell.railW);
    rail.height = CUI_FILL;
    rail.bg = fluid::fluid_rgb(pal.rail);
    rail.pad_y = 8;
    rail.gap = 2;
    cui_column_begin(ui, &rail);

    // Profile avatar (display only — account switching arrives in P3).
    cui_box av{};
    av.width = CUI_FILL;
    av.align = CUI_ALIGN_CENTER;
    cui_column_begin(ui, &av);
    cui_avatar_opts ao{};
    ao.size = 44;
    ao.status = "online";
    cui_avatar_ex(ui, "Me", &ao);
    cui_box_end(ui);
    cui_tooltip(ui, "Your account — switching arrives in P3");
    cui_gap(ui, 6);

    using fluid::ChatFilter;
    struct NavItem {
        const char *pack;  // Fluid pack icon id (raster)
        const char *icon;  // CUI glyph fallback
        const char *label;
        ChatFilter filter;
    };
    // The pack has real channels/bot icons, so the old CUI substitutions
    // (Radio for Channels, At-sign for Bots) are now only fallbacks.
    const NavItem items[] = {
        { "chats", CUI_ICON_MESSAGE_SQUARE, "Chats", ChatFilter::All },
        { "personal", CUI_ICON_USER, "Personal", ChatFilter::Personal },
        { "groups", CUI_ICON_USERS, "Groups", ChatFilter::Groups },
        { "channels", CUI_ICON_RADIO, "Channels", ChatFilter::Channels },
        { "bot", CUI_ICON_AT_SIGN, "Bots", ChatFilter::Bots },
        { "saved", CUI_ICON_BOOKMARK, "Saved", ChatFilter::Saved },
        { "archive", CUI_ICON_ARCHIVE, "Archive", ChatFilter::Archive },
    };
    for (const NavItem &item : items) {
        bool active = false;
        if (item.filter == ChatFilter::All) {
            active = g_fluid.filter == ChatFilter::All ||
                     g_fluid.filter == ChatFilter::Unread ||
                     g_fluid.filter == ChatFilter::Groups ||
                     g_fluid.filter == ChatFilter::Channels;
        } else {
            active = g_fluid.filter == item.filter;
        }
        int badge = unreadForFilter(item.filter);
        if (fluid::fluid_rail_item(ui, item.pack, item.icon, item.label,
                                   badge, active, shell.railW)) {
            g_fluid.filter = item.filter;
            g_fluid.save();
        }
    }

    cui_spacer(ui);
    cui_box bottom{};
    bottom.width = CUI_FILL;
    bottom.align = CUI_ALIGN_CENTER;
    bottom.gap = 4;
    cui_column_begin(ui, &bottom);
    // Main menu (mainwindow/mainwidget notes): hamburger at the rail
    // bottom, above the theme toggle. Rows without a backend are shown
    // disabled with a toast explaining why; "Lock Telim" enables once a
    // passcode exists.
    {
        cui_menu_opts mmo{};
        mmo.icon = CUI_ICON_MENU;
        mmo.icon_only = true;
        mmo.width = 280;
        if (cui_menu_begin(ui, "Menu", &mmo)) {
            for (const telim::shell::MenuRow &row : telim::shell::mainMenuRows()) {
                bool enabled = row.enabled ||
                               (std::string(row.id) == "lock" && g_shell.hasPasscode());
                cui_menu_item_opts io{};
                io.disabled = !enabled;
                if (cui_menu_item_ex(ui, row.label, &io)) {
                    if (enabled) activateMenuRow(ui, row.id);
                    else if (row.disabledNote) cui_toast_ex(ui, row.disabledNote, nullptr);
                }
            }
            cui_menu_end(ui);
        }
    }
    cui_button_opts tbo{};
    tbo.tooltip = g_fluid.dark ? "Switch to light theme" : "Switch to dark theme";
    if (telim::fluid_assets::icon_button(
            ui, g_fluid.dark ? "sun" : "moon",
            g_fluid.dark ? CUI_ICON_SUN : CUI_ICON_MOON,
            telim::fluid_assets::dark_theme(ui), &tbo)) {
        g_fluid.dark = !g_fluid.dark;
        g_fluid.save();
    }
    cui_button_opts sbo{};
    sbo.tooltip = "Settings";
    if (telim::fluid_assets::icon_button(ui, "settings", CUI_ICON_SETTINGS,
                                         telim::fluid_assets::dark_theme(ui),
                                         &sbo))
        g_fluid.settingsOpen = true;
    cui_box_end(ui);  // bottom
    cui_box_end(ui);  // rail
}

// ------------------------------------------------------------- Fluid chat list
void draw_chat_list(cui_ctx *ui, const FluidShell &shell) {
    cui_box col{};
    col.width = CUI_FILL;
    col.height = CUI_FILL;
    col.gap = 8;
    col.pad = 12;
    col.bg = CUI_COLOR_SURFACE;
    cui_column_begin(ui, &col);

    // List header: title + new-message button (PeerListBox flow).
    cui_box hr{};
    hr.dir = CUI_ROW;
    hr.width = CUI_FILL;
    hr.align = CUI_ALIGN_CENTER;
    hr.gap = 8;
    cui_row_begin(ui, &hr);
    const char *heading = g_fluid.filter == fluid::ChatFilter::All
                              ? "Chats"
                              : fluid::fluid_filter_name(g_fluid.filter);
    text(ui, heading, CUI_FONT_MEDIUM, 18, CUI_COLOR_FOREGROUND, true, CUI_FILL);
    cui_spacer(ui);
    cui_button_opts nbo{};
    nbo.variant = CUI_BUTTON_PRIMARY;
    nbo.tooltip = "New message";
    if (telim::fluid_assets::icon_button(ui, "new-chat", CUI_ICON_PENCIL,
                                         telim::fluid_assets::dark_theme(ui),
                                         &nbo)) {
        g_newChatBoxState = telim::boxes::PeerListBoxState{};
        g_newChatBoxOpen = true;
    }
    cui_box_end(ui);

    // Sync the rail filter into the dialogs state when it changes; tab
    // clicks inside the module persist until the rail moves again.
    syncDialogsFilter();

    if (g_focusSearch) {
        g_dialogsState.focusSearch = true;
        g_focusSearch = false;
    }

    if (g_globalSearchActive) {
        // Global-search results replace the list until the user goes back.
        cui_box brow{};
        brow.dir = CUI_ROW;
        brow.width = CUI_FILL;
        brow.gap = 8;
        brow.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &brow);
        cui_button_opts bbo{};
        bbo.variant = CUI_BUTTON_GHOST;
        bbo.size = CUI_SIZE_SM;
        bbo.icon = CUI_ICON_CHEVRON_LEFT;
        if (cui_button_ex(ui, "Back to chats", &bbo))
            g_globalSearchActive = false;
        cui_box_end(ui);
        int64_t pickedMessageId = 0;
        int64_t picked = telim::dialogs::drawGlobalSearchResults(
            ui, telim::dialogs::globalSearchResults(), g_selectedChatId,
            &pickedMessageId);
        if (picked != 0) {
            int idx = findChatIndex(picked);
            if (idx >= 0) {
                selectChat(idx);
                if (shell.singlePane) g_fluid.singleShowChat = true;
            }
            // A message row jumps straight to the message in the chat
            // (completion tranche: same jump as in-chat search).
            if (pickedMessageId != 0)
                telim::completion::requestJump(
                    g_historyState.jumpToMessageId,
                    g_historyState.highlightMessageId, pickedMessageId);
            g_globalSearchActive = false;
        }
        cui_box_end(ui);  // col
        return;
    }

    // The list itself is the dialogs/ module: search, folder strip,
    // tabs, archive band, PINNED / RECENT sections, 62px rows.
    telim::dialogs::DialogsAction action = telim::dialogs::drawDialogs(
        ui, g_session, g_dialogsState, g_selectedChatId,
        g_fluid.compactDensity);
    if (action.selectedChatId != 0) {
        int idx = findChatIndex(action.selectedChatId);
        if (idx >= 0) {
            selectChat(idx);
            if (shell.singlePane) g_fluid.singleShowChat = true;
        }
    }
    if (action.chatMenuAction != 0 && action.contextMenuChatId != 0)
        executeChatMenuAction(ui, action.chatMenuAction,
                              action.contextMenuChatId);
    if (action.requestMoreChats && !g_mock) g_api.requestMoreChats(100);

    // Global search: the module's list search is local-only; "Search
    // everywhere" sends searchMessages + searchChats (live only — in
    // mock mode there is no server to answer, so it toasts instead).
    if (!g_dialogsState.query.empty()) {
        cui_button_opts sbo{};
        sbo.variant = CUI_BUTTON_GHOST;
        sbo.size = CUI_SIZE_SM;
        if (cui_button_ex(ui, "Search everywhere", &sbo)) {
            if (g_mock) {
                cui_toast_ex(ui, "Global search needs a live connection",
                             nullptr);
            } else {
                telim::dialogs::requestGlobalSearch(g_api,
                                                     g_dialogsState.query);
                g_globalSearchActive = true;
            }
        }
    }
    cui_box_end(ui);  // col
}

// ------------------------------------------------------------- Fluid chat view
void draw_chat_view(cui_ctx *ui, const FluidShell &shell) {
    const fluid::FluidPalette &pal = fluid::fluid_palette(g_fluid.dark);
    // Wallpaper (Fluid pack v2): the chat column sits in a STACK whose
    // first child is the wallpaper image; the column itself goes
    // transparent so the image shows through the message area. Without
    // a wallpaper the column keeps its palette background, as before.
    const bool hasWallpaper = !g_fluid.wallpaper.empty();
    cui_box stack{};
    stack.dir = CUI_STACK;
    stack.width = CUI_FILL;
    stack.height = CUI_FILL;
    cui_box_begin(ui, &stack);
    if (hasWallpaper)
        telim::fluid_assets::wallpaper_image(
            ui, g_fluid.wallpaper.c_str(),
            telim::fluid_assets::dark_theme(ui));
    if (g_session.chats().empty()) {
        cui_box col{};
        col.width = CUI_FILL;
        col.height = CUI_FILL;
        col.bg = hasWallpaper ? CUI_RGBA(0x00000000)
                              : fluid::fluid_rgb(pal.chat);
        cui_column_begin(ui, &col);
        telim::fluid_assets::empty_state(
            ui, "no-chat", telim::fluid_assets::dark_theme(ui),
            g_settingsStore.language() == "Persian (Farsi)",
            CUI_ICON_MESSAGE_SQUARE, "No chats yet",
            "They will appear here once Telegram sends them.");
        cui_box_end(ui);  // col
        cui_box_end(ui);  // stack
        return;
    }
    const telim::data::Chat &chat = g_session.chats()[g_selected];
    cui_box col{};
    col.width = CUI_FILL;
    col.height = CUI_FILL;
    col.bg = hasWallpaper ? CUI_RGBA(0x00000000)
                          : fluid::fluid_rgb(pal.chat);
    cui_column_begin(ui, &col);

    // Header (66px): back (single pane), avatar, name/status, actions.
    cui_box hdr{};
    hdr.dir = CUI_ROW;
    hdr.gap = 10;
    hdr.pad_x = 16;
    hdr.height = CUI_PX(66);
    hdr.width = CUI_FILL;
    hdr.align = CUI_ALIGN_CENTER;
    hdr.bg = CUI_COLOR_SURFACE;
    cui_row_begin(ui, &hdr);
    if (shell.singlePane) {
        cui_button_opts bbo{};
        bbo.tooltip = "Back to chats";
        if (telim::fluid_assets::icon_button(
                ui, "chevron-left", CUI_ICON_CHEVRON_LEFT,
                telim::fluid_assets::dark_theme(ui), &bbo))
            g_fluid.singleShowChat = false;
    }
    cui_avatar_opts ao{};
    ao.size = 40;
    ao.status = chat.status == "online" ? "online" : nullptr;
    cui_avatar_ex(ui, chat.title.c_str(), &ao);
    cui_box c2{};
    c2.width = CUI_FILL;
    c2.gap = 0;
    cui_column_begin(ui, &c2);
    text(ui, chat.title.c_str(), CUI_FONT_MEDIUM, 15, CUI_COLOR_FOREGROUND, true, CUI_FILL);
    text(ui, chat.status.c_str(), CUI_FONT_BODY, 12, CUI_COLOR_TEXT_SECONDARY, true,
         CUI_FILL);
    cui_box_end(ui);
    cui_button_opts bo{};
    bo.tooltip = "Search in this chat";
    bo.selected = g_historyState.search.active;
    if (telim::fluid_assets::icon_button(ui, "search", CUI_ICON_SEARCH,
                                         telim::fluid_assets::dark_theme(ui),
                                         &bo)) {
        // Toggle the in-chat search bar (completion tranche). Closing
        // clears the results + highlight; opening keeps the last query.
        g_historyState.search.active = !g_historyState.search.active;
        if (!g_historyState.search.active) {
            g_historyState.search = telim::completion::ChatSearchState{};
            g_historyState.highlightMessageId = 0;
            g_historyState.jumpToMessageId = 0;
        }
    }
    bo.tooltip = "Voice call (P3)";
    if (telim::fluid_assets::icon_button(ui, "phone", CUI_ICON_PHONE,
                                         telim::fluid_assets::dark_theme(ui),
                                         &bo))
        cui_toast_ex(ui, "Voice calls arrive in P3", nullptr);
    bo.tooltip = "Video call (P3)";
    if (telim::fluid_assets::icon_button(ui, "video", CUI_ICON_VIDEO,
                                         telim::fluid_assets::dark_theme(ui),
                                         &bo))
        cui_toast_ex(ui, "Video calls arrive in P3", nullptr);
    // P2 media: open the chat's active stories. Live mode asks TDLib
    // for the active list first (the response lands in the Session);
    // mock mode opens the seeded stories directly.
    bo.tooltip = "Stories";
    if (telim::fluid_assets::icon_button(ui, "image", CUI_ICON_IMAGE,
                                         telim::fluid_assets::dark_theme(ui),
                                         &bo)) {
        if (!g_mock) g_api.stories().getChatActiveStories(chat.id);
        openStoriesForChat(chat.id);
    }
    bo.tooltip = "Toggle info panel";
    bo.selected = g_fluid.inspectorOpen;
    if (telim::fluid_assets::icon_button(ui, "panel-left", CUI_ICON_PANEL_LEFT,
                                         telim::fluid_assets::dark_theme(ui),
                                         &bo)) {
        toggleInspector();
        if (shell.inspector == InspectorMode::Overlay) {
            if (g_fluid.inspectorOpen)
                cui_popover_open(ui, "inspector-popover");
            else
                cui_popover_close(ui, "inspector-popover");
        }
    }
    // Overlay inspector (below 1180px): a popover anchored to the panel
    // button, 306px wide, on top of the chat area.
    if (shell.inspector == InspectorMode::Overlay) {
        if (!cui_popover_is_open(ui, "inspector-popover") && g_fluid.inspectorOpen) {
            // The popover was dismissed (Esc / outside click): sync state.
            g_fluid.inspectorOpen = false;
            g_fluid.save();
        } else if (g_fluid.inspectorOpen) {
            cui_popover_opts po{};
            po.placement = CUI_PLACE_LEFT_START;
            po.width = 306;
            po.pad = 0;
            po.gap = 0;
            if (cui_popover_begin(ui, "inspector-popover", &po)) {
                fluid::FluidInspectorData d = buildInspectorData(ui, chat);
                if (fluid::fluid_draw_inspector(ui, d, g_fluid.inspectorTab)) {
                    g_fluid.inspectorOpen = false;
                    g_fluid.save();
                    cui_popover_close(ui, "inspector-popover");
                }
                handleInspectorClicks(ui, d, chat);
                cui_popover_end(ui);
            }
        }
    }
    // Overflow menu: only actions that are real. Mute now has a
    // backend (ApiWrap::setChatMute, added this tranche).
    cui_menu_opts mo{};
    mo.icon_only = true;
    mo.width = 220;
    if (cui_menu_begin(ui, "More actions", &mo)) {
        cui_menu_item_opts io{};
        if (cui_menu_item_ex(ui, g_fluid.inspectorOpen ? "Close info panel" : "Open info panel", &io))
            toggleInspector();
        if (cui_menu_item_ex(ui, "Mark as read", &io)) {
            if (!g_mock && chat.id != 0 && !chat.messages.empty())
                g_api.viewMessages(chat.id, {chat.messages.back().id}, true);
            if (telim::data::Chat *sel = g_session.chat(chat.id)) sel->unread = 0;
        }
        cui_menu_separator(ui);
        bool muted = chat.mute == telim::data::Chat::Mute::Muted;
        if (cui_menu_item_ex(ui, muted ? "Unmute notifications"
                                       : "Mute notifications",
                             &io)) {
            if (g_mock) {
                cui_toast_ex(ui, "Muting needs a live connection", nullptr);
            } else {
                g_api.setChatMute(chat.id, muted ? 0 : -1);
                if (telim::data::Chat *sel = g_session.chat(chat.id))
                    sel->mute = muted ? telim::data::Chat::Mute::Unmuted
                                      : telim::data::Chat::Mute::Muted;
            }
        }
        cui_menu_end(ui);
    }
    cui_box_end(ui);  // hdr
    cui_separator(ui);

    // Secret-chat banner (Completion B): the encryption state comes
    // from the TDLib secretChat record only — "end-to-end encrypted"
    // is shown ONLY when the state is Ready. Pending shows the wait,
    // Closed shows closed, and a missing record shows unknown. Never
    // faked.
    if (chat.isSecret()) {
        const telim::data::SecretChat *sc =
            g_session.secretChat(chat.secretChatId);
        std::string label =
            sc ? telim::data::secretChatEncryptionLabel(*sc)
               : "Secret chat — encryption state unknown";
        if (sc && sc->state == telim::data::SecretChatState::Ready) {
            std::string fp = telim::data::secretChatKeyFingerprint(*sc);
            if (!fp.empty()) label += "  ·  key " + fp + "…";
        }
        cui_box strip{};
        strip.width = CUI_FILL;
        strip.height = CUI_PX(28);
        strip.bg = CUI_COLOR_SURFACE;
        strip.pad_x = 16;
        strip.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &strip);
        text(ui, label.c_str(), CUI_FONT_BODY, 12,
             CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
        cui_box_end(ui);
    }

    // Messages + composer (history/ module). The header above stays
    // here; the list, pinned bar, bubbles, keyboards and composer are
    // drawn by drawHistory, which returns the actions for main.cpp.
    // Mock dev override (TELIM_DEBUG_PINNED=1): pin the first message
    // so the pinned bar renders in mock mode — the live path fills it
    // from getChatPinnedMessage instead.
    if (g_mock && std::getenv("TELIM_DEBUG_PINNED") &&
        g_historyState.pinnedRequestedForChat != chat.id &&
        !chat.messages.empty()) {
        g_historyState.pinnedRequestedForChat = chat.id;
        g_historyState.pinnedMessageId = chat.messages.front().id;
        g_historyState.pinnedText = chat.messages.front().text;
        // Boxes-A: the mock pin also flips the message's own pinned
        // flag (as the live updateMessageIsPinned path does), so the
        // message menu offers "Unpin message" for it.
        g_session.applyMessageIsPinned(chat.id, chat.messages.front().id,
                                       true);
    }
    g_historyState.connected =
        !g_mock && g_td.authState() == AuthState::Ready;
    g_historyState.gifTab = &g_gifTab;
    telim::history::HistoryAction action = telim::history::drawHistory(
        ui, g_session, chat.id, g_historyState, g_api);
    // GIF tab live drive (completion tranche): resolve the GIF search
    // bot once (option -> searchPublicChat), then issue debounced
    // inline queries for the picker search text. Mock mode seeds rows
    // directly and never issues a request. Boxes-A: the saved GIFs
    // (getSavedAnimations) are requested once per picker open in live
    // mode; mock mode reads the seeded Session list.
    if (g_historyState.pickerOpen &&
        g_historyState.picker.tab == telim::chathelpers::PickerTab::Gifs) {
        if (g_mock) {
            telim::completion::seedMockGifResults(g_gifTab);
        } else {
            if (!g_gifTab.savedRequested) {
                g_gifTab.savedRequested = true;
                g_gifTab.savedPendingExtra = g_api.requestSavedAnimations();
            }
            if (g_gifTab.botUsername.empty())
                g_gifTab.botUsername = g_session.optionString(
                    "animation_search_bot_username");
            if (g_gifTab.botUserId == 0 && !g_gifTab.botUsername.empty() &&
                g_gifBotRequestExtra == 0) {
                telim::Json req = telim::Json::makeObj();
                req.set("@type", telim::Json::makeStr("searchPublicChat"));
                req.set("username",
                        telim::Json::makeStr(g_gifTab.botUsername));
                g_gifBotRequestExtra = g_api.client().send(req);
            }
            std::string q = g_historyState.picker.search;
            int64_t nowMs = (int64_t)std::chrono::duration_cast<
                                std::chrono::milliseconds>(
                                std::chrono::system_clock::now()
                                    .time_since_epoch())
                                .count();
            if (telim::completion::gifSearchNeedsRequest(g_gifTab, q,
                                                         nowMs)) {
                telim::Json req =
                    telim::completion::buildGifSearchRequest(g_gifTab, q, "");
                if (!req.isObject() || req.tdType().empty()) {
                    // Unresolved bot: no request (gifSearchNeedsRequest
                    // already guards this; defensive only).
                } else {
                    g_gifTab.query.query = q;
                    g_gifTab.query.chatId = chat.id;
                    g_gifTab.query.loading = true;
                    g_gifTab.pendingExtra = g_api.client().send(req);
                }
            }
        }
    }
    // Composer send-options menu (completion tranche): silent send,
    // schedule (opens the date picker with the draft), send-when-online.
    if (action.sendMenuAction != 0) {
        using telim::menu::MenuAction;
        auto sendAct = static_cast<MenuAction>(action.sendMenuAction);
        if (sendAct == MenuAction::kSendSilent) {
            if (g_historyState.draftBuf[0] != '\0') {
                telim::SendOptions opts;
                opts.disableNotification = true;
                sendTextOrMock(chat.id, g_historyState.draftBuf,
                               g_historyState.replyToId, opts);
                telim::history::clearDraftForChat(g_session, chat.id,
                                                  g_historyState);
                g_historyState.replyToId = 0;
            }
        } else if (sendAct == MenuAction::kSendWhenOnline) {
            if (g_historyState.draftBuf[0] != '\0') {
                telim::SendOptions opts;
                opts.sendWhenOnline = true;
                sendTextOrMock(chat.id, g_historyState.draftBuf,
                               g_historyState.replyToId, opts);
                telim::history::clearDraftForChat(g_session, chat.id,
                                                  g_historyState);
                g_historyState.replyToId = 0;
            }
        } else if (sendAct == MenuAction::kSchedule) {
            if (g_historyState.draftBuf[0] != '\0') {
                g_schedulePicker =
                    telim::completion::SchedulePickerState{};
                g_schedulePicker.open = true;
                g_schedulePicker.chatId = chat.id;
                g_schedulePicker.text = g_historyState.draftBuf;
                g_schedulePicker.replyToId = g_historyState.replyToId;
            } else {
                cui_toast_ex(ui, "Type a message to schedule", nullptr);
            }
        }
    }
    // Attach button: open the send-files box for this chat.
    if (action.attachRequested) {
        g_sendFiles = telim::completion::SendFilesState{};
        g_sendFiles.open = true;
        g_sendFiles.chatId = chat.id;
        g_sendFiles.replyToId = g_historyState.replyToId;
    }
    // GIF-tab pick: send the inline result (live) or a local echo
    // (mock — the GIF itself cannot be produced offline).
    if (action.gifChosen) {
        if (!g_mock) {
            telim::Json req =
                telim::inline_bots::buildSendInlineQueryResultMessage(
                    chat.id, action.gifQueryId, action.gifResultId, false);
            (void)g_api.client().send(req);
        } else {
            telim::data::Message m;
            m.id = nextMockMsgId();
            m.text = "GIF";
            m.mine = true;
            m.date = (int64_t)std::time(nullptr);
            m.status = telim::data::Message::Status::Sent;
            g_session.addMessage(chat.id, m);
        }
    }
    // Boxes-A: per-sticker cell pick / saved-GIF pick. Live: send by
    // file id via ApiWrap. Mock: a local echo row (the sticker/GIF
    // itself cannot be produced offline).
    if (action.stickerChosen) {
        if (!g_mock) {
            g_api.sendSticker(chat.id, (int32_t)action.stickerFileId,
                              action.stickerEmoji);
        } else {
            telim::data::Message m;
            m.id = nextMockMsgId();
            m.text = action.stickerEmoji.empty()
                         ? "[Sticker]"
                         : action.stickerEmoji;
            m.mine = true;
            m.date = (int64_t)std::time(nullptr);
            m.status = telim::data::Message::Status::Sent;
            g_session.addMessage(chat.id, m);
            cui_toast_ex(ui, "Sticker sent (mock)", nullptr);
        }
    }
    if (action.savedGifChosen) {
        if (!g_mock) {
            g_api.sendAnimation(chat.id, action.savedGifFileId);
        } else {
            telim::data::Message m;
            m.id = nextMockMsgId();
            m.text = "GIF";
            m.mine = true;
            m.date = (int64_t)std::time(nullptr);
            m.status = telim::data::Message::Status::Sent;
            g_session.addMessage(chat.id, m);
            cui_toast_ex(ui, "GIF sent (mock)", nullptr);
        }
    }
    if (!action.sendText.empty()) {
        if (action.sendIsEdit) {
            if (!g_mock) {
                g_api.editMessageText(chat.id, action.sendEditMessageId,
                                      action.sendText);
            } else if (telim::data::Chat *c = g_session.chat(chat.id)) {
                for (telim::data::Message &m : c->messages)
                    if (m.id == action.sendEditMessageId) {
                        m.text = action.sendText;
                        m.edited = true;
                    }
            }
        } else {
            sendTextOrMock(chat.id, action.sendText, action.sendReplyToId);
        }
    }
    if (action.retryMessageId != 0) {
        // No resend API exists: retry sends the failed text again as a
        // new message (the failed echo stays, marked Failed).
        const telim::data::Message *m = nullptr;
        if (const telim::data::Chat *c = g_session.chat(chat.id))
            m = telim::history::findMessageInWindow(*c,
                                                    action.retryMessageId);
        if (m) sendTextOrMock(chat.id, m->text, 0);
    }
    // P2 media actions: open the viewer, play a voice/audio message,
    // or start a download for a not-yet-downloaded file.
    auto findActionMessage = [&](int64_t id) -> const telim::data::Message * {
        if (const telim::data::Chat *c = g_session.chat(chat.id))
            return telim::history::findMessageInWindow(*c, id);
        return nullptr;
    };
    if (action.openMediaMessageId != 0) {
        if (const telim::data::Message *m =
                findActionMessage(action.openMediaMessageId))
            openViewerForMessage(*m);
    }
    if (action.playVoiceMessageId != 0) {
        if (const telim::data::Message *m =
                findActionMessage(action.playVoiceMessageId))
            playVoiceMessage(*m);
    }
    if (action.downloadMediaMessageId != 0) {
        if (const telim::data::Message *m =
                findActionMessage(action.downloadMediaMessageId))
            downloadMessageMedia(*m);
    }
    if (action.menuAction != 0 && action.contextMenuMessageId != 0)
        executeMessageMenuAction(ui, action.menuAction, chat.id,
                                 action.contextMenuMessageId);
    if (action.keyboardAction.pressed)
        executeKeyboardAction(ui, action.keyboardAction, chat.id,
                              action.keyboardMessageId);
    // P2 media: player bar above the composer, and the PiP panel
    // (in-window, keeps playing while browsing) above it.
    telim::ui::mediaviewer::drawPipPanel(ui, g_viewer, g_audio);
    telim::ui::playerbar::drawPlayerBar(ui, g_playerBar, g_audio);
    cui_box_end(ui);  // col
    cui_box_end(ui);  // stack (wallpaper)
}

// ------------------------------------------------------- inspector (docked)
void draw_inspector_column(cui_ctx *ui) {
    cui_box col{};
    col.width = CUI_FILL;
    col.height = CUI_FILL;
    col.bg = CUI_COLOR_SURFACE;
    cui_column_begin(ui, &col);
    if (g_session.chats().empty()) {
        fluid::FluidInspectorData d;
        if (fluid::fluid_draw_inspector(ui, d, g_fluid.inspectorTab))
            toggleInspector();
    } else {
        const telim::data::Chat &chat = g_session.chats()[g_selected];
        fluid::FluidInspectorData d = buildInspectorData(ui, chat);
        if (fluid::fluid_draw_inspector(ui, d, g_fluid.inspectorTab))
            toggleInspector();
        handleInspectorClicks(ui, d, chat);
    }
    cui_box_end(ui);
}

// ------------------------------------------------------------- Fluid shell
void syncSplitRatios(float viewportW, const FluidShell &shell) {
    if (std::fabs(viewportW - g_lastViewportW) < 1.0f) return;
    g_lastViewportW = viewportW;
    float avail = viewportW - shell.railW;
    if (avail <= 0) return;
    // Re-derive ratios from the token widths on resize (design:
    // "clamp widths first" on resize); user drags persist otherwise.
    float listW = fluid::fluid_list_width(viewportW);
    g_fluid.listRatio = clampf(listW / avail, 260 / avail, 420 / avail);
    float rest = avail - listW;
    if (shell.inspector == InspectorMode::Docked && rest > 0)
        g_fluid.chatRatio = clampf((rest - 306) / rest, 420 / rest, (rest - 260) / rest);
}

void draw_chat_layout(cui_ctx *ui, const FluidShell &shell) {
    cui_box body{};
    body.dir = CUI_ROW;
    body.width = CUI_FILL;
    body.height = CUI_FILL;
    cui_row_begin(ui, &body);
    if (shell.railW > 0) draw_rail(ui, shell);
    if (shell.singlePane) {
        if (g_fluid.singleShowChat && !g_session.chats().empty())
            draw_chat_view(ui, shell);
        else
            draw_chat_list(ui, shell);
    } else {
        cui_split_opts sp{};
        sp.min_first = 260;
        sp.min_second = 420;
        cui_split_begin(ui, "fluid-list", &g_fluid.listRatio, &sp);
        draw_chat_list(ui, shell);
        cui_split_next(ui);
        if (shell.inspector == InspectorMode::Docked) {
            cui_split_opts sp2{};
            sp2.min_first = 420;
            sp2.min_second = 260;
            cui_split_begin(ui, "fluid-chat", &g_fluid.chatRatio, &sp2);
            draw_chat_view(ui, shell);
            cui_split_next(ui);
            draw_inspector_column(ui);
            cui_split_end(ui);
        } else {
            draw_chat_view(ui, shell);
        }
        cui_split_end(ui);
    }
    cui_box_end(ui);  // body

    // Persist split ratios when the user drags them.
    if (std::fabs(g_fluid.listRatio - g_savedListRatio) > 0.005f ||
        std::fabs(g_fluid.chatRatio - g_savedChatRatio) > 0.005f) {
        g_savedListRatio = g_fluid.listRatio;
        g_savedChatRatio = g_fluid.chatRatio;
        g_fluid.save();
    }

    // Modal overlays (PeerListBox flows, delete confirm) render last,
    // on top of the layout, in both panes.
    drawOverlayBoxes(ui);
}

// ------------------------------------------------------- login / setup screens
void draw_centered_card(cui_ctx *ui, const char *heading, const char *sub) {
    cui_box row{};
    row.dir = CUI_ROW;
    row.width = CUI_FILL;
    row.height = CUI_FILL;
    cui_row_begin(ui, &row);
    cui_spacer(ui);
    cui_box card{};
    card.width = CUI_PX(440);
    card.gap = 12;
    card.pad = 24;
    cui_column_begin(ui, &card);
    cui_heading(ui, heading, 2);
    if (sub) text(ui, sub, CUI_FONT_BODY, 13, CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
    // The caller adds fields/buttons, then ends the column and row.
}

void draw_card_end(cui_ctx *ui) {
    cui_box_end(ui);  // card column
    cui_spacer(ui);
    cui_box_end(ui);  // row
}

void draw_error(cui_ctx *ui) {
    std::string err = g_td.lastError();
    if (!err.empty())
        text(ui, err.c_str(), CUI_FONT_BODY, 13, CUI_COLOR_DANGER, false, CUI_FILL);
}

bool draw_button(cui_ctx *ui, const char *label, bool primary) {
    cui_button_opts bo{};
    bo.full_width = true;
    if (primary) bo.variant = CUI_BUTTON_PRIMARY;
    return cui_button_ex(ui, label, &bo);
}

void draw_setup(cui_ctx *ui) {
    draw_centered_card(ui, "Set up Telegram login",
                       "Telim needs your own Telegram api_id and api_hash to log in. "
                       "Get them free at my.telegram.org (takes a minute), then either "
                       "set TELIM_API_ID and TELIM_API_HASH in the environment, or write "
                       "them to ~/.config/telim/api.env as TELIM_API_ID=... and "
                       "TELIM_API_HASH=... — never share them with anyone.");
    if (draw_button(ui, "Retry", true)) g_startAttempted = false;
    if (draw_button(ui, "Continue with mock data", false)) g_mock = true;
    draw_card_end(ui);
}

// QR-first login screens (intro/ note). The welcome screen goes to the QR
// screen; phone is the fallback. The code screen has four variants driven
// by CodeInfo.typeShort: TelegramMessage (resend link), Sms (call
// countdown), Fragment (Next opens the URL), Email (masked pattern).
// There is no per-step loading spinner in tdesktop — only the connection
// state and the QR "preparing" text — so none is invented here.

void draw_welcome(cui_ctx *ui) {
    draw_centered_card(ui, "Telim",
                       "Log in to Telegram to access your chats.");
    if (draw_button(ui, "Start Messaging", true)) {
        g_welcomeDone = true;
        if (!g_qrRequested) {
            g_qrRequested = true;
            g_td.requestQrCode();
        }
    }
    if (draw_button(ui, "Log in by phone number", false)) {
        g_welcomeDone = true;
        g_phoneChosen = true;
    }
    draw_card_end(ui);
}

void draw_qr_screen(cui_ctx *ui, const std::string &link) {
    draw_centered_card(ui, "Scan From Mobile Telegram",
                       "Open Telegram on your phone, go to Settings → Devices → "
                       "Link Desktop Device, and point your phone at the code.");
    if (link.empty()) {
        text(ui, "Preparing your QR code…", CUI_FONT_BODY, 13,
             CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
    } else {
        if (link != g_qrMatrixLink) {
            g_qrMatrixLink = link;
            if (!telim::qr::encode(link, telim::qr::Level::M, g_qrMatrix)) {
                g_qrMatrix = telim::qr::Matrix{};
                text(ui, "Could not build the QR code for this link.",
                     CUI_FONT_BODY, 13, CUI_COLOR_DANGER, false, CUI_FILL);
            }
        }
        if (g_qrMatrix.size > 0) {
            cui_box row{};
            row.dir = CUI_ROW;
            row.width = CUI_FILL;
            row.align = CUI_ALIGN_CENTER;
            cui_row_begin(ui, &row);
            cui_spacer(ui);
            telim::kit::qrImage(ui, g_qrMatrix, link, 180, g_qrCache);
            cui_spacer(ui);
            cui_box_end(ui);
        }
        text(ui, "1. Open Telegram on your phone", CUI_FONT_BODY, 13,
             CUI_COLOR_FOREGROUND, false, CUI_FILL);
        text(ui, "2. Go to Settings → Devices → Link Desktop Device",
             CUI_FONT_BODY, 13, CUI_COLOR_FOREGROUND, false, CUI_FILL);
        text(ui, "3. Point your phone at the code", CUI_FONT_BODY, 13,
             CUI_COLOR_FOREGROUND, false, CUI_FILL);
        text(ui, "Waiting for your phone to confirm…", CUI_FONT_BODY, 13,
             CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
    }
    // No passkey link: the platform WebAuthn ceremony does not exist yet
    // (P3), so the link stays hidden exactly as tdesktop hides it when
    // unsupported (intro_qr.cpp:375).
    if (draw_button(ui, "Log in by phone number", false)) {
        g_phoneChosen = true;
        if (g_td.authState() == AuthState::WaitOtherDevice) {
            // TDLib 1.8.71 cannot go QR -> phone in-session: reset the
            // (still unauthorized) auth state and start over at the
            // phone screen. See TdClient::resetAuth().
            g_qrRequested = false;
            g_qrMatrixLink.clear();
            g_td.resetAuth(g_creds);
        }
    }
    draw_card_end(ui);
}

void draw_phone_screen(cui_ctx *ui) {
    draw_centered_card(ui, "Your Phone Number",
                       "Enter your phone number with its country code.");
    // Country picker (static public dial-code data, see kCountries).
    cui_menu_opts mo{};
    mo.width = 300;
    if (cui_menu_begin(ui, g_countryName, &mo)) {
        for (const Country &c : kCountries) {
            cui_menu_item_opts io{};
            if (cui_menu_item_ex(ui, (std::string(c.name) + "  " + c.code).c_str(), &io)) {
                std::snprintf(g_countryName, sizeof g_countryName, "%s", c.name);
                std::snprintf(g_countryCode, sizeof g_countryCode, "%s", c.code);
            }
        }
        cui_menu_end(ui);
    }
    cui_box row{};
    row.dir = CUI_ROW;
    row.gap = 8;
    row.width = CUI_FILL;
    cui_row_begin(ui, &row);
    telim::kit::FieldOpts co{};
    co.placeholder = "+1";
    co.autofocus = false;
    telim::kit::field(ui, "country-code", g_countryCode, sizeof g_countryCode, co);
    telim::kit::FieldOpts po{};
    po.placeholder = "555 123 4567";
    po.autofocus = true;
    int ev = telim::kit::field(ui, "phone", g_phone, sizeof g_phone, po);
    cui_box_end(ui);
    std::string err = g_td.lastError();
    bool clicked = draw_button(ui, "Continue", true);
    bool go = (ev & CUI_SUBMITTED) || clicked;
    if (go) {
        std::string digits;
        for (char c : std::string(g_phone))
            if (c >= '0' && c <= '9') digits += c;
        if (digits.size() <= 1) {
            err = "Enter a valid phone number.";
        } else {
            std::string full = std::string(g_countryCode) + digits;
            if (g_td.authState() == AuthState::WaitOtherDevice) {
                // Same QR -> phone reset as the QR screen's link.
                g_qrRequested = false;
                g_qrMatrixLink.clear();
                std::snprintf(g_pendingPhone, sizeof g_pendingPhone, "%s", full.c_str());
                g_phonePending = true;
                g_td.resetAuth(g_creds);
            } else {
                g_td.sendPhoneNumber(full);
            }
        }
    }
    if (draw_button(ui, "Log in with QR code", false)) {
        g_phoneChosen = false;
        if (!g_qrRequested) {
            g_qrRequested = true;
            g_td.requestQrCode();
        }
    }
    if (!err.empty()) draw_error(ui);
    draw_card_end(ui);
}

void draw_code_screen(cui_ctx *ui, const telim::CodeInfo &info, bool emailCode) {
    int length = info.length > 0 ? info.length : 5;
    if (length != g_codeLength) {
        g_codeLength = length;
        g_code[0] = '\0';
        g_codeDeadline = 0;
        g_callTriggered = false;
        g_codeSubmitted = false;
        g_codeError[0] = '\0';
    }
    bool fragment = info.typeShort == "Fragment";
    std::string title = fragment ? "Fragment"
                        : info.phoneNumber.empty() ? "Enter the code" : info.phoneNumber;
    std::string desc;
    if (emailCode) {
        desc = "We sent the code to " +
               (info.emailPattern.empty() ? "your email address" : info.emailPattern) + ".";
    } else if (info.typeShort == "TelegramMessage") {
        desc = "We sent the code to your Telegram account.";
    } else if (info.typeShort == "Sms") {
        desc = "We sent the code by SMS to " +
               (info.phoneNumber.empty() ? "your phone" : info.phoneNumber) + ".";
    } else if (info.typeShort == "Call") {
        desc = "Telegram is calling you now.";
    } else if (fragment) {
        desc = "Open the Fragment link to confirm this login, then enter the code below.";
    } else {
        desc = "Telegram sent a login code to your account.";
    }
    draw_centered_card(ui, title.c_str(), desc.c_str());
    int ev = telim::kit::codeInput(ui, "login-code", g_code, sizeof g_code,
                                   length, true, g_codeError);
    bool complete = (ev & telim::kit::KitCodeComplete) != 0;
    bool submitted = (ev & telim::kit::KitCodeSubmitted) != 0;
    if ((complete || submitted) && !g_codeSubmitted && g_code[0] != '\0') {
        g_codeSubmitted = true;
        if (emailCode)
            g_td.checkEmailCode(g_code);
        else
            g_td.checkCode(g_code);
    }
    // SMS + call countdown: "Telegram will call you in M:SS", then
    // "Calling…" and a resend triggers the voice call (intro_code.cpp:301).
    if (info.typeShort == "Sms" && info.nextType == "Call" && info.timeout > 0) {
        int64_t now = (int64_t)std::time(nullptr);
        if (g_codeDeadline == 0) g_codeDeadline = now + info.timeout;
        int64_t left = g_codeDeadline - now;
        if (left > 0) {
            char buf[64];
            std::snprintf(buf, sizeof buf, "Telegram will call you in %lld:%02lld",
                          (long long)(left / 60), (long long)(left % 60));
            text(ui, buf, CUI_FONT_BODY, 13, CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
        } else if (!g_callTriggered) {
            g_callTriggered = true;
            g_td.resendCode();
            text(ui, "Calling…", CUI_FONT_BODY, 13, CUI_COLOR_TEXT_SECONDARY, false,
                 CUI_FILL);
        } else {
            text(ui, "Calling…", CUI_FONT_BODY, 13, CUI_COLOR_TEXT_SECONDARY, false,
                 CUI_FILL);
        }
    }
    if (fragment && !info.fragmentUrl.empty()) {
        if (draw_button(ui, "Open Fragment", true))
            cui_app_open_url(info.fragmentUrl.c_str());
    }
    if (info.typeShort == "TelegramMessage") {
        if (draw_button(ui, "Didn't get the code?", false)) {
            g_td.resendCode();
            cui_toast_ex(ui, "Code re-sent", nullptr);
        }
    }
    // Back: TDLib has no cancelAuthenticationCode (verified absent from
    // td_api.tl), so leaving just navigates locally — the code stays
    // valid server-side.
    if (draw_button(ui, "Back to phone number", false)) {
        g_phoneChosen = true;
        g_code[0] = '\0';
        g_codeSubmitted = false;
        g_codeError[0] = '\0';
    }
    draw_card_end(ui);
}

void draw_email_screen(cui_ctx *ui) {
    draw_centered_card(ui, "Log in by email",
                       "Enter the email address for this account.");
    telim::kit::FieldOpts eo{};
    eo.placeholder = "you@example.com";
    eo.autofocus = true;
    int ev = telim::kit::field(ui, "email", g_email, sizeof g_email, eo);
    bool clicked = draw_button(ui, "Continue", true);
    if (((ev & CUI_SUBMITTED) || clicked) && g_email[0] != '\0')
        g_td.setEmailAddress(g_email);
    std::string err = g_td.lastError();
    if (!err.empty()) draw_error(ui);
    draw_card_end(ui);
}

void draw_password_screen(cui_ctx *ui) {
    draw_centered_card(ui, "Two-step verification",
                       "This account has two-step verification enabled.");
    if (!g_passwordRecoveryMode) {
        text(ui, "Enter your Telegram password.", CUI_FONT_BODY, 13,
             CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
        // Password hint (Completion B): authorizationStateWaitPassword
        // carries password_hint (td_api.tl:267). Shown when TDLib sent
        // one; the earlier claim in this file that the auth state has
        // no hint was wrong.
        std::string hint = g_td.passwordHint();
        if (!hint.empty())
            text(ui, ("Hint: " + hint).c_str(), CUI_FONT_BODY, 13,
                 CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
        telim::kit::FieldOpts po{};
        po.placeholder = "Password";
        po.password = true;
        po.autofocus = true;
        int ev = telim::kit::field(ui, "password", g_password, sizeof g_password, po);
        bool clicked = draw_button(ui, "Continue", true);
        if (((ev & CUI_SUBMITTED) || clicked) && g_password[0] != '\0') {
            g_td.checkPassword(g_password);
            g_password[0] = '\0';
        }
        if (draw_button(ui, "Forgot password?", false)) {
            g_passwordRecoveryMode = true;
            g_td.requestPasswordRecovery();
        }
    } else {
        text(ui, "We sent a recovery code to your email. Enter it below.",
             CUI_FONT_BODY, 13, CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
        telim::kit::FieldOpts ro{};
        ro.placeholder = "Recovery code";
        ro.autofocus = true;
        int ev = telim::kit::field(ui, "recovery-code", g_recoveryCode,
                                   sizeof g_recoveryCode, ro);
        bool clicked = draw_button(ui, "Submit", true);
        if (((ev & CUI_SUBMITTED) || clicked) && g_recoveryCode[0] != '\0') {
            g_td.checkPasswordRecoveryCode(g_recoveryCode);
            g_recoveryCode[0] = '\0';
        }
        if (draw_button(ui, "Try password instead", false))
            g_passwordRecoveryMode = false;
    }
    std::string err = g_td.lastError();
    if (!err.empty()) draw_error(ui);
    // Reset account: confirm box, then deleteAccount("Forgot password").
    // TDLib deletes the account after a week (td_api.tl note).
    if (draw_button(ui, "Reset account", false)) g_resetConfirmOpen = true;
    if (g_resetConfirmOpen) {
        int r = telim::kit::confirmBox(
            ui, "Reset account",
            "This deletes your Telegram account. The deletion takes effect "
            "after a week, and cannot be undone. Are you sure?",
            "Reset account", "Cancel", true, false, &g_resetConfirmOpen);
        if (r == 1) {
            g_td.deleteAccount("Forgot password", "");
            cui_toast_ex(ui, "Account reset requested", nullptr);
        }
    }
    draw_card_end(ui);
}

void draw_registration_screen(cui_ctx *ui, const telim::TermsInfo &terms) {
    draw_centered_card(ui, "Create your account",
                       "This phone number is not registered yet. "
                       "Enter your name to create the account.");
    // Terms gate: the terms box is shown on entry and submission waits
    // for agreement (intro_signup.cpp:201).
    if (!terms.text.empty() && !g_termsAgreed && !g_termsOpen) g_termsOpen = true;
    telim::kit::FieldOpts fo{};
    fo.placeholder = "First name";
    fo.autofocus = true;
    telim::kit::field(ui, "first-name", g_firstName, sizeof g_firstName, fo);
    telim::kit::FieldOpts lo{};
    lo.placeholder = "Last name (optional)";
    telim::kit::field(ui, "last-name", g_lastName, sizeof g_lastName, lo);
    // Profile photo (Completion B): setProfilePhoto needs an
    // authorized client, so the photo is chosen right after the
    // account is created — Settings → My Account → Set profile photo.
    // A toast at the first Ready reminds the user (see frame()).
    text(ui, "You can set a profile photo right after creating your "
             "account (Settings → My Account).",
         CUI_FONT_BODY, 12, CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
    if (draw_button(ui, "Create account", true) && g_firstName[0] != '\0') {
        if (!terms.text.empty() && !g_termsAgreed) {
            g_termsOpen = true;
        } else {
            g_justRegistered = true;
            g_td.registerUser(g_firstName, g_lastName);
        }
    }
    std::string err = g_td.lastError();
    if (!err.empty()) draw_error(ui);
    draw_card_end(ui);
    if (g_termsOpen && !terms.text.empty()) {
        int r = telim::kit::confirmBox(ui, "Terms of Service", terms.text.c_str(),
                                       "Agree", "Decline", false, true,
                                       &g_termsOpen);
        if (r == 1) g_termsAgreed = true;
        // Decline just closes the box; creating the account re-opens it.
    }
}

void draw_login(cui_ctx *ui, AuthState auth) {
    switch (auth) {
        case AuthState::WaitPhoneNumber:
            if (!g_welcomeDone) {
                draw_welcome(ui);
            } else if (g_phoneChosen) {
                draw_phone_screen(ui);
            } else {
                // QR-first: request the code once, then show the QR screen
                // ("Preparing…" until the link arrives).
                if (!g_qrRequested) {
                    g_qrRequested = true;
                    g_td.requestQrCode();
                }
                draw_qr_screen(ui, g_td.qrLink());
            }
            break;
        case AuthState::WaitOtherDevice:
            draw_qr_screen(ui, g_td.qrLink());
            break;
        case AuthState::WaitCode:
            draw_code_screen(ui, g_td.codeInfo(), false);
            break;
        case AuthState::WaitEmailAddress:
            draw_email_screen(ui);
            break;
        case AuthState::WaitEmailCode:
            draw_code_screen(ui, g_td.codeInfo(), true);
            break;
        case AuthState::WaitPassword:
            draw_password_screen(ui);
            break;
        case AuthState::WaitRegistration:
            draw_registration_screen(ui, g_td.registrationTerms());
            break;
        case AuthState::Error: {
            draw_centered_card(ui, "Something went wrong", nullptr);
            draw_error(ui);
            if (draw_button(ui, "Retry", true)) restartClient();
            draw_card_end(ui);
            break;
        }
        default:  // WaitTdlibParameters / WaitEncryptionKey / LoggingOut
            draw_centered_card(ui, "Connecting to Telegram…", nullptr);
            draw_card_end(ui);
            break;
    }
}

// Mock-mode dev override (TELIM_LOGIN_SCREEN): renders one login screen
// with fake data so the screens can be screenshotted without a network.
void draw_login_mock(cui_ctx *ui) {
    if (g_mockLoginScreen == "qr") {
        draw_qr_screen(ui, "tg://login?token=MOCKQR1234567890abcdefghij");
    } else if (g_mockLoginScreen == "phone") {
        g_welcomeDone = true;
        g_phoneChosen = true;
        draw_phone_screen(ui);
    } else if (g_mockLoginScreen == "code") {
        telim::CodeInfo info;
        info.phoneNumber = "+1 555 123 4567";
        info.type = "authenticationCodeTypeTelegramMessage";
        info.typeShort = "TelegramMessage";
        info.length = 5;
        draw_code_screen(ui, info, false);
    } else if (g_mockLoginScreen == "code-sms") {
        telim::CodeInfo info;
        info.phoneNumber = "+1 555 123 4567";
        info.type = "authenticationCodeTypeSms";
        info.typeShort = "Sms";
        info.length = 5;
        info.timeout = 60;
        info.nextType = "Call";
        draw_code_screen(ui, info, false);
    } else if (g_mockLoginScreen == "email") {
        telim::CodeInfo info;
        info.type = "authenticationCodeTypeEmail";
        info.typeShort = "Email";
        info.length = 6;
        info.emailPattern = "j***@example.com";
        draw_code_screen(ui, info, true);
    } else if (g_mockLoginScreen == "password") {
        draw_password_screen(ui);
    } else if (g_mockLoginScreen == "registration") {
        telim::TermsInfo terms;
        terms.text = "Mock terms of service for the registration screen.";
        draw_registration_screen(ui, terms);
    } else {
        draw_welcome(ui);
    }
}

void clearLiveState() {
    g_session.clear();
    g_selected = 0;
    g_selectedChatId = 0;
    g_chatsRequested = false;
    g_wasReady = false;
}

// ------------------------------------------------------------- settings dialog
// Real, working appearance settings only. Everything else the design
// system lists for Settings (language, notifications, storage, account)
// has no backend in P1/P2 and is therefore not shown as a control.
// Profiles + settings tranche: the settings dialog is now the full
// settings/ host (settings.md §1–2) — search-indexed, deep-linkable,
// all screens. The old appearance-only dialog (theme + passcode +
// auto-lock + work mode) is folded into it: theme/compact density live
// on Main and Chat, passcode + auto-lock on the Passcode screen, work
// mode on Advanced. The Fluid theme state stays the live source of
// truth for the current session; the store persists the choice.
void draw_settings(cui_ctx *ui) {
    if (!g_fluid.settingsOpen) return;
    bool open = g_fluid.settingsOpen;
    std::string accountName = g_mock ? "Demo User" : "";
    telim::settingsui::drawSettings(ui, g_settingsUi, open, g_session,
                                    g_api, g_settingsStore, g_shell,
                                    g_mock, accountName);
    if (!open) {
        g_fluid.settingsOpen = false;
        g_settingsStore.save();
    }
    // Sync store -> Fluid (the theme toggles write the store).
    if (g_settingsStore.dark() != g_fluid.dark) {
        g_fluid.dark = g_settingsStore.dark();
        g_fluid.save();
    }
    if (g_settingsStore.compactDensity() != g_fluid.compactDensity) {
        g_fluid.compactDensity = g_settingsStore.compactDensity();
        g_fluid.save();
    }
    // Wallpaper (Fluid pack v2): the settings row writes the store;
    // sync it into FluidState like dark/compactDensity above. Only the
    // four pack ids persist (anything else means none).
    {
        std::string w = g_settingsStore.get("wallpaper", "");
        if (w != "flow" && w != "orbit" && w != "doodle" && w != "mesh")
            w.clear();
        if (w != g_fluid.wallpaper) {
            g_fluid.wallpaper = w;
            g_fluid.save();
        }
    }
}

// Info panes (info.md): the full-pane dialogs opened from the
// inspector tab strip. Drawn whenever a pane is open, independent of
// the settings dialog.
void draw_info_panes(cui_ctx *ui) {
    telim::info::drawInfoDialogs(ui, g_infoState, g_session, g_api,
                                 g_mock);
}

// Features tranche surfaces (calls, inline bots, tgw, Passport,
// payments, IV, export, statistics pages, WebAuthn). Each module's
// draw function is a no-op while its surface is closed, except the
// IV reader, export panel, inline results panel and passkeys page,
// which are gated here on the TELIM_DEBUG_* open flags. Drawn on
// every frame branch, like draw_settings/draw_info_panes.
void draw_accounts_panel(cui_ctx *ui);  // defined below (before frame())

void draw_features(cui_ctx *ui) {
    // Calls: panels guard on their own state (Idle / show* flags).
    telim::calls::drawGroupCallTopBar(ui, g_callsState, g_session, g_td,
                                      g_mock);
    telim::calls::drawCallPanel(ui, g_callsState, g_session, g_td, g_mock);
    telim::calls::drawGroupCallPanel(ui, g_callsState, g_session, g_td,
                                     g_mock);
    telim::calls::drawCallsHistoryDialog(ui, g_callsState, g_session, g_td,
                                         g_mock);
    telim::calls::drawGroupCallSettingsDialog(ui, g_callsState, g_session,
                                              g_td, g_mock);
    telim::calls::drawGroupCallInviteDialog(ui, g_callsState, g_session,
                                            g_td, g_mock);
    telim::calls::drawRecordingDialog(ui, g_callsState, g_session, g_td,
                                      g_mock);
    telim::calls::drawRtmpDialog(ui, g_callsState, g_session, g_td, g_mock);
    telim::calls::drawChooseJoinAsDialog(ui, g_callsState, g_session, g_td,
                                         g_mock);
    telim::calls::drawScreenShareDialog(ui, g_callsState, g_session, g_td,
                                        g_mock);
    telim::calls::drawConferenceJoinDialog(ui, g_callsState, g_session,
                                           g_td, g_mock);
    telim::calls::drawCallDebugDialog(ui, g_callsState, g_session, g_td,
                                      g_mock);
    telim::calls::drawRatingCard(ui, g_callsState, g_session, g_td, g_mock);
    // Inline bots + tgw.
    telim::inline_bots::drawInlineResultsPanel(ui, g_inlineBotsState,
                                               g_session, g_td, g_mock);
    if (g_inlineBotsState.attachMenuOpen)
        telim::inline_bots::drawAttachMenuBots(ui, g_inlineBotsState,
                                               "Group", false, false);
    telim::inline_bots::drawMiniAppConfirmDialog(ui, g_inlineBotsState);
    telim::inline_bots::drawPreparedPreviewDialog(ui, g_inlineBotsState);
    telim::inline_bots::drawDownloadFileDialog(ui, g_inlineBotsState);
    if (g_inlineBotsState.downloadsPanelOpen)
        telim::inline_bots::drawInlineDownloadsPanel(ui, g_inlineBotsState);
    if (g_inlineBotsState.webAppPanelOpen)
        telim::inline_bots::drawMiniAppPanel(ui, g_inlineBotsState, g_td,
                                             g_mock);
    telim::tgw::drawWidgetBubble(ui, g_tgwState, g_session, g_td, g_mock);
    telim::tgw::drawBotWidgetPage(ui, g_tgwState, g_session, g_td, g_mock);
    telim::tgw::drawWidgetLogDialog(ui, g_tgwState);
    // Passport + payments (guard on state.open themselves).
    telim::passport::drawPassportDialog(ui, g_passportState, g_session,
                                        g_api, g_mock);
    telim::payments::drawPaymentsDialog(ui, g_paymentState, g_session,
                                        g_api, g_mock);
    // Boxes group C: story drafts/privacy, reactions settings, star
    // gift, sticker creator, future owner (each guards on its own
    // state.open).
    telim::boxes_c::drawBoxesC(ui, g_boxesCState, &g_api, g_mock);
    // Instant View + export (gated on the state open flags).
    if (g_ivState.open)
        telim::iv::drawInstantView(ui, g_ivState, g_td, g_mock);
    if (g_exportState.open)
        telim::exporter::drawExportPanel(ui, g_exportState, g_session, g_td,
                                         g_mock);
    // Statistics full pages (extend the info/ statistics pane).
    if (g_statsOpen == 1)
        telim::info::drawStatisticsPage(ui, g_statsPageState, g_session,
                                        g_api, g_selectedChatId, g_mock);
    else if (g_statsOpen == 2)
        telim::info::drawMessageStatisticsPage(ui, g_statsPageState,
                                               g_session, g_api,
                                               g_selectedChatId,
                                               g_statsMessageId, g_mock);
    else if (g_statsOpen == 3)
        telim::info::drawRevenueStatisticsPage(ui, g_statsPageState, g_td,
                                               g_statsRevenueChatId, g_mock);
    if (!g_statsPageState.open) g_statsOpen = 0;
    // WebAuthn passkeys page (gated on the state open flag; the
    // settings deep link tg://settings/passkeys is a follow-up).
    if (g_passkeyState.pageOpen)
        telim::webauthn::drawPasskeysPage(ui, g_passkeyState, g_session,
                                          g_td, g_mock);
    telim::webauthn::drawCableBox(ui, g_passkeyState, g_session, g_td,
                                  g_mock);
    telim::webauthn::drawTouchBox(ui, g_passkeyState, g_session, g_td,
                                  g_mock);
    telim::webauthn::drawPinBox(ui, g_passkeyState, g_session, g_td, g_mock);
    telim::webauthn::drawDeletePasskeyDialog(ui, g_passkeyState, g_session,
                                             g_td, g_mock);
    telim::webauthn::drawPasskeysIntroBox(ui, g_passkeyState, g_session,
                                          g_td, g_mock);
    // Wallet + News tracks (P3). Wallet dialogs guard on their own
    // state; News dialogs guard on the controller's *Open flags.
    telim::walletui::drawWalletDialogs(ui, g_walletState, g_mock);
    telim::newsui::drawNewsSection(ui, g_news, g_newsUi, g_mock);
    telim::newsui::drawNewsSettings(ui, g_news, g_newsUi, g_mock);
    telim::newsui::drawNewsInterests(ui, g_news, g_newsUi, g_mock);
    telim::newsui::drawNewsSources(ui, g_news, g_newsUi, g_mock);
    telim::newsui::drawNewsHiddenChannels(ui, g_news, g_newsUi, g_mock);
    // Completion C: live-stream viewer panel (mock/local playback
    // through the StreamPlayer; segment-fed live playback through the
    // feeder — pumpLiveStream drives the fetch loop once per frame).
    pumpLiveStream();
    if (g_liveStream.open)
        telim::ui::livestream::drawLiveStreamPanel(ui, g_liveStream,
                                                   g_livePlayer, &g_audio);
    // News runtime pump (debounced saves, read-mark send/retry,
    // batched events, metrics flush) — once a second is enough; all
    // deadlines are second-granular. No transport exists yet, so live
    // mode passes nullptr (stub refusal -> silent retries).
    {
        static int64_t lastNewsTick = 0;
        int64_t now = (int64_t)std::time(nullptr);
        if (now != lastNewsTick) {
            lastNewsTick = now;
            telim::newsui::tickNews(g_news, g_newsUi, nullptr, now,
                                    g_mock);
        }
    }
    // Accounts panel (Completion B): drawn here so it renders on every
    // frame path (mock, locked, live), like the other feature dialogs.
    if (g_accountsOpen) draw_accounts_panel(ui);
}

// ---------------------------------------------------------------- frame
// ------------------------------------------------------- shell helpers
std::string g_lastSeenError;  // last TDLib error already surfaced
std::string g_lastTitle;      // last window title set (avoid re-setting)

void activateMenuRow(cui_ctx *ui, const std::string &id) {
    g_shell.noteActivity();
    if (id == "saved") {
        const auto &chats = g_session.chats();
        for (int i = 0; i < (int)chats.size(); i++) {
            if (chats[i].kind == "Saved") {
                selectChat(i);
                return;
            }
        }
        cui_toast_ex(ui, "Saved Messages is empty", nullptr);
    } else if (id == "settings") {
        g_fluid.settingsOpen = true;
    } else if (id == "accounts") {
        g_accountsOpen = true;
    } else if (id == "new-secret") {
        g_secretBoxState = telim::boxes::PeerListBoxState{};
        g_secretBoxOpen = true;
    } else if (id == "wallet") {
        telim::walletui::openWalletPanel(g_walletState, g_mock);
    } else if (id == "news") {
        if (telim::news::newsAvailable(
                g_mock ? telim::news::NewsMode::Mock
                       : telim::news::NewsMode::Live,
                /*transportReady=*/false)) {
            telim::newsui::openNewsSection(g_news, g_newsUi, g_mock,
                                           /*transportReady=*/false);
        } else {
            cui_toast_ex(ui, "News needs the custom MTProto transport (P3)",
                         nullptr);
        }
    } else if (id == "live-stream") {
        // Stream tranche: live-stream viewer. Mock mode plays the demo
        // video as a labelled MOCK stream; live mode opens the panel
        // and starts the segment feeder for the call — with no call id
        // from the menu the feeder honestly reports that no live
        // stream is selected (a real call id comes from the call's
        // own UI, which does not exist yet — see the report).
        if (g_mock && !g_fixturesDir.empty()) {
            g_liveStream.openMock("Demo live stream", "Telegram News",
                                  g_fixturesDir + "/video.mp4", 3.0);
            g_liveStream.addChatMessage(
                {"Alice", "Hello from the mock chat!", 0, false});
        } else if (g_mock) {
            cui_toast_ex(ui, "No demo media available for the live stream",
                         nullptr);
        } else {
            g_liveStream.openLive(0, "Live stream", "");
        }
    } else if (id == "night-mode") {
        g_fluid.dark = !g_fluid.dark;
        g_fluid.save();
    } else if (id == "lock") {
        if (g_shell.hasPasscode()) g_shell.lock();
    } else if (id == "logout") {
        g_logoutConfirmOpen = true;
    }
}

void handleTrayAction(cui_ctx *ui, const telim::tray::Action &a) {
    using telim::tray::ActionKind;
    switch (a.kind) {
        case ActionKind::ToggleShowHide:
            if (g_windowVisible) {
                cui_app_minimize(nullptr);
                g_windowVisible = false;
            } else {
                cui_app_restore(nullptr);
                g_windowVisible = true;
            }
            break;
        case ActionKind::Quit:
            g_td.stop();
            std::exit(0);
        case ActionKind::ToggleNotifications:
            g_shell.toggleNotifications();
            break;
        case ActionKind::ActivateAccount:
            // Tray per-account entry (main-session.md §5.1): switch the
            // active account — the client restarts on that account's
            // data dir and the chat list reloads. Also re-shows the
            // window (a tray click means the user wants to see it).
            if (!a.accountId.empty()) switchAccount(a.accountId);
            cui_app_restore(nullptr);
            g_windowVisible = true;
            break;
        case ActionKind::OpenAccountNewWindow:
            cui_toast_ex(ui, "Multiple windows arrive in P3", nullptr);
            break;
    }
}

void updateWindowTitle() {
    std::string active;
    int chatUnread = 0;
    if (g_selected >= 0 && g_selected < (int)g_session.chats().size()) {
        const telim::data::Chat &c = g_session.chats()[g_selected];
        active = c.title;
        chatUnread = c.unread;
    }
    // Multi-account (Completion B): the active account's label (the
    // logged-in user's name, synced in frame()) and whether more than
    // one account is registered.
    std::string accountName;
    if (const telim::accounts::Account *acc = g_accounts.active())
        accountName = acc->label;
    bool multiAccount = g_accounts.accounts().size() > 1;
    std::string title = telim::shell::windowTitle(
        active, chatUnread, accountName, multiAccount,
        unreadForFilter(fluid::ChatFilter::All), g_shell.locked());
    if (title != g_lastTitle) {
        g_lastTitle = title;
        cui_app_set_title(nullptr, title.c_str());
    }
}

void draw_lock_screen(cui_ctx *ui) {
    draw_centered_card(ui, "Telim is locked",
                       "Enter your passcode to unlock Telim.");
    telim::kit::FieldOpts po{};
    po.placeholder = "Passcode";
    po.password = true;
    po.autofocus = true;
    int ev = telim::kit::field(ui, "unlock-passcode", g_passcodeTry,
                               sizeof g_passcodeTry, po);
    bool clicked = draw_button(ui, "Unlock", true);
    if (((ev & CUI_SUBMITTED) || clicked) && g_passcodeTry[0] != '\0') {
        std::string err;
        if (g_shell.verifyPasscode(g_passcodeTry, err)) {
            g_shell.unlock();
            g_passcodeTry[0] = '\0';
            g_passcodeError[0] = '\0';
        } else {
            std::snprintf(g_passcodeError, sizeof g_passcodeError, "%s", err.c_str());
            g_passcodeTry[0] = '\0';
        }
    }
    if (g_passcodeError[0] != '\0')
        text(ui, g_passcodeError, CUI_FONT_BODY, 13, CUI_COLOR_DANGER, false,
             CUI_FILL);
    draw_card_end(ui);
}

void draw_setup_email_screen(cui_ctx *ui) {
    using telim::shell::Shell;
    Shell::EmailLock st = g_shell.emailLock();
    if (st == Shell::EmailLock::WantEmail) {
        draw_centered_card(ui, "Set up a login email",
                           "Add an email address so you can recover this "
                           "account if you forget your password.");
        telim::kit::FieldOpts eo{};
        eo.placeholder = "you@example.com";
        eo.autofocus = true;
        int ev = telim::kit::field(ui, "setup-email", g_setupEmail,
                                   sizeof g_setupEmail, eo);
        bool clicked = draw_button(ui, "Send code", true);
        if (((ev & CUI_SUBMITTED) || clicked) && g_setupEmail[0] != '\0') {
            g_shell.startEmailCodeRequest(g_td, g_setupEmail);
            g_setupEmailError[0] = '\0';
        }
        if (g_setupEmailError[0] != '\0')
            text(ui, g_setupEmailError, CUI_FONT_BODY, 13, CUI_COLOR_DANGER,
                 false, CUI_FILL);
        if (draw_button(ui, "Not now", false)) g_shell.setEmailLock(Shell::EmailLock::Done);
        draw_card_end(ui);
    } else if (st == Shell::EmailLock::WantCode) {
        std::string confirmDesc = "We sent a code to " + g_shell.emailPattern() + ".";
        draw_centered_card(ui, "Confirm your email", confirmDesc.c_str());
        telim::kit::FieldOpts co{};
        co.placeholder = "Code";
        co.autofocus = true;
        int ev = telim::kit::field(ui, "setup-email-code", g_setupEmailCode,
                                   sizeof g_setupEmailCode, co);
        bool clicked = draw_button(ui, "Confirm", true);
        if (((ev & CUI_SUBMITTED) || clicked) && g_setupEmailCode[0] != '\0') {
            g_shell.submitEmailCode(g_td, g_setupEmailCode);
            g_setupEmailCode[0] = '\0';
        }
        if (g_setupEmailError[0] != '\0')
            text(ui, g_setupEmailError, CUI_FONT_BODY, 13, CUI_COLOR_DANGER,
                 false, CUI_FILL);
        if (draw_button(ui, "Back", false)) g_shell.setEmailLock(Shell::EmailLock::WantEmail);
        draw_card_end(ui);
    }
}

// Connecting bubble (display-only: TDLib has no "Try now" action).
// Drawn as a bottom status strip inside the root column, under the chat
// layout, whenever the connection is not Ready.
void draw_connecting_strip(cui_ctx *ui) {
    const char *msg = nullptr;
    switch (g_td.connectionState()) {
        case telim::ConnectionState::WaitingForNetwork:
            msg = "Waiting for network…";
            break;
        case telim::ConnectionState::ConnectingToProxy:
            msg = "Connecting to proxy…";
            break;
        case telim::ConnectionState::Connecting:
            msg = "Connecting to Telegram…";
            break;
        case telim::ConnectionState::Updating:
            msg = "Updating…";
            break;
        default:
            return;
    }
    cui_box strip{};
    strip.width = CUI_FILL;
    strip.height = CUI_PX(28);
    strip.bg = CUI_COLOR_SURFACE;
    strip.pad_x = 12;
    strip.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &strip);
    text(ui, msg, CUI_FONT_BODY, 12, CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
    cui_box_end(ui);
}

// Terms lock (server-pushed updateTermsOfService): a persistent modal
// that cannot be closed by Escape or outside click. Agree accepts the
// terms; Decline goes through a second box and a delete confirm.
void draw_terms_lock(cui_ctx *ui) {
    telim::TermsInfo terms = g_td.pendingTerms();
    if (terms.id.empty()) return;
    if (g_termsDeleteOpen) {
        int r = telim::kit::confirmBox(
            ui, "Decline terms and delete account",
            "Declining the new terms deletes your Telegram account. "
            "Are you sure?",
            "Delete account", "Back", true, false, &g_termsDeleteOpen);
        if (r == 1) {
            g_td.deleteAccount("Decline ToS update", "");
            g_termsDeclineOpen = false;
        } else if (r == -1) {  // "Back" (cancel button)
            g_termsDeleteOpen = false;
            g_termsDeclineOpen = true;
        }
        return;
    }
    if (g_termsDeclineOpen) {
        int r = telim::kit::confirmBox(
            ui, "New terms of service",
            "Sorry, but you cannot continue using Telegram without "
            "accepting the new terms.",
            "Decline and delete account", "Back", true, false,
            &g_termsDeclineOpen);
        if (r == 1) {
            g_termsDeleteOpen = true;
            g_termsDeclineOpen = false;
        } else if (r == -1) {  // "Back" (cancel button)
            g_termsDeclineOpen = false;
        }
        return;
    }
    int r = telim::kit::confirmBox(ui, "New terms of service", terms.text.c_str(),
                                   "Agree", "Decline", false, true, &g_termsOpen);
    if (r == 1) g_td.acceptTerms(terms.id);
    else if (r == -1) g_termsDeclineOpen = true;  // "Decline" (cancel button)
}

// ------------------------------------------------- accounts panel (Completion B)
// Lists the registered accounts, switches the active one (the client
// restarts on that account's data dir), adds a new one (login flow for
// a fresh dir) and removes one. Removing deletes the LOCAL data dir
// only — the server-side session is ended via Settings → Active
// sessions → Terminate, or expires on its own; the toast says so.
//
// The panel is a cui_dialog_begin overlay (like kit::confirmBox). It
// must NOT use draw_centered_card: that helper is a flow child with
// CUI_FILL height, so drawn at the end of the frame it only gets the
// leftover strip below the body and appears as a cut-off bottom band
// (the same trap the photo editor hit — see handleEditorOverlay).
void draw_accounts_panel(cui_ctx *ui) {
    if (!g_accountsOpen) return;
    cui_dialog_opts do_{};
    do_.width = 440;
    if (!cui_dialog_begin(ui, "Accounts", &g_accountsOpen, &do_)) {
        g_accountsOpen = false;
        return;
    }
    text(ui,
         "Each account has its own Telegram session (its own TDLib "
         "data directory). Switching reloads the chat list for that "
         "account. Limit: 3 accounts (6 with Premium).",
         CUI_FONT_BODY, 13, CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
    for (const telim::accounts::Account &acc : g_accounts.accounts()) {
        bool active = acc.id == g_accounts.activeId();
        std::string label = acc.label.empty() ? acc.id : acc.label;
        if (active) {
            text(ui, ("Active: " + label).c_str(), CUI_FONT_BODY, 13,
                 CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
        } else {
            if (draw_button(ui, ("Switch to " + label).c_str(), false)) {
                switchAccount(acc.id);
                g_accountsOpen = false;
            }
            // Remove is destructive: first tap arms it, second confirms.
            if (g_pendingRemoveAccountId == acc.id) {
                if (draw_button(ui,
                                ("Confirm remove " + label + "?").c_str(),
                                false)) {
                    std::string dir;
                    if (g_accounts.remove(acc.id, &dir)) {
                        std::error_code ec;
                        std::filesystem::remove_all(dir, ec);
                        cui_toast_ex(
                            ui,
                            "Account removed (local data deleted). The "
                            "server-side session can be ended in "
                            "Settings → Active sessions.",
                            nullptr);
                    }
                    g_pendingRemoveAccountId.clear();
                }
            } else if (draw_button(ui, ("Remove " + label).c_str(),
                                   false)) {
                g_pendingRemoveAccountId = acc.id;
            }
        }
    }
    if (g_accounts.canAdd(g_session.isPremium())) {
        if (draw_button(ui, "Add account", true)) {
            const telim::accounts::Account *acc =
                g_accounts.add("", g_session.isPremium());
            if (acc) {
                g_accountsOpen = false;
                if (g_mock) {
                    // Mock mode: reseed under the new account.
                    clearLiveState();
                    g_selected = 0;
                    g_selectedChatId = 0;
                    seedMockData();
                } else if (g_creds.present) {
                    startClientForAccount(*acc);
                }
                // Without credentials yet, the new account's dir is
                // used when login starts.
            }
        }
    } else {
        text(ui, "Account limit reached (3, or 6 with Premium).",
             CUI_FONT_BODY, 12, CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
    }
    if (draw_button(ui, "Close", false)) g_accountsOpen = false;
    cui_dialog_end(ui);
}

void frame(cui_ctx *ui, void *) {
    fluid::fluid_apply_theme(ui, g_fluid.dark);
    cui_set_reduced_motion(ui, g_fluid.reducedMotion);

    // UI-loop wake fix (the event-block this tranche fixes): the CUI loop
    // only redraws on X events, so auth/network updates never appeared
    // under Xvfb without synthetic input. Request a timed wake every
    // frame while login is in flight (0.25 s) and while Ready (0.5 s,
    // for presence/typing refresh). Mock mode polls nothing, so it
    // needs no wake.
    if (!g_mock) {
        AuthState a0 = g_td.authState();
        cui_request_wakeup(ui, a0 == AuthState::Ready ? 0.5f : 0.25f);
    }

    // First frame: apply the shell's first-show work mode.
    if (g_firstFrame) {
        g_firstFrame = false;
        telim::shell::Shell::Geometry geo = g_shell.geometry();
        if (geo.maximized) cui_app_maximize(nullptr);
        else if (g_shell.startMinimized()) cui_app_minimize(nullptr);
        if (g_shell.workMode() == telim::shell::WorkMode::TrayOnly) {
            // The window starts hidden (desc.hidden in main()); the tray
            // icon re-shows it.
            g_windowVisible = false;
        }
        // Start the tray (unless the work mode is window-only). The
        // native window only exists once the app is running, so this
        // happens on the first frame, not in main().
        if (g_shell.workMode() != telim::shell::WorkMode::WindowOnly &&
            !g_trayStarted) {
            void *win = cui_app_native_window(nullptr);
            if (win) {
                g_tray.start((uintptr_t)win);
                g_trayStarted = true;
            }
        }
#ifdef __linux__
        // Window icon from the embedded Fluid brand mark (first frame:
        // the native window only exists once the app is running).
        if (!g_windowIconSet) {
            void *win = cui_app_native_window(nullptr);
            if (win) {
                telim::setWindowIconFromBrand(win);
                g_windowIconSet = true;
            }
        }
#endif
        // MPRIS service (Completion B): start once. When the session
        // bus is missing it fails gracefully (disabled, one stderr
        // line) and the app carries on — see mpris.h.
        if (!g_mprisStarted) {
            g_mprisStarted = true;
            if (!g_mpris.start(g_audio))
                std::fprintf(stderr, "telim: MPRIS disabled: %s\n",
                             g_mpris.lastError().c_str());
        }
    }

    // Tray actions (show/hide/quit/menu rows) arrive on the tray thread.
    for (const telim::tray::Action &a : g_tray.pollActions())
        handleTrayAction(ui, a);

    // Settings → My Account → "Add account" raises this flag during
    // drawSettings; consume it here (one frame later) and open the
    // accounts panel.
    if (g_settingsUi.accountsRequested) {
        g_settingsUi.accountsRequested = false;
        g_accountsOpen = true;
    }
    // Boxes B tranche: settings screens raise these flags during
    // drawSettings; consume them here and open the box.
    if (g_settingsUi.ringtonesRequested) {
        g_settingsUi.ringtonesRequested = false;
        g_ringtonesBox = telim::boxesb::RingtonesState{};
        g_ringtonesBox.open = true;
        g_ringtonesBox.chatId = 0;
        g_ringtonesBox.scopeType =
            g_settingsUi.notifType == 1
                ? "notificationSettingsScopeGroupChats"
                : g_settingsUi.notifType == 2
                      ? "notificationSettingsScopeChannelChats"
                      : "notificationSettingsScopePrivateChats";
        if (g_mock) telim::boxesb::seedMockRingtones(g_ringtonesBox);
    }
    if (g_settingsUi.selfDestructRequested != 0) {
        int kind = g_settingsUi.selfDestructRequested;
        g_settingsUi.selfDestructRequested = 0;
        g_selfDestructBox = telim::boxesb::SelfDestructState{};
        g_selfDestructBox.open = true;
        g_selfDestructBox.kind =
            kind == 2 ? telim::boxesb::SelfDestructKind::Sessions
                      : telim::boxesb::SelfDestructKind::Account;
        if (g_mock)
            telim::boxesb::seedMockSelfDestruct(g_selfDestructBox);
        else
            g_selfDestructBox.loading = true;  // filled from LiveInfo
                                               // in drawOverlayBoxes
    }
    if (g_settingsUi.usernameRequested) {
        g_settingsUi.usernameRequested = false;
        g_usernameBox = telim::boxesb::UsernameState{};
        g_usernameBox.open = true;
        g_usernameBox.chatId = g_session.myUserId();
        if (g_mock) {
            telim::boxesb::seedMockUsername(g_usernameBox);
        } else if (const telim::data::PeerFull *full =
                       g_session.peerFull(g_session.myUserId())) {
            if (!full->usernames.empty()) {
                g_usernameBox.currentUsername = full->usernames.front();
                g_usernameBox.otherUsernames.assign(
                    full->usernames.begin() + 1, full->usernames.end());
                std::snprintf(g_usernameBox.field,
                              sizeof g_usernameBox.field, "%s",
                              g_usernameBox.currentUsername.c_str());
                g_usernameBox.fieldPrev = g_usernameBox.field;
            }
        }
    }
    // MPRIS (Completion B): dispatch pending bus messages + emit
    // property changes. Quit/Raise from a media client act like the
    // tray actions. pump() is a no-op while the service is disabled.
    if (g_mprisStarted) {
        g_mpris.pump();
        if (g_mpris.takeQuitRequested()) {
            g_td.stop();
            std::exit(0);
        }
        if (g_mpris.takeRaiseRequested()) {
            cui_app_restore(nullptr);
            g_windowVisible = true;
        }
    }

    cui_vec2 vp = cui_viewport_size(ui);
    // Persist the window geometry when the viewport changes (resizes and
    // moves); there is no close hook in CUI 1.5.0 to save it on exit.
    {
        static int lastVpW = 0, lastVpH = 0;
        if ((int)vp.x != lastVpW || (int)vp.y != lastVpH) {
            lastVpW = (int)vp.x;
            lastVpH = (int)vp.y;
            cui_window_placement pl{};
            if (cui_app_placement(nullptr, &pl)) {
                telim::shell::Shell::Geometry g;
                g.x = pl.x;
                g.y = pl.y;
                g.width = pl.width;
                g.height = pl.height;
                g.maximized = pl.state == CUI_WINDOW_MAXIMIZED;
                g.hasPosition = pl.has_position;
                g_shell.setGeometry(g);
            }
        }
    }
    FluidShell shell = fluid::fluid_shell(vp.x, g_fluid.inspectorOpen);
    syncSplitRatios(vp.x, shell);
    if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_K)) g_focusSearch = true;

    cui_box root{};
    root.width = CUI_FILL;
    root.height = CUI_FILL;
    root.bg = CUI_COLOR_BACKGROUND;
    cui_column_begin(ui, &root);

    // P2 media: the photo editor is a full-screen layer, drawn instead
    // of the chat layout (not after it — as a flow child at the end of
    // the frame its CUI_FILL column only got the leftover strip below
    // the body, so the editor appeared as a bottom band). TDLib updates
    // pause while it is open and resume when it closes.
    if (g_editor) {
        handleEditorOverlay(ui);
        cui_box_end(ui);  // root
        return;
    }

    draw_titlebar(ui);

    // Backstop (runs in mock and live mode alike): the initial
    // selection (g_selected) is established without a selectChat()
    // call, so g_selectedChatId starts at 0 — sync it from the index
    // so dialogs/history/forward all see the selected chat.
    // (Forwarding from the initial chat was silently a no-op before
    // this: chat(0) is null, so the source lookup missed. It cannot
    // live in applyUpdates — that only runs when TDLib updates
    // arrive — or after the mock early-return below.)
    if (g_selectedChatId == 0 && !g_session.chats().empty() &&
        g_selected >= 0 && g_selected < (int)g_session.chats().size())
        g_selectedChatId = g_session.chats()[g_selected].id;

    if (g_mock) {
        if (!g_mockLoginScreen.empty())
            draw_login_mock(ui);
        else
            draw_chat_layout(ui, shell);
        draw_settings(ui);
        draw_info_panes(ui);
        draw_features(ui);
        cui_box_end(ui);  // root
        return;
    }
    if (!g_td.available()) {
        draw_setup(ui);
        draw_settings(ui);
        draw_info_panes(ui);
        draw_features(ui);
        cui_box_end(ui);  // root
        return;
    }
    if (!g_startAttempted) {
        g_startAttempted = true;
        telim::Credentials creds = telim::readCredentials();
        if (creds.present) {
            g_creds = creds;
            // Multi-account (Completion B): start on the ACTIVE
            // account's own data dir (adoptLegacyDir registered the
            // pre-multi-account dir as the first account).
            const telim::accounts::Account *acc = g_accounts.active();
            g_td.start(creds, acc ? acc->dataDir
                                  : telim::defaultDataDir());
        }
    }

    std::vector<Json> updates = g_td.pollUpdates();
    if (!updates.empty()) applyUpdates(updates);

    // Setup-email lock flow: match the server replies by @extra id.
    {
        std::string emailErr = g_shell.pumpEmailFlow(updates);
        if (!emailErr.empty())
            std::snprintf(g_setupEmailError, sizeof g_setupEmailError, "%s",
                          emailErr.c_str());
    }

    // Phone submit pending after a QR -> phone auth reset: the client
    // has restarted by now, so send the number.
    if (g_phonePending && g_td.authState() == AuthState::WaitPhoneNumber) {
        g_phonePending = false;
        g_td.sendPhoneNumber(g_pendingPhone);
    }

    // Code-screen error: a fresh lastError after a code submit means the
    // code was rejected — clear the boxes and show the error inline.
    if (g_codeSubmitted) {
        std::string err = g_td.lastError();
        if (!err.empty() && err != g_lastSeenError) {
            g_lastSeenError = err;
            g_codeSubmitted = false;
            g_code[0] = '\0';
            std::snprintf(g_codeError, sizeof g_codeError, "%s", err.c_str());
        }
    }

    // Passcode lock replaces the whole content (top overlay slot).
    if (g_shell.locked()) {
        draw_lock_screen(ui);
        draw_settings(ui);
        draw_info_panes(ui);
        draw_features(ui);
        cui_box_end(ui);  // root
        return;
    }
    // Setup-email lock, same slot.
    if (g_shell.emailLock() == telim::shell::Shell::EmailLock::WantEmail ||
        g_shell.emailLock() == telim::shell::Shell::EmailLock::WantCode) {
        draw_setup_email_screen(ui);
        draw_settings(ui);
        draw_info_panes(ui);
        draw_features(ui);
        cui_box_end(ui);  // root
        return;
    }

    AuthState auth = g_td.authState();
    if (auth == AuthState::Ready) {
        if (!g_wasReady) {
            // First Ready: drop the P0 placeholder chats (P1 left them in
            // the list alongside live chats); live chats arrive via
            // updateNewChat from here on.
            g_session.clear();
            g_selected = 0;
            g_selectedChatId = 0;
            // Sign-up profile photo (Completion B): the account was
            // just created in this run — remind once that the photo
            // is set in Settings → My Account.
            if (g_justRegistered) {
                g_justRegistered = false;
                cui_toast_ex(ui,
                             "Account created — set a profile photo in "
                             "Settings → My Account",
                             nullptr);
            }
        }
        g_wasReady = true;
        if (!g_chatsRequested) {
            g_chatsRequested = true;
            g_api.requestChats();
        }
        if (g_shell.autoLockDue()) g_shell.lock();
        // Multi-account (Completion B): keep the active account's
        // label in sync with the logged-in user (the tray menu and
        // window title show it). updateUser arrives asynchronously;
        // the label is set once, when the peer is known.
        if (const telim::accounts::Account *acc = g_accounts.active()) {
            if (acc->label.empty()) {
                if (const telim::data::Peer *me =
                        g_session.peer(g_session.myUserId())) {
                    if (!me->name.empty())
                        g_accounts.updateLabel(acc->id, me->name);
                }
            }
        }
        updateWindowTitle();
        // Tray badge + menu snapshot (main thread pushes, tray reads).
        g_tray.setUnread(unreadForFilter(fluid::ChatFilter::All));
        telim::tray::MenuState ms;
        ms.windowVisible = g_windowVisible;
        ms.locked = g_shell.locked();
        ms.notificationsOn = g_shell.notificationsOn();
        if (g_accounts.accounts().size() > 1) {
            for (const telim::accounts::Account &acc :
                 g_accounts.accounts())
                ms.accounts.push_back(telim::tray::AccountEntry{
                    acc.id, acc.label.empty() ? acc.id : acc.label});
        }
        g_tray.setMenu(ms);
        draw_chat_layout(ui, shell);
        draw_connecting_strip(ui);
    } else {
        if (g_wasReady) clearLiveState();  // logged out / session ended
        if (auth == AuthState::MissingCredentials || auth == AuthState::Unstarted)
            draw_setup(ui);
        else
            draw_login(ui, auth);
    }

    // Terms lock modal (over the content, persistent). confirmBox only
    // renders while *open is true, so raise the flag when terms arrive.
    if (auth == AuthState::Ready) {
        if (!g_td.pendingTerms().id.empty() && !g_termsOpen &&
            !g_termsDeclineOpen && !g_termsDeleteOpen)
            g_termsOpen = true;
        draw_terms_lock(ui);
    }

    // Log-out confirm (from the main menu).
    if (g_logoutConfirmOpen) {
        int r = telim::kit::confirmBox(
            ui, "Log out",
            "Logging out ends this session on this device. Your chats "
            "stay on Telegram's servers.",
            "Log out", "Cancel", true, false, &g_logoutConfirmOpen);
        if (r == 1) g_td.logout();
    }

    draw_settings(ui);
    draw_info_panes(ui);
    draw_features(ui);
    cui_box_end(ui);  // root
}

}  // namespace

int main(int argc, char **argv) {
    g_fluid.load();
    g_shell.load();
    g_settingsStore.load();
    // Multi-account (Completion B): the registry lives in
    // ~/.config/telim/accounts.json. The account base dir is the
    // parent of the TDLib data dir, so a throwaway TELIM_DATA_DIR
    // keeps its accounts next to it instead of in the real home dir.
    // A first run with an existing single-account dir adopts it in
    // place as the first account (no data moved).
    {
        std::string dataDir = telim::defaultDataDir();
        while (!dataDir.empty() && dataDir.back() == '/')
            dataDir.pop_back();
        std::string base = dataDir.substr(0, dataDir.find_last_of('/'));
        if (base.empty()) base = dataDir;
        g_accounts = telim::accounts::AccountManager("", base);
    }
    g_accounts.load();
    if (g_accounts.accounts().empty())
        g_accounts.adoptLegacyDir(telim::defaultDataDir());
    // Mock dev override: TELIM_LOGIN_SCREEN=qr|phone|code|code-sms|email|
    // password|registration renders that login screen with fake data.
    if (const char *ls = std::getenv("TELIM_LOGIN_SCREEN"))
        g_mockLoginScreen = ls;
    // Mock dev data: two pinned chats so the PINNED section is visible.
    seedMockData();
    // Wallet (P3): wire the live TON submit hooks. The wallet UI stays
    // decoupled from TdClient/ApiWrap — these lambdas are the seam
    // between ui/wallet.cpp and the TonWallet manager. In mock mode
    // the hooks stay null and sends are refused honestly.
    g_walletState.submitTransfer =
        [](const telim::walletui::SignedTransfer &t) {
            return g_api.tonWallet().sendTonWalletTransfer(
                t.userId, t.address, t.amountNano, t.comment,
                t.commentEncrypted, t.sendingId, t.regularSignedBase64,
                t.gaslessSignedBase64);
        };
    g_walletState.submitTransaction =
        [](const std::string &regular, const std::string &gasless) {
            return g_api.tonWallet().sendTonWalletTransaction(regular,
                                                             gasless);
        };
    g_walletState.requestTonCenter =
        [](const std::string &endpoint, bool isPost,
           const std::string &queryOrPayload) {
            return g_api.tonWallet().sendTonCenterApiRequest(
                endpoint, isPost, queryOrPayload);
        };
    // P2 media: history thumbnail callback (cached textures) and the
    // stories refresh flag (a getStory response rebuilds the viewer).
    g_historyState.mediaThumbnailFor = historyThumbnail;
    g_session.bus().subscribe([](const telim::data::Event &e) {
        if (e.type == telim::data::EventType::StoryUpdated)
            g_storiesDirty = true;
    });
    g_audio.init();
    // OCR packaging: probe the platform OCR engine once at startup.
    // The viewer and Settings read the snapshot (media/ocr.h); the
    // probe is display-only — recognition re-probes on demand, so a
    // stale snapshot can only ever show an out-of-date label.
    telim::media::ocrSetStartupEngine(telim::media::ocrProbeEngine());
    for (int i = 1; i < argc; i++)
        if (std::strcmp(argv[i], "--mock") == 0) g_mock = true;
    // Dev overrides for screenshots (mock mode):
    // TELIM_DEBUG_CHAT=<index> selects a chat at startup,
    // TELIM_DEBUG_INSPECTOR=1 opens the info panel,
    // TELIM_DEBUG_TAB=<0-3> picks the shared-media tab,
    // TELIM_DEBUG_VIEWER=photo|video|audio|voice|document|stories|
    //   editor opens that media UI at startup (Media chat / Alice's
    //   stories / the photo fixture).
    if (const char *dc = std::getenv("TELIM_DEBUG_CHAT")) {
        int idx = std::atoi(dc);
        if (idx >= 0 && idx < (int)g_session.chats().size()) {
            selectChat(idx);
            // selectChat is a no-op when idx is already selected, so
            // set the selected chat id explicitly either way (the
            // info panes and inspector read it, not g_selected).
            g_selectedChatId = g_session.chats()[idx].id;
        }
    }
    if (const char *di = std::getenv("TELIM_DEBUG_INSPECTOR")) {
        if (std::atoi(di) != 0) g_fluid.inspectorOpen = true;
    }
    if (const char *dt = std::getenv("TELIM_DEBUG_TAB")) {
        int tab = std::atoi(dt);
        if (tab >= 0 && tab < 4) g_fluid.inspectorTab = tab;
    }
    if (const char *dv = std::getenv("TELIM_DEBUG_VIEWER")) {
        std::string v = dv;
        if (v == "stories") {
            openStoriesForChat(-2);  // Alice's seeded stories
        } else if (v == "editor") {
            if (!g_fixturesDir.empty())
                openEditorForPath(g_fixturesDir + "/photo.png");
        } else if (const telim::data::Chat *c = g_session.chat(-11)) {
            for (const auto &m : c->messages) {
                if (m.media.kind == v) {
                    openViewerForMessage(m);
                    break;
                }
            }
        }
    }
    // OCR packaging dev overrides (mock-mode screenshots):
    // TELIM_DEBUG_OCR_IMAGE=<png> opens the viewer on that image
    // instead of the Media chat photo; TELIM_DEBUG_OCR=1 runs
    // recognition on the open viewer once it has loaded (see the
    // g_ocrAutoRun check after drawMediaViewer) and opens the OCR
    // panel. The recognised text always comes from the real engine
    // (or the panel shows the honest Unavailable state).
    if (const char *oi = std::getenv("TELIM_DEBUG_OCR_IMAGE")) {
        if (std::filesystem::is_regular_file(oi)) {
            telim::ui::mediaviewer::ViewerItem item;
            item.kind = "photo";
            item.path = oi;
            item.title = "OCR test image";
            item.isLocal = true;
            telim::ui::mediaviewer::openViewer(g_viewer, std::move(item));
        }
    }
    if (std::getenv("TELIM_DEBUG_OCR")) g_ocrAutoRun = true;
    // Profiles + settings tranche dev overrides (mock mode):
    // TELIM_DEBUG_SETTINGS=<section> opens Settings on that screen
    // (e.g. main, privacy, chat, notifications, datastorage, calls,
    // business, credits, folders, experimental),
    // TELIM_DEBUG_PROFILE=<chat index> selects the chat and opens the
    // info panel, TELIM_DEBUG_INFO=<pane> opens that info pane
    // (members, statistics, stories, gifts, requests, downloads,
    // polls, saved, common, similar).
    if (const char *ds = std::getenv("TELIM_DEBUG_SETTINGS")) {
        g_fluid.settingsOpen = true;
        telim::settingsui::Screen s =
            telim::settingsui::screenFromId(ds);
        g_settingsUi.stack = {telim::settingsui::Screen::Main};
        if (s != telim::settingsui::Screen::Main)
            g_settingsUi.stack.push_back(s);
    }
    // TELIM_DEBUG_SETTINGS_SEARCH=<query> pre-fills the settings
    // search (headless verification of the search index).
    if (const char *ss = std::getenv("TELIM_DEBUG_SETTINGS_SEARCH")) {
        g_fluid.settingsOpen = true;
        std::snprintf(g_settingsUi.searchBuf,
                      sizeof(g_settingsUi.searchBuf), "%s", ss);
        g_settingsUi.searchQuery = ss;
    }
    // Completion B dev override: TELIM_DEBUG_ACCOUNTS=1 opens the
    // accounts panel at startup (mock-mode screenshots).
    if (const char *da = std::getenv("TELIM_DEBUG_ACCOUNTS")) {
        if (std::atoi(da) != 0) g_accountsOpen = true;
    }
    // Completion B dev override: TELIM_DEBUG_SECRET=1 opens the "New
    // secret chat" contact picker at startup (mock-mode screenshots).
    if (const char *dsec = std::getenv("TELIM_DEBUG_SECRET")) {
        if (std::atoi(dsec) != 0) {
            g_secretBoxState = telim::boxes::PeerListBoxState{};
            g_secretBoxOpen = true;
        }
    }
    if (const char *dp = std::getenv("TELIM_DEBUG_PROFILE")) {
        int idx = std::atoi(dp);
        if (idx >= 0 && idx < (int)g_session.chats().size())
            selectChat(idx);
        g_fluid.inspectorOpen = true;
    }
    if (const char *di2 = std::getenv("TELIM_DEBUG_INFO")) {
        std::string p = di2;
        telim::info::Pane pane = telim::info::Pane::None;
        if (p == "members") pane = telim::info::Pane::Members;
        else if (p == "statistics") pane = telim::info::Pane::Statistics;
        else if (p == "stories") pane = telim::info::Pane::Stories;
        else if (p == "gifts") pane = telim::info::Pane::Gifts;
        else if (p == "requests") pane = telim::info::Pane::Requests;
        else if (p == "downloads") pane = telim::info::Pane::Downloads;
        else if (p == "polls") pane = telim::info::Pane::Polls;
        else if (p == "saved") pane = telim::info::Pane::Saved;
        else if (p == "common") pane = telim::info::Pane::CommonGroups;
        else if (p == "similar") pane = telim::info::Pane::Similar;
        if (pane != telim::info::Pane::None)
            telim::info::openPane(g_infoState, pane, g_selectedChatId);
    }
    // Features tranche dev overrides (mock mode):
    // TELIM_DEBUG_CALL=1 seeds a live 1:1 call and shows its panel
    // (no group panel); TELIM_DEBUG_CALLS=1 seeds a live 1:1 + group
    // call and opens the group panel; TELIM_DEBUG_GROUPCALL=1 opens
    // the group panel only; TELIM_DEBUG_HISTORY=1 opens the
    // calls-history box.
    if (std::getenv("TELIM_DEBUG_CALL")) {
        telim::calls::seedMockCalls(g_callsState);
        telim::calls::seedMockCalls(g_session);
    }
    if (std::getenv("TELIM_DEBUG_CALLS")) {
        telim::calls::seedMockCalls(g_callsState);
        telim::calls::seedMockCalls(g_session);
        g_callsState.showGroupPanel = true;
        g_callsState.showTopBar = true;
    }
    if (std::getenv("TELIM_DEBUG_GROUPCALL")) {
        if (g_callsState.activeGroupCall.state ==
            telim::calls::GroupCallState::Idle) {
            telim::calls::seedMockCalls(g_callsState);
            telim::calls::seedMockCalls(g_session);
        }
        g_callsState.showGroupPanel = true;
    }
    if (std::getenv("TELIM_DEBUG_HISTORY")) {
        if (g_callsState.history.empty()) {
            telim::calls::seedMockCalls(g_callsState);
            telim::calls::seedMockCalls(g_session);
        }
        g_callsState.showHistory = true;
    }
    // Completion C dev override (mock mode): TELIM_DEBUG_LIVESTREAM=1
    // opens the live-stream viewer on the demo video as a labelled
    // MOCK stream.
    if (std::getenv("TELIM_DEBUG_LIVESTREAM") && !g_fixturesDir.empty()) {
        g_liveStream.openMock("Demo live stream", "Telegram News",
                              g_fixturesDir + "/video.mp4", 3.0);
        g_liveStream.addChatMessage(
            {"Alice", "Hello from the mock chat!", 0, false});
    }
    // Stream tranche dev override: TELIM_DEBUG_LIVESTREAM_SEGMENTS=1
    // opens the live panel in segment-fed mock mode — the same fetch
    // loop, fed by a locally generated fragmented-MP4 file through
    // canned TDLib-shaped responses (no Telegram involved). =gap
    // delays one segment by 10 s (visible waiting state, then
    // recovery); =drop drops one segment (retry, then resync to the
    // live edge). The stream ends on its own a couple of segments
    // after the last segment, showing the "Stream ended" state.
    if (const char *dls = std::getenv("TELIM_DEBUG_LIVESTREAM_SEGMENTS")) {
        std::string mode = dls;
        std::string srcPath =
            std::filesystem::temp_directory_path().string() +
            "/telim-stream-mock.mp4";
        if (telim::media::writeFragmentedMp4File(srcPath, 320, 240, 3.0)) {
            std::ifstream in(srcPath, std::ios::binary);
            std::vector<uint8_t> bytes(
                (std::istreambuf_iterator<char>(in)),
                std::istreambuf_iterator<char>());
            if (!bytes.empty()) {
                auto src = std::make_unique<
                    telim::ui::livestream::MockSegmentSource>(
                    std::move(bytes), 500, 1700000000000LL);
                telim::ui::livestream::MockSegmentFaults faults;
                if (mode == "gap") {
                    faults.delaySegment = 3;
                    faults.delayTicksMs = 10000;
                } else if (mode == "drop") {
                    faults.dropSegment = 3;
                }
                src->setFaults(faults);
                int64_t nowMs =
                    (int64_t)std::chrono::duration_cast<
                        std::chrono::milliseconds>(
                        std::chrono::steady_clock::now().time_since_epoch())
                        .count();
                src->begin(nowMs);
                g_liveMockSource = std::move(src);
                g_liveMockViewers = true;
                g_liveStream.openSegmentMock(1, "Demo live stream",
                                             "Telegram News");
                g_liveStream.addChatMessage(
                    {"Alice", "Hello from the mock chat!", 0, false});
            }
        }
    }
    // Completion C dev override (mock mode): TELIM_DEBUG_VIDEO_EDITOR=1
    // opens the video editor on the demo clip, so the video/audio
    // timelines can be exercised without a live chat.
    if (std::getenv("TELIM_DEBUG_VIDEO_EDITOR") && !g_fixturesDir.empty())
        openEditorForPath(g_fixturesDir + "/video.mp4");
    // TELIM_DEBUG_PASSKEYS=1 seeds mock passkeys and opens the
    // Passkeys page.
    if (std::getenv("TELIM_DEBUG_PASSKEYS")) {
        telim::webauthn::seedMockPasskeys(g_passkeyState);
        g_passkeyState.pageOpen = true;
    }
    // TELIM_DEBUG_INLINE=<query> seeds mock inline results and opens
    // the results panel; TELIM_DEBUG_ATTACH=1 seeds attach-menu bots.
    if (const char *iq = std::getenv("TELIM_DEBUG_INLINE")) {
        telim::inline_bots::seedMockInlineResults(g_inlineBotsState,
                                                  g_selectedChatId);
        g_inlineBotsState.query.query = iq;
        g_inlineBotsState.resultsPanelOpen = true;
    }
    if (std::getenv("TELIM_DEBUG_ATTACH")) {
        telim::inline_bots::seedMockAttachBots(g_inlineBotsState);
        g_inlineBotsState.attachMenuOpen = true;
    }
    // Boxes-A dev overrides (mock mode): TELIM_DEBUG_REPORT[=
    // options|text|messages|done] opens the report box for the first
    // message of the selected chat (mock reason options; the step
    // argument jumps straight to that step for screenshots);
    // TELIM_DEBUG_UNPIN=1 pins the first message and opens the unpin
    // box; TELIM_DEBUG_CALENDAR=1 opens the calendar jump dialog with
    // mock days from the selected chat; TELIM_DEBUG_GIFS=1 opens the
    // picker on the GIFs tab (saved GIFs seeded in seedMockData);
    // TELIM_DEBUG_STICKERS=1 opens the picker on the Stickers tab
    // (mock set with per-sticker cells seeded in seedMockData).
    // These run before the first frame, so g_selectedChatId may still
    // be 0 unless TELIM_DEBUG_CHAT was passed — fall back to the
    // default-selected chat.
    int64_t boxesAChatId =
        g_selectedChatId != 0
            ? g_selectedChatId
            : (g_selected >= 0 &&
               g_selected < (int)g_session.chats().size()
                   ? g_session.chats()[g_selected].id
                   : 0);
    if (const char *dr = std::getenv("TELIM_DEBUG_REPORT")) {
        if (const telim::data::Chat *c = g_session.chat(boxesAChatId)) {
            if (!c->messages.empty()) {
                openReportBox(boxesAChatId, c->messages.front().id);
                std::string step = dr;
                if (step == "text") {
                    g_reportBox.step =
                        telim::completion::ReportStep::Text;
                    g_reportBox.optionId = "mock-spam";
                    g_reportBox.textOptional = false;
                } else if (step == "messages") {
                    g_reportBox.step =
                        telim::completion::ReportStep::Messages;
                    g_reportBox.optionId = "mock-spam";
                    for (const auto &m : c->messages) {
                        if (g_reportBox.messageChoices.size() >= 5) break;
                        std::string label = m.text;
                        if (label.size() > 80)
                            label = label.substr(0, 80) + "…";
                        if (label.empty()) label = "(message)";
                        g_reportBox.messageChoices.push_back({m.id, label});
                    }
                    g_reportBox.messageSelected.assign(
                        g_reportBox.messageChoices.size(), false);
                } else if (step == "done") {
                    g_reportBox.step = telim::completion::ReportStep::Done;
                }
            }
        }
    }
    if (std::getenv("TELIM_DEBUG_UNPIN")) {
        if (const telim::data::Chat *c = g_session.chat(boxesAChatId)) {
            if (!c->messages.empty()) {
                int64_t mid = c->messages.front().id;
                g_session.applyMessageIsPinned(boxesAChatId, mid, true);
                g_historyState.pinnedMessageId = mid;
                g_historyState.pinnedText = c->messages.front().text;
                // Keep drawHistory from re-requesting (and clearing)
                // the pinned bar for this chat.
                g_historyState.pinnedRequestedForChat = boxesAChatId;
                openUnpinBox(boxesAChatId, mid);
            }
        }
    }
    if (std::getenv("TELIM_DEBUG_CALENDAR")) {
        if (const telim::data::Chat *c = g_session.chat(boxesAChatId)) {
            telim::completion::seedCalendarDays(g_historyState.calendar,
                                                c->messages);
            g_historyState.calendar.open = true;
            g_historyState.calendar.chatId = boxesAChatId;
        }
    }
    if (std::getenv("TELIM_DEBUG_GIFS")) {
        g_historyState.pickerOpen = true;
        g_historyState.picker.tab = telim::chathelpers::PickerTab::Gifs;
        telim::completion::seedMockGifResults(g_gifTab);
    }
    if (std::getenv("TELIM_DEBUG_STICKERS")) {
        g_historyState.pickerOpen = true;
        g_historyState.picker.tab = telim::chathelpers::PickerTab::Stickers;
    }
    // TELIM_DEBUG_WIDGET=1 seeds the mock widget and opens the bubble;
    // TELIM_DEBUG_BOTWIDGET=<bot name> opens the bot profile widget
    // page.
    if (std::getenv("TELIM_DEBUG_WIDGET")) {
        telim::tgw::seedMockWidget(g_tgwState, 1);
        g_tgwState.bubbleOpen = true;
    }
    if (const char *bw = std::getenv("TELIM_DEBUG_BOTWIDGET")) {
        telim::tgw::seedMockWebApp(g_tgwState);
        g_tgwState.profilePage.open = true;
        g_tgwState.profilePage.botName = bw;
        g_tgwState.profilePage.hasMiniApp = true;
    }
    // TELIM_DEBUG_PASSPORT=1 seeds the mock Passport form (optional
    // TELIM_DEBUG_PASSPORT_SCREEN=ask|create|error|edit-doc|
    // edit-contact forces the screen, TELIM_DEBUG_PASSPORT_BOX=
    // type|delete|verify-phone|verify-email|setup forces the box).
    if (std::getenv("TELIM_DEBUG_PASSPORT")) {
        telim::passport::seedMockPassport(g_passportState);
        if (const char *ps = std::getenv("TELIM_DEBUG_PASSPORT_SCREEN")) {
            std::string s = ps;
            using telim::passport::PassportScreen;
            if (s == "ask") g_passportState.screen = PassportScreen::AskPassword;
            else if (s == "create") g_passportState.screen = PassportScreen::CreatePassword;
            else if (s == "error") g_passportState.screen = PassportScreen::CriticalError;
            else if (s == "edit-doc") g_passportState.screen = PassportScreen::EditDocument;
            else if (s == "edit-contact") g_passportState.screen = PassportScreen::EditContact;
        }
        if (const char *pb = std::getenv("TELIM_DEBUG_PASSPORT_BOX")) {
            std::string b = pb;
            using telim::passport::PassportBox;
            if (b == "type") g_passportState.box = PassportBox::DocTypeChooser;
            else if (b == "delete") g_passportState.box = PassportBox::DeleteConfirm;
            else if (b == "verify-phone") g_passportState.box = PassportBox::VerifyPhone;
            else if (b == "verify-email") g_passportState.box = PassportBox::VerifyEmail;
            else if (b == "setup") g_passportState.box = PassportBox::CloudPasswordSetup;
        }
    }
    // TELIM_DEBUG_PAYMENT=1 seeds a mock checkout; =stars seeds the
    // Stars box; =receipt seeds a checkout and opens its receipt.
    if (const char *pm = std::getenv("TELIM_DEBUG_PAYMENT")) {
        std::string m = pm;
        if (m == "stars") {
            telim::payments::seedMockStarsPayment(g_paymentState);
        } else if (m == "receipt") {
            telim::payments::seedMockPayment(g_paymentState);
            telim::payments::openPaymentReceipt(g_paymentState, -2, 1);
        } else {
            telim::payments::seedMockPayment(g_paymentState);
        }
    }
    // TELIM_DEBUG_IV=<url> opens the Instant View reader (mock article
    // in mock mode); TELIM_DEBUG_IV_FILE=<path.md> loads a local
    // Markdown file instead.
    if (const char *iv = std::getenv("TELIM_DEBUG_IV")) {
        telim::iv::openInstantView(g_ivState, g_td, iv, g_mock);
        if (g_mock) telim::iv::seedMockInstantView(g_ivState);
        g_ivState.open = true;
    }
    if (const char *ivf = std::getenv("TELIM_DEBUG_IV_FILE")) {
        telim::iv::IvPage page;
        std::string loadError;
        if (telim::iv::loadLocalMarkdownFile(ivf, page, loadError)) {
            g_ivState = telim::iv::IvState{};
            g_ivState.page = page;
            g_ivState.url = ivf;
            g_ivState.open = true;
        }
    }
    // TELIM_DEBUG_EXPORT=1 opens the full export panel;
    // TELIM_DEBUG_EXPORT_CHAT=<chat index> opens the single-chat
    // variant for that chat.
    if (std::getenv("TELIM_DEBUG_EXPORT")) {
        telim::exporter::seedMockExport(g_exportState);
        g_exportState.open = true;
    }
    if (const char *ec = std::getenv("TELIM_DEBUG_EXPORT_CHAT")) {
        int idx = std::atoi(ec);
        telim::exporter::seedMockExport(g_exportState);
        g_exportState.scope = telim::exporter::ExportScope::SingleChat;
        if (idx >= 0 && idx < (int)g_session.chats().size()) {
            g_exportState.options.singleChatId =
                g_session.chats()[idx].id;
            g_exportState.options.singleChatTitle =
                g_session.chats()[idx].title;
        }
        g_exportState.open = true;
    }
    // Statistics triggers below seed by chat id: resolve the selected
    // chat id here, the same way the frame() backstop does — at
    // trigger time g_selectedChatId is still 0, so seeding with it
    // stored the mock statistics under key 0 and the pages (which
    // read the draw-time selected id) found nothing.
    if (g_selectedChatId == 0 && !g_session.chats().empty() &&
        g_selected >= 0 && g_selected < (int)g_session.chats().size())
        g_selectedChatId = g_session.chats()[g_selected].id;
    // TELIM_DEBUG_STATS=1 opens the statistics full page;
    // TELIM_DEBUG_STATS_MSG=<chat index>:<message id> opens the
    // message statistics page; TELIM_DEBUG_STATS_REVENUE=<chat index>
    // (0 = own Stars/Gram revenue) opens the revenue page.
    if (std::getenv("TELIM_DEBUG_STATS")) {
        telim::info::seedMockStatistics(g_statsPageState, g_session,
                                        g_selectedChatId);
        g_statsPageState.open = true;
        g_statsOpen = 1;
    }
    if (const char *sm = std::getenv("TELIM_DEBUG_STATS_MSG")) {
        int ci = 0;
        long midLong = 0;
        if (std::sscanf(sm, "%d:%ld", &ci, &midLong) == 2) {
            int64_t mid = midLong;
            int64_t cid = g_selectedChatId;
            if (ci >= 0 && ci < (int)g_session.chats().size())
                cid = g_session.chats()[ci].id;
            telim::info::seedMockStatistics(g_statsPageState, g_session,
                                            cid);
            g_statsMessageId = mid;
            g_statsPageState.open = true;
            g_statsOpen = 2;
        }
    }
    if (const char *sr = std::getenv("TELIM_DEBUG_STATS_REVENUE")) {
        int ci = std::atoi(sr);
        int64_t cid = 0;
        if (ci > 0 && ci < (int)g_session.chats().size())
            cid = g_session.chats()[ci].id;
        telim::info::seedMockStatistics(g_statsPageState, g_session, cid);
        g_statsRevenueChatId = cid;
        g_statsPageState.open = true;
        g_statsOpen = 3;
    }
    // TELIM_DEBUG_WALLET=<value> opens a wallet screen (mock-seeded);
    // values are documented on openWalletDebug() in src/ui/wallet.h.
    // TELIM_DEBUG_NEWS=<value> seeds mock News and opens the section
    // (1/for-you, added, settings, interests) — see
    // applyNewsDebugTrigger() in src/ui/news.h.
    if (const char *dw = std::getenv("TELIM_DEBUG_WALLET"))
        telim::walletui::openWalletDebug(g_walletState, dw);
    if (telim::newsui::newsDebugEnvSet())
        telim::newsui::applyNewsDebugTrigger(g_news, g_newsUi);
    // Fluid pack dev override: TELIM_DEBUG_WALLPAPER=flow|orbit|doodle|
    // mesh picks the chat-background wallpaper for this run (not saved).
    if (const char *wp = std::getenv("TELIM_DEBUG_WALLPAPER")) {
        std::string w = wp;
        if (w == "flow" || w == "orbit" || w == "doodle" || w == "mesh")
            g_fluid.wallpaper = w;
    }
    // Completion tranche dev override (mock mode only):
    // TELIM_DEBUG_COMPLETION=search|react|schedule|mute|sendfiles|
    // share|pin|delete|gif|masks opens that new UI at startup so it
    // can be screenshotted without a network. The boxes target
    // Alice's chat (TELIM_DEBUG_CHAT=1, id -2); search prefills query
    // "you" with its window results selected.
    if (g_mock) {
        if (const char *dc = std::getenv("TELIM_DEBUG_COMPLETION")) {
            std::string v = dc;
            const int64_t alice = -2;
            if (v == "search") {
                g_historyState.search.active = true;
                std::strncpy(g_historyState.search.query, "you",
                             sizeof g_historyState.search.query - 1);
                g_historyState.searchChatId = alice;
                if (const telim::data::Chat *c = g_session.chat(alice)) {
                    g_historyState.search.results =
                        telim::completion::searchInWindow(*c, "you");
                    g_historyState.search.selected = 0;
                    g_historyState.highlightMessageId =
                        telim::completion::searchCurrentMessageId(
                            g_historyState.search);
                }
            } else if (v == "react") {
                g_reactPicker.open = true;
                g_reactPicker.chatId = alice;
                g_reactPicker.messageId = 2;
            } else if (v == "schedule") {
                g_schedulePicker.open = true;
                g_schedulePicker.preset =
                    telim::completion::SchedulePreset::TomorrowMorning;
                g_schedulePicker.text = "Scheduled hello";
            } else if (v == "mute") {
                g_mutePicker.open = true;
                g_mutePicker.chatId = alice;
            } else if (v == "sendfiles") {
                g_sendFiles.open = true;
                g_sendFiles.chatId = alice;
                telim::completion::sendFilesAdd(g_sendFiles,
                                                "/tmp/shot-photo.jpg");
                telim::completion::sendFilesAdd(g_sendFiles,
                                                "/tmp/shot-doc.pdf");
            } else if (v == "share") {
                g_shareBox.open = true;
                g_shareBox.fromChatId = alice;
                g_shareBox.messageId = 2;
            } else if (v == "pin") {
                g_pinBox.open = true;
                g_pinBox.chatId = alice;
                g_pinBox.messageId = 2;
            } else if (v == "delete") {
                g_deleteBox.open = true;
                g_deleteBox.chatId = alice;
                g_deleteBox.messageId = 3;
                g_deleteBox.mine = true;
            } else if (v == "gif" || v == "masks") {
                g_historyState.pickerOpen = true;
                g_historyState.picker.tab =
                    v == "gif" ? telim::chathelpers::PickerTab::Gifs
                               : telim::chathelpers::PickerTab::Masks;
            }
        }
    }
    // Boxes B tranche dev overrides (mock mode only): one trigger
    // per box so headless screenshots can open them without a
    // network. TELIM_DEBUG_RINGTONES=1 opens the ringtones box;
    // TELIM_DEBUG_TTL=1 opens the account self-destruction box
    // (=sessions opens the sessions-TTL half);
    // TELIM_DEBUG_USERNAME=1 opens the username box;
    // TELIM_DEBUG_TRANSLATE=1 opens the translate box on Alice's
    // message 2 with its canned French result;
    // TELIM_DEBUG_URLAUTH=1 opens the login-confirm box (=phone the
    // phone-share confirm, =link the open-link confirm).
    if (g_mock) {
        if (std::getenv("TELIM_DEBUG_RINGTONES")) {
            g_ringtonesBox = telim::boxesb::RingtonesState{};
            g_ringtonesBox.open = true;
            telim::boxesb::seedMockRingtones(g_ringtonesBox);
        }
        if (const char *ttl = std::getenv("TELIM_DEBUG_TTL")) {
            g_selfDestructBox = telim::boxesb::SelfDestructState{};
            g_selfDestructBox.open = true;
            g_selfDestructBox.kind =
                std::string(ttl) == "sessions"
                    ? telim::boxesb::SelfDestructKind::Sessions
                    : telim::boxesb::SelfDestructKind::Account;
            telim::boxesb::seedMockSelfDestruct(g_selfDestructBox);
        }
        if (std::getenv("TELIM_DEBUG_USERNAME")) {
            g_usernameBox = telim::boxesb::UsernameState{};
            g_usernameBox.open = true;
            telim::boxesb::seedMockUsername(g_usernameBox);
            // Show a new name being checked (available) rather than
            // the unchanged current one, so the screenshot shows the
            // green available state with Save enabled.
            std::snprintf(g_usernameBox.field,
                          sizeof g_usernameBox.field, "newname123");
            g_usernameBox.fieldPrev.clear();
        }
        if (std::getenv("TELIM_DEBUG_TRANSLATE")) {
            g_translateBox = telim::boxesb::TranslateState{};
            g_translateBox.open = true;
            telim::boxesb::seedMockTranslate(
                g_translateBox, -2, 2,
                "The chat component looks perfect for Telim");
        }
        if (const char *ua = std::getenv("TELIM_DEBUG_URLAUTH")) {
            std::string v = ua;
            g_urlAuthBox = telim::boxesb::UrlAuthState{};
            g_urlAuthBox.open = true;
            if (v == "phone")
                telim::boxesb::seedMockUrlAuthPhone(g_urlAuthBox,
                                                    "ExampleBot");
            else if (v == "link")
                telim::boxesb::seedMockUrlAuthLink(
                    g_urlAuthBox, "https://example.com/login");
            else
                telim::boxesb::seedMockUrlAuthLogin(g_urlAuthBox);
        }
    // Boxes group C dev overrides (mock mode only): one trigger per
    // box/screen, each seeding mock data and opening that box so it can
    // be screenshotted without a network.
        if (std::getenv("TELIM_DEBUG_STORY_DRAFT"))
            telim::boxes_c::seedMockStoryDrafts(g_boxesCState.storyDraft);
        if (std::getenv("TELIM_DEBUG_STORY_PRIVACY"))
            telim::boxes_c::seedMockStoryPrivacy(g_boxesCState.storyPrivacy);
        if (std::getenv("TELIM_DEBUG_REACTIONS_SETTINGS"))
            telim::boxes_c::seedMockReactionsSettings(g_boxesCState.reactions);
        if (std::getenv("TELIM_DEBUG_STAR_GIFT"))
            telim::boxes_c::seedMockStarGifts(g_boxesCState.starGift);
        if (std::getenv("TELIM_DEBUG_STICKER_CREATOR"))
            telim::boxes_c::seedMockStickerCreator(g_boxesCState.stickerCreator);
        if (std::getenv("TELIM_DEBUG_OWNER"))
            telim::boxes_c::seedMockFutureOwner(g_boxesCState.futureOwner);
    }
    cui_app_desc desc{};
    desc.title = "Telim";
    desc.width = 1440;   // Fluid reference size
    desc.height = 900;
    // Headless verification: CUI's built-in screenshot
    // (CUI_SCREENSHOT=<path>, CUI_SCREENSHOT_FRAMES=N, default 90)
    // saves a PNG and quits. CUI only redraws on X events by default,
    // so an idle headless run would never advance to the screenshot
    // frame — force continuous rendering while it is armed.
    if (std::getenv("CUI_SCREENSHOT")) desc.continuous = true;
    // Restore the saved window geometry (shell.conf).
    cui_window_placement savedPlacement{};
    {
        telim::shell::Shell::Geometry geo = g_shell.geometry();
        if (geo.hasPosition && geo.width >= 560 && geo.height >= 460) {
            savedPlacement.x = geo.x;
            savedPlacement.y = geo.y;
            savedPlacement.width = geo.width;
            savedPlacement.height = geo.height;
            savedPlacement.state = geo.maximized ? CUI_WINDOW_MAXIMIZED : CUI_WINDOW_NORMAL;
            savedPlacement.has_position = true;
            desc.placement = &savedPlacement;
        }
    }
    // Tray-only work mode starts with the window hidden.
    if (g_shell.workMode() == telim::shell::WorkMode::TrayOnly) desc.hidden = true;
    // Dev override for responsive screenshots: TELIM_WINDOW=1024x768.
    const char *winSize = std::getenv("TELIM_WINDOW");
    if (winSize) {
        int w = 0, h = 0;
        if (std::sscanf(winSize, "%dx%d", &w, &h) == 2 && w >= 560 && h >= 460) {
            desc.width = w;
            desc.height = h;
        }
    }
    desc.min_width = 560;  // DESIGN_SYSTEM.md suggested minimum
    desc.min_height = 460;
    desc.accent = CUI_ACCENT_BLUE;
    desc.theme = g_fluid.dark ? CUI_THEME_DARK : CUI_THEME_LIGHT;
    desc.app_id = "org.zeroexlive.Telim";
    int rc = cui_app_run(&desc, frame, nullptr);
    // Close the TDLib client while all statics are still alive: leaving
    // this to the global TdClient destructor races TDLib's own static
    // teardown (its ClientManager can be destroyed first, and a
    // td_receive racing that destruction aborts/segfaults the process).
    g_td.stop();
    // Same for the audio engine: its playback thread is a TU static in
    // audio.cpp, and if that static's destructor runs before
    // ~AudioEngine, the joinable thread is destroyed and std::terminate
    // fires (seen in the video-viewer screenshot run, 9 Dec 2026 —
    // video audio feeds the engine via feedChunk, so the thread was
    // running; photo/editor runs never start it and never crashed).
    g_audio.shutdown();
    return rc;
}
