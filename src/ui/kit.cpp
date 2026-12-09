// Telim UI kit — see kit.h.

#include "ui/kit.h"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace telim::kit {

namespace {

// One digit-box id: "<base>#<index>". The focused box gets a
// generation suffix ("<base>#<index>#f<gen>") so its edit state is
// re-created and CUI's init-time autofocus lands on it: pinned CUI
// v1.5.0 has no programmatic focus setter (cui_focus_id arrived after
// 1.5.0), so focus moves are done by re-keying the target box.
void boxId(const char *base, int index, int gen, char *out, size_t cap) {
    if (gen > 0)
        std::snprintf(out, cap, "%s#%d#f%d", base, index, gen);
    else
        std::snprintf(out, cap, "%s#%d", base, index);
}

bool isDigit(char c) { return c >= '0' && c <= '9'; }

}  // namespace

int codeInput(cui_ctx *ui, const char *id, char *buf, size_t cap, int length,
              bool autofocus, const char *error) {
    if (length <= 0 || cap < (size_t)length + 1) return 0;
    buf[length] = '\0';
    // Drop anything that is not a digit (letters shake the box in
    // tdesktop; here they are rejected outright).
    for (int i = 0; i < length; i++)
        if (buf[i] != '\0' && !isDigit(buf[i])) buf[i] = '\0';

    int result = 0;
    int filled = 0;
    for (int i = 0; i < length; i++)
        if (buf[i] != '\0') filled++;
    if (filled == length) result |= KitCodeComplete;

    cui_box row{};
    row.dir = CUI_ROW;
    row.gap = 10;
    row.width = CUI_FILL;
    row.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &row);

    // The box the user just typed in: focus moves after the row is drawn
    // (focusing mid-row would disturb the input CUI is processing).
    // Focus target + generation per code field (see boxId): bumping the
    // generation re-keys the target box so autofocus lands on it.
    static std::map<std::string, int> s_focusTarget;
    static std::map<std::string, int> s_focusGen;
    std::string baseId(id);
    int focusTarget = -1;
    auto tit = s_focusTarget.find(baseId);
    if (tit != s_focusTarget.end()) focusTarget = tit->second;
    if (focusTarget < 0 && autofocus) focusTarget = 0;
    int focusGen = 0;
    auto git = s_focusGen.find(baseId);
    if (git != s_focusGen.end()) focusGen = git->second;
    // All boxes cleared externally (wrong code): focus returns to box 0.
    if (filled == 0 && focusTarget != 0) {
        focusTarget = 0;
        focusGen++;
        s_focusTarget[baseId] = focusTarget;
        s_focusGen[baseId] = focusGen;
    }
    int focusNext = -1;
    for (int i = 0; i < length; i++) {
        char cell[32] = {0};
        if (buf[i] != '\0') {
            cell[0] = buf[i];
            cell[1] = '\0';
        }
        char bid[96];
        boxId(id, i, i == focusTarget ? focusGen : 0, bid, sizeof bid);
        cui_input_opts io{};
        io.size = CUI_SIZE_LG;
        io.width = CUI_PX(48);
        io.height = 50;
        io.autofocus = (i == focusTarget);
        int ev = cui_input_ex(ui, bid, cell, sizeof cell, &io);
        if (ev & CUI_SUBMITTED) result |= KitCodeSubmitted;
        if (!(ev & CUI_CHANGED)) continue;
        size_t n = std::strlen(cell);
        if (n == 0) {
            // Cleared (Backspace): clear the digit and move back.
            if (buf[i] != '\0') {
                buf[i] = '\0';
                if (i > 0) focusNext = i - 1;
            }
        } else if (n == 1 && isDigit(cell[0])) {
            if (buf[i] != cell[0]) {
                buf[i] = cell[0];
                if (i + 1 < length) focusNext = i + 1;
            }
        } else {
            // Pasted text: distribute its digits across this box onwards.
            int at = i;
            for (size_t k = 0; k < n && at < length; k++) {
                if (!isDigit(cell[k])) continue;
                buf[at++] = cell[k];
            }
            focusNext = at < length ? at : length - 1;
        }
    }
    cui_box_end(ui);

    if (error && error[0] != '\0') {
        cui_text_opts to{};
        to.font = CUI_FONT_BODY;
        to.size = 13;
        to.color = CUI_COLOR_DANGER;
        cui_text_ex(ui, error, &to);
    }

    if (focusNext >= 0 && focusNext != focusTarget) {
        s_focusTarget[baseId] = focusNext;
        s_focusGen[baseId] = focusGen + 1;
    }

    filled = 0;
    for (int i = 0; i < length; i++)
        if (buf[i] != '\0') filled++;
    if (filled == length) result |= KitCodeComplete;
    return result;
}

int field(cui_ctx *ui, const char *id, char *buf, size_t cap, const FieldOpts &opts) {
    cui_input_opts io{};
    io.label = opts.label;
    io.placeholder = opts.placeholder;
    io.hint = opts.hint;
    io.error = opts.error;
    io.password = opts.password;
    io.autofocus = opts.autofocus;
    io.disabled = opts.disabled;
    return cui_input_ex(ui, id, buf, cap, &io);
}

int confirmBox(cui_ctx *ui, const char *title, const char *body,
               const char *confirmLabel, const char *cancelLabel, bool danger,
               bool persistent, bool *open) {
    if (!open || !*open) return 0;
    cui_dialog_opts do_{};
    do_.width = 440;
    do_.persistent = persistent;
    // A persistent box has no other way out (Esc / outside click are
    // already blocked): hide the corner X too, so the X cannot act as
    // a silent Decline/Cancel.
    do_.no_close_button = persistent;
    if (!cui_dialog_begin(ui, title, open, &do_)) {
        *open = false;
        return -1;
    }
    cui_text_opts to{};
    to.font = CUI_FONT_BODY;
    to.size = 13;
    to.color = CUI_COLOR_FOREGROUND;
    cui_text_ex(ui, body, &to);
    cui_gap(ui, 8);
    cui_box row{};
    row.dir = CUI_ROW;
    row.gap = 8;
    row.width = CUI_FILL;
    cui_row_begin(ui, &row);
    cui_spacer(ui);
    bool confirmed = false;
    bool cancelled = false;
    if (cancelLabel) {
        cui_button_opts bo{};
        if (cui_button_ex(ui, cancelLabel, &bo)) cancelled = true;
    }
    {
        cui_button_opts bo{};
        bo.variant = danger ? CUI_BUTTON_DANGER : CUI_BUTTON_PRIMARY;
        if (cui_button_ex(ui, confirmLabel, &bo)) confirmed = true;
    }
    cui_box_end(ui);
    cui_dialog_end(ui);
    if (confirmed) {
        *open = false;
        return 1;
    }
    if (cancelled || !*open) {
        *open = false;
        return -1;
    }
    return 0;
}

void qrImage(cui_ctx *ui, const qr::Matrix &m, const std::string &key,
             float sizePx, QrCache &cache) {
    if (m.size <= 0) return;
    if (cache.tex == 0 || cache.key != key || cache.size != m.size) {
        if (cache.tex != 0) cui_image_destroy(ui, cache.tex);
        // Quiet zone of 4 modules around the matrix, white card.
        const int quiet = 4;
        const int px = m.size + 2 * quiet;
        std::vector<unsigned char> rgba((size_t)px * px * 4);
        for (int y = 0; y < px; y++) {
            for (int x = 0; x < px; x++) {
                size_t off = ((size_t)y * px + x) * 4;
                bool dark = false;
                int mx = x - quiet, my = y - quiet;
                if (mx >= 0 && mx < m.size && my >= 0 && my < m.size)
                    dark = m.at(mx, my);
                unsigned char v = dark ? 0 : 255;
                rgba[off] = v;
                rgba[off + 1] = v;
                rgba[off + 2] = v;
                rgba[off + 3] = 255;
            }
        }
        cache.tex = cui_image_create(ui, px, px, rgba.data());
        cache.key = key;
        cache.size = m.size;
    }
    cui_image_opts io{};
    io.width = CUI_PX((int)sizePx);
    io.height = CUI_PX((int)sizePx);
    io.radius = 12;
    cui_image_ex(ui, cache.tex, &io);
}

void qrCacheDestroy(cui_ctx *ui, QrCache &cache) {
    if (cache.tex != 0) cui_image_destroy(ui, cache.tex);
    cache.tex = 0;
    cache.key.clear();
    cache.size = 0;
}

}  // namespace telim::kit
