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
            return "OCR is not available in this build: " +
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

bool runOcrFile(const std::string &imagePath, OcrResult &out,
                std::string &error, const std::string &lang) {
    std::string bin;
    if (!ocrEngineAvailable(&bin, nullptr)) {
        error = "no tesseract binary was found on PATH "
                "(install tesseract-ocr to enable OCR)";
        return false;
    }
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
    if (!ocrEngineAvailable(nullptr, &st.engine)) {
        st.status = OcrStatus::Unavailable;
        st.error = "no tesseract binary was found on PATH "
                   "(install tesseract-ocr to enable OCR)";
        return;
    }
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
