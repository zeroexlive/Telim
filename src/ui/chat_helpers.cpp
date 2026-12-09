// Telim — chat helpers. See chat_helpers.h.

#include "ui/chat_helpers.h"

#include <algorithm>
#include <cctype>

#include <cui/cui_icons.h>

#include "json.h"

namespace telim::chathelpers {

namespace {

// ASCII case fold (names are matched on their ASCII parts; full Unicode
// folding is out of scope while CUI text shaping is off).
std::string fold(const std::string &s) {
    std::string out = s;
    for (char &c : out) c = (char)std::tolower((unsigned char)c);
    return out;
}

bool containsFolded(const std::string &hay, const std::string &needle) {
    if (needle.empty()) return true;
    return fold(hay).find(fold(needle)) != std::string::npos;
}

bool startsWithFolded(const std::string &s, const std::string &prefix) {
    if (prefix.size() > s.size()) return false;
    return fold(s).compare(0, prefix.size(), fold(prefix)) == 0;
}

// Score a candidate field against a query: prefix beats substring.
int matchScore(const std::string &field, const std::string &query) {
    if (query.empty()) return 50;
    if (startsWithFolded(field, query)) return 100;
    if (containsFolded(field, query)) return 50;
    return 0;
}

std::string stripTypePrefix(const std::string &type, const char *prefix) {
    std::string p(prefix);
    if (type.compare(0, p.size(), p) != 0) return type;
    std::string rest = type.substr(p.size());
    if (!rest.empty()) rest[0] = (char)std::tolower((unsigned char)rest[0]);
    return rest;
}

std::string jsonStr(const Json &o, const char *key) {
    const Json *v = o.find(key);
    return v ? v->asString() : std::string();
}

int64_t jsonInt(const Json &o, const char *key) {
    const Json *v = o.find(key);
    return v ? v->asInt() : 0;
}

bool jsonBool(const Json &o, const char *key, bool fallback = false) {
    const Json *v = o.find(key);
    return v ? v->asBool(fallback) : fallback;
}

}  // namespace

// ---------------------------------------------------------------- emoji table
const std::vector<EmojiEntry> &emojiTable() {
    static const std::vector<EmojiEntry> table = {
        // Smileys
        {"\xF0\x9F\x98\x80", "grinning face", "grin", "Smileys"},
        {"\xF0\x9F\x98\x82", "face with tears of joy", "joy", "Smileys"},
        {"\xF0\x9F\x98\x89", "winking face", "wink", "Smileys"},
        {"\xF0\x9F\x98\x8D", "smiling face with heart-eyes", "heart_eyes", "Smileys"},
        {"\xF0\x9F\x98\x98", "face blowing a kiss", "kiss", "Smileys"},
        {"\xF0\x9F\x98\x8E", "smiling face with sunglasses", "cool", "Smileys"},
        {"\xF0\x9F\xA4\x94", "thinking face", "thinking", "Smileys"},
        {"\xF0\x9F\x98\xA2", "crying face", "cry", "Smileys"},
        {"\xF0\x9F\x98\xA1", "pouting face", "rage", "Smileys"},
        {"\xF0\x9F\xA5\xB3", "partying face", "party", "Smileys"},
        {"\xF0\x9F\x98\xB4", "sleeping face", "sleepy", "Smileys"},
        {"\xF0\x9F\xA4\xAF", "exploding head", "mind_blown", "Smileys"},
        // People
        {"\xF0\x9F\x91\x8D", "thumbs up", "thumbsup", "People"},
        {"\xF0\x9F\x91\x8F", "clapping hands", "clap", "People"},
        {"\xF0\x9F\x99\x8F", "folded hands", "pray", "People"},
        {"\xF0\x9F\x92\xAA", "flexed biceps", "muscle", "People"},
        {"\xF0\x9F\x91\x80", "eyes", "eyes", "People"},
        {"\xF0\x9F\x99\x8C", "raising hands", "raised_hands", "People"},
        // Animals & Nature
        {"\xF0\x9F\x90\xB6", "dog face", "dog", "Animals & Nature"},
        {"\xF0\x9F\x90\xB1", "cat face", "cat", "Animals & Nature"},
        {"\xF0\x9F\xA6\x8A", "fox", "fox", "Animals & Nature"},
        {"\xF0\x9F\x90\xBC", "panda", "panda", "Animals & Nature"},
        {"\xF0\x9F\xA6\x81", "lion", "lion", "Animals & Nature"},
        {"\xF0\x9F\x90\xB8", "frog", "frog", "Animals & Nature"},
        // Food & Drink
        {"\xF0\x9F\x8D\x95", "pizza", "pizza", "Food & Drink"},
        {"\xF0\x9F\x8D\x94", "hamburger", "burger", "Food & Drink"},
        {"\xE2\x98\x95", "hot beverage", "coffee", "Food & Drink"},
        {"\xF0\x9F\x8D\xBA", "beer mug", "beer", "Food & Drink"},
        {"\xF0\x9F\x8E\x82", "birthday cake", "cake", "Food & Drink"},
        {"\xF0\x9F\x8D\x8E", "red apple", "apple", "Food & Drink"},
        // Activities
        {"\xE2\x9A\xBD", "soccer ball", "soccer", "Activities"},
        {"\xF0\x9F\x8F\x80", "basketball", "basketball", "Activities"},
        {"\xF0\x9F\x8E\xB2", "game die", "dice", "Activities"},
        {"\xF0\x9F\x8E\xAF", "direct hit", "dart", "Activities"},
        {"\xF0\x9F\x8E\x89", "party popper", "tada", "Activities"},
        {"\xF0\x9F\x8E\xAE", "video game", "game", "Activities"},
        // Objects
        {"\xE2\x9D\xA4\xEF\xB8\x8F", "red heart", "heart", "Objects"},
        {"\xF0\x9F\x92\xA1", "light bulb", "bulb", "Objects"},
        {"\xF0\x9F\x94\xA5", "fire", "fire", "Objects"},
        {"\xE2\xAD\x90", "star", "star", "Objects"},
        {"\xF0\x9F\x92\xAF", "hundred points", "100", "Objects"},
        {"\xF0\x9F\x8E\x81", "wrapped gift", "gift", "Objects"},
        // Symbols
        {"\xE2\x9C\x85", "check mark button", "white_check_mark", "Symbols"},
        {"\xE2\x9D\x8C", "cross mark", "x", "Symbols"},
        {"\xE2\x9A\xA0\xEF\xB8\x8F", "warning", "warning", "Symbols"},
    };
    return table;
}

const char *emojiCategoryName(int index) {
    static const char *names[] = {"Smileys",   "People",   "Animals & Nature",
                                  "Food & Drink", "Activities", "Objects",
                                  "Symbols"};
    if (index < 0 || index > 6) return nullptr;
    return names[index];
}

// ---------------------------------------------------------------- picker
void noteRecentEmoji(PickerState &state, const std::string &emoji) {
    if (emoji.empty()) return;
    auto &recent = state.recentEmoji;
    recent.erase(std::remove(recent.begin(), recent.end(), emoji), recent.end());
    recent.insert(recent.begin(), emoji);
    if (recent.size() > PickerState::kMaxRecent) recent.resize(PickerState::kMaxRecent);
}

std::vector<EmojiEntry> filterEmoji(const PickerState &state,
                                    const std::string &query) {
    std::vector<EmojiEntry> out;
    if (query.empty()) {
        // Recent first, then the whole table (dedupe the recents).
        for (const std::string &e : state.recentEmoji) {
            EmojiEntry entry;
            entry.emoji = e;
            entry.category = "Recent";
            for (const EmojiEntry &t : emojiTable()) {
                if (t.emoji == e) {
                    entry.name = t.name;
                    entry.shortcode = t.shortcode;
                    entry.category = t.category;
                    break;
                }
            }
            out.push_back(entry);
        }
        for (const EmojiEntry &t : emojiTable()) {
            bool dup = false;
            for (const EmojiEntry &o : out)
                if (o.emoji == t.emoji) dup = true;
            if (!dup) out.push_back(t);
        }
        return out;
    }
    // Ranked: shortcode prefix, then name prefix, then substring.
    struct Scored {
        EmojiEntry e;
        int score;
    };
    std::vector<Scored> scored;
    for (const EmojiEntry &t : emojiTable()) {
        int s = std::max(matchScore(t.shortcode, query), matchScore(t.name, query));
        // Shortcode prefix outranks a name prefix.
        if (startsWithFolded(t.shortcode, query)) s = 120;
        if (s > 0) scored.push_back({t, s});
    }
    std::stable_sort(scored.begin(), scored.end(),
                     [](const Scored &a, const Scored &b) { return a.score > b.score; });
    for (const Scored &s : scored) out.push_back(s.e);
    return out;
}

std::vector<data::StickerSet> filterStickerSets(
    const data::Session &session, const std::vector<int64_t> &setIds,
    const std::string &query) {
    std::vector<data::StickerSet> out;
    for (int64_t id : setIds) {
        const data::StickerSet *set = session.stickerSet(id);
        if (!set) continue;
        if (!query.empty() && !containsFolded(set->title, query) &&
            !containsFolded(set->name, query))
            continue;
        out.push_back(*set);
    }
    return out;
}

std::vector<data::StickerSet> filterMaskStickerSets(
    const data::Session &session, const std::vector<int64_t> &setIds,
    const std::string &query) {
    std::vector<data::StickerSet> out;
    for (const data::StickerSet &set : filterStickerSets(session, setIds, query)) {
        if (set.stickerType == "stickerTypeMask") out.push_back(set);
    }
    return out;
}

namespace {

// Boxes-A: one sticker set as a header row plus its per-sticker cells.
// A cell hands the caller the individual sticker (file id + emoji),
// not just the set. Cells are capped at kMaxCellsPerSet with a "+N
// more" note so a large pack does not flood the dialog. When a set
// arrived without per-sticker data (empty `stickers` — e.g. from
// getInstalledStickerSets, which returns headers only), the old
// set-level "Choose" button is kept as the fallback.
constexpr size_t kMaxCellsPerSet = 24;

void drawStickerSetRow(cui_ctx *ui, const data::StickerSet &set,
                       PickerChoice &choice) {
    std::string label = set.title.empty() ? set.name : set.title;
    label += " (" + std::to_string(set.count) + ")";
    cui_box row{};
    row.dir = CUI_ROW;
    row.gap = 8;
    row.width = CUI_FILL;
    row.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &row);
    cui_text_opts to{};
    to.font = CUI_FONT_BODY;
    cui_text_ex(ui, label.c_str(), &to);
    cui_spacer(ui);
    if (set.stickers.empty()) {
        cui_button_opts bo{};
        if (cui_button_ex(ui, "Choose", &bo)) {
            choice.chosen = true;
            choice.isSticker = true;
            choice.stickerSetId = set.id;
            choice.stickerSetName = label;
        }
    }
    cui_box_end(ui);
    if (set.stickers.empty()) return;
    cui_box cells{};
    cells.dir = CUI_ROW;
    cells.gap = 4;
    cells.wrap = true;
    cells.width = CUI_FILL;
    cui_row_begin(ui, &cells);
    size_t shown = 0;
    for (const data::StickerSet::Cell &cell : set.stickers) {
        if (shown >= kMaxCellsPerSet) break;
        // The cell label is the sticker's file id as text: the emoji
        // glyph would be the natural label, but colour emoji renders
        // blank in the CUI font (same wart as the call fingerprint
        // row), so an emoji-only button would be an invisible cell.
        // The emoji stays in the tooltip and in the sent sticker's
        // emoji field; a sticker with no emoji shows the same id.
        std::string glyph = "#" + std::to_string(cell.fileId);
        cui_button_opts bo{};
        bo.variant = CUI_BUTTON_GHOST;
        std::string tip = "Sticker " + std::to_string(cell.fileId);
        if (!cell.emoji.empty()) tip += " " + cell.emoji;
        bo.tooltip = tip.c_str();
        if (cui_button_ex(ui, glyph.c_str(), &bo)) {
            choice.chosen = true;
            choice.isSticker = true;
            choice.stickerSetId = set.id;
            choice.stickerSetName = label;
            choice.stickerFileId = cell.fileId;
            choice.stickerEmoji = cell.emoji;
            break;
        }
        shown++;
    }
    cui_box_end(ui);
    if (set.stickers.size() > kMaxCellsPerSet) {
        cui_muted(ui, ("+" +
                       std::to_string(set.stickers.size() -
                                      kMaxCellsPerSet) +
                       " more in this set")
                          .c_str());
    }
}

}  // namespace

PickerChoice drawEmojiPicker(cui_ctx *ui, data::Session &session,
                             PickerState &state,
                             const std::vector<int64_t> &setIds,
                             const GifTabInput *gif) {
    PickerChoice choice;
    if (!ui || !state.open) return choice;
    bool open = state.open;
    cui_dialog_opts do_{};
    do_.width = 420;
    if (!cui_dialog_begin(ui, "Emoji & Stickers", &open, &do_)) {
        state.open = false;
        return choice;
    }
    state.open = open;

    const char *tabs[] = {"Emoji", "Stickers", "GIFs", "Masks"};
    int tabIndex = (int)state.tab;
    cui_segmented_opts so{};
    if (cui_segmented_ex(ui, "picker-tabs", tabs, 4, &tabIndex, &so))
        state.tab = (PickerTab)tabIndex;
    cui_gap(ui, 8);
    cui_search_ex(ui, "picker-search", state.search, sizeof state.search, nullptr);

    std::string query = state.search;
    cui_scroll_opts sc{};
    sc.id = "picker-scroll";
    sc.width = CUI_FILL;
    sc.height = CUI_PX(320);
    cui_scroll_begin(ui, &sc);
    if (state.tab == PickerTab::Emoji) {
        std::vector<EmojiEntry> matches = filterEmoji(state, query);
        if (matches.empty()) {
            cui_muted(ui, "No emoji found");
        } else {
            cui_box row{};
            row.dir = CUI_ROW;
            row.gap = 4;
            row.wrap = true;
            row.width = CUI_FILL;
            cui_row_begin(ui, &row);
            for (const EmojiEntry &e : matches) {
                cui_button_opts bo{};
                bo.variant = CUI_BUTTON_GHOST;
                bo.tooltip = e.name.empty() ? e.shortcode.c_str() : e.name.c_str();
                if (cui_button_ex(ui, e.emoji.c_str(), &bo)) {
                    choice.chosen = true;
                    choice.isSticker = false;
                    choice.emoji = e.emoji;
                    noteRecentEmoji(state, e.emoji);
                    break;
                }
            }
            cui_box_end(ui);
        }
    } else if (state.tab == PickerTab::Stickers) {
        std::vector<data::StickerSet> sets = filterStickerSets(session, setIds, query);
        if (sets.empty()) {
            cui_muted(ui, query.empty() ? "No sticker sets yet"
                                        : "No sticker sets match");
        } else {
            // Boxes-A: each set renders its per-sticker cells; a cell
            // click hands the caller the sticker (file id), not the set.
            for (const data::StickerSet &set : sets) {
                drawStickerSetRow(ui, set, choice);
                if (choice.chosen) break;
            }
        }
    } else if (state.tab == PickerTab::Gifs) {
        // GIFs tab (chat_helpers.md §2.4: grid of GIFs from inline-bot
        // results plus the user's saved GIFs). Boxes-A: saved GIFs
        // (getSavedAnimations, via the caller's GifTabInput) render
        // first while the search is empty; inline results follow.
        // A row click sends the result.
        bool showSaved = query.empty() && gif &&
                         ((gif->saved && !gif->saved->empty()) ||
                          gif->savedLoading);
        bool showResults = gif && gif->results && !gif->results->empty();
        if (gif && gif->loading && !showSaved && !showResults) {
            cui_muted(ui, "Searching GIFs…");
        } else if (!showSaved && !showResults) {
            cui_muted(ui, query.empty()
                              ? "Type to search GIFs"
                              : "No GIFs found");
        } else {
            if (showSaved) {
                if (gif->savedLoading && (!gif->saved || gif->saved->empty())) {
                    cui_muted(ui, "Loading saved GIFs…");
                } else {
                    cui_text_opts hto{};
                    hto.font = CUI_FONT_BODY;
                    cui_text_ex(ui, "Saved GIFs", &hto);
                    for (const data::SavedAnimation &a : *gif->saved) {
                        cui_box row{};
                        row.dir = CUI_ROW;
                        row.gap = 8;
                        row.width = CUI_FILL;
                        row.align = CUI_ALIGN_CENTER;
                        cui_row_begin(ui, &row);
                        std::string label = a.fileName.empty() ? "GIF" : a.fileName;
                        if (a.duration > 0)
                            label += " (" + std::to_string(a.duration) + "s)";
                        cui_text_opts to{};
                        to.font = CUI_FONT_BODY;
                        cui_text_ex(ui, label.c_str(), &to);
                        cui_spacer(ui);
                        cui_button_opts bo{};
                        if (cui_button_ex(ui, "Send", &bo)) {
                            choice.chosen = true;
                            choice.isSavedGif = true;
                            choice.savedGifFileId = a.fileId;
                        }
                        cui_box_end(ui);
                        if (choice.chosen) break;
                    }
                }
            }
            if (!choice.chosen && showResults) {
                for (const inline_bots::InlineResult &r : *gif->results) {
                    if (!r.valid) continue;
                    cui_box row{};
                    row.dir = CUI_ROW;
                    row.gap = 8;
                    row.width = CUI_FILL;
                    row.align = CUI_ALIGN_CENTER;
                    cui_row_begin(ui, &row);
                    std::string label = r.title.empty() ? "GIF" : r.title;
                    if (!r.description.empty()) label += " — " + r.description;
                    cui_text_opts to{};
                    to.font = CUI_FONT_BODY;
                    cui_text_ex(ui, label.c_str(), &to);
                    cui_spacer(ui);
                    cui_button_opts bo{};
                    if (cui_button_ex(ui, "Send", &bo)) {
                        choice.chosen = true;
                        choice.isGif = true;
                        choice.gifResultId = r.id;
                    }
                    cui_box_end(ui);
                    if (choice.chosen) break;
                }
            }
        }
    } else {  // Masks tab: mask sticker sets only.
        std::vector<data::StickerSet> sets =
            filterMaskStickerSets(session, setIds, query);
        if (sets.empty()) {
            cui_muted(ui, query.empty() ? "No mask sets yet"
                                        : "No mask sets match");
        } else {
            // Boxes-A: same per-sticker cells as the Stickers tab.
            for (const data::StickerSet &set : sets) {
                drawStickerSetRow(ui, set, choice);
                if (choice.chosen) break;
            }
        }
    }
    cui_scroll_end(ui);
    cui_dialog_end(ui);
    if (!state.open) choice = PickerChoice{};  // closed without choosing
    return choice;
}

// ---------------------------------------------------------------- autocomplete
AutocompleteResult suggest(const std::string &text, size_t cursor,
                           const std::vector<data::Peer> &peers,
                           const std::vector<std::string> &hashtags,
                           const std::vector<BotCommand> &commands) {
    AutocompleteResult result;
    if (cursor > text.size()) cursor = text.size();
    if (cursor == 0) return result;
    // Start of the current word: scan back to whitespace / start.
    size_t wordStart = cursor;
    while (wordStart > 0) {
        char c = text[wordStart - 1];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') break;
        wordStart--;
    }
    if (wordStart >= cursor) return result;
    std::string word = text.substr(wordStart, cursor - wordStart);
    char trigger = word[0];
    if (trigger != '@' && trigger != '#' && trigger != '/' && trigger != ':')
        return result;
    // A ':' trigger needs at least one query char (a lone ':' is usually
    // a smiley or a time separator, not a shortcode).
    if (trigger == ':' && word.size() < 2) return result;
    result.query = word.substr(1);
    result.replaceStart = wordStart;
    result.replaceEnd = cursor;

    std::vector<AutocompleteCandidate> cands;
    if (trigger == '@') {
        result.kind = TriggerKind::Mention;
        for (const data::Peer &p : peers) {
            int score = 0;
            if (!p.username.empty())
                score = std::max(score, matchScore(p.username, result.query));
            score = std::max(score, matchScore(p.name, result.query));
            // Username prefix outranks a name prefix (tdesktop lists
            // exact-username matches first).
            if (!p.username.empty() && startsWithFolded(p.username, result.query))
                score = 120;
            if (score == 0) continue;
            AutocompleteCandidate c;
            c.display = p.name;
            if (!p.username.empty()) c.display += " @" + p.username;
            c.insertText = "@" + (p.username.empty() ? p.name : p.username);
            c.peerId = p.id;
            c.score = score;
            cands.push_back(c);
        }
    } else if (trigger == '#') {
        result.kind = TriggerKind::Hashtag;
        for (const std::string &raw : hashtags) {
            std::string tag = raw;
            if (!tag.empty() && tag[0] == '#') tag = tag.substr(1);
            int score = matchScore(tag, result.query);
            if (score == 0) continue;
            AutocompleteCandidate c;
            c.display = "#" + tag;
            c.insertText = "#" + tag;
            c.score = score;
            cands.push_back(c);
        }
    } else if (trigger == '/') {
        result.kind = TriggerKind::BotCommand;
        for (const BotCommand &cmd : commands) {
            int score = matchScore(cmd.command, result.query);
            score = std::max(score, matchScore(cmd.description, result.query) / 2);
            if (startsWithFolded(cmd.command, result.query)) score = 120;
            if (score == 0) continue;
            AutocompleteCandidate c;
            c.display = "/" + cmd.command;
            if (!cmd.description.empty()) c.display += " — " + cmd.description;
            c.insertText = "/" + cmd.command;
            c.peerId = cmd.botId;
            c.score = score;
            cands.push_back(c);
        }
    } else {  // ':'
        result.kind = TriggerKind::EmojiShortcode;
        for (const EmojiEntry &e : emojiTable()) {
            int score = std::max(matchScore(e.shortcode, result.query),
                                 matchScore(e.name, result.query));
            if (fold(e.shortcode) == fold(result.query)) score = 150;
            else if (startsWithFolded(e.shortcode, result.query)) score = 120;
            if (score == 0) continue;
            AutocompleteCandidate c;
            c.display = ":" + e.shortcode + ": " + e.emoji + " " + e.name;
            c.insertText = e.emoji;
            c.score = score;
            cands.push_back(c);
        }
    }
    std::stable_sort(cands.begin(), cands.end(),
                     [](const AutocompleteCandidate &a, const AutocompleteCandidate &b) {
                         return a.score > b.score;
                     });
    if (cands.size() > 8) cands.resize(8);
    result.matches = std::move(cands);
    return result;
}

std::string wrapCommandInChat(const std::string &command,
                              const std::string &botUsername, bool isGroup) {
    std::string cmd = command;
    if (cmd.empty()) return cmd;
    if (cmd[0] != '/') cmd = "/" + cmd;
    if (!isGroup || botUsername.empty()) return cmd;
    if (cmd.find('@') != std::string::npos) return cmd;
    return cmd + "@" + botUsername;
}

std::vector<AutocompleteCandidate> suggestEmojiForWord(const std::string &word) {
    std::vector<AutocompleteCandidate> out;
    if (word.empty()) return out;
    struct Scored {
        AutocompleteCandidate c;
        int score;
    };
    std::vector<Scored> scored;
    for (const EmojiEntry &e : emojiTable()) {
        int score = std::max(matchScore(e.shortcode, word), matchScore(e.name, word));
        // An exact shortcode match outranks a prefix match ("heart" is
        // ❤️, not the first heart-eyes entry in table order).
        if (fold(e.shortcode) == fold(word)) score = 150;
        else if (fold(e.name) == fold(word)) score = 140;
        else if (startsWithFolded(e.shortcode, word) || startsWithFolded(e.name, word))
            score = 120;
        if (score == 0) continue;
        AutocompleteCandidate c;
        c.display = e.emoji + " " + e.name;
        c.insertText = e.emoji;
        c.score = score;
        scored.push_back({c, score});
    }
    std::stable_sort(scored.begin(), scored.end(),
                     [](const Scored &a, const Scored &b) { return a.score > b.score; });
    for (const Scored &s : scored) {
        out.push_back(s.c);
        if (out.size() >= 8) break;
    }
    return out;
}

// ---------------------------------------------------------------- bot keyboards
InlineKeyboard parseReplyMarkup(const std::string &replyMarkupJson) {
    InlineKeyboard kb;
    if (replyMarkupJson.empty()) return kb;
    Json parsed;
    if (!jsonParse(replyMarkupJson, parsed) || !parsed.isObject()) return kb;
    std::string type = parsed.tdType();
    const Json *rows = parsed.find("rows");
    if (!rows || !rows->isArray()) return kb;
    kb.forceReply = jsonBool(parsed, "force_reply", false);
    if (type == "replyMarkupInlineKeyboard") {
        for (const Json &row : rows->arr) {
            if (!row.isArray()) continue;
            std::vector<InlineButton> outRow;
            for (const Json &btn : row.arr) {
                if (!btn.isObject()) continue;
                InlineButton b;
                b.text = jsonStr(btn, "text");
                const Json *t = btn.find("type");
                std::string rawType = t ? t->tdType() : "";
                b.type = stripTypePrefix(rawType, "inlineKeyboardButtonType");
                // The payload lives INSIDE the type object (td_api.tl:4557-
                // 4594), not on the button: callback data, switchInline
                // query, copyText text, url, user_id are all type fields.
                if (b.type == "callback" || b.type == "callbackWithPassword")
                    b.data = t ? jsonStr(*t, "data") : "";
                else if (b.type == "switchInline")
                    b.data = t ? jsonStr(*t, "query") : "";
                else if (b.type == "copyText")
                    b.data = t ? jsonStr(*t, "text") : "";
                else if (b.type == "url" || b.type == "webApp" || b.type == "loginUrl")
                    b.url = t ? jsonStr(*t, "url") : "";
                else if (b.type == "user")
                    b.userId = t ? jsonInt(*t, "user_id") : 0;
                b.disabled = (b.type == "disabled");
                outRow.push_back(b);
            }
            kb.rows.push_back(std::move(outRow));
        }
    } else if (type == "replyMarkupShowKeyboard") {
        for (const Json &row : rows->arr) {
            if (!row.isArray()) continue;
            std::vector<InlineButton> outRow;
            for (const Json &btn : row.arr) {
                if (!btn.isObject()) continue;
                InlineButton b;
                b.text = jsonStr(btn, "text");
                const Json *t = btn.find("type");
                std::string rawType = t ? t->tdType() : "";
                b.type = stripTypePrefix(rawType, "keyboardButtonType");
                // As with inline buttons, the webApp url lives in the
                // type object (td_api.tl:4542).
                if (b.type == "webApp") b.url = t ? jsonStr(*t, "url") : "";
                outRow.push_back(b);
            }
            kb.rows.push_back(std::move(outRow));
        }
    }
    // replyMarkupRemoveKeyboard / replyMarkupForceReply: rows are absent
    // (or empty) — nothing to render.
    return kb;
}

std::string replyMarkupKind(const std::string &replyMarkupJson) {
    if (replyMarkupJson.empty()) return "";
    Json parsed;
    if (!jsonParse(replyMarkupJson, parsed) || !parsed.isObject()) return "";
    std::string type = parsed.tdType();
    if (type == "replyMarkupInlineKeyboard") return "inline";
    if (type == "replyMarkupShowKeyboard") return "keyboard";
    if (type == "replyMarkupRemoveKeyboard") return "remove";
    if (type == "replyMarkupForceReply") return "force_reply";
    return "";
}

namespace {

KeyboardAction drawKeyboardRows(cui_ctx *ui, const InlineKeyboard &kb,
                                bool connected) {
    KeyboardAction action;
    if (kb.rows.empty()) return action;
    cui_box col{};
    col.dir = CUI_COLUMN;
    col.gap = 6;
    col.width = CUI_FILL;
    cui_column_begin(ui, &col);
    if (!connected)
        cui_muted(ui, "Bot buttons need a connection");
    for (size_t r = 0; r < kb.rows.size(); r++) {
        cui_box row{};
        row.dir = CUI_ROW;
        row.gap = 6;
        row.width = CUI_FILL;
        cui_row_begin(ui, &row);
        for (size_t c = 0; c < kb.rows[r].size(); c++) {
            const InlineButton &b = kb.rows[r][c];
            cui_button_opts bo{};
            bo.variant = CUI_BUTTON_OUTLINE;
            bo.disabled = !connected || b.disabled;
            std::string label = b.text.empty() ? "(button)" : b.text;
            if (cui_button_ex(ui, label.c_str(), &bo)) {
                if (connected && !b.disabled) {
                    action.pressed = true;
                    action.row = (int)r;
                    action.col = (int)c;
                    action.button = b;
                }
            }
        }
        cui_box_end(ui);
    }
    cui_box_end(ui);
    return action;
}

}  // namespace

KeyboardAction drawInlineKeyboard(cui_ctx *ui, const data::Message &msg,
                                  bool connected) {
    KeyboardAction action;
    if (!ui || msg.replyMarkupJson.empty()) return action;
    if (replyMarkupKind(msg.replyMarkupJson) != "inline") return action;
    InlineKeyboard kb = parseReplyMarkup(msg.replyMarkupJson);
    return drawKeyboardRows(ui, kb, connected);
}

KeyboardAction drawReplyKeyboard(cui_ctx *ui, const data::Message &msg,
                                 bool connected) {
    KeyboardAction action;
    if (!ui || msg.replyMarkupJson.empty()) return action;
    if (replyMarkupKind(msg.replyMarkupJson) != "keyboard") return action;
    InlineKeyboard kb = parseReplyMarkup(msg.replyMarkupJson);
    return drawKeyboardRows(ui, kb, connected);
}

}  // namespace telim::chathelpers
