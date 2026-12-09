# Telim

Telim is a Telegram Desktop client with **all Telegram features**, built with
[CUI](https://github.com/yappologistic/CUI) for the UI instead of Qt.
It is developed from the empty
[zeroexlive/Telim](https://github.com/zeroexlive/Telim) repository, using
[telegramdesktop/tdesktop](https://github.com/telegramdesktop/tdesktop)
(v7.5.1) only as a *behaviour reference* — no tdesktop code is copied into
Telim (tdesktop is GPLv3; Telim is written fresh).

## Status: Media — streaming design, media viewer, photo editor

Built 2026-12-09 on top of core messaging (local only, not pushed):

- **Streaming design first** (`src/media/streaming.h/.cpp`, `media/` note
  §5): range-priority loading over TDLib `downloadFile` (offset/limit
  ranges, 256 KiB chunks, playback position first, up to 4 ranges in
  flight), a sparse `RangeFile` with a downloaded-range bitmap,
  progressive playback with decode-ahead, seek (re-prioritises the
  ranges around the new position), and the `RestrictToCustomIO`
  privacy behaviour — FFmpeg is opened with a cleared protocol
  whitelist, so no `http://`/`https://` URL can be opened by the
  decoder at all (verified by test: an http URL probes to Unknown).
  **Live limitation, not hidden:** TDLib's JSON `file` object only
  reports the contiguous downloaded prefix (`downloaded_prefix_size`),
  not which ranges landed, so the live range watcher in `main.cpp`
  (`pumpStreamingDownloads`) can only feed ranges the prefix has
  covered — out-of-order ranges wait for the prefix to catch up and
  the player shows its waiting spinner. A TDLib-level fix (range
  progress in `updateFile`) is P3/custom work.
- **Media viewer** (`src/ui/media_viewer.h/.cpp`): photo first (closes
  the open P1 item) via `cui_image_viewer_ex` (zoom/pan) with an FFmpeg
  decode fallback for GIF/WebP; video via `StreamPlayer` (play/pause,
  seek slider, volume, speed cycle 1→1.5→2→0.5, PiP — an in-window
  strip, because CUI has one window and no floating/overlay primitive);
  audio/voice via the audio engine + `cui_waveform_ex`; document rows
  with Download / Show in folder; context menu (Save as…, Forward, Go
  to message, Delete); album prev/next. Round-video seeking is
  unsupported, as in tdesktop.
- **Audio engine** (`src/media/audio.h/.cpp`): FFmpeg decode to PCM,
  PulseAudio output (silent mode when no server is reachable),
  Song/Voice slots with voice pre-empting song, speed 0.5–2.5× by
  linear-interpolation resampling (pitch shifts — documented, not
  tdesktop's time-stretch), repeat/order modes, `listenedMs()` per
  track. **No TDLib listen-report function exists** (verified by grep
  over `td_api.tl`) — server listen reporting is TODO (P3/custom),
  not faked.
- **Stories viewer** (`src/ui/stories.h/.cpp`): progress segments,
  photo/video playback, caption, expiry, reactions via
  `setStoryReaction`, reply box (plain message to the poster — full
  story replies with story context are P3), stealth toggle only for
  Premium (honest note otherwise). Photo auto-advance is 5 s — a
  documented Telim default; the review could not verify tdesktop's
  value.
- **Photo editor** (`src/ui/editor.h/.cpp`, 147 checks): full-screen
  layer (crop with aspect menu, flip/rotate, enhance wheel-only ±5/step
  with a fading numeric indicator, paint with pen/arrow/marker/blur/
  eraser, shapes, stickers, text, undo/redo capped at 50 snapshots —
  tdesktop's limit is unverified, so 50 is a Telim choice), profile-
  photo mode (fixed square crop, 640 px target), story caption bar.
  Pipeline order is enhance → paint bake → crop → flip/rotate →
  canvas fill, per the note. Saves back over the source file as PNG.
- **FFmpeg decode only** (`src/media/ffmpeg_util.h/.cpp`): FFmpeg 6.1
  linked as a library (`libavformat/libavcodec/libswscale/
  libswresample/libavfilter/libavutil`), never vendored; probe, image
  decode (rotation applied), PNG encode, frame generation (count/rate
  deliberately 0 — animations are decoded, not timed, here), audio
  decode to s16 stereo 48 kHz, waveform peaks (50 spans/s).
- **Inspector shared-media tabs** are now real: Media/Files/Links/
  Voice load from `searchChatMessages` filters via a new FilesManager
  (`downloadFile`, `cancelDownloadFile`, `getFile`, `getRemoteFile`,
  `addFileToDownloads`) and `Session::applySharedMedia`, with a 2-column
  thumbnail grid, loading spinner, and honest empty states.
- **History media rendering:** photo/video/animation/sticker/video-note
  thumbnails (clickable, with duration overlay), voice/audio waveform
  rows, document rows with download progress — the caption is the bubble
  text. Mock data: a "Media" chat (photo, video, voice, audio,
  document, GIF) backed by the fixture files in `tests/fixtures/`
  (ffmpeg CLI) when they are present — the binary fixtures were
  removed from the repo (the tests generate their media in-test now,
  see `tests/media_gen.h`), so a plain checkout seeds no Media chat —
  plus two mock stories for Alice.
- **Tests:** `ctest` now runs 9 suites, all passing — `test_media`
  (82 checks: loader priority/dedup/re-queue, RangeFile gap reads,
  StreamPlayer local/stream, audio engine), `test_ffmpeg` (45 checks),
  `test_editor` (147 checks). Release build: **0 warnings**.
- Verified headless in `--mock` mode with screenshots
  (`/tmp/telim-shots/`): media chat with all six media rows, photo
  viewer (zoom 75%, Flip H/V, Fit, 100%, 1/6 album), video viewer
  (decoded frame, Pause, seek 0:01/0:03, volume, 1x, PiP), full-screen
  photo editor (crop handles, Flip/Rotate/Draw/Ratio, Done), stories
  viewer, inspector Media + Files tabs with real entries, QR login
  screen still renders. **Live-media verification is untestable here**
  (sandbox egress blocks all direct TCP to Telegram) — what would
  verify it: flip `other_tcp` Deny→Ask, or a machine with direct
  egress, then a real photo/video download through the range watcher.

**Deferred (not dropped):** video/audio timelines in the editor (P3);
animated/GIF export and the 10 MB GIF gate; theme preview mode and poll
voting in the viewer; live-stream view (custom media-engine P3 work
shared with `calls/`); OCR word-drag selection and Translate/Show
original for recognised text (see below); in-chat search; reactions
sending (display only).

## OCR (text recognition) — tesseract as a runtime recommendation

Text recognition in the media viewer ("Recognise text" on a photo)
is done by the platform OCR engine, never by Telim itself and never
by TDLib — there is no TDLib equivalent. On Linux the engine is
[Tesseract](https://github.com/tesseract-ocr/tesseract) (Apache 2.0).
Telim finds the `tesseract` binary on `PATH` at runtime, runs it
over the image (`stdout --psm 6 -l <lang> tsv`) and parses the word
boxes + confidences. **It is never linked, never vendored, and never
required at build time** — the app builds and runs with zero OCR
engine installed.

- **What you get with it:** the OCR panel shows the engine version
  (`tesseract 5.3.4`), the recognised text with a Copy button, a
  per-word list with confidence, and a language picker offering the
  languages the engine reports (`tesseract --list-langs`; "eng" by
  default, "eng" only when the engine reports nothing). Startup
  probes the engine once; the result is shown in Settings › Advanced
  › Text recognition (OCR) and in the panel. Unknown languages fail
  honestly (the engine exits non-zero) — no text is ever faked.
- **What happens without it:** the panel says "OCR is not available"
  with the install hint, Settings shows "not installed", and
  everything else works. A blank image recognises nothing and says
  so.
- **Install it:**
  - Linux (Debian/Ubuntu): `sudo apt install tesseract-ocr tesseract-ocr-eng`
    (more languages: `tesseract-ocr-<code>`, e.g. `tesseract-ocr-fas`).
  - macOS: `brew install tesseract` (all language data: `brew install tesseract-lang`).
  - Windows: the UB Mannheim installer
    (`tesseract-ocr-w64-setup-*.exe`, linked from the official
    tesseract install guide) or `winget install UB-Mannheim.TesseractOCR`;
    add `C:\Program Files\Tesseract-OCR` to `PATH`.
  - Verify with `tesseract --version` and `tesseract --list-langs`.
- **Why no bundled engine:** a vendored tesseract would mean
  shipping the engine binary + ~2 MB per language of traineddata +
  its Leptonica/shared-library chain inside this repo, and keeping
  that build working on every platform Telim targets — out of scope
  for this repo. The system package manager is the distribution
  route; Telim treats the engine as an optional platform service,
  like a system spellchecker. (Same reason nothing is `find_program`
  hard-failed in CMake.)
- **Sandbox note (this VM):** plain `apt-get install tesseract-ocr`
  fails here — a broken clang-18 dependency state blocks *all* apt
  installs. The working route is downloading the noble .debs and
  stage-extracting them into `/usr/local` (tesseract 5.3.4, verified
  2026-12-09):
  `apt-get download tesseract-ocr tesseract-ocr-eng tesseract-ocr-osd libtesseract5 liblept5 libgif7`
  then extract each with `dpkg-deb -x <deb> <stage>` and copy
  `stage/usr/*` into `/usr/local`, `ldconfig`, and check
  `TESSDATA_PREFIX=/usr/local/share/tesseract-ocr/5/tessdata tesseract --list-langs`.
  The .debs and a one-command script live in
  `~/workspace/telim/tesseract-restore/restore.sh` (same pattern as
  the FFmpeg 6.1 restore); `/usr/local` is wiped on VM restarts, so
  re-run the script after one. Telim itself needs no
  `TESSDATA_PREFIX`: when it is unset and the `/usr/local` tessdata
  dir exists, `src/media/ocr.cpp` sets it for the engine runs
  (a system install at `/usr` needs nothing).
- **Deferred, not dropped:** Translate / Show original for
  recognised text (translation is a separate provider, not part of
  the OCR module) and word-drag selection over the photo (needs a
  text-selection-over-image primitive CUI does not have). The panel's
  Copy button covers copy; the per-word list covers confidence.


## Status: Core Messaging — dialogs, history, chat helpers, PeerListBox

Built 2026-12-09 on top of login+shell (local only, not pushed):

- **Dialogs** (`dialogs/` note): real chat list over the foundation
  Session — 62px rows (56px compact), PINNED/RECENT sections, folder
  tabs (All/Unread/Groups/Channels), archive band (expands inline;
  the archive *action* is an explicit TODO — TDLib 1.8.71 has no
  archive function), unread badges (grey when muted, `@N` mention
  marker), typing indicators, list search plus global search
  (`searchChats` + `searchMessages` with CHATS / MESSAGES results).
  Chat-row context menu (Mute — live via `setChatNotificationSettings`,
  Mark as read, Pin, Archive disabled, not fake).
- **History** (`history/` note): message list with date dividers and
  sender grouping, reply quotes, forwarded headers, "(edited)" marks,
  reaction display, per-message context menu (Reply, Forward, Copy
  text, Delete, React, Edit on own messages), composer with emoji
  button and autocomplete (mentions, emoji shortcodes), reply-to bar
  parked per-chat in the draft, edit bar, pinned-message bar wired
  from `getChatPinnedMessage` (honest empty state where no data), inline
  keyboards and custom reply keyboards above the composer, Failed +
  Retry. Mock dev override `TELIM_DEBUG_PINNED=1` seeds the pinned bar
  for screenshots.
- **Chat helpers + menus** (`chat_helpers/` + `menu/` notes): emoji /
  sticker picker entry, autocomplete, bot-keyboard rendering, compose
  helpers, context-menu builders shared by dialogs and history.
  `Session::messageFromTl` now reads `sender_id` (the TDLib field —
  the old `message_sender_id` read left every senderId 0) and parses
  forward origin, edit date and reactions; `Session` gained `peers()`
  and `stickerSetIds()` enumeration accessors.
- **PeerListBox** (`boxes/` note, the shared picker): reusable CUI
  dialog over the foundation model — search, CONTACTS / GROUPS
  sections, single- and multi-select — used for the new-chat flow
  (pencil button) and for forwarding (message menu → Forward →
  pick a chat → the copy lands with a "Forwarded from …" header).
- **Tests wired into CMake:** `ctest` now runs all six suites
  (`test_foundation`, `test_fluid`, `test_qr`, `test_login_shell`,
  `test_dialogs_history` — 107 checks, `test_chat_helpers_boxes` —
  128 checks), closing the hand-compiled-only gap.
- Verified headless in `--mock` mode: dialogs list, history with
  replies/edited/forwarded/pinned bar, forward end-to-end, reply
  parked per-chat, PeerListBox new-chat and forward flows, QR login
  screen still renders (`telim-core-*.png`). Live-chat verification
  is still blocked by the sandbox egress gateway (see below), not by
  Telim.

**Deferred (not dropped):** other `boxes/` beyond PeerListBox
(send-files/share editors — need the media pipeline; GIFs picker tab —
needs inline-bot results; masks picker tab — needs mask sticker sets);
in-chat search; jump-to-message from global search / pinned bar
(needs scroll-to-message, P2); multi-line composer (`kit::field` is
single-line); schedule-date and custom-mute-duration pickers (markers
only — never a fake send); reactions sending (display only for now).

## Status: Fluid — Telegram Fluid redesign (on top of P1)

P1 (TDLib wiring, real login) is done. The Fluid phase applies the
Telegram Fluid redesign to the client as native C/CUI (design bundle:
`~/workspace/telim-design/telegram-redesign/` — `preview.html` is a
design reference only, never shipped):

- **4-column layout at 1440×900:** rail 76 / chat list 320 / message
  area / inspector 306, with the responsive rules from the design
  system — below 1180px the inspector becomes an overlay popover
  (panel button in the chat header), 900–1179 list 290, 720–899 compact
  rail 64 + list 260, below 720 a single workspace (list or chat, with
  a Back button). List and inspector widths are draggable splits and
  persist, as do theme, density and inspector visibility, in
  `~/.config/telim/fluid.conf`.
- **Fluid themes from `tokens.json`:** light accent `#2163E8`, dark
  accent `#78A8FF`, applied every frame on top of CUI's theme system
  (`src/ui/fluid/theme.{h,cpp}`). Toggle from the rail (moon/sun) or
  Settings. The in-app setting wins over CUI's `CUI_THEME` env var.
- **Rail** (profile avatar, Chats / Personal / Groups / Channels /
  Bots / Saved / Archive filters with real unread badges), **chat
  tabs** (All / Unread / Groups / Channels), **search** (Ctrl+K
  focuses it), **PINNED / RECENT sections** (pinned state read from
  TDLib chat positions in live mode), **inspector** (profile, status,
  shared-media tabs), **per-chat drafts** (a draft survives switching
  chats and returns with the chat), and a working **Settings dialog**
  (Light/Dark, compact density, reduced motion).
- **Modules** (`src/ui/fluid/`, per the bundle's `AGENT_PROMPT.md`):
  `theme`, `layout` (pure responsive rules), `state` (persisted UI
  state), `widgets` (rail item, tab bar, chat row), `screens`
  (inspector). The adapter to TDLib is unchanged from P1
  (`onSelectChatLive`, `sendTextMessage`, `markChatRead` in
  `src/main.cpp`); no network calls happen in paint callbacks.
- **Bug fixed on the way in:** P1 left the P0 placeholder chats in the
  list alongside live chats after login; the list is now cleared the
  first time authorization reaches Ready.

**Screenshots (headless, 2026-12-08):** `telim-fluid-light.png` and
`telim-fluid-dark.png` (1440×900), `telim-fluid-1024.png` (1024×768),
`telim-fluid-setup.png` (login setup screen) — in
`~/workspace/your_files/`.

**Not yet built (Fluid scope):** stories row (no stories backend in
P1 — the row is omitted rather than faked), pinned-message strip (no
pinned-message data in P1), inspector member list and shared-media
content (tabs show an honest empty state), new-chat flow, in-chat
search, calls UI beyond the existing P3 toasts, and the full Settings
screens (language, notifications, storage, account). See "Known
limits" for the measured deviations from the reference screenshots.

## Status: Login + Shell — QR-first login, window/tray controller, CUI kit

Built 2026-12-09 on top of the foundation tranche (local only, not pushed):

- **QR-first login** (`intro/` note): the welcome screen goes to the QR
  screen; phone is the fallback. The QR code is rendered as a real image
  in CUI from a fresh QR encoder (`src/ui/qr.{h,cpp}` — byte mode,
  versions 1–10, EC L/M/Q/H, spec-minimum mask choice; verified
  bit-identical to the Python `qrcode` reference at forced masks, and
  the on-screen pixels match the encoder output 1089/1089 modules).
  Four code-screen variants from `CodeInfo` (Telegram-message with resend,
  SMS with voice-call countdown, Fragment URL, email pattern), email-address
  login, password screen with recovery mode and reset-account confirm,
  registration with the terms gate. QR → phone needs a fresh database:
  TDLib 1.8.71 has no call to leave `WaitOtherDeviceConfirmation`, so the
  fallback uses `TdClient::resetAuth()` (stop, delete DB files, restart).
  `api_id` is now also masked in the send-params debug log.
- **Shell** (`mainwindow/` + `mainwidget/` + `window/` + `tray/` notes):
  window controller with work modes (WindowAndTray / TrayOnly / WindowOnly),
  geometry persistence (`~/.config/telim/shell.conf`), first-show rules,
  passcode lock (salted SHA-256, 5-bad-tries flood, auto-lock timer),
  terms lock (persistent modal; decline goes through a second box and a
  delete confirm), setup-email lock flow, main menu from the rail
  (rows without a backend are disabled, never fake), window title from
  the active chat + unread counts, connecting strip (display-only —
  TDLib has no "Try now" action), notifications toggle state machine.
  Linux system tray on raw X11 (XEmbed protocol, unread badge, tray menu);
  no AppIndicator/D-Bus dependency.
- **CUI kit start** (`src/ui/kit.{h,cpp}`): digit-box code input
  (auto-advance via re-keyed autofocus — pinned CUI v1.5.0 has no
  `cui_focus_id`; that setter arrived in CUI after 1.5.0), field wrapper,
  confirm box, QR image widget. Scoped to what login + shell use.
- **UI-loop event block fixed:** the frame requests a timed wake
  (`cui_request_wakeup`: 0.25 s during login, 0.5 s when Ready), so auth
  and network updates redraw under Xvfb with no input. Verified headless:
  with throwaway credentials the app advances from "Connecting…" to the
  welcome screen on its own, and clicking "Start Messaging" reaches the
  QR screen (`telim-login-live-wake.png`, `telim-login-live-qr.png`).
- **Dev override:** `TELIM_LOGIN_SCREEN=qr|phone|code|code-sms|email|password|registration`
  with `--mock` renders that login screen with fake data for screenshots.

**Deferred (not dropped):** close-to-tray on window close (needs a CUI
close hook — the X11 backend quits on WM_DELETE_WINDOW with no hook);
passkey link on the QR screen (platform WebAuthn ceremony is P3);
password hint (needs `getPasswordState`, P2); sign-up profile photo
(after login via `setProfilePhoto`, P2); `cancelAuthenticationCode`
does not exist in TDLib — leaving the code screen cannot cancel it
server-side. Live login end-to-end is still blocked by the sandbox
egress gateway (see below), not by Telim.


## Status: P1 — TDLib wiring and real login

P0 (skeleton, mock data only) is done. P1 wires up TDLib and real login:

- **TDLib v1.8.71** (`tdlib/td`, commit `b04fce43`) built once and installed
  to `~/workspace/telim/tdlib-install`; Telim links `Td::TdJson` and talks
  to Telegram through TDLib's JSON interface (`src/tdlib_client.{h,cpp}`).
- **Login screens in CUI:** QR-first login (welcome → QR code as a real
  image → phone fallback), phone number → SMS/code → 2FA password →
  registration for new accounts (see "Login + Shell" above). The auth
  state machine is driven by `updateAuthorizationState`; TDLib parameters
  are sent automatically (in TDLib 1.8.71 `setTdlibParameters` takes flat
  fields — no `tdlibParameters` wrapper — and the database encryption key
  is one of them; there is no separate encryption-key step).
- **Session persistence:** TDLib's encrypted database in
  `~/.local/share/telim/tdlib` (override with `TELIM_DATA_DIR`) keeps the
  session, so a second launch goes straight to the chat list. The database
  encryption key is a random 32-byte value stored in that directory
  (`tdlib/key`).
- **Live chat list, history and sending:** once logged in, the chat list,
  message history and composer are driven by TDLib data
  (`getChats`/`getChat`/`getChatHistory`/`sendMessage`, plus
  `updateNewChat`/`updateChatLastMessage`/`updateNewMessage`).
  `--mock` still runs the P0 mock layout for UI development with no
  network at all.

**Not yet done / untested:** a real Telegram login end-to-end (needs the
user's phone number and the code they receive). Verified 2026-12-08: with
the user's own `api_id`/`api_hash` the client initialises TDLib and
reaches the phone-number login screen (headless smoke test, screenshot
`telim-p1-login.png`). Presence (online/last-seen), avatars, media
download/display, replies, and everything in P2/P3 are still to come.

## Credentials — read this first

Telim needs your **own** Telegram `api_id` / `api_hash`. Get them free at
https://my.telegram.org (log in, go to "API development tools", create an
app). **Never reuse tdesktop's api_id/api_hash.**

Supply them in one of two ways (environment wins over the file):

```sh
export TELIM_API_ID=123456
export TELIM_API_HASH=0123456789abcdef0123456789abcdef
./build/telim
```

or write them to `~/.config/telim/api.env`:

```
TELIM_API_ID=123456
TELIM_API_HASH=0123456789abcdef0123456789abcdef
```

Rules Telim follows: the values are never hard-coded, never logged, never
committed (the config paths are git-ignored), and never entered in the UI.
Without them the app shows setup help instead of logging in.

## Architecture

```
CUI (UI, C99, immediate-mode)  <->  Telim app layer (C++17)
                                        <->  TDLib v1.8.71 (Telegram core)
```

- **UI:** CUI v1.5.0, fetched by CMake FetchContent, pinned to tag `v1.5.0`.
  One window, one frame function, app state in plain C++ structs. The
  Fluid theme/layout/widgets live in `src/ui/fluid/` (`theme`, `layout`,
  `state`, `widgets`, `screens`); `tests/test_fluid.cpp` covers the pure
  layout/state logic (`g++ -std=c++17 -I src tests/test_fluid.cpp
  src/ui/fluid/layout.cpp src/ui/fluid/state.cpp -o /tmp/test_fluid`).
- **Telegram core:** [TDLib](https://github.com/tdlib/td). It handles the
  network, encryption and local data storage, so Telim's own code is the UI
  plus a thin TDLib client (`src/tdlib_client.{h,cpp}`, JSON interface) and
  a dependency-free JSON parser (`src/json.h`).
- **Reference:** `~/workspace/telim/tdesktop` (local clone, v7.5.1,
  582,614 lines) is consulted for *what* Telegram Desktop does, never
  copied for *how*.

## Build on Linux

Prerequisites: a C++17 compiler, CMake 3.14+, the X11 headers, OpenSSL,
zlib and gperf (TDLib build only). Tesseract is **not** a build
prerequisite — it is an optional runtime recommendation for OCR (see
the OCR section above); install it with
`sudo apt install tesseract-ocr tesseract-ocr-eng` if you want text
recognition in the media viewer.

```sh
sudo apt install build-essential cmake libx11-dev libssl-dev zlib1g-dev gperf
```

Build TDLib once (takes a while — tens of minutes on a small machine;
use `-j2` or less on low-memory machines):

```sh
git clone --depth 1 --branch v1.8.71 https://github.com/tdlib/td.git tdlib
cmake -S tdlib -B tdlib/build -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX=$PWD/tdlib-install
cmake --build tdlib/build --target tdjson -j2
cmake --install tdlib/build --prefix $PWD/tdlib-install
```

Then build Telim (it finds TDLib under `../tdlib-install` by default;
override with `-DTDLIB_ROOT=...`). Without TDLib it still builds, but
only `--mock` mode works:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/telim            # live mode (needs credentials, see above)
./build/telim --mock     # mock data, no network
```

The first configure downloads CUI v1.5.0 from GitHub (FetchContent).
Windows and macOS builds use the same CMake project — CUI covers all three
— but only Linux has been built and run so far.

Environment variables from CUI that are useful while developing:

```sh
CUI_RENDERER=software ./build/telim   # force the software renderer
CUI_SCREENSHOT=shot.png ./build/telim # save a screenshot and quit
TELIM_WINDOW=1024x768 ./build/telim  # dev override for the window size
                                      # (responsive screenshots; min 560x460)
```

The Fluid theme is controlled in-app (rail toggle / Settings) and
persisted in `~/.config/telim/fluid.conf`; CUI's `CUI_THEME` env var is
overridden by it.

## td_api mapping (P1 verdicts)

Checked against `td_api.tl` from TDLib v1.8.71 (full note:
`~/workspace/analysis/Telim-p1-tdapi-mapping.md`). Every "Verify P1" /
"Unverified" row from the roadmap now has a verdict. Headline: almost
everything is TDLib-covered — including secret chats
(`createNewSecretChat`, implemented in TDLib), Passport, Instant View
data (`getWebPageInstantView`), voice transcription (`recognizeSpeech`),
passkeys, Stars, stories and payments. The only remaining custom items
are **call media transport** (signalling is TDLib; no tgvoip/RTP in
TDLib), the **TON wallet + BOC handling** (no `getWallet` in `td_api.tl`),
and the **Web Apps/games webview host** (data via `getWebAppUrl`; the
webview + JS bridge is Telim's). All three are P3, fresh code modelled on
the reference's behaviour, never copied.

## Roadmap (condensed)

Full inventory: see `Telim-roadmap.md` (goal document) — **every**
Telegram Desktop `SourceFiles` section (44 directories + top-level files),
each with its CUI equivalent and phase. Nothing is dropped; P3 is
mandatory, not optional.

- **P0 — Skeleton (done):** CMake + CUI window, 3-pane mock layout,
  search, composer, theme toggle. No network.
- **P1 — MVP chat (done 2026-12-08):** TDLib wiring, login (phone + code, QR),
  session persistence, real chat list, 1-1/group text send/receive,
  history. Verified headless: client reaches the phone login screen with
  the user's credentials; live login end-to-end still needs the user's
  phone number + code. In-chat search and photo display are still open
  in P1.
- **P2 — Everyday features:** replies, forwards, edit/delete and the
  dialogs/history core are done (2026-12-09, core messaging tranche);
  media is done (2026-12-09, media tranche: streaming design, media
  viewer, photo editor, stories viewer, audio engine, inspector
  shared-media tabs); still open in P2: reactions sending,
  stickers/emoji/GIFs, folders, archive action (no TDLib function in
  1.8.71), contacts, notifications, settings, scheduled messages,
  polls, bots/inline, saved messages.
- **Fluid — Telegram Fluid redesign (done 2026-12-08, on top of P1):**
  4-column layout, Fluid themes, rail + tabs + PINNED/RECENT, inspector,
  per-chat drafts, working appearance settings. Verified headless at
  1440×900 light/dark and 1024×768; stories row, inspector
  members/media content and full Settings screens remain open (see above).
- **P3 — Advanced & completion (mandatory):** voice/video calls, stories,
  channels admin + statistics, payments, Telegram Stars/gifts, wallet
  (TON), Instant View, Passport, data export, themes,
  translation/transcription, business features, Web Apps/games, updater,
  test harness — every remaining section, including the three custom items
  above.

Full parity is a long multi-phase programme; each P3 item is a subsystem on
its own in the reference (calls ~46k lines, wallet ~76k, Instant View
~114k in tdesktop).

## Known limits

- CUI has no screen-reader support, and Arabic/Persian text shaping is
  partial/experimental (single-line fields only, with
  `CUI_TEXT_SHAPING=ON`). **This build has shaping OFF**
  (`CUI_TEXT_SHAPING=OFF` in the build cache), so RTL/shaping/IME
  support is *not* claimed: Persian/Arabic chat text renders unshaped
  and the layout does not mirror. Enabling CUI's experimental shaping
  is a separate decision (it covers static RTL lines only).
- **Fluid deviations from the reference screenshots** (measured, not
  hidden): in dark mode outgoing bubbles use the dark accent `#78A8FF`
  with dark text instead of the token's `#245BC9` with white text,
  because CUI's chat component derives outgoing bubbles from the
  accent token; rail nav items are 72px wide (not the spec's 60) so
  the label and unread badge fit; CUI has no megaphone or bot glyph,
  so Channels uses the Radio icon and Bots the At-sign; below 1180px
  the inspector is an overlay popover rather than a docked panel, and
  it starts closed at narrow widths until the panel button is pressed
  (Esc/outside-click dismissal wins over the persisted open state).
- CUI's chat component still renders a "?" avatar placeholder on
  grouped incoming bubbles (pre-existing since P0, unchanged by Fluid).
- No tdesktop code is in this repository. Behaviour is re-implemented
  from the Telegram API via TDLib.

## Licence

To be decided by the project owner. Telim's own code is original;
CUI is MIT, TDLib is Boost 1.0.
