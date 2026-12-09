// Telim UI kit — CUI-native equivalents of the tdesktop base widgets this
// tranche needs (login + shell only). The full kit grows in later tranches.
//
// Everything here is fresh Telim code on top of CUI v1.5.0 components:
//   * kit_code_input — per-digit code boxes (intro_code_input.cpp behaviour:
//     type to fill left-to-right and auto-advance, Backspace clears and
//     moves back, paste fills from the clipboard, auto-submit when full).
//   * kit_field — labelled text field with hint / inline error / password.
//   * kit_confirm_box — modal confirm box (terms box rule: `persistent`
//     means Esc / outside click cannot close it).
//   * kit_qr_image — renders a QR matrix as a texture (white card, black
//     modules, quiet zone); the caller owns the KitQrCache.
//
// Behaviour reference only (GPLv3): no tdesktop code is used here.

#pragma once

#include <cui/cui.h>

#include <string>

#include "qr.h"

namespace telim::kit {

// Digit-box code entry. `buf` holds the digits contiguously
// (null-terminated, at most `length` digits, cap >= length + 1).
// Returns a bitmask: KitCodeComplete (all boxes filled) and/or
// KitCodeSubmitted (Enter pressed in a box).
enum {
    KitCodeComplete = 1,
    KitCodeSubmitted = 2,
};
int codeInput(cui_ctx *ui, const char *id, char *buf, size_t cap, int length,
              bool autofocus, const char *error);

struct FieldOpts {
    const char *label = nullptr;
    const char *placeholder = nullptr;
    const char *hint = nullptr;
    const char *error = nullptr;  // inline error text below (red)
    bool password = false;        // masked, with CUI's eye button
    bool autofocus = false;
    bool disabled = false;
};
// Returns CUI_CHANGED / CUI_SUBMITTED flags (see cui.h).
int field(cui_ctx *ui, const char *id, char *buf, size_t cap, const FieldOpts &opts);

// Modal confirm box. Call every frame while *open. Returns 1 when the user
// confirms, -1 when the user cancels or closes the box, 0 while it is
// still open. When `persistent` is true, Esc / outside click cannot close
// it (the terms-box rule); the caller must still offer a button that
// closes it. `danger` styles the confirm button as destructive.
int confirmBox(cui_ctx *ui, const char *title, const char *body,
               const char *confirmLabel, const char *cancelLabel, bool danger,
               bool persistent, bool *open);

// QR image cache owned by the caller (one per QR screen). The texture is
// recreated only when the link or the matrix size changes.
struct QrCache {
    cui_texture tex = 0;
    std::string key;
    int size = 0;
};
void qrImage(cui_ctx *ui, const qr::Matrix &m, const std::string &key,
             float sizePx, QrCache &cache);
void qrCacheDestroy(cui_ctx *ui, QrCache &cache);

}  // namespace telim::kit
