// Telim — stories viewer implementation. See stories.h for the
// design and the documented defaults.

#include "stories.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "../apiwrap/api_wrap.h"
#include "../media/ffmpeg_util.h"

namespace telim::ui::stories {
namespace {

// Photo stories auto-advance after this many seconds. UNVERIFIED in
// the tdesktop review (media.md §2.8) — a Telim default, documented.
constexpr double kPhotoStorySeconds = 5.0;

double nowSeconds() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

void text(cui_ctx *ui, const std::string &s) {
    cui_text_opts o{};
    cui_text_ex(ui, s.c_str(), &o);
}

bool button(cui_ctx *ui, const char *label, bool disabled = false) {
    cui_button_opts o{};
    o.disabled = disabled;
    return cui_button_ex(ui, label, &o);
}

void destroyTexture(cui_ctx *ui, StoriesState &st) {
    if (st.tex) {
        cui_image_destroy(ui, st.tex);
        st.tex = 0;
        st.texW = st.texH = 0;
    }
}

void loadItem(cui_ctx *ui, StoriesState &st) {
    st.loaded = false;
    st.error.clear();
    st.chosenReaction.clear();
    st.replyBuf[0] = '\0';
    st.startedAt = nowSeconds();
    st.paused = false;
    destroyTexture(ui, st);
    st.player.reset();
    const StoryItem &it = st.stories[st.index];
    if (!it.isLocal || it.path.empty()) {
        st.error = "Story media not downloaded yet.";
        return;
    }
    if (it.mediaKind == "photo") {
        int w = 0, h = 0;
        st.tex = cui_image_load(ui, it.path.c_str(), &w, &h);
        if (!st.tex) {
            media::Image img;
            if (media::decodeImageFile(it.path, img)) {
                st.tex = cui_image_create(ui, img.w, img.h, img.rgba.data());
                w = img.w;
                h = img.h;
            }
        }
        st.texW = w;
        st.texH = h;
        st.loaded = st.tex != 0;
        if (!st.loaded) st.error = "Cannot open story image.";
    } else if (it.mediaKind == "video") {
        st.player = std::make_unique<media::StreamPlayer>();
        if (!st.player->openLocal(it.path)) {
            st.error = st.player->error();
            st.player.reset();
            return;
        }
        st.player->play();
        st.lastTick = nowSeconds();
        st.loaded = true;
    } else {
        st.error = "Unsupported story type: " + it.mediaKind;
    }
}

void step(StoriesState &st, int delta, cui_ctx *ui) {
    int n = (int)st.stories.size();
    int next = st.index + delta;
    if (next < 0 || next >= n) return;
    st.index = next;
    loadItem(ui, st);
}

}  // namespace

void openStories(StoriesState &st, std::vector<StoryItem> stories,
                 int startIndex) {
    st.stories = std::move(stories);
    st.index = std::max(0, std::min(startIndex, (int)st.stories.size() - 1));
    st.open = true;
    st.tex = 0;
    st.player.reset();
    st.loaded = false;
    st.error.clear();
}

void closeStories(StoriesState &st) {
    st.open = false;
    st.player.reset();
}

bool drawStoriesViewer(cui_ctx *ui, StoriesState &st, telim::ApiWrap *api) {
    if (!st.open || st.stories.empty()) return false;
    if (!st.loaded && st.error.empty()) loadItem(ui, st);

    bool open = true;
    cui_dialog_opts do_{};
    do_.width = 560;
    const StoryItem &it = st.stories[st.index];
    std::string title = it.posterName.empty() ? "Story" : it.posterName;
    if (!cui_dialog_begin(ui, title.c_str(), &open, &do_)) {
        destroyTexture(ui, st);
        st.player.reset();
        st.open = false;
        return true;
    }

    // Progress segments across siblings.
    {
        cui_box row{};
        cui_row_begin(ui, &row);
        for (int i = 0; i < (int)st.stories.size(); i++) {
            float p = 0;
            if (i < st.index) p = 1;
            else if (i == st.index) {
                if (st.player) {
                    double d = st.player->durationSeconds();
                    p = d > 0 ? (float)(st.player->positionSeconds() / d) : 0;
                } else {
                    p = (float)std::min(1.0, (nowSeconds() - st.startedAt) /
                                                kPhotoStorySeconds);
                }
            }
            cui_progress_opts po{};
            cui_progress_ex(ui, p, &po);
        }
        cui_box_end(ui);
    }

    // Media.
    if (!st.error.empty()) {
        text(ui, st.error);
    } else if (it.mediaKind == "photo" && st.tex) {
        cui_image_opts io{};
        io.width = CUI_FILL;
        io.height = CUI_PX(420);
        cui_image_ex(ui, st.tex, &io);
    } else if (it.mediaKind == "video" && st.player) {
        double now = nowSeconds();
        if (!st.paused && st.player->tick(now)) {
            const media::Image &f = st.player->currentFrame();
            if (f.valid()) {
                if (!st.tex || st.texW != f.w || st.texH != f.h) {
                    destroyTexture(ui, st);
                    st.tex = cui_image_create(ui, f.w, f.h, f.rgba.data());
                    st.texW = f.w;
                    st.texH = f.h;
                } else {
                    cui_image_update(ui, st.tex, 0, 0, f.w, f.h,
                                     f.rgba.data(), 0);
                }
            }
        }
        st.lastTick = now;
        if (st.tex) {
            cui_image_opts io{};
            io.width = CUI_FILL;
            io.height = CUI_PX(420);
            cui_image_ex(ui, st.tex, &io);
        }
        cui_box row{};
        cui_row_begin(ui, &row);
        if (button(ui, st.player->playing() ? "Pause" : "Play"))
            st.player->togglePlay();
        if (button(ui, st.paused ? "Resume" : "Hold")) st.paused = !st.paused;
        cui_box_end(ui);
    }

    if (!it.caption.empty()) text(ui, it.caption);
    if (it.expiresAt > 0) {
        int64_t left = it.expiresAt - (int64_t)std::time(nullptr);
        char buf[64];
        std::snprintf(buf, sizeof buf, "Expires in %lld h %lld m",
                      (long long)(left / 3600), (long long)((left % 3600) / 60));
        cui_muted(ui, buf);
    }

    // Reactions row.
    cui_box rrow{};
    cui_row_begin(ui, &rrow);
    cui_muted(ui, "React:");
    const char *emojis[] = {"❤️", "👍", "🔥", "😮", "😢"};
    for (const char *e : emojis) {
        if (button(ui, e)) {
            st.chosenReaction = e;
            if (api) {
                // reactionTypeEmoji {emoji}
                telim::Json rt = telim::Json::makeObj();
                rt.set("@type", telim::Json::makeStr("reactionTypeEmoji"));
                rt.set("emoji", telim::Json::makeStr(e));
                api->stories().setStoryReaction(it.chatId, it.id, rt, true);
            }
        }
    }
    if (!st.chosenReaction.empty())
        text(ui, "You reacted " + st.chosenReaction);
    cui_box_end(ui);

    // Reply box (sends a plain message to the poster chat; full story
    // replies with the story context are P3).
    if (it.canBeReplied) {
        cui_input_opts io{};
        io.placeholder = "Reply to story…";
        io.width = CUI_FILL;
        cui_textarea_ex(ui, "story-reply", st.replyBuf, sizeof st.replyBuf,
                        &io);
        if (button(ui, "Send reply", st.replyBuf[0] == '\0')) {
            if (api) {
                api->sendText(it.chatId, st.replyBuf);
                cui_toast_ex(ui, "Reply sent", nullptr);
            } else {
                cui_toast_ex(ui, "Reply needs a connection", nullptr);
            }
            st.replyBuf[0] = '\0';
        }
    }

    // Stealth toggle (Premium-gated, honest state).
    if (api) {
        if (api->session().isPremium()) {
            if (button(ui, st.stealthOn ? "Stealth: on" : "Stealth: off")) {
                api->stories().activateStoryStealthMode();
                st.stealthOn = !st.stealthOn;
            }
        } else {
            cui_muted(ui, "Stealth mode needs Telegram Premium");
        }
    }

    // Sibling navigation + auto-advance.
    cui_box nrow{};
    cui_row_begin(ui, &nrow);
    if (button(ui, "‹ Prev", st.index <= 0)) step(st, -1, ui);
    if (button(ui, "Next ›", st.index + 1 >= (int)st.stories.size()))
        step(st, 1, ui);
    cui_box_end(ui);
    if (cui_key_pressed(ui, CUI_KEY_LEFT)) step(st, -1, ui);
    if (cui_key_pressed(ui, CUI_KEY_RIGHT)) step(st, 1, ui);
    if (!st.paused) {
        bool advance = false;
        if (st.player) {
            // The player stops itself at the end (playing_ = false at
            // position == duration, streaming.cpp tick).
            double d = st.player->durationSeconds();
            double p = st.player->positionSeconds();
            advance = d > 0 && p > 0 && !st.player->playing() &&
                      p >= d - 0.05;
        } else {
            advance = nowSeconds() - st.startedAt >= kPhotoStorySeconds;
        }
        if (advance) {
            if (st.index + 1 < (int)st.stories.size())
                step(st, 1, ui);
            else
                open = false;  // last story: close the viewer
        }
    }

    cui_dialog_end(ui);
    if (!open) {
        destroyTexture(ui, st);
        st.player.reset();
        st.open = false;
        return true;
    }
    return false;
}

}  // namespace telim::ui::stories
