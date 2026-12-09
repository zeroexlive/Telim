// Data export tests: option model + size-limit slider mapping,
// range enforcement, message inclusion (only-my / media / size),
// JSON + HTML escaping and writers, output-dir rule, date parsing,
// run-state machine (steps, progress, skip, stop), request builders,
// mock seed. Pure logic only — no CUI calls are executed here
// (rendering is verified by screenshot), but src/ui/export.cpp is
// compiled and linked so the draw function is link-checked.
// Compile: g++ -std=c++17 -Wall -Wextra -I src -I build/_deps/cui-src/include
//          tests/test_export.cpp src/ui/export.cpp src/tdlib_client.cpp
//          src/data/model.cpp build/_deps/cui-build/libcui.a
//          -o /tmp/test_export && /tmp/test_export

#include <cstdio>
#include <filesystem>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "tdlib_client.h"
#include "ui/export.h"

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

using telim::exporter::ExportFormat;
using telim::exporter::ExportMessage;
using telim::exporter::ExportOptions;
using telim::exporter::ExportScope;
using telim::exporter::ExportStep;

std::string readFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)),
                       std::istreambuf_iterator<char>());
}

void testSizeLimit() {
    using telim::exporter::sizeLimitMbByIndex;
    CHECK(sizeLimitMbByIndex(0) == 1);
    CHECK(sizeLimitMbByIndex(7) == 8);  // the default
    CHECK(sizeLimitMbByIndex(9) == 10);
    CHECK(sizeLimitMbByIndex(10) == 12);
    CHECK(sizeLimitMbByIndex(19) == 30);
    CHECK(sizeLimitMbByIndex(20) == 35);
    CHECK(sizeLimitMbByIndex(33) == 100);
    CHECK(sizeLimitMbByIndex(34) == 110);
    CHECK(sizeLimitMbByIndex(53) == 300);
    CHECK(sizeLimitMbByIndex(54) == 320);
    CHECK(sizeLimitMbByIndex(63) == 500);
    CHECK(sizeLimitMbByIndex(64) == 550);
    CHECK(sizeLimitMbByIndex(73) == 1000);
    CHECK(sizeLimitMbByIndex(74) == 1100);
    CHECK(sizeLimitMbByIndex(83) == 2000);
    CHECK(sizeLimitMbByIndex(84) == 2200);
    CHECK(sizeLimitMbByIndex(93) == 4000);
    CHECK(sizeLimitMbByIndex(99) == 4000);
    CHECK(sizeLimitMbByIndex(-5) == 1);
    CHECK(sizeLimitMbByIndex(500) == 4000);
    // Monotonic non-decreasing over the whole slider.
    int prev = 0;
    for (int i = 0; i < 100; i++) {
        int v = sizeLimitMbByIndex(i);
        CHECK(v >= prev);
        prev = v;
    }
    CHECK(telim::exporter::sizeLimitIndexByMb(1) == 0);
    CHECK(telim::exporter::sizeLimitIndexByMb(8) == 7);
    CHECK(telim::exporter::sizeLimitIndexByMb(4000) == 99);
    CHECK(telim::exporter::sizeLimitIndexByMb(5000) == 99);
}

void testOptions() {
    ExportOptions o = telim::exporter::defaultExportOptions();
    CHECK(o.personalInfo == true);
    CHECK(o.userpics == true);
    CHECK(o.contacts == true);
    CHECK(o.stories == true);
    CHECK(o.profileMusic == true);
    CHECK(o.personalChats == true);
    CHECK(o.privateGroups == true);
    CHECK(o.botChats == false);
    CHECK(o.onlyMyPersonal == false);
    CHECK(o.onlyMyBot == false);
    CHECK(o.onlyMyPublicGroups == true);
    CHECK(o.onlyMyPublicChannels == true);
    CHECK(o.sizeLimitMb == 8);
    CHECK(o.sizeLimitIndex == 7);
    CHECK(o.format == ExportFormat::Html);
    // Public only-my is forced: clearing it is restored.
    o.onlyMyPublicGroups = false;
    o.onlyMyPublicChannels = false;
    telim::exporter::enforcePublicOnlyMy(o);
    CHECK(o.onlyMyPublicGroups == true);
    CHECK(o.onlyMyPublicChannels == true);
    CHECK(telim::exporter::anyExportSelected(o) == true);
    ExportOptions none;
    none.personalInfo = none.userpics = none.contacts = none.stories =
        none.profileMusic = none.personalChats = none.botChats =
            none.privateGroups = none.privateChannels = none.publicGroups =
                none.publicChannels = none.sessions = none.otherData = false;
    CHECK(telim::exporter::anyExportSelected(none) == false);
    CHECK(telim::exporter::exportButtonVisible(none, ExportScope::Full) ==
          false);
    CHECK(telim::exporter::exportButtonVisible(none, ExportScope::SingleChat) ==
          true);  // single peer: always shown
    CHECK(telim::exporter::exportButtonVisible(o, ExportScope::Full) == true);
    // Media block visibility.
    CHECK(telim::exporter::mediaBlockVisible(o) == true);
    CHECK(telim::exporter::mediaBlockVisible(none) == false);
    ExportOptions musicOnly = none;
    musicOnly.profileMusic = true;
    CHECK(telim::exporter::mediaBlockVisible(musicOnly) == true);
}

void testRangeAndInclusion() {
    int64_t from = 1000, till = 2000;
    CHECK(telim::exporter::enforceExportRange(from, till) == false);
    CHECK(from == 1000 && till == 2000);
    int64_t f2 = 2000, t2 = 1000;
    CHECK(telim::exporter::enforceExportRange(f2, t2) == true);
    CHECK(t2 == 2600);  // shifted by 600 s
    int64_t f3 = 0, t3 = 1000;
    CHECK(telim::exporter::enforceExportRange(f3, t3) == false);
    CHECK(telim::exporter::messageInExportRange(1500, 1000, 2000) == true);
    CHECK(telim::exporter::messageInExportRange(999, 1000, 2000) == false);
    CHECK(telim::exporter::messageInExportRange(2001, 1000, 2000) == false);
    CHECK(telim::exporter::messageInExportRange(999999, 0, 0) == true);
    ExportOptions o = telim::exporter::defaultExportOptions();
    o.fromDate = 1000;
    o.tillDate = 2000;
    ExportMessage mine;
    mine.date = 1500;
    mine.mine = true;
    mine.senderName = "Me";
    ExportMessage theirs = mine;
    theirs.mine = false;
    theirs.senderName = "Alice";
    // Personal chat, full: both included.
    CHECK(telim::exporter::messageIncluded(mine, o, "personal", false) == true);
    CHECK(telim::exporter::messageIncluded(theirs, o, "personal", false) == true);
    // Public group: only mine, always.
    CHECK(telim::exporter::messageIncluded(mine, o, "group", true) == true);
    CHECK(telim::exporter::messageIncluded(theirs, o, "group", true) == false);
    // Private group with only-my on: same as public.
    o.onlyMyPrivateGroups = true;
    CHECK(telim::exporter::messageIncluded(theirs, o, "group", false) == false);
    o.onlyMyPrivateGroups = false;
    CHECK(telim::exporter::messageIncluded(theirs, o, "group", false) == true);
    // Date range drops the message.
    ExportMessage old = mine;
    old.date = 500;
    CHECK(telim::exporter::messageIncluded(old, o, "personal", false) == false);
    // Media type selection.
    ExportMessage photo = mine;
    photo.mediaKind = "photo";
    photo.mediaSize = 1000;
    CHECK(telim::exporter::messageIncluded(photo, o, "personal", false) == true);
    o.mediaPhotos = false;
    CHECK(telim::exporter::messageIncluded(photo, o, "personal", false) == false);
    o.mediaPhotos = true;
    // Size limit: 8 MB default drops a 9 MB file, keeps a 7 MB one.
    ExportMessage big = mine;
    big.mediaKind = "file";
    big.mediaSize = 9LL * 1024 * 1024;
    o.mediaFiles = true;
    CHECK(telim::exporter::messageIncluded(big, o, "personal", false) == false);
    big.mediaSize = 7LL * 1024 * 1024;
    CHECK(telim::exporter::messageIncluded(big, o, "personal", false) == true);
    // Unknown media kind: the message is kept.
    ExportMessage weird = mine;
    weird.mediaKind = "mystery";
    CHECK(telim::exporter::messageIncluded(weird, o, "personal", false) == true);
}

void testEscaping() {
    using telim::exporter::exportHtmlEscape;
    using telim::exporter::exportJsonString;
    CHECK(exportJsonString("plain") == "\"plain\"");
    CHECK(exportJsonString("say \"hi\"\n") == "\"say \\\"hi\\\"\\n\"");
    CHECK(exportJsonString("back\\slash") == "\"back\\\\slash\"");
    CHECK(exportJsonString("") == "\"\"");
    CHECK(exportHtmlEscape("<b>&\"'") == "&lt;b&gt;&amp;&quot;&#39;");
    CHECK(exportHtmlEscape("plain") == "plain");
    CHECK(telim::exporter::sanitizeExportFileName("Alice & Bob") ==
          "Alice__Bob");
    CHECK(telim::exporter::sanitizeExportFileName("a/b:c") == "abc");
    CHECK(telim::exporter::sanitizeExportFileName("") == "chat");
    CHECK(telim::exporter::sanitizeExportFileName("Chat-1_x.y") ==
          "Chat-1_x.y");
}

telim::exporter::ExportData sampleData() {
    telim::exporter::ExportData data;
    data.about = "Exported data <test>";
    data.personalInformation = "{\"name\":\"Me\"}";
    data.profilePictures = {"photos/pic1.jpg"};
    data.contacts = {"Alice — +1 555 0100"};
    data.frequentContacts = {"Bob — +1 555 0101"};
    data.sessions = {"Desktop — 2026-12-09"};
    telim::exporter::ExportChat chat;
    chat.id = -2;
    chat.name = "Alice";
    chat.type = "personal";
    ExportMessage m1;
    m1.id = 1;
    m1.date = 1765238400;
    m1.senderId = 7;
    m1.senderName = "Alice";
    m1.text = "Hello <world> & \"friends\"";
    ExportMessage m2;
    m2.id = 2;
    m2.date = 1765238460;
    m2.senderId = 0;
    m2.senderName = "Me";
    m2.text = "Reply";
    m2.mine = true;
    m2.replyToId = 1;
    m2.forwardedFrom = "Channel X";
    m2.mediaKind = "photo";
    m2.mediaPath = "photos/photo_2.jpg";
    m2.mediaSize = 12345;
    chat.messages = {m1, m2};
    data.chats = {chat};
    telim::exporter::ExportChat left;
    left.id = -9;
    left.name = "Old Group";
    left.type = "group";
    data.leftChats = {left};
    return data;
}

void testWriters() {
    telim::exporter::ExportData data = sampleData();
    std::string error;
    std::string jsonPath = "/tmp/telim-test-export/result.json";
    std::filesystem::remove_all("/tmp/telim-test-export");
    std::filesystem::create_directories("/tmp/telim-test-export");
    CHECK(telim::exporter::writeExportJson(jsonPath, data, error) == true);
    CHECK(error.empty());
    std::string json = readFile(jsonPath);
    CHECK(!json.empty());
    // Top-level keys in write order (export.md §4).
    size_t aboutPos = json.find("\"about\"");
    size_t chatsPos = json.find("\"chats\"");
    size_t leftPos = json.find("\"left_chats\"");
    size_t contactsPos = json.find("\"contacts\"");
    CHECK(aboutPos != std::string::npos);
    CHECK(chatsPos != std::string::npos);
    CHECK(leftPos != std::string::npos);
    CHECK(aboutPos < contactsPos && contactsPos < chatsPos &&
          chatsPos < leftPos);
    CHECK(json.find("\"personal_information\"") != std::string::npos);
    CHECK(json.find("\"profile_pictures\"") != std::string::npos);
    CHECK(json.find("\"sessions\"") != std::string::npos);
    CHECK(json.find("\"web_sessions\"") != std::string::npos);
    // JSON escaping: quotes are backslash-escaped; < > pass through
    // (JSON does not require escaping them).
    CHECK(json.find("Hello <world>") != std::string::npos);
    CHECK(json.find("\\\"friends\\\"") != std::string::npos);
    CHECK(json.find("Alice") != std::string::npos);
    CHECK(json.find("\"forwarded_from\":\"Channel X\"") != std::string::npos);
    CHECK(json.find("\"reply_to_message_id\":1") != std::string::npos);
    CHECK(json.find("\"media_type\":\"photo\"") != std::string::npos);
    CHECK(json.find("\"file\":\"photos/photo_2.jpg\"") != std::string::npos);
    CHECK(json.find("\"name\":\"Old Group\"") != std::string::npos);
    // HTML tree.
    std::string dir = "/tmp/telim-test-export/html";
    CHECK(telim::exporter::writeExportHtml(dir, data, error) == true);
    CHECK(error.empty());
    std::string index = readFile(dir + "/export_results.html");
    CHECK(index.find("export_results") == std::string::npos ||
          index.find("Exported Telegram data") != std::string::npos);
    CHECK(index.find("chats/Alice/messages.html") != std::string::npos);
    CHECK(index.find("(2 messages)") != std::string::npos);
    std::string messages = readFile(dir + "/chats/Alice/messages.html");
    CHECK(messages.find("Hello &lt;world&gt;") != std::string::npos);
    CHECK(messages.find("Forwarded from Channel X") != std::string::npos);
    CHECK(messages.find("In reply to message 1") != std::string::npos);
    CHECK(messages.find("photos/photo_2.jpg") != std::string::npos);
    CHECK(messages.find("<script>") == std::string::npos);
    // Unwritable path fails honestly.
    std::string badError;
    CHECK(telim::exporter::writeExportJson("/nonexistent-dir-xyz/result.json",
                                           data, badError) == false);
    CHECK(!badError.empty());
    std::filesystem::remove_all("/tmp/telim-test-export");
}

void testOutputDirAndDates() {
    ExportOptions o = telim::exporter::defaultExportOptions();
    CHECK(telim::exporter::exportOutputDir(o, "/home/u/Downloads") ==
          "/home/u/Downloads/Telegram Desktop");
    o.path = "/tmp/custom-export";
    CHECK(telim::exporter::exportOutputDir(o, "/home/u/Downloads") ==
          "/tmp/custom-export");
    int64_t d = 0;
    CHECK(telim::exporter::parseExportDate("2026-12-09", d) == true);
    CHECK(d > 0);
    CHECK(telim::exporter::parseExportDate("2026/12/09", d) == false);
    CHECK(telim::exporter::parseExportDate("2026-13-01", d) == false);
    CHECK(telim::exporter::parseExportDate("2026-12-32", d) == false);
    CHECK(telim::exporter::parseExportDate("", d) == false);
    CHECK(telim::exporter::parseExportDate("2013-08-01", d) == true);
    CHECK(telim::exporter::parseExportDate("2013-07-31", d) == false);
    CHECK(telim::exporter::parseExportDate("2100-01-01", d) == false);
    CHECK(telim::exporter::exportDateInRange(1375315200) == true);  // 2013-08-01
    CHECK(telim::exporter::exportDateInRange(1000000000) == false);
}

void testRunState() {
    using telim::exporter::ExportRunState;
    ExportRunState run;
    CHECK(run.step == ExportStep::Initializing);
    CHECK(run.progress() == 0.0f);
    CHECK(run.skipFileVisible(1000) == false);
    CHECK(telim::exporter::exportStepLabel(ExportStep::Dialogs) ==
          std::string("Chats"));
    CHECK(telim::exporter::exportStepLabel(ExportStep::Finished) ==
          std::string("Data export completed."));
    // Step order walk.
    int steps = 0;
    while (telim::exporter::advanceExportStep(run)) steps++;
    CHECK(run.step == ExportStep::Finished);
    CHECK(steps == 10);  // 11 steps in the full order, 10 advances
    CHECK(run.progress() == 1.0f);
    CHECK(telim::exporter::advanceExportStep(run) == false);  // terminal
    // Cancel: partial output stays (state only records the outcome).
    ExportRunState run2;
    run2.running = true;
    run2.step = ExportStep::Dialogs;
    run2.totalChats = 4;
    run2.doneChats = 1;
    float p = run2.progress();
    CHECK(p > 0.0f && p < 1.0f);
    telim::exporter::cancelExportRun(run2);
    CHECK(run2.step == ExportStep::Cancelled);
    CHECK(run2.running == false);
    CHECK(run2.progress() == 0.0f);
    CHECK(telim::exporter::advanceExportStep(run2) == false);
    // Skip-file link: appears 5 s after a file download starts.
    ExportRunState run3;
    run3.running = true;
    run3.currentFile = "big.mp4";
    run3.fileDownloadStartedAt = 1000;
    CHECK(run3.skipFileVisible(1004) == false);
    CHECK(run3.skipFileVisible(1005) == true);
    CHECK(run3.skipFileVisible(2000) == true);
    telim::exporter::skipExportFile(run3);
    CHECK(run3.skipRequested == true);
    CHECK(run3.currentFile.empty());
    CHECK(run3.skipFileVisible(2000) == false);
}

void testRequestsAndSeed() {
    telim::TdClient td;  // stub build: send() is a no-op, ids increment
    int64_t a = telim::exporter::requestChatHistory(td, -2, 0, 0, 100);
    int64_t b = telim::exporter::requestExportContacts(td);
    int64_t c = telim::exporter::requestExportSessions(td);
    int64_t d = telim::exporter::requestChatMessageByDate(td, -2, 1765238400);
    CHECK(a > 0 && b > 0 && c > 0 && d > 0);
    CHECK(a != b && b != c && c != d && a != d);
    telim::exporter::ExportState state;
    telim::exporter::seedMockExport(state);
    CHECK(state.scope == ExportScope::SingleChat);
    CHECK(state.options.singleChatId == -2);
    CHECK(state.options.singleChatTitle == "Alice");
    CHECK(state.run.totalChats == 1);
    CHECK(state.run.totalFiles == 1);
    CHECK(state.run.totalBytes == 1024 * 512);
}

}  // namespace

int main() {
    testSizeLimit();
    testOptions();
    testRangeAndInclusion();
    testEscaping();
    testWriters();
    testOutputDirAndDates();
    testRunState();
    testRequestsAndSeed();
    if (failures == 0) {
        std::printf("test_export: all %d checks passed\n", checks);
        return 0;
    }
    std::printf("test_export: %d FAILURES of %d checks\n", failures, checks);
    return 1;
}
