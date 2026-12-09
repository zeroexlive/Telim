// Telim — media viewer implementation. See media_viewer.h for the
// design and the documented deviations from tdesktop.

#include "media_viewer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <filesystem>

#include "../apiwrap/api_wrap.h"
#include "../media/ffmpeg_util.h"

namespace telim::ui::mediaviewer {
namespace {

double nowSeconds() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

std::string fmtTime(double seconds) {
    if (seconds < 0) seconds = 0;
    int s = (int)seconds;
    char buf[32];
    std::snprintf(buf, sizeof buf, "%d:%02d", s / 60, s % 60);
    return buf;
}

std::string fmtSize(int64_t bytes) {
    if (bytes < 1024) return std::to_string(bytes) + " B";
    if (bytes < 1024 * 1024) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "%.1f KB", bytes / 1024.0);
        return buf;
    }
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.1f MB", bytes / (1024.0 * 1024.0));
    return buf;
}

void text(cui_ctx *ui, const std::string &s) {
    cui_text_opts o{};
    cui_text_ex(ui, s.c_str(), &o);
}

void mutedText(cui_ctx *ui, const std::string &s) {
    cui_muted(ui, s.c_str());
}

bool button(cui_ctx *ui, const char *label, bool disabled = false) {
    cui_button_opts o{};
    o.disabled = disabled;
    return cui_button_ex(ui, label, &o);
}

void destroyTexture(cui_ctx *ui, ViewerState &st) {
    if (st.tex) {
        cui_image_destroy(ui, st.tex);
        st.tex = 0;
        st.texW = st.texH = 0;
    }
}

void uploadFrame(cui_ctx *ui, ViewerState &st, const media::Image &frame) {
    if (!frame.valid()) return;
    if (!st.tex || st.texW != frame.w || st.texH != frame.h) {
        destroyTexture(ui, st);
        st.tex = cui_image_create(ui, frame.w, frame.h, frame.rgba.data());
        st.texW = frame.w;
        st.texH = frame.h;
    } else {
        cui_image_update(ui, st.tex, 0, 0, frame.w, frame.h,
                         frame.rgba.data(), 0);
    }
}

// Load a photo texture: CUI's loader first (PNG/JPEG via stb_image),
// FFmpeg decode as the fallback (GIF first frame, WebP, BMP, ...).
bool loadPhotoTexture(cui_ctx *ui, ViewerState &st) {
    destroyTexture(ui, st);
    int w = 0, h = 0;
    st.tex = cui_image_load(ui, st.item.path.c_str(), &w, &h);
    if (st.tex) {
        st.texW = w;
        st.texH = h;
        return true;
    }
    media::Image img;
    if (!media::decodeImageFile(st.item.path, img)) return false;
    st.tex = cui_image_create(ui, img.w, img.h, img.rgba.data());
    st.texW = img.w;
    st.texH = img.h;
    return st.tex != 0;
}

void startVideo(ViewerState &st, telim::ApiWrap *api) {
    st.player = std::make_unique<media::StreamPlayer>();
    bool ok = false;
    if (st.item.isLocal) {
        ok = st.player->openLocal(st.item.path);
    } else if (api && st.item.fileId != 0) {
        std::string tmp = std::filesystem::temp_directory_path().string() +
                          "/telim-stream-" +
                          std::to_string(st.item.fileId) + ".bin";
        ok = st.player->openStream(tmp, st.item.size,
                                   (double)st.item.duration);
        if (ok) {
            st.player->setFetchHandler(st.fetchFn);
        }
    }
    if (!ok) {
        st.error = st.player ? st.player->error() : "Cannot open video";
        st.player.reset();
        return;
    }
    st.player->setVolume(st.volume);
    st.player->setSpeed(st.speed);
    st.player->play();
    st.lastTick = nowSeconds();
}

void startAudio(ViewerState &st, media::AudioEngine &audio) {
    // Peaks for the waveform: voice notes carry them in the message;
    // songs get them decoded from the file.
    st.peaks.clear();
    if (!st.item.waveform.empty()) {
        st.peaks.reserve(st.item.waveform.size());
        for (uint8_t b : st.item.waveform) st.peaks.push_back(b / 31.0f);
    } else if (st.item.isLocal) {
        st.peaks = media::waveformPeaks(st.item.path);
    }
    if (!st.item.isLocal || st.item.path.empty()) return;
    media::TrackInfo info;
    info.title = st.item.title.empty() ? st.item.caption : st.item.title;
    info.artist = st.item.performer;
    info.duration = st.item.duration;
    info.messageId = st.item.messageId;
    info.chatId = st.item.chatId;
    audio.playFile(st.item.kind == "voice" ? media::AudioSlot::Voice
                                           : media::AudioSlot::Song,
                   st.item.path, info, 0);
}

void stopAudio(ViewerState &st, media::AudioEngine &audio) {
    audio.stop(st.item.kind == "voice" ? media::AudioSlot::Voice
                                       : media::AudioSlot::Song);
}

void loadItem(cui_ctx *ui, ViewerState &st, media::AudioEngine &audio,
              telim::ApiWrap *api) {
    st.loaded = false;
    st.error.clear();
    st.view = cui_image_view{};
    st.flippedH = st.flippedV = false;
    st.waveProgress = 0;
    // A new item means a new OCR result: reset the recognition state
    // (a stale result must never be shown for a different photo).
    st.ocr = media::OcrState{};
    destroyTexture(ui, st);
    st.player.reset();
    if (st.item.kind == "photo" || st.item.kind == "sticker") {
        if (st.item.isLocal) {
            st.loaded = loadPhotoTexture(ui, st);
            if (!st.loaded) st.error = "Cannot open image: " + st.item.path;
        } else {
            st.error = "Photo not downloaded yet — use Download first.";
        }
    } else if (st.item.kind == "video" || st.item.kind == "animation" ||
               st.item.kind == "videoNote") {
        startVideo(st, api);
        st.loaded = st.player != nullptr;
    } else if (st.item.kind == "audio" || st.item.kind == "voice") {
        startAudio(st, audio);
        st.loaded = true;
    } else {  // document
        st.loaded = true;
    }
}

void stepAlbum(ViewerState &st, int delta, cui_ctx *ui,
               media::AudioEngine &audio, telim::ApiWrap *api) {
    if (st.album.empty()) return;
    int n = (int)st.album.size();
    int next = st.albumIndex + delta;
    if (next < 0 || next >= n) return;
    stopAudio(st, audio);
    st.albumIndex = next;
    st.item = st.album[next];
    loadItem(ui, st, audio, api);
}

// Context menu: Save as / Copy / Forward / Delete / Go to message /
// Show in folder (tdesktop media/view context menu, review §2.4).
// CUI menus are buttons that open inline (editor.cpp pattern): the
// caller renders cui_menu_begin("⋯") and this fills the items.
void drawContextMenuItems(cui_ctx *ui, ViewerState &st) {
    cui_menu_item_opts io{};
    if (cui_menu_item_ex(ui, "Save as…", &io)) {
        // No file picker in CUI: copy to ~/Downloads and report it.
        const char *home = std::getenv("HOME");
        std::string dir = home ? std::string(home) + "/Downloads" : "/tmp";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        std::string name = st.item.title.empty() ? "telim-media"
                                                  : st.item.title;
        std::filesystem::path dst = std::filesystem::path(dir) / name;
        std::filesystem::copy_file(st.item.path, dst,
                                   std::filesystem::copy_options::overwrite_existing,
                                   ec);
        if (!ec)
            cui_toast_ex(ui, ("Saved to " + dst.string()).c_str(), nullptr);
        else
            cui_toast_ex(ui, "Save failed", nullptr);
    }
    if (cui_menu_item_ex(ui, "Forward…", &io) && st.onForward)
        st.onForward(st.item.chatId, st.item.messageId);
    if (cui_menu_item_ex(ui, "Go to message", &io) && st.onGoToMessage)
        st.onGoToMessage(st.item.chatId, st.item.messageId);
    if (cui_menu_item_ex(ui, "Show in folder", &io)) {
        cui_toast_ex(ui, st.item.path.c_str(), nullptr);
    }
    if (cui_menu_item_ex(ui, "Delete", &io) && st.onDelete)
        st.onDelete(st.item.chatId, st.item.messageId);
}

void drawVideoControls(cui_ctx *ui, ViewerState &st,
                       media::AudioEngine &audio) {
    if (!st.player) return;
    double now = nowSeconds();
    if (st.player->tick(now)) uploadFrame(ui, st, st.player->currentFrame());
    st.lastTick = now;
    // Feed decoded audio chunks into the engine.
    auto chunks = st.player->takeAudioChunks();
    for (const auto &c : chunks)
        audio.feedChunk(media::AudioSlot::Song, c.pcm, c.pts);

    cui_box row{};
    cui_row_begin(ui, &row);
    if (button(ui, st.player->playing() ? "Pause" : "Play"))
        st.player->togglePlay();
    // Seek slider (hidden for round videos — tdesktop does not support
    // seeking them either).
    if (!st.item.isRound && st.player->durationSeconds() > 0) {
        float pos = (float)st.player->positionSeconds();
        float dur = (float)st.player->durationSeconds();
        cui_slider_opts so{};
        so.show_value = false;
        if (cui_slider_ex(ui, "Seek", &pos, 0, dur, &so))
            st.player->seek(pos);
        text(ui, fmtTime(st.player->positionSeconds()) + " / " +
                     fmtTime(st.player->durationSeconds()));
    } else {
        text(ui, fmtTime(st.player->positionSeconds()));
    }
    if (st.player->waiting()) {
        { cui_spinner_opts so{}; cui_spinner_ex(ui, 16, &so); }
        mutedText(ui, "Buffering…");
    }
    cui_spacer(ui);
    if (button(ui, "1x")) {
        // Cycle 1 -> 1.5 -> 2 -> 0.5 -> 1 (two speed systems in
        // tdesktop; Telim keeps one: this menu).
        double speeds[] = {1.0, 1.5, 2.0, 0.5};
        int i = 0;
        for (; i < 4; i++)
            if (std::fabs(st.speed - speeds[i]) < 0.01) break;
        st.speed = speeds[(i + 1) % 4];
        st.player->setSpeed(st.speed);
    }
    {
        char buf[16];
        std::snprintf(buf, sizeof buf, "%.1fx", st.speed);
        text(ui, buf);
    }
    cui_box_end(ui);
    // Volume row.
    cui_box vrow{};
    cui_row_begin(ui, &vrow);
    mutedText(ui, "Volume");
    {
        float vol = st.volume;
        cui_slider_opts so{};
        so.show_value = false;
        if (cui_slider_ex(ui, "Volume", &vol, 0, 1, &so)) {
            st.volume = vol;
            st.player->setVolume(vol);
            audio.setVolume(vol);
        }
    }
    cui_box_end(ui);
    if (st.player->failed()) {
        text(ui, "Playback failed: " + st.player->error());
    }
}

void drawAudioControls(cui_ctx *ui, ViewerState &st,
                       media::AudioEngine &audio) {
    media::AudioSlot slot = st.item.kind == "voice"
                                ? media::AudioSlot::Voice
                                : media::AudioSlot::Song;
    media::TrackState state = audio.state(slot);
    bool playing = state == media::TrackState::Playing;
    cui_box row{};
    cui_row_begin(ui, &row);
    if (button(ui, playing ? "Pause" : "Play")) audio.togglePlay(slot);
    if (!st.peaks.empty()) {
        float prog = st.waveProgress;
        cui_waveform_opts wo{};
        wo.height = 48;
        if (cui_waveform_ex(ui, "voice-wave", st.peaks.data(),
                            (int)st.peaks.size(), &prog, &wo)) {
            // Seek (songs only — voice seeking is not supported).
            if (st.item.kind != "voice") {
                double dur = audio.duration(slot);
                audio.seek(slot, prog * dur);
            }
            st.waveProgress = prog;
        }
        double dur = audio.duration(slot);
        if (dur > 0)
            st.waveProgress = (float)(audio.position(slot) / dur);
    }
    text(ui, fmtTime(audio.position(slot)) + " / " +
                 fmtTime(audio.duration(slot)));
    cui_spacer(ui);
    // Speed chip (tdesktop voice-note speed control).
    char speedLabel[16];
    std::snprintf(speedLabel, sizeof speedLabel, "%.1fx", audio.speed(slot));
    if (button(ui, speedLabel)) {
        double s = audio.speed(slot);
        audio.setSpeed(slot, s >= 2.0 ? 0.5 : (s >= 1.5 ? 2.0 : (s >= 1.0 ? 1.5 : 1.0)));
    }
    cui_box_end(ui);
    if (state == media::TrackState::StoppedAtEnd) {
        mutedText(ui, "Finished");
    }
    if (!audio.outputAvailable())
        mutedText(ui, "No audio output available (silent mode)");
}

}  // namespace

ViewerItem fromMessage(const data::Message &m) {
    ViewerItem it;
    it.kind = m.media.kind;
    it.path = m.media.localPath;
    it.title = m.media.fileName.empty()
                   ? (m.media.caption.empty() ? m.text : m.media.caption)
                   : m.media.fileName;
    it.caption = m.media.caption;
    it.chatId = m.chatId;
    it.messageId = m.id;
    it.fileId = m.media.fileId;
    it.size = m.media.size;
    it.width = m.media.width;
    it.height = m.media.height;
    it.duration = m.media.duration;
    it.isLocal = m.media.isLocal;
    it.supportsStreaming = m.media.supportsStreaming;
    it.isRound = m.media.isRound;
    it.waveform = m.media.waveform;
    it.performer = m.media.performer;
    return it;
}

void openViewer(ViewerState &st, ViewerItem item,
                std::vector<ViewerItem> album, int albumIndex) {
    st.item = std::move(item);
    st.album = std::move(album);
    st.albumIndex = albumIndex;
    st.open = true;
    st.pip = false;
    st.error.clear();
    st.loaded = false;
    st.view = cui_image_view{};
    st.player.reset();
    st.peaks.clear();
}

void closeViewer(ViewerState &st) {
    st.open = false;
    st.pip = false;
    st.player.reset();
    st.peaks.clear();
}

bool drawMediaViewer(cui_ctx *ui, ViewerState &st, media::AudioEngine &audio,
                     telim::ApiWrap *api) {
    if (!st.open) return false;
    if (!st.loaded && st.error.empty()) loadItem(ui, st, audio, api);

    bool open = true;
    cui_dialog_opts do_{};
    do_.width = 900;
    do_.no_close_button = false;
    std::string title = st.item.title.empty() ? "Media" : st.item.title;
    if (!cui_dialog_begin(ui, title.c_str(), &open, &do_)) {
        // Dialog closed (Esc / X / click outside): stop playback and
        // clean up unless the user asked for PiP.
        if (!st.pip) {
            stopAudio(st, audio);
            destroyTexture(ui, st);
            st.player.reset();
            st.open = false;
            return true;
        }
        return false;
    }

    // Header row: album navigation + actions.
    cui_box row{};
    cui_row_begin(ui, &row);
    if (button(ui, "‹ Prev", st.albumIndex <= 0))
        stepAlbum(st, -1, ui, audio, api);
    if (button(ui, "Next ›", st.albumIndex + 1 >= (int)st.album.size()))
        stepAlbum(st, 1, ui, audio, api);
    if (!st.album.empty()) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "%d / %d", st.albumIndex + 1,
                      (int)st.album.size());
        text(ui, buf);
    }
    cui_spacer(ui);
    if ((st.item.kind == "photo" || st.item.kind == "sticker") &&
        st.item.isLocal && st.onEdit) {
        if (button(ui, "Edit")) st.onEdit(st.item);
    }
    // OCR (media.md §2.12): recognise text in the photo. Runs the
    // platform engine (tesseract when installed); when no engine
    // exists the panel says so honestly instead of faking text.
    if ((st.item.kind == "photo" || st.item.kind == "sticker") &&
        st.item.isLocal) {
        if (button(ui, "Recognise text")) {
            media::startOcr(st.ocr, st.item.path);
            st.ocr.panelOpen = true;
        }
    }
    {
        cui_menu_opts mo{};
        if (cui_menu_begin(ui, "⋯", &mo)) {
            drawContextMenuItems(ui, st);
            cui_menu_end(ui);
        }
    }
    if (st.item.kind == "video" && button(ui, "PiP")) {
        // In-window PiP (see header note): close the modal, keep the
        // player running in the strip at the bottom of the chat.
        st.pip = true;
        open = false;
    }
    cui_box_end(ui);

    if (!st.error.empty()) {
        text(ui, st.error);
        if (!st.item.isLocal && st.item.fileId != 0 && api) {
            if (button(ui, "Download")) {
                api->files().downloadFile(st.item.fileId, 16, 0, 0, false);
                cui_toast_ex(ui, "Download started", nullptr);
            }
        }
    } else if (st.item.kind == "photo" || st.item.kind == "sticker") {
        if (st.tex) {
            cui_image_viewer_opts vo{};
            vo.checkerboard = true;
            cui_image_viewer_ex(ui, "media-photo", st.tex, st.texW, st.texH,
                                &st.view, &vo);
            cui_box trow{};
            cui_row_begin(ui, &trow);
            if (button(ui, "Flip H")) st.flippedH = !st.flippedH;
            if (button(ui, "Flip V")) st.flippedV = !st.flippedV;
            if (button(ui, "Fit")) st.view = cui_image_view{};
            if (button(ui, "100%")) {
                st.view.zoom = 1.0f;
                st.view.cx = st.texW / 2.0f;
                st.view.cy = st.texH / 2.0f;
            }
            cui_spacer(ui);
            if (st.item.width > 0) {
                char buf[64];
                std::snprintf(buf, sizeof buf, "%dx%d  %s", st.item.width,
                              st.item.height, fmtSize(st.item.size).c_str());
                mutedText(ui, buf);
            }
            cui_box_end(ui);
            // NOTE: Flip H/V buttons record the flip state; the actual
            // pixel flip is applied by the editor on save — the viewer
            // does not re-upload the texture on every toggle (a full
            // flip is an editor operation, see editor.md §4.1).
        }
    } else if (st.item.kind == "video" || st.item.kind == "animation" ||
               st.item.kind == "videoNote") {
        if (st.player) {
            if (st.tex) {
                cui_image_opts io{};
                io.width = CUI_FILL;
                io.height = CUI_PX(480);
                cui_image_ex(ui, st.tex, &io);
            } else {
                { cui_spinner_opts so{}; cui_spinner_ex(ui, 32, &so); }
                mutedText(ui, "Loading video…");
            }
            drawVideoControls(ui, st, audio);
        } else {
            text(ui, "Video could not be opened.");
        }
    } else if (st.item.kind == "audio" || st.item.kind == "voice") {
        drawAudioControls(ui, st, audio);
    } else {  // document
        cui_box drow{};
        cui_row_begin(ui, &drow);
        text(ui, st.item.title.empty() ? "Document" : st.item.title);
        cui_spacer(ui);
        mutedText(ui, fmtSize(st.item.size));
        cui_box_end(ui);
        if (!st.item.caption.empty()) text(ui, st.item.caption);
        if (!st.item.isLocal && st.item.fileId != 0 && api) {
            if (button(ui, "Download")) {
                api->files().downloadFile(st.item.fileId, 16, 0, 0, false);
                cui_toast_ex(ui, "Download started", nullptr);
            }
        } else if (st.item.isLocal) {
            if (button(ui, "Show in folder"))
                cui_toast_ex(ui, st.item.path.c_str(), nullptr);
        }
    }

    if (!st.item.caption.empty() && st.item.kind != "document")
        text(ui, st.item.caption);

    // Keyboard: arrows move in the album, Space toggles video play.
    if (cui_key_pressed(ui, CUI_KEY_LEFT)) stepAlbum(st, -1, ui, audio, api);
    if (cui_key_pressed(ui, CUI_KEY_RIGHT)) stepAlbum(st, 1, ui, audio, api);
    if (cui_key_pressed(ui, CUI_KEY_SPACE) && st.player)
        st.player->togglePlay();

    // OCR result panel (drawn over the viewer while open).
    if (st.ocr.panelOpen) media::drawOcrPanel(ui, st.ocr);

    cui_dialog_end(ui);
    if (!open) {
        if (!st.pip) {
            stopAudio(st, audio);
            destroyTexture(ui, st);
            st.player.reset();
            st.open = false;
            return true;
        }
        // PiP: the modal closed but playback continues in the strip.
        st.open = false;
    }
    return false;
}

void drawPipPanel(cui_ctx *ui, ViewerState &st, media::AudioEngine &audio) {
    if (!st.pip || !st.player) return;
    double now = nowSeconds();
    if (st.player->tick(now)) uploadFrame(ui, st, st.player->currentFrame());
    auto chunks = st.player->takeAudioChunks();
    for (const auto &c : chunks)
        audio.feedChunk(media::AudioSlot::Song, c.pcm, c.pts);

    cui_box box{};
    cui_box_begin(ui, &box);
    cui_box row{};
    cui_row_begin(ui, &row);
    if (st.tex) {
        cui_image_opts io{};
        io.width = CUI_PX(160);
        io.height = CUI_PX(90);
        cui_image_ex(ui, st.tex, &io);
    }
    if (button(ui, st.player->playing() ? "❚❚" : "▶"))
        st.player->togglePlay();
    text(ui, fmtTime(st.player->positionSeconds()) + " / " +
                 fmtTime(st.player->durationSeconds()));
    if (button(ui, "Expand")) {
        st.pip = false;
        st.open = true;
    }
    if (button(ui, "✕")) {
        st.player.reset();
        destroyTexture(ui, st);
        st.pip = false;
    }
    cui_box_end(ui);
    cui_box_end(ui);
}

}  // namespace telim::ui::mediaviewer
