// Telim photo editor — crop / rotate / flip / enhance / paint scene.
//
// Fresh Telim code on CUI v1.5.0. Telegram Desktop's editor/ is a behaviour
// reference only (GPLv3): no tdesktop code is used here; where the review
// note (~/workspace/analysis/tdesktop-review/editor.md) could not verify a
// detail, that is marked UNVERIFIED in a comment.
//
// The module works purely on RGBA buffers supplied by the caller: no file
// IO, no FFmpeg, no TDLib. The caller opens the editor with
// makeEditorState() / makeProfilePhotoState(), calls drawPhotoEditor()
// every frame, and reads the outcome from EditorState (finished / ok /
// result / resultMods). applyModifications() is the pure pipeline the
// caller can also use headlessly.
//
// Pipeline order (editor.md §4.1): (1) enhance, (2) paint bake (onto the
// expanded canvas when the crop extends past the photo), (3) crop (or
// canvas expand filled with the dominant colour), (4) flip then rotate,
// (5) canvas fill with the dominant colour.
//
// Deferred (out of scope for this module — see the report): video
// cover/quality re-encode beyond trim, animated/GIF export (incl.
// the 10 MB GIF gate — the gate itself lives in editor_timelines.h),
// link / location / weather / reaction / message scene items,
// round-video recording (needs the calls capture stack). Video and
// audio timelines are built (ui/editor_timelines.h) and wired into
// EditorState below.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <cui/cui.h>
#include <cui/cui_icons.h>

#include "ui/editor_timelines.h"

namespace telim::editor {

// ---------------------------------------------------------------------------
// Image
// ---------------------------------------------------------------------------

// RGBA8, tightly packed, row-major, top-left origin.
struct Image {
    int w = 0;
    int h = 0;
    std::vector<uint8_t> rgba;  // size w*h*4 when valid
};

struct Rgb {
    uint8_t r = 0, g = 0, b = 0, a = 255;
};

struct RectF {
    float x = 0, y = 0, w = 0, h = 0;
};

inline bool imageValid(const Image &im) {
    return im.w > 0 && im.h > 0 &&
           im.rgba.size() == (size_t)im.w * (size_t)im.h * 4;
}

// Most frequent RGB triplet (alpha ignored); first-seen wins ties.
// Used for the canvas-expand / canvas-fill colour (editor.md §4.1 step 5).
Rgb dominantColor(const Image &im);

// ---------------------------------------------------------------------------
// Enums
// ---------------------------------------------------------------------------

enum class EditorMode { Transform, Paint };

enum class CropRatio {
    Original,  // the image's own ratio
    Square,    // 1:1
    Ratio3_2,  // 3:2
    Ratio16_9, // 16:9
    Ratio3_4,  // 3:4
    Ratio9_16, // 9:16
    Free,      // ratio 0 = unlocked
};

enum class PaintTool { Pen, Arrow, Marker, Blur, Eraser };

enum class TextStyle { Framed, SemiTransparent, Plain, Opaque };
enum class Typeface { Default, Italic, Serif, Condensed, Monospace };
enum class TextAlign { Center, Left, Right };

enum class ShapeKind { Circle, Rectangle, Star, Bubble, Arrow };

// Scene item kinds implemented in this module. Story-only kinds from the
// review note (Link, Location, Weather, Reaction, Message, Video, Canvas,
// Animated) are NOT in scope — see the TODO markers in editor.cpp.
enum class ItemKind { Line, Text, Shape, Sticker };

// The 10 fixed palette colours (editor.md §2.4), in palette order.
inline const Rgb kPalette[10] = {
    {0, 0, 0, 255},        // black
    {255, 255, 255, 255},  // white
    {234, 39, 57, 255},    // red
    {252, 150, 77, 255},   // orange
    {252, 222, 101, 255},  // yellow
    {128, 200, 100, 255},  // green
    {73, 197, 237, 255},   // light blue
    {48, 81, 227, 255},    // dark blue
    {219, 58, 210, 255},   // purple
    {255, 114, 169, 255},  // pink
};

// Default brush colour per tool (editor.md §2.4): Pen red, Arrow orange,
// Marker yellow, Eraser and Blur black.
Rgb defaultToolColor(PaintTool tool);
float defaultToolSize(PaintTool tool);  // as a ratio of the short side

// ---------------------------------------------------------------------------
// Paint scene
// ---------------------------------------------------------------------------

// One persistent scene item. Placement is normalised to the *original*
// image: cx/cy in 0..1 of the image width/height, scale as a ratio of the
// image short side. Rotation is degrees clockwise, flip mirrors the item
// horizontally about its centre. Points of a Line are normalised pairs
// (x0,y0,x1,y1,...) in the same original-image space.
struct SceneItem {
    int id = 0;
    ItemKind kind = ItemKind::Line;
    float cx = 0.5f, cy = 0.5f;  // centre, normalised
    float scale = 0.25f;         // bounding size / short side
    float rotation = 0;          // degrees clockwise
    bool flipped = false;
    Rgb color{234, 39, 57, 255};
    float size = 0.03f;  // brush / stroke width, ratio of short side
    PaintTool tool = PaintTool::Pen;  // Line only

    // Line: normalised polyline points (x,y pairs).
    std::vector<float> points;

    // Text: content + presentation.
    std::string text;
    TextStyle textStyle = TextStyle::Framed;
    Typeface typeface = Typeface::Default;
    TextAlign align = TextAlign::Center;

    // Shape: kind + fill.
    ShapeKind shape = ShapeKind::Circle;
    bool filled = false;

    // Sticker: pasted RGBA supplied by the caller.
    Image sticker;
};

struct Scene {
    std::vector<SceneItem> items;
    int nextId = 1;
    int selectedId = 0;  // 0 = no selection

    bool empty() const { return items.empty(); }
    const SceneItem *find(int id) const;
    SceneItem *find(int id);
    // Appends with a fresh id; returns the id.
    int add(SceneItem item);
    bool remove(int id);
    // Clones the item with a fresh id, nudged +0.03 in x/y; returns new id.
    int duplicate(int id);
    bool move(int id, float dx, float dy);  // normalised delta
    bool flipItem(int id);                   // mirrors the item
    bool raise(int id);                      // one step toward the top (later = on top)
    bool lower(int id);                      // one step toward the bottom
    void clear();
};

// JSON serialisation of a Scene. Telim's own fresh format (not tdesktop's):
// {"version":1,"nextId":N,"selectedId":M,"items":[{...}]}. Sticker pixels
// are NOT serialised (a draft restores the placement, the caller re-supplies
// the sticker image); deserializeScene leaves sticker empty in that case.
std::string serializeScene(const Scene &scene);
bool deserializeScene(const std::string &json, Scene &out);

// ---------------------------------------------------------------------------
// Undo / redo
// ---------------------------------------------------------------------------

// Snapshot stack over whole scenes. Depth cap: 50 snapshots.
// UNVERIFIED in the review note (editor.md §6.4): tdesktop's limit was not
// found by grep, so 50 is a Telim choice, not a ported constant.
class UndoStack {
public:
    static constexpr int kMaxDepth = 50;
    void push(const Scene &scene);  // records a state; clears the redo tail
    bool undo(Scene &scene);
    bool redo(Scene &scene);
    bool canUndo() const { return index_ > 0; }
    bool canRedo() const { return index_ + 1 < (int)snapshots_.size(); }
    void clear();
    int depth() const { return (int)snapshots_.size(); }

private:
    std::vector<Scene> snapshots_;
    int index_ = -1;  // index of the current snapshot
};

// ---------------------------------------------------------------------------
// PhotoModifications — the whole result (editor.md §4.1)
// ---------------------------------------------------------------------------

struct PhotoModifications {
    int angle = 0;      // 0 / 90 / 180 / 270, clockwise, +90 per Rotate click
    bool flipped = false;  // mirror horizontal
    bool hasCrop = false;  // false = whole image
    RectF crop{};          // in ORIGINAL-image coordinates; may extend past
                           // the photo (canvas expand)
    int enhance = 0;       // 0..100, wheel-only (no slider, editor.md §4.2)
    int profilePhotoTargetPx = 0;  // 640 for profile-photo mode, else 0
    bool hasAudio = false;         // scene audio track present (not built here)
    Scene scene;                   // paint scene
};

// True when nothing is non-default and the scene holds no item/audio
// (editor.md §4.1 / photo_editor_common.cpp:314 behaviour).
bool isEmpty(const PhotoModifications &mods);

// ---------------------------------------------------------------------------
// Geometry — crop / flip / rotate conversions
// ---------------------------------------------------------------------------

// Displayed (post flip+rotate) dimensions of an image.
void displayedSize(int w, int h, int angle, bool flipped, int &outW, int &outH);

// Point transforms, in pixel coordinates. Flip is applied first, then the
// clockwise rotation, matching the pipeline order (editor.md §2.3).
void pointOriginalToDisplayed(float x, float y, int w, int h, int angle,
                              bool flipped, float &outX, float &outY);
void pointDisplayedToOriginal(float x, float y, int w, int h, int angle,
                              bool flipped, float &outX, float &outY);
// Axis-aligned rect conversions (flip/rotate by multiples of 90 keep rects
// axis-aligned). Rects are in pixel coordinates of the named space.
RectF cropOriginalToDisplayed(const RectF &crop, int w, int h, int angle,
                              bool flipped);
RectF cropDisplayedToOriginal(const RectF &crop, int w, int h, int angle,
                              bool flipped);

// Largest centred rect of the requested ratio inside a w x h image.
// Free returns the whole image; Original returns the whole image.
RectF cropRectForAspect(int w, int h, CropRatio ratio);
// width/height ratio for a CropRatio (0 = free). `imageRatio` is w/h.
float ratioValue(CropRatio ratio, float imageRatio);

// ---------------------------------------------------------------------------
// Pipeline
// ---------------------------------------------------------------------------

// Tiled histogram equalisation (editor.md §4.2): 4x4 tiles, 256-level
// histogram of the per-pixel max channel, clipped at 1.25x the tile
// average with the excess redistributed, blended by amount/100.
// amount 0 returns an exact copy (identity).
Image applyEnhance(const Image &im, int amount);

// Renders the scene onto `dst` (same size as the paint canvas). Item
// coordinates are normalised to the ORIGINAL image; `offsetX/Y` shifts
// them into canvas space (negative crop origin when the canvas is
// expanded). `src` is the pre-paint image used by the Eraser (it restores
// original pixels); pass dst itself when no eraser restore is needed.
// `origW/origH` are the original image dimensions the normalisation uses.
void bakeScene(Image &dst, const Image &src, const Scene &scene, int origW,
               int origH, int offsetX, int offsetY);

// Full pipeline, in the §4.1 order. Pure function.
Image applyModifications(const Image &im, const PhotoModifications &mods);

// ---------------------------------------------------------------------------
// Editor state + draw function
// ---------------------------------------------------------------------------

// Caption length cap for story mode (editor.md §2.7; the note cites the
// story-caption Premium limit without a number — 2000 is a Telim cap).
inline constexpr int kStoryCaptionCap = 2000;
// Self-destruct periods offered in story mode (editor.md §2.7).
inline constexpr int kStoryPeriods[4] = {6, 12, 24, 48};
inline constexpr int kStoryDefaultPeriodHours = 24;
// Profile-photo target (editor.md §2.6).
inline constexpr int kProfilePhotoSize = 640;

struct EditorState {
    // Input (set by the factory functions; caller keeps it alive).
    Image input;

    // Outcome — the caller reads these after drawPhotoEditor() returns true.
    bool finished = false;  // Done or Cancel was chosen
    bool ok = false;        // true = Done, false = Cancel
    bool saved = false;     // a Save fired at least once (layer stayed open)
    int saveCount = 0;
    PhotoModifications resultMods;
    Image result;

    // Modes / options.
    EditorMode mode = EditorMode::Transform;
    bool storyMode = false;
    bool profilePhoto = false;
    bool hasSaveButton = false;

    // Working modifications (Transform mode edits these directly).
    PhotoModifications mods;

    // Paint draft: edited in Paint mode, committed to mods.scene on Done,
    // discarded on Cancel (editor.md §2.2).
    Scene paintDraft;
    UndoStack undo;

    // Brush / tool state. Each tool remembers its own colour and size.
    PaintTool tool = PaintTool::Pen;
    Rgb toolColor[5] = {defaultToolColor(PaintTool::Pen),
                        defaultToolColor(PaintTool::Arrow),
                        defaultToolColor(PaintTool::Marker),
                        defaultToolColor(PaintTool::Blur),
                        defaultToolColor(PaintTool::Eraser)};
    float toolSize[5] = {defaultToolSize(PaintTool::Pen),
                         defaultToolSize(PaintTool::Arrow),
                         defaultToolSize(PaintTool::Marker),
                         defaultToolSize(PaintTool::Blur),
                         defaultToolSize(PaintTool::Eraser)};

    // Shapes.
    bool shapeFilled = false;  // persisted in the state (editor.md §3.2)
    ShapeKind armedShape = ShapeKind::Circle;
    bool shapeArmed = false;

    // Paint panels / popups.
    bool stickersOpen = false;
    bool legendOpen = false;
    bool pickerOpen = false;  // custom-colour picker (Paint mode only)
    bool textEditing = false;
    char textBuf[512] = {0};
    int editingItemId = 0;

    // Caller-supplied sticker RGBA: Stickers inserts a Sticker item from
    // this image. The caller sets it before opening / while open.
    Image stickerRgba;
    bool hasStickerRgba = false;

    // Story caption bar (storyMode only).
    char caption[kStoryCaptionCap + 1] = {0};
    int selfDestructHours = kStoryDefaultPeriodHours;
    // TODO(P3): round-video recording — needs the calls capture stack
    // (editor.md §4.6); not faked here. No round-record button is shown.

    // Timelines (editor.md §2.11; ui/editor_timelines.h). Set by
    // makeVideoEditorState(): a video timeline (clip strip, playhead,
    // trim in/out, seek) and, when the source has audio, an audio
    // timeline (waveform strip, volume keyframes, mute). The trim is
    // exported by the caller via exportTrimmedVideo /
    // exportTrimmedAudioWav — see EditorState::videoResult.
    VideoTimeline videoTimeline;
    AudioTimeline audioTimeline;
    bool hasVideo = false;
    bool hasAudio = false;
    int64_t videoSourceBytes = 0;  // for the 10 MB GIF gate
    // Snapshot of the video timeline at Done/Save (empty when no video).
    VideoModifications videoResult;
    bool videoTrimChanged() const {
        return hasVideo && videoTimeline.isTrimmed();
    }

    // Transform state.
    CropRatio ratio = CropRatio::Original;

    // --- internal (draw function only) ---
    bool initialised = false;
    cui_texture tex = 0;
    Image displayImage;   // enhanced + paint-baked + flip/rotated preview
    int displayW = 0, displayH = 0;
    RectF cropDisplayed{};  // crop in displayed-image pixels (for the cropper)
    bool previewDirty = true;
    float enhanceIndicatorSecs = 0;  // >0 while the enhance value is shown
    cui_rect canvasRect{0, 0, 0, 0};  // last frame's canvas rect (wheel region)
    bool painting = false;
    int strokeItemId = 0;
    float lastNormX = 0, lastNormY = 0;
    bool shapeDragging = false;
    float dragStartX = 0, dragStartY = 0, dragCurX = 0, dragCurY = 0;
    bool dragMovedSelection = false;
    int dragItemId = 0;
};

// Factories. makeProfilePhotoState() fixes a square crop and records the
// 640 px target (editor.md §2.6); the cropper is used with aspect 1 and
// the round mask off. makeVideoEditorState() builds the video-editor
// state (editor.md §2.5): the first frame as the canvas image plus the
// video/audio timelines (duration in seconds, waveform peaks for the
// audio strip, source size for the GIF gate).
EditorState makeEditorState(const Image &input);
EditorState makeProfilePhotoState(const Image &input);
EditorState makeVideoEditorState(const Image &input, double durationSeconds,
                                 const std::vector<float> &audioPeaks,
                                 int64_t sourceBytes = 0);

// Full-screen layer. Call every frame while the editor is open. Returns
// true when the editor finished (Done or Cancel); the caller then reads
// st.finished / st.ok / st.result / st.resultMods. Never sends anything.
bool drawPhotoEditor(cui_ctx *ui, EditorState &st);

// Releases the preview texture held by the state (also done on finish).
void destroyEditorTextures(cui_ctx *ui, EditorState &st);

}  // namespace telim::editor
