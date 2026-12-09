// Telim — player bar implementation. See player_bar.h.

#include "player_bar.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace telim::ui::playerbar {
namespace {

bool button(cui_ctx *ui, const char *label, bool disabled = false) {
    cui_button_opts o{};
    o.disabled = disabled;
    return cui_button_ex(ui, label, &o);
}

void playAt(PlayerBarState &st, int index, media::AudioEngine &audio) {
    if (st.queue.empty()) return;
    st.queueIndex = index;
    const TrackItem &t = st.queue[index];
    media::TrackInfo info;
    info.title = t.title;
    info.artist = t.artist;
    info.duration = t.duration;
    info.messageId = t.messageId;
    info.chatId = t.chatId;
    audio.setVolume(st.volume);
    audio.playFile(media::AudioSlot::Song, t.path, info, 0);
    st.visible = true;
}

const char *repeatLabel(media::RepeatMode m) {
    switch (m) {
        case media::RepeatMode::One: return "Repeat 1";
        case media::RepeatMode::All: return "Repeat All";
        default: return "Repeat Off";
    }
}

const char *orderLabel(media::OrderMode m) {
    switch (m) {
        case media::OrderMode::Reverse: return "Reverse";
        case media::OrderMode::Shuffle: return "Shuffle";
        default: return "In order";
    }
}

}  // namespace

void playQueue(PlayerBarState &st, std::vector<TrackItem> queue,
               int startIndex, media::AudioEngine &audio) {
    st.queue = std::move(queue);
    if (st.queue.empty()) {
        st.visible = false;
        return;
    }
    if (startIndex < 0) startIndex = 0;
    if (startIndex >= (int)st.queue.size()) startIndex = 0;
    playAt(st, startIndex, audio);
}

void drawPlayerBar(cui_ctx *ui, PlayerBarState &st,
                   media::AudioEngine &audio) {
    if (!st.visible || st.queue.empty()) return;
    const TrackItem &cur = st.queue[st.queueIndex];

    // End-of-track advance (repeat / order live in the engine).
    if (audio.takeEnded(media::AudioSlot::Song)) {
        media::RepeatMode rep = audio.repeat();
        if (rep == media::RepeatMode::One) {
            playAt(st, st.queueIndex, audio);
        } else {
            int next = st.queueIndex + 1;
            if (audio.order() == media::OrderMode::Shuffle && st.queue.size() > 1) {
                int r;
                do {
                    r = std::rand() % (int)st.queue.size();
                } while (r == st.queueIndex);
                next = r;
            } else if (audio.order() == media::OrderMode::Reverse) {
                next = st.queueIndex - 1;
            }
            if (next >= 0 && next < (int)st.queue.size()) {
                playAt(st, next, audio);
            } else if (rep == media::RepeatMode::All) {
                playAt(st, audio.order() == media::OrderMode::Reverse
                               ? (int)st.queue.size() - 1
                               : 0,
                       audio);
            } else {
                st.visible = false;
                return;
            }
        }
    }

    cui_now_playing np{};
    np.title = cur.title.c_str();
    np.artist = cur.artist.c_str();
    np.art = 0;  // no artwork texture in this tranche
    np.art_color = CUI_COLOR_ACCENT;
    np.position = (float)audio.position(media::AudioSlot::Song);
    np.duration = (float)audio.duration(media::AudioSlot::Song);
    if (np.duration <= 0) np.duration = (float)cur.duration;
    np.playing = audio.state(media::AudioSlot::Song) ==
                 media::TrackState::Playing;
    cui_now_playing_opts npo{};
    int act = cui_now_playing_ex(ui, "telim-player-bar", &np, &npo);
    if (act & CUI_PLAYER_TOGGLE) audio.togglePlay(media::AudioSlot::Song);
    if (act & CUI_PLAYER_PREV) {
        if (st.queueIndex > 0) playAt(st, st.queueIndex - 1, audio);
        else audio.seek(media::AudioSlot::Song, 0);
    }
    if (act & CUI_PLAYER_NEXT) {
        if (st.queueIndex + 1 < (int)st.queue.size())
            playAt(st, st.queueIndex + 1, audio);
    }
    if (act & CUI_PLAYER_SEEK)
        audio.seek(media::AudioSlot::Song, np.position);
    if (act & CUI_PLAYER_SPEED) {
        double s = audio.speed(media::AudioSlot::Song);
        audio.setSpeed(media::AudioSlot::Song,
                       s >= 2.0 ? 0.5 : (s >= 1.5 ? 2.0 : (s >= 1.0 ? 1.5 : 1.0)));
    }

    cui_box row{};
    cui_row_begin(ui, &row);
    if (button(ui, "Queue")) st.queueOpen = !st.queueOpen;
    if (button(ui, repeatLabel(audio.repeat()))) {
        media::RepeatMode r = audio.repeat();
        audio.setRepeat(r == media::RepeatMode::None
                            ? media::RepeatMode::All
                            : (r == media::RepeatMode::All
                                   ? media::RepeatMode::One
                                   : media::RepeatMode::None));
    }
    if (button(ui, orderLabel(audio.order()))) {
        media::OrderMode o = audio.order();
        audio.setOrder(o == media::OrderMode::Default
                           ? media::OrderMode::Reverse
                           : (o == media::OrderMode::Reverse
                                  ? media::OrderMode::Shuffle
                                  : media::OrderMode::Default));
    }
    cui_muted(ui, "Volume");
    {
        float vol = st.volume;
        cui_slider_opts so{};
        so.show_value = false;
        if (cui_slider_ex(ui, "Player volume", &vol, 0, 1, &so)) {
            st.volume = vol;
            audio.setVolume(vol);
        }
    }
    cui_spacer(ui);
    if (button(ui, "Close")) {
        audio.stop(media::AudioSlot::Song);
        st.visible = false;
    }
    cui_box_end(ui);

    if (st.queueOpen) {
        for (int i = 0; i < (int)st.queue.size(); i++) {
            const TrackItem &t = st.queue[i];
            cui_box qrow{};
            cui_row_begin(ui, &qrow);
            std::string label = (i == st.queueIndex ? "▶ " : "  ") + t.title;
            if (!t.artist.empty()) label += " — " + t.artist;
            if (button(ui, label.c_str())) playAt(st, i, audio);
            cui_box_end(ui);
        }
    }
    if (!audio.outputAvailable())
        cui_muted(ui, "No audio output available (silent mode)");
}

}  // namespace telim::ui::playerbar
