// Telim — inline_bots/ implementation. Fresh code; behaviour
// reference only (see inline_bots.h). No tdesktop code copied.

#include "ui/inline_bots.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace telim::inline_bots {

namespace {

Json obj(const char *type) {
    Json j = Json::makeObj();
    j.set("@type", Json::makeStr(type));
    return j;
}

std::string lowerAscii(std::string s) {
    for (char &c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

bool actionRow(cui_ctx *ui, const char *label, bool primary) {
    cui_button_opts o{};
    o.full_width = true;
    o.variant = primary ? CUI_BUTTON_PRIMARY : CUI_BUTTON_DEFAULT;
    return cui_button_ex(ui, label, &o);
}

std::string kindLabel(ResultKind kind) {
    switch (kind) {
        case ResultKind::Article: return "Article";
        case ResultKind::Photo: return "Photo";
        case ResultKind::Animation: return "GIF";
        case ResultKind::Sticker: return "Sticker";
        case ResultKind::Video: return "Video";
        case ResultKind::VoiceNote: return "Voice message";
        case ResultKind::Audio: return "Audio";
        case ResultKind::Document: return "File";
        case ResultKind::Contact: return "Contact";
        case ResultKind::Location: return "Location";
        case ResultKind::Venue: return "Venue";
        case ResultKind::Game: return "Game";
        case ResultKind::Unknown: return "Result";
    }
    return "Result";
}

}  // namespace

// ---------------------------------------------------------------- result types
const char *resultKindName(ResultKind kind) {
    switch (kind) {
        case ResultKind::Article: return "article";
        case ResultKind::Photo: return "photo";
        case ResultKind::Animation: return "animation";
        case ResultKind::Sticker: return "sticker";
        case ResultKind::Video: return "video";
        case ResultKind::VoiceNote: return "voice_note";
        case ResultKind::Audio: return "audio";
        case ResultKind::Document: return "document";
        case ResultKind::Contact: return "contact";
        case ResultKind::Location: return "location";
        case ResultKind::Venue: return "venue";
        case ResultKind::Game: return "game";
        case ResultKind::Unknown: return "unknown";
    }
    return "unknown";
}

ResultKind resultKindFromTdType(const std::string &tdType) {
    if (tdType == "inlineQueryResultArticle") return ResultKind::Article;
    if (tdType == "inlineQueryResultPhoto") return ResultKind::Photo;
    if (tdType == "inlineQueryResultAnimation") return ResultKind::Animation;
    if (tdType == "inlineQueryResultSticker") return ResultKind::Sticker;
    if (tdType == "inlineQueryResultVideo") return ResultKind::Video;
    if (tdType == "inlineQueryResultVoiceNote") return ResultKind::VoiceNote;
    if (tdType == "inlineQueryResultAudio") return ResultKind::Audio;
    if (tdType == "inlineQueryResultDocument") return ResultKind::Document;
    if (tdType == "inlineQueryResultContact") return ResultKind::Contact;
    if (tdType == "inlineQueryResultLocation") return ResultKind::Location;
    if (tdType == "inlineQueryResultVenue") return ResultKind::Venue;
    if (tdType == "inlineQueryResultGame") return ResultKind::Game;
    return ResultKind::Unknown;
}

bool isGalleryCell(ResultKind kind, bool gallery) {
    if (!gallery) {
        // Gallery off: Photo/Sticker/GIF render as Article list rows.
        return false;
    }
    // Gallery on: Article/Geo/Venue/Video/Audio/File/Contact/Game
    // render as Thumbnail grid cells; Photo/Sticker/GIF are cells too.
    switch (kind) {
        case ResultKind::Article: case ResultKind::Photo:
        case ResultKind::Animation: case ResultKind::Sticker:
        case ResultKind::Video: case ResultKind::Audio:
        case ResultKind::Document: case ResultKind::Contact:
        case ResultKind::Location: case ResultKind::Venue:
        case ResultKind::Game: return true;
        case ResultKind::VoiceNote: return false;
        case ResultKind::Unknown: return false;
    }
    return false;
}

bool isFullLineRow(ResultKind kind, bool gallery) {
    return !isGalleryCell(kind, gallery);
}

std::string sendRestrictionFor(ResultKind kind) {
    switch (kind) {
        case ResultKind::Photo: case ResultKind::Animation:
            return "SendPhotos";
        case ResultKind::Game: return "SendGames";
        case ResultKind::Document: case ResultKind::Audio:
        case ResultKind::VoiceNote: case ResultKind::Video:
            return "SendDocuments";
        case ResultKind::Article: case ResultKind::Contact:
        case ResultKind::Location: case ResultKind::Venue:
        case ResultKind::Sticker: return "SendOther";
        case ResultKind::Unknown: return "";
    }
    return "";
}

InlineResult parseInlineResult(const Json &j) {
    InlineResult r;
    r.kind = resultKindFromTdType(j.tdType());
    if (r.kind == ResultKind::Unknown) return r;  // dropped (note §4.3)
    const Json *id = j.find("id");
    if (id) r.id = id->asString();
    if (r.id.empty()) return r;  // dropped: no id, nothing to send
    const Json *title = j.find("title");
    if (title) r.title = title->asString();
    const Json *desc = j.find("description");
    if (desc) r.description = desc->asString();
    const Json *url = j.find("url");
    if (url) r.url = url->asString();

    switch (r.kind) {
        case ResultKind::Article: {
            // inlineQueryResultArticle requires url + title.
            if (r.url.empty() || r.title.empty()) return r;
            r.valid = true;
            break;
        }
        case ResultKind::Photo: {
            // Missing required photo -> dropped (note §4.3).
            if (!j.find("photo")) return r;
            r.thumbLoaded = false;  // loads async; click swallowed till then
            r.valid = true;
            break;
        }
        case ResultKind::Animation: {
            if (!j.find("animation")) return r;
            // Synthetic filename + animated attribute if missing (§4.9).
            r.fileName = "animation.gif";
            const Json *anim = j.find("animation");
            if (anim) {
                const Json *mime = anim->find("mime_type");
                if (mime && mime->asString() == "video/mp4")
                    r.fileName = "animation.gif.mp4";
            }
            r.thumbLoaded = false;
            r.valid = true;
            break;
        }
        case ResultKind::Sticker: {
            if (!j.find("sticker")) return r;
            r.valid = true;
            break;
        }
        case ResultKind::Video: {
            if (!j.find("video")) return r;
            const Json *v = j.find("video");
            if (v) {
                const Json *d = v->find("duration");
                if (d) r.duration = (int32_t)d->asInt();
            }
            if (r.title.empty()) r.title = "Video";
            r.valid = true;
            break;
        }
        case ResultKind::VoiceNote: {
            if (!j.find("voice_note")) return r;
            r.valid = true;
            break;
        }
        case ResultKind::Audio: {
            if (!j.find("audio")) return r;
            const Json *a = j.find("audio");
            if (a) {
                // audio/ogg is always a voice message (note §4.9).
                const Json *mime = a->find("mime_type");
                if (mime && mime->asString() == "audio/ogg")
                    r.kind = ResultKind::VoiceNote;
                const Json *d = a->find("duration");
                if (d) r.duration = (int32_t)d->asInt();
                const Json *fn = a->find("file_name");
                if (fn) r.fileName = fn->asString();
            }
            r.valid = true;
            break;
        }
        case ResultKind::Document: {
            if (!j.find("document")) return r;
            const Json *d = j.find("document");
            if (d) {
                // text/html content documents are NOT turned into
                // documents (note §4.9).
                const Json *mime = d->find("mime_type");
                if (mime && mime->asString() == "text/html") return r;
                const Json *fn = d->find("file_name");
                if (fn) r.fileName = fn->asString();
                const Json *sz = d->find("size");
                if (sz) r.fileSize = sz->asInt();
            }
            if (r.title.empty()) r.title = r.fileName;
            r.valid = true;
            break;
        }
        case ResultKind::Contact: {
            if (!j.find("contact")) return r;
            const Json *c = j.find("contact");
            if (c) {
                const Json *ph = c->find("phone_number");
                if (ph) r.phone = ph->asString();
                const Json *fn = c->find("first_name");
                const Json *ln = c->find("last_name");
                if (r.title.empty()) {
                    r.title = fn ? fn->asString() : "";
                    if (ln && !ln->asString().empty())
                        r.title += " " + ln->asString();
                }
            }
            // No description -> formatted phone number (note §4.9).
            if (r.description.empty()) r.description = r.phone;
            r.valid = true;
            break;
        }
        case ResultKind::Location: {
            if (!j.find("location")) return r;
            const Json *loc = j.find("location");
            if (loc) {
                const Json *la = loc->find("latitude");
                const Json *lo = loc->find("longitude");
                if (la) r.latitude = la->asDouble();
                if (lo) r.longitude = lo->asDouble();
            }
            r.valid = true;
            break;
        }
        case ResultKind::Venue: {
            if (!j.find("venue")) return r;
            const Json *v = j.find("venue");
            if (v) {
                const Json *loc = v->find("location");
                if (loc) {
                    const Json *la = loc->find("latitude");
                    const Json *lo = loc->find("longitude");
                    if (la) r.latitude = la->asDouble();
                    if (lo) r.longitude = lo->asDouble();
                }
            }
            r.valid = true;
            break;
        }
        case ResultKind::Game: {
            if (!j.find("game")) return r;
            // The game object is created locally with a random id
            // (note §2.2); TDLib carries the game payload.
            r.valid = true;
            break;
        }
        case ResultKind::Unknown: break;
    }
    return r;
}

char thumbnailLetter(const std::string &url, const std::string &title) {
    // First letter of the second-to-last domain part of the URL,
    // else the first letter of the title (note §2.2).
    std::string host;
    size_t scheme = url.find("://");
    size_t start = scheme == std::string::npos ? 0 : scheme + 3;
    size_t end = url.find('/', start);
    host = url.substr(start, end == std::string::npos
                                 ? std::string::npos
                                 : end - start);
    // Split host on '.'; second-to-last part.
    std::vector<std::string> parts;
    size_t pos = 0;
    while (true) {
        size_t dot = host.find('.', pos);
        if (dot == std::string::npos) {
            parts.push_back(host.substr(pos));
            break;
        }
        parts.push_back(host.substr(pos, dot - pos));
        pos = dot + 1;
    }
    if (parts.size() >= 2) {
        const std::string &part = parts[parts.size() - 2];
        if (!part.empty()) return (char)std::toupper((unsigned char)part[0]);
    }
    if (!title.empty()) return (char)std::toupper((unsigned char)title[0]);
    return '?';
}

std::string mapThumbnailUrl(double latitude, double longitude) {
    // Static map tile centred on the coordinates at zoom 15
    // (note §2.2). Telim has no maps provider yet, so this is the
    // request shape the provider would be called with; the UI draws
    // a "Map" placeholder tile instead of fetching it.
    char buf[128];
    std::snprintf(buf, sizeof buf, "map://static?lat=%.6f&lon=%.6f&zoom=15",
                  latitude, longitude);
    return buf;
}

InlineResults parseInlineQueryResults(const Json &j) {
    InlineResults out;
    const Json *qid = j.find("inline_query_id");
    if (qid) out.inlineQueryId = qid->asInt();
    const Json *off = j.find("next_offset");
    if (off) out.nextOffset = off->asString();
    const Json *btn = j.find("button");
    if (btn && btn->isObject()) {
        const Json *text = btn->find("text");
        if (text) out.buttonText = text->asString();
        const Json *type = btn->find("type");
        if (type && type->isObject()) {
            std::string t = type->tdType();
            if (t == "inlineQueryResultsButtonTypeStartBot") {
                out.buttonType = SwitchButtonType::StartBot;
                const Json *p = type->find("parameter");
                if (p) out.buttonParameter = p->asString();
            } else if (t == "inlineQueryResultsButtonTypeWebApp") {
                out.buttonType = SwitchButtonType::WebApp;
                const Json *u = type->find("url");
                if (u) out.buttonUrl = u->asString();
            }
        }
    }
    // TDLib 1.8.71 inlineQueryResults has no gallery flag in the
    // scheme (td_api.tl:8762); tdesktop's gallery flag comes from
    // the MTProto layer. Telim keeps gallery=false unless a future
    // TDLib field supplies it — marked here rather than invented.
    // UNVERIFIED: gallery flag has no td_api.tl field in v1.8.71.
    out.gallery = false;
    const Json *results = j.find("results");
    if (results && results->isArray()) {
        for (const Json &rj : results->arr) {
            InlineResult r = parseInlineResult(rj);
            if (r.valid) out.results.push_back(std::move(r));
        }
    }
    return out;
}

// ---------------------------------------------------------------- query flow
InlinePrefix parseComposerInlinePrefix(const std::string &text) {
    InlinePrefix out;
    if (text.empty() || text[0] != '@') return out;
    size_t space = text.find(' ');
    std::string bot = text.substr(1, space == std::string::npos
                                         ? std::string::npos
                                         : space - 1);
    if (bot.empty()) return out;
    // Bot token: letters/digits/underscore, must end in "bot" per
    // Telegram username rules for bots (checked loosely here — the
    // server resolves it; a non-bot username simply yields no
    // results, it is not an error in the UI).
    for (char c : bot) {
        if (!(std::isalnum((unsigned char)c) || c == '_')) return out;
    }
    out.isInline = true;
    out.botUsername = bot;
    out.query = space == std::string::npos ? "" : text.substr(space + 1);
    return out;
}

bool queryNeedsRequest(const InlineQueryState &state,
                       const std::string &newQuery, int64_t nowMs) {
    if (newQuery != state.query) return true;  // changed query: re-issue
    if (queryHasCache(state, newQuery)) return false;
    return nowMs - state.lastKeystrokeMs >= kInlineDebounceMs;
}

bool queryHasCache(const InlineQueryState &state, const std::string &query) {
    return state.cache.find(query) != state.cache.end();
}

const CacheEntry *queryCacheLookup(const InlineQueryState &state,
                                   const std::string &query) {
    auto it = state.cache.find(query);
    return it == state.cache.end() ? nullptr : &it->second;
}

void applyInlineResults(InlineQueryState &state, const std::string &query,
                        InlineResults results, int64_t nowMs) {
    CacheEntry entry;
    entry.results = std::move(results);
    entry.fetchedAtMs = nowMs;
    state.cache[query] = std::move(entry);
    state.pendingOffset = state.cache[query].results.nextOffset;
    state.loading = false;
    state.selectedIndex = -1;
}

bool queryNeedsNextPage(const InlineQueryState &state,
                        const std::string &query) {
    const CacheEntry *e = queryCacheLookup(state, query);
    if (!e) return false;
    return !e->results.nextOffset.empty();
}

void onInlineQueryFailed(InlineQueryState &state) {
    state.loading = false;  // silent: no error UI (note §4.5)
}

bool canChooseResult(const InlineQueryState &state,
                     const InlineResult &result) {
    if (state.restricted) return false;
    if (!result.valid) return false;
    // Photo/GIF clicks are swallowed until the thumbnail loads.
    if ((result.kind == ResultKind::Photo ||
         result.kind == ResultKind::Animation) &&
        !result.thumbLoaded)
        return false;
    return true;
}

// ---------------------------------------------------------------- TDLib builders
Json buildGetInlineQueryResults(int64_t botUserId, int64_t chatId,
                                const std::string &query,
                                const std::string &offset) {
    Json req = obj("getInlineQueryResults");
    req.set("bot_user_id", Json::makeInt(botUserId));
    req.set("chat_id", Json::makeInt(chatId));
    Json loc = obj("location");  // empty geo point (note §4.2)
    loc.set("latitude", Json::makeNum(0));
    loc.set("longitude", Json::makeNum(0));
    req.set("user_location", loc);
    req.set("query", Json::makeStr(query));
    req.set("offset", Json::makeStr(offset));
    return req;
}

Json buildSendInlineQueryResultMessage(int64_t chatId, int64_t queryId,
                                       const std::string &resultId,
                                       bool hideViaBot) {
    Json req = obj("sendInlineQueryResultMessage");
    req.set("chat_id", Json::makeInt(chatId));
    req.set("topic_id", obj("messageTopicGeneral"));
    req.set("reply_to", obj("inputMessageReplyToMessage"));
    req.set("options", obj("messageSendOptions"));
    req.set("query_id", Json::makeInt(queryId));
    req.set("result_id", Json::makeStr(resultId));
    req.set("hide_via_bot", Json::makeBool(hideViaBot));
    return req;
}

SwitchAction resolveSwitchAction(const InlineResults &results) {
    if (results.buttonType == SwitchButtonType::WebApp &&
        !results.buttonUrl.empty())
        return SwitchAction::OpenWebApp;
    if (results.buttonType == SwitchButtonType::StartBot)
        return SwitchAction::OpenBotChat;
    return SwitchAction::None;
}

// ---------------------------------------------------------------- attach menu
AttachMenuBot parseAttachmentMenuBot(const Json &j) {
    AttachMenuBot b;
    const Json *id = j.find("bot_user_id");
    if (id) b.botUserId = id->asInt();
    auto flag = [&](const char *key) {
        const Json *v = j.find(key);
        return v ? v->asBool(false) : false;
    };
    b.supportsSelfChat = flag("supports_self_chat");
    b.supportsUserChats = flag("supports_user_chats");
    b.supportsBotChats = flag("supports_bot_chats");
    b.supportsGroupChats = flag("supports_group_chats");
    b.supportsChannelChats = flag("supports_channel_chats");
    b.requestWriteAccess = flag("request_write_access");
    b.isAdded = flag("is_added");
    b.showInAttachMenu = flag("show_in_attachment_menu");
    b.showInSideMenu = flag("show_in_side_menu");
    b.showDisclaimerInSideMenu = flag("show_disclaimer_in_side_menu");
    const Json *name = j.find("name");
    if (name) b.name = name->asString();
    return b;
}

bool attachMenuEntryVisible(const AttachMenuBot &bot,
                            const std::string &peerKind,
                            bool inlineForbidden, bool hasStarsPrice) {
    if (!bot.showInAttachMenu) return false;
    if (inlineForbidden || hasStarsPrice) return false;
    std::string peer = lowerAscii(peerKind);
    if (peer == "self") return bot.supportsSelfChat;
    if (peer == "user") return bot.supportsUserChats;
    if (peer == "bot") return bot.supportsBotChats;
    if (peer == "group") return bot.supportsGroupChats;
    if (peer == "channel") return bot.supportsChannelChats;
    return false;
}

std::vector<std::string> attachMenuFixedEntries(bool canSendPhotos,
                                                bool canSendDocs,
                                                bool canSendPolls,
                                                bool canAuthorArticles,
                                                bool hasMapsProvider) {
    std::vector<std::string> entries;
    if (canSendPhotos) entries.push_back("Photo or video");
    if (canSendDocs) entries.push_back("Document");
    if (canSendPolls) entries.push_back("Poll");
    entries.push_back("To-do list");
    if (canAuthorArticles) entries.push_back("Article");
    if (hasMapsProvider) entries.push_back("Location");
    entries.push_back("Music");
    return entries;
}

Json buildGetAttachmentMenuBot(int64_t botUserId) {
    Json req = obj("getAttachmentMenuBot");
    req.set("bot_user_id", Json::makeInt(botUserId));
    return req;
}

Json buildToggleBotInAttachmentMenu(int64_t botUserId, bool isAdded,
                                    bool allowWriteAccess) {
    Json req = obj("toggleBotIsAddedToAttachmentMenu");
    req.set("bot_user_id", Json::makeInt(botUserId));
    req.set("is_added", Json::makeBool(isAdded));
    req.set("allow_write_access", Json::makeBool(allowWriteAccess));
    return req;
}

Json buildGetGrossingWebAppBots(const std::string &offset, int32_t limit) {
    Json req = obj("getGrossingWebAppBots");
    req.set("offset", Json::makeStr(offset));
    req.set("limit", Json::makeInt(limit));
    return req;
}

// ---------------------------------------------------------------- Mini App open
const char *webAppPlatformString() { return "telim"; }

// ThemeParameters (td_api.tl:1235): int32 0xRRGGBB colours. Values
// are the Telim Fluid palette; the full 14-field widget theme lives
// in ui/tgw.h (tgw_theme fields).
Json buildThemeParameters(bool dark) {
    Json t = obj("themeParameters");
    auto col = [](int64_t v) { return Json::makeInt(v); };
    t.set("background_color", col(dark ? 0x17212b : 0xffffff));
    t.set("secondary_background_color", col(dark ? 0x232e3c : 0xf4f4f5));
    t.set("header_background_color", col(dark ? 0x17212b : 0xffffff));
    t.set("bottom_bar_background_color", col(dark ? 0x17212b : 0xffffff));
    t.set("section_background_color", col(dark ? 0x232e3c : 0xffffff));
    t.set("section_separator_color", col(dark ? 0x0e1621 : 0xe4e4e4));
    t.set("text_color", col(dark ? 0xffffff : 0x000000));
    t.set("accent_text_color", col(dark ? 0x6ab3f3 : 0x168acd));
    t.set("section_header_text_color", col(dark ? 0x6ab3f3 : 0x168acd));
    t.set("subtitle_text_color", col(dark ? 0x7f91a4 : 0x999999));
    t.set("destructive_text_color", col(0xe53935));
    t.set("hint_color", col(dark ? 0x7f91a4 : 0x999999));
    t.set("link_color", col(dark ? 0x6ab3f3 : 0x168acd));
    t.set("button_color", col(dark ? 0x5288c1 : 0x40a7e3));
    t.set("button_text_color", col(0xffffff));
    return t;
}

std::string webAppThemeJson(bool dark) {
    return buildThemeParameters(dark).dump();
}

namespace {
Json webAppOpenParams(bool dark, const std::string &applicationName) {
    Json p = obj("webAppOpenParameters");
    p.set("theme", buildThemeParameters(dark));
    p.set("application_name", Json::makeStr(applicationName));
    p.set("mode", obj("webAppOpenModeFullSize"));
    return p;
}
}  // namespace

Json buildGetWebAppUrl(int64_t botUserId, const std::string &url,
                       bool dark, const std::string &applicationName) {
    Json req = obj("getWebAppUrl");
    req.set("bot_user_id", Json::makeInt(botUserId));
    req.set("url", Json::makeStr(url));
    req.set("parameters", webAppOpenParams(dark, applicationName));
    return req;
}

Json buildGetMainWebApp(int64_t chatId, int64_t botUserId,
                        const std::string &startParameter, bool dark) {
    Json req = obj("getMainWebApp");
    req.set("chat_id", Json::makeInt(chatId));
    req.set("bot_user_id", Json::makeInt(botUserId));
    req.set("start_parameter", Json::makeStr(startParameter));
    req.set("parameters", webAppOpenParams(dark, "telim"));
    return req;
}

Json buildGetWebAppLinkUrl(int64_t chatId, int64_t botUserId,
                           const std::string &shortName,
                           const std::string &startParameter,
                           bool allowWriteAccess, bool dark) {
    Json req = obj("getWebAppLinkUrl");
    req.set("chat_id", Json::makeInt(chatId));
    req.set("bot_user_id", Json::makeInt(botUserId));
    req.set("web_app_short_name", Json::makeStr(shortName));
    req.set("start_parameter", Json::makeStr(startParameter));
    req.set("allow_write_access", Json::makeBool(allowWriteAccess));
    req.set("parameters", webAppOpenParams(dark, "telim"));
    return req;
}

Json buildGetGuardBotWebAppUrl(int64_t queryId, bool dark) {
    Json req = obj("getGuardBotWebAppUrl");
    req.set("query_id", Json::makeInt(queryId));
    req.set("parameters", webAppOpenParams(dark, "telim"));
    return req;
}

Json buildOpenWebApp(int64_t chatId, int64_t botUserId,
                     const std::string &url, bool dark) {
    Json req = obj("openWebApp");
    req.set("chat_id", Json::makeInt(chatId));
    req.set("bot_user_id", Json::makeInt(botUserId));
    req.set("url", Json::makeStr(url));
    req.set("topic_id", obj("messageTopicGeneral"));
    req.set("reply_to", obj("inputMessageReplyToMessage"));
    req.set("parameters", webAppOpenParams(dark, "telim"));
    return req;
}

Json buildAnswerWebAppQuery(const std::string &webAppQueryId,
                            const Json &result) {
    Json req = obj("answerWebAppQuery");
    req.set("web_app_query_id", Json::makeStr(webAppQueryId));
    req.set("result", result);
    return req;
}

// ---------------------------------------------------------------- confirmations
bool miniAppNeedsOpenConfirm(const MiniAppConfirmState &state) {
    if (state.botVerified) return false;
    if (state.botTrusted) return false;  // sticky trust
    return true;
}

bool miniAppConfirmOkEnabled(const MiniAppConfirmState &state) {
    if (state.kind == MiniAppConfirmKind::Disclaimer) return state.agreed;
    return true;
}

void miniAppConfirmAccepted(MiniAppConfirmState &state) {
    state.botTrusted = true;  // sticky: never ask again for this bot
    state.open = false;
    state.kind = MiniAppConfirmKind::None;
}

// ---------------------------------------------------------------- prepared msg
bool preparedPreviewShouldClose(const PreparedPreviewState &state) {
    return state.open && state.messageDeleted;
}

std::string preparedPreviewAbout(const std::string &botName) {
    return botName +
           " mini app suggests you to send this message to a chat "
           "you select.";
}

// ---------------------------------------------------------------- downloads
DownloadsProgress aggregateDownloads(
    const std::vector<DownloadEntry> &entries) {
    DownloadsProgress p;
    for (const auto &e : entries) {
        p.totalBytes += e.totalBytes;
        p.readyBytes += e.readyBytes;
        if (e.state == DownloadState::Loading) p.loading++;
        if (e.state == DownloadState::Ready) p.ready++;
    }
    return p;
}

std::vector<DownloadEntry> pruneDownloads(
    const std::vector<DownloadEntry> &entries,
    const std::function<bool(const std::string &path, int64_t size)> &exists) {
    std::vector<DownloadEntry> kept;
    for (const auto &e : entries) {
        // Only completed downloads are persisted; entries whose file
        // no longer exists or whose size changed are pruned (§4).
        if (e.state != DownloadState::Ready) continue;
        if (exists && !exists(e.localPath, e.totalBytes)) continue;
        kept.push_back(e);
    }
    return kept;
}

// ---------------------------------------------------------------- device storage
bool DeviceStorage::write(const std::string &key,
                          const std::string &value) {
    if ((int64_t)value.size() > kDeviceStorageMaxBytes) return false;
    auto it = entries_.find(key);
    int64_t old = it == entries_.end() ? 0 : (int64_t)it->second.size();
    if (totalBytes_ - old + (int64_t)value.size() >
        kDeviceStorageMaxBytes)
        return false;
    entries_[key] = value;
    totalBytes_ = totalBytes_ - old + (int64_t)value.size();
    return true;
}

bool DeviceStorage::read(const std::string &key,
                         std::string &value) const {
    auto it = entries_.find(key);
    if (it == entries_.end()) return false;
    value = it->second;
    return true;
}

bool DeviceStorage::erase(const std::string &key) {
    auto it = entries_.find(key);
    if (it == entries_.end()) return false;
    totalBytes_ -= (int64_t)it->second.size();
    entries_.erase(it);
    return true;
}

void DeviceStorage::clear() {
    entries_.clear();
    totalBytes_ = 0;
}

// ---------------------------------------------------------------- mock seeds
void seedMockInlineResults(InlineBotsState &state, int64_t chatId) {
    state.mock = true;
    state.query.chatId = chatId;
    state.query.botUserId = 777001;
    state.query.botUsername = "gif";
    state.query.query = "cat";
    InlineResults res;
    res.inlineQueryId = 123456789;
    res.nextOffset = "10";
    res.buttonText = "Search in @gif";
    res.buttonType = SwitchButtonType::StartBot;
    res.buttonParameter = "cat";
    InlineResult photo;
    photo.id = "photo-1";
    photo.kind = ResultKind::Photo;
    photo.title = "Cat photo";
    photo.description = "A cat sitting in the sun";
    photo.thumbLoaded = true;
    photo.valid = true;
    res.results.push_back(photo);
    InlineResult gif;
    gif.id = "gif-1";
    gif.kind = ResultKind::Animation;
    gif.title = "Dancing cat";
    gif.fileName = "animation.gif";
    gif.thumbLoaded = true;
    gif.valid = true;
    res.results.push_back(gif);
    InlineResult article;
    article.id = "art-1";
    article.kind = ResultKind::Article;
    article.title = "Cats — Wikipedia";
    article.description = "The cat is a domestic species of small mammal.";
    article.url = "https://en.wikipedia.org/wiki/Cat";
    article.valid = true;
    res.results.push_back(article);
    InlineResult sticker;
    sticker.id = "stk-1";
    sticker.kind = ResultKind::Sticker;
    sticker.title = "Cat sticker";
    sticker.valid = true;
    res.results.push_back(sticker);
    state.query.cache["cat"] = CacheEntry{res, 0};
    state.query.pendingOffset = "10";
}

void seedMockAttachBots(InlineBotsState &state) {
    state.mock = true;
    AttachMenuBot b;
    b.botUserId = 777002;
    b.name = "Mini Shop";
    b.supportsUserChats = true;
    b.supportsGroupChats = true;
    b.showInAttachMenu = true;
    b.isAdded = true;
    b.iconLoaded = true;
    state.attachBots.push_back(b);
    AttachMenuBot c;
    c.botUserId = 777003;
    c.name = "Game Bot";
    c.supportsUserChats = true;
    c.supportsGroupChats = true;
    c.supportsChannelChats = true;
    c.requestWriteAccess = true;
    c.showInAttachMenu = true;
    c.showDisclaimerInSideMenu = true;
    c.iconLoaded = true;
    state.attachBots.push_back(c);
}

void seedMockDownloads(InlineBotsState &state) {
    state.mock = true;
    state.downloadsPanelOpen = true;
    DownloadEntry d;
    d.botUserId = 777002;
    d.botName = "Mini Shop";
    d.url = "https://example.com/invoice.pdf";
    d.fileName = "invoice.pdf";
    d.localPath = "/tmp/invoice.pdf";
    d.state = DownloadState::Ready;
    d.totalBytes = 102400;
    d.readyBytes = 102400;
    state.downloads.push_back(d);
    DownloadEntry e;
    e.botUserId = 777002;
    e.botName = "Mini Shop";
    e.url = "https://example.com/catalog.zip";
    e.fileName = "catalog.zip";
    e.state = DownloadState::Loading;
    e.totalBytes = 5242880;
    e.readyBytes = 1048576;
    state.downloads.push_back(e);
}

// ---------------------------------------------------------------- drawing
bool drawInlineResultRow(cui_ctx *ui, const InlineResult &result,
                         bool gallery, bool selected) {
    cui_card_opts co{};
    co.hoverable = true;
    co.selected = selected;
    bool clicked = false;
    if (cui_card_begin(ui, &co)) clicked = true;
    if (isGalleryCell(result.kind, gallery)) {
        // Grid cell: media area (96px in tdesktop) + kind tag.
        char buf[192];
        std::snprintf(buf, sizeof buf, "[%s] %s",
                      kindLabel(result.kind).c_str(),
                      result.title.empty() ? result.id.c_str()
                                           : result.title.c_str());
        cui_label(ui, buf);
        if (result.kind == ResultKind::Animation && !result.thumbLoaded)
            cui_muted(ui, "Loading preview…");
    } else {
        // Full-line row: thumb tile / letter + title + description.
        cui_box row{};
        row.dir = CUI_ROW;
        row.width = CUI_FILL;
        row.gap = 8;
        row.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &row);
        char letter[2] = {(char)thumbnailLetter(result.url, result.title),
                          '\0'};
        cui_avatar_opts ao{};
        ao.size = result.kind == ResultKind::Document ||
                          result.kind == ResultKind::Audio
                      ? kInlineFileSizePx
                      : kInlineThumbSizePx;
        cui_avatar_ex(ui, letter, &ao);
        cui_box col{};
        col.width = CUI_FILL;
        col.gap = 2;
        cui_column_begin(ui, &col);
        std::string title = result.title.empty()
                                ? kindLabel(result.kind)
                                : result.title;
        if (result.kind == ResultKind::Contact && !result.phone.empty())
            title += "  ·  " + result.phone;
        cui_label(ui, title.c_str());
        std::string desc = result.description;
        if (result.kind == ResultKind::Video && result.duration > 0) {
            char d[32];
            std::snprintf(d, sizeof d, "%d:%02d", result.duration / 60,
                          result.duration % 60);
            desc = std::string(d) + (desc.empty() ? "" : "  " + desc);
        }
        if (result.kind == ResultKind::Document && result.fileSize > 0) {
            char s[64];
            std::snprintf(s, sizeof s, "%lld bytes",
                          (long long)result.fileSize);
            desc = std::string(s) + (desc.empty() ? "" : "  " + desc);
        }
        if (!desc.empty()) cui_muted(ui, desc.c_str());
        if (!result.url.empty()) cui_muted(ui, result.url.c_str());
        cui_box_end(ui);
        cui_box_end(ui);
    }
    cui_card_end(ui);
    return clicked;
}

bool drawInlineResultsPanel(cui_ctx *ui, InlineBotsState &state,
                            data::Session &session, TdClient &td,
                            bool mock) {
    (void)session;
    (void)td;
    (void)mock;
    if (!state.resultsPanelOpen) return false;
    InlineQueryState &q = state.query;
    const CacheEntry *entry = queryCacheLookup(q, q.query);
    // Floating panel above the composer (inline_bots.md §2.1): drawn
    // as a dialog, not in flow — in flow it landed below the window
    // edge and the rows were clipped. Closing the dialog closes the
    // panel; choosing a result also closes it.
    std::string title = "Inline results";
    if (!q.botUsername.empty()) title += " — @" + q.botUsername;
    bool open = state.resultsPanelOpen;
    cui_dialog_opts dopts{};
    dopts.width = 560;
    if (!cui_dialog_begin(ui, title.c_str(), &open, &dopts)) return false;
    state.resultsPanelOpen = open;
    if (!open) {
        cui_dialog_end(ui);
        return false;
    }
    cui_box col{};
    col.width = CUI_FILL;
    col.gap = 4;
    cui_column_begin(ui, &col);
    if (q.restricted) {
        cui_muted(ui, q.restrictedText.empty()
                          ? "Inline results are not available in this chat."
                          : q.restrictedText.c_str());
        if (q.restrictedBoostLink) {
            if (cui_link(ui, "Boost this chat to enable inline results")) {
                // Boost-resolution flow lives in info/statistics;
                // the link is honest UI, the flow is not faked here.
            }
        }
        cui_box_end(ui);
        cui_dialog_end(ui);
        return false;
    }
    if (q.loading) {
        cui_muted(ui, "Loading results…");
        cui_box_end(ui);
        cui_dialog_end(ui);
        return false;
    }
    if (entry && !entry->results.buttonText.empty()) {
        // Switch-to-PM button pinned at the top of the panel (§2.3).
        if (actionRow(ui, entry->results.buttonText.c_str(), false)) {
            SwitchAction act = resolveSwitchAction(entry->results);
            if (act == SwitchAction::OpenWebApp) {
                state.webAppPanelOpen = true;
                state.webAppUrl = entry->results.buttonUrl;
                state.openBotUserId = q.botUserId;
                state.openBotName = q.botUsername;
            } else if (act == SwitchAction::OpenBotChat) {
                // Opens the bot chat with the start token; the
                // history widget records this chat as the inline
                // return destination (note §2.3).
            }
        }
    }
    if (!entry || entry->results.results.empty()) {
        cui_muted(ui, "No results.");
        cui_box_end(ui);
        cui_dialog_end(ui);
        return false;
    }
    bool chosen = false;
    cui_scroll_opts so{};
    so.id = "inline-results";
    so.width = CUI_FILL;
    so.height = CUI_PX(360);
    cui_scroll_begin(ui, &so);
    for (size_t i = 0; i < entry->results.results.size(); i++) {
        const InlineResult &r = entry->results.results[i];
        bool selected = (int)i == q.selectedIndex;
        if (drawInlineResultRow(ui, r, entry->results.gallery, selected)) {
            q.selectedIndex = (int)i;
            if (canChooseResult(q, r)) {
                // Send via TDLib sendInlineQueryResultMessage.
                if (!mock) {
                    Json req = buildSendInlineQueryResultMessage(
                        q.chatId, entry->results.inlineQueryId, r.id,
                        false);
                    (void)td.send(req);
                }
                chosen = true;
            } else if ((r.kind == ResultKind::Photo ||
                        r.kind == ResultKind::Animation) &&
                       !r.thumbLoaded) {
                // Click starts the load and does NOT send (§3).
                q.toast = "Loading preview…";
            }
        }
    }
    cui_scroll_end(ui);
    if (!q.toast.empty()) {
        cui_muted(ui, q.toast.c_str());
        q.toast.clear();
    }
    cui_box_end(ui);
    cui_dialog_end(ui);
    if (chosen) state.resultsPanelOpen = false;
    return chosen;
}

void drawAttachMenuBots(cui_ctx *ui, InlineBotsState &state,
                        const std::string &peerKind,
                        bool inlineForbidden, bool hasStarsPrice) {
    if (!state.attachMenuOpen) return;
    // The menu is a dialog, not in-flow content — in flow it landed
    // below the window edge and the entries were clipped.
    bool open = state.attachMenuOpen;
    cui_dialog_opts dopts{};
    dopts.width = 400;
    if (!cui_dialog_begin(ui, "Attach", &open, &dopts)) {
        state.attachMenuOpen = false;
        return;
    }
    state.attachMenuOpen = open;
    if (!open) {
        cui_dialog_end(ui);
        return;
    }
    // Fixed entries first, then one entry per visible attach-menu
    // bot (note §2.7). If the menu ends up empty, no menu is
    // returned at all — the caller checks attachMenuOpen.
    auto fixed = attachMenuFixedEntries(true, true, true, false, false);
    for (const std::string &e : fixed) {
        if (cui_button_ex(ui, e.c_str(), nullptr)) {
            // Non-bot entries are handled by the composer/attach
            // flow in history; this menu only owns the bot entries.
        }
    }
    for (const AttachMenuBot &bot : state.attachBots) {
        if (!attachMenuEntryVisible(bot, peerKind, inlineForbidden,
                                    hasStarsPrice))
            continue;
        std::string label = bot.name;
        if (!bot.iconLoaded) label += "  (loading icon…)";
        if (cui_button_ex(ui, label.c_str(), nullptr)) {
            state.openBotUserId = bot.botUserId;
            state.openBotName = bot.name;
            state.webAppPanelOpen = true;
            if (bot.showDisclaimerInSideMenu && !state.confirm.botTrusted) {
                state.confirm.kind = MiniAppConfirmKind::Disclaimer;
                state.confirm.botName = bot.name;
                state.confirm.botUserId = bot.botUserId;
                state.confirm.agreed = false;
                state.confirm.open = true;
            } else if (bot.requestWriteAccess) {
                state.confirm.kind = MiniAppConfirmKind::WriteAccess;
                state.confirm.botName = bot.name;
                state.confirm.botUserId = bot.botUserId;
                state.confirm.open = true;
            }
        }
    }
    cui_dialog_end(ui);
}

bool drawMiniAppConfirmDialog(cui_ctx *ui, InlineBotsState &state) {
    MiniAppConfirmState &c = state.confirm;
    if (!c.open || c.kind == MiniAppConfirmKind::None) return false;
    const char *title = "Mini App";
    switch (c.kind) {
        case MiniAppConfirmKind::OpenApp:
        case MiniAppConfirmKind::WriteAccess: title = "Open Mini App"; break;
        case MiniAppConfirmKind::Disclaimer: title = "Warning"; break;
        case MiniAppConfirmKind::EmojiStatusAccess:
            title = "Emoji Status"; break;
        case MiniAppConfirmKind::SetEmojiStatus:
            title = "Set Emoji Status"; break;
        case MiniAppConfirmKind::RemoveFromMenu:
            title = "Remove from menu"; break;
        case MiniAppConfirmKind::None: break;
    }
    bool open = true;
    cui_dialog_opts o{};
    o.width = 440;
    if (!cui_dialog_begin(ui, title, &open, &o)) {
        c.open = false;
        return false;
    }
    if (c.kind == MiniAppConfirmKind::Disclaimer) {
        cui_label(ui, "You are about to use a mini app operated by an "
                      "independent party not affiliated with Telegram. "
                      "You must agree to the Terms of Use for mini apps "
                      "to continue.");
        cui_checkbox_ex(ui, "I agree to the Terms of Use", &c.agreed,
                        nullptr);
    } else if (c.kind == MiniAppConfirmKind::RemoveFromMenu) {
        char buf[256];
        std::snprintf(buf, sizeof buf,
                      "Remove %s from the attachment menu?",
                      c.botName.c_str());
        cui_label(ui, buf);
    } else if (c.kind == MiniAppConfirmKind::SetEmojiStatus) {
        char buf[256];
        std::snprintf(buf, sizeof buf, "Set emoji status: %s",
                      c.emojiSetName.c_str());
        cui_label(ui, buf);
    } else {
        char buf[512];
        std::snprintf(buf, sizeof buf,
                      "By launching this mini app, you agree to the "
                      "Terms of Service for Mini Apps. (%s)",
                      c.botName.c_str());
        cui_label(ui, buf);
        if (c.kind == MiniAppConfirmKind::WriteAccess) {
            char cb[256];
            std::snprintf(cb, sizeof cb, "Allow %s to send me messages",
                          c.botName.c_str());
            cui_checkbox_ex(ui, cb, &c.allowWriteAccess, nullptr);
        }
    }
    cui_dialog_footer_begin(ui);
    bool okEnabled = miniAppConfirmOkEnabled(c);
    cui_button_opts bo{};
    bo.variant = CUI_BUTTON_PRIMARY;
    bo.disabled = !okEnabled;
    const char *okLabel =
        c.kind == MiniAppConfirmKind::RemoveFromMenu ? "Remove" : "Launch";
    if (cui_button_ex(ui, okLabel, &bo)) {
        if (c.kind == MiniAppConfirmKind::RemoveFromMenu) {
            c.open = false;
            c.kind = MiniAppConfirmKind::None;
        } else {
            miniAppConfirmAccepted(c);
        }
    }
    if (cui_button_ex(ui, "Cancel", nullptr)) {
        // Cancelling closes the Mini App (note §2.6).
        c.open = false;
        c.kind = MiniAppConfirmKind::None;
        state.webAppPanelOpen = false;
    }
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
    if (!open) {
        c.open = false;
        c.kind = MiniAppConfirmKind::None;
    }
    return true;
}

bool drawPreparedPreviewDialog(cui_ctx *ui, InlineBotsState &state) {
    PreparedPreviewState &p = state.prepared;
    if (!p.open) return false;
    if (preparedPreviewShouldClose(p)) {
        p.open = false;
        return false;
    }
    bool open = true;
    cui_dialog_opts o{};
    o.width = 440;
    if (!cui_dialog_begin(ui, "Share Message", &open, &o)) {
        p.open = false;
        return false;
    }
    cui_label(ui, p.previewText.c_str());
    if (!p.hasRecipient()) {
        cui_muted(ui, preparedPreviewAbout(p.botName).c_str());
    } else {
        cui_label(ui, p.recipientTitle.c_str());
    }
    cui_dialog_footer_begin(ui);
    if (!p.hasRecipient()) {
        if (actionRow(ui, "Share With...", true)) {
            // Recipient picker lives in PeerListBox; the parent
            // wires the pick into state.prepared.recipientChatId.
            p.recipientChatId = -1;  // picker pending (not a real chat)
        }
    } else if (p.recipientChatId > 0) {
        if (actionRow(ui, "Send", true)) p.open = false;
    }
    if (cui_button_ex(ui, "Cancel", nullptr)) p.open = false;
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
    if (!open) p.open = false;
    return true;
}

bool drawDownloadFileDialog(cui_ctx *ui, InlineBotsState &state) {
    DownloadFileBoxState &b = state.downloadBox;
    if (!b.open) return false;
    bool open = true;
    cui_dialog_opts o{};
    o.width = 440;
    if (!cui_dialog_begin(ui, "Download File", &open, &o)) {
        b.open = false;
        b.chosenPath.clear();
        return false;
    }
    char buf[512];
    std::snprintf(buf, sizeof buf,
                  "%s suggests you download the following file:\n%s",
                  b.botName.c_str(), b.fileName.c_str());
    cui_label(ui, buf);
    cui_dialog_footer_begin(ui);
    if (actionRow(ui, "Download", true)) {
        // Native save-file dialog is platform work; the chosen path
        // is passed back by the parent. Nothing is sent if the
        // owning Mini App closed meanwhile (note §2.5).
        if (b.shouldSend()) b.chosenPath = b.fileName;
        b.open = false;
    }
    if (cui_button_ex(ui, "Cancel", nullptr)) {
        b.open = false;
        b.chosenPath.clear();  // empty path = no choice (§2.5)
    }
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
    if (!open) {
        b.open = false;
        b.chosenPath.clear();
    }
    return true;
}

void drawInlineDownloadsPanel(cui_ctx *ui, InlineBotsState &state) {
    if (!state.downloadsPanelOpen) return;
    // The panel is a dialog, not in-flow content — in flow it landed
    // below the window edge and the rows were clipped.
    bool open = state.downloadsPanelOpen;
    cui_dialog_opts dopts{};
    dopts.width = 560;
    if (!cui_dialog_begin(ui, "Mini App downloads", &open, &dopts)) {
        state.downloadsPanelOpen = false;
        return;
    }
    state.downloadsPanelOpen = open;
    if (!open) {
        cui_dialog_end(ui);
        return;
    }
    DownloadsProgress p = aggregateDownloads(state.downloads);
    char sum[128];
    std::snprintf(sum, sizeof sum, "%d loading, %d ready",
                  p.loading, p.ready);
    cui_muted(ui, sum);
    for (const DownloadEntry &d : state.downloads) {
        cui_box row{};
        row.dir = CUI_ROW;
        row.width = CUI_FILL;
        row.gap = 8;
        row.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &row);
        cui_label(ui, d.fileName.c_str());
        if (d.state == DownloadState::Loading) {
            cui_progress_opts po{};
            po.show_value = true;
            cui_progress_ex(ui, (float)d.progress(), &po);
            if (cui_button_ex(ui, "Cancel", nullptr)) {
                // Cancel removes the entry (note §4); the parent
                // mutates state.downloads on the click.
            }
        } else if (d.state == DownloadState::Ready) {
            if (cui_button_ex(ui, "Open", nullptr)) {
                // Reveals the file in its folder (platform work).
            }
        } else if (d.state == DownloadState::Failed) {
            cui_muted(ui, "Failed to download");
            if (cui_button_ex(ui, "Retry", nullptr)) {
                // Restarts the load (note §4).
            }
        }
        cui_box_end(ui);
    }
    cui_dialog_end(ui);
}

void drawMiniAppPanel(cui_ctx *ui, InlineBotsState &state, TdClient &td,
                      bool mock) {
    (void)td;
    (void)mock;
    if (!state.webAppPanelOpen) return;
    // The panel is a dialog, not in-flow content — in flow it landed
    // below the window edge and the chrome was clipped.
    bool open = state.webAppPanelOpen;
    cui_dialog_opts dopts{};
    dopts.width = 560;
    std::string title = state.openBotName.empty() ? "Mini App"
                                                  : state.openBotName;
    if (!cui_dialog_begin(ui, title.c_str(), &open, &dopts)) {
        state.webAppPanelOpen = false;
        return;
    }
    state.webAppPanelOpen = open;
    if (!open) {
        cui_dialog_end(ui);
        return;
    }
    cui_box col{};
    col.width = CUI_FILL;
    col.gap = 4;
    cui_column_begin(ui, &col);
    cui_box row{};
    row.dir = CUI_ROW;
    row.width = CUI_FILL;
    row.gap = 8;
    row.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &row);
    cui_label(ui, state.openBotName.empty() ? "Mini App"
                                           : state.openBotName.c_str());
    cui_muted(ui, "verified bot");
    if (cui_button_ex(ui, "Open Bot", nullptr)) {
        // Opens the bot's chat (note §3).
    }
    if (cui_button_ex(ui, "Remove from menu", nullptr)) {
        state.confirm.kind = MiniAppConfirmKind::RemoveFromMenu;
        state.confirm.botName = state.openBotName;
        state.confirm.botUserId = state.openBotUserId;
        state.confirm.open = true;
    }
    if (cui_button_ex(ui, "Close", nullptr))
        state.webAppPanelOpen = false;
    cui_box_end(ui);
    // TODO(P3): the rendered Web App itself needs the sandboxed
    // engine / webview host (see ui/tgw.h). Never fake it: show the
    // URL and an honest placeholder, not a pretend render.
    cui_muted(ui, state.webAppUrl.c_str());
    cui_label(ui, "Mini App content is not rendered yet — the sandboxed "
                  "Web App engine is open custom work (TODO P3).");
    cui_box_end(ui);
    cui_dialog_end(ui);
}

}  // namespace telim::inline_bots
