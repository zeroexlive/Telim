// Telim — platform OCR (implementation). Fresh code; tdesktop's
// media/view/media_view_recognition_* is a behaviour reference only
// (see ocr.h). The engine is driven through a pipe, never linked:
// the binary is located on PATH and invoked with a shell-quoted
// local path. The path is the only variable part of the command and
// is single-quote escaped, so a crafted filename cannot inject a
// second command.

#include "media/ocr.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <sstream>

namespace telim::media {

namespace {

// Split a string on a delimiter (no empty trailing field handling
// needed — TSV rows always end with the text field).
std::vector<std::string> splitTabs(const std::string &s) {
    std::vector<std::string> out;
    size_t start = 0;
    while (true) {
        size_t pos = s.find('\t', start);
        if (pos == std::string::npos) {
            out.push_back(s.substr(start));
            break;
        }
        out.push_back(s.substr(start, pos - start));
        start = pos + 1;
    }
    return out;
}

int toInt(const std::string &s, int fallback = 0) {
    try {
        return std::stoi(s);
    } catch (...) {
        return fallback;
    }
}

float toFloat(const std::string &s, float fallback = 0) {
    try {
        return std::stof(s);
    } catch (...) {
        return fallback;
    }
}

// Single-quote a path for /bin/sh: ' -> '\'' (close, escaped quote,
// reopen). The result is safe to embed in a popen() command.
std::string shellQuote(const std::string &path) {
    std::string out = "'";
    for (char c : path) {
        if (c == '\'')
            out += "'\\''";
        else
            out += c;
    }
    out += "'";
    return out;
}

// Tessdata fallback for the extracted .deb install (see README §OCR):
// the noble tesseract binary is compiled with prefix /usr, so it
// looks for language data under /usr/share/tesseract-ocr/5/tessdata.
// When the .debs are stage-extracted into /usr/local instead (the
// sandbox has no working apt install — see the restore script in
// ~/workspace/telim/tesseract-restore/), the data lives under
// /usr/local/share/tesseract-ocr/5/tessdata and tesseract finds zero
// languages unless TESSDATA_PREFIX points there. A system install at
// /usr needs nothing, so this only sets the variable when it is
// unset AND the /usr/local data dir actually exists. It never points
// at a directory without traineddata, and never overrides an
// explicitly set TESSDATA_PREFIX.
void ensureTessdataPrefix() {
    const char *cur = std::getenv("TESSDATA_PREFIX");
    if (cur && *cur) return;
    static const char *kLocalTessdata =
        "/usr/local/share/tesseract-ocr/5/tessdata";
    std::error_code ec;
    if (std::filesystem::is_regular_file(
            std::filesystem::path(kLocalTessdata) / "eng.traineddata", ec))
        ::setenv("TESSDATA_PREFIX", kLocalTessdata, 1);
}

// Runs `tesseract --version` and returns its first line, or "".
std::string tesseractVersion(const std::string &bin) {
    std::string cmd = shellQuote(bin) + " --version 2>/dev/null";
    FILE *f = popen(cmd.c_str(), "r");
    if (!f) return "";
    char buf[256];
    std::string first;
    if (std::fgets(buf, sizeof buf, f)) {
        first = buf;
        while (!first.empty() &&
               (first.back() == '\n' || first.back() == '\r'))
            first.pop_back();
    }
    pclose(f);
    return first;
}

}  // namespace

std::string OcrResult::text() const {
    std::string out;
    int lastLine = -1;
    for (const auto &w : words) {
        if (w.text.empty()) continue;
        if (lastLine >= 0 && w.line != lastLine) out += '\n';
        else if (!out.empty() && out.back() != '\n')
            out += ' ';
        out += w.text;
        lastLine = w.line;
    }
    return out;
}

std::string OcrState::statusText() const {
    switch (status) {
        case OcrStatus::Idle: return "OCR has not run on this image.";
        case OcrStatus::Unavailable:
            return "OCR is not available: " +
                   (error.empty() ? std::string("no OCR engine was found.")
                                  : error);
        case OcrStatus::Running: return "Recognising text…";
        case OcrStatus::Done: {
            char buf[64];
            std::snprintf(buf, sizeof buf, "%d word%s recognised",
                          (int)result.words.size(),
                          result.words.size() == 1 ? "" : "s");
            return buf;
        }
        case OcrStatus::Failed:
            return "OCR failed: " + error;
    }
    return "";
}

bool ocrEngineAvailable(std::string *enginePath, std::string *version) {
    const char *pathEnv = std::getenv("PATH");
    if (!pathEnv) return false;
    std::string path = pathEnv;
    size_t start = 0;
    while (start <= path.size()) {
        size_t pos = path.find(':', start);
        std::string dir = path.substr(
            start, pos == std::string::npos ? std::string::npos : pos - start);
        if (dir.empty()) dir = ".";
        std::filesystem::path cand =
            std::filesystem::path(dir) / "tesseract";
        std::error_code ec;
        if (std::filesystem::is_regular_file(cand, ec) &&
            (std::filesystem::status(cand, ec).permissions() &
             std::filesystem::perms::owner_exec) !=
                std::filesystem::perms::none) {
            if (enginePath) *enginePath = cand.string();
            if (version) *version = tesseractVersion(cand.string());
            return true;
        }
        if (pos == std::string::npos) break;
        start = pos + 1;
    }
    return false;
}

OcrResult parseTesseractTsv(const std::string &tsv) {
    OcrResult result;
    std::istringstream in(tsv);
    std::string line;
    bool first = true;
    int lineNo = 0;
    int lastBlock = -1, lastPar = -1, lastLine = -1;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (first) {
            first = false;  // header row
            continue;
        }
        if (line.empty()) continue;
        std::vector<std::string> f = splitTabs(line);
        // level, page_num, block_num, par_num, line_num, word_num,
        // left, top, width, height, conf, text
        if (f.size() < 12) continue;
        if (toInt(f[0]) != 5) continue;  // level 5 = word
        OcrWord w;
        int block = toInt(f[2]), par = toInt(f[3]), ln = toInt(f[4]);
        if (block != lastBlock || par != lastPar || ln != lastLine) {
            lineNo++;
            lastBlock = block;
            lastPar = par;
            lastLine = ln;
        }
        w.x = toInt(f[6]);
        w.y = toInt(f[7]);
        w.w = toInt(f[8]);
        w.h = toInt(f[9]);
        w.confidence = toFloat(f[10]);
        w.text = f[11];
        w.line = lineNo;
        if (!w.text.empty()) result.words.push_back(std::move(w));
    }
    return result;
}

std::vector<std::string> ocrAvailableLanguages() {
    std::string bin;
    if (!ocrEngineAvailable(&bin, nullptr)) return {};
    ensureTessdataPrefix();
    // `tesseract --list-langs` prints one language per line after a
    // header ("List of available languages in ... (N):"). The list
    // goes to stdout; errors go to stderr and are discarded.
    std::string cmd = shellQuote(bin) + " --list-langs 2>/dev/null";
    FILE *f = popen(cmd.c_str(), "r");
    if (!f) return {};
    std::vector<std::string> langs;
    char buf[256];
    bool first = true;
    while (std::fgets(buf, sizeof buf, f)) {
        std::string line = buf;
        while (!line.empty() &&
               (line.back() == '\n' || line.back() == '\r'))
            line.pop_back();
        if (first) {
            first = false;  // header line, not a language
            continue;
        }
        // Trim surrounding whitespace; skip blanks.
        size_t b = line.find_first_not_of(" \t");
        if (b == std::string::npos) continue;
        size_t e = line.find_last_not_of(" \t");
        line = line.substr(b, e - b + 1);
        // "osd" is the orientation/script detector, not a text
        // language — recognising with it returns no words.
        if (line == "osd") continue;
        langs.push_back(line);
    }
    pclose(f);
    return langs;
}

OcrEngineInfo ocrProbeEngine() {
    OcrEngineInfo info;
    if (!ocrEngineAvailable(&info.path, &info.version)) return info;
    info.present = true;
    info.languages = ocrAvailableLanguages();
    return info;
}

namespace {
// The startup snapshot. A plain static: main() sets it once, the
// viewer / Settings only read it. No synchronisation needed —
// Telim's UI runs on one thread.
OcrEngineInfo g_startupEngine;
}  // namespace

void ocrSetStartupEngine(const OcrEngineInfo &info) {
    g_startupEngine = info;
}

const OcrEngineInfo &ocrStartupEngine() { return g_startupEngine; }

bool runOcrFile(const std::string &imagePath, OcrResult &out,
                std::string &error, const std::string &lang) {
    std::string bin;
    if (!ocrEngineAvailable(&bin, nullptr)) {
        error = "no tesseract binary was found on PATH "
                "(install tesseract-ocr to enable OCR)";
        return false;
    }
    ensureTessdataPrefix();
    std::error_code ec;
    if (!std::filesystem::is_regular_file(imagePath, ec)) {
        error = "image file not found: " + imagePath;
        return false;
    }
    // TSV to stdout: level-5 rows carry the words and their boxes.
    std::string cmd = shellQuote(bin) + " " + shellQuote(imagePath) +
                      " stdout --psm 6 -l " + shellQuote(lang) +
                      " tsv 2>/dev/null";
    FILE *f = popen(cmd.c_str(), "r");
    if (!f) {
        error = "could not start the OCR engine";
        return false;
    }
    std::string tsv;
    char buf[4096];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0)
        tsv.append(buf, n);
    int rc = pclose(f);
    if (rc != 0) {
        error = "the OCR engine exited with an error";
        return false;
    }
    out = parseTesseractTsv(tsv);
    return true;
}

void startOcr(OcrState &st, const std::string &imagePath,
              const std::string &lang) {
    st.sourcePath = imagePath;
    st.result = OcrResult{};
    st.error.clear();
    st.lang = lang;
    if (!ocrEngineAvailable(nullptr, &st.engine)) {
        st.status = OcrStatus::Unavailable;
        st.error = "no tesseract binary was found on PATH "
                   "(install tesseract-ocr to enable OCR)";
        return;
    }
    // Fill the language list on the first run (the panel offers it);
    // a caller that already set languages keeps its list.
    if (st.languages.empty()) st.languages = ocrAvailableLanguages();
    st.status = OcrStatus::Running;
    OcrResult out;
    std::string err;
    if (runOcrFile(imagePath, out, err, lang)) {
        st.result = std::move(out);
        st.status = OcrStatus::Done;
    } else {
        st.status = OcrStatus::Failed;
        st.error = err;
    }
}

bool drawOcrPanel(cui_ctx *ui, OcrState &st) {
    if (!st.panelOpen) return false;
    bool open = true;
    cui_dialog_opts dopts{};
    if (!cui_dialog_begin(ui, "Recognised text", &open, &dopts)) {
        if (!open) st.panelOpen = false;
        return !open;
    }
    {
        cui_text_opts to{};
        to.font = CUI_FONT_BODY;
        to.size = 13;
        to.color = CUI_COLOR_TEXT_SECONDARY;
        cui_text_ex(ui, st.statusText().c_str(), &to);
    }
    // Engine line: version when present, so the panel proves which
    // engine recognised the text; the Unavailable branch below
    // carries the install hint instead.
    if (st.status != OcrStatus::Unavailable && !st.engine.empty()) {
        cui_text_opts to{};
        to.font = CUI_FONT_BODY;
        to.size = 13;
        to.color = CUI_COLOR_TEXT_SECONDARY;
        std::string line = "Engine: " + st.engine;
        cui_text_ex(ui, line.c_str(), &to);
    }
    // Language picker (media.md §2.12 has no language control of its
    // own — tdesktop recognises in the chat language; Telim offers
    // the languages this engine reports). Picking another language
    // re-runs recognition on the same image. Offered only while an
    // engine is present; without one the panel is the install hint.
    if (st.status != OcrStatus::Unavailable) {
        std::vector<std::string> langs = st.languages;
        if (langs.empty()) langs.push_back("eng");
        std::vector<const char *> items;
        items.reserve(langs.size());
        for (const auto &l : langs) items.push_back(l.c_str());
        int langIdx = 0;
        for (int i = 0; i < (int)langs.size(); i++)
            if (langs[(size_t)i] == st.lang) langIdx = i;
        if (cui_select_ex(ui, "ocr-language", items.data(),
                          (int)items.size(), &langIdx, nullptr)) {
            std::string picked = langs[(size_t)langIdx];
            if (picked != st.lang && !st.sourcePath.empty())
                startOcr(st, st.sourcePath, picked);
        }
    }
    if (st.status == OcrStatus::Unavailable) {
        cui_text_opts to{};
        to.font = CUI_FONT_BODY;
        to.size = 13;
        to.color = CUI_COLOR_FOREGROUND;
        cui_text_ex(ui,
                    "Install the tesseract-ocr package to enable text "
                    "recognition on this machine. No text is shown "
                    "until a real engine recognises it.",
                    &to);
        cui_text_opts ho{};
        ho.font = CUI_FONT_BODY;
        ho.size = 13;
        ho.color = CUI_COLOR_TEXT_SECONDARY;
        cui_text_ex(ui,
                    "Linux: sudo apt install tesseract-ocr "
                    "tesseract-ocr-eng — macOS: brew install tesseract "
                    "— Windows: UB Mannheim installer. See the README "
                    "(OCR section) for the full list.",
                    &to);
    } else if (st.status == OcrStatus::Done) {
        if (st.result.empty()) {
            cui_text_opts to{};
            to.font = CUI_FONT_BODY;
            to.size = 13;
            to.color = CUI_COLOR_FOREGROUND;
            cui_text_ex(ui, "No text was recognised in this image.", &to);
        } else {
            // Copyable recognised text (media.md §2.12: Copy selected).
            cui_text_opts to{};
            to.font = CUI_FONT_BODY;
            to.size = 14;
            to.color = CUI_COLOR_FOREGROUND;
            to.width = CUI_PX(480);
            cui_text_ex(ui, st.result.text().c_str(), &to);
            cui_button_opts bo{};
            if (cui_button_ex(ui, "Copy text", &bo)) {
                cui_set_clipboard_text(ui, st.result.text().c_str());
                cui_toast_ex(ui, "Recognised text copied", nullptr);
            }
            // Per-word list with confidence, in reading order.
            for (const auto &w : st.result.words) {
                char buf[256];
                std::snprintf(buf, sizeof buf, "%s  (%.0f%%)",
                              w.text.c_str(), w.confidence);
                cui_text_opts wo{};
                wo.font = CUI_FONT_BODY;
                wo.size = 12;
                wo.color = CUI_COLOR_TEXT_SECONDARY;
                cui_text_ex(ui, buf, &wo);
            }
        }
    } else if (st.status == OcrStatus::Failed) {
        cui_text_opts to{};
        to.font = CUI_FONT_BODY;
        to.size = 13;
        to.color = CUI_COLOR_FOREGROUND;
        cui_text_ex(ui, st.error.c_str(), &to);
    }
    cui_dialog_end(ui);
    if (!open) {
        st.panelOpen = false;
        return true;
    }
    return false;
}

}  // namespace telim::media
