// Telim — stories viewer.
//
// Behaviour reference: tdesktop `media/view/` stories host +
// `history/view/` story items (review note
// `~/workspace/analysis/tdesktop-review/media.md` §2.8). Fresh code.
//
// The viewer is a modal dialog over the chat: header (poster, time,
// close), a progress slider across siblings, the media (photo via
// cui_image, video via the streaming StreamPlayer), a caption, a
// reactions row (setStoryReaction), and a reply box (replying sends a
// message to the poster chat — full story replies are P3; the box
// sends a plain message, honestly labelled).
//
// Auto-advance: videos advance when playback ends; photos advance
// after a default of 5 s. The review could not verify tdesktop's
// photo-story duration, so 5 s is a documented Telim default, not a
// verified tdesktop value.
//
// Stealth mode (activateStoryStealthMode) is Premium-gated in TDLib:
// the viewer shows the stealth toggle only when the session is
// Premium (ApiWrap exposes it via session().isPremium()); otherwise
// the button is hidden with an honest note, never faked.

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "cui/cui.h"
#include "../media/streaming.h"

namespace telim {
class ApiWrap;
}

namespace telim::ui::stories {

struct StoryItem {
    int32_t id = 0;
    int64_t chatId = 0;       // poster chat
    std::string posterName;
    std::string mediaKind;    // "photo" | "video"
    std::string path;         // local file path ("" when not downloaded)
    std::string caption;
    int width = 0, height = 0;
    int duration = 0;         // seconds (video); 0 = photo
    bool isLocal = false;
    bool isRead = false;
    int64_t expiresAt = 0;    // unix seconds
    int32_t fileId = 0;
    int64_t size = 0;
    bool canBeReplied = true;
};

struct StoriesState {
    bool open = false;
    std::vector<StoryItem> stories;
    int index = 0;
    double startedAt = 0;     // wall clock when the current story opened
    bool paused = false;
    // Photo texture (owned, destroyed on item change / close).
    cui_texture tex = 0;
    int texW = 0, texH = 0;
    bool loaded = false;
    std::string error;
    std::unique_ptr<media::StreamPlayer> player;
    double lastTick = 0;
    char replyBuf[256] = {};
    std::string chosenReaction;  // emoji of the reaction sent, if any
    bool stealthOn = false;
};

void openStories(StoriesState &st, std::vector<StoryItem> stories,
                 int startIndex = 0);
void closeStories(StoriesState &st);
// Draw the modal stories viewer. `api` may be null (mock mode).
// Returns true when the viewer was closed this frame.
bool drawStoriesViewer(cui_ctx *ui, StoriesState &st, telim::ApiWrap *api);

}  // namespace telim::ui::stories
