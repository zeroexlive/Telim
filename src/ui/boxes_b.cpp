// Telim — Boxes B tranche implementation. See boxes_b.h for the spec
// and the TDLib verification notes. Fresh code on CUI v1.5.0; no
// tdesktop code.

#include "ui/boxes_b.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>

#include <cui/cui_app.h>

#include "api/managers.h"

namespace telim::boxesb {

namespace {

int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch())
        .count();
}

void text(cui_ctx *ui, const char *s, cui_font font, float size,
          cui_color color, bool nowrap, cui_size width) {
    cui_text_opts o{};
    o.font = font;
    o.size = size;
    o.color = color;
    o.nowrap = nowrap;
    o.width = width;
    cui_text_ex(ui, s, &o);
}

void muted(cui_ctx *ui, const char *s) {
    cui_muted(ui, s);
}

void gap(cui_ctx *ui, float px) { cui_gap(ui, px); }

// Footer row: Cancel (left) + primary action (right). Returns
// 1 when the primary button was pressed, -1 on Cancel, 0 otherwise.
int footer(cui_ctx *ui, const char *primary, bool primaryEnabled,
           bool primaryIsDanger = false) {
    int result = 0;
    cui_box row{};
    row.dir = CUI_ROW;
    row.gap = 8;
    row.width = CUI_FILL;
    row.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &row);
    cui_spacer(ui);
    cui_button_opts cbo{};
    if (cui_button_ex(ui, "Cancel", &cbo)) result = -1;
    cui_button_opts pbo{};
    pbo.variant = primaryIsDanger ? CUI_BUTTON_DANGER : CUI_BUTTON_PRIMARY;
    pbo.disabled = !primaryEnabled;
    if (cui_button_ex(ui, primary, &pbo)) result = 1;
    cui_box_end(ui);
    return result;
}

// The @extra of a frame, or 0 when absent.
int64_t frameExtra(const Json &frame) {
    const Json *e = frame.find("@extra");
    return e ? e->asInt() : 0;
}

std::string frameType(const Json &frame) { return frame.tdType(); }

std::string frameError(const Json &frame) {
    if (frameType(frame) != "error") return "";
    const Json *m = frame.find("message");
    return m ? m->asString() : std::string("Unknown error");
}

}  // namespace

// ---------------------------------------------------------------- ringtones
int64_t ringtonesSelectedSoundId(const RingtonesState &state) {
    if (state.selected == 0) return -1;  // Default
    if (state.selected == 1) return 0;   // No sound
    size_t idx = (size_t)(state.selected - 2);
    if (idx >= state.sounds.size()) return -1;
    return state.sounds[idx].id;
}

int64_t requestRingtones(ApiWrap &api, RingtonesState &state) {
    if (state.pendingExtra != 0) return 0;
    int64_t ex = api.ringtones().getSavedNotificationSounds();
    state.pendingExtra = ex;
    return ex;
}

bool applyRingtonesResponse(RingtonesState &state, const Json &frame) {
    if (state.uploadExtra != 0 && frameExtra(frame) == state.uploadExtra) {
        state.uploadExtra = 0;
        if (frameType(frame) == "notificationSound") {
            api::NotificationSoundInfo info =
                api::parseNotificationSound(frame);
            if (info.id != 0) {
                RingtoneRow row;
                row.id = info.id;
                row.name = api::ringtoneDisplayName(info);
                row.duration = info.duration;
                state.sounds.push_back(row);
                state.selected = (int)state.sounds.size() + 1;
                state.status = "Ringtone uploaded and selected.";
            }
        } else if (frameType(frame) == "error") {
            state.status = "Upload failed: " + frameError(frame);
        }
        return true;
    }
    if (state.pendingExtra == 0 ||
        frameExtra(frame) != state.pendingExtra)
        return false;
    state.pendingExtra = 0;
    state.loaded = true;
    if (frameType(frame) == "notificationSounds") {
        state.sounds.clear();
        for (const api::NotificationSoundInfo &info :
             api::parseNotificationSounds(frame)) {
            RingtoneRow row;
            row.id = info.id;
            row.name = api::ringtoneDisplayName(info);
            row.duration = info.duration;
            state.sounds.push_back(row);
        }
        // The previously chosen sound may be gone: fall back to
        // Default (tdesktop ringtones_box.cpp:276-280).
        if (state.selected >= 2 &&
            (size_t)(state.selected - 2) >= state.sounds.size())
            state.selected = 0;
        state.status.clear();
    } else if (frameType(frame) == "error") {
        state.status = "Could not load ringtones: " + frameError(frame);
    }
    return true;
}

void seedMockRingtones(RingtonesState &state) {
    state.sounds = {
        {1001, "Morning Chime", 2, true},
        {1002, "Soft Bell", 3, true},
        {1003, "Voice message 2026-12-09", 1, true},
    };
    state.loaded = true;
    state.selected = 2;  // pre-select the first mock sound
    state.status.clear();
}

int drawRingtonesBox(cui_ctx *ui, RingtonesState &state, bool mock) {
    int result = 0;
    if (!ui || !state.open) return 0;
    bool open = state.open;
    cui_dialog_opts do_{};
    do_.width = 420;
    if (!cui_dialog_begin(ui, "Ringtones", &open, &do_)) {
        state.open = false;
        return -1;
    }
    state.open = open;

    if (!state.loaded) {
        text(ui, "Loading…", CUI_FONT_BODY, 13, CUI_COLOR_TEXT_SECONDARY,
             false, CUI_FILL);
        cui_dialog_end(ui);
        return 0;
    }
    if (mock)
        muted(ui, "MOCK — demo sounds; nothing is uploaded or saved "
                  "to the server.");
    text(ui, "Notification sound", CUI_FONT_BODY, 13,
         CUI_COLOR_FOREGROUND, false, CUI_FILL);
    gap(ui, 4);
    std::vector<std::string> labels = {"Default", "No sound"};
    for (const RingtoneRow &r : state.sounds) {
        std::string label = r.name;
        if (r.duration > 0) {
            label += " (";
            label += std::to_string(r.duration);
            label += "s)";
        }
        labels.push_back(label);
    }
    std::vector<const char *> items;
    items.reserve(labels.size());
    for (const std::string &l : labels) items.push_back(l.c_str());
    int sel = state.selected;
    if (cui_radio_group(ui, "ringtones-choice", items.data(),
                        (int)items.size(), &sel))
        state.selected = sel;
    gap(ui, 8);
    // Upload a new ringtone (tdesktop: mp3 file dialog). In mock mode
    // the pick is added as a labelled mock row; live it is sent via
    // addSavedNotificationSound by main.cpp (see the return path).
    if (cui_button_ex(ui, "+ Upload ringtone", nullptr)) {
        cui_file_dialog_opts fopts{};
        fopts.kind = CUI_FILE_OPEN;
        fopts.title = "Choose a ringtone";
        fopts.filter_name = "Audio files";
        fopts.filter = "mp3";
        char picked[512] = "";
        if (cui_app_file_dialog(nullptr, &fopts, picked, sizeof picked)) {
            if (mock) {
                std::string base = picked;
                size_t slash = base.find_last_of("/\\");
                if (slash != std::string::npos) base = base.substr(slash + 1);
                RingtoneRow row;
                row.id = 2000 + (int64_t)state.sounds.size();
                row.name = api::ringtoneDisplayName(
                    api::NotificationSoundInfo{row.id, 0, 0, base, ""});
                row.duration = 0;
                row.mock = true;
                state.sounds.push_back(row);
                state.selected = (int)state.sounds.size() + 1;
                state.status = "Mock upload: " + base +
                               " (not sent anywhere).";
            } else {
                // Live upload is issued by main.cpp from the pending
                // path below (the dialog result is stashed here).
                std::snprintf(state.uploadPath, sizeof state.uploadPath,
                              "%s", picked);
                state.uploadPending = true;
            }
        }
    }
    // Delete the selected custom ringtone.
    if (state.selected >= 2) {
        gap(ui, 4);
        if (state.deleteArmed) {
            cui_button_opts dbo{};
            dbo.variant = CUI_BUTTON_DANGER;
            if (cui_button_ex(ui, "Delete this ringtone", &dbo)) {
                size_t idx = (size_t)(state.selected - 2);
                if (mock) {
                    state.sounds.erase(state.sounds.begin() +
                                       (std::ptrdiff_t)idx);
                    state.selected = 0;
                    state.deleteArmed = false;
                    state.status = "Mock ringtone deleted locally.";
                } else {
                    // Live delete is issued by main.cpp from
                    // deletePendingId; the row is removed locally
                    // once the request is sent (see main.cpp).
                    state.deletePendingId =
                        state.sounds[idx].id;
                    state.deleteArmed = false;
                }
            }
            if (cui_button_ex(ui, "Keep it", nullptr))
                state.deleteArmed = false;
        } else if (cui_button_ex(ui, "Delete selected ringtone", nullptr)) {
            state.deleteArmed = true;
        }
    }
    gap(ui, 8);
    // Volume slider with live preview (tdesktop: dragging plays the
    // selected sound at the dragged volume). Telim has no ringtone
    // preview hookup yet — the slider is stored and applied with the
    // save; the note says so instead of pretending to play audio.
    float vol = state.volume;
    cui_slider_opts so{};
    so.show_value = true;
    so.format = "%.0f%%";
    if (cui_slider_ex(ui, "Volume", &vol, 0, 100, &so))
        state.volume = vol;
    muted(ui, "Preview playback is not wired yet (TODO): the volume "
              "is saved with the choice; no sound is played here.");
    if (!state.status.empty()) {
        gap(ui, 4);
        text(ui, state.status.c_str(), CUI_FONT_BODY, 12,
             CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
    }
    gap(ui, 8);
    int f = footer(ui, "Save", true);
    if (f == 1) {
        result = 1;
        state.open = false;
    } else if (f == -1) {
        result = -1;
        state.open = false;
    }
    cui_dialog_end(ui);
    return result;
}

// ------------------------------------------------------- self-destruction
std::vector<int> selfDestructOptions(SelfDestructKind kind) {
    if (kind == SelfDestructKind::Account)
        return {30, 90, 180, 365, 548, 720};
    return {7, 30, 90, 180, 365};
}

std::string selfDestructDaysLabel(int days) {
    if (days <= 25) {
        if (days == 7) return "1 week";
        if (days % 7 == 0) return std::to_string(days / 7) + " weeks";
        return std::to_string(days) + " days";
    }
    int months = (days + 15) / 30;
    if (months <= 1) return "1 month";
    return std::to_string(months) + " months";
}

int selfDestructNearestOption(SelfDestructKind kind, int days) {
    std::vector<int> opts = selfDestructOptions(kind);
    int best = -1;
    int bestDiff = 0;
    for (size_t i = 0; i < opts.size(); i++) {
        int diff = opts[i] > days ? opts[i] - days : days - opts[i];
        if (best < 0 || diff < bestDiff) {
            best = (int)i;
            bestDiff = diff;
        }
    }
    return best;
}

void seedMockSelfDestruct(SelfDestructState &state) {
    state.loading = false;
    state.currentDays =
        state.kind == SelfDestructKind::Account ? 90 : 30;
    state.selected = selfDestructNearestOption(state.kind,
                                               state.currentDays);
    state.status.clear();
}

int drawSelfDestructBox(cui_ctx *ui, SelfDestructState &state, bool mock) {
    int result = 0;
    if (!ui || !state.open) return 0;
    bool open = state.open;
    const char *title = state.kind == SelfDestructKind::Account
                            ? "Delete my account if away for"
                            : "Terminate old sessions after";
    cui_dialog_opts do_{};
    do_.width = 400;
    if (!cui_dialog_begin(ui, title, &open, &do_)) {
        state.open = false;
        return -1;
    }
    state.open = open;

    if (state.loading) {
        text(ui, "Loading…", CUI_FONT_BODY, 13, CUI_COLOR_TEXT_SECONDARY,
             false, CUI_FILL);
        gap(ui, 8);
        if (footer(ui, "Save", false) == -1) {
            result = -1;
            state.open = false;
        }
        cui_dialog_end(ui);
        return result;
    }

    if (state.kind == SelfDestructKind::Account)
        muted(ui, "Your account and all its data will be deleted "
                  "automatically after this period of inactivity.");
    else
        muted(ui, "Sessions that have been inactive for this long "
                  "are terminated automatically.");
    if (mock)
        muted(ui, "MOCK — the choice is stored locally only; nothing "
                  "is sent to the server.");
    gap(ui, 4);
    std::vector<int> opts = selfDestructOptions(state.kind);
    std::vector<std::string> labels;
    for (int d : opts) labels.push_back(selfDestructDaysLabel(d));
    std::vector<const char *> items;
    items.reserve(labels.size());
    for (const std::string &l : labels) items.push_back(l.c_str());
    int sel = state.selected;
    if (cui_radio_group(ui, "selfdestruct-choice", items.data(),
                        (int)items.size(), &sel))
        state.selected = sel;
    if (!state.status.empty()) {
        gap(ui, 4);
        text(ui, state.status.c_str(), CUI_FONT_BODY, 12,
             CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
    }

    // "Delete account now" (Account kind only): cloud-password gate,
    // then deleteAccount("Manual", password) via main.cpp.
    if (state.kind == SelfDestructKind::Account) {
        gap(ui, 8);
        cui_separator(ui);
        if (state.deleteStep == 0) {
            cui_button_opts dbo{};
            dbo.variant = CUI_BUTTON_DANGER;
            dbo.full_width = true;
            if (cui_button_ex(ui, "Delete my account now", &dbo))
                state.deleteStep = 1;
        } else {
            text(ui, "This permanently deletes your account and all "
                     "its data. Enter your two-step verification "
                     "password to confirm.",
                 CUI_FONT_BODY, 12, CUI_COLOR_DANGER, false, CUI_FILL);
            cui_input_opts io{};
            io.label = "Two-step verification password";
            io.placeholder = "Password (empty if none set)";
            io.password = true;
            (void)cui_input_ex(ui, "selfdestruct-password",
                               state.deletePassword,
                               sizeof state.deletePassword, &io);
            if (!state.deleteError.empty())
                text(ui, state.deleteError.c_str(), CUI_FONT_BODY, 12,
                     CUI_COLOR_DANGER, false, CUI_FILL);
            gap(ui, 4);
            cui_box row{};
            row.dir = CUI_ROW;
            row.gap = 8;
            row.width = CUI_FILL;
            row.align = CUI_ALIGN_CENTER;
            cui_row_begin(ui, &row);
            cui_spacer(ui);
            if (cui_button_ex(ui, "Back", nullptr)) state.deleteStep = 0;
            cui_button_opts dbo{};
            dbo.variant = CUI_BUTTON_DANGER;
            if (cui_button_ex(ui, "Delete my account", &dbo)) {
                if (mock) {
                    state.deleteError =
                        "Mock mode: account deletion needs a live "
                        "connection and is never performed here.";
                } else {
                    result = 2;
                    state.open = false;
                }
            }
            cui_box_end(ui);
        }
    }
    if (result != 0) {
        cui_dialog_end(ui);
        return result;
    }
    gap(ui, 8);
    int f = footer(ui, "Save", true);
    if (f == 1) {
        if (mock) {
            state.currentDays = opts[state.selected];
            state.status = "Mock: saved locally (" +
                           selfDestructDaysLabel(state.currentDays) +
                           ") — not sent to the server.";
        }
        result = 1;
        state.open = false;
    } else if (f == -1) {
        result = -1;
        state.open = false;
    }
    cui_dialog_end(ui);
    return result;
}

// ---------------------------------------------------------------- username
std::string usernameStatusText(UsernameStatus status,
                               const std::string &name) {
    switch (status) {
        case UsernameStatus::Idle: return "";
        case UsernameStatus::Checking:
            return "Checking @" + name + "…";
        case UsernameStatus::Available:
            return "✓ @" + name + " is available";
        case UsernameStatus::Occupied:
            return "✗ @" + name + " is already taken";
        case UsernameStatus::Invalid:
            return "✗ @" + name + " is not a valid username";
        case UsernameStatus::TooShort:
            return "✗ Username is too short (minimum 5 characters)";
        case UsernameStatus::TooLong:
            return "✗ Username is too long (maximum 32 characters)";
        case UsernameStatus::BadSymbols:
            return "✗ Usernames can only use letters, digits and "
                   "underscores, and must start with a letter";
        case UsernameStatus::Purchasable:
            return "○ @" + name +
                   " is available for purchase on Fragment";
        case UsernameStatus::Error: return "✗ " + name;
    }
    return "";
}

UsernameStatus mockUsernameCheck(const std::string &name) {
    api::UsernameLocalCheck local = api::validateUsernameLocal(name);
    if (local == api::UsernameLocalCheck::TooShort)
        return UsernameStatus::TooShort;
    if (local == api::UsernameLocalCheck::TooLong)
        return UsernameStatus::TooLong;
    if (local == api::UsernameLocalCheck::BadSymbols)
        return UsernameStatus::BadSymbols;
    static const char *kTaken[] = {"alice", "telegram", "durov",
                                   "telim", "botfather"};
    std::string lower = name;
    for (char &c : lower)
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    for (const char *t : kTaken)
        if (lower == t) return UsernameStatus::Occupied;
    if (lower == "premium") return UsernameStatus::Purchasable;
    return UsernameStatus::Available;
}

void seedMockUsername(UsernameState &state) {
    state.currentUsername = "telim_user";
    state.otherUsernames = {"telim_dev"};
    std::snprintf(state.field, sizeof state.field, "%s",
                  state.currentUsername.c_str());
    state.fieldPrev = state.field;
    state.status = UsernameStatus::Idle;
    state.statusText.clear();
    state.lastChecked.clear();
    state.pendingExtra = 0;
}

int64_t requestUsernameCheck(ApiWrap &api, UsernameState &state) {
    if (state.pendingExtra != 0) return 0;
    std::string name = state.field;
    api::UsernameLocalCheck local = api::validateUsernameLocal(name);
    if (local != api::UsernameLocalCheck::Ok) {
        state.status = local == api::UsernameLocalCheck::TooShort
                           ? UsernameStatus::TooShort
                           : local == api::UsernameLocalCheck::TooLong
                                 ? UsernameStatus::TooLong
                                 : UsernameStatus::BadSymbols;
        state.statusText = usernameStatusText(state.status, name);
        state.lastChecked = name;
        return 0;
    }
    int64_t ex = api.usernames().checkChatUsername(state.chatId, name);
    state.pendingExtra = ex;
    state.status = UsernameStatus::Checking;
    state.statusText = usernameStatusText(state.status, name);
    state.lastChecked = name;
    return ex;
}

bool applyUsernameCheckResponse(UsernameState &state, const Json &frame) {
    if (state.pendingExtra == 0 ||
        frameExtra(frame) != state.pendingExtra)
        return false;
    state.pendingExtra = 0;
    std::string name = state.lastChecked;
    if (frameType(frame) == "error") {
        std::string msg = frameError(frame);
        if (msg == "USERNAME_INVALID") {
            state.status = UsernameStatus::Invalid;
            state.statusText = usernameStatusText(state.status, name);
        } else if (msg == "USERNAME_OCCUPIED") {
            state.status = UsernameStatus::Occupied;
            state.statusText = usernameStatusText(state.status, name);
        } else {
            state.status = UsernameStatus::Error;
            state.statusText = "✗ " + msg;
        }
        return true;
    }
    api::UsernameCheckResult r = api::parseUsernameCheckResult(frame);
    switch (r) {
        case api::UsernameCheckResult::Ok:
            state.status = UsernameStatus::Available;
            break;
        case api::UsernameCheckResult::Invalid:
            state.status = UsernameStatus::Invalid;
            break;
        case api::UsernameCheckResult::Occupied:
            state.status = UsernameStatus::Occupied;
            break;
        case api::UsernameCheckResult::Purchasable:
            state.status = UsernameStatus::Purchasable;
            break;
        case api::UsernameCheckResult::PublicChatsTooMany:
        case api::UsernameCheckResult::PublicGroupsUnavailable:
        case api::UsernameCheckResult::Unknown:
        default:
            state.status = UsernameStatus::Error;
            break;
    }
    if (state.status == UsernameStatus::Error)
        state.statusText = "✗ Username check failed (server result: " +
                           frameType(frame) + ")";
    else
        state.statusText = usernameStatusText(state.status, name);
    return true;
}

int drawUsernameBox(cui_ctx *ui, UsernameState &state, bool mock) {
    int result = 0;
    if (!ui || !state.open) return 0;
    bool open = state.open;
    const char *title = state.isBot ? "Bot username" : "Username";
    cui_dialog_opts do_{};
    do_.width = 400;
    if (!cui_dialog_begin(ui, title, &open, &do_)) {
        state.open = false;
        return -1;
    }
    state.open = open;

    if (!state.currentUsername.empty())
        text(ui, ("Current: @" + state.currentUsername).c_str(),
             CUI_FONT_BODY, 13, CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
    if (mock)
        muted(ui, "MOCK — checks run against a seeded list; nothing "
                  "is sent to the server.");
    gap(ui, 4);
    // Debounced live checking: 600 ms after the last edit, check the
    // new text (live) or evaluate it locally (mock).
    std::string fieldNow = state.field;
    if (fieldNow != state.fieldPrev) {
        state.fieldPrev = fieldNow;
        state.lastEditMs = nowMs();
        if (state.status != UsernameStatus::Checking)
            state.status = UsernameStatus::Idle;
    }
    cui_input_opts io{};
    io.label = "Username";
    io.placeholder = "@username";
    (void)cui_input_ex(ui, "username-field", state.field,
                       sizeof state.field, &io);
    if (state.isBot) {
        muted(ui, "Bot usernames are managed on Fragment — the editor "
                  "is read-only here. Buy a username at fragment.com.");
    } else if (fieldNow != state.lastChecked &&
               state.status != UsernameStatus::Checking &&
               nowMs() - state.lastEditMs > 600) {
        if (mock) {
            state.status = mockUsernameCheck(fieldNow);
            state.statusText =
                usernameStatusText(state.status, fieldNow);
            state.lastChecked = fieldNow;
        } else {
            // Live: the box has no ApiWrap handle (same split as
            // completion.h) — flag it and main.cpp issues the
            // requestUsernameCheck call, then clears the flag.
            state.checkRequested = true;
        }
    }
    if (!state.statusText.empty()) {
        gap(ui, 4);
        cui_color color = state.status == UsernameStatus::Available
                              ? CUI_COLOR_FOREGROUND
                              : state.status == UsernameStatus::Checking ||
                                        state.status == UsernameStatus::Idle
                                    ? CUI_COLOR_TEXT_SECONDARY
                                    : CUI_COLOR_DANGER;
        text(ui, state.statusText.c_str(), CUI_FONT_BODY, 12, color,
             false, CUI_FILL);
    }
    if (state.status == UsernameStatus::Purchasable)
        muted(ui, "Fragment purchase opens in the browser — it is a "
                  "web flow, not an in-app purchase.");
    if (!state.otherUsernames.empty()) {
        gap(ui, 8);
        text(ui, "Other usernames", CUI_FONT_BODY, 13,
             CUI_COLOR_FOREGROUND, false, CUI_FILL);
        for (const std::string &u : state.otherUsernames)
            text(ui, ("@" + u).c_str(), CUI_FONT_BODY, 13,
                 CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
        muted(ui, "Tapping a username loads it into the editor "
                  "(list editing — add/remove/reorder — is a separate "
                  "UsernamesList widget, not built here).");
    }
    if (!state.error.empty()) {
        gap(ui, 4);
        text(ui, state.error.c_str(), CUI_FONT_BODY, 12, CUI_COLOR_DANGER,
             false, CUI_FILL);
    }
    gap(ui, 8);
    if (state.isBot) {
        if (footer(ui, "Close", true) != 0) {
            result = -1;
            state.open = false;
        }
        cui_dialog_end(ui);
        return result;
    }
    bool canSave = state.status == UsernameStatus::Available &&
                   fieldNow != state.currentUsername &&
                   !state.savePending;
    int f = footer(ui, "Save", canSave);
    if (f == 1) {
        if (mock) {
            state.currentUsername = fieldNow;
            state.status = UsernameStatus::Idle;
            state.statusText.clear();
            state.lastChecked.clear();
            state.error.clear();
        }
        result = 1;
        state.open = false;
    } else if (f == -1) {
        result = -1;
        state.open = false;
    }
    cui_dialog_end(ui);
    return result;
}

// ---------------------------------------------------------------- translate
std::string mockTranslateText(const std::string &text,
                              const std::string &toLanguage) {
    // Canned translations for the seeded mock texts only — anything
    // else is a clearly-labelled mock rendering, never a claimed
    // real translation.
    if (text == "The chat component looks perfect for Telim") {
        if (toLanguage == "fr")
            return "Le composant de chat est parfait pour Telim";
        if (toLanguage == "fa")
            return "مولفه چت برای تلیم عالی به نظر می‌رسد";
        if (toLanguage == "en") return text;
    }
    if (text == "Did you see the new CUI release?") {
        if (toLanguage == "fr")
            return "As-tu vu la nouvelle version de CUI ?";
        if (toLanguage == "fa")
            return "نسخه جدید CUI را دیده‌ای؟";
        if (toLanguage == "en") return text;
    }
    return "[MOCK " + toLanguage + "] " + text;
}

bool translateSkipAdd(TranslateState &state, const std::string &code) {
    if (code.empty()) return false;
    for (const std::string &c : state.skipLanguages)
        if (c == code) return false;
    state.skipLanguages.push_back(code);
    return true;
}

bool translateSkipRemove(TranslateState &state, const std::string &code) {
    for (auto it = state.skipLanguages.begin();
         it != state.skipLanguages.end(); ++it) {
        if (*it == code) {
            state.skipLanguages.erase(it);
            return true;
        }
    }
    return false;
}

void seedMockTranslate(TranslateState &state, int64_t chatId,
                       int64_t messageId, const std::string &text) {
    state.chatId = chatId;
    state.messageId = messageId;
    state.originalText = text;
    state.toLanguage = "fr";
    state.langIdx = 5;
    state.tone = "neutral";
    state.loading = false;
    state.translatedText = mockTranslateText(text, "fr");
    state.mockResult = true;
    state.error.clear();
    state.skipLanguages = {"fa"};
}

int64_t requestTranslate(ApiWrap &api, TranslateState &state) {
    if (state.pendingExtra != 0 || state.originalText.empty()) return 0;
    state.loading = true;
    state.error.clear();
    state.translatedText.clear();
    int64_t ex = api.translate().translateMessageText(
        state.chatId, state.messageId, state.toLanguage, state.tone);
    state.pendingExtra = ex;
    return ex;
}

bool applyTranslateResponse(TranslateState &state, const Json &frame) {
    if (state.pendingExtra == 0 ||
        frameExtra(frame) != state.pendingExtra)
        return false;
    state.pendingExtra = 0;
    state.loading = false;
    if (frameType(frame) == "formattedText") {
        state.translatedText = api::parseTranslatedText(frame);
        state.error.clear();
    } else if (frameType(frame) == "error") {
        state.error = "Translation failed: " + frameError(frame);
        state.translatedText.clear();
    }
    return true;
}

int drawTranslateBox(cui_ctx *ui, TranslateState &state, bool mock) {
    int result = 0;
    if (!ui || !state.open) return 0;
    bool open = state.open;
    cui_dialog_opts do_{};
    do_.width = 460;
    if (!cui_dialog_begin(ui, "Translate message", &open, &do_)) {
        state.open = false;
        return -1;
    }
    state.open = open;

    if (mock)
        muted(ui, "MOCK — translation from a canned table; nothing "
                  "is sent to the server.");
    // Original text (collapsible when long, like tdesktop's
    // TranslateShowButton).
    bool longText = state.originalText.size() > 160;
    if (state.showOriginal || !longText) {
        text(ui, state.originalText.c_str(), CUI_FONT_BODY, 13,
             CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
    } else {
        text(ui, (state.originalText.substr(0, 160) + "…").c_str(),
             CUI_FONT_BODY, 13, CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
    }
    if (longText) {
        gap(ui, 4);
        if (cui_button_ex(ui,
                          state.showOriginal ? "Hide original"
                                             : "Show original",
                          nullptr))
            state.showOriginal = !state.showOriginal;
    }
    cui_separator(ui);
    // Target language picker (re-requests on change).
    const std::vector<std::string> &langs =
        api::supportedTranslateLanguages();
    std::vector<std::string> labels;
    for (const std::string &code : langs) {
        std::string name = api::translateLanguageName(code);
        labels.push_back(name.empty() ? code : name + " (" + code + ")");
    }
    std::vector<const char *> items;
    items.reserve(labels.size());
    for (const std::string &l : labels) items.push_back(l.c_str());
    int langIdx = state.langIdx;
    if (cui_select_ex(ui, "translate-language", items.data(),
                      (int)items.size(), &langIdx, nullptr)) {
        state.langIdx = langIdx;
        state.toLanguage = langs[(size_t)langIdx];
        if (mock) {
            state.translatedText =
                mockTranslateText(state.originalText, state.toLanguage);
            state.mockResult = true;
            state.error.clear();
        } else {
            // Live: the box has no ApiWrap handle (same split as
            // completion.h) — flag it and main.cpp issues the
            // requestTranslate call, then clears the flag.
            state.retranslateRequested = true;
        }
    }
    gap(ui, 4);
    std::string langName = api::translateLanguageName(state.toLanguage);
    text(ui,
         ("Translation — " +
          (langName.empty() ? state.toLanguage : langName))
             .c_str(),
         CUI_FONT_BODY, 13, CUI_COLOR_FOREGROUND, false, CUI_FILL);
    gap(ui, 4);
    if (state.loading) {
        text(ui, "Translating…", CUI_FONT_BODY, 13,
             CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
    } else if (!state.error.empty()) {
        text(ui, state.error.c_str(), CUI_FONT_BODY, 12, CUI_COLOR_DANGER,
             false, CUI_FILL);
    } else if (!state.translatedText.empty()) {
        text(ui, state.translatedText.c_str(), CUI_FONT_BODY, 13,
             CUI_COLOR_FOREGROUND, false, CUI_FILL);
        if (state.mockResult)
            muted(ui, "Mock translation — shown for the screenshot; "
                      "not a server result.");
        gap(ui, 4);
        if (cui_button_ex(ui, "Copy translation", nullptr))
            cui_set_clipboard_text(ui, state.translatedText.c_str());
    }
    // "Don't translate these languages" list (local only).
    gap(ui, 8);
    cui_separator(ui);
    text(ui, "Don't translate", CUI_FONT_BODY, 13, CUI_COLOR_FOREGROUND,
         false, CUI_FILL);
    {
        std::string joined;
        for (const std::string &c : state.skipLanguages) {
            if (!joined.empty()) joined += ", ";
            joined += c;
        }
        muted(ui, joined.empty()
                      ? "No languages skipped."
                      : ("Skipped: " + joined).c_str());
    }
    cui_input_opts sio{};
    sio.label = "Add language to skip";
    sio.placeholder = "e.g. fa";
    (void)cui_input_ex(ui, "translate-skip", state.skipBuf,
                       sizeof state.skipBuf, &sio);
    if (cui_button_ex(ui, "Add to skip list", nullptr)) {
        if (translateSkipAdd(state, state.skipBuf)) state.skipBuf[0] = '\0';
    }
    gap(ui, 8);
    if (footer(ui, "OK", true) != 0) {
        result = 1;
        state.open = false;
    }
    cui_dialog_end(ui);
    return result;
}

// ----------------------------------------------------------------- URL auth
void seedMockUrlAuthLogin(UrlAuthState &state) {
    state.variant = UrlAuthVariant::LoginConfirm;
    state.botName = "ExampleBot";
    state.url = "https://example.com/login";
    state.info.kind = api::LoginUrlInfoKind::RequestConfirmation;
    state.info.url = "https://example.com/login";
    state.info.domain = "example.com";
    state.info.botUserId = 123456;
    state.info.requestWriteAccess = true;
    state.infoLoaded = true;
    state.allowWriteAccess = false;
    state.step = UrlAuthStep::Confirm;
    state.status.clear();
    state.resultUrl.clear();
}

void seedMockUrlAuthPhone(UrlAuthState &state, const std::string &userName) {
    state.variant = UrlAuthVariant::PhoneShare;
    state.phoneUserName = userName;
    state.phoneUserId = 777000;
    state.step = UrlAuthStep::Confirm;
    state.status.clear();
}

void seedMockUrlAuthLink(UrlAuthState &state, const std::string &url) {
    state.variant = UrlAuthVariant::OpenLink;
    state.url = url;
    state.step = UrlAuthStep::Confirm;
    state.status.clear();
}

int64_t requestUrlAuthInfo(ApiWrap &api, UrlAuthState &state) {
    if (state.pendingExtra != 0) return 0;
    int64_t ex = api.urlAuth().getLoginUrlInfo(state.chatId,
                                               state.messageId,
                                               state.buttonId);
    state.pendingExtra = ex;
    state.step = UrlAuthStep::Loading;
    return ex;
}

bool applyUrlAuthResponse(UrlAuthState &state, const Json &frame) {
    if (state.pendingExtra == 0 ||
        frameExtra(frame) != state.pendingExtra)
        return false;
    state.pendingExtra = 0;
    if (frameType(frame) == "error") {
        state.step = UrlAuthStep::Failed;
        state.status = "Request failed: " + frameError(frame);
        return true;
    }
    if (frameType(frame) == "loginUrlInfoOpen" ||
        frameType(frame) == "loginUrlInfoRequestConfirmation") {
        state.info = api::parseLoginUrlInfo(frame);
        state.infoLoaded = true;
        state.step = UrlAuthStep::Confirm;
        state.status.clear();
        return true;
    }
    if (frameType(frame) == "httpUrl") {
        const Json *u = frame.find("url");
        state.resultUrl = u ? u->asString() : std::string();
        state.step = UrlAuthStep::Done;
        state.status.clear();
        return true;
    }
    return true;
}

int drawUrlAuthBox(cui_ctx *ui, UrlAuthState &state, bool mock) {
    int result = 0;
    if (!ui || !state.open) return 0;
    bool open = state.open;
    const char *title = state.variant == UrlAuthVariant::LoginConfirm
                            ? "Log in with Telegram"
                            : state.variant == UrlAuthVariant::PhoneShare
                                  ? "Share phone number"
                                  : "Open link";
    cui_dialog_opts do_{};
    do_.width = 420;
    if (!cui_dialog_begin(ui, title, &open, &do_)) {
        state.open = false;
        return -1;
    }
    state.open = open;

    if (mock)
        muted(ui, "MOCK — no real authorisation happens here; the "
                  "result URL is simulated.");
    if (state.variant == UrlAuthVariant::LoginConfirm) {
        if (!state.infoLoaded) {
            text(ui, "Loading…", CUI_FONT_BODY, 13,
                 CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
            cui_dialog_end(ui);
            return 0;
        }
        std::string who = state.botName.empty()
                              ? state.info.domain
                              : state.botName;
        text(ui, ("Log in to " + who + " with your Telegram account?")
                 .c_str(),
             CUI_FONT_BODY, 13, CUI_COLOR_FOREGROUND, false, CUI_FILL);
        gap(ui, 4);
        if (!state.info.domain.empty())
            text(ui, ("Website: " + state.info.domain).c_str(),
                 CUI_FONT_BODY, 12, CUI_COLOR_TEXT_SECONDARY, false,
                 CUI_FILL);
        text(ui, "The site will receive your name and profile photo. "
                 "It will NOT receive your phone number or password.",
             CUI_FONT_BODY, 12, CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
        gap(ui, 4);
        text(ui, "Device: This device", CUI_FONT_BODY, 12,
             CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
        text(ui, mock ? "IP: 127.0.0.1 (mock)" : "IP: (from the session)",
             CUI_FONT_BODY, 12, CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
        gap(ui, 4);
        if (state.info.requestWriteAccess) {
            cui_check_opts co{};
            co.description =
                "Allow the bot to send you messages after login.";
            (void)cui_checkbox_ex(ui, "Allow messages",
                                  &state.allowWriteAccess, &co);
        }
        // Match-codes step: tdesktop shows two codes to compare with
        // the website. TDLib 1.8.71 exposes no such codes (review
        // §17 U20), so Telim does not invent them — the note says so.
        muted(ui, "Anti-phishing note: Telegram Desktop shows match "
                  "codes to compare with the website. TDLib 1.8.71 "
                  "does not expose them, so no codes are shown here — "
                  "check the domain above before logging in.");
        if (state.step == UrlAuthStep::Done && !state.resultUrl.empty()) {
            gap(ui, 4);
            text(ui, "Authorised. Open this link to finish logging in:",
                 CUI_FONT_BODY, 12, CUI_COLOR_FOREGROUND, false, CUI_FILL);
            text(ui, state.resultUrl.c_str(), CUI_FONT_BODY, 12,
                 CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
            if (cui_button_ex(ui, "Copy link", nullptr))
                cui_set_clipboard_text(ui, state.resultUrl.c_str());
        }
        if (!state.status.empty()) {
            gap(ui, 4);
            text(ui, state.status.c_str(), CUI_FONT_BODY, 12,
                 CUI_COLOR_DANGER, false, CUI_FILL);
        }
        gap(ui, 8);
        cui_box row{};
        row.dir = CUI_ROW;
        row.gap = 8;
        row.width = CUI_FILL;
        row.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &row);
        cui_spacer(ui);
        if (cui_button_ex(ui, "Cancel", nullptr)) {
            result = -1;
            state.open = false;
        }
        cui_button_opts lbo{};
        lbo.variant = CUI_BUTTON_PRIMARY;
        lbo.disabled = state.step == UrlAuthStep::Loading;
        if (cui_button_ex(ui, "Log in", &lbo)) {
            if (mock) {
                state.resultUrl =
                    "https://example.com/auth?token=MOCK-TOKEN "
                    "(mock — not a real authorisation)";
                state.step = UrlAuthStep::Done;
                state.status.clear();
            } else {
                // Live: main.cpp issues getLoginUrl; the response
                // lands via applyUrlAuthResponse (step=Done).
                result = 2;
            }
        }
        cui_box_end(ui);
    } else if (state.variant == UrlAuthVariant::PhoneShare) {
        text(ui,
             ("Share your phone number with " + state.phoneUserName +
              "?")
                 .c_str(),
             CUI_FONT_BODY, 13, CUI_COLOR_FOREGROUND, false, CUI_FILL);
        gap(ui, 4);
        text(ui, "The bot will be able to see your phone number.",
             CUI_FONT_BODY, 12, CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
        if (state.step == UrlAuthStep::Done)
            muted(ui, "Phone number shared.");
        if (!state.status.empty())
            text(ui, state.status.c_str(), CUI_FONT_BODY, 12,
                 CUI_COLOR_DANGER, false, CUI_FILL);
        gap(ui, 8);
        cui_box row{};
        row.dir = CUI_ROW;
        row.gap = 8;
        row.width = CUI_FILL;
        row.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &row);
        cui_spacer(ui);
        if (cui_button_ex(ui, "Don't share", nullptr)) {
            result = -1;
            state.open = false;
        }
        cui_button_opts abo{};
        abo.variant = CUI_BUTTON_PRIMARY;
        if (cui_button_ex(ui, "Share", &abo)) {
            if (mock) {
                state.step = UrlAuthStep::Done;
                state.status =
                    "Mock: phone number NOT shared (nothing sent).";
            } else {
                result = 3;
            }
        }
        cui_box_end(ui);
    } else {  // OpenLink
        text(ui, "Open this link?", CUI_FONT_BODY, 13,
             CUI_COLOR_FOREGROUND, false, CUI_FILL);
        gap(ui, 4);
        text(ui, state.url.c_str(), CUI_FONT_BODY, 12,
             CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
        muted(ui, "Telim has no in-app browser: opening copies the "
                  "link to the clipboard instead.");
        gap(ui, 8);
        cui_box row{};
        row.dir = CUI_ROW;
        row.gap = 8;
        row.width = CUI_FILL;
        row.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &row);
        cui_spacer(ui);
        if (cui_button_ex(ui, "Cancel", nullptr)) {
            result = -1;
            state.open = false;
        }
        cui_button_opts obo{};
        obo.variant = CUI_BUTTON_PRIMARY;
        if (cui_button_ex(ui, "Open link", &obo)) {
            cui_set_clipboard_text(ui, state.url.c_str());
            result = 4;
            state.open = false;
        }
        cui_box_end(ui);
    }
    cui_dialog_end(ui);
    return result;
}

}  // namespace telim::boxesb
