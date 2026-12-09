// Telim — iv/ Instant View reader implementation.
// Fresh code; behaviour reference only (see iv.h).

#include "ui/iv.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <sstream>

namespace telim::iv {

namespace {

using telim::Json;

std::string lowerAscii(std::string s) {
    for (char &c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

// Host part of a URL (after "://" up to the next '/'), lower-cased.
std::string urlHost(const std::string &url) {
    size_t scheme = url.find("://");
    size_t start = scheme == std::string::npos ? 0 : scheme + 3;
    size_t end = url.find('/', start);
    std::string host = url.substr(
        start, end == std::string::npos ? std::string::npos : end - start);
    return lowerAscii(host);
}

std::string urlPath(const std::string &url) {
    size_t scheme = url.find("://");
    size_t start = scheme == std::string::npos ? 0 : scheme + 3;
    size_t slash = url.find('/', start);
    if (slash == std::string::npos) return "/";
    size_t end = url.find_first_of("?#", slash);
    return url.substr(slash, end == std::string::npos ? std::string::npos
                                                      : end - slash);
}

std::string fStr(const Json &o, const char *key) {
    const Json *v = o.find(key);
    return v ? v->asString() : std::string();
}

int64_t fInt(const Json &o, const char *key) {
    const Json *v = o.find(key);
    return v ? v->asInt() : 0;
}

bool fBool(const Json &o, const char *key, bool fallback = false) {
    const Json *v = o.find(key);
    return v ? v->asBool(fallback) : fallback;
}

// RichText -> spans. `style` accumulates the flags of the enclosing
// constructors; links are taken from the innermost link constructor.
void appendRichText(const Json &rt, std::vector<RichSpan> &out,
                    const RichSpan &style) {
    std::string type = rt.tdType();
    if (type == "richTextPlain") {
        RichSpan s = style;
        s.text = fStr(rt, "text");
        if (!s.text.empty()) out.push_back(std::move(s));
        return;
    }
    if (type == "richTexts") {
        const Json *texts = rt.find("texts");
        if (texts && texts->isArray())
            for (const Json &t : texts->arr) appendRichText(t, out, style);
        return;
    }
    // All other constructors wrap a single child RichText in "text".
    const Json *child = rt.find("text");
    RichSpan next = style;
    if (type == "richTextBold") next.bold = true;
    else if (type == "richTextItalic") next.italic = true;
    else if (type == "richTextUnderline") next.underline = true;
    else if (type == "richTextStrikethrough") next.strike = true;
    else if (type == "richTextSpoiler") next.spoiler = true;
    else if (type == "richTextFixed") next.code = true;
    else if (type == "richTextMarked") next.marked = true;
    else if (type == "richTextSubscript" || type == "richTextSuperscript")
        next.code = true;  // no sub/superscript glyph in CUI text; keep visible
    else if (type == "richTextUrl") next.link = fStr(rt, "url");
    else if (type == "richTextEmailAddress")
        next.link = "mailto:" + fStr(rt, "email_address");
    else if (type == "richTextPhoneNumber")
        next.link = "tel:" + fStr(rt, "phone_number");
    else if (type == "richTextMention")
        next.link = "https://t.me/" + fStr(rt, "username");
    else if (type == "richTextMentionName")
        next.link = "tg://user?id=" + std::to_string(fInt(rt, "user_id"));
    else if (type == "richTextHashtag")
        next.link = fStr(rt, "hashtag");
    else if (type == "richTextCashtag")
        next.link = fStr(rt, "cashtag");
    else if (type == "richTextBotCommand")
        next.link = fStr(rt, "bot_command");
    else if (type == "richTextAnchorLink")
        next.link = fStr(rt, "url");
    else if (type == "richTextReferenceLink")
        next.link = fStr(rt, "url");
    else if (type == "richTextDateTime") {
        // The child text is the formatted date; render it as-is.
    } else if (type == "richTextCustomEmoji" ||
               type == "richTextMathematicalExpression") {
        // No custom-emoji / TeX rendering in the CUI reader: keep the
        // child text so the content is not silently dropped.
    } else if (type == "richTextAnchor" || type == "richTextReference") {
        // Anchor/reference markers carry no visible text.
        return;
    }
    if (child) appendRichText(*child, out, next);
}

void note(cui_ctx *ui, const char *text) { cui_muted(ui, text); }

bool actionRow(cui_ctx *ui, const char *label, bool primary) {
    cui_button_opts o{};
    o.full_width = true;
    o.variant = primary ? CUI_BUTTON_PRIMARY : CUI_BUTTON_DEFAULT;
    return cui_button_ex(ui, label, &o);
}

void drawText(cui_ctx *ui, const std::string &text) {
    if (!text.empty()) cui_text_ex(ui, text.c_str(), nullptr);
}

// Render one block's spans as readable text: bold/italic/code are
// marked with lightweight markers (CUI text has no inline styles).
// Markers are only a rendering aid; the plain text is untouched.
std::string spansToDisplay(const std::vector<RichSpan> &spans) {
    std::string out;
    for (const RichSpan &s : spans) {
        if (s.code) out += '`';
        if (s.bold) out += '*';
        out += s.text;
        if (s.bold) out += '*';
        if (s.code) out += '`';
        if (!s.link.empty()) out += " [" + s.link + "]";
    }
    return out;
}

void drawBlock(cui_ctx *ui, IvState &state, IvBlock &b, int depth);

void drawChildren(cui_ctx *ui, IvState &state,
                  std::vector<IvBlock> &children, int depth) {
    for (IvBlock &c : children) drawBlock(ui, state, c, depth);
}

void drawBlock(cui_ctx *ui, IvState &state, IvBlock &b, int depth) {
    std::string indent(depth * 2, ' ');
    switch (b.kind) {
        case BlockKind::Title:
            cui_heading(ui, b.text.c_str(), 1);
            break;
        case BlockKind::Subtitle:
            cui_heading(ui, b.text.c_str(), 3);
            break;
        case BlockKind::Kicker:
            cui_secondary(ui, b.text.c_str());
            break;
        case BlockKind::AuthorDate: {
            std::string line = b.author;
            if (b.date != 0) {
                char buf[32];
                std::time_t t = (std::time_t)b.date;
                std::tm tmv{};
                localtime_r(&t, &tmv);
                std::strftime(buf, sizeof(buf), "%Y-%m-%d", &tmv);
                if (!line.empty()) line += " • ";
                line += buf;
            }
            cui_secondary(ui, line.c_str());
            break;
        }
        case BlockKind::Heading:
            cui_heading(ui, b.text.c_str(),
                        std::max(1, std::min(4, b.level)));
            break;
        case BlockKind::Paragraph:
        case BlockKind::Footer:
        case BlockKind::Thinking:
            drawText(ui, indent + spansToDisplay(b.spans.empty()
                                                      ? std::vector<RichSpan>{{b.text}}
                                                      : b.spans));
            break;
        case BlockKind::Preformatted: {
            std::string head = b.language.empty()
                                   ? "Code"
                                   : "Code (" + b.language + ")";
            cui_label(ui, head.c_str());
            drawText(ui, indent + b.text);
            break;
        }
        case BlockKind::Divider:
            cui_separator(ui);
            break;
        case BlockKind::Anchor:
            break;  // invisible fragment target
        case BlockKind::List: {
            int n = 1;
            for (const IvListItem &item : b.items) {
                std::string marker;
                if (item.hasCheckbox)
                    marker = item.checked ? "[x] " : "[ ] ";
                else if (!item.type.empty() || item.value != 0)
                    marker = std::to_string(item.value != 0 ? item.value
                                                             : n) +
                             ". ";
                else
                    marker = "• ";
                n++;
                for (size_t i = 0; i < item.blocks.size(); i++) {
                    IvBlock sub = item.blocks[i];
                    if (i == 0 && sub.kind == BlockKind::Paragraph)
                        sub.text = indent + marker + sub.text;
                    drawBlock(ui, state, sub, depth);
                }
            }
            break;
        }
        case BlockKind::BlockQuote:
            drawText(ui, indent + "“ " + b.text);
            drawChildren(ui, state, b.children, depth + 1);
            if (!b.credit.empty())
                cui_secondary(ui, (indent + "— " + b.credit).c_str());
            break;
        case BlockKind::PullQuote:
            cui_heading(ui, ("“ " + b.text + "”").c_str(), 3);
            if (!b.credit.empty())
                cui_secondary(ui, (indent + "— " + b.credit).c_str());
            break;
        case BlockKind::Photo:
        case BlockKind::Video:
        case BlockKind::Audio:
        case BlockKind::Document:
        case BlockKind::VoiceNote:
        case BlockKind::Animation: {
            const char *label = b.kind == BlockKind::Photo
                                    ? "Photo"
                                    : b.kind == BlockKind::Video
                                          ? "Video"
                                          : b.kind == BlockKind::Audio
                                                ? "Audio"
                                                : b.kind == BlockKind::Document
                                                      ? "File"
                                                      : b.kind == BlockKind::VoiceNote
                                                            ? "Voice message"
                                                            : "Animation";
            std::string line = std::string("[") + label + "]";
            if (b.spoiler) line += " (spoiler)";
            if (b.kind == BlockKind::Video) {
                if (b.autoplay) line += " autoplay";
                if (b.looped) line += " loop";
            }
            if (!b.url.empty()) line += " " + b.url;
            cui_secondary(ui, line.c_str());
            if (!b.caption.empty())
                note(ui, b.caption.c_str());
            break;
        }
        case BlockKind::Cover:
            drawChildren(ui, state, b.children, depth);
            break;
        case BlockKind::Embed: {
            std::string line = "[Embed — Click to View]";
            if (!b.url.empty()) line += " " + b.url;
            if (actionRow(ui, line.c_str(), false))
                note(ui, "Embeds open externally — no webview in Telim.");
            if (!b.caption.empty()) note(ui, b.caption.c_str());
            break;
        }
        case BlockKind::EmbedPost: {
            std::string line = b.author.empty() ? "Quoted post"
                                                : "Post by " + b.author;
            cui_label(ui, line.c_str());
            drawChildren(ui, state, b.children, depth + 1);
            if (!b.caption.empty()) note(ui, b.caption.c_str());
            break;
        }
        case BlockKind::Collage:
        case BlockKind::Slideshow: {
            cui_label(ui, b.kind == BlockKind::Collage ? "Media group"
                                                       : "Slideshow");
            drawChildren(ui, state, b.children, depth + 1);
            if (!b.caption.empty()) note(ui, b.caption.c_str());
            break;
        }
        case BlockKind::ChatLink: {
            std::string line = "Channel: " + b.text;
            if (!b.name.empty()) line += " (@" + b.name + ")";
            cui_label(ui, line.c_str());
            if (actionRow(ui, "Join channel", true))
                note(ui, "Join is wired by the parent via the chat "
                         "open flow; the reader only shows the block.");
            break;
        }
        case BlockKind::Table: {
            for (const auto &row : b.cells) {
                std::string line;
                for (size_t i = 0; i < row.size(); i++) {
                    if (i) line += " | ";
                    line += row[i].text;
                }
                drawText(ui, indent + line);
            }
            if (!b.caption.empty()) note(ui, b.caption.c_str());
            break;
        }
        case BlockKind::Details: {
            std::string label = (b.isOpen ? "▾ " : "▸ ") + b.text;
            // Collapsible toggle (iv.md §3.3: announces Expanded /
            // Collapsed). The button flips the block's own state.
            if (actionRow(ui, label.c_str(), false)) b.isOpen = !b.isOpen;
            if (b.isOpen) drawChildren(ui, state, b.children, depth + 1);
            break;
        }
        case BlockKind::RelatedArticles: {
            cui_label(ui, b.text.empty() ? "Related articles"
                                         : b.text.c_str());
            for (const IvRelatedArticle &a : b.related) {
                std::string line = a.title;
                if (!a.author.empty()) line += " — " + a.author;
                if (actionRow(ui, line.c_str(), false)) {
                    // Opens in the same window with history (iv.md
                    // §3.3); the parent re-runs openInstantView.
                    note(ui, ("Open in reader: " + a.url).c_str());
                }
                if (!a.description.empty()) note(ui, a.description.c_str());
            }
            break;
        }
        case BlockKind::Map: {
            char buf[128];
            std::snprintf(buf, sizeof buf, "[Map %.5f, %.5f zoom %d]",
                          b.latitude, b.longitude, b.zoom);
            cui_secondary(ui, buf);
            if (!b.caption.empty()) note(ui, b.caption.c_str());
            break;
        }
        case BlockKind::ButtonRow: {
            for (const IvButton &btn : b.buttons) {
                std::string label = btn.text;
                if (!btn.url.empty()) label += " ↗";
                if (actionRow(ui, label.c_str(), false))
                    note(ui, ("Button link: " + btn.url).c_str());
            }
            break;
        }
        case BlockKind::Math:
            cui_secondary(ui, ("[Formula: " + b.text + "]").c_str());
            break;
        case BlockKind::Unsupported:
            note(ui, "[Unsupported block — content not shown]");
            break;
    }
}

}  // namespace

// ---------------------------------------------------------------- parsing
std::vector<RichSpan> richTextSpans(const Json &richText) {
    std::vector<RichSpan> out;
    appendRichText(richText, out, RichSpan{});
    return out;
}

std::string richTextPlain(const Json &richText) {
    std::string out;
    for (const RichSpan &s : richTextSpans(richText)) out += s.text;
    return out;
}

std::string blockPlainText(const IvBlock &block) {
    std::string out = block.text;
    for (const IvBlock &c : block.children) {
        std::string sub = blockPlainText(c);
        if (!sub.empty()) {
            if (!out.empty()) out += "\n";
            out += sub;
        }
    }
    for (const IvListItem &item : block.items)
        for (const IvBlock &c : item.blocks) {
            std::string sub = blockPlainText(c);
            if (!sub.empty()) {
                if (!out.empty()) out += "\n";
                out += sub;
            }
        }
    for (const auto &row : block.cells)
        for (const IvTableCell &cell : row) {
            if (!cell.text.empty()) {
                if (!out.empty()) out += " ";
                out += cell.text;
            }
        }
    return out;
}

namespace {

std::string richField(const Json &block, const char *key) {
    const Json *v = block.find(key);
    return v ? richTextPlain(*v) : std::string();
}

std::vector<RichSpan> richSpansField(const Json &block, const char *key) {
    const Json *v = block.find(key);
    return v ? richTextSpans(*v) : std::vector<RichSpan>{};
}

// pageBlockCaption { text:RichText, credit:RichText }
void fillCaption(const Json &block, IvBlock &out) {
    const Json *cap = block.find("caption");
    if (!cap) return;
    out.caption = richField(*cap, "text");
    out.credit = richField(*cap, "credit");
}

std::vector<IvBlock> parseBlocks(const Json &arr) {
    std::vector<IvBlock> out;
    if (!arr.isArray()) return out;
    for (const Json &b : arr.arr) out.push_back(parsePageBlock(b));
    return out;
}

}  // namespace

IvBlock parsePageBlock(const Json &pb) {
    IvBlock out;
    std::string type = pb.tdType();
    if (type == "pageBlockTitle") {
        out.kind = BlockKind::Title;
        out.spans = richSpansField(pb, "title");
        out.text = richTextPlain(*pb.find("title"));
    } else if (type == "pageBlockSubtitle") {
        out.kind = BlockKind::Subtitle;
        out.text = richField(pb, "subtitle");
        out.spans = richSpansField(pb, "subtitle");
    } else if (type == "pageBlockAuthorDate") {
        out.kind = BlockKind::AuthorDate;
        out.author = richField(pb, "author");
        out.date = fInt(pb, "publish_date");
        out.text = out.author;
    } else if (type == "pageBlockKicker") {
        out.kind = BlockKind::Kicker;
        out.text = richField(pb, "kicker");
    } else if (type == "pageBlockHeader") {
        out.kind = BlockKind::Heading;
        out.level = 2;
        out.text = richField(pb, "header");
        out.spans = richSpansField(pb, "header");
    } else if (type == "pageBlockSubheader") {
        out.kind = BlockKind::Heading;
        out.level = 3;
        out.text = richField(pb, "subheader");
        out.spans = richSpansField(pb, "subheader");
    } else if (type == "pageBlockSectionHeading") {
        out.kind = BlockKind::Heading;
        out.level = std::max(1, std::min(6, (int)fInt(pb, "size")));
        out.text = richField(pb, "text");
        out.spans = richSpansField(pb, "text");
    } else if (type == "pageBlockParagraph") {
        out.kind = BlockKind::Paragraph;
        out.text = richField(pb, "text");
        out.spans = richSpansField(pb, "text");
    } else if (type == "pageBlockPreformatted") {
        out.kind = BlockKind::Preformatted;
        out.text = richField(pb, "text");
        out.spans = richSpansField(pb, "text");
        out.language = fStr(pb, "language");
    } else if (type == "pageBlockFooter") {
        out.kind = BlockKind::Footer;
        out.text = richField(pb, "footer");
        out.spans = richSpansField(pb, "footer");
    } else if (type == "pageBlockThinking") {
        out.kind = BlockKind::Thinking;
        out.text = richField(pb, "text");
        out.spans = richSpansField(pb, "text");
    } else if (type == "pageBlockDivider") {
        out.kind = BlockKind::Divider;
    } else if (type == "pageBlockMathematicalExpression") {
        out.kind = BlockKind::Math;
        out.text = fStr(pb, "expression");
    } else if (type == "pageBlockAnchor") {
        out.kind = BlockKind::Anchor;
        out.name = fStr(pb, "name");
    } else if (type == "pageBlockList") {
        out.kind = BlockKind::List;
        const Json *items = pb.find("items");
        if (items && items->isArray()) {
            for (const Json &it : items->arr) {
                IvListItem item;
                item.hasCheckbox = fBool(it, "has_checkbox");
                item.checked = fBool(it, "is_checked");
                item.value = (int)fInt(it, "value");
                item.type = fStr(it, "type");
                const Json *blocks = it.find("blocks");
                if (blocks) item.blocks = parseBlocks(*blocks);
                out.items.push_back(std::move(item));
            }
        }
    } else if (type == "pageBlockBlockQuote" ||
               type == "pageBlockExpandableBlockQuote") {
        out.kind = BlockKind::BlockQuote;
        const Json *blocks = pb.find("blocks");
        if (blocks) out.children = parseBlocks(*blocks);
        out.text = blockPlainText(out);  // quote text = nested text
        out.credit = richField(pb, "credit");
    } else if (type == "pageBlockPullQuote") {
        out.kind = BlockKind::PullQuote;
        out.text = richField(pb, "text");
        out.spans = richSpansField(pb, "text");
        out.credit = richField(pb, "credit");
    } else if (type == "pageBlockPhoto") {
        out.kind = BlockKind::Photo;
        out.url = fStr(pb, "url");
        out.spoiler = fBool(pb, "has_spoiler");
        fillCaption(pb, out);
    } else if (type == "pageBlockVideo") {
        out.kind = BlockKind::Video;
        out.autoplay = fBool(pb, "need_autoplay");
        out.looped = fBool(pb, "is_looped");
        out.spoiler = fBool(pb, "has_spoiler");
        fillCaption(pb, out);
    } else if (type == "pageBlockAudio") {
        out.kind = BlockKind::Audio;
        fillCaption(pb, out);
    } else if (type == "pageBlockDocument") {
        out.kind = BlockKind::Document;
        fillCaption(pb, out);
    } else if (type == "pageBlockVoiceNote") {
        out.kind = BlockKind::VoiceNote;
        fillCaption(pb, out);
    } else if (type == "pageBlockAnimation") {
        out.kind = BlockKind::Animation;
        out.autoplay = fBool(pb, "need_autoplay");
        out.spoiler = fBool(pb, "has_spoiler");
        fillCaption(pb, out);
    } else if (type == "pageBlockCover") {
        out.kind = BlockKind::Cover;
        const Json *cover = pb.find("cover");
        if (cover) out.children.push_back(parsePageBlock(*cover));
    } else if (type == "pageBlockEmbedded") {
        out.kind = BlockKind::Embed;
        out.url = fStr(pb, "url");
        out.width = (int)fInt(pb, "width");
        out.height = (int)fInt(pb, "height");
        out.fullWidth = fBool(pb, "is_full_width");
        fillCaption(pb, out);
    } else if (type == "pageBlockEmbeddedPost") {
        out.kind = BlockKind::EmbedPost;
        out.url = fStr(pb, "url");
        out.author = fStr(pb, "author");
        out.date = fInt(pb, "date");
        const Json *blocks = pb.find("blocks");
        if (blocks) out.children = parseBlocks(*blocks);
        fillCaption(pb, out);
    } else if (type == "pageBlockCollage" || type == "pageBlockSlideshow") {
        out.kind = type == "pageBlockCollage" ? BlockKind::Collage
                                              : BlockKind::Slideshow;
        const Json *blocks = pb.find("blocks");
        if (blocks) out.children = parseBlocks(*blocks);
        fillCaption(pb, out);
    } else if (type == "pageBlockChatLink") {
        out.kind = BlockKind::ChatLink;
        out.text = fStr(pb, "title");
        out.name = fStr(pb, "username");
    } else if (type == "pageBlockTable") {
        out.kind = BlockKind::Table;
        out.bordered = fBool(pb, "is_bordered");
        out.striped = fBool(pb, "is_striped");
        out.compact = fBool(pb, "is_compact");
        out.caption = richField(pb, "caption");
        const Json *cells = pb.find("cells");
        if (cells && cells->isArray()) {
            for (const Json &row : cells->arr) {
                std::vector<IvTableCell> outRow;
                if (row.isArray()) {
                    for (const Json &cell : row.arr) {
                        IvTableCell c;
                        c.text = richField(cell, "text");
                        c.header = fBool(cell, "is_header");
                        c.colspan = std::max(1, (int)fInt(cell, "colspan"));
                        c.rowspan = std::max(1, (int)fInt(cell, "rowspan"));
                        const Json *al = cell.find("align");
                        c.align = al ? al->tdType() : "";
                        const Json *va = cell.find("valign");
                        c.valign = va ? va->tdType() : "";
                        outRow.push_back(std::move(c));
                    }
                }
                out.cells.push_back(std::move(outRow));
            }
        }
    } else if (type == "pageBlockDetails") {
        out.kind = BlockKind::Details;
        out.text = richField(pb, "header");
        out.isOpen = fBool(pb, "is_open");
        const Json *blocks = pb.find("blocks");
        if (blocks) out.children = parseBlocks(*blocks);
    } else if (type == "pageBlockRelatedArticles") {
        out.kind = BlockKind::RelatedArticles;
        out.text = richField(pb, "header");
        const Json *articles = pb.find("articles");
        if (articles && articles->isArray()) {
            for (const Json &a : articles->arr) {
                IvRelatedArticle ra;
                ra.url = fStr(a, "url");
                ra.title = fStr(a, "title");
                ra.description = fStr(a, "description");
                ra.author = fStr(a, "author");
                ra.date = fInt(a, "publish_date");
                out.related.push_back(std::move(ra));
            }
        }
    } else if (type == "pageBlockMap") {
        out.kind = BlockKind::Map;
        const Json *loc = pb.find("location");
        if (loc) {
            out.latitude = loc->find("latitude")
                               ? loc->find("latitude")->asDouble()
                               : 0.0;
            out.longitude = loc->find("longitude")
                                ? loc->find("longitude")->asDouble()
                                : 0.0;
        }
        out.zoom = (int)fInt(pb, "zoom");
        out.width = (int)fInt(pb, "width");
        out.height = (int)fInt(pb, "height");
        fillCaption(pb, out);
    } else if (type == "pageBlockButtonRow") {
        out.kind = BlockKind::ButtonRow;
        const Json *buttons = pb.find("buttons");
        if (buttons && buttons->isArray()) {
            for (const Json &btn : buttons->arr) {
                IvButton b;
                const Json *t = btn.find("text");
                b.text = t ? richTextPlain(*t) : std::string();
                const Json *ty = btn.find("type");
                if (ty) {
                    const Json *url = ty->find("url");
                    b.url = url ? url->asString() : std::string();
                }
                out.buttons.push_back(std::move(b));
            }
        }
    } else {
        // pageBlockUnsupported and anything unknown: keep the block
        // so the reader can show the unsupported placeholder.
        out.kind = BlockKind::Unsupported;
    }
    return out;
}

IvPage pageFromWebPageInstantView(const Json &view,
                                  const std::string &url) {
    IvPage page;
    page.url = url;
    page.loaded = true;
    page.viewCount = fInt(view, "view_count");
    page.version = (int)fInt(view, "version");
    page.isRtl = fBool(view, "is_rtl");
    page.isFull = fBool(view, "is_full");
    const Json *blocks = view.find("blocks");
    if (blocks) page.blocks = parseBlocks(*blocks);
    for (const IvBlock &b : page.blocks)
        if (b.kind == BlockKind::Title) {
            page.title = b.text;
            break;
        }
    page.sourceName = urlHost(url);
    return page;
}

IvPage pageFromRichMessage(const Json &richMessage,
                           const std::string &url) {
    IvPage page;
    page.url = url;
    page.loaded = true;
    page.isRtl = fBool(richMessage, "is_rtl");
    page.isFull = fBool(richMessage, "is_full");
    const Json *blocks = richMessage.find("blocks");
    if (blocks) page.blocks = parseBlocks(*blocks);
    for (const IvBlock &b : page.blocks)
        if (b.kind == BlockKind::Title) {
            page.title = b.text;
            break;
        }
    return page;
}

// ---------------------------------------------------------------- search
std::vector<IvSearchHit> searchInstantView(const IvPage &page,
                                           const std::string &query) {
    std::vector<IvSearchHit> hits;
    if (query.empty()) return hits;
    std::string needle = lowerAscii(query);
    for (size_t i = 0; i < page.blocks.size(); i++) {
        std::string text = lowerAscii(blockPlainText(page.blocks[i]));
        size_t pos = 0;
        while ((pos = text.find(needle, pos)) != std::string::npos) {
            hits.push_back({i, pos});
            pos += needle.size();
        }
    }
    return hits;
}

// ---------------------------------------------------------------- zoom
int clampIvZoom(int zoom) {
    return std::max(kIvZoomMin, std::min(kIvZoomMax, zoom));
}

int ivZoomStep(bool ctrl, bool alt) {
    if (alt) return 1;
    if (ctrl) return 5;
    return 10;
}

// ---------------------------------------------------------------- history
void IvHistory::push(const IvHistoryEntry &entry) {
    if (current >= 0 && current + 1 < (int)entries.size())
        entries.erase(entries.begin() + current + 1, entries.end());
    entries.push_back(entry);
    current = (int)entries.size() - 1;
}

bool IvHistory::back() {
    if (!canBack()) return false;
    current--;
    return true;
}

bool IvHistory::forward() {
    if (!canForward()) return false;
    current++;
    return true;
}

const IvHistoryEntry *IvHistory::currentEntry() const {
    if (current < 0 || current >= (int)entries.size()) return nullptr;
    return &entries[(size_t)current];
}

// ---------------------------------------------------------------- URLs
bool isIvCapableUrl(const std::string &url) {
    std::string host = urlHost(url);
    if (host == "telegra.ph" || host == "te.legra.ph" ||
        host == "graph.org")
        return true;
    if (host == "telegram.org") {
        std::string path = urlPath(url);
        return path == "/faq" || path.rfind("/faq/", 0) == 0 ||
               path == "/privacy" || path.rfind("/privacy/", 0) == 0 ||
               path == "/blog" || path.rfind("/blog/", 0) == 0;
    }
    return false;
}

bool isTonSiteUrl(const std::string &url) {
    return lowerAscii(url).rfind("tonsite://", 0) == 0;
}

std::string ivSubtitle(const IvPage &page) {
    if (!page.sourceName.empty()) return page.sourceName;
    if (!page.url.empty()) return urlHost(page.url);
    return page.title;
}

// ---------------------------------------------------------------- requests
int64_t requestInstantView(TdClient &td, const std::string &url,
                           bool onlyLocal) {
    Json r = Json::makeObj();
    r.set("@type", Json::makeStr("getWebPageInstantView"));
    r.set("url", Json::makeStr(url));
    r.set("only_local", Json::makeBool(onlyLocal));
    return td.send(r);
}

int64_t requestFullRichMessage(TdClient &td, int64_t chatId,
                               int64_t messageId) {
    Json r = Json::makeObj();
    r.set("@type", Json::makeStr("getFullRichMessage"));
    r.set("chat_id", Json::makeInt(chatId));
    r.set("message_id", Json::makeInt(messageId));
    return td.send(r);
}

// ---------------------------------------------------------------- local Markdown
bool parseLocalMarkdown(const std::string &text, IvPage &out) {
    out = IvPage{};
    out.loaded = true;
    out.sourceName = "Local file";
    std::istringstream in(text);
    std::string line;
    std::string para;
    bool inCode = false;
    std::string codeLang;
    std::string code;
    bool sawStructure = false;
    auto flushPara = [&]() {
        if (para.empty()) return;
        IvBlock b;
        b.kind = BlockKind::Paragraph;
        b.text = para;
        b.spans = {RichSpan{para}};
        out.blocks.push_back(std::move(b));
        para.clear();
    };
    auto flushCode = [&]() {
        IvBlock b;
        b.kind = BlockKind::Preformatted;
        b.language = codeLang;
        b.text = code;
        b.spans = {RichSpan{code}};
        out.blocks.push_back(std::move(b));
        code.clear();
        codeLang.clear();
    };
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("```", 0) == 0) {
            if (inCode) {
                flushCode();
                inCode = false;
            } else {
                flushPara();
                inCode = true;
                codeLang = line.substr(3);
            }
            sawStructure = true;
            continue;
        }
        if (inCode) {
            if (!code.empty()) code += "\n";
            code += line;
            continue;
        }
        if (line.empty()) {
            flushPara();
            continue;
        }
        if (line.rfind("###### ", 0) == 0 || line.rfind("##### ", 0) == 0 ||
            line.rfind("#### ", 0) == 0 || line.rfind("### ", 0) == 0 ||
            line.rfind("## ", 0) == 0 || line.rfind("# ", 0) == 0) {
            flushPara();
            size_t hashes = 0;
            while (hashes < line.size() && line[hashes] == '#') hashes++;
            IvBlock b;
            // The first "# " heading is the Title; deeper ones are
            // headings (iv.md §4.2: Heading levels 1-6).
            b.kind = hashes == 1 && out.title.empty() ? BlockKind::Title
                                                      : BlockKind::Heading;
            b.level = (int)hashes;
            b.text = line.substr(hashes + 1);
            b.spans = {RichSpan{b.text}};
            if (b.kind == BlockKind::Title) out.title = b.text;
            out.blocks.push_back(std::move(b));
            sawStructure = true;
            continue;
        }
        if (line == "---" || line == "***") {
            flushPara();
            IvBlock b;
            b.kind = BlockKind::Divider;
            out.blocks.push_back(std::move(b));
            sawStructure = true;
            continue;
        }
        if (line.rfind("> ", 0) == 0) {
            flushPara();
            IvBlock b;
            b.kind = BlockKind::BlockQuote;
            b.text = line.substr(2);
            IvBlock inner;
            inner.kind = BlockKind::Paragraph;
            inner.text = b.text;
            inner.spans = {RichSpan{b.text}};
            b.children.push_back(std::move(inner));
            out.blocks.push_back(std::move(b));
            sawStructure = true;
            continue;
        }
        if (line.rfind("- ", 0) == 0 || line.rfind("* ", 0) == 0) {
            flushPara();
            IvBlock list;
            list.kind = BlockKind::List;
            IvListItem item;
            IvBlock inner;
            inner.kind = BlockKind::Paragraph;
            inner.text = line.substr(2);
            inner.spans = {RichSpan{inner.text}};
            item.blocks.push_back(std::move(inner));
            list.items.push_back(std::move(item));
            out.blocks.push_back(std::move(list));
            sawStructure = true;
            continue;
        }
        if (!para.empty()) para += " ";
        para += line;
        sawStructure = true;
    }
    if (inCode) flushCode();
    flushPara();
    return sawStructure && !out.blocks.empty();
}

bool loadLocalMarkdownFile(const std::string &path, IvPage &out,
                           std::string &error) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) {
        error = "Cannot open " + path;
        return false;
    }
    std::streamsize size = f.tellg();
    if (size < 0 || size > kIvLocalMarkdownMaxBytes) {
        error = "File is too large to preview as Markdown";
        return false;
    }
    f.seekg(0, std::ios::beg);
    std::string text((std::istreambuf_iterator<char>(f)),
                     std::istreambuf_iterator<char>());
    out.url = path;
    if (!parseLocalMarkdown(text, out)) {
        error = "Can't preview this Markdown file";
        return false;
    }
    out.url = path;
    out.sourceName = path.substr(path.find_last_of("/\\") + 1);
    return true;
}

// ---------------------------------------------------------------- state + UI
void openInstantView(IvState &state, TdClient &td, const std::string &url,
                     bool mock) {
    state = IvState{};
    state.url = url;
    state.tonSite = isTonSiteUrl(url);
    if (state.tonSite) return;  // routed out; no reader, no request
    state.history.push({url, "", 0});
    if (!mock) {
        state.requested = true;
        (void)requestInstantView(td, url);
    }
}

void applyIvSearch(IvState &state) {
    state.hits = searchInstantView(state.page, state.searchBuf);
    state.currentHit = state.hits.empty() ? -1 : 0;
}

void nextIvSearchHit(IvState &state) {
    if (state.hits.empty()) return;
    state.currentHit = (state.currentHit + 1) % (int)state.hits.size();
}

void prevIvSearchHit(IvState &state) {
    if (state.hits.empty()) return;
    state.currentHit =
        (state.currentHit - 1 + (int)state.hits.size()) % (int)state.hits.size();
}

namespace {

IvBlock makeTextBlock(BlockKind kind, const std::string &text) {
    IvBlock b;
    b.kind = kind;
    b.text = text;
    b.spans = {RichSpan{text}};
    return b;
}

}  // namespace

void seedMockInstantView(IvState &state) {
    state = IvState{};
    state.url = "https://telegra.ph/Sample-Article-12-09";
    IvPage &page = state.page;
    page.url = state.url;
    page.loaded = true;
    page.isFull = true;
    page.viewCount = 1234;
    page.version = 1;
    page.sourceName = "telegra.ph";
    page.title = "Sample Article";
    page.blocks.push_back(makeTextBlock(BlockKind::Title, "Sample Article"));
    IvBlock author;
    author.kind = BlockKind::AuthorDate;
    author.author = "Telim Team";
    author.date = 1765238400;  // 2025-12-09
    author.text = "Telim Team";
    page.blocks.push_back(author);
    page.blocks.push_back(
        makeTextBlock(BlockKind::Heading, "Why Instant View matters"));
    page.blocks.back().level = 2;
    page.blocks.push_back(makeTextBlock(
        BlockKind::Paragraph,
        "Instant View renders a web article as a native article: title, "
        "author and date, text, photos, videos, embeds, tables and quotes."));
    IvBlock quote;
    quote.kind = BlockKind::BlockQuote;
    quote.text = "The reader is one window for three sources.";
    quote.credit = "iv.md §1";
    IvBlock inner = makeTextBlock(BlockKind::Paragraph, quote.text);
    quote.children.push_back(inner);
    page.blocks.push_back(quote);
    IvBlock code;
    code.kind = BlockKind::Preformatted;
    code.language = "cpp";
    code.text = "getWebPageInstantView(url, false);";
    code.spans = {RichSpan{code.text}};
    page.blocks.push_back(code);
    IvBlock list;
    list.kind = BlockKind::List;
    for (const char *item : {"Reader first", "Editor later (P3)",
                             "TON sites go to the browser"}) {
        IvListItem li;
        IvBlock ib = makeTextBlock(BlockKind::Paragraph, item);
        li.blocks.push_back(std::move(ib));
        list.items.push_back(std::move(li));
    }
    IvListItem task;
    task.hasCheckbox = true;
    task.checked = true;
    IvBlock tb = makeTextBlock(BlockKind::Paragraph, "Ship the reader");
    task.blocks.push_back(std::move(tb));
    list.items.push_back(std::move(task));
    page.blocks.push_back(list);
    IvBlock table;
    table.kind = BlockKind::Table;
    table.bordered = true;
    table.caption = "Block coverage";
    table.cells = {
        {{"Block", true, 1, 1, "left", "top"},
         {"Rendered", true, 1, 1, "left", "top"}},
        {{"Paragraph", false, 1, 1, "left", "top"},
         {"Yes", false, 1, 1, "left", "top"}},
        {{"Table", false, 1, 1, "left", "top"},
         {"Yes", false, 1, 1, "left", "top"}},
    };
    page.blocks.push_back(table);
    IvBlock photo;
    photo.kind = BlockKind::Photo;
    photo.caption = "A sample photo caption.";
    photo.url = "https://example.invalid/photo.jpg";
    page.blocks.push_back(photo);
    IvBlock details;
    details.kind = BlockKind::Details;
    details.text = "More about the editor";
    details.isOpen = false;
    IvBlock db = makeTextBlock(
        BlockKind::Paragraph,
        "The editor is deferred to P3 and is not built in this tranche.");
    details.children.push_back(std::move(db));
    page.blocks.push_back(details);
    IvBlock related;
    related.kind = BlockKind::RelatedArticles;
    related.text = "Related articles";
    related.related.push_back(
        {"https://telegra.ph/Related-12-09", "A related article",
         "Why the reader comes first.", "Telim Team", 1765238400});
    page.blocks.push_back(related);
    IvBlock embed;
    embed.kind = BlockKind::Embed;
    embed.url = "https://example.invalid/embed";
    page.blocks.push_back(embed);
    page.blocks.push_back(makeTextBlock(BlockKind::Divider, ""));
    state.history.push({state.url, page.title, 0});
}

void drawInstantView(cui_ctx *ui, IvState &state, TdClient &td, bool mock) {
    (void)td;
    if (!state.open) return;
    // The reader is a dialog, not in-flow content — in flow it landed
    // below the window edge and the article body was clipped.
    bool open = state.open;
    cui_dialog_opts dopts{};
    dopts.width = 720;
    if (!cui_dialog_begin(ui, "Instant View", &open, &dopts)) {
        state.open = false;
        return;
    }
    state.open = open;
    if (!open) {
        cui_dialog_end(ui);
        return;
    }
    if (state.tonSite) {
        cui_heading(ui, "Instant View", 2);
        note(ui, "This link appears to be invalid.");
        note(ui, "TON sites (tonsite://) need an embedded webview, "
                 "which Telim does not have; open the link in a browser "
                 "instead. (iv.md §2.2 — TODO(P3) custom host decision.)");
        cui_dialog_end(ui);
        return;
    }
    // Title bar (48px in tdesktop): Back / Forward, subtitle, menu.
    if (state.history.canBack() && actionRow(ui, "← Back", false)) {
        state.history.back();
        if (const IvHistoryEntry *e = state.history.currentEntry())
            state.url = e->url;
    }
    if (state.history.canForward() && actionRow(ui, "Forward →", false)) {
        state.history.forward();
        if (const IvHistoryEntry *e = state.history.currentEntry())
            state.url = e->url;
    }
    cui_secondary(ui, ivSubtitle(state.page).c_str());
    if (state.page.viewCount > 0) {
        std::string views =
            std::to_string(state.page.viewCount) + " views";
        note(ui, views.c_str());
    }
    if (!state.page.isFull && state.page.loaded)
        note(ui, "Partial page — the full page loads when it arrives.");
    // Menu (⋮): Open in Browser / Share / Zoom row.
    if (actionRow(ui, "Open in Browser", false))
        note(ui, "Opens the source URL in the system browser.");
    if (actionRow(ui, "Share", false))
        note(ui, "Fast-share for the source message or link.");
    if (actionRow(ui, "Zoom − (10%)", false))
        state.zoom = clampIvZoom(state.zoom - ivZoomStep(false, false));
    if (actionRow(ui, "Zoom + (10%)", false))
        state.zoom = clampIvZoom(state.zoom + ivZoomStep(false, false));
    {
        std::string zoomLabel =
            "Zoom: " + std::to_string(state.zoom) + "% — Reset to default";
        if (actionRow(ui, zoomLabel.c_str(), false))
            state.zoom = kIvZoomDefault;
    }
    // Search bar (Ctrl+F toggles it in tdesktop; here it is a button).
    if (actionRow(ui, state.searchOpen ? "Close search" : "Search (Ctrl+F)",
                  false))
        state.searchOpen = !state.searchOpen;
    if (state.searchOpen) {
        cui_input_opts io{};
        io.placeholder = "Search";
        if (cui_input_ex(ui, "iv-search", state.searchBuf,
                         sizeof state.searchBuf, &io))
            applyIvSearch(state);
        if (!state.hits.empty()) {
            std::string counter = std::to_string(state.currentHit + 1) +
                                  " of " +
                                  std::to_string(state.hits.size());
            cui_secondary(ui, counter.c_str());
            if (actionRow(ui, "Previous match ↑", false)) prevIvSearchHit(state);
            if (actionRow(ui, "Next match ↓", false)) nextIvSearchHit(state);
        } else if (state.searchBuf[0] != '\0') {
            note(ui, "0 of 0");
        }
    }
    if (!state.page.loaded) {
        if (state.requested)
            note(ui, "Loading the Instant View page…");
        else
            note(ui, "No page loaded. Open an IV-capable link "
                     "(telegra.ph, graph.org, telegram.org/blog) to read it "
                     "here.");
        cui_dialog_end(ui);
        return;
    }
    // Article area. Zoom scales the text column in tdesktop; in CUI
    // the zoom percentage is shown and the column stays native width.
    if (state.zoom != kIvZoomDefault) {
        std::string z = "Zoom " + std::to_string(state.zoom) + "%";
        note(ui, z.c_str());
    }
    cui_scroll_opts so{};
    so.id = "iv-article";
    so.width = CUI_FILL;
    so.height = CUI_PX(420);
    cui_scroll_begin(ui, &so);
    for (IvBlock &b : state.page.blocks) drawBlock(ui, state, b, 0);
    cui_scroll_end(ui);
    // "Wrong layout?" bar (IV pages only, iv.md §2.1).
    if (!state.page.url.empty()) {
        cui_separator(ui);
        if (actionRow(ui, "Wrong layout?", false))
            note(ui, "Report this page layout to @previews "
                     "(start token webpage<id>) — bot-start flow, TODO(P3).");
    }
    // TODO(P3): the article editor is a separate window and a P3-scale
    // project of its own (iv.md §2.3/§5). It is NOT built here; the
    // reader never pretends to edit.
    note(ui, "Article editor: deferred to P3 (TODO(P3)) — composing and "
             "editing rich messages is not available in this reader.");
    (void)mock;
    cui_dialog_end(ui);
}

}  // namespace telim::iv
