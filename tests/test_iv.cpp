// Instant View tests: page-model parsing (block types, nesting,
// captions), RichText flattening, search, zoom, history, URL
// routing, local-Markdown parsing, request builders, mock seed.
// Pure logic only — no CUI calls are executed here (rendering is
// verified by screenshot), but src/ui/iv.cpp is compiled and linked
// so the draw function is link-checked.
// Compile: g++ -std=c++17 -Wall -Wextra -I src -I build/_deps/cui-src/include
//          tests/test_iv.cpp src/ui/iv.cpp src/tdlib_client.cpp
//          src/data/model.cpp build/_deps/cui-build/libcui.a
//          -o /tmp/test_iv && /tmp/test_iv

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "tdlib_client.h"
#include "ui/iv.h"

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
using telim::iv::BlockKind;
using telim::iv::IvBlock;
using telim::iv::IvPage;

Json obj(const char *type) {
    Json j = Json::makeObj();
    j.set("@type", Json::makeStr(type));
    return j;
}

Json richPlain(const std::string &text) {
    Json j = obj("richTextPlain");
    j.set("text", Json::makeStr(text));
    return j;
}

Json wrap(const char *type, Json child) {
    Json j = obj(type);
    j.set("text", std::move(child));
    return j;
}

void testRichText() {
    CHECK(telim::iv::richTextPlain(richPlain("hello")) == "hello");
    // Bold wraps plain.
    Json bold = wrap("richTextBold", richPlain("bold"));
    auto spans = telim::iv::richTextSpans(bold);
    CHECK(spans.size() == 1);
    CHECK(spans[0].text == "bold");
    CHECK(spans[0].bold == true);
    CHECK(spans[0].italic == false);
    // Nested italic inside bold accumulates both flags.
    Json nested = wrap("richTextBold", wrap("richTextItalic", richPlain("x")));
    auto spans2 = telim::iv::richTextSpans(nested);
    CHECK(spans2.size() == 1);
    CHECK(spans2[0].bold == true);
    CHECK(spans2[0].italic == true);
    // richTexts concatenates.
    Json multi = obj("richTexts");
    Json arr = Json::makeArr();
    arr.push(richPlain("a"));
    arr.push(wrap("richTextUnderline", richPlain("b")));
    multi.set("texts", std::move(arr));
    CHECK(telim::iv::richTextPlain(multi) == "ab");
    auto spans3 = telim::iv::richTextSpans(multi);
    CHECK(spans3.size() == 2);
    CHECK(spans3[1].underline == true);
    // URL keeps the link on the span.
    Json url = obj("richTextUrl");
    url.set("text", richPlain("click"));
    url.set("url", Json::makeStr("https://example.org"));
    url.set("is_cached", Json::makeBool(false));
    auto spans4 = telim::iv::richTextSpans(url);
    CHECK(spans4.size() == 1);
    CHECK(spans4[0].link == "https://example.org");
    // Fixed (monospace) + spoiler + strike flags.
    auto fixed = telim::iv::richTextSpans(wrap("richTextFixed", richPlain("c")));
    CHECK(fixed.size() == 1 && fixed[0].code == true);
    auto spoiler =
        telim::iv::richTextSpans(wrap("richTextSpoiler", richPlain("s")));
    CHECK(spoiler.size() == 1 && spoiler[0].spoiler == true);
    auto strike = telim::iv::richTextSpans(
        wrap("richTextStrikethrough", richPlain("d")));
    CHECK(strike.size() == 1 && strike[0].strike == true);
    // Mention keeps a t.me link; mention-name keeps a tg:// link.
    Json mention = obj("richTextMention");
    mention.set("text", richPlain("@bob"));
    mention.set("username", Json::makeStr("bob"));
    CHECK(telim::iv::richTextSpans(mention)[0].link ==
          "https://t.me/bob");
    Json mentionName = obj("richTextMentionName");
    mentionName.set("text", richPlain("Bob"));
    mentionName.set("user_id", Json::makeInt(42));
    CHECK(telim::iv::richTextSpans(mentionName)[0].link ==
          "tg://user?id=42");
    // Anchor markers carry no visible text.
    Json anchor = obj("richTextAnchor");
    anchor.set("name", Json::makeStr("frag"));
    CHECK(telim::iv::richTextSpans(anchor).empty());
    CHECK(telim::iv::richTextPlain(anchor).empty());
}

void testParseBlocks() {
    // Title / subtitle / author-date / kicker.
    Json title = obj("pageBlockTitle");
    title.set("title", richPlain("My Title"));
    IvBlock t = telim::iv::parsePageBlock(title);
    CHECK(t.kind == BlockKind::Title);
    CHECK(t.text == "My Title");
    Json sub = obj("pageBlockSubtitle");
    sub.set("subtitle", richPlain("Sub"));
    CHECK(telim::iv::parsePageBlock(sub).kind == BlockKind::Subtitle);
    Json ad = obj("pageBlockAuthorDate");
    ad.set("author", richPlain("Ada"));
    ad.set("publish_date", Json::makeInt(1765238400));
    IvBlock adb = telim::iv::parsePageBlock(ad);
    CHECK(adb.kind == BlockKind::AuthorDate);
    CHECK(adb.author == "Ada");
    CHECK(adb.date == 1765238400);
    // Headings: Header -> 2, Subheader -> 3, SectionHeading keeps size.
    Json h = obj("pageBlockHeader");
    h.set("header", richPlain("H"));
    IvBlock hb = telim::iv::parsePageBlock(h);
    CHECK(hb.kind == BlockKind::Heading && hb.level == 2);
    Json sh = obj("pageBlockSectionHeading");
    sh.set("text", richPlain("S"));
    sh.set("size", Json::makeInt(5));
    IvBlock shb = telim::iv::parsePageBlock(sh);
    CHECK(shb.kind == BlockKind::Heading && shb.level == 5);
    // Paragraph + preformatted (language kept).
    Json p = obj("pageBlockParagraph");
    p.set("text", richPlain("para"));
    CHECK(telim::iv::parsePageBlock(p).kind == BlockKind::Paragraph);
    Json pre = obj("pageBlockPreformatted");
    pre.set("text", richPlain("x = 1"));
    pre.set("language", Json::makeStr("python"));
    IvBlock preb = telim::iv::parsePageBlock(pre);
    CHECK(preb.kind == BlockKind::Preformatted);
    CHECK(preb.language == "python");
    CHECK(preb.text == "x = 1");
    // Divider, anchor, math, footer, thinking.
    CHECK(telim::iv::parsePageBlock(obj("pageBlockDivider")).kind ==
          BlockKind::Divider);
    Json anchor = obj("pageBlockAnchor");
    anchor.set("name", Json::makeStr("sec1"));
    IvBlock ab = telim::iv::parsePageBlock(anchor);
    CHECK(ab.kind == BlockKind::Anchor && ab.name == "sec1");
    Json math = obj("pageBlockMathematicalExpression");
    math.set("expression", Json::makeStr("E=mc^2"));
    IvBlock mb = telim::iv::parsePageBlock(math);
    CHECK(mb.kind == BlockKind::Math && mb.text == "E=mc^2");
    // List with a task item and an ordered item.
    Json list = obj("pageBlockList");
    Json items = Json::makeArr();
    Json item1 = obj("pageBlockListItem");
    item1.set("has_checkbox", Json::makeBool(true));
    item1.set("is_checked", Json::makeBool(true));
    item1.set("value", Json::makeInt(0));
    item1.set("type", Json::makeStr(""));
    Json ib1 = Json::makeArr();
    Json para1 = obj("pageBlockParagraph");
    para1.set("text", richPlain("do it"));
    ib1.push(std::move(para1));
    item1.set("blocks", std::move(ib1));
    items.push(std::move(item1));
    Json item2 = obj("pageBlockListItem");
    item2.set("has_checkbox", Json::makeBool(false));
    item2.set("is_checked", Json::makeBool(false));
    item2.set("value", Json::makeInt(3));
    item2.set("type", Json::makeStr("a"));
    Json ib2 = Json::makeArr();
    Json para2 = obj("pageBlockParagraph");
    para2.set("text", richPlain("third"));
    ib2.push(std::move(para2));
    item2.set("blocks", std::move(ib2));
    items.push(std::move(item2));
    list.set("items", std::move(items));
    IvBlock lb = telim::iv::parsePageBlock(list);
    CHECK(lb.kind == BlockKind::List);
    CHECK(lb.items.size() == 2);
    CHECK(lb.items[0].hasCheckbox == true);
    CHECK(lb.items[0].checked == true);
    CHECK(lb.items[0].blocks.size() == 1);
    CHECK(lb.items[1].value == 3);
    CHECK(lb.items[1].type == "a");
    // Blockquote with nested paragraph + credit.
    Json q = obj("pageBlockBlockQuote");
    Json qb = Json::makeArr();
    Json qp = obj("pageBlockParagraph");
    qp.set("text", richPlain("quoted words"));
    qb.push(std::move(qp));
    q.set("blocks", std::move(qb));
    q.set("credit", richPlain("Someone"));
    IvBlock qb2 = telim::iv::parsePageBlock(q);
    CHECK(qb2.kind == BlockKind::BlockQuote);
    CHECK(qb2.credit == "Someone");
    CHECK(qb2.children.size() == 1);
    CHECK(telim::iv::blockPlainText(qb2).find("quoted words") !=
          std::string::npos);
    // Pullquote.
    Json pq = obj("pageBlockPullQuote");
    pq.set("text", richPlain("big words"));
    pq.set("credit", richPlain("Author"));
    IvBlock pqb = telim::iv::parsePageBlock(pq);
    CHECK(pqb.kind == BlockKind::PullQuote);
    CHECK(pqb.text == "big words");
    // Photo with caption + spoiler; video with autoplay/loop.
    Json cap = obj("pageBlockCaption");
    cap.set("text", richPlain("A caption"));
    cap.set("credit", richPlain(""));
    Json photo = obj("pageBlockPhoto");
    photo.set("caption", cap);
    photo.set("url", Json::makeStr("https://example.org/p.jpg"));
    photo.set("has_spoiler", Json::makeBool(true));
    IvBlock ph = telim::iv::parsePageBlock(photo);
    CHECK(ph.kind == BlockKind::Photo);
    CHECK(ph.caption == "A caption");
    CHECK(ph.spoiler == true);
    CHECK(ph.url == "https://example.org/p.jpg");
    Json video = obj("pageBlockVideo");
    video.set("need_autoplay", Json::makeBool(true));
    video.set("is_looped", Json::makeBool(true));
    video.set("has_spoiler", Json::makeBool(false));
    IvBlock vb = telim::iv::parsePageBlock(video);
    CHECK(vb.kind == BlockKind::Video);
    CHECK(vb.autoplay == true && vb.looped == true);
    // Table: header row, colspan, alignments.
    Json table = obj("pageBlockTable");
    table.set("caption", richPlain("T"));
    table.set("is_bordered", Json::makeBool(true));
    table.set("is_striped", Json::makeBool(false));
    table.set("is_compact", Json::makeBool(true));
    Json rows = Json::makeArr();
    Json row = Json::makeArr();
    Json cell = obj("pageBlockTableCell");
    cell.set("text", richPlain("Name"));
    cell.set("is_header", Json::makeBool(true));
    cell.set("colspan", Json::makeInt(2));
    cell.set("rowspan", Json::makeInt(1));
    Json align = obj("pageBlockHorizontalAlignmentCenter");
    cell.set("align", std::move(align));
    Json valign = obj("pageBlockVerticalAlignmentTop");
    cell.set("valign", std::move(valign));
    row.push(std::move(cell));
    rows.push(std::move(row));
    table.set("cells", std::move(rows));
    IvBlock tb = telim::iv::parsePageBlock(table);
    CHECK(tb.kind == BlockKind::Table);
    CHECK(tb.bordered == true && tb.compact == true);
    CHECK(tb.cells.size() == 1 && tb.cells[0].size() == 1);
    CHECK(tb.cells[0][0].header == true);
    CHECK(tb.cells[0][0].colspan == 2);
    CHECK(tb.cells[0][0].text == "Name");
    CHECK(telim::iv::blockPlainText(tb).find("Name") != std::string::npos);
    // Details (open state kept), related articles, map, button row.
    Json det = obj("pageBlockDetails");
    det.set("header", richPlain("More"));
    det.set("is_open", Json::makeBool(true));
    Json detBlocks = Json::makeArr();
    Json dp = obj("pageBlockParagraph");
    dp.set("text", richPlain("hidden text"));
    detBlocks.push(std::move(dp));
    det.set("blocks", std::move(detBlocks));
    IvBlock db = telim::iv::parsePageBlock(det);
    CHECK(db.kind == BlockKind::Details);
    CHECK(db.isOpen == true);
    CHECK(db.children.size() == 1);
    Json rel = obj("pageBlockRelatedArticles");
    rel.set("header", richPlain("Related"));
    Json arts = Json::makeArr();
    Json art = obj("pageBlockRelatedArticle");
    art.set("url", Json::makeStr("https://telegra.ph/x"));
    art.set("title", Json::makeStr("Other"));
    art.set("description", Json::makeStr("Desc"));
    art.set("author", Json::makeStr("Au"));
    art.set("publish_date", Json::makeInt(100));
    arts.push(std::move(art));
    rel.set("articles", std::move(arts));
    IvBlock rb = telim::iv::parsePageBlock(rel);
    CHECK(rb.kind == BlockKind::RelatedArticles);
    CHECK(rb.related.size() == 1);
    CHECK(rb.related[0].title == "Other");
    Json map = obj("pageBlockMap");
    Json loc = obj("location");
    loc.set("latitude", Json::makeNum(35.7));
    loc.set("longitude", Json::makeNum(51.4));
    map.set("location", std::move(loc));
    map.set("zoom", Json::makeInt(15));
    IvBlock mapb = telim::iv::parsePageBlock(map);
    CHECK(mapb.kind == BlockKind::Map);
    CHECK(mapb.latitude > 35.6 && mapb.latitude < 35.8);
    CHECK(mapb.zoom == 15);
    Json brow = obj("pageBlockButtonRow");
    Json btns = Json::makeArr();
    Json btn = obj("inlineButton");
    btn.set("text", richPlain("Visit"));
    Json btype = obj("inlineKeyboardButtonTypeUrl");
    btype.set("url", Json::makeStr("https://example.org"));
    btn.set("type", std::move(btype));
    btns.push(std::move(btn));
    brow.set("buttons", std::move(btns));
    IvBlock brb = telim::iv::parsePageBlock(brow);
    CHECK(brb.kind == BlockKind::ButtonRow);
    CHECK(brb.buttons.size() == 1);
    CHECK(brb.buttons[0].text == "Visit");
    CHECK(brb.buttons[0].url == "https://example.org");
    // Embed, chat link, cover, collage, unsupported.
    Json emb = obj("pageBlockEmbedded");
    emb.set("url", Json::makeStr("https://example.org/e"));
    emb.set("width", Json::makeInt(640));
    emb.set("is_full_width", Json::makeBool(true));
    IvBlock embB = telim::iv::parsePageBlock(emb);
    CHECK(embB.kind == BlockKind::Embed);
    CHECK(embB.fullWidth == true && embB.width == 640);
    Json cl = obj("pageBlockChatLink");
    cl.set("title", Json::makeStr("News"));
    cl.set("username", Json::makeStr("news"));
    IvBlock clb = telim::iv::parsePageBlock(cl);
    CHECK(clb.kind == BlockKind::ChatLink);
    CHECK(clb.name == "news");
    CHECK(telim::iv::parsePageBlock(obj("pageBlockUnsupported")).kind ==
          BlockKind::Unsupported);
    CHECK(telim::iv::parsePageBlock(obj("pageBlockSomethingNew")).kind ==
          BlockKind::Unsupported);
    Json cover = obj("pageBlockCover");
    Json coverInner = obj("pageBlockParagraph");
    coverInner.set("text", richPlain("cover text"));
    cover.set("cover", std::move(coverInner));
    IvBlock cov = telim::iv::parsePageBlock(cover);
    CHECK(cov.kind == BlockKind::Cover);
    CHECK(cov.children.size() == 1);
}

void testPageFromView() {
    Json view = obj("webPageInstantView");
    view.set("view_count", Json::makeInt(777));
    view.set("version", Json::makeInt(3));
    view.set("is_rtl", Json::makeBool(true));
    view.set("is_full", Json::makeBool(false));  // partial page
    Json blocks = Json::makeArr();
    Json title = obj("pageBlockTitle");
    title.set("title", richPlain("T"));
    blocks.push(std::move(title));
    Json para = obj("pageBlockParagraph");
    para.set("text", richPlain("body text"));
    blocks.push(std::move(para));
    view.set("blocks", std::move(blocks));
    IvPage page = telim::iv::pageFromWebPageInstantView(
        view, "https://telegra.ph/T-12-09");
    CHECK(page.loaded == true);
    CHECK(page.title == "T");
    CHECK(page.viewCount == 777);
    CHECK(page.version == 3);
    CHECK(page.isRtl == true);
    CHECK(page.isFull == false);
    CHECK(page.blocks.size() == 2);
    CHECK(page.sourceName == "telegra.ph");
    // RichMessage path (same renderer).
    Json rm = obj("richMessage");
    rm.set("is_rtl", Json::makeBool(false));
    rm.set("is_full", Json::makeBool(true));
    Json rmBlocks = Json::makeArr();
    Json rmPara = obj("pageBlockParagraph");
    rmPara.set("text", richPlain("rich body"));
    rmBlocks.push(std::move(rmPara));
    rm.set("blocks", std::move(rmBlocks));
    IvPage rp = telim::iv::pageFromRichMessage(rm, "");
    CHECK(rp.loaded == true);
    CHECK(rp.isFull == true);
    CHECK(rp.blocks.size() == 1);
    CHECK(rp.title.empty());
}

void testSearchZoomHistoryUrls() {
    IvPage page;
    page.loaded = true;
    Json para = obj("pageBlockParagraph");
    para.set("text", richPlain("The Reader reads twice"));
    page.blocks.push_back(telim::iv::parsePageBlock(para));
    Json para2 = obj("pageBlockParagraph");
    para2.set("text", richPlain("No match here"));
    page.blocks.push_back(telim::iv::parsePageBlock(para2));
    auto hits = telim::iv::searchInstantView(page, "reader");
    CHECK(hits.size() == 1);
    CHECK(hits[0].blockIndex == 0);
    auto hits2 = telim::iv::searchInstantView(page, "READER");
    CHECK(hits2.size() == 1);  // case-insensitive
    auto hits3 = telim::iv::searchInstantView(page, "the");
    CHECK(hits3.size() == 1);  // "The" once in block 0
    CHECK(telim::iv::searchInstantView(page, "").empty());
    CHECK(telim::iv::searchInstantView(page, "zzz").empty());
    // Zoom clamp + steps.
    CHECK(telim::iv::clampIvZoom(10) == 25);
    CHECK(telim::iv::clampIvZoom(500) == 400);
    CHECK(telim::iv::clampIvZoom(150) == 150);
    CHECK(telim::iv::ivZoomStep(false, false) == 10);
    CHECK(telim::iv::ivZoomStep(true, false) == 5);
    CHECK(telim::iv::ivZoomStep(false, true) == 1);
    // History: push / back / forward / truncate on new push.
    telim::iv::IvHistory h;
    CHECK(h.canBack() == false && h.canForward() == false);
    CHECK(h.currentEntry() == nullptr);
    h.push({"https://a", "A", 0});
    h.push({"https://b", "B", 3});
    CHECK(h.canBack() == true && h.canForward() == false);
    CHECK(h.back() == true);
    CHECK(h.currentEntry() != nullptr);
    CHECK(h.currentEntry()->url == "https://a");
    CHECK(h.canForward() == true);
    CHECK(h.forward() == true);
    CHECK(h.currentEntry()->url == "https://b");
    CHECK(h.back() == true);
    h.push({"https://c", "C", 0});  // truncates the forward entry
    CHECK(h.canForward() == false);
    CHECK(h.currentEntry()->url == "https://c");
    // URL routing.
    CHECK(telim::iv::isIvCapableUrl("https://telegra.ph/Hello-12-09") == true);
    CHECK(telim::iv::isIvCapableUrl("https://graph.org/x") == true);
    CHECK(telim::iv::isIvCapableUrl("https://te.legra.ph/x") == true);
    CHECK(telim::iv::isIvCapableUrl("https://telegram.org/blog/x") == true);
    CHECK(telim::iv::isIvCapableUrl("https://telegram.org/faq") == true);
    CHECK(telim::iv::isIvCapableUrl("https://telegram.org/privacy") == true);
    CHECK(telim::iv::isIvCapableUrl("https://telegram.org/apps") == false);
    CHECK(telim::iv::isIvCapableUrl("https://example.org/article") == false);
    CHECK(telim::iv::isTonSiteUrl("tonsite://example.ton") == true);
    CHECK(telim::iv::isTonSiteUrl("https://example.org") == false);
    // Subtitle: source name > host > title.
    IvPage sp;
    sp.sourceName = "Example News";
    sp.title = "Title";
    CHECK(telim::iv::ivSubtitle(sp) == "Example News");
    IvPage sp2;
    sp2.url = "https://example.org/a";
    sp2.title = "Title";
    CHECK(telim::iv::ivSubtitle(sp2) == "example.org");
    IvPage sp3;
    sp3.title = "Only Title";
    CHECK(telim::iv::ivSubtitle(sp3) == "Only Title");
}

void testLocalMarkdown() {
    IvPage page;
    std::string md =
        "# Big Title\n\nSome intro text.\n\n## Section\n\n- one\n- two\n\n"
        "> a quote\n\n```cpp\nint x = 1;\n```\n\n---\n\nTail.\n";
    CHECK(telim::iv::parseLocalMarkdown(md, page) == true);
    CHECK(page.title == "Big Title");
    bool sawCode = false, sawQuote = false, sawDivider = false,
         sawList = false;
    for (const IvBlock &b : page.blocks) {
        if (b.kind == BlockKind::Preformatted) {
            sawCode = true;
            CHECK(b.language == "cpp");
            CHECK(b.text.find("int x = 1") != std::string::npos);
        }
        if (b.kind == BlockKind::BlockQuote) sawQuote = true;
        if (b.kind == BlockKind::Divider) sawDivider = true;
        if (b.kind == BlockKind::List) {
            sawList = true;
            CHECK(b.items.size() == 1);
        }
    }
    CHECK(sawCode && sawQuote && sawDivider && sawList);
    IvPage empty;
    CHECK(telim::iv::parseLocalMarkdown("", empty) == false);
    IvPage plain;
    CHECK(telim::iv::parseLocalMarkdown("just some words\n", plain) == true);
    // File round-trip.
    std::string path = "/tmp/telim-test-iv.md";
    {
        std::ofstream f(path);
        f << "# File Title\n\nBody here.\n";
    }
    IvPage fromFile;
    std::string error;
    CHECK(telim::iv::loadLocalMarkdownFile(path, fromFile, error) == true);
    CHECK(error.empty());
    CHECK(fromFile.title == "File Title");
    CHECK(fromFile.sourceName == "telim-test-iv.md");
    std::remove(path.c_str());
    IvPage missing;
    CHECK(telim::iv::loadLocalMarkdownFile("/tmp/telim-no-such-file.md",
                                           missing, error) == false);
    CHECK(!error.empty());
}

void testRequestsAndSeed() {
    telim::TdClient td;  // stub build: send() is a no-op, ids increment
    int64_t a = telim::iv::requestInstantView(td, "https://telegra.ph/x");
    int64_t b = telim::iv::requestInstantView(td, "https://telegra.ph/y", true);
    CHECK(a > 0 && b > 0 && a != b);
    int64_t c = telim::iv::requestFullRichMessage(td, -2, 42);
    CHECK(c > 0 && c != a && c != b);
    telim::iv::IvState state;
    telim::iv::seedMockInstantView(state);
    CHECK(state.page.loaded == true);
    CHECK(state.page.title == "Sample Article");
    CHECK(state.page.viewCount == 1234);
    CHECK(state.page.isFull == true);
    bool sawTitle = false, sawTable = false, sawDetails = false,
         sawRelated = false, sawList = false, sawCode = false,
         sawEmbed = false;
    for (const IvBlock &blk : state.page.blocks) {
        if (blk.kind == BlockKind::Title) sawTitle = true;
        if (blk.kind == BlockKind::Table) {
            sawTable = true;
            CHECK(blk.cells.size() == 3);
            CHECK(blk.cells[0][0].header == true);
        }
        if (blk.kind == BlockKind::Details) sawDetails = true;
        if (blk.kind == BlockKind::RelatedArticles) {
            sawRelated = true;
            CHECK(blk.related.size() == 1);
        }
        if (blk.kind == BlockKind::List) {
            sawList = true;
            CHECK(blk.items.size() == 4);
            CHECK(blk.items[3].hasCheckbox == true);
            CHECK(blk.items[3].checked == true);
        }
        if (blk.kind == BlockKind::Preformatted) {
            sawCode = true;
            CHECK(blk.language == "cpp");
        }
        if (blk.kind == BlockKind::Embed) sawEmbed = true;
    }
    CHECK(sawTitle && sawTable && sawDetails && sawRelated && sawList &&
          sawCode && sawEmbed);
    // Search over the seeded page + hit navigation.
    std::snprintf(state.searchBuf, sizeof state.searchBuf, "reader");
    telim::iv::applyIvSearch(state);
    CHECK(!state.hits.empty());
    CHECK(state.currentHit == 0);
    int first = state.currentHit;
    telim::iv::nextIvSearchHit(state);
    CHECK(state.currentHit == (first + 1) % (int)state.hits.size());
    telim::iv::prevIvSearchHit(state);
    CHECK(state.currentHit == first);
    // TON-site open: routed out, no page, no request.
    telim::iv::IvState ton;
    telim::iv::openInstantView(ton, td, "tonsite://example.ton", true);
    CHECK(ton.tonSite == true);
    CHECK(ton.page.loaded == false);
    // Mock open records history.
    telim::iv::IvState opened;
    telim::iv::openInstantView(opened, td, "https://telegra.ph/x", true);
    CHECK(opened.history.currentEntry() != nullptr);
    CHECK(opened.history.currentEntry()->url == "https://telegra.ph/x");
    CHECK(opened.requested == false);  // mock: no live request
}

}  // namespace

int main() {
    testRichText();
    testParseBlocks();
    testPageFromView();
    testSearchZoomHistoryUrls();
    testLocalMarkdown();
    testRequestsAndSeed();
    if (failures == 0) {
        std::printf("test_iv: all %d checks passed\n", checks);
        return 0;
    }
    std::printf("test_iv: %d FAILURES of %d checks\n", failures, checks);
    return 1;
}
