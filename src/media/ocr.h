// Telim — platform OCR for images (media viewer / editor).
//
// Behaviour reference: tdesktop `media/view/media_view_recognition_*`
// (review note ~/workspace/analysis/tdesktop-review/media.md §2.12):
// over a photo in the viewer, after the app recognises text in the
// image (OCR is done by the platform layer, outside media/). The
// recognised words are shown as selectable text over the photo; the
// user drags to select words/lines, then the viewer menu offers
// Translate / Show original / Copy selected. Translation is a
// separate provider and is NOT built here — this module is the
// recognition half only.
//
// There is no TDLib equivalent: OCR is platform work. On Linux the
// platform engine is Tesseract (tesseract-ocr), found at runtime —
// never linked, never required at build time, so a build without it
// still works and the UI says so honestly. If no engine is found,
// OcrState stays Unavailable and the panel says "OCR is not
// available in this build" — recognised text is NEVER faked, and no
// placeholder words are ever shown as if they were recognised.

#pragma once

#include <string>
#include <vector>

#include <cui/cui.h>

namespace telim::media {

// One recognised word with its bounding box in image pixels.
struct OcrWord {
    std::string text;
    int x = 0, y = 0, w = 0, h = 0;  // box in image pixels
    float confidence = 0;            // 0..100 (tesseract conf)
    int line = 0;                    // line number within the block
};

struct OcrResult {
    std::vector<OcrWord> words;
    // Plain text: words joined with spaces, lines joined with '\n'.
    std::string text() const;
    bool empty() const { return words.empty(); }
};

enum class OcrStatus {
    Idle,         // never run
    Unavailable,  // no OCR engine on this machine (honest, not an error)
    Running,      // a recognition run is in progress
    Done,         // words recognised (possibly zero words on a blank image)
    Failed,       // the engine ran and failed (see OcrState::error)
};

struct OcrState {
    OcrStatus status = OcrStatus::Idle;
    std::string engine;      // e.g. "tesseract 5.3.4" when found
    std::string error;       // failure / unavailability reason
    OcrResult result;
    std::string sourcePath;  // image the result belongs to
    bool panelOpen = false;
    // Recognition language (tesseract code, "eng" default) and the
    // languages the engine reports (see ocrAvailableLanguages). The
    // panel offers the reported list; when it is empty the panel
    // offers "eng" only.
    std::string lang = "eng";
    std::vector<std::string> languages;

    // One-line status for the viewer ("OCR unavailable", "Recognising…",
    // "12 words recognised", "OCR failed: …").
    std::string statusText() const;
};

// Probes for a usable OCR engine. Returns true and fills *enginePath
// (and *version, e.g. "tesseract 5.3.4") when a `tesseract` binary is
// found on PATH; false otherwise. No shell is used for the probe.
bool ocrEngineAvailable(std::string *enginePath = nullptr,
                        std::string *version = nullptr);

// Languages the engine reports (`tesseract --list-langs`), one code
// per entry ("eng", "fas", ...). "osd" is dropped: it is the
// orientation/script detector, not a text language, and recognising
// with it returns no words. Empty when no engine is found. No shell
// is used; the list is parsed, never trusted blindly.
std::vector<std::string> ocrAvailableLanguages();

// One fresh probe of everything the UI needs to say about the engine:
// binary, version and languages. This is the single probe
// implementation behind the startup check and the on-demand runs
// (startOcr re-probes the binary itself, so installing tesseract
// mid-session is picked up on the next run).
struct OcrEngineInfo {
    bool present = false;
    std::string path;     // binary path when found
    std::string version;  // e.g. "tesseract 5.3.4"
    std::vector<std::string> languages;  // from --list-langs
};
OcrEngineInfo ocrProbeEngine();

// The snapshot main() takes once at startup (ocrProbeEngine) and the
// viewer / Settings read to show engine state. Default-constructed
// (present == false) until main() sets it; tests set it explicitly.
// The snapshot is display-only — startOcr still re-probes, so the
// snapshot going stale can only ever show an out-of-date label, never
// fake recognised text.
void ocrSetStartupEngine(const OcrEngineInfo &info);
const OcrEngineInfo &ocrStartupEngine();

// Parses tesseract TSV output (level-5 rows are words). Pure function,
// unit-tested with canned TSV — no engine needed.
OcrResult parseTesseractTsv(const std::string &tsv);

// Runs recognition on a local image file (synchronous; fine for the
// small photos the viewer shows). Returns false with *error set when
// the engine is missing or the run fails. `lang` is a tesseract
// language code ("eng" default). Never fabricates words.
bool runOcrFile(const std::string &imagePath, OcrResult &out,
                std::string &error, const std::string &lang = "eng");

// Runs recognition and fills `st` (Idle -> Running -> Done / Failed /
// Unavailable). The panel is opened by the caller.
void startOcr(OcrState &st, const std::string &imagePath,
              const std::string &lang = "eng");

// Draws the OCR result panel (dialog): engine line (version when
// present, install hint when absent), language picker (the languages
// the engine reports, "eng" only when it reports none), status line,
// recognised text (copyable via the Copy button, which uses the
// system clipboard), per-word list with confidence. When the engine
// is unavailable the panel says so and offers nothing fake. Picking
// another language re-runs recognition on the same image. Returns
// true when the panel was closed this frame.
bool drawOcrPanel(cui_ctx *ui, OcrState &st);

}  // namespace telim::media
