// Telim photo editor — implementation. Fresh code; tdesktop's editor/ is
// a behaviour reference only (see editor.h). No file IO, no FFmpeg, no
// TDLib in this module.
//
// Deferred (out of scope for this module — see the report): video editor
// cover/quality re-encode beyond trim (trim is exported by
// exportTrimmedVideo; quality downscale + GIF re-encode are still
// open), animated/GIF export (incl. the 10 MB GIF gate — the gate
// itself lives in editor_timelines.h), link / location / weather /
// reaction / message scene items, round-video recording (needs the
// calls capture stack).

#include "ui/editor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>

#include "ui/fluid_assets.h"

namespace telim::editor {

namespace {

int clampInt(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
float clampF(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}
uint8_t clampU8(int v) { return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v)); }

size_t pxOff(const Image &im, int x, int y) {
    return ((size_t)y * (size_t)im.w + (size_t)x) * 4;
}

// Source-over blend of `src` (premultiplied by its own alpha in the usual
// sense) onto dst pixel.
void blendPx(Image &im, int x, int y, Rgb c) {
    if (x < 0 || y < 0 || x >= im.w || y >= im.h) return;
    size_t o = pxOff(im, x, y);
    float sa = c.a / 255.0f;
    float da = im.rgba[o + 3] / 255.0f;
    float outA = sa + da * (1.0f - sa);
    if (outA <= 0) {
        im.rgba[o] = im.rgba[o + 1] = im.rgba[o + 2] = im.rgba[o + 3] = 0;
        return;
    }
    for (int k = 0; k < 3; k++) {
        uint8_t sc = k == 0 ? c.r : (k == 1 ? c.g : c.b);
        float v = (sc * sa + im.rgba[o + k] * da * (1.0f - sa)) / outA;
        im.rgba[o + k] = clampU8((int)std::lround(v));
    }
    im.rgba[o + 3] = clampU8((int)std::lround(outA * 255.0f));
}

void drawDisc(Image &im, int cx, int cy, int radius, Rgb c) {
    if (radius <= 0) {
        blendPx(im, cx, cy, c);
        return;
    }
    for (int y = cy - radius; y <= cy + radius; y++)
        for (int x = cx - radius; x <= cx + radius; x++) {
            int dx = x - cx, dy = y - cy;
            if (dx * dx + dy * dy <= radius * radius) blendPx(im, x, y, c);
        }
}

// Thick polyline: discs at each vertex + interpolated discs along segments.
void drawThickPolyline(Image &im, const std::vector<std::pair<float, float>> &pts,
                       int widthPx, Rgb c) {
    if (pts.empty()) return;
    int r = std::max(0, widthPx / 2);
    for (size_t i = 0; i < pts.size(); i++) {
        int x = (int)std::lround(pts[i].first);
        int y = (int)std::lround(pts[i].second);
        drawDisc(im, x, y, r, c);
        if (i + 1 < pts.size()) {
            float x0 = pts[i].first, y0 = pts[i].second;
            float x1 = pts[i + 1].first, y1 = pts[i + 1].second;
            float dist = std::hypot(x1 - x0, y1 - y0);
            int steps = (int)std::ceil(dist);
            for (int s = 1; s < steps; s++) {
                float t = (float)s / (float)std::max(1, steps);
                drawDisc(im, (int)std::lround(x0 + (x1 - x0) * t),
                         (int)std::lround(y0 + (y1 - y0) * t), r, c);
            }
        }
    }
}

void drawLinePx(Image &im, int x0, int y0, int x1, int y1, int widthPx,
                Rgb c) {
    drawThickPolyline(im, {{(float)x0, (float)y0}, {(float)x1, (float)y1}},
                      widthPx, c);
}

// Filled convex polygon (scanline fill; star/bubble/arrow use convex-ish
// shapes, and the star is filled as a fan from its centre — good enough
// for a paint layer).
void fillPolygon(Image &im, const std::vector<std::pair<float, float>> &pts,
                 Rgb c) {
    if (pts.size() < 3) return;
    float minY = pts[0].second, maxY = pts[0].second;
    for (auto &p : pts) {
        minY = std::min(minY, p.second);
        maxY = std::max(maxY, p.second);
    }
    for (int y = (int)std::floor(minY); y <= (int)std::ceil(maxY); y++) {
        std::vector<float> xs;
        for (size_t i = 0; i < pts.size(); i++) {
            auto a = pts[i];
            auto b = pts[(i + 1) % pts.size()];
            if ((a.second <= y && b.second > y) ||
                (b.second <= y && a.second > y)) {
                float t = (y - a.second) / (b.second - a.second);
                xs.push_back(a.first + t * (b.first - a.first));
            }
        }
        std::sort(xs.begin(), xs.end());
        for (size_t i = 0; i + 1 < xs.size(); i += 2)
            for (int x = (int)std::ceil(xs[i]); x <= (int)std::floor(xs[i + 1]); x++)
                blendPx(im, x, y, c);
    }
}

void strokePolygon(Image &im, const std::vector<std::pair<float, float>> &pts,
                   int widthPx, Rgb c, bool closed) {
    if (pts.size() < 2) return;
    std::vector<std::pair<float, float>> p = pts;
    if (closed) p.push_back(pts[0]);
    drawThickPolyline(im, p, widthPx, c);
}

std::vector<std::pair<float, float>> starPoints(float cx, float cy, float rOut,
                                                float rIn, int spikes = 5) {
    std::vector<std::pair<float, float>> pts;
    int n = spikes * 2;
    for (int i = 0; i < n; i++) {
        float ang = -3.14159265f / 2.0f + (float)i * 3.14159265f / (float)spikes;
        float r = (i % 2 == 0) ? rOut : rIn;
        pts.push_back({cx + r * std::cos(ang), cy + r * std::sin(ang)});
    }
    return pts;
}

std::vector<std::pair<float, float>> ellipsePoints(float cx, float cy, float rx,
                                                   float ry, int steps = 48) {
    std::vector<std::pair<float, float>> pts;
    for (int i = 0; i < steps; i++) {
        float a = (float)i * 2.0f * 3.14159265f / (float)steps;
        pts.push_back({cx + rx * std::cos(a), cy + ry * std::sin(a)});
    }
    return pts;
}

// Rotate a point (px,py) about centre (cx,cy) by degrees clockwise.
void rotatePoint(float px, float py, float cx, float cy, float deg, float &ox,
                 float &oy) {
    float rad = deg * 3.14159265f / 180.0f;
    float co = std::cos(rad), si = std::sin(rad);
    float dx = px - cx, dy = py - cy;
    // Clockwise in screen coords (y down): (dx,dy) -> (dx*co - dy*si,
    // dx*si + dy*co) with the usual matrix is CCW in math coords; with y
    // down it reads clockwise on screen.
    ox = cx + dx * co - dy * si;
    oy = cy + dx * si + dy * co;
}

// --- 5x7 bitmap font (Telim's own, for baking Text items) -----------------
// Each glyph: 7 rows, 5 bits (bit 4 = leftmost column). Uppercase A-Z,
// digits, and common punctuation; lowercase maps to uppercase.
uint8_t fontRow(char ch, int row) {
    // Glyphs stored as 7 packed bytes per character in a string table:
    // index = (unsigned char)ch, rows top to bottom, 5 bits each.
    static const uint8_t glyphs[][7] = {
        // ' ' (32)
        {0, 0, 0, 0, 0, 0, 0},
        // '!' (33)
        {0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04},
        // '"' (34)
        {0x0A, 0x0A, 0x0A, 0x00, 0x00, 0x00, 0x00},
        // '#' (35)
        {0x0A, 0x0A, 0x1F, 0x0A, 0x1F, 0x0A, 0x0A},
        // '$' (36)
        {0x04, 0x0F, 0x14, 0x0E, 0x05, 0x1E, 0x04},
        // '%' (37)
        {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03},
        // '&' (38)
        {0x0C, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0D},
        // '\'' (39)
        {0x04, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00},
        // '(' (40)
        {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02},
        // ')' (41)
        {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08},
        // '*' (42)
        {0x00, 0x04, 0x15, 0x0E, 0x15, 0x04, 0x00},
        // '+' (43)
        {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00},
        // ',' (44)
        {0x00, 0x00, 0x00, 0x00, 0x0C, 0x04, 0x08},
        // '-' (45)
        {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00},
        // '.' (46)
        {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C},
        // '/' (47)
        {0x01, 0x02, 0x02, 0x04, 0x08, 0x08, 0x10},
        // '0'..'9' (48..57)
        {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E},
        {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E},
        {0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F},
        {0x1F, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E},
        {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02},
        {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E},
        {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E},
        {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08},
        {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E},
        {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C},
        // ':' (58)
        {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00},
        // ';' (59)
        {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x04, 0x08},
        // '<' (60)
        {0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02},
        // '=' (61)
        {0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00},
        // '>' (62)
        {0x08, 0x04, 0x02, 0x01, 0x02, 0x04, 0x08},
        // '?' (63)
        {0x0E, 0x11, 0x01, 0x06, 0x04, 0x00, 0x04},
        // '@' (64)
        {0x0E, 0x11, 0x01, 0x0D, 0x15, 0x15, 0x0E},
        // 'A'..'Z' (65..90)
        {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11},
        {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E},
        {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E},
        {0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E},
        {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F},
        {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10},
        {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F},
        {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11},
        {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E},
        {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C},
        {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11},
        {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F},
        {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11},
        {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11},
        {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E},
        {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10},
        {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D},
        {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11},
        {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E},
        {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04},
        {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E},
        {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04},
        {0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A},
        {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11},
        {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04},
        {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F},
    };
    unsigned char u = (unsigned char)ch;
    if (u >= 'a' && u <= 'z') u = (unsigned char)(u - 'a' + 'A');
    if (u < 32 || u > 90) return 0;
    return glyphs[u - 32][row];
}

void drawTextGlyphs(Image &im, const std::string &text, int x0, int y0,
                    int cellW, int cellH, Rgb c) {
    // cellW/cellH are the pixel size of one 5x7 glyph cell (incl. 1px gap).
    int cx = x0;
    for (char ch : text) {
        if (ch == '\n') continue;
        for (int row = 0; row < 7; row++) {
            uint8_t bits = fontRow(ch, row);
            for (int col = 0; col < 5; col++) {
                if (bits & (0x10 >> col)) {
                    int px = cx + col * cellW / 5;
                    int py = y0 + row * cellH / 7;
                    int wpx = std::max(1, cellW / 5);
                    int hpx = std::max(1, cellH / 7);
                    for (int dy = 0; dy < hpx; dy++)
                        for (int dx = 0; dx < wpx; dx++)
                            blendPx(im, px + dx, py + dy, c);
                }
            }
        }
        cx += cellW;
    }
}

// --- JSON helpers (Telim's own draft format) -------------------------------
std::string jsonEscape(const std::string &s) {
    std::string out;
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if ((unsigned char)c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", c);
                    out += buf;
                } else {
                    out += c;
                }
        }
    }
    return out;
}

struct JsonParser {
    const std::string &s;
    size_t p = 0;
    explicit JsonParser(const std::string &str) : s(str) {}
    void ws() {
        while (p < s.size() && (s[p] == ' ' || s[p] == '\n' || s[p] == '\t' ||
                                s[p] == '\r'))
            p++;
    }
    bool expect(char c) {
        ws();
        if (p < s.size() && s[p] == c) {
            p++;
            return true;
        }
        return false;
    }
    bool parseString(std::string &out) {
        ws();
        if (p >= s.size() || s[p] != '"') return false;
        p++;
        out.clear();
        while (p < s.size() && s[p] != '"') {
            if (s[p] == '\\' && p + 1 < s.size()) {
                p++;
                switch (s[p]) {
                    case 'n': out += '\n'; break;
                    case 'r': out += '\r'; break;
                    case 't': out += '\t'; break;
                    case 'u': {
                        // Only \u00XX is decoded (enough for jsonEscape).
                        if (p + 4 < s.size()) {
                            int v = 0;
                            for (int i = 1; i <= 4; i++) {
                                char h = s[p + i];
                                v *= 16;
                                v += (h >= '0' && h <= '9')   ? h - '0'
                                     : (h >= 'a' && h <= 'f') ? h - 'a' + 10
                                     : (h >= 'A' && h <= 'F') ? h - 'A' + 10
                                                              : 0;
                            }
                            if (v < 128) out += (char)v;
                            p += 4;
                        }
                        break;
                    }
                    default: out += s[p]; break;
                }
                p++;
            } else {
                out += s[p++];
            }
        }
        if (p >= s.size()) return false;
        p++;  // closing quote
        return true;
    }
    bool parseNumber(double &out) {
        ws();
        size_t start = p;
        if (p < s.size() && (s[p] == '-' || s[p] == '+')) p++;
        while (p < s.size() &&
               ((s[p] >= '0' && s[p] <= '9') || s[p] == '.' || s[p] == 'e' ||
                s[p] == 'E' || s[p] == '-' || s[p] == '+'))
            p++;
        if (p == start) return false;
        try {
            out = std::stod(s.substr(start, p - start));
        } catch (...) {
            return false;
        }
        return true;
    }
    bool parseBool(bool &out) {
        ws();
        if (s.compare(p, 4, "true") == 0) {
            out = true;
            p += 4;
            return true;
        }
        if (s.compare(p, 5, "false") == 0) {
            out = false;
            p += 5;
            return true;
        }
        return false;
    }
    // Skips one JSON value (used for unknown fields).
    bool skipValue() {
        ws();
        if (p >= s.size()) return false;
        if (s[p] == '"') {
            std::string tmp;
            return parseString(tmp);
        }
        if (s[p] == '{') {
            p++;
            while (true) {
                ws();
                if (p < s.size() && s[p] == '}') {
                    p++;
                    return true;
                }
                std::string k;
                if (!parseString(k)) return false;
                if (!expect(':')) return false;
                if (!skipValue()) return false;
                ws();
                if (p < s.size() && s[p] == ',') {
                    p++;
                    continue;
                }
                if (p < s.size() && s[p] == '}') {
                    p++;
                    return true;
                }
                return false;
            }
        }
        if (s[p] == '[') {
            p++;
            while (true) {
                ws();
                if (p < s.size() && s[p] == ']') {
                    p++;
                    return true;
                }
                if (!skipValue()) return false;
                ws();
                if (p < s.size() && s[p] == ',') {
                    p++;
                    continue;
                }
                if (p < s.size() && s[p] == ']') {
                    p++;
                    return true;
                }
                return false;
            }
        }
        double d = 0;
        bool b = false;
        if (parseNumber(d)) return true;
        if (parseBool(b)) return true;
        if (s.compare(p, 4, "null") == 0) {
            p += 4;
            return true;
        }
        return false;
    }
};

int toolIndex(PaintTool t) {
    switch (t) {
        case PaintTool::Pen: return 0;
        case PaintTool::Arrow: return 1;
        case PaintTool::Marker: return 2;
        case PaintTool::Blur: return 3;
        case PaintTool::Eraser: return 4;
    }
    return 0;
}

Image flipHorizontal(const Image &im) {
    Image out = im;
    for (int y = 0; y < im.h; y++)
        for (int x = 0; x < im.w; x++) {
            size_t src = pxOff(im, im.w - 1 - x, y);
            size_t dst = pxOff(out, x, y);
            for (int k = 0; k < 4; k++) out.rgba[dst + k] = im.rgba[src + k];
        }
    return out;
}

Image rotate90CW(const Image &im) {
    Image out;
    out.w = im.h;
    out.h = im.w;
    out.rgba.resize((size_t)out.w * out.h * 4);
    for (int y = 0; y < im.h; y++)
        for (int x = 0; x < im.w; x++) {
            // (x,y) -> (H-1-y, x) in the new image.
            size_t src = pxOff(im, x, y);
            size_t dst = pxOff(out, im.h - 1 - y, x);
            for (int k = 0; k < 4; k++) out.rgba[dst + k] = im.rgba[src + k];
        }
    return out;
}

Image rotateImage(const Image &im, int angle) {
    int a = ((angle % 360) + 360) % 360;
    Image out = im;
    for (int i = 0; i < a / 90; i++) out = rotate90CW(out);
    return out;
}

Image resizeNearest(const Image &im, int targetW, int targetH) {
    Image out;
    out.w = targetW;
    out.h = targetH;
    out.rgba.resize((size_t)targetW * targetH * 4);
    for (int y = 0; y < targetH; y++)
        for (int x = 0; x < targetW; x++) {
            int sx = std::min(im.w - 1, x * im.w / targetW);
            int sy = std::min(im.h - 1, y * im.h / targetH);
            size_t s = pxOff(im, sx, sy);
            size_t d = pxOff(out, x, y);
            for (int k = 0; k < 4; k++) out.rgba[d + k] = im.rgba[s + k];
        }
    return out;
}

// Box blur of radius r over the whole image (used by the Blur tool bake).
Image boxBlur(const Image &im, int r) {
    if (r <= 0) return im;
    Image out = im;
    for (int y = 0; y < im.h; y++)
        for (int x = 0; x < im.w; x++) {
            long sr = 0, sg = 0, sb = 0, sa = 0, n = 0;
            for (int dy = -r; dy <= r; dy++)
                for (int dx = -r; dx <= r; dx++) {
                    int xx = x + dx, yy = y + dy;
                    if (xx < 0 || yy < 0 || xx >= im.w || yy >= im.h) continue;
                    size_t o = pxOff(im, xx, yy);
                    sr += im.rgba[o];
                    sg += im.rgba[o + 1];
                    sb += im.rgba[o + 2];
                    sa += im.rgba[o + 3];
                    n++;
                }
            size_t o = pxOff(out, x, y);
            out.rgba[o] = (uint8_t)(sr / n);
            out.rgba[o + 1] = (uint8_t)(sg / n);
            out.rgba[o + 2] = (uint8_t)(sb / n);
            out.rgba[o + 3] = (uint8_t)(sa / n);
        }
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------
// Colours / defaults
// ---------------------------------------------------------------------------

Rgb dominantColor(const Image &im) {
    if (!imageValid(im)) return Rgb{0, 0, 0, 255};
    std::unordered_map<uint32_t, int> counts;
    counts.reserve(1024);
    uint32_t best = 0;
    int bestCount = -1;
    for (size_t i = 0; i + 3 < im.rgba.size(); i += 4) {
        uint32_t key = ((uint32_t)im.rgba[i] << 16) |
                       ((uint32_t)im.rgba[i + 1] << 8) | im.rgba[i + 2];
        int c = ++counts[key];
        if (c > bestCount) {
            bestCount = c;
            best = key;
        }
    }
    return Rgb{(uint8_t)(best >> 16), (uint8_t)(best >> 8), (uint8_t)best, 255};
}

Rgb defaultToolColor(PaintTool tool) {
    switch (tool) {
        case PaintTool::Pen: return kPalette[2];     // red
        case PaintTool::Arrow: return kPalette[3];   // orange
        case PaintTool::Marker: return kPalette[4];  // yellow
        case PaintTool::Blur: return kPalette[0];    // black
        case PaintTool::Eraser: return kPalette[0];  // black
    }
    return kPalette[2];
}

float defaultToolSize(PaintTool tool) {
    switch (tool) {
        case PaintTool::Pen: return 0.02f;
        case PaintTool::Arrow: return 0.025f;
        case PaintTool::Marker: return 0.06f;
        case PaintTool::Blur: return 0.08f;
        case PaintTool::Eraser: return 0.06f;
    }
    return 0.02f;
}

// ---------------------------------------------------------------------------
// Scene
// ---------------------------------------------------------------------------

const SceneItem *Scene::find(int id) const {
    for (const auto &it : items)
        if (it.id == id) return &it;
    return nullptr;
}
SceneItem *Scene::find(int id) {
    for (auto &it : items)
        if (it.id == id) return &it;
    return nullptr;
}

int Scene::add(SceneItem item) {
    item.id = nextId++;
    items.push_back(std::move(item));
    selectedId = items.back().id;
    return items.back().id;
}

bool Scene::remove(int id) {
    for (size_t i = 0; i < items.size(); i++)
        if (items[i].id == id) {
            items.erase(items.begin() + (int)i);
            if (selectedId == id) selectedId = 0;
            return true;
        }
    return false;
}

int Scene::duplicate(int id) {
    SceneItem *it = find(id);
    if (!it) return 0;
    SceneItem copy = *it;
    copy.cx = clampF(copy.cx + 0.03f, 0, 1);
    copy.cy = clampF(copy.cy + 0.03f, 0, 1);
    return add(std::move(copy));
}

bool Scene::move(int id, float dx, float dy) {
    SceneItem *it = find(id);
    if (!it) return false;
    it->cx = clampF(it->cx + dx, -1, 2);
    it->cy = clampF(it->cy + dy, -1, 2);
    return true;
}

bool Scene::flipItem(int id) {
    SceneItem *it = find(id);
    if (!it) return false;
    it->flipped = !it->flipped;
    // Freehand points mirror about the item centre.
    for (size_t i = 0; i + 1 < it->points.size(); i += 2)
        it->points[i] = 2 * it->cx - it->points[i];
    return true;
}

bool Scene::raise(int id) {
    for (size_t i = 0; i + 1 < items.size(); i++)
        if (items[i].id == id) {
            std::swap(items[i], items[i + 1]);
            return true;
        }
    return false;
}

bool Scene::lower(int id) {
    for (size_t i = 1; i < items.size(); i++)
        if (items[i].id == id) {
            std::swap(items[i], items[i - 1]);
            return true;
        }
    return false;
}

void Scene::clear() {
    items.clear();
    selectedId = 0;
}

std::string serializeScene(const Scene &scene) {
    std::string out = "{\"version\":1,\"nextId\":";
    out += std::to_string(scene.nextId);
    out += ",\"selectedId\":";
    out += std::to_string(scene.selectedId);
    out += ",\"items\":[";
    bool first = true;
    char buf[160];
    for (const auto &it : scene.items) {
        if (!first) out += ",";
        first = false;
        out += "{\"id\":";
        out += std::to_string(it.id);
        out += ",\"kind\":";
        out += std::to_string((int)it.kind);
        std::snprintf(buf, sizeof buf, ",\"cx\":%.6g,\"cy\":%.6g,\"scale\":%.6g,"
                                       "\"rotation\":%.6g,\"size\":%.6g",
                      it.cx, it.cy, it.scale, it.rotation, it.size);
        out += buf;
        out += ",\"flipped\":";
        out += it.flipped ? "true" : "false";
        out += ",\"filled\":";
        out += it.filled ? "true" : "false";
        std::snprintf(buf, sizeof buf, ",\"color\":[%d,%d,%d,%d],\"tool\":%d,"
                                       "\"shape\":%d,\"textStyle\":%d,"
                                       "\"typeface\":%d,\"align\":%d",
                      it.color.r, it.color.g, it.color.b, it.color.a,
                      (int)it.tool, (int)it.shape, (int)it.textStyle,
                      (int)it.typeface, (int)it.align);
        out += buf;
        out += ",\"text\":\"";
        out += jsonEscape(it.text);
        out += "\",\"points\":[";
        bool pf = true;
        for (float v : it.points) {
            if (!pf) out += ",";
            pf = false;
            std::snprintf(buf, sizeof buf, "%.6g", v);
            out += buf;
        }
        out += "]}";
    }
    out += "]}";
    return out;
}

bool deserializeScene(const std::string &json, Scene &out) {
    JsonParser p(json);
    if (!p.expect('{')) return false;
    Scene tmp;
    bool sawItems = false;
    while (true) {
        p.ws();
        if (p.p < json.size() && json[p.p] == '}') {
            p.p++;
            break;
        }
        std::string key;
        if (!p.parseString(key)) return false;
        if (!p.expect(':')) return false;
        double num = 0;
        if (key == "version") {
            if (!p.parseNumber(num) || (int)num != 1) return false;
        } else if (key == "nextId") {
            if (!p.parseNumber(num)) return false;
            tmp.nextId = (int)num;
        } else if (key == "selectedId") {
            if (!p.parseNumber(num)) return false;
            tmp.selectedId = (int)num;
        } else if (key == "items") {
            sawItems = true;
            if (!p.expect('[')) return false;
            p.ws();
            if (p.p < json.size() && json[p.p] == ']') {
                p.p++;
            } else {
                while (true) {
                    if (!p.expect('{')) return false;
                    SceneItem it;
                    while (true) {
                        p.ws();
                        if (p.p < json.size() && json[p.p] == '}') {
                            p.p++;
                            break;
                        }
                        std::string k;
                        if (!p.parseString(k)) return false;
                        if (!p.expect(':')) return false;
                        double v = 0;
                        bool b = false;
                        std::string sv;
                        if (k == "id") {
                            if (!p.parseNumber(v)) return false;
                            it.id = (int)v;
                        } else if (k == "kind") {
                            if (!p.parseNumber(v)) return false;
                            it.kind = (ItemKind)clampInt((int)v, 0, 3);
                        } else if (k == "cx") {
                            if (!p.parseNumber(v)) return false;
                            it.cx = (float)v;
                        } else if (k == "cy") {
                            if (!p.parseNumber(v)) return false;
                            it.cy = (float)v;
                        } else if (k == "scale") {
                            if (!p.parseNumber(v)) return false;
                            it.scale = (float)v;
                        } else if (k == "rotation") {
                            if (!p.parseNumber(v)) return false;
                            it.rotation = (float)v;
                        } else if (k == "size") {
                            if (!p.parseNumber(v)) return false;
                            it.size = (float)v;
                        } else if (k == "flipped") {
                            if (!p.parseBool(b)) return false;
                            it.flipped = b;
                        } else if (k == "filled") {
                            if (!p.parseBool(b)) return false;
                            it.filled = b;
                        } else if (k == "tool") {
                            if (!p.parseNumber(v)) return false;
                            it.tool = (PaintTool)clampInt((int)v, 0, 4);
                        } else if (k == "shape") {
                            if (!p.parseNumber(v)) return false;
                            it.shape = (ShapeKind)clampInt((int)v, 0, 4);
                        } else if (k == "textStyle") {
                            if (!p.parseNumber(v)) return false;
                            it.textStyle = (TextStyle)clampInt((int)v, 0, 3);
                        } else if (k == "typeface") {
                            if (!p.parseNumber(v)) return false;
                            it.typeface = (Typeface)clampInt((int)v, 0, 4);
                        } else if (k == "align") {
                            if (!p.parseNumber(v)) return false;
                            it.align = (TextAlign)clampInt((int)v, 0, 2);
                        } else if (k == "color") {
                            if (!p.expect('[')) return false;
                            int comp[4] = {0, 0, 0, 255};
                            for (int i = 0; i < 4; i++) {
                                if (!p.parseNumber(v)) return false;
                                comp[i] = clampInt((int)v, 0, 255);
                                p.ws();
                                if (i < 3) {
                                    if (!p.expect(',')) return false;
                                }
                            }
                            if (!p.expect(']')) return false;
                            it.color = Rgb{(uint8_t)comp[0], (uint8_t)comp[1],
                                           (uint8_t)comp[2], (uint8_t)comp[3]};
                        } else if (k == "text") {
                            if (!p.parseString(sv)) return false;
                            it.text = sv;
                        } else if (k == "points") {
                            if (!p.expect('[')) return false;
                            p.ws();
                            if (p.p < json.size() && json[p.p] == ']') {
                                p.p++;
                            } else {
                                while (true) {
                                    if (!p.parseNumber(v)) return false;
                                    it.points.push_back((float)v);
                                    p.ws();
                                    if (p.p < json.size() && json[p.p] == ',') {
                                        p.p++;
                                        continue;
                                    }
                                    if (!p.expect(']')) return false;
                                    break;
                                }
                            }
                        } else {
                            if (!p.skipValue()) return false;
                        }
                        p.ws();
                        if (p.p < json.size() && json[p.p] == ',') {
                            p.p++;
                            continue;
                        }
                        if (p.p < json.size() && json[p.p] == '}') {
                            p.p++;
                            break;
                        }
                        return false;
                    }
                    tmp.items.push_back(std::move(it));
                    p.ws();
                    if (p.p < json.size() && json[p.p] == ',') {
                        p.p++;
                        continue;
                    }
                    if (!p.expect(']')) return false;
                    break;
                }
            }
        } else {
            if (!p.skipValue()) return false;
        }
        p.ws();
        if (p.p < json.size() && json[p.p] == ',') {
            p.p++;
            continue;
        }
        if (p.p < json.size() && json[p.p] == '}') {
            p.p++;
            break;
        }
        return false;
    }
    if (!sawItems) return false;
    out = std::move(tmp);
    return true;
}

// ---------------------------------------------------------------------------
// Undo / redo
// ---------------------------------------------------------------------------

void UndoStack::push(const Scene &scene) {
    // Drop the redo tail, then append; cap the depth (oldest dropped).
    if (index_ + 1 < (int)snapshots_.size())
        snapshots_.erase(snapshots_.begin() + index_ + 1, snapshots_.end());
    snapshots_.push_back(scene);
    if ((int)snapshots_.size() > kMaxDepth)
        snapshots_.erase(snapshots_.begin());
    index_ = (int)snapshots_.size() - 1;
}

bool UndoStack::undo(Scene &scene) {
    if (!canUndo()) return false;
    index_--;
    scene = snapshots_[(size_t)index_];
    return true;
}

bool UndoStack::redo(Scene &scene) {
    if (!canRedo()) return false;
    index_++;
    scene = snapshots_[(size_t)index_];
    return true;
}

void UndoStack::clear() {
    snapshots_.clear();
    index_ = -1;
}

// ---------------------------------------------------------------------------
// Geometry
// ---------------------------------------------------------------------------

void displayedSize(int w, int h, int angle, bool /*flipped*/, int &outW,
                   int &outH) {
    int a = ((angle % 360) + 360) % 360;
    if (a == 90 || a == 270) {
        outW = h;
        outH = w;
    } else {
        outW = w;
        outH = h;
    }
}

// Flip first (x -> W-1-x), then rotate clockwise by `angle`.
void pointOriginalToDisplayed(float x, float y, int w, int h, int angle,
                              bool flipped, float &outX, float &outY) {
    float fx = flipped ? (float)(w - 1) - x : x;
    float fy = y;
    int a = ((angle % 360) + 360) % 360;
    switch (a) {
        case 0: outX = fx; outY = fy; break;
        case 90: outX = (float)(h - 1) - fy; outY = fx; break;
        case 180: outX = (float)(w - 1) - fx; outY = (float)(h - 1) - fy; break;
        case 270: outX = fy; outY = (float)(w - 1) - fx; break;
        default: outX = fx; outY = fy; break;
    }
}

void pointDisplayedToOriginal(float x, float y, int w, int h, int angle,
                              bool flipped, float &outX, float &outY) {
    // Inverse rotation first, then inverse flip (flip is its own inverse).
    int a = ((angle % 360) + 360) % 360;
    float rx = x, ry = y;
    switch (a) {
        case 0: rx = x; ry = y; break;
        case 90: rx = y; ry = (float)(h - 1) - x; break;
        case 180: rx = (float)(w - 1) - x; ry = (float)(h - 1) - y; break;
        case 270: rx = (float)(w - 1) - y; ry = x; break;
        default: break;
    }
    outX = flipped ? (float)(w - 1) - rx : rx;
    outY = ry;
}

namespace {
// Rects are CONTINUOUS regions (cropper coordinates), unlike points which
// are pixel centres: flip maps x -> W-(x+w), and a clockwise rotation maps
// (x,y,w,h) in W x H to (H-(y+h), x, h, w) for 90 deg, etc. Forward is
// flip-then-rotate; the inverse is rotate-back-then-flip.
RectF flipRect(const RectF &r, int w) {
    return RectF{(float)w - (r.x + r.w), r.y, r.w, r.h};
}

RectF rotateRectCW(const RectF &r, int w, int h, int angle) {
    int a = ((angle % 360) + 360) % 360;
    switch (a) {
        case 0:
            return r;
        case 90:
            return RectF{(float)h - (r.y + r.h), r.x, r.h, r.w};
        case 180:
            return RectF{(float)w - (r.x + r.w), (float)h - (r.y + r.h),
                         r.w, r.h};
        case 270:
            return RectF{r.y, (float)w - (r.x + r.w), r.h, r.w};
        default:
            return r;
    }
}
}  // namespace

RectF cropOriginalToDisplayed(const RectF &crop, int w, int h, int angle,
                              bool flipped) {
    RectF r = flipped ? flipRect(crop, w) : crop;
    return rotateRectCW(r, w, h, angle);
}

RectF cropDisplayedToOriginal(const RectF &crop, int w, int h, int angle,
                              bool flipped) {
    int dw = 0, dh = 0;
    displayedSize(w, h, angle, flipped, dw, dh);
    RectF r = rotateRectCW(crop, dw, dh, (360 - angle) % 360);
    return flipped ? flipRect(r, w) : r;
}

float ratioValue(CropRatio ratio, float imageRatio) {
    switch (ratio) {
        case CropRatio::Original: return imageRatio;
        case CropRatio::Square: return 1.0f;
        case CropRatio::Ratio3_2: return 3.0f / 2.0f;
        case CropRatio::Ratio16_9: return 16.0f / 9.0f;
        case CropRatio::Ratio3_4: return 3.0f / 4.0f;
        case CropRatio::Ratio9_16: return 9.0f / 16.0f;
        case CropRatio::Free: return 0.0f;
    }
    return 0.0f;
}

RectF cropRectForAspect(int w, int h, CropRatio ratio) {
    if (w <= 0 || h <= 0) return RectF{0, 0, 0, 0};
    if (ratio == CropRatio::Free || ratio == CropRatio::Original)
        return RectF{0, 0, (float)w, (float)h};
    float target = ratioValue(ratio, (float)w / (float)h);
    float cw = (float)w, ch = (float)h;
    if ((float)w / (float)h > target)
        cw = (float)h * target;
    else
        ch = (float)w / target;
    return RectF{((float)w - cw) / 2.0f, ((float)h - ch) / 2.0f, cw, ch};
}

bool isEmpty(const PhotoModifications &mods) {
    if (mods.angle != 0 || mods.flipped) return false;
    if (mods.enhance != 0) return false;
    if (mods.profilePhotoTargetPx != 0) return false;
    if (mods.hasAudio) return false;
    if (!mods.scene.empty()) return false;
    if (mods.hasCrop) {
        // A crop identical to the whole image is not an edit; anything else
        // (including an expanded canvas) is.
        if (mods.crop.w <= 0 || mods.crop.h <= 0) return false;
        // Caller compares against the image size; without it, any explicit
        // crop counts as an edit only if it is not the trivial full rect
        // starting at the origin with positive size — the caller-side check
        // in applyModifications treats hasCrop as authoritative, so here an
        // explicit crop is an edit unless it is exactly (0,0,?,?) with
        // unknown size. Keep it simple: an explicit crop is an edit.
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Enhance (editor.md §4.2)
// ---------------------------------------------------------------------------

Image applyEnhance(const Image &im, int amount) {
    if (!imageValid(im)) return im;
    if (amount <= 0) return im;  // level 0 = identity, exact copy
    int amt = clampInt(amount, 0, 100);
    float t = amt / 100.0f;
    Image out = im;
    const int tiles = 4;
    int tileW = (im.w + tiles - 1) / tiles;
    int tileH = (im.h + tiles - 1) / tiles;
    for (int ty = 0; ty < tiles; ty++) {
        for (int tx = 0; tx < tiles; tx++) {
            int x0 = tx * tileW, y0 = ty * tileH;
            int x1 = std::min(im.w, x0 + tileW);
            int y1 = std::min(im.h, y0 + tileH);
            int count = (x1 - x0) * (y1 - y0);
            if (count <= 0) continue;
            float hist[256] = {0};
            for (int y = y0; y < y1; y++)
                for (int x = x0; x < x1; x++) {
                    size_t o = pxOff(im, x, y);
                    int v = std::max(im.rgba[o],
                                     std::max(im.rgba[o + 1], im.rgba[o + 2]));
                    hist[v] += 1.0f;
                }
            // Clip at 1.25x the tile average, redistribute the excess.
            float clip = 1.25f * (float)count / 256.0f;
            float excess = 0;
            for (int i = 0; i < 256; i++) {
                if (hist[i] > clip) {
                    excess += hist[i] - clip;
                    hist[i] = clip;
                }
            }
            float add = excess / 256.0f;
            for (int i = 0; i < 256; i++) hist[i] += add;
            // CDF lookup table.
            uint8_t lut[256];
            float cdf = 0;
            for (int i = 0; i < 256; i++) {
                cdf += hist[i] / (float)count;
                lut[i] = clampU8((int)std::lround(cdf * 255.0f));
            }
            for (int y = y0; y < y1; y++)
                for (int x = x0; x < x1; x++) {
                    size_t o = pxOff(im, x, y);
                    int v = std::max(im.rgba[o],
                                     std::max(im.rgba[o + 1], im.rgba[o + 2]));
                    if (v == 0) continue;
                    float factor = (1.0f - t) + t * (lut[v] / (float)v);
                    for (int k = 0; k < 3; k++)
                        out.rgba[o + k] =
                            clampU8((int)std::lround(im.rgba[o + k] * factor));
                }
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// Paint bake
// ---------------------------------------------------------------------------

void bakeScene(Image &dst, const Image &src, const Scene &scene, int origW,
               int origH, int offsetX, int offsetY) {
    if (!imageValid(dst) || origW <= 0 || origH <= 0) return;
    float shortSide = (float)std::min(origW, origH);
    // Blur tool needs the pre-paint image blurred once (cheap approximation:
    // blur the whole source; strokes then stamp the blurred pixels).
    Image blurred;
    bool needBlur = false;
    for (const auto &it : scene.items)
        if (it.kind == ItemKind::Line && it.tool == PaintTool::Blur)
            needBlur = true;
    if (needBlur) blurred = boxBlur(src, 3);

    for (const auto &it : scene.items) {
        float cx = it.cx * (float)origW + (float)offsetX;
        float cy = it.cy * (float)origH + (float)offsetY;
        int strokePx = std::max(1, (int)std::lround(it.size * shortSide));
        auto xform = [&](float nx, float ny, float &ox, float &oy) {
            float px = nx * (float)origW + (float)offsetX;
            float py = ny * (float)origH + (float)offsetY;
            if (it.flipped) px = 2 * cx - px;
            rotatePoint(px, py, cx, cy, it.rotation, ox, oy);
        };
        switch (it.kind) {
            case ItemKind::Line: {
                if (it.points.size() < 4 && it.tool != PaintTool::Arrow) {
                    // Single-point tap: a dot.
                    if (it.points.size() >= 2) {
                        float px, py;
                        xform(it.points[0], it.points[1], px, py);
                        drawDisc(dst, (int)std::lround(px),
                                 (int)std::lround(py), strokePx / 2, it.color);
                    }
                    break;
                }
                std::vector<std::pair<float, float>> pts;
                for (size_t i = 0; i + 1 < it.points.size(); i += 2) {
                    float px, py;
                    xform(it.points[i], it.points[i + 1], px, py);
                    pts.push_back({px, py});
                }
                if (it.tool == PaintTool::Arrow && pts.size() >= 2) {
                    auto a = pts.front(), b = pts.back();
                    drawLinePx(dst, (int)std::lround(a.first),
                               (int)std::lround(a.second),
                               (int)std::lround(b.first),
                               (int)std::lround(b.second), strokePx, it.color);
                    // Arrowhead.
                    float ang = std::atan2(b.second - a.second,
                                           b.first - a.first);
                    float hl = std::max(6.0f, strokePx * 2.5f);
                    for (float da : {-0.45f, 0.45f}) {
                        float hx = b.first - hl * std::cos(ang + da);
                        float hy = b.second - hl * std::sin(ang + da);
                        drawLinePx(dst, (int)std::lround(b.first),
                                   (int)std::lround(b.second),
                                   (int)std::lround(hx), (int)std::lround(hy),
                                   strokePx, it.color);
                    }
                } else if (it.tool == PaintTool::Eraser) {
                    // Restore original pixels along the stroke.
                    for (size_t i = 0; i + 1 < pts.size(); i++) {
                        float x0 = pts[i].first, y0 = pts[i].second;
                        float x1 = pts[i + 1].first, y1 = pts[i + 1].second;
                        float dist = std::hypot(x1 - x0, y1 - y0);
                        int steps = std::max(1, (int)std::ceil(dist));
                        for (int s = 0; s <= steps; s++) {
                            float tt = (float)s / (float)steps;
                            int px = (int)std::lround(x0 + (x1 - x0) * tt);
                            int py = (int)std::lround(y0 + (y1 - y0) * tt);
                            int r = std::max(0, strokePx / 2);
                            for (int yy = py - r; yy <= py + r; yy++)
                                for (int xx = px - r; xx <= px + r; xx++) {
                                    if (xx < 0 || yy < 0 || xx >= dst.w ||
                                        yy >= dst.h)
                                        continue;
                                    int sx = xx - offsetX, sy = yy - offsetY;
                                    if (sx < 0 || sy < 0 || sx >= src.w ||
                                        sy >= src.h)
                                        continue;
                                    size_t so = pxOff(src, sx, sy);
                                    size_t doff = pxOff(dst, xx, yy);
                                    for (int k = 0; k < 4; k++)
                                        dst.rgba[doff + k] = src.rgba[so + k];
                                }
                        }
                    }
                } else if (it.tool == PaintTool::Blur) {
                    for (size_t i = 0; i + 1 < pts.size(); i++) {
                        float x0 = pts[i].first, y0 = pts[i].second;
                        float x1 = pts[i + 1].first, y1 = pts[i + 1].second;
                        float dist = std::hypot(x1 - x0, y1 - y0);
                        int steps = std::max(1, (int)std::ceil(dist));
                        for (int s = 0; s <= steps; s++) {
                            float tt = (float)s / (float)steps;
                            int px = (int)std::lround(x0 + (x1 - x0) * tt);
                            int py = (int)std::lround(y0 + (y1 - y0) * tt);
                            int r = std::max(0, strokePx / 2);
                            for (int yy = py - r; yy <= py + r; yy++)
                                for (int xx = px - r; xx <= px + r; xx++) {
                                    if (xx < 0 || yy < 0 || xx >= dst.w ||
                                        yy >= dst.h)
                                        continue;
                                    int sx = xx - offsetX, sy = yy - offsetY;
                                    if (sx < 0 || sy < 0 ||
                                        sx >= blurred.w || sy >= blurred.h)
                                        continue;
                                    size_t so = pxOff(blurred, sx, sy);
                                    size_t doff = pxOff(dst, xx, yy);
                                    for (int k = 0; k < 4; k++)
                                        dst.rgba[doff + k] = blurred.rgba[so + k];
                                }
                        }
                    }
                } else {
                    Rgb c = it.color;
                    if (it.tool == PaintTool::Marker) c.a = 128;  // translucent
                    drawThickPolyline(dst, pts, strokePx, c);
                }
                break;
            }
            case ItemKind::Shape: {
                float half = it.scale * shortSide / 2.0f;
                int wpx = std::max(1, strokePx);
                auto shapePts = [&]() {
                    std::vector<std::pair<float, float>> raw;
                    switch (it.shape) {
                        case ShapeKind::Circle:
                            raw = ellipsePoints(cx, cy, half, half);
                            break;
                        case ShapeKind::Rectangle:
                            raw = {{cx - half, cy - half}, {cx + half, cy - half},
                                   {cx + half, cy + half}, {cx - half, cy + half}};
                            break;
                        case ShapeKind::Star:
                            raw = starPoints(cx, cy, half, half * 0.45f);
                            break;
                        case ShapeKind::Bubble: {
                            // Rounded rectangle: approximate with an ellipse
                            // outline plus a small tail triangle.
                            raw = ellipsePoints(cx, cy, half, half * 0.8f);
                            break;
                        }
                        case ShapeKind::Arrow: {
                            float ax = half;
                            raw = {{cx - ax, cy - half * 0.35f},
                                   {cx + ax * 0.2f, cy - half * 0.35f},
                                   {cx + ax * 0.2f, cy - half * 0.7f},
                                   {cx + ax, cy},
                                   {cx + ax * 0.2f, cy + half * 0.7f},
                                   {cx + ax * 0.2f, cy + half * 0.35f},
                                   {cx - ax, cy + half * 0.35f}};
                            break;
                        }
                    }
                    std::vector<std::pair<float, float>> outPts;
                    for (auto &p : raw) {
                        float rx = p.first, ry = p.second;
                        if (it.flipped) rx = 2 * cx - rx;
                        float ox, oy;
                        rotatePoint(rx, ry, cx, cy, it.rotation, ox, oy);
                        outPts.push_back({ox, oy});
                    }
                    return outPts;
                };
                std::vector<std::pair<float, float>> pts = shapePts();
                if (it.filled && it.shape != ShapeKind::Arrow) {
                    if (it.shape == ShapeKind::Star) {
                        // Fan fill from the centre for the (concave) star.
                        for (size_t i = 0; i < pts.size(); i++) {
                            std::vector<std::pair<float, float>> tri = {
                                {cx, cy}, pts[i], pts[(i + 1) % pts.size()]};
                            fillPolygon(dst, tri, it.color);
                        }
                    } else {
                        fillPolygon(dst, pts, it.color);
                    }
                } else {
                    bool closed = it.shape != ShapeKind::Arrow;
                    strokePolygon(dst, pts, wpx, it.color, closed);
                    if (it.shape == ShapeKind::Arrow)
                        fillPolygon(dst, pts, it.color);
                }
                if (it.shape == ShapeKind::Bubble) {
                    // Tail: small triangle at the bottom-left.
                    std::vector<std::pair<float, float>> tail = {
                        {cx - half * 0.4f, cy + half * 0.75f},
                        {cx - half * 0.1f, cy + half * 0.75f},
                        {cx - half * 0.55f, cy + half * 1.15f}};
                    if (it.filled)
                        fillPolygon(dst, tail, it.color);
                    else
                        strokePolygon(dst, tail, wpx, it.color, false);
                }
                break;
            }
            case ItemKind::Text: {
                if (it.text.empty()) break;
                // Render the text into a temp buffer, then blit it rotated /
                // flipped about the item centre. Size is a ratio of the
                // canvas short side (editor.md §4.4).
                int cellH = std::max(7, (int)std::lround(it.size * shortSide));
                int cellW = cellH * 6 / 7;
                int lines = 1;
                for (char c : it.text)
                    if (c == '\n') lines++;
                // Single-line layout (multi-line: render line by line below).
                std::vector<std::string> rows;
                {
                    std::string cur;
                    for (char c : it.text) {
                        if (c == '\n') {
                            rows.push_back(cur);
                            cur.clear();
                        } else {
                            cur += c;
                        }
                    }
                    rows.push_back(cur);
                }
                lines = (int)rows.size();
                size_t maxLen = 0;
                for (auto &r : rows) maxLen = std::max(maxLen, r.size());
                int tw = std::max(1, (int)maxLen * cellW);
                int th = std::max(1, lines * cellH);
                Image tmp;
                tmp.w = tw;
                tmp.h = th;
                tmp.rgba.assign((size_t)tw * th * 4, 0);
                // Style background.
                Rgb bg{0, 0, 0, 0};
                bool hasBg = false;
                if (it.textStyle == TextStyle::Framed) {
                    bg = Rgb{0, 0, 0, 160};
                    hasBg = true;
                } else if (it.textStyle == TextStyle::Opaque) {
                    bg = it.color;
                    hasBg = true;
                } else if (it.textStyle == TextStyle::SemiTransparent) {
                    bg = Rgb{it.color.r, it.color.g, it.color.b, 110};
                    hasBg = true;
                }
                if (hasBg)
                    for (int y = 0; y < th; y++)
                        for (int x = 0; x < tw; x++) blendPx(tmp, x, y, bg);
                Rgb fg = (it.textStyle == TextStyle::Opaque)
                             ? Rgb{255, 255, 255, 255}
                             : it.color;
                if (it.textStyle == TextStyle::Plain) fg = it.color;
                for (size_t li = 0; li < rows.size(); li++) {
                    int xoff = 0;
                    if (it.align == TextAlign::Center)
                        xoff = (int)((maxLen - rows[li].size()) * cellW / 2);
                    else if (it.align == TextAlign::Right)
                        xoff = (int)((maxLen - rows[li].size()) * cellW);
                    drawTextGlyphs(tmp, rows[li], xoff, (int)li * cellH,
                                   cellW, cellH, fg);
                }
                // Blit tmp onto dst, rotated/flipped about (cx,cy).
                for (int y = 0; y < th; y++)
                    for (int x = 0; x < tw; x++) {
                        size_t o = ((size_t)y * tw + x) * 4;
                        if (tmp.rgba[o + 3] == 0) continue;
                        float lx = (float)x - tw / 2.0f;
                        float ly = (float)y - th / 2.0f;
                        if (it.flipped) lx = -lx;
                        float rx, ry;
                        rotatePoint(lx, ly, 0, 0, it.rotation, rx, ry);
                        int dx = (int)std::lround(cx + rx);
                        int dy = (int)std::lround(cy + ry);
                        Rgb c{tmp.rgba[o], tmp.rgba[o + 1], tmp.rgba[o + 2],
                              tmp.rgba[o + 3]};
                        blendPx(dst, dx, dy, c);
                    }
                break;
            }
            case ItemKind::Sticker: {
                if (!imageValid(it.sticker)) break;
                float sizePx = it.scale * shortSide;
                float aspect = (float)it.sticker.w / (float)it.sticker.h;
                int sw = (int)std::lround(sizePx);
                int sh = (int)std::lround(sizePx / aspect);
                if (sw <= 0 || sh <= 0) break;
                for (int y = 0; y < sh; y++)
                    for (int x = 0; x < sw; x++) {
                        float lx = (float)x - sw / 2.0f;
                        float ly = (float)y - sh / 2.0f;
                        if (it.flipped) lx = -lx;
                        float rx, ry;
                        rotatePoint(lx, ly, 0, 0, it.rotation, rx, ry);
                        int dx = (int)std::lround(cx + rx);
                        int dy = (int)std::lround(cy + ry);
                        int sx = std::min(it.sticker.w - 1, x * it.sticker.w / sw);
                        int sy = std::min(it.sticker.h - 1, y * it.sticker.h / sh);
                        size_t so = pxOff(it.sticker, sx, sy);
                        Rgb c{it.sticker.rgba[so], it.sticker.rgba[so + 1],
                              it.sticker.rgba[so + 2], it.sticker.rgba[so + 3]};
                        if (c.a == 0) continue;
                        blendPx(dst, dx, dy, c);
                    }
                break;
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Full pipeline (editor.md §4.1)
// ---------------------------------------------------------------------------

Image applyModifications(const Image &im, const PhotoModifications &mods) {
    if (!imageValid(im)) return im;
    // (1) Enhance.
    Image work = applyEnhance(im, mods.enhance);
    Rgb dom = dominantColor(im);

    // (2)+(3) Paint bake + crop. When the crop extends past the photo the
    // paint is baked onto the expanded canvas instead, and the canvas is
    // the crop rect itself.
    bool expand = false;
    if (mods.hasCrop) {
        if (mods.crop.x < 0 || mods.crop.y < 0 ||
            mods.crop.x + mods.crop.w > im.w ||
            mods.crop.y + mods.crop.h > im.h)
            expand = true;
    }
    Image canvas;
    int offX = 0, offY = 0;
    if (expand) {
        int cw = (int)std::lround(mods.crop.w);
        int ch = (int)std::lround(mods.crop.h);
        canvas.w = std::max(1, cw);
        canvas.h = std::max(1, ch);
        canvas.rgba.assign((size_t)canvas.w * canvas.h * 4, 0);
        for (size_t i = 0; i < canvas.rgba.size(); i += 4) {
            canvas.rgba[i] = dom.r;
            canvas.rgba[i + 1] = dom.g;
            canvas.rgba[i + 2] = dom.b;
            canvas.rgba[i + 3] = 255;
        }
        offX = -(int)std::lround(mods.crop.x);
        offY = -(int)std::lround(mods.crop.y);
        for (int y = 0; y < work.h; y++)
            for (int x = 0; x < work.w; x++) {
                int dx = x + offX, dy = y + offY;
                if (dx < 0 || dy < 0 || dx >= canvas.w || dy >= canvas.h)
                    continue;
                size_t s = pxOff(work, x, y);
                size_t d = pxOff(canvas, dx, dy);
                for (int k = 0; k < 4; k++) canvas.rgba[d + k] = work.rgba[s + k];
            }
        bakeScene(canvas, work, mods.scene, im.w, im.h, offX, offY);
        work = canvas;  // the crop step below is then a no-op
    } else {
        bakeScene(work, work, mods.scene, im.w, im.h, 0, 0);
        if (mods.hasCrop) {
            int cx = clampInt((int)std::lround(mods.crop.x), 0, im.w - 1);
            int cy = clampInt((int)std::lround(mods.crop.y), 0, im.h - 1);
            int cw = clampInt((int)std::lround(mods.crop.w), 1, im.w - cx);
            int ch = clampInt((int)std::lround(mods.crop.h), 1, im.h - cy);
            Image cropped;
            cropped.w = cw;
            cropped.h = ch;
            cropped.rgba.resize((size_t)cw * ch * 4);
            for (int y = 0; y < ch; y++)
                for (int x = 0; x < cw; x++) {
                    size_t s = pxOff(work, cx + x, cy + y);
                    size_t d = pxOff(cropped, x, y);
                    for (int k = 0; k < 4; k++)
                        cropped.rgba[d + k] = work.rgba[s + k];
                }
            work = cropped;
        }
    }

    // (4) Flip, then rotate — one transform, in that order.
    if (mods.flipped) work = flipHorizontal(work);
    if (mods.angle != 0) work = rotateImage(work, mods.angle);

    // (5) Canvas fill: any transparent pixel left (e.g. from sticker
    // edges) takes the dominant colour.
    for (size_t i = 0; i + 3 < work.rgba.size(); i += 4) {
        if (work.rgba[i + 3] < 255) {
            work.rgba[i] = dom.r;
            work.rgba[i + 1] = dom.g;
            work.rgba[i + 2] = dom.b;
            work.rgba[i + 3] = 255;
        }
    }

    // Profile-photo target: downscale the (square) result to 640 px.
    if (mods.profilePhotoTargetPx > 0 &&
        (work.w > mods.profilePhotoTargetPx ||
         work.h > mods.profilePhotoTargetPx)) {
        int t = mods.profilePhotoTargetPx;
        float s = std::min((float)t / work.w, (float)t / work.h);
        work = resizeNearest(work, std::max(1, (int)std::lround(work.w * s)),
                             std::max(1, (int)std::lround(work.h * s)));
    }
    return work;
}

// ---------------------------------------------------------------------------
// Draw function (CUI layer)
// ---------------------------------------------------------------------------

namespace {

cui_color toCui(Rgb c) {
    cui_color out{};
    out.r = c.r;
    out.g = c.g;
    out.b = c.b;
    out.a = c.a;
    return out;
}

Rgb fromCui(cui_color c) { return Rgb{c.r, c.g, c.b, c.a}; }

const char *toolName(PaintTool t) {
    switch (t) {
        case PaintTool::Pen: return "Pen";
        case PaintTool::Arrow: return "Arrow";
        case PaintTool::Marker: return "Marker";
        case PaintTool::Blur: return "Blur";
        case PaintTool::Eraser: return "Eraser";
    }
    return "Pen";
}

const char *shapeName(ShapeKind s) {
    switch (s) {
        case ShapeKind::Circle: return "Circle";
        case ShapeKind::Rectangle: return "Rectangle";
        case ShapeKind::Star: return "Star";
        case ShapeKind::Bubble: return "Bubble";
        case ShapeKind::Arrow: return "Arrow";
    }
    return "Circle";
}

const char *ratioName(CropRatio r) {
    switch (r) {
        case CropRatio::Original: return "Original";
        case CropRatio::Square: return "Square";
        case CropRatio::Ratio3_2: return "3:2";
        case CropRatio::Ratio16_9: return "16:9";
        case CropRatio::Ratio3_4: return "3:4";
        case CropRatio::Ratio9_16: return "9:16";
        case CropRatio::Free: return "Free";
    }
    return "Free";
}

bool iconBtn(cui_ctx *ui, const char *icon, const char *tooltip, bool selected,
             bool disabled, const char *packIcon = nullptr) {
    cui_button_opts bo{};
    bo.tooltip = tooltip;
    bo.selected = selected;
    bo.disabled = disabled;
    // Raster pack icon when one is mapped, otherwise exactly the CUI
    // glyph button as before (fluid_assets::icon_button falls back to
    // cui_icon_button_ex with `icon` when packIcon is null or the art
    // is absent).
    return telim::fluid_assets::icon_button(
        ui, packIcon, icon, telim::fluid_assets::dark_theme(ui), &bo);
}

bool textBtn(cui_ctx *ui, const char *label, bool primary, bool selected,
             bool disabled) {
    cui_button_opts bo{};
    bo.variant = primary ? CUI_BUTTON_PRIMARY : CUI_BUTTON_DEFAULT;
    bo.selected = selected;
    bo.disabled = disabled;
    return cui_button_ex(ui, label, &bo);
}

void syncCropFromDisplayed(EditorState &st) {
    st.mods.crop = cropDisplayedToOriginal(st.cropDisplayed, st.input.w,
                                           st.input.h, st.mods.angle,
                                           st.mods.flipped);
    st.mods.hasCrop = true;
}

void syncDisplayedFromMods(EditorState &st) {
    if (!st.mods.hasCrop) {
        st.cropDisplayed = RectF{0, 0, (float)st.displayW, (float)st.displayH};
        return;
    }
    st.cropDisplayed = cropOriginalToDisplayed(st.mods.crop, st.input.w,
                                               st.input.h, st.mods.angle,
                                               st.mods.flipped);
}

// Rebuilds the preview texture when dirty: enhance -> paint bake ->
// flip/rotate (NOT cropped — the cropper needs the full displayed image).
void refreshPreview(cui_ctx *ui, EditorState &st) {
    if (!st.previewDirty && st.tex != 0) return;
    Image work = applyEnhance(st.input, st.mods.enhance);
    bakeScene(work, work, st.paintDraft, st.input.w, st.input.h, 0, 0);
    if (st.mods.flipped) work = flipHorizontal(work);
    if (st.mods.angle != 0) work = rotateImage(work, st.mods.angle);
    st.displayImage = work;
    st.displayW = work.w;
    st.displayH = work.h;
    if (st.tex != 0) {
        // Recreate: CUI textures are fixed-size, and rotation can change it.
        cui_image_destroy(ui, st.tex);
        st.tex = 0;
    }
    if (work.w > 0 && work.h > 0)
        st.tex = cui_image_create(ui, work.w, work.h, work.rgba.data());
    st.previewDirty = false;
}

void finishEditor(cui_ctx *ui, EditorState &st, bool ok) {
    st.resultMods = st.mods;
    if (st.hasVideo) st.videoResult = toVideoMods(st.videoTimeline);
    st.result = ok ? applyModifications(st.input, st.mods) : Image{};
    st.ok = ok;
    st.finished = true;
    destroyEditorTextures(ui, st);
}

void requestSave(EditorState &st) {
    st.saved = true;
    st.saveCount++;
    st.resultMods = st.mods;  // snapshot; the layer stays open
    if (st.hasVideo) st.videoResult = toVideoMods(st.videoTimeline);
}

void requestCancel(cui_ctx *ui, EditorState &st) {
    if (st.mode == EditorMode::Paint) {
        // Paint Cancel: back to Transform, discarding paint changes.
        st.paintDraft = st.mods.scene;
        st.undo.clear();
        st.undo.push(st.paintDraft);
        st.mode = EditorMode::Transform;
        st.shapeArmed = false;
        st.textEditing = false;
        st.previewDirty = true;
        return;
    }
    // Transform Cancel closes with cancel; in story mode it fires cancel
    // directly instead of going through an exit mode (same outcome here).
    finishEditor(ui, st, false);
}

void requestDone(cui_ctx *ui, EditorState &st) {
    if (st.mode == EditorMode::Paint) {
        // Paint Done: back to Transform, keeping the paint changes.
        st.mods.scene = st.paintDraft;
        st.mode = EditorMode::Transform;
        st.shapeArmed = false;
        st.previewDirty = true;
        return;
    }
    finishEditor(ui, st, true);
}

void insertTextItem(EditorState &st) {
    SceneItem it;
    it.kind = ItemKind::Text;
    it.cx = 0.5f;
    it.cy = 0.5f;
    it.scale = 0.3f;
    it.size = 0.09f;
    it.color = st.toolColor[toolIndex(st.tool)];
    it.text = "Text";
    int id = st.paintDraft.add(std::move(it));
    st.editingItemId = id;
    std::snprintf(st.textBuf, sizeof st.textBuf, "Text");
    st.textEditing = true;
}

void insertShapeAtCentre(EditorState &st, ShapeKind shape) {
    SceneItem it;
    it.kind = ItemKind::Shape;
    it.shape = shape;
    it.cx = 0.5f;
    it.cy = 0.5f;
    it.scale = 0.3f;
    it.size = st.toolSize[toolIndex(st.tool)];
    it.color = st.toolColor[toolIndex(st.tool)];
    it.filled = st.shapeFilled;
    st.paintDraft.add(std::move(it));
    st.previewDirty = true;
}

void insertStickerItem(EditorState &st) {
    if (!st.hasStickerRgba || !imageValid(st.stickerRgba)) return;
    SceneItem it;
    it.kind = ItemKind::Sticker;
    it.cx = 0.5f;
    it.cy = 0.5f;
    it.scale = 0.4f;
    it.sticker = st.stickerRgba;
    st.paintDraft.add(std::move(it));
    st.previewDirty = true;
}

// Display-normalised point (0..1 of the displayed image) -> original-image
// normalised point (0..1 of the input image).
void displayNormToOriginal(EditorState &st, float nx, float ny, float &ox,
                           float &oy) {
    float px, py;
    pointDisplayedToOriginal(nx * (float)st.displayW, ny * (float)st.displayH,
                             st.input.w, st.input.h, st.mods.angle,
                             st.mods.flipped, px, py);
    ox = px / (float)st.input.w;
    oy = py / (float)st.input.h;
}

void drawTransformBar(cui_ctx *ui, EditorState &st) {
    cui_box row{};
    row.dir = CUI_ROW;
    row.gap = 8;
    row.width = CUI_FILL;
    row.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &row);

    if (textBtn(ui, "Cancel", false, false, false)) requestCancel(ui, st);
    if (iconBtn(ui, CUI_ICON_CIRCLE_HELP, "Keyboard shortcuts (?)", false,
                false, "help"))
        st.legendOpen = true;
    if (textBtn(ui, st.mods.flipped ? "Flip ✓" : "Flip", false,
                st.mods.flipped, false)) {
        st.mods.flipped = !st.mods.flipped;
        st.previewDirty = true;
        syncDisplayedFromMods(st);
    }
    if (textBtn(ui, "Rotate +90°", false, false, false)) {
        st.mods.angle = (st.mods.angle + 90) % 360;
        st.previewDirty = true;
        syncDisplayedFromMods(st);
    }
    if (textBtn(ui, "Draw", false, false, false)) {
        st.paintDraft = st.mods.scene;
        st.undo.clear();
        st.undo.push(st.paintDraft);
        st.mode = EditorMode::Paint;
        st.previewDirty = true;
    }
    if (!st.profilePhoto) {
        cui_menu_opts mo{};
        if (cui_menu_begin(ui, "Ratio", &mo)) {
            const CropRatio ratios[7] = {
                CropRatio::Original, CropRatio::Square, CropRatio::Ratio3_2,
                CropRatio::Ratio16_9, CropRatio::Ratio3_4, CropRatio::Ratio9_16,
                CropRatio::Free};
            for (int i = 0; i < 7; i++) {
                cui_menu_item_opts io{};
                io.checked = (st.ratio == ratios[i]);
                if (cui_menu_item_ex(ui, ratioName(ratios[i]), &io)) {
                    if (st.ratio != ratios[i]) {
                        st.ratio = ratios[i];
                        RectF r = cropRectForAspect(st.displayW, st.displayH,
                                                    st.ratio);
                        st.cropDisplayed = r;
                        syncCropFromDisplayed(st);
                    }
                }
            }
            cui_menu_end(ui);
        }
    }
    cui_spacer(ui);
    if (st.hasSaveButton) {
        if (iconBtn(ui, CUI_ICON_SAVE, "Save (Ctrl+S)", false, false, nullptr))
            requestSave(st);
    }
    if (textBtn(ui, "Done", true, false, false)) requestDone(ui, st);
    cui_box_end(ui);
}

void drawPaintTopBar(cui_ctx *ui, EditorState &st) {
    cui_box row{};
    row.dir = CUI_ROW;
    row.gap = 8;
    row.width = CUI_FILL;
    row.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &row);

    if (iconBtn(ui, CUI_ICON_UNDO_2, "Undo (Ctrl+Z)", false,
                !st.undo.canUndo(), nullptr)) {
        if (st.undo.undo(st.paintDraft)) st.previewDirty = true;
    }
    if (iconBtn(ui, CUI_ICON_REDO_2, "Redo (Ctrl+Shift+Z)", false,
                !st.undo.canRedo(), nullptr)) {
        if (st.undo.redo(st.paintDraft)) st.previewDirty = true;
    }
    const SceneItem *sel = st.paintDraft.find(st.paintDraft.selectedId);
    if (sel) {
        if (iconBtn(ui, CUI_ICON_COPY, "Duplicate (Ctrl+D)", false, false,
                    "copy")) {
            st.undo.push(st.paintDraft);
            st.paintDraft.duplicate(sel->id);
            st.undo.push(st.paintDraft);
            st.previewDirty = true;
        }
        if (iconBtn(ui, CUI_ICON_TRASH_2, "Delete (Delete)", false, false,
                    "delete")) {
            st.undo.push(st.paintDraft);
            st.paintDraft.remove(sel->id);
            st.undo.push(st.paintDraft);
            st.previewDirty = true;
        }
        if (textBtn(ui, "Flip item", false, false, false)) {
            st.undo.push(st.paintDraft);
            st.paintDraft.flipItem(sel->id);
            st.undo.push(st.paintDraft);
            st.previewDirty = true;
        }
        if (textBtn(ui, "Raise", false, false, false)) {
            st.undo.push(st.paintDraft);
            st.paintDraft.raise(sel->id);
            st.undo.push(st.paintDraft);
            st.previewDirty = true;
        }
        if (textBtn(ui, "Lower", false, false, false)) {
            st.undo.push(st.paintDraft);
            st.paintDraft.lower(sel->id);
            st.undo.push(st.paintDraft);
            st.previewDirty = true;
        }
    }
    cui_box_end(ui);
    // Timelines live in the top paint bar (editor.md §2.11): the video
    // timeline (trim/playhead) and the audio timeline (waveform,
    // volume, mute) sit between the Undo/Redo buttons and the canvas.
    if (st.hasVideo) drawVideoTimeline(ui, st.videoTimeline,
                                       st.videoSourceBytes);
    if (st.hasAudio) {
        bool removeRequested = false;
        drawAudioTimeline(ui, st.audioTimeline, removeRequested);
        if (removeRequested) {
            st.hasAudio = false;
            st.mods.hasAudio = false;
        }
    }
}

void drawPaintBottomBar(cui_ctx *ui, EditorState &st) {
    cui_box row{};
    row.dir = CUI_ROW;
    row.gap = 8;
    row.width = CUI_FILL;
    row.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &row);

    // Tool buttons; each tool remembers its own colour and size.
    const PaintTool tools[5] = {PaintTool::Pen, PaintTool::Arrow,
                                PaintTool::Marker, PaintTool::Blur,
                                PaintTool::Eraser};
    for (int i = 0; i < 5; i++) {
        if (textBtn(ui, toolName(tools[i]), false, st.tool == tools[i] &&
                                                     !st.shapeArmed,
                    false)) {
            st.tool = tools[i];
            st.shapeArmed = false;
            st.paintDraft.selectedId = 0;
        }
    }

    // Colour palette (10 fixed colours) + custom colour picker.
    // When an item is selected the palette recolours that item instead of
    // the brush (editor.md §3.3).
    for (int i = 0; i < 10; i++) {
        cui_button_opts bo{};
        bo.color = toCui(kPalette[i]);
        bo.selected = (st.toolColor[toolIndex(st.tool)].r == kPalette[i].r &&
                       st.toolColor[toolIndex(st.tool)].g == kPalette[i].g &&
                       st.toolColor[toolIndex(st.tool)].b == kPalette[i].b);
        char label[16];
        std::snprintf(label, sizeof label, "C%d", i);
        if (cui_button_ex(ui, label, &bo)) {
            SceneItem *sel = st.paintDraft.find(st.paintDraft.selectedId);
            if (sel) {
                st.undo.push(st.paintDraft);
                sel->color = kPalette[i];
                st.undo.push(st.paintDraft);
            } else {
                st.toolColor[toolIndex(st.tool)] = kPalette[i];
            }
            st.previewDirty = true;
        }
    }
    if (textBtn(ui, "Custom…", false, st.pickerOpen, false))
        st.pickerOpen = !st.pickerOpen;
    if (st.pickerOpen) {
        cui_color v = toCui(st.toolColor[toolIndex(st.tool)]);
        if (cui_color_picker(ui, "telim-editor-custom-color", &v)) {
            st.toolColor[toolIndex(st.tool)] = fromCui(v);
            st.previewDirty = true;
        }
    }

    // Brush-size slider. CUI v1.5.0's slider is horizontal only — the
    // review note's vertical slider is not available, so this is a
    // horizontal slider (deliberate, documented deviation).
    {
        float sz = st.toolSize[toolIndex(st.tool)];
        cui_slider_opts so{};
        so.show_value = true;
        so.format = "%.3f";
        if (cui_slider_ex(ui, "Brush size", &sz, 0.005f, 0.15f, &so))
            st.toolSize[toolIndex(st.tool)] = sz;
    }

    if (textBtn(ui, "Stickers", false, st.stickersOpen, false)) {
        if (st.hasStickerRgba) {
            st.undo.push(st.paintDraft);
            insertStickerItem(st);
            st.undo.push(st.paintDraft);
        } else {
            cui_toast_opts to{};
            cui_toast_ex(ui, "No sticker image supplied by the caller", &to);
        }
    }
    if (textBtn(ui, "Text", false, false, false)) {
        st.undo.push(st.paintDraft);
        insertTextItem(st);
        st.undo.push(st.paintDraft);
        st.previewDirty = true;
    }
    if (st.shapeArmed) {
        if (textBtn(ui, "Cancel shape", false, false, false))
            st.shapeArmed = false;
    } else {
        cui_menu_opts mo{};
        if (cui_menu_begin(ui, "Shapes", &mo)) {
            const ShapeKind shapes[5] = {
                ShapeKind::Circle, ShapeKind::Rectangle, ShapeKind::Star,
                ShapeKind::Bubble, ShapeKind::Arrow};
            for (int i = 0; i < 5; i++) {
                cui_menu_item_opts io{};
                if (cui_menu_item_ex(ui, shapeName(shapes[i]), &io)) {
                    // Shift-click inserts immediately at the centre.
                    if (cui_key_mods(ui) & CUI_MOD_SHIFT) {
                        st.undo.push(st.paintDraft);
                        insertShapeAtCentre(st, shapes[i]);
                        st.undo.push(st.paintDraft);
                    } else {
                        st.armedShape = shapes[i];
                        st.shapeArmed = true;
                        st.paintDraft.selectedId = 0;
                    }
                }
            }
            cui_menu_separator(ui);
            {
                cui_menu_item_opts io{};
                io.checked = st.shapeFilled;
                if (cui_menu_item_ex(ui, "Filled", &io))
                    st.shapeFilled = !st.shapeFilled;
            }
            cui_menu_end(ui);
        }
    }
    cui_spacer(ui);
    if (textBtn(ui, "Cancel", false, false, false)) requestCancel(ui, st);
    if (textBtn(ui, "Done", true, false, false)) requestDone(ui, st);
    cui_box_end(ui);
}

void drawCaptionBar(cui_ctx *ui, EditorState &st) {
    cui_box row{};
    row.dir = CUI_ROW;
    row.gap = 8;
    row.width = CUI_FILL;
    row.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &row);

    cui_input_opts io{};
    io.placeholder = "Add a caption…";
    io.width = CUI_FILL;
    int ev = cui_input_ex(ui, "telim-editor-caption", st.caption,
                          sizeof st.caption, &io);
    if ((ev & CUI_SUBMITTED) && st.mode == EditorMode::Transform)
        requestDone(ui, st);
    if (iconBtn(ui, CUI_ICON_SMILE, "Emoji", false, false, "emoji")) {
        size_t n = std::strlen(st.caption);
        const char *smile = "\xF0\x9F\x99\x82";  // 🙂
        if (n + 4 < sizeof st.caption) {
            std::memcpy(st.caption + n, smile, 4);
            st.caption[n + 4] = '\0';
        }
    }
    {
        char label[16];
        std::snprintf(label, sizeof label, "%dh", st.selfDestructHours);
        cui_menu_opts mo{};
        if (cui_menu_begin(ui, label, &mo)) {
            for (int i = 0; i < 4; i++) {
                cui_menu_item_opts mio{};
                mio.checked = (st.selfDestructHours == kStoryPeriods[i]);
                char itemLabel[16];
                std::snprintf(itemLabel, sizeof itemLabel, "%d hours",
                              kStoryPeriods[i]);
                if (cui_menu_item_ex(ui, itemLabel, &mio))
                    st.selfDestructHours = kStoryPeriods[i];
            }
            cui_menu_end(ui);
        }
    }
    // TODO(P3): round-video recording — needs the calls capture stack
    // (editor.md §4.6). No round-record button is shown; do not fake it.
    cui_box_end(ui);
}

void drawLegendDialog(cui_ctx *ui, EditorState &st) {
    if (!st.legendOpen) return;
    bool open = true;
    cui_dialog_opts do_{};
    do_.width = 440;
    if (!cui_dialog_begin(ui, "Keyboard shortcuts", &open, &do_)) {
        st.legendOpen = false;
        return;
    }
    const char *lines[] = {
        "Enter — Done",
        "Esc — Cancel / back a mode / disarm shape tool",
        "Ctrl+S — Save (only with a save button)",
        "? — Toggle this legend",
        "Wheel over the photo (Transform) — Enhance ±5",
        "Ctrl+Z / Ctrl+Shift+Z — Undo / Redo (Paint)",
        "Ctrl+D — Duplicate selected item (Paint)",
        "Delete — Delete selected item (Paint)",
        "Shift+click a shape — Insert it at the centre",
        "Ctrl+drag a handle — Stretch (item ops are buttons here)",
    };
    for (const char *line : lines) {
        cui_text_opts to{};
        to.font = CUI_FONT_BODY;
        to.size = 13;
        to.color = CUI_COLOR_FOREGROUND;
        cui_text_ex(ui, line, &to);
    }
    if (st.mode == EditorMode::Transform) {
        cui_text_opts to{};
        to.font = CUI_FONT_BODY;
        to.size = 13;
        to.color = CUI_COLOR_TEXT_SECONDARY;
        cui_text_ex(ui, "Transform: drag the crop frame to move it; drag a "
                         "corner or edge to resize it.",
                    &to);
    } else {
        cui_text_opts to{};
        to.font = CUI_FONT_BODY;
        to.size = 13;
        to.color = CUI_COLOR_TEXT_SECONDARY;
        cui_text_ex(ui, "Paint: drag to draw; tap an item to select it, "
                         "then drag it to move it.",
                    &to);
    }
    cui_box row{};
    row.dir = CUI_ROW;
    row.gap = 8;
    row.width = CUI_FILL;
    cui_row_begin(ui, &row);
    cui_spacer(ui);
    if (textBtn(ui, "Close", true, false, false)) st.legendOpen = false;
    cui_box_end(ui);
    cui_dialog_end(ui);
    if (!open) st.legendOpen = false;
}

void drawTextEditDialog(cui_ctx *ui, EditorState &st) {
    if (!st.textEditing) return;
    SceneItem *item = st.paintDraft.find(st.editingItemId);
    if (!item) {
        st.textEditing = false;
        return;
    }
    bool open = true;
    cui_dialog_opts do_{};
    do_.width = 440;
    if (!cui_dialog_begin(ui, "Edit text", &open, &do_)) {
        st.textEditing = false;
        return;
    }
    cui_input_opts io{};
    io.placeholder = "Add text";
    io.height = 120;
    io.width = CUI_FILL;
    cui_textarea_ex(ui, "telim-editor-text", st.textBuf, sizeof st.textBuf,
                    &io);
    // Style / typeface / alignment menus.
    cui_box row{};
    row.dir = CUI_ROW;
    row.gap = 8;
    row.width = CUI_FILL;
    cui_row_begin(ui, &row);
    {
        const char *styles[4] = {"Framed", "SemiTransparent", "Plain",
                                 "Opaque"};
        cui_menu_opts mo{};
        if (cui_menu_begin(ui, "Style", &mo)) {
            for (int i = 0; i < 4; i++) {
                cui_menu_item_opts mio{};
                mio.checked = ((int)item->textStyle == i);
                if (cui_menu_item_ex(ui, styles[i], &mio)) {
                    item->textStyle = (TextStyle)i;
                    st.previewDirty = true;
                }
            }
            cui_menu_end(ui);
        }
    }
    {
        const char *faces[5] = {"Default", "Italic", "Serif", "Condensed",
                                "Monospace"};
        cui_menu_opts mo{};
        if (cui_menu_begin(ui, "Typeface", &mo)) {
            for (int i = 0; i < 5; i++) {
                cui_menu_item_opts mio{};
                mio.checked = ((int)item->typeface == i);
                if (cui_menu_item_ex(ui, faces[i], &mio)) {
                    item->typeface = (Typeface)i;
                    st.previewDirty = true;
                }
            }
            cui_menu_end(ui);
        }
    }
    {
        const char *aligns[3] = {"Center", "Left", "Right"};
        cui_menu_opts mo{};
        if (cui_menu_begin(ui, "Align", &mo)) {
            for (int i = 0; i < 3; i++) {
                cui_menu_item_opts mio{};
                mio.checked = ((int)item->align == i);
                if (cui_menu_item_ex(ui, aligns[i], &mio)) {
                    item->align = (TextAlign)i;
                    st.previewDirty = true;
                }
            }
            cui_menu_end(ui);
        }
    }
    cui_box_end(ui);
    cui_box row2{};
    row2.dir = CUI_ROW;
    row2.gap = 8;
    row2.width = CUI_FILL;
    cui_row_begin(ui, &row2);
    cui_spacer(ui);
    if (textBtn(ui, "Cancel", false, false, false)) st.textEditing = false;
    if (textBtn(ui, "Apply", true, false, false)) {
        item->text = st.textBuf;
        st.textEditing = false;
        st.previewDirty = true;
    }
    cui_box_end(ui);
    cui_dialog_end(ui);
    if (!open) st.textEditing = false;
}

// Paint-canvas mouse handling: freehand strokes, shape drags, and
// tap-to-select + drag-to-move of the selected item.
void handlePaintMouse(cui_ctx *ui, EditorState &st) {
    if (st.canvasRect.w <= 0 || st.canvasRect.h <= 0) return;
    cui_vec2 mp = cui_mouse_pos(ui);
    cui_rect r = st.canvasRect;
    bool inside = mp.x >= r.x && mp.x <= r.x + r.w && mp.y >= r.y &&
                  mp.y <= r.y + r.h;
    if (!inside && !st.painting) return;
    float nx = clampF((mp.x - r.x) / r.w, 0, 1);
    float ny = clampF((mp.y - r.y) / r.h, 0, 1);
    float ox, oy;
    displayNormToOriginal(st, nx, ny, ox, oy);
    bool down = cui_mouse_down(ui, CUI_MOUSE_LEFT);

    if (down && !st.painting) {
        st.painting = true;
        st.dragMovedSelection = false;
        st.dragItemId = 0;
        st.shapeDragging = false;
        st.lastNormX = ox;
        st.lastNormY = oy;
        st.dragStartX = ox;
        st.dragStartY = oy;
        st.dragCurX = ox;
        st.dragCurY = oy;
        st.strokeItemId = 0;
        if (st.shapeArmed) {
            st.shapeDragging = true;
            return;
        }
        // Dragging the selected item moves it instead of drawing.
        SceneItem *sel = st.paintDraft.find(st.paintDraft.selectedId);
        if (sel && std::hypot(ox - sel->cx, oy - sel->cy) <
                       std::max(0.08f, sel->scale * 0.7f)) {
            st.dragItemId = sel->id;
            st.undo.push(st.paintDraft);
            return;
        }
        return;  // pending stroke / tap-select; decided on move / up
    }
    if (!down && st.painting) {
        st.painting = false;
        if (st.shapeDragging) {
            st.shapeDragging = false;
            float w = std::fabs(st.dragCurX - st.dragStartX);
            float h = std::fabs(st.dragCurY - st.dragStartY);
            if (w > 0.02f || h > 0.02f) {
                st.undo.push(st.paintDraft);
                SceneItem it;
                it.kind = ItemKind::Shape;
                it.shape = st.armedShape;
                it.cx = (st.dragStartX + st.dragCurX) / 2.0f;
                it.cy = (st.dragStartY + st.dragCurY) / 2.0f;
                float shortSide = (float)std::min(st.input.w, st.input.h);
                it.scale = std::max(w * st.input.w, h * st.input.h) /
                           shortSide;
                it.size = st.toolSize[toolIndex(st.tool)];
                it.color = st.toolColor[toolIndex(st.tool)];
                it.filled = st.shapeFilled;
                st.paintDraft.add(std::move(it));
                st.undo.push(st.paintDraft);
            } else {
                st.undo.push(st.paintDraft);
                insertShapeAtCentre(st, st.armedShape);
                st.undo.push(st.paintDraft);
            }
            st.shapeArmed = false;
            st.previewDirty = true;
            return;
        }
        if (st.dragItemId != 0) {
            if (st.dragMovedSelection) st.undo.push(st.paintDraft);
            st.dragItemId = 0;
            st.previewDirty = true;
            return;
        }
        if (st.strokeItemId != 0) {
            st.undo.push(st.paintDraft);  // post-stroke state
            st.strokeItemId = 0;
            st.previewDirty = true;
            return;
        }
        // Tap: select the topmost item near the point, else deselect.
        int found = 0;
        for (auto it = st.paintDraft.items.rbegin();
             it != st.paintDraft.items.rend(); ++it) {
            if (std::hypot(ox - it->cx, oy - it->cy) <
                std::max(0.06f, it->scale * 0.7f)) {
                found = it->id;
                break;
            }
        }
        st.paintDraft.selectedId = found;
        return;
    }
    if (!st.painting) return;
    // Mouse is down and a gesture is in progress.
    if (st.shapeDragging) {
        st.dragCurX = ox;
        st.dragCurY = oy;
        return;
    }
    if (st.dragItemId != 0) {
        SceneItem *it = st.paintDraft.find(st.dragItemId);
        if (it) {
            float dx = ox - st.lastNormX, dy = oy - st.lastNormY;
            if (dx != 0 || dy != 0) st.dragMovedSelection = true;
            it->cx = clampF(it->cx + dx, -1, 2);
            it->cy = clampF(it->cy + dy, -1, 2);
            st.previewDirty = true;
        }
        st.lastNormX = ox;
        st.lastNormY = oy;
        return;
    }
    // Freehand stroke.
    if (st.strokeItemId == 0) {
        if (std::hypot(ox - st.dragStartX, oy - st.dragStartY) < 0.01f)
            return;  // still a possible tap
        st.undo.push(st.paintDraft);  // pre-stroke state
        SceneItem it;
        it.kind = ItemKind::Line;
        it.tool = st.tool;
        it.cx = st.dragStartX;
        it.cy = st.dragStartY;
        it.color = st.toolColor[toolIndex(st.tool)];
        it.size = st.toolSize[toolIndex(st.tool)];
        it.points = {st.dragStartX, st.dragStartY, ox, oy};
        st.strokeItemId = st.paintDraft.add(std::move(it));
        st.lastNormX = ox;
        st.lastNormY = oy;
        st.previewDirty = true;
        return;
    }
    SceneItem *stroke = st.paintDraft.find(st.strokeItemId);
    if (stroke &&
        std::hypot(ox - st.lastNormX, oy - st.lastNormY) > 0.004f) {
        stroke->points.push_back(ox);
        stroke->points.push_back(oy);
        st.lastNormX = ox;
        st.lastNormY = oy;
        st.previewDirty = true;
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// Factories / lifecycle
// ---------------------------------------------------------------------------

EditorState makeEditorState(const Image &input) {
    EditorState st;
    st.input = input;
    return st;
}

EditorState makeProfilePhotoState(const Image &input) {
    EditorState st;
    st.input = input;
    st.profilePhoto = true;
    st.ratio = CropRatio::Square;
    st.mods.profilePhotoTargetPx = kProfilePhotoSize;
    return st;
}

EditorState makeVideoEditorState(const Image &input, double durationSeconds,
                                 const std::vector<float> &audioPeaks,
                                 int64_t sourceBytes) {
    EditorState st;
    st.input = input;
    st.hasVideo = true;
    st.videoTimeline.setDuration(
        (int64_t)std::llround(durationSeconds * 1000.0));
    st.videoSourceBytes = sourceBytes;
    if (!audioPeaks.empty()) {
        st.hasAudio = true;
        st.audioTimeline.track.durationMs = st.videoTimeline.durationMs;
        st.audioTimeline.track.trimOutMs = st.videoTimeline.durationMs;
        st.audioTimeline.peaks = audioPeaks;
    }
    return st;
}

void destroyEditorTextures(cui_ctx *ui, EditorState &st) {
    if (st.tex != 0) {
        cui_image_destroy(ui, st.tex);
        st.tex = 0;
    }
}

bool drawPhotoEditor(cui_ctx *ui, EditorState &st) {
    if (st.finished) return true;
    if (!imageValid(st.input)) {
        st.finished = true;
        st.ok = false;
        return true;
    }

    if (!st.initialised) {
        st.paintDraft = st.mods.scene;
        st.undo.clear();
        st.undo.push(st.paintDraft);
        if (st.profilePhoto) {
            st.ratio = CropRatio::Square;
            st.mods.profilePhotoTargetPx = kProfilePhotoSize;
        }
        st.initialised = true;
        st.previewDirty = true;
    }

    // Enhance wheel (Transform mode only, editor.md §4.2): the wheel region
    // is the canvas rect from the previous frame.
    if (st.mode == EditorMode::Transform && st.canvasRect.w > 0) {
        cui_id wheelId = cui_make_id(ui, "telim-editor-canvas");
        cui_wheel_region(ui, wheelId, st.canvasRect);
        cui_vec2 delta{0, 0};
        if (cui_wheel_take(ui, wheelId, &delta)) {
            int steps = (int)std::lround(delta.y);  // +y is up
            if (steps != 0) {
                st.mods.enhance =
                    clampInt(st.mods.enhance + steps * 5, 0, 100);
                st.previewDirty = true;
                st.enhanceIndicatorSecs = 2.0f;
            }
        }
    }

    refreshPreview(ui, st);
    if (st.cropDisplayed.w <= 0 && st.displayW > 0) {
        if (st.mods.hasCrop)
            syncDisplayedFromMods(st);
        else
            st.cropDisplayed =
                RectF{0, 0, (float)st.displayW, (float)st.displayH};
    }

    // Keyboard.
    if (cui_key_pressed(ui, CUI_KEY_ESCAPE)) requestCancel(ui, st);
    if (!st.finished && cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_S) &&
        st.hasSaveButton)
        requestSave(st);
    if (!st.finished && cui_shortcut(ui, CUI_MOD_SHIFT, CUI_KEY_SLASH))
        st.legendOpen = !st.legendOpen;
    if (!st.finished && cui_key_pressed(ui, CUI_KEY_ENTER) &&
        st.mode == EditorMode::Transform && !st.textEditing)
        requestDone(ui, st);
    if (!st.finished && st.mode == EditorMode::Paint) {
        if (cui_shortcut(ui, CUI_MOD_PRIMARY | CUI_MOD_SHIFT, CUI_KEY_Z)) {
            if (st.undo.redo(st.paintDraft)) st.previewDirty = true;
        } else if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_Z)) {
            if (st.undo.undo(st.paintDraft)) st.previewDirty = true;
        }
        if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_D) &&
            st.paintDraft.selectedId != 0) {
            st.undo.push(st.paintDraft);
            st.paintDraft.duplicate(st.paintDraft.selectedId);
            st.undo.push(st.paintDraft);
            st.previewDirty = true;
        }
        if ((cui_key_pressed(ui, CUI_KEY_DELETE) ||
             cui_key_pressed(ui, CUI_KEY_BACKSPACE)) &&
            st.paintDraft.selectedId != 0) {
            st.undo.push(st.paintDraft);
            st.paintDraft.remove(st.paintDraft.selectedId);
            st.undo.push(st.paintDraft);
            st.previewDirty = true;
        }
        // Arrow keys nudge the selected item.
        SceneItem *sel = st.paintDraft.find(st.paintDraft.selectedId);
        if (sel) {
            float dx = 0, dy = 0;
            if (cui_key_pressed(ui, CUI_KEY_LEFT)) dx = -0.01f;
            if (cui_key_pressed(ui, CUI_KEY_RIGHT)) dx = 0.01f;
            if (cui_key_pressed(ui, CUI_KEY_UP)) dy = -0.01f;
            if (cui_key_pressed(ui, CUI_KEY_DOWN)) dy = 0.01f;
            if (dx != 0 || dy != 0) {
                sel->cx = clampF(sel->cx + dx, -1, 2);
                sel->cy = clampF(sel->cy + dy, -1, 2);
                st.previewDirty = true;
            }
        }
    }

    if (st.finished) return true;

    cui_box col{};
    col.dir = CUI_COLUMN;
    col.gap = 8;
    col.width = CUI_FILL;
    col.height = CUI_FILL;
    col.pad = 12;
    cui_column_begin(ui, &col);

    if (st.storyMode) drawCaptionBar(ui, st);

    if (st.mode == EditorMode::Transform) {
        cui_cropper_opts co{};
        co.width = CUI_FILL;
        co.height = CUI_FILL;
        co.aspect = st.profilePhoto
                        ? 1.0f
                        : ratioValue(st.ratio, (float)st.displayW /
                                                   (float)std::max(1, st.displayH));
        co.round = false;  // profile photo: aspect 1, round mask off
        co.min_size = 16;
        cui_rect crop{st.cropDisplayed.x, st.cropDisplayed.y,
                      st.cropDisplayed.w, st.cropDisplayed.h};
        if (st.tex != 0 &&
            cui_cropper_ex(ui, "telim-editor-crop", st.tex, st.displayW,
                           st.displayH, &crop, &co)) {
            st.cropDisplayed = RectF{crop.x, crop.y, crop.w, crop.h};
            syncCropFromDisplayed(st);
        }
        st.canvasRect = cui_last_rect(ui);
        // Video editor layout (editor.md §2.5): the timelines sit
        // under the canvas, above the controls bar.
        if (st.hasVideo)
            drawVideoTimeline(ui, st.videoTimeline, st.videoSourceBytes);
        if (st.hasAudio) {
            bool removeRequested = false;
            drawAudioTimeline(ui, st.audioTimeline, removeRequested);
            if (removeRequested) {
                st.hasAudio = false;
                st.mods.hasAudio = false;
            }
        }
    } else {
        drawPaintTopBar(ui, st);
        if (st.tex != 0) {
            cui_image_opts io{};
            io.width = CUI_FILL;
            io.height = CUI_FILL;
            cui_image_ex(ui, st.tex, &io);
            st.canvasRect = cui_last_rect(ui);
            handlePaintMouse(ui, st);
        }
    }

    // Transient enhance indicator (editor.md §4.2): numeric value, fades out.
    if (st.enhanceIndicatorSecs > 0) {
        st.enhanceIndicatorSecs -= cui_delta_time(ui);
        if (st.enhanceIndicatorSecs > 0) {
            char buf[32];
            std::snprintf(buf, sizeof buf, "Enhance: %d", st.mods.enhance);
            cui_text_opts to{};
            to.font = CUI_FONT_BODY;
            to.size = 13;
            to.color = CUI_COLOR_TEXT_SECONDARY;
            to.align = CUI_TEXT_CENTER;
            cui_text_ex(ui, buf, &to);
            cui_request_wakeup(ui, 0.05f);
        }
    }

    if (st.mode == EditorMode::Transform)
        drawTransformBar(ui, st);
    else
        drawPaintBottomBar(ui, st);

    drawLegendDialog(ui, st);
    drawTextEditDialog(ui, st);

    // TODO: story-only scene items (Link / Location / Weather / Reaction /
    // Message) are NOT in scope for this module (editor.md §4.4) — no
    // buttons for them are shown; the scene holds Line/Text/Shape/Sticker
    // only. Likewise the video quality downscale + GIF re-encode and
    // animated export are separate tranches (see editor.h). The video
    // and audio timelines ARE built (editor_timelines.h, drawn above).

    cui_box_end(ui);
    return st.finished;
}

}  // namespace telim::editor

