// Telim — iv/ Instant View article reader (features tranche).
//
// Behaviour reference: tdesktop `iv/` as documented in
// ~/workspace/analysis/tdesktop-review/iv.md (behaviour reference
// only — tdesktop is GPLv3, no code copied). The note's §5 is the
// spec; every TDLib function named here was re-verified by grep
// against td_api.tl v1.8.71:
//
//   * getWebPageInstantView url:string only_local:Bool =
//     WebPageInstantView (td_api.tl:16616); WebPageInstantView
//     carries blocks:vector<PageBlock>, view_count, version, is_rtl,
//     is_full, feedback_link (td_api.tl:5225). The is_full flag
//     mirrors the partial/full flow (iv.md §4.1).
//   * getFullRichMessage chat_id message_id = RichMessage
//     (td_api.tl:12990); RichMessage carries blocks, is_rtl, is_full
//     (td_api.tl:137). Same renderer as IV pages.
//   * PageBlock constructors (td_api.tl:5046-5215): Title, Subtitle,
//     AuthorDate, Header, Subheader, SectionHeading, Kicker,
//     Paragraph, Preformatted, Footer, Thinking, Divider,
//     MathematicalExpression, Anchor, List, BlockQuote,
//     ExpandableBlockQuote, PullQuote, Animation, Audio, Document,
//     Photo, Video, VoiceNote, Cover, Embedded, EmbeddedPost,
//     Collage, Slideshow, ChatLink, Table, Details, RelatedArticles,
//     Map, ButtonRow, Unsupported.
//   * RichText constructors (td_api.tl:4878-4977): Plain, Bold,
//     Italic, Underline, Strikethrough, Spoiler, Subscript,
//     Superscript, Marked, Fixed, Url, EmailAddress, PhoneNumber,
//     Mention, MentionName, Hashtag, Cashtag, BotCommand, Anchor,
//     AnchorLink, Reference, ReferenceLink, DateTime, Texts.
//
// Reader first, editor later (iv.md §5): the editor is a P3-scale
// project of its own (~42k lines in tdesktop) and is NOT built here.
// It is marked TODO(P3) in the UI and in code, never faked.
//
// TON sites (tonsite://) are a separate webview window in tdesktop
// and Telim has no webview: they are routed out of the reader with
// the "This link appears to be invalid." behaviour (iv.md §2.2) —
// see isTonSiteUrl() and the note in drawInstantView().
//
// Page data is fetched through TdClient::send directly (a send
// callback / TdClient& in the API below) — ApiWrap and the managers
// are NOT modified for this tranche. Live loading cannot be verified
// here: this VM's egress gateway intercepts direct TCP to Telegram,
// so the reader is built and tested against mock data and simulated
// TDLib updates; do not claim live verification.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <cui/cui.h>

#include "data/model.h"
#include "json.h"
#include "tdlib_client.h"

namespace telim::iv {

// ---------------------------------------------------------------- model
// One inline style run inside a block's text. Styles nest in the
// TDLib RichText tree; flattening keeps the accumulated flags.
struct RichSpan {
    explicit RichSpan() = default;
    RichSpan(std::string t) : text(std::move(t)) {}
    std::string text;
    bool bold = false;
    bool italic = false;
    bool underline = false;
    bool strike = false;
    bool spoiler = false;
    bool code = false;  // richTextFixed (monospace)
    bool marked = false;  // richTextMarked (highlight)
    std::string link;  // richTextUrl / Email / Phone / Mention / AnchorLink
};

// A page block. `children` holds nested blocks (quotes, details,
// collage/slideshow members, cover, embed-post body); `items` holds
// list items; `cells` holds table rows.
struct IvBlock;
struct IvListItem {
    std::vector<IvBlock> blocks;
    bool hasCheckbox = false;
    bool checked = false;
    int value = 0;  // ordered-list number (0 = auto)
    std::string type;  // ordered-list numbering style ("", "a", "A", "i", "I")
};

struct IvTableCell {
    std::string text;
    bool header = false;
    int colspan = 1;
    int rowspan = 1;
    std::string align;  // "left" | "center" | "right"
    std::string valign;  // "top" | "middle" | "bottom"
};

struct IvRelatedArticle {
    std::string url;
    std::string title;
    std::string description;
    std::string author;
    int64_t date = 0;  // unix seconds
};

struct IvButton {
    std::string text;
    std::string url;
};

enum class BlockKind {
    Unsupported,
    Title,
    Subtitle,
    AuthorDate,
    Kicker,
    Heading,  // level 1-6 (Header/Subheader/SectionHeading)
    Paragraph,
    Preformatted,  // code block, `language` set
    Footer,
    Thinking,  // AI "thinking" block
    Divider,
    Anchor,  // invisible; `name` is the #fragment target
    List,
    BlockQuote,
    PullQuote,
    Photo,
    Video,
    Audio,
    Document,
    VoiceNote,
    Animation,
    Cover,
    Embed,  // "Click to View" placeholder when not natively hosted
    EmbedPost,
    Collage,
    Slideshow,
    ChatLink,  // channel block with Join / Add to News
    Table,
    Details,  // collapsible; `isOpen` is the toggle state
    RelatedArticles,
    Map,
    ButtonRow,
    Math,  // TeX source in `text`; rendered as text (no MicroTeX in Telim)
};

struct IvBlock {
    BlockKind kind = BlockKind::Unsupported;
    int level = 0;  // heading level 1-6
    std::string text;  // plain text of the block (spans flattened)
    std::vector<RichSpan> spans;
    std::string language;  // Preformatted code language
    std::string caption;  // media caption (plain text)
    std::string credit;  // quote / embed credit (plain text)
    std::string url;  // photo/video/embed/chatlink target
    std::string author;  // AuthorDate author / EmbedPost author
    int64_t date = 0;  // AuthorDate publish date / EmbedPost date
    bool autoplay = false;
    bool looped = false;
    bool spoiler = false;
    bool isOpen = false;  // Details block toggle state
    bool fullWidth = false;  // Embed is_full_width
    int width = 0;
    int height = 0;
    int zoom = 0;  // Map zoom
    double latitude = 0.0;
    double longitude = 0.0;
    std::string name;  // Anchor name / ChatLink username
    std::vector<IvBlock> children;
    std::vector<IvListItem> items;
    std::vector<std::vector<IvTableCell>> cells;
    bool bordered = false;
    bool striped = false;
    bool compact = false;
    std::vector<IvRelatedArticle> related;
    std::vector<IvButton> buttons;
};

struct IvPage {
    std::string url;
    std::string title;  // Title block text, "" when absent
    std::string sourceName;  // site display name / host / file name
    std::vector<IvBlock> blocks;
    int64_t viewCount = 0;  // WebPageInstantView.view_count (model only
                            // in tdesktop — no reader UI displays it;
                            // Telim shows it as muted subtitle text)
    int version = 0;
    bool isRtl = false;
    bool isFull = false;  // false = partial page, upgrade when full arrives
    std::string feedbackLink;  // "Wrong layout?" target (feedback_link)
    bool loaded = false;
    std::string error;  // fetch/parse failure text, "" when OK
};

// ---------------------------------------------------------------- parsing
// Flatten a TDLib RichText object into spans (styles accumulated
// through nesting; links kept on the span).
std::vector<RichSpan> richTextSpans(const Json &richText);
// Plain text of a RichText object (spans concatenated).
std::string richTextPlain(const Json &richText);
// Plain text of one block, including nested children / items / cells.
std::string blockPlainText(const IvBlock &block);
// One TDLib PageBlock object -> IvBlock. Unknown constructors map to
// BlockKind::Unsupported (iv.md §4.1: unsupported blocks become a
// placeholder labelled with the unsupported-block title).
IvBlock parsePageBlock(const Json &pageBlock);
// A TDLib WebPageInstantView object -> IvPage.
IvPage pageFromWebPageInstantView(const Json &view, const std::string &url);
// A TDLib RichMessage object -> IvPage (same renderer, iv.md §5).
IvPage pageFromRichMessage(const Json &richMessage, const std::string &url);

// ---------------------------------------------------------------- search
struct IvSearchHit {
    size_t blockIndex = 0;  // index into the page's top-level blocks
    size_t offset = 0;  // byte offset of the match inside the block text
};

// Case-insensitive substring search over every block's plain text
// (top-level blocks only for hit indexing; nested text is included
// in the parent block's text). Empty query -> no hits.
std::vector<IvSearchHit> searchInstantView(const IvPage &page,
                                           const std::string &query);

// ---------------------------------------------------------------- zoom
// Zoom is a global persisted setting, 25-400% (iv.md §3.1/§4.3).
// Default is the display-scale-derived value; Telim starts at 100.
inline constexpr int kIvZoomMin = 25;
inline constexpr int kIvZoomMax = 400;
inline constexpr int kIvZoomDefault = 100;
int clampIvZoom(int zoom);
// Step is 10% normally, 5% while Ctrl/Cmd is held, 1% while Alt is
// held (iv.md §3.1).
int ivZoomStep(bool ctrl, bool alt);

// ---------------------------------------------------------------- history
// Per-window article history (iv.md §3.1/§4.3): each entry stores its
// scroll position, restored on revisit. Enabled only for IV pages
// with a page id; Telim keys entries by URL.
struct IvHistoryEntry {
    std::string url;
    std::string title;
    int scrollBlock = 0;  // first visible top-level block index
};
struct IvHistory {
    std::vector<IvHistoryEntry> entries;
    int current = -1;  // index into entries, -1 = empty
    void push(const IvHistoryEntry &entry);
    bool canBack() const { return current > 0; }
    bool canForward() const {
        return current >= 0 && current + 1 < (int)entries.size();
    }
    bool back();
    bool forward();
    const IvHistoryEntry *currentEntry() const;
};

// ---------------------------------------------------------------- URLs
// IV-capable hosts (iv.md §2.1): telegra.ph, te.legra.ph, graph.org,
// and telegram.org paths /faq, /privacy, /blog.
bool isIvCapableUrl(const std::string &url);
// TON sites go to the separate webview window, never the reader
// (iv.md §2.2). Telim has no webview: see the note in drawInstantView.
bool isTonSiteUrl(const std::string &url);
// Subtitle: source name if given, otherwise the host of the source
// URL, otherwise the article title (iv.md §2.1).
std::string ivSubtitle(const IvPage &page);

// ---------------------------------------------------------------- requests
// getWebPageInstantView (td_api.tl:16616). Returns the @extra id.
int64_t requestInstantView(TdClient &td, const std::string &url,
                           bool onlyLocal = false);
// getFullRichMessage (td_api.tl:12990). Returns the @extra id.
int64_t requestFullRichMessage(TdClient &td, int64_t chatId,
                               int64_t messageId);

// ---------------------------------------------------------------- local Markdown
// Minimal Markdown -> blocks conversion for the LocalFile viewer kind
// (iv.md §2.1/§5): # headings, - / 1. lists, > quotes, ``` code
// fences, --- dividers, plain paragraphs. Returns false when the text
// has no recognisable Markdown structure at all.
bool parseLocalMarkdown(const std::string &text, IvPage &out);
// Read a local .md file and parse it. False + `error` on failure
// (unreadable / too large / not Markdown-looking); the caller falls
// back to opening the file externally (iv.md §2.1).
bool loadLocalMarkdownFile(const std::string &path, IvPage &out,
                           std::string &error);
inline constexpr int64_t kIvLocalMarkdownMaxBytes = 1024 * 1024;

// ---------------------------------------------------------------- state + UI
struct IvState {
    IvPage page;
    std::string url;
    int zoom = kIvZoomDefault;
    bool searchOpen = false;
    char searchBuf[128] = "";
    std::vector<IvSearchHit> hits;
    int currentHit = -1;  // index into hits, -1 = none
    IvHistory history;
    int scrollBlock = 0;
    bool tonSite = false;  // opened URL was tonsite:// (routed out)
    bool requested = false;  // a live request is in flight
    bool open = false;     // reader window (dialog)
};

// Open a URL in the reader: resets state, records history, and (when
// not mock) fires getWebPageInstantView via TdClient.
void openInstantView(IvState &state, TdClient &td, const std::string &url,
                     bool mock);
// Re-run the search for the current searchBuf contents.
void applyIvSearch(IvState &state);
void nextIvSearchHit(IvState &state);
void prevIvSearchHit(IvState &state);

// Fill the state with a mock article exercising every block kind, so
// the parent can wire headless screenshots (mock mode, no network).
void seedMockInstantView(IvState &state);

// Draw the IV reader (title bar with Back/Forward + subtitle + menu,
// search strip, article area, "Wrong layout?" bar). `mock` = mock
// data (no live requests). The editor is NOT built here — the UI
// carries an explicit deferred note (TODO(P3)); TON-site URLs show
// the invalid-link note instead of a webview.
void drawInstantView(cui_ctx *ui, IvState &state, TdClient &td, bool mock);

}  // namespace telim::iv
