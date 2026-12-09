// Photo editor tests: pure logic only, no display and no CUI calls at
// runtime (drawPhotoEditor is not exercised here; it needs a cui_ctx).
// The test binary still links editor.cpp, which references CUI, so link
// the built CUI static lib.
// Compile: g++ -std=c++17 -Wall -Wextra -I src -I build/_deps/cui-src/include
//          tests/test_editor.cpp src/ui/editor.cpp
//          build/_deps/cui-build/libcui.a -o /tmp/test_editor && /tmp/test_editor
// (run from ~/workspace/telim/Telim)

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "ui/editor.h"

static int failures = 0;
static int checks = 0;
#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } \
} while (0)

namespace {

using telim::editor::CropRatio;
using telim::editor::EditorMode;
using telim::editor::Image;
using telim::editor::ItemKind;
using telim::editor::PaintTool;
using telim::editor::PhotoModifications;
using telim::editor::RectF;
using telim::editor::Rgb;
using telim::editor::Scene;
using telim::editor::SceneItem;
using telim::editor::ShapeKind;
using telim::editor::UndoStack;

// w x h image, pixel (x,y) = (x*40, y*40, 128, 255) — every pixel distinct.
Image gradient(int w, int h) {
    Image im;
    im.w = w;
    im.h = h;
    im.rgba.resize((size_t)w * h * 4);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            size_t o = ((size_t)y * w + x) * 4;
            im.rgba[o] = (uint8_t)(x * 40);
            im.rgba[o + 1] = (uint8_t)(y * 40);
            im.rgba[o + 2] = 128;
            im.rgba[o + 3] = 255;
        }
    return im;
}

Image solid(int w, int h, uint8_t r, uint8_t g, uint8_t b) {
    Image im;
    im.w = w;
    im.h = h;
    im.rgba.assign((size_t)w * h * 4, 0);
    for (size_t i = 0; i < im.rgba.size(); i += 4) {
        im.rgba[i] = r;
        im.rgba[i + 1] = g;
        im.rgba[i + 2] = b;
        im.rgba[i + 3] = 255;
    }
    return im;
}

Rgb px(const Image &im, int x, int y) {
    size_t o = ((size_t)y * im.w + x) * 4;
    return Rgb{im.rgba[o], im.rgba[o + 1], im.rgba[o + 2], im.rgba[o + 3]};
}

bool sameImage(const Image &a, const Image &b) {
    return a.w == b.w && a.h == b.h && a.rgba == b.rgba;
}

bool nearF(float a, float b, float eps = 0.001f) {
    return std::fabs(a - b) < eps;
}

}  // namespace

int main() {
    using namespace telim::editor;

    // ---------------------------------------------------------- dominant colour
    {
        Image im = solid(4, 4, 10, 20, 30);
        // One different pixel must not win over 15 identical ones.
        im.rgba[0] = 200;
        im.rgba[1] = 200;
        im.rgba[2] = 200;
        Rgb d = dominantColor(im);
        CHECK(d.r == 10 && d.g == 20 && d.b == 30);
        Image empty;
        Rgb d0 = dominantColor(empty);
        CHECK(d0.r == 0 && d0.g == 0 && d0.b == 0);
    }

    // ---------------------------------------------------------- aspect-ratio crop math
    {
        RectF sq = cropRectForAspect(400, 200, CropRatio::Square);
        CHECK(nearF(sq.w, 200) && nearF(sq.h, 200) && nearF(sq.x, 100) &&
              nearF(sq.y, 0));
        RectF w169 = cropRectForAspect(400, 400, CropRatio::Ratio16_9);
        CHECK(nearF(w169.w, 400) && nearF(w169.h, 225) && nearF(w169.y, 87.5f));
        RectF free = cropRectForAspect(400, 200, CropRatio::Free);
        CHECK(nearF(free.w, 400) && nearF(free.h, 200) && nearF(free.x, 0));
        RectF orig = cropRectForAspect(400, 200, CropRatio::Original);
        CHECK(nearF(orig.w, 400) && nearF(orig.h, 200));
        CHECK(nearF(ratioValue(CropRatio::Square, 2.0f), 1.0f));
        CHECK(nearF(ratioValue(CropRatio::Ratio3_2, 2.0f), 1.5f));
        CHECK(nearF(ratioValue(CropRatio::Free, 2.0f), 0.0f));
        CHECK(nearF(ratioValue(CropRatio::Original, 2.0f), 2.0f));
    }

    // ------------------------------------------------- crop conversion under flip/rotate
    {
        // 4x3 image, no transform: identity.
        RectF r{1, 1, 2, 1};
        RectF d = cropOriginalToDisplayed(r, 4, 3, 0, false);
        CHECK(nearF(d.x, 1) && nearF(d.y, 1) && nearF(d.w, 2) && nearF(d.h, 1));
        // Flip only: x mirrors.
        RectF f = cropOriginalToDisplayed(r, 4, 3, 0, true);
        CHECK(nearF(f.x, 1) && nearF(f.y, 1) && nearF(f.w, 2));
        RectF f2 = cropOriginalToDisplayed(RectF{0, 0, 1, 1}, 4, 3, 0, true);
        CHECK(nearF(f2.x, 3) && nearF(f2.y, 0));
        // Rotate 90 CW: 4x3 -> 3x4; point (0,0) -> (2,0), (3,2) -> (0,3).
        RectF r90 = cropOriginalToDisplayed(RectF{0, 0, 4, 3}, 4, 3, 90, false);
        CHECK(nearF(r90.x, 0) && nearF(r90.y, 0) && nearF(r90.w, 3) &&
              nearF(r90.h, 4));
        RectF corner = cropOriginalToDisplayed(RectF{0, 0, 1, 1}, 4, 3, 90, false);
        CHECK(nearF(corner.x, 2) && nearF(corner.y, 0));
        // Flip then rotate 90: (0,0) flips to (3,0), rotates to (2,3).
        RectF fr = cropOriginalToDisplayed(RectF{0, 0, 1, 1}, 4, 3, 90, true);
        CHECK(nearF(fr.x, 2) && nearF(fr.y, 3));
        // Round-trip for every angle/flip combination.
        for (int angle : {0, 90, 180, 270})
            for (bool flip : {false, true}) {
                RectF orig{1, 0, 2, 2};
                RectF disp = cropOriginalToDisplayed(orig, 5, 4, angle, flip);
                RectF back = cropDisplayedToOriginal(disp, 5, 4, angle, flip);
                CHECK(nearF(back.x, orig.x) && nearF(back.y, orig.y) &&
                      nearF(back.w, orig.w) && nearF(back.h, orig.h));
                int dw = 0, dh = 0;
                displayedSize(5, 4, angle, flip, dw, dh);
                if (angle == 90 || angle == 270) {
                    CHECK(dw == 4 && dh == 5);
                } else {
                    CHECK(dw == 5 && dh == 4);
                }
            }
        // Point round-trip.
        for (int angle : {0, 90, 180, 270})
            for (bool flip : {false, true}) {
                float x = 0, y = 0, bx = 0, by = 0;
                pointOriginalToDisplayed(2, 1, 5, 4, angle, flip, x, y);
                pointDisplayedToOriginal(x, y, 5, 4, angle, flip, bx, by);
                CHECK(nearF(bx, 2) && nearF(by, 1));
            }
    }

    // ---------------------------------------------------------- enhance
    {
        Image im = gradient(8, 8);
        Image id0 = applyEnhance(im, 0);
        CHECK(sameImage(id0, im));  // level 0 = identity, exact copy
        Image hi = applyEnhance(im, 100);
        CHECK(hi.w == im.w && hi.h == im.h);
        bool changed = false;
        for (size_t i = 0; i < im.rgba.size(); i++)
            if (hi.rgba[i] != im.rgba[i]) changed = true;
        CHECK(changed);  // level 100 changes pixels on a gradient
        Image mid = applyEnhance(im, 50);
        bool midChanged = false;
        for (size_t i = 0; i < im.rgba.size(); i++)
            if (mid.rgba[i] != im.rgba[i]) midChanged = true;
        CHECK(midChanged);
        // Equalisation preserves uniformity (every pixel maps through the
        // same LUT) and leaves pure white alone (CDF reaches 1.0 at 255).
        // It does NOT leave a flat mid-grey unchanged: the clipped
        // histogram's redistributed excess shifts the CDF.
        Image flat = solid(8, 8, 77, 77, 77);
        Image flatHi = applyEnhance(flat, 100);
        bool uniform = true;
        for (size_t i = 4; i < flatHi.rgba.size(); i += 4)
            if (flatHi.rgba[i] != flatHi.rgba[0]) uniform = false;
        CHECK(uniform);
        Image white = solid(8, 8, 255, 255, 255);
        CHECK(sameImage(applyEnhance(white, 100), white));
    }

    // ---------------------------------------------------------- empty()
    {
        PhotoModifications m;
        CHECK(isEmpty(m));
        PhotoModifications m2;
        m2.enhance = 5;
        CHECK(!isEmpty(m2));
        PhotoModifications m3;
        m3.flipped = true;
        CHECK(!isEmpty(m3));
        PhotoModifications m4;
        m4.angle = 90;
        CHECK(!isEmpty(m4));
        PhotoModifications m5;
        m5.hasCrop = true;
        m5.crop = RectF{0, 0, 2, 2};
        CHECK(!isEmpty(m5));
        PhotoModifications m6;
        m6.hasAudio = true;
        CHECK(!isEmpty(m6));
        PhotoModifications m7;
        SceneItem it;
        it.kind = ItemKind::Text;
        m7.scene.add(it);
        CHECK(!isEmpty(m7));
        PhotoModifications m8;
        m8.profilePhotoTargetPx = 640;
        CHECK(!isEmpty(m8));
    }

    // ---------------------------------------------------------- pipeline order
    {
        Image im = gradient(6, 4);
        // Crop alone: top-left 3x2 keeps the matching pixels.
        PhotoModifications mc;
        mc.hasCrop = true;
        mc.crop = RectF{1, 1, 3, 2};
        Image cropped = applyModifications(im, mc);
        CHECK(cropped.w == 3 && cropped.h == 2);
        CHECK(px(cropped, 0, 0).r == px(im, 1, 1).r &&
              px(cropped, 0, 0).g == px(im, 1, 1).g);

        // Enhance before crop: enhancing then cropping must equal cropping
        // the enhanced whole image.
        PhotoModifications me;
        me.enhance = 100;
        me.hasCrop = true;
        me.crop = RectF{1, 1, 3, 2};
        Image ec = applyModifications(im, me);
        Image enhanced = applyEnhance(im, 100);
        CHECK(px(ec, 0, 0).r == px(enhanced, 1, 1).r &&
              px(ec, 1, 1).g == px(enhanced, 2, 2).g);

        // Flip-then-rotate order: flip then rotate-90-CW must differ from
        // rotate-then-flip, and must match a manual flip+rotate.
        PhotoModifications mf;
        mf.flipped = true;
        mf.angle = 90;
        Image fr = applyModifications(im, mf);
        CHECK(fr.w == 4 && fr.h == 6);  // rotated dimensions
        // Manual flip-then-rotate of the top-left pixel (0,0): flip ->
        // (5,0); rotate 90 CW in 6x4 -> (3,5).
        Rgb expect = px(im, 0, 0);
        Rgb got = px(fr, 3, 5);
        CHECK(got.r == expect.r && got.g == expect.g);
        // Rotate-then-flip would put (0,0) at (0,0) instead — verify the
        // pipeline did NOT do that.
        Rgb wrong = px(fr, 0, 0);
        CHECK(!(wrong.r == expect.r && wrong.g == expect.g) ||
              px(im, 0, 0).r == px(im, 5, 3).r);

        // Flip alone mirrors horizontally.
        PhotoModifications mfl;
        mfl.flipped = true;
        Image flipped = applyModifications(im, mfl);
        CHECK(px(flipped, 0, 0).r == px(im, 5, 0).r);
        CHECK(px(flipped, 5, 0).r == px(im, 0, 0).r);

        // Rotate 180 twice = identity; rotate 90 four times = identity.
        PhotoModifications m180;
        m180.angle = 180;
        Image r180 = applyModifications(applyModifications(im, m180), m180);
        CHECK(sameImage(r180, im));

        // No modifications = identity.
        PhotoModifications none;
        CHECK(sameImage(applyModifications(im, none), im));
    }

    // ---------------------------------------------------------- canvas expand
    {
        // 4x4 image, mostly colour A (10,20,30), one pixel B.
        Image im = solid(4, 4, 10, 20, 30);
        im.rgba[0] = 200;
        PhotoModifications m;
        m.hasCrop = true;
        m.crop = RectF{-1, -1, 6, 6};  // extends 1px past on every side
        Image out = applyModifications(im, m);
        CHECK(out.w == 6 && out.h == 6);
        // Expanded border is the dominant colour, not the outlier.
        Rgb corner = px(out, 0, 0);
        CHECK(corner.r == 10 && corner.g == 20 && corner.b == 30);
        // The original image lands at offset (1,1).
        CHECK(px(out, 1, 1).r == 200);  // the outlier pixel
        CHECK(px(out, 2, 1).r == 10);
        // Crop fully inside the image does not expand.
        PhotoModifications m2;
        m2.hasCrop = true;
        m2.crop = RectF{1, 1, 2, 2};
        Image out2 = applyModifications(im, m2);
        CHECK(out2.w == 2 && out2.h == 2);
    }

    // ---------------------------------------------------------- scene ops
    {
        Scene s;
        SceneItem line;
        line.kind = ItemKind::Line;
        line.tool = PaintTool::Pen;
        line.cx = 0.2f;
        line.cy = 0.3f;
        line.points = {0.1f, 0.1f, 0.3f, 0.3f};
        int id1 = s.add(line);
        CHECK(id1 == 1 && s.items.size() == 1);
        SceneItem text;
        text.kind = ItemKind::Text;
        text.text = "hi";
        text.cx = 0.5f;
        text.cy = 0.5f;
        int id2 = s.add(text);
        CHECK(id2 == 2 && s.items.size() == 2);
        CHECK(s.selectedId == id2);

        // Move.
        CHECK(s.move(id1, 0.1f, -0.05f));
        CHECK(nearF(s.find(id1)->cx, 0.3f) && nearF(s.find(id1)->cy, 0.25f));
        CHECK(!s.move(999, 0.1f, 0.1f));

        // Duplicate: fresh id, nudged, same content.
        int id3 = s.duplicate(id1);
        CHECK(id3 == 3 && s.items.size() == 3);
        CHECK(nearF(s.find(id3)->cx, 0.33f));
        CHECK(s.find(id3)->points == s.find(id1)->points);
        CHECK(s.duplicate(999) == 0);

        // Flip mirrors the line's points about its centre.
        float before = s.find(id1)->points[0];
        CHECK(s.flipItem(id1));
        CHECK(s.find(id1)->flipped);
        CHECK(nearF(s.find(id1)->points[0], 2 * 0.3f - before));
        CHECK(s.flipItem(id1));  // flip back
        CHECK(!s.find(id1)->flipped);

        // Raise / lower (z-order = vector order; later = on top).
        CHECK(s.lower(id3));  // id3 was last; moves one step down
        CHECK(s.items[1].id == id3);
        CHECK(s.raise(id3));
        CHECK(s.items[2].id == id3);
        CHECK(!s.raise(id3));       // already top
        CHECK(!s.lower(id1));       // already bottom (id1 is first)
        CHECK(!s.raise(999) && !s.lower(999));

        // Delete.
        CHECK(s.remove(id2));
        CHECK(s.items.size() == 2 && s.find(id2) == nullptr);
        CHECK(!s.remove(id2));

        // Shape + sticker create.
        SceneItem shape;
        shape.kind = ItemKind::Shape;
        shape.shape = ShapeKind::Star;
        shape.filled = true;
        int id4 = s.add(shape);
        CHECK(s.find(id4) && s.find(id4)->shape == ShapeKind::Star);
        SceneItem sticker;
        sticker.kind = ItemKind::Sticker;
        sticker.sticker = solid(2, 2, 255, 0, 0);
        int id5 = s.add(sticker);
        CHECK(s.find(id5) && s.find(id5)->sticker.w == 2);
        s.clear();
        CHECK(s.empty() && s.selectedId == 0);
    }

    // ---------------------------------------------------------- undo / redo
    {
        UndoStack u;
        Scene s0, s1, s2;
        SceneItem a;
        a.kind = ItemKind::Text;
        a.text = "one";
        s1.add(a);
        SceneItem b;
        b.kind = ItemKind::Text;
        b.text = "two";
        s2 = s1;
        s2.add(b);
        CHECK(!u.canUndo() && !u.canRedo());
        u.push(s0);
        u.push(s1);
        u.push(s2);
        CHECK(u.canUndo() && !u.canRedo());
        Scene cur;
        CHECK(u.undo(cur) && cur.items.size() == 1);
        CHECK(u.undo(cur) && cur.items.size() == 0);
        CHECK(!u.undo(cur));  // bottom
        CHECK(u.redo(cur) && cur.items.size() == 1);
        CHECK(u.redo(cur) && cur.items.size() == 2);
        CHECK(!u.redo(cur));  // top
        // New push clears the redo tail.
        CHECK(u.undo(cur));  // back to 1 item
        Scene s3 = cur;
        SceneItem c;
        c.kind = ItemKind::Shape;
        s3.add(c);
        u.push(s3);
        CHECK(!u.canRedo());
        CHECK(u.undo(cur) && cur.items.size() == 1);
        // Depth cap: 50 snapshots max.
        UndoStack capped;
        for (int i = 0; i < 60; i++) {
            Scene tmp;
            SceneItem it;
            it.kind = ItemKind::Text;
            it.text = "n" + std::to_string(i);
            tmp.add(it);
            capped.push(tmp);
        }
        CHECK(capped.depth() == UndoStack::kMaxDepth);
        capped.clear();
        CHECK(!capped.canUndo() && capped.depth() == 0);
    }

    // ---------------------------------------------------------- paint bake
    {
        Image im = solid(10, 10, 255, 255, 255);
        PhotoModifications m;
        SceneItem line;
        line.kind = ItemKind::Line;
        line.tool = PaintTool::Pen;
        line.cx = 0.5f;
        line.cy = 0.5f;
        line.color = Rgb{255, 0, 0, 255};
        line.size = 0.05f;
        line.points = {0.2f, 0.5f, 0.8f, 0.5f};  // horizontal red stroke
        m.scene.add(line);
        Image out = applyModifications(im, m);
        CHECK(px(out, 5, 5).r == 255 && px(out, 5, 5).g == 0);
        CHECK(px(out, 0, 0).r == 255 && px(out, 0, 0).g == 255);  // untouched

        // Filled shape paints its interior.
        PhotoModifications m2;
        SceneItem shape;
        shape.kind = ItemKind::Shape;
        shape.shape = ShapeKind::Rectangle;
        shape.filled = true;
        shape.cx = 0.5f;
        shape.cy = 0.5f;
        shape.scale = 0.4f;
        shape.color = Rgb{0, 0, 255, 255};
        m2.scene.add(shape);
        Image out2 = applyModifications(im, m2);
        CHECK(px(out2, 5, 5).b == 255 && px(out2, 5, 5).r == 0);
        CHECK(px(out2, 0, 0).r == 255);  // outside the shape

        // Text bakes visible pixels (5x7 bitmap font).
        PhotoModifications m3;
        SceneItem text;
        text.kind = ItemKind::Text;
        text.text = "A";
        text.cx = 0.5f;
        text.cy = 0.5f;
        text.size = 0.3f;
        text.color = Rgb{0, 0, 0, 255};
        text.textStyle = TextStyle::Plain;
        m3.scene.add(text);
        Image out3 = applyModifications(im, m3);
        bool anyDark = false;
        for (size_t i = 0; i < out3.rgba.size(); i += 4)
            if (out3.rgba[i] == 0) anyDark = true;
        CHECK(anyDark);

        // Sticker pastes its pixels.
        PhotoModifications m4;
        SceneItem sticker;
        sticker.kind = ItemKind::Sticker;
        sticker.cx = 0.5f;
        sticker.cy = 0.5f;
        sticker.scale = 0.4f;
        sticker.sticker = solid(2, 2, 0, 255, 0);
        m4.scene.add(sticker);
        Image out4 = applyModifications(im, m4);
        CHECK(px(out4, 5, 5).g == 255 && px(out4, 5, 5).r == 0);
    }

    // ---------------------------------------------------------- JSON round-trip
    {
        Scene s;
        SceneItem line;
        line.kind = ItemKind::Line;
        line.tool = PaintTool::Marker;
        line.cx = 0.25f;
        line.cy = 0.75f;
        line.rotation = 30;
        line.color = Rgb{1, 2, 3, 255};
        line.points = {0.1f, 0.2f, 0.3f, 0.4f};
        s.add(line);
        SceneItem text;
        text.kind = ItemKind::Text;
        text.text = "hello \"world\"\nline2";
        text.cx = 0.5f;
        text.cy = 0.5f;
        text.textStyle = TextStyle::Opaque;
        s.add(text);
        std::string json = serializeScene(s);
        CHECK(json.find("\"version\":1") != std::string::npos);
        Scene back;
        CHECK(deserializeScene(json, back));
        CHECK(back.items.size() == 2);
        CHECK(back.items[0].tool == PaintTool::Marker);
        CHECK(nearF(back.items[0].rotation, 30));
        CHECK(back.items[0].points == s.items[0].points);
        CHECK(back.items[1].text == "hello \"world\"\nline2");
        CHECK(back.items[1].textStyle == TextStyle::Opaque);
        CHECK(back.nextId == s.nextId);
        // Malformed input is rejected.
        Scene bad;
        CHECK(!deserializeScene("{not json", bad));
        CHECK(!deserializeScene("{\"version\":2,\"items\":[]}", bad));
        CHECK(!deserializeScene("{\"version\":1}", bad));  // no items
        // Empty scene round-trips.
        Scene empty;
        Scene emptyBack;
        CHECK(deserializeScene(serializeScene(empty), emptyBack));
        CHECK(emptyBack.empty());
    }

    // ---------------------------------------------------------- factories
    {
        Image im = solid(800, 600, 9, 9, 9);
        EditorState st = makeEditorState(im);
        CHECK(st.mode == EditorMode::Transform);
        CHECK(st.mods.enhance == 0 && !st.mods.flipped);
        CHECK(st.selfDestructHours == 24);
        CHECK(st.toolColor[0].r == 234);  // Pen defaults to red
        CHECK(st.toolColor[1].r == 252);  // Arrow defaults to orange
        EditorState prof = makeProfilePhotoState(im);
        CHECK(prof.profilePhoto);
        CHECK(prof.ratio == CropRatio::Square);
        CHECK(prof.mods.profilePhotoTargetPx == 640);
        // Profile target downscales a large square result to 640 (and
        // never upscales a smaller one).
        Image big = solid(1200, 900, 9, 9, 9);
        PhotoModifications m = prof.mods;
        m.hasCrop = true;
        m.crop = RectF{150, 0, 900, 900};
        Image out = applyModifications(big, m);
        CHECK(out.w == 640 && out.h == 640);
        PhotoModifications mSmall = prof.mods;
        mSmall.hasCrop = true;
        mSmall.crop = RectF{100, 0, 600, 600};
        Image outSmall = applyModifications(im, mSmall);
        CHECK(outSmall.w == 600 && outSmall.h == 600);  // no upscale
    }

    // ---------------------------------------------------------- palette
    {
        CHECK(kPalette[2].r == 234 && kPalette[2].g == 39 &&
              kPalette[2].b == 57);
        CHECK(kPalette[9].r == 255 && kPalette[9].g == 114 &&
              kPalette[9].b == 169);
        CHECK(defaultToolColor(PaintTool::Pen).r == 234);
        CHECK(defaultToolColor(PaintTool::Arrow).r == 252);
        CHECK(defaultToolColor(PaintTool::Marker).g == 222);
        CHECK(defaultToolColor(PaintTool::Eraser).r == 0);
        CHECK(defaultToolColor(PaintTool::Blur).r == 0);
    }

    if (failures == 0)
        std::printf("test_editor: all %d checks passed\n", checks);
    else
        std::printf("test_editor: %d FAILURES out of %d checks\n", failures,
                    checks);
    return failures == 0 ? 0 : 1;
}
