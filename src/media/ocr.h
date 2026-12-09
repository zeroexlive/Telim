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

    // One-line status for the viewer ("OCR unavailable", "Recognising…",
    // "12 words recognised", "OCR failed: …").
    std::string statusText() const;
};

// Probes for a usable OCR engine. Returns true and fills *enginePath
// (and *version, e.g. "tesseract 5.3.4") when a `tesseract` binary is
// found on PATH; false otherwise. No shell is used for the probe.
bool ocrEngineAvailable(std::string *enginePath = nullptr,
                        std::string *version = nullptr);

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

// Draws the OCR result panel (dialog): status line, recognised text
// (copyable via the Copy button, which uses the system clipboard),
// per-word list with confidence. When the engine is unavailable the
// panel says so and offers nothing fake. Returns true when the panel
// was closed this frame.
bool drawOcrPanel(cui_ctx *ui, OcrState &st);

}  // namespace telim::media
