// Telim Fluid asset tests: embedded pack table (catalogue, base64/PNG
// validity of every entry, FFmpeg decode + dimensions), file-type id
// mapping, empty-state strings (en + fa), brand/tray raw bytes,
// wallpaper ids. No display needed: texture creation (which needs a
// live CUI context) is NOT tested here — it is verified by headless
// screenshots of the running app instead.
//
// Compile: g++ -std=c++17 -Wall -Wextra -I src tests/test_fluid_assets.cpp
//          src/ui/fluid_assets.cpp src/media/ffmpeg_util.cpp -o /tmp/test_fluid_assets
//          $(pkg-config --cflags --libs libavformat libavcodec libswscale
//          libswresample libavfilter libavutil) -lcui
//          && /tmp/test_fluid_assets
// (In-tree: ctest fluid_assets.)

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "media/ffmpeg_util.h"
#include "ui/fluid_assets.h"
#include "ui/fluid_assets_data.h"

static int failures = 0;
static int checks = 0;
static int sectionStartFailures = 0;
#define CHECK(cond)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(cond)) {                                                 \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                \
        }                                                              \
    } while (0)

static void beginSection(const char *name) {
    sectionStartFailures = failures;
    std::printf("--- %s\n", name);
}

static void endSection(const char *name) {
    if (failures == sectionStartFailures) {
        std::printf("PASS %s\n", name);
    } else {
        std::printf("FAIL %s\n", name);
    }
}

using telim::fluid_assets::available;
using telim::fluid_assets::brand_png;
using telim::fluid_assets::embedded_png;
using telim::fluid_assets::empty_strings;
using telim::fluid_assets::filetype_id_for;
using telim::fluid_assets::icon_count;
using telim::fluid_assets::icon_embedded_px;
using telim::fluid_assets::icon_index;
using telim::fluid_assets::icon_name;
using telim::fluid_assets::pack_version;
using telim::fluid_assets::tray_png;
using telim::fluid_assets::wallpaper_count;
using telim::fluid_assets::wallpaper_id;

namespace {

// Expected dimensions of the embedded rasters, by key prefix.
bool expected_size(const std::string &key, int *w, int *h) {
    if (key.rfind("icon:", 0) == 0 || key.rfind("filetype:", 0) == 0) {
        *w = 32; *h = 32; return true;
    }
    if (key.rfind("empty:", 0) == 0) { *w = 320; *h = 220; return true; }
    if (key.rfind("wallpaper:", 0) == 0) { *w = 1600; *h = 1000; return true; }
    if (key.rfind("tray:", 0) == 0) { *w = 24; *h = 24; return true; }
    if (key.rfind("brand:", 0) == 0) {
        int s = std::stoi(key.substr(6));
        *w = s; *h = s; return true;
    }
    return false;
}

}  // namespace

int main() {
    beginSection("catalogue");
    CHECK(available());
    CHECK(std::string(pack_version()) == "2.0");
    CHECK(icon_count() == 162);
    CHECK(icon_embedded_px() == 32);
    CHECK(icon_index("chats") >= 0);
    CHECK(icon_index("channels") >= 0);
    CHECK(icon_index("bot") >= 0);
    CHECK(icon_index("send") >= 0);
    CHECK(icon_index("settings") >= 0);
    CHECK(icon_index("no-such-icon") == -1);
    CHECK(icon_index(nullptr) == -1);
    CHECK(icon_index("") == -1);
    CHECK(std::string(icon_name(0)) == "chats");
    CHECK(icon_name(-1) == nullptr);
    CHECK(icon_name(162) == nullptr);
    CHECK(icon_name(1000) == nullptr);
    // Every manifest name resolves, and names are unique.
    for (int i = 0; i < icon_count(); ++i) {
        const char *n = icon_name(i);
        CHECK(n != nullptr);
        CHECK(icon_index(n) == i);
    }
    // The generated table's name list matches the loader's catalogue.
    CHECK(telim::fluid_assets::embedded::kIconCount == icon_count());
    endSection("catalogue");

    beginSection("embedded table decodes");
    CHECK(telim::fluid_assets::embedded::kEntryCount == 440);
    int decoded = 0;
    for (int i = 0; i < telim::fluid_assets::embedded::kEntryCount; ++i) {
        const auto &e = telim::fluid_assets::embedded::kEntries[i];
        size_t len = 0;
        const uint8_t *bytes = embedded_png(e.key, &len);
        CHECK(bytes != nullptr);
        if (!bytes) continue;
        CHECK(len > 8);
        CHECK(bytes[0] == 0x89 && bytes[1] == 'P' && bytes[2] == 'N' &&
              bytes[3] == 'G');
        telim::media::Image img;
        CHECK(telim::media::decodeImageBytes(bytes, len, img));
        if (!img.valid()) continue;
        int ew = 0, eh = 0;
        CHECK(expected_size(e.key, &ew, &eh));
        CHECK(img.w == ew);
        CHECK(img.h == eh);
        CHECK(img.rgba.size() == (size_t)img.w * img.h * 4);
        decoded++;
    }
    CHECK(decoded == 440);
    CHECK(embedded_png("no-such-key", nullptr) == nullptr);
    CHECK(embedded_png(nullptr, nullptr) == nullptr);
    endSection("embedded table decodes");

    beginSection("filetype mapping");
    CHECK(filetype_id_for("pdf") == "pdf");
    CHECK(filetype_id_for(".PDF") == "pdf");
    CHECK(filetype_id_for(".Jpg") == "jpg");
    CHECK(filetype_id_for("mp3") == "mp3");
    CHECK(filetype_id_for("7z") == "7z");
    CHECK(filetype_id_for("exe") == "exe");
    CHECK(filetype_id_for("xyz") == "unknown");
    CHECK(filetype_id_for("") == "unknown");
    CHECK(filetype_id_for(nullptr) == "unknown");
    CHECK(filetype_id_for(".") == "unknown");
    CHECK(filetype_id_for("docx") == "docx");
    CHECK(filetype_id_for("cpp") == "cpp");
    endSection("filetype mapping");

    beginSection("empty strings");
    const char *ids[] = {"no-chat", "no-results", "no-media", "no-files",
                         "no-saved", "no-contacts", "no-calls", "offline",
                         "error", "no-stories", "no-archive",
                         "no-notifications"};
    for (const char *id : ids) {
        auto en = empty_strings(id, false);
        CHECK(en.title != nullptr && *en.title != '\0');
        CHECK(en.description != nullptr && *en.description != '\0');
        CHECK(en.cta != nullptr);  // "" is valid: no action
        auto fa = empty_strings(id, true);
        CHECK(fa.title != nullptr && *fa.title != '\0');
        CHECK(fa.description != nullptr && *fa.description != '\0');
        CHECK(fa.cta != nullptr);
        // Persian strings differ from English (not a copy of en).
        CHECK(std::string(fa.title) != std::string(en.title));
    }
    CHECK(std::string(empty_strings("no-chat", false).title) ==
          "No chat selected");
    CHECK(std::string(empty_strings("no-chat", false).cta) == "Select chat");
    CHECK(std::string(empty_strings("no-media", false).cta).empty());
    auto missing = empty_strings("no-such-state", false);
    CHECK(missing.title == nullptr);
    CHECK(missing.description == nullptr);
    CHECK(missing.cta == nullptr);
    auto nullId = empty_strings(nullptr, false);
    CHECK(nullId.title == nullptr);
    endSection("empty strings");

    beginSection("brand and tray bytes");
    for (int size : {48, 64, 128, 256}) {
        size_t len = 0;
        const uint8_t *b = brand_png(size, &len);
        CHECK(b != nullptr);
        if (!b) continue;
        CHECK(len > 100);
        CHECK(b[0] == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G');
        telim::media::Image img;
        CHECK(telim::media::decodeImageBytes(b, len, img));
        CHECK(img.w == size && img.h == size);
    }
    CHECK(brand_png(16, nullptr) == nullptr);   // not embedded
    CHECK(brand_png(1024, nullptr) == nullptr); // not embedded
    CHECK(brand_png(0, nullptr) == nullptr);
    for (const char *state : {"normal", "unread", "muted", "offline"}) {
        for (const char *ink : {"dark-ink", "light-ink"}) {
            size_t len = 0;
            const uint8_t *b = tray_png(state, ink, &len);
            CHECK(b != nullptr);
            if (!b) continue;
            CHECK(b[0] == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G');
            telim::media::Image img;
            CHECK(telim::media::decodeImageBytes(b, len, img));
            CHECK(img.w == 24 && img.h == 24);
        }
    }
    CHECK(tray_png("nope", "dark-ink", nullptr) == nullptr);
    CHECK(tray_png("normal", "nope", nullptr) == nullptr);
    CHECK(tray_png(nullptr, "dark-ink", nullptr) == nullptr);
    CHECK(tray_png("normal", nullptr, nullptr) == nullptr);
    endSection("brand and tray bytes");

    beginSection("wallpapers");
    CHECK(wallpaper_count() == 4);
    CHECK(std::string(wallpaper_id(0)) == "flow");
    CHECK(std::string(wallpaper_id(1)) == "orbit");
    CHECK(std::string(wallpaper_id(2)) == "doodle");
    CHECK(std::string(wallpaper_id(3)) == "mesh");
    CHECK(wallpaper_id(-1) == nullptr);
    CHECK(wallpaper_id(4) == nullptr);
    endSection("wallpapers");

    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
