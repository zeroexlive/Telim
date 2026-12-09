// Telim Fluid assets — loader + widgets for the Fluid Native Asset Pack v2.
// See fluid_assets.h for the contract.

#include "ui/fluid_assets.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <string>
#include <vector>

#include "media/ffmpeg_util.h"
#include "ui/fluid_assets_data.h"

namespace telim::fluid_assets {
namespace {

// --- base64 (fresh, no dependency) ----------------------------------------
bool b64_value(char c, uint8_t *v) {
    if (c >= 'A' && c <= 'Z') { *v = (uint8_t)(c - 'A'); return true; }
    if (c >= 'a' && c <= 'z') { *v = (uint8_t)(c - 'a' + 26); return true; }
    if (c >= '0' && c <= '9') { *v = (uint8_t)(c - '0' + 52); return true; }
    if (c == '+') { *v = 62; return true; }
    if (c == '/') { *v = 63; return true; }
    return false;
}

// Decodes standard base64, ignoring whitespace. Returns false on any
// character that is neither base64 nor padding.
bool decode_base64(const char *in, std::vector<uint8_t> *out) {
    out->clear();
    uint32_t acc = 0;
    int nbits = 0;
    for (const char *p = in; *p; ++p) {
        if (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') continue;
        if (*p == '=') break;  // padding: remaining bits are discarded
        uint8_t v = 0;
        if (!b64_value(*p, &v)) return false;
        acc = (acc << 6) | v;
        nbits += 6;
        if (nbits >= 8) {
            nbits -= 8;
            out->push_back((uint8_t)((acc >> nbits) & 0xFF));
        }
    }
    return true;
}

const embedded::Entry *find_entry(const std::string &key) {
    for (int i = 0; i < embedded::kEntryCount; ++i) {
        if (key == embedded::kEntries[i].key) return &embedded::kEntries[i];
    }
    return nullptr;
}

// Raw PNG bytes per key, decoded once. Textures are built from these.
const std::vector<uint8_t> *png_bytes(const std::string &key) {
    static std::map<std::string, std::vector<uint8_t>> cache;
    auto it = cache.find(key);
    if (it != cache.end()) return it->second.empty() ? nullptr : &it->second;
    const embedded::Entry *e = find_entry(key);
    std::vector<uint8_t> bytes;
    if (e && decode_base64(e->b64, &bytes) && bytes.size() > 8 &&
        bytes[0] == 0x89 && bytes[1] == 'P' && bytes[2] == 'N' &&
        bytes[3] == 'G') {
        auto inserted = cache.emplace(key, std::move(bytes));
        return &inserted.first->second;
    }
    cache.emplace(key, std::vector<uint8_t>());
    return nullptr;
}

struct Tex {
    cui_texture tex = 0;
    int w = 0;
    int h = 0;
};

const Tex *texture_for(cui_ctx *ui, const std::string &key) {
    static std::map<std::string, Tex> cache;
    auto it = cache.find(key);
    if (it != cache.end()) return it->second.tex ? &it->second : nullptr;
    Tex t;
    const std::vector<uint8_t> *bytes = png_bytes(key);
    if (bytes) {
        telim::media::Image img;
        if (telim::media::decodeImageBytes(bytes->data(), bytes->size(), img) &&
            img.valid()) {
            t.tex = cui_image_create(ui, img.w, img.h, img.rgba.data());
            t.w = img.w;
            t.h = img.h;
        }
    }
    auto inserted = cache.emplace(key, t);
    return inserted.first->second.tex ? &inserted.first->second : nullptr;
}

std::string theme_name(bool dark) { return dark ? "dark" : "light"; }

std::string lower_no_dot(const char *ext) {
    std::string s = ext ? ext : "";
    if (!s.empty() && s[0] == '.') s.erase(0, 1);
    for (char &c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

}  // namespace

const char *pack_version() { return embedded::kManifestVersion; }

bool available() { return embedded::kEntryCount > 0; }

int icon_count() { return embedded::kIconCount; }

const char *icon_name(int index) {
    if (index < 0 || index >= embedded::kIconCount) return nullptr;
    return embedded::kIconNames[index];
}

int icon_index(const char *name) {
    if (!name) return -1;
    for (int i = 0; i < embedded::kIconCount; ++i) {
        if (std::string(name) == embedded::kIconNames[i]) return i;
    }
    return -1;
}

int icon_embedded_px() { return embedded::kIconSize; }

bool dark_theme(cui_ctx *ui) {
    return ui && cui_get_theme_mode(ui) == CUI_THEME_DARK;
}

cui_texture icon_texture(cui_ctx *ui, const char *name, bool dark) {
    if (!ui || !name || icon_index(name) < 0) return 0;
    const Tex *t = texture_for(
        ui, "icon:" + theme_name(dark) + ":" + name);
    return t ? t->tex : 0;
}

cui_texture filetype_texture(cui_ctx *ui, const char *extension, bool dark) {
    if (!ui) return 0;
    std::string ext = filetype_id_for(extension);
    const Tex *t = texture_for(
        ui, "filetype:" + theme_name(dark) + ":" + ext);
    return t ? t->tex : 0;
}

std::string filetype_id_for(const char *extension) {
    std::string canonical = lower_no_dot(extension);
    for (const char *k : embedded::kFiletypes) {
        if (canonical == k) return canonical;
    }
    return "unknown";
}

const uint8_t *embedded_png(const char *key, size_t *len) {
    if (!key) return nullptr;
    const std::vector<uint8_t> *b = png_bytes(key);
    if (!b) return nullptr;
    if (len) *len = b->size();
    return b->data();
}

cui_texture empty_texture(cui_ctx *ui, const char *id, bool dark) {
    if (!ui || !id) return 0;
    const Tex *t = texture_for(
        ui, "empty:" + theme_name(dark) + ":" + id);
    return t ? t->tex : 0;
}

cui_texture wallpaper_texture(cui_ctx *ui, const char *id, bool dark) {
    if (!ui || !id) return 0;
    const Tex *t = texture_for(
        ui, "wallpaper:" + theme_name(dark) + ":" + id);
    return t ? t->tex : 0;
}

int wallpaper_count() {
    return (int)(sizeof embedded::kWallpapers /
                 sizeof embedded::kWallpapers[0]);
}

const char *wallpaper_id(int index) {
    if (index < 0 || index >= wallpaper_count()) return nullptr;
    return embedded::kWallpapers[index];
}

const uint8_t *brand_png(int size, size_t *len) {
    const std::vector<uint8_t> *b =
        png_bytes("brand:" + std::to_string(size));
    if (!b) return nullptr;
    if (len) *len = b->size();
    return b->data();
}

const uint8_t *tray_png(const char *state, const char *ink, size_t *len) {
    if (!state || !ink) return nullptr;
    const std::vector<uint8_t> *b = png_bytes(
        std::string("tray:") + ink + ":" + state);
    if (!b) return nullptr;
    if (len) *len = b->size();
    return b->data();
}

EmptyStrings empty_strings(const char *id, bool persian) {
    EmptyStrings out{nullptr, nullptr, nullptr};
    if (!id) return out;
    const embedded::EmptyText *table =
        persian ? embedded::kEmptyTextFA : embedded::kEmptyTextEN;
    const int count = (int)(sizeof embedded::kEmptyTextEN /
                            sizeof embedded::kEmptyTextEN[0]);
    for (int i = 0; i < count; ++i) {
        if (std::string(id) == table[i].id) {
            out.title = table[i].title;
            out.description = table[i].description;
            out.cta = table[i].cta;
            return out;
        }
    }
    return out;
}

bool icon_button(cui_ctx *ui, const char *packId, const char *cuiFallback,
                 bool dark, const cui_button_opts *opts, float px) {
    cui_texture tex = packId ? icon_texture(ui, packId, dark) : 0;
    if (!tex) return cui_icon_button_ex(ui, cuiFallback, opts);
    // STACK pattern (CUI's own FAB uses the same shape): the empty CUI
    // icon button owns all behaviour (hover / press / focus / tooltip /
    // hand cursor) and the raster icon paints above it, centred. The
    // image leaf is not interactive, so clicks still reach the button.
    cui_button_opts bo{};
    if (opts) bo = *opts;
    if (!bo.tooltip) bo.tooltip = packId;
    cui_box st{};
    st.dir = CUI_STACK;
    st.align = CUI_ALIGN_CENTER;
    st.justify = CUI_JUSTIFY_CENTER;
    cui_box_begin(ui, &st);
    bool clicked = cui_icon_button_ex(ui, "", &bo);
    cui_image_opts io{};
    io.width = CUI_PX(px);
    io.height = CUI_PX(px);
    if (bo.selected) io.tint = CUI_COLOR_ACCENT;
    cui_image_ex(ui, tex, &io);
    cui_box_end(ui);
    return clicked;
}

bool empty_state(cui_ctx *ui, const char *id, bool dark, bool persian,
                 const char *cuiFallbackIcon, const char *titleOverride,
                 const char *descriptionOverride) {
    cui_texture tex = id ? empty_texture(ui, id, dark) : 0;
    EmptyStrings s = empty_strings(id, persian);
    const char *title = titleOverride ? titleOverride : s.title;
    const char *desc = descriptionOverride ? descriptionOverride : s.description;
    const char *cta = s.cta;
    if (!tex) {
        cui_empty_opts eo{};
        eo.icon = cuiFallbackIcon;
        eo.description = desc;
        eo.action = (cta && *cta) ? cta : nullptr;
        return cui_empty_state_ex(ui, title ? title : "", &eo);
    }
    // Pack illustration (320x220) drawn at 200x138, then the pack strings.
    cui_box col{};
    col.align = CUI_ALIGN_CENTER;
    col.gap = 8;
    cui_column_begin(ui, &col);
    cui_image_opts io{};
    io.width = CUI_PX(200);
    io.height = CUI_PX(138);
    cui_image_ex(ui, tex, &io);
    if (title && *title) cui_label(ui, title);
    if (desc && *desc) cui_label(ui, desc);
    bool clicked = false;
    if (cta && *cta) {
        cui_button_opts bo{};
        if (cui_button_ex(ui, cta, &bo)) clicked = true;
    }
    cui_box_end(ui);
    return clicked;
}

void wallpaper_image(cui_ctx *ui, const char *id, bool dark) {
    cui_texture tex = id ? wallpaper_texture(ui, id, dark) : 0;
    if (!tex) return;
    cui_image_opts io{};
    io.width = CUI_FILL;
    io.height = CUI_FILL;
    cui_image_ex(ui, tex, &io);
}

}  // namespace telim::fluid_assets
