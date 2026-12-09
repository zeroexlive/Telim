// Telim — local settings store (settings/ + top-level settings.cpp).
//
// Behaviour reference: tdesktop `settings/` (settings.md §1: local vs
// server-synced rule) and top-level `settings.cpp/h` (settings-app.md
// §4: the global accessor checklist). Local-only settings live here,
// persisted to ~/.config/telim/settings.conf (KEY=VALUE, one per line);
// server-synced settings (privacy rules, cloud password, sessions,
// TTL, notification defaults, folders, sticker packs, business,
// passkeys) are NOT stored here — they go through TDLib via
// SettingsManager (src/api/managers.h) and are read back from the
// server. Nothing here carries credentials or chat content.
//
// Defaults follow the notes: scale "auto" (settings-app.md §4),
// auto-download defaults 0 = all (settings.cpp:63-65), passcode
// backoff ladder 5/10/15/20/25/30s lives in shell (Shell::verifyPasscode
// implements the flood rule; the exact ladder is in settings-app.md
// §4 and is reproduced in the passcode screen's help text, not here).

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace telim::settings {

class Store {
public:
    // Config file: ~/.config/telim/settings.conf. setPath() is for
    // tests (a temp file); production code never calls it.
    void load();
    void save() const;
    void setPath(const std::string &path) { path_ = path; }
    std::string path() const { return path_; }

    // --- appearance ----------------------------------------------------
    bool dark() const { return getBool("dark", false); }
    void setDark(bool v) { setBool("dark", v); }
    bool compactDensity() const { return getBool("compact_density", false); }
    void setCompactDensity(bool v) { setBool("compact_density", v); }
    // "auto" or a percent string ("100", "125", ...).
    std::string interfaceScale() const { return get("scale", "auto"); }
    void setInterfaceScale(const std::string &v) { set("scale", v); }
    std::string language() const { return get("language", "en"); }
    void setLanguage(const std::string &v) { set("language", v); }

    // --- chat ----------------------------------------------------------
    bool sendWithEnter() const { return getBool("send_with_enter", true); }
    void setSendWithEnter(bool v) { setBool("send_with_enter", v); }
    bool silentSendDefault() const {
        return getBool("silent_send_default", false);
    }
    void setSilentSendDefault(bool v) { setBool("silent_send_default", v); }
    bool cornerReply() const { return getBool("corner_reply", true); }
    void setCornerReply(bool v) { setBool("corner_reply", v); }
    bool cornerReaction() const { return getBool("corner_reaction", true); }
    void setCornerReaction(bool v) { setBool("corner_reaction", v); }
    bool pullToNextChannel() const {
        return getBool("pull_to_next_channel", false);
    }
    void setPullToNextChannel(bool v) { setBool("pull_to_next_channel", v); }
    // Stickers & emoji.
    bool largeEmoji() const { return getBool("large_emoji", true); }
    void setLargeEmoji(bool v) { setBool("large_emoji", v); }
    bool replaceEmoji() const { return getBool("replace_emoji", true); }
    void setReplaceEmoji(bool v) { setBool("replace_emoji", v); }
    bool suggestEmoji() const { return getBool("suggest_emoji", true); }
    void setSuggestEmoji(bool v) { setBool("suggest_emoji", v); }
    bool loopAnimatedStickers() const {
        return getBool("loop_animated_stickers", true);
    }
    void setLoopAnimatedStickers(bool v) {
        setBool("loop_animated_stickers", v);
    }
    bool dynamicPackOrder() const {
        return getBool("dynamic_pack_order", true);
    }
    void setDynamicPackOrder(bool v) { setBool("dynamic_pack_order", v); }
    // 0 = All, 1 = My sets, 2 = None.
    int stickerSuggestions() const { return (int)getInt("sticker_suggestions", 0); }
    void setStickerSuggestions(int v) { setInt("sticker_suggestions", v); }

    // --- notifications ---------------------------------------------------
    bool desktopNotifications() const {
        return getBool("desktop_notifications", true);
    }
    void setDesktopNotifications(bool v) {
        setBool("desktop_notifications", v);
    }
    bool notificationSound() const {
        return getBool("notification_sound", true);
    }
    void setNotificationSound(bool v) { setBool("notification_sound", v); }
    bool notificationFlash() const {
        return getBool("notification_flash", true);
    }
    void setNotificationFlash(bool v) { setBool("notification_flash", v); }
    bool showSenderName() const { return getBool("show_sender_name", true); }
    void setShowSenderName(bool v) { setBool("show_sender_name", v); }
    bool showMessageText() const { return getBool("show_message_text", true); }
    void setShowMessageText(bool v) { setBool("show_message_text", v); }
    int masterVolume() const { return (int)getInt("master_volume", 100); }
    void setMasterVolume(int v) { setInt("master_volume", v); }
    bool badgeIncludeMuted() const {
        return getBool("badge_include_muted", false);
    }
    void setBadgeIncludeMuted(bool v) { setBool("badge_include_muted", v); }
    bool badgeCountMessages() const {
        return getBool("badge_count_messages", false);
    }
    void setBadgeCountMessages(bool v) {
        setBool("badge_count_messages", v);
    }
    bool nativeNotifications() const {
        return getBool("native_notifications", false);
    }
    void setNativeNotifications(bool v) {
        setBool("native_notifications", v);
    }

    // --- data & storage --------------------------------------------------
    std::string downloadPath() const { return get("download_path", ""); }
    void setDownloadPath(const std::string &v) { set("download_path", v); }
    bool askDownloadPath() const { return getBool("ask_download_path", false); }
    void setAskDownloadPath(bool v) { setBool("ask_download_path", v); }
    bool autoDownloadPrivate() const {
        return getBool("autodownload_private", true);
    }
    void setAutoDownloadPrivate(bool v) {
        setBool("autodownload_private", v);
    }
    bool autoDownloadGroups() const {
        return getBool("autodownload_groups", true);
    }
    void setAutoDownloadGroups(bool v) { setBool("autodownload_groups", v); }
    bool autoDownloadChannels() const {
        return getBool("autodownload_channels", true);
    }
    void setAutoDownloadChannels(bool v) {
        setBool("autodownload_channels", v);
    }
    int64_t maxCacheSize() const {
        return getInt("max_cache_size", 4LL * 1024 * 1024 * 1024);
    }
    void setMaxCacheSize(int64_t v) { setInt("max_cache_size", v); }
    int64_t maxMediaCacheSize() const {
        return getInt("max_media_cache_size", 2LL * 1024 * 1024 * 1024);
    }
    void setMaxMediaCacheSize(int64_t v) {
        setInt("max_media_cache_size", v);
    }
    // Days to keep media; 0 = forever.
    int keepMediaDays() const { return (int)getInt("keep_media_days", 0); }
    void setKeepMediaDays(int v) { setInt("keep_media_days", v); }

    // --- window / system -------------------------------------------------
    bool showChatNameInTitle() const {
        return getBool("title_chat_name", true);
    }
    void setShowChatNameInTitle(bool v) { setBool("title_chat_name", v); }
    bool showAccountNameInTitle() const {
        return getBool("title_account_name", false);
    }
    void setShowAccountNameInTitle(bool v) {
        setBool("title_account_name", v);
    }
    bool showUnreadInTitle() const { return getBool("title_unread", true); }
    void setShowUnreadInTitle(bool v) { setBool("title_unread", v); }
    bool trayIcon() const { return getBool("tray_icon", true); }
    void setTrayIcon(bool v) { setBool("tray_icon", v); }
    bool taskbarIcon() const { return getBool("taskbar_icon", true); }
    void setTaskbarIcon(bool v) { setBool("taskbar_icon", v); }
    bool autostart() const { return getBool("autostart", false); }
    void setAutostart(bool v) { setBool("autostart", v); }
    bool startMinimized() const { return getBool("start_minimized", false); }
    void setStartMinimized(bool v) { setBool("start_minimized", v); }
    bool hardwareVideo() const { return getBool("hardware_video", true); }
    void setHardwareVideo(bool v) { setBool("hardware_video", v); }
    // Power saving (settings.md §2.25): one master switch + the
    // checkbox tree is stored as individual flags.
    bool powerSaving() const { return getBool("power_saving", false); }
    void setPowerSaving(bool v) { setBool("power_saving", v); }
    bool powerSaveStickers() const {
        return getBool("power_save_stickers", false);
    }
    void setPowerSaveStickers(bool v) { setBool("power_save_stickers", v); }
    bool powerSaveEmoji() const { return getBool("power_save_emoji", false); }
    void setPowerSaveEmoji(bool v) { setBool("power_save_emoji", v); }
    bool powerSaveChatEffects() const {
        return getBool("power_save_chat_effects", false);
    }
    void setPowerSaveChatEffects(bool v) {
        setBool("power_save_chat_effects", v);
    }
    // Sensitive content (settings.md §2.3.8): local mirror of the
    // server flag; the server value is set via setOption
    // ("ignore_sensitive_content_restrictions") when live.
    bool sensitiveContent() const {
        return getBool("sensitive_content", true);
    }
    void setSensitiveContent(bool v) { setBool("sensitive_content", v); }

    // --- folders ---------------------------------------------------------
    bool folderTabsVertical() const {
        return getBool("folder_tabs_vertical", true);
    }
    void setFolderTabsVertical(bool v) {
        setBool("folder_tabs_vertical", v);
    }
    // 0 = Default, 1 = Text only, 2 = Text and icons, 3 = Icons only.
    int folderTabStyle() const { return (int)getInt("folder_tab_style", 0); }
    void setFolderTabStyle(int v) { setInt("folder_tab_style", v); }
    bool folderTagsEnabled() const {
        return getBool("folder_tags_enabled", false);
    }
    void setFolderTagsEnabled(bool v) { setBool("folder_tags_enabled", v); }

    // --- shortcuts ---------------------------------------------------------
    // Command -> key sequence ("Ctrl+K"). Defaults are the CUI/tdesktop
    // conventions; resetShortcuts() restores them.
    std::string shortcut(const std::string &command) const;
    void setShortcut(const std::string &command, const std::string &keys);
    void clearShortcut(const std::string &command);
    void resetShortcuts();
    std::vector<std::string> shortcutCommands() const;

    // --- experimental ------------------------------------------------------
    // data-driven flags (settings.md §2.20): the list is Telim's own
    // surface (the tdesktop flag list was not enumerated in the note).
    bool experimental(const std::string &flag) const;
    void setExperimental(const std::string &flag, bool v);
    void resetExperimental();
    std::vector<std::string> experimentalFlags() const;

    // --- dictation ---------------------------------------------------------
    std::string dictationLanguage() const {
        return get("dictation_language", "auto");
    }
    void setDictationLanguage(const std::string &v) {
        set("dictation_language", v);
    }
    bool dictationLiveText() const {
        return getBool("dictation_live_text", false);
    }
    void setDictationLiveText(bool v) { setBool("dictation_live_text", v); }

    // Raw access (tests + the settings search index).
    std::string get(const std::string &key,
                    const std::string &fallback) const;
    void set(const std::string &key, const std::string &value);
    bool getBool(const std::string &key, bool fallback) const;
    int64_t getInt(const std::string &key, int64_t fallback) const;

private:
    void setBool(const std::string &key, bool v) {
        set(key, v ? "1" : "0");
    }
    void setInt(const std::string &key, int64_t v) {
        set(key, std::to_string(v));
    }

    std::string path_;
    std::map<std::string, std::string> values_;
};

// Default shortcuts (settings.md §2.13 command list, Telim keys).
std::vector<std::pair<std::string, std::string>> defaultShortcuts();
// Telim's experimental flag surface (name + description).
std::vector<std::pair<std::string, std::string>> experimentalFlagList();

}  // namespace telim::settings
