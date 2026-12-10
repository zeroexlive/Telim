cmake_minimum_required(VERSION 3.14)
project(Telim VERSION 0.3.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# CUI — immediate-mode C99 UI library, pinned to the v1.5.0 release.
# (CUI's own CMakeLists is version 1.5.0; see docs/getting-started.md.)
include(FetchContent)
FetchContent_Declare(
    cui
    GIT_REPOSITORY https://github.com/yappologistic/CUI.git
    GIT_TAG v1.5.0
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(cui)

# TDLib — Telegram client library (JSON interface, td_json_client.h).
# Build it once from ~/workspace/telim/tdlib (v1.8.71) and install it to
# ~/workspace/telim/tdlib-install; or point -DTDLIB_ROOT=... at another
# install prefix. When TDLib is not found the build still succeeds, but
# without live login: the app then only runs in --mock mode, and
# TELIM_ENABLE_TDLIB is off (see src/tdlib_client.h for the stub).
option(TELIM_ENABLE_TDLIB "Link TDLib for live Telegram login/chat" ON)
if(TELIM_ENABLE_TDLIB)
    if(NOT TDLIB_ROOT)
        set(TDLIB_ROOT ${CMAKE_SOURCE_DIR}/../tdlib-install)
    endif()
    list(APPEND CMAKE_PREFIX_PATH ${TDLIB_ROOT})
    find_package(Td QUIET)
    if(NOT Td_FOUND)
        message(WARNING "TDLib not found under ${TDLIB_ROOT} (set -DTDLIB_ROOT=...); "
                        "building WITHOUT live login (mock mode only)")
        set(TELIM_ENABLE_TDLIB OFF)
    endif()
endif()

add_executable(telim src/main.cpp src/tdlib_client.cpp
               src/data/model.cpp
               src/api/managers.cpp
               src/apiwrap/api_wrap.cpp
               src/ui/qr.cpp src/ui/kit.cpp src/ui/shell.cpp src/ui/tray.cpp
               src/ui/window_icon.cpp
               src/ui/fluid/theme.cpp src/ui/fluid/layout.cpp
               src/ui/fluid/state.cpp src/ui/fluid/widgets.cpp
               src/ui/fluid/screens.cpp)
# Sub-module headers are included as "data/model.h", "api/managers.h",
# "apiwrap/api_wrap.h" from src/ (and from each other).
target_include_directories(telim PRIVATE src)
target_link_libraries(telim PRIVATE cui::cui)
if(UNIX AND NOT APPLE)
    # The tray module talks raw X11 (XEmbed system-tray protocol).
    find_package(X11 REQUIRED)
    target_link_libraries(telim PRIVATE X11::X11)
endif()
if(TELIM_ENABLE_TDLIB)
    target_link_libraries(telim PRIVATE Td::TdJson)
    target_compile_definitions(telim PRIVATE TELIM_ENABLE_TDLIB)
endif()
cui_app_target(telim)
target_compile_options(telim PRIVATE -Wall -Wextra)

# Media (P2 tranche): FFmpeg decode only, linked as a library — never
# vendored (install: apt install libavformat-dev libavcodec-dev
# libswscale-dev libswresample-dev libavfilter-dev libpulse-dev).
find_package(PkgConfig REQUIRED)
pkg_check_modules(FFMPEG REQUIRED libavformat libavcodec libswscale
                  libswresample libavfilter libavutil)
pkg_check_modules(PULSE REQUIRED libpulse-simple)
target_sources(telim PRIVATE
               src/media/ffmpeg_util.cpp
               src/media/streaming.cpp
               src/media/audio.cpp
               src/media/ocr.cpp
               src/media/demo_media.cpp
               src/ui/media_viewer.cpp
               src/ui/stories.cpp
               src/ui/player_bar.cpp
               src/ui/editor.cpp
               src/ui/editor_timelines.cpp
               src/ui/live_stream.cpp)
target_include_directories(telim PRIVATE
                           ${FFMPEG_INCLUDE_DIRS} ${PULSE_INCLUDE_DIRS})
target_link_libraries(telim PRIVATE ${FFMPEG_LIBRARIES} ${PULSE_LIBRARIES})

# Wallet BOC builder (Worker A): cell hashing uses OpenSSL EVP SHA-256.
find_package(OpenSSL REQUIRED)
target_link_libraries(telim PRIVATE OpenSSL::Crypto)

# Core-messaging sources (dialogs/history/chat_helpers/menu/PeerListBox).
target_sources(telim PRIVATE
               src/ui/dialogs.cpp
               src/ui/history.cpp
               src/ui/chat_helpers.cpp
               src/ui/completion.cpp
               src/ui/menu.cpp
               src/ui/boxes/peer_list_box.cpp)

# Profiles + settings tranche (info panes, settings screens, profile
# parsing, local settings store).
target_sources(telim PRIVATE
               src/data/profile.cpp
               src/data/settings_store.cpp
               src/ui/settings.cpp
               src/ui/info.cpp
               src/ui/info_stats.cpp)

# Completion B tranche (secret chats, multi-account, close-to-tray
# setting, password hint, profile photo, MPRIS). The MPRIS service
# speaks the D-Bus wire protocol directly (no libdbus dependency).
target_sources(telim PRIVATE
               src/data/accounts.cpp
               src/data/secret_chat.cpp
               src/media/mpris.cpp)

# Features tranche (calls, inline bots, tgw, Passport, payments, IV,
# export, statistics, WebAuthn). The statistics screens extend the
# info/ statistics pane (src/ui/info_stats.cpp) rather than duplicating
# it.
target_sources(telim PRIVATE
               src/ui/calls.cpp
               src/ui/webauthn.cpp
               src/ui/inline_bots.cpp
               src/ui/tgw.cpp
               src/ui/passport.cpp
               src/ui/payments.cpp
               src/ui/iv.cpp
               src/ui/export.cpp)

# Wallet + News tracks (P3): TON wallet data layer (BOC, toncenter
# codecs, session model) + wallet UI, and the News feed model +
# custom-MTProto request builders + CUI News section. The signing
# engine, send-side BOC builder, live toncenter transport and News
# MTProto transport are still open — see src/wallet/wallet.h and
# src/news/news_requests.h; stubs refuse honestly, never fake.
target_sources(telim PRIVATE
               src/wallet/boc.cpp
               src/wallet/cell.cpp
               src/wallet/boc_build.cpp
               src/wallet/toncenter.cpp
               src/wallet/wallet.cpp
               src/ui/wallet.cpp
               src/news/news_model.cpp
               src/news/news_requests.cpp
               src/ui/news.cpp)

# Wallet signing engine (Worker B): TON mnemonic phrases + Ed25519
# signing + v4R2 wallet addresses (OpenSSL EVP; no libsodium).
# wallet_signer.cpp is the ISigner adapter over Worker A's
# src/wallet/boc_build.h seam; the merged build proves the seam.
# (OpenSSL was found + linked above, with the BOC builder.)
target_sources(telim PRIVATE
               src/wallet/mnemonic.cpp
               src/wallet/signer.cpp
               src/wallet/wallet_signer.cpp)

# Boxes B tranche (ringtones, account/self-destruction TTL, username,
# translate, URL auth): per-feature TDLib managers (see managers.h)
# + the five boxes (src/ui/boxes_b.cpp), wired into the settings
# screens, the message context menu (Translate) and the loginUrl
# inline-button flow in main.cpp.
target_sources(telim PRIVATE src/ui/boxes_b.cpp)

# Fluid Asset Pack v2: the pack's PNGs are binary and the snapshot push
# carries text only, so a curated subset is embedded as base64 text in
# the generated src/ui/fluid_assets_data.h (tools/generate_fluid_assets.py
# regenerates it from the pack copy in the workspace). The loader below
# decodes on demand and falls back to CUI glyphs when art is absent.
target_sources(telim PRIVATE src/ui/fluid_assets.cpp)

# Boxes group C: story boxes, reactions settings, star-gift /
# sticker-creator clusters, select-future-owner box.
target_sources(telim PRIVATE src/ui/boxes_c.cpp)

# Stream tranche: the live-stream segment feeder (polls
# getGroupCallStreams, fetches segments in time order, appends them
# to the StreamPlayer's growing RangeFile). The mock segment source
# lives in the same translation unit; main.cpp drives it in
# TELIM_DEBUG_LIVESTREAM_SEGMENTS mode.
target_sources(telim PRIVATE src/ui/live_stream_feeder.cpp)

# Tests — hand-compiled before this tranche; now CTest targets so
# `ctest` in the build dir runs them all. Each test compiles the
# sources it needs (see the compile command in each test file's
# header); none of them needs a display.
include(CTest)
if(BUILD_TESTING)
    add_executable(test_foundation tests/test_foundation.cpp
                   src/data/model.cpp src/data/secret_chat.cpp src/data/profile.cpp
                   src/api/managers.cpp
                   src/apiwrap/api_wrap.cpp src/tdlib_client.cpp)
    target_include_directories(test_foundation PRIVATE src)
    target_compile_options(test_foundation PRIVATE -Wall -Wextra)
    add_test(NAME foundation COMMAND test_foundation)

    add_executable(test_fluid tests/test_fluid.cpp
                   src/ui/fluid/layout.cpp src/ui/fluid/state.cpp)
    target_include_directories(test_fluid PRIVATE src)
    target_compile_options(test_fluid PRIVATE -Wall -Wextra)
    add_test(NAME fluid COMMAND test_fluid)

    add_executable(test_qr tests/test_qr.cpp src/ui/qr.cpp)
    target_include_directories(test_qr PRIVATE src)
    target_compile_options(test_qr PRIVATE -Wall -Wextra)
    add_test(NAME qr COMMAND test_qr)

    add_executable(test_login_shell tests/test_login_shell.cpp
                   src/ui/shell.cpp src/tdlib_client.cpp)
    target_include_directories(test_login_shell PRIVATE src)
    target_compile_options(test_login_shell PRIVATE -Wall -Wextra)
    if(TELIM_ENABLE_TDLIB)
        target_link_libraries(test_login_shell PRIVATE Td::TdJson)
    endif()
    add_test(NAME login_shell COMMAND test_login_shell)

    add_executable(test_dialogs_history tests/test_dialogs_history.cpp
                   src/ui/dialogs.cpp src/ui/history.cpp
                   src/ui/menu.cpp src/ui/chat_helpers.cpp
                   src/ui/completion.cpp src/ui/inline_bots.cpp
                   src/ui/boxes/peer_list_box.cpp
                   src/data/model.cpp src/data/secret_chat.cpp src/data/profile.cpp
                   src/apiwrap/api_wrap.cpp
                   src/api/managers.cpp src/tdlib_client.cpp
                   src/ui/fluid/widgets.cpp src/ui/fluid/theme.cpp
                   src/ui/kit.cpp src/ui/qr.cpp
                   src/ui/fluid_assets.cpp src/media/ffmpeg_util.cpp)
    target_include_directories(test_dialogs_history PRIVATE src
                               ${FFMPEG_INCLUDE_DIRS})
    target_compile_options(test_dialogs_history PRIVATE -Wall -Wextra)
    target_link_libraries(test_dialogs_history PRIVATE cui::cui
                          ${FFMPEG_LIBRARIES})
    add_test(NAME dialogs_history COMMAND test_dialogs_history)

    add_executable(test_chat_helpers_boxes
                   tests/test_chat_helpers_boxes.cpp
                   src/data/model.cpp src/data/secret_chat.cpp src/tdlib_client.cpp
                   src/ui/chat_helpers.cpp src/ui/menu.cpp
                   src/ui/boxes/peer_list_box.cpp
                   src/ui/fluid_assets.cpp src/media/ffmpeg_util.cpp)
    target_include_directories(test_chat_helpers_boxes PRIVATE src
                               ${FFMPEG_INCLUDE_DIRS})
    target_compile_options(test_chat_helpers_boxes PRIVATE -Wall -Wextra)
    target_link_libraries(test_chat_helpers_boxes PRIVATE cui::cui
                          ${FFMPEG_LIBRARIES})
    if(TELIM_ENABLE_TDLIB)
        target_link_libraries(test_chat_helpers_boxes PRIVATE Td::TdJson)
    endif()
    add_test(NAME chat_helpers_boxes COMMAND test_chat_helpers_boxes)

    # P2 media tests (no display needed; audio runs in silent mode
    # when no PulseAudio server is reachable).
    add_executable(test_media tests/test_media.cpp
                   src/media/streaming.cpp src/media/audio.cpp
                   src/media/ffmpeg_util.cpp)
    target_include_directories(test_media PRIVATE src
                               ${FFMPEG_INCLUDE_DIRS} ${PULSE_INCLUDE_DIRS})
    target_compile_options(test_media PRIVATE -Wall -Wextra)
    target_link_libraries(test_media PRIVATE ${FFMPEG_LIBRARIES}
                          ${PULSE_LIBRARIES})
    add_test(NAME media COMMAND test_media)

    add_executable(test_ffmpeg tests/test_ffmpeg.cpp
                   src/media/ffmpeg_util.cpp)
    target_include_directories(test_ffmpeg PRIVATE src ${FFMPEG_INCLUDE_DIRS})
    target_compile_options(test_ffmpeg PRIVATE -Wall -Wextra)
    target_link_libraries(test_ffmpeg PRIVATE ${FFMPEG_LIBRARIES})
    add_test(NAME ffmpeg COMMAND test_ffmpeg)

    add_executable(test_editor tests/test_editor.cpp src/ui/editor.cpp
                   src/ui/editor_timelines.cpp src/media/ffmpeg_util.cpp
                   src/ui/fluid_assets.cpp)
    target_include_directories(test_editor PRIVATE src
                               ${FFMPEG_INCLUDE_DIRS})
    target_compile_options(test_editor PRIVATE -Wall -Wextra)
    target_link_libraries(test_editor PRIVATE cui::cui ${FFMPEG_LIBRARIES})
    add_test(NAME editor COMMAND test_editor)

    # Profiles + settings tranche: settings index/deep links, store
    # round-trip, member lists, statistics parse + XLSX export,
    # archive-band count, edit-draft stash. No display needed.
    add_executable(test_profiles_settings tests/test_profiles_settings.cpp
                   src/data/model.cpp src/data/secret_chat.cpp src/data/profile.cpp
                   src/data/settings_store.cpp src/ui/settings.cpp
                   src/ui/boxes_b.cpp
                   src/ui/info_stats.cpp src/ui/history.cpp
                   src/ui/dialogs.cpp src/ui/shell.cpp src/ui/menu.cpp
                   src/ui/chat_helpers.cpp src/ui/completion.cpp
                   src/ui/inline_bots.cpp src/ui/boxes/peer_list_box.cpp
                   src/api/managers.cpp src/apiwrap/api_wrap.cpp
                   src/tdlib_client.cpp src/ui/fluid/widgets.cpp
                   src/ui/fluid/theme.cpp src/ui/kit.cpp src/ui/qr.cpp
                   src/ui/wallet.cpp src/wallet/wallet.cpp
                   src/wallet/cell.cpp src/wallet/boc_build.cpp
                   src/wallet/boc.cpp src/wallet/mnemonic.cpp
                   src/wallet/signer.cpp src/wallet/wallet_signer.cpp
                   src/ui/fluid_assets.cpp src/media/ffmpeg_util.cpp
                   src/media/ocr.cpp)
    target_include_directories(test_profiles_settings PRIVATE src
                               ${FFMPEG_INCLUDE_DIRS})
    target_compile_options(test_profiles_settings PRIVATE -Wall -Wextra)
    target_link_libraries(test_profiles_settings PRIVATE cui::cui
                          ${FFMPEG_LIBRARIES} OpenSSL::Crypto)
    if(TELIM_ENABLE_TDLIB)
        target_link_libraries(test_profiles_settings PRIVATE Td::TdJson)
    endif()
    add_test(NAME profiles_settings COMMAND test_profiles_settings)

    # Features tranche: call state machine, passkey ceremony, inline
    # results, tgw bridge, Passport/Payment forms, IV page model, export
    # formatting, statistics aggregation. No display needed.
    add_executable(test_calls tests/test_calls.cpp
                   src/ui/calls.cpp src/data/model.cpp src/data/secret_chat.cpp src/tdlib_client.cpp)
    target_include_directories(test_calls PRIVATE src)
    target_compile_options(test_calls PRIVATE -Wall -Wextra)
    target_link_libraries(test_calls PRIVATE cui::cui)
    if(TELIM_ENABLE_TDLIB)
        target_link_libraries(test_calls PRIVATE Td::TdJson)
    endif()
    add_test(NAME calls COMMAND test_calls)

    add_executable(test_webauthn tests/test_webauthn.cpp
                   src/ui/webauthn.cpp src/data/model.cpp src/data/secret_chat.cpp
                   src/tdlib_client.cpp)
    target_include_directories(test_webauthn PRIVATE src)
    target_compile_options(test_webauthn PRIVATE -Wall -Wextra)
    target_link_libraries(test_webauthn PRIVATE cui::cui)
    if(TELIM_ENABLE_TDLIB)
        target_link_libraries(test_webauthn PRIVATE Td::TdJson)
    endif()
    add_test(NAME webauthn COMMAND test_webauthn)

    add_executable(test_inline_bots tests/test_inline_bots.cpp
                   src/ui/inline_bots.cpp src/data/model.cpp src/data/secret_chat.cpp
                   src/tdlib_client.cpp)
    target_include_directories(test_inline_bots PRIVATE src)
    target_compile_options(test_inline_bots PRIVATE -Wall -Wextra)
    target_link_libraries(test_inline_bots PRIVATE cui::cui)
    if(TELIM_ENABLE_TDLIB)
        target_link_libraries(test_inline_bots PRIVATE Td::TdJson)
    endif()
    add_test(NAME inline_bots COMMAND test_inline_bots)

    add_executable(test_tgw tests/test_tgw.cpp
                   src/ui/tgw.cpp src/data/model.cpp src/data/secret_chat.cpp src/tdlib_client.cpp)
    target_include_directories(test_tgw PRIVATE src)
    target_compile_options(test_tgw PRIVATE -Wall -Wextra)
    target_link_libraries(test_tgw PRIVATE cui::cui)
    if(TELIM_ENABLE_TDLIB)
        target_link_libraries(test_tgw PRIVATE Td::TdJson)
    endif()
    add_test(NAME tgw COMMAND test_tgw)

    add_executable(test_passport tests/test_passport.cpp
                   src/ui/passport.cpp src/data/model.cpp src/data/secret_chat.cpp
                   src/tdlib_client.cpp)
    target_include_directories(test_passport PRIVATE src)
    target_compile_options(test_passport PRIVATE -Wall -Wextra)
    target_link_libraries(test_passport PRIVATE cui::cui)
    if(TELIM_ENABLE_TDLIB)
        target_link_libraries(test_passport PRIVATE Td::TdJson)
    endif()
    add_test(NAME passport COMMAND test_passport)

    add_executable(test_payments tests/test_payments.cpp
                   src/ui/payments.cpp src/data/model.cpp src/data/secret_chat.cpp
                   src/tdlib_client.cpp)
    target_include_directories(test_payments PRIVATE src)
    target_compile_options(test_payments PRIVATE -Wall -Wextra)
    target_link_libraries(test_payments PRIVATE cui::cui)
    if(TELIM_ENABLE_TDLIB)
        target_link_libraries(test_payments PRIVATE Td::TdJson)
    endif()
    add_test(NAME payments COMMAND test_payments)

    add_executable(test_iv tests/test_iv.cpp
                   src/ui/iv.cpp src/tdlib_client.cpp)
    target_include_directories(test_iv PRIVATE src)
    target_compile_options(test_iv PRIVATE -Wall -Wextra)
    target_link_libraries(test_iv PRIVATE cui::cui)
    if(TELIM_ENABLE_TDLIB)
        target_link_libraries(test_iv PRIVATE Td::TdJson)
    endif()
    add_test(NAME iv COMMAND test_iv)

    add_executable(test_export tests/test_export.cpp
                   src/ui/export.cpp src/tdlib_client.cpp)
    target_include_directories(test_export PRIVATE src)
    target_compile_options(test_export PRIVATE -Wall -Wextra)
    target_link_libraries(test_export PRIVATE cui::cui)
    if(TELIM_ENABLE_TDLIB)
        target_link_libraries(test_export PRIVATE Td::TdJson)
    endif()
    add_test(NAME export COMMAND test_export)

    add_executable(test_statistics tests/test_statistics.cpp
                   src/data/model.cpp src/data/secret_chat.cpp src/data/profile.cpp
                   src/data/settings_store.cpp src/ui/settings.cpp
                   src/ui/boxes_b.cpp
                   src/ui/info_stats.cpp src/ui/history.cpp
                   src/ui/dialogs.cpp src/ui/shell.cpp src/ui/menu.cpp
                   src/ui/chat_helpers.cpp src/ui/completion.cpp
                   src/ui/inline_bots.cpp src/ui/boxes/peer_list_box.cpp
                   src/api/managers.cpp src/apiwrap/api_wrap.cpp
                   src/tdlib_client.cpp src/ui/fluid/widgets.cpp
                   src/ui/fluid/theme.cpp src/ui/kit.cpp src/ui/qr.cpp
                   src/ui/wallet.cpp src/wallet/wallet.cpp
                   src/wallet/cell.cpp src/wallet/boc_build.cpp
                   src/wallet/boc.cpp src/wallet/mnemonic.cpp
                   src/wallet/signer.cpp src/wallet/wallet_signer.cpp
                   src/ui/fluid_assets.cpp src/media/ffmpeg_util.cpp
                   src/media/ocr.cpp)
    target_include_directories(test_statistics PRIVATE src
                               ${FFMPEG_INCLUDE_DIRS})
    target_compile_options(test_statistics PRIVATE -Wall -Wextra)
    target_link_libraries(test_statistics PRIVATE cui::cui
                          ${FFMPEG_LIBRARIES} OpenSSL::Crypto)
    if(TELIM_ENABLE_TDLIB)
        target_link_libraries(test_statistics PRIVATE Td::TdJson)
    endif()
    add_test(NAME statistics COMMAND test_statistics)

    # Wallet + News tracks: BOC + toncenter codecs, wallet session
    # model, News feed state machine + MTProto request builders.
    # Pure logic — no display needed.
    add_executable(test_gram tests/test_gram.cpp
                   src/wallet/boc.cpp src/wallet/toncenter.cpp)
    target_include_directories(test_gram PRIVATE src)
    target_compile_options(test_gram PRIVATE -Wall -Wextra)
    add_test(NAME gram COMMAND test_gram)

    add_executable(test_wallet tests/test_wallet.cpp
                   src/wallet/wallet.cpp)
    target_include_directories(test_wallet PRIVATE src)
    target_compile_options(test_wallet PRIVATE -Wall -Wextra)
    add_test(NAME wallet COMMAND test_wallet)

    add_executable(test_boc_build tests/test_boc_build.cpp
                   src/wallet/cell.cpp src/wallet/boc_build.cpp
                   src/wallet/boc.cpp)
    target_include_directories(test_boc_build PRIVATE src)
    target_compile_options(test_boc_build PRIVATE -Wall -Wextra)
    target_link_libraries(test_boc_build PRIVATE OpenSSL::Crypto)
    add_test(NAME boc_build COMMAND test_boc_build)

    # Wallet signing engine (Worker B): mnemonic -> seed -> Ed25519
    # keys -> v4R2 address, sign/verify, demo refusal, secure wipe.
    # Published vectors only; no network. Links wallet.cpp for the
    # isValidTonAddress cross-check. The WalletSigner adapter is not
    # tested here — it needs Worker A's boc_build.h seam.
    add_executable(test_signer tests/test_signer.cpp
                   src/wallet/mnemonic.cpp src/wallet/signer.cpp
                   src/wallet/wallet.cpp)
    target_include_directories(test_signer PRIVATE src)
    target_compile_options(test_signer PRIVATE -Wall -Wextra)
    target_link_libraries(test_signer PRIVATE OpenSSL::Crypto)
    add_test(NAME signer COMMAND test_signer)

    # Wallet signing tranche (worker C): TonWallet manager requests,
    # send builders, UI send flow with a fake signer, confirm gate,
    # and TDLib update/response routing. Offline only (stub TdClient).
    # The merged send path links the BOC builder + signing engine
    # (cell / boc_build / boc / mnemonic / signer / wallet_signer)
    # and OpenSSL, so the real build + sign flow is exercised.
    add_executable(test_wallet_sign tests/test_wallet_sign.cpp
                   src/ui/wallet.cpp src/wallet/wallet.cpp src/ui/kit.cpp
                   src/ui/qr.cpp src/tdlib_client.cpp src/api/managers.cpp
                   src/wallet/cell.cpp src/wallet/boc_build.cpp
                   src/wallet/boc.cpp src/wallet/mnemonic.cpp
                   src/wallet/signer.cpp src/wallet/wallet_signer.cpp)
    target_include_directories(test_wallet_sign PRIVATE src)
    target_compile_options(test_wallet_sign PRIVATE -Wall -Wextra)
    target_link_libraries(test_wallet_sign PRIVATE cui::cui OpenSSL::Crypto)
    if(TELIM_ENABLE_TDLIB)
        target_link_libraries(test_wallet_sign PRIVATE Td::TdJson)
    endif()
    add_test(NAME wallet_sign COMMAND test_wallet_sign)

    add_executable(test_news tests/test_news.cpp
                   src/news/news_model.cpp src/news/news_requests.cpp
                   src/ui/news.cpp)
    target_include_directories(test_news PRIVATE src)
    target_compile_options(test_news PRIVATE -Wall -Wextra)
    target_link_libraries(test_news PRIVATE cui::cui)
    add_test(NAME news COMMAND test_news)

    # P2/P3 completion tranche (worker A): in-chat search + jump,
    # reactions, multi-line composer, GIF/masks tabs, schedule + mute
    # pickers, send-files / share / pin / delete boxes. Pure logic —
    # no display needed (render functions are link-checked via cui).
    add_executable(test_completion tests/test_completion.cpp
                   src/ui/completion.cpp src/ui/boxes/peer_list_box.cpp
                   src/ui/inline_bots.cpp src/ui/chat_helpers.cpp
                   src/ui/history.cpp src/ui/dialogs.cpp src/ui/menu.cpp
                   src/data/model.cpp src/data/secret_chat.cpp src/data/profile.cpp
                   src/api/managers.cpp src/apiwrap/api_wrap.cpp
                   src/tdlib_client.cpp src/ui/fluid/widgets.cpp
                   src/ui/fluid/theme.cpp src/ui/kit.cpp src/ui/qr.cpp
                   src/ui/fluid_assets.cpp src/media/ffmpeg_util.cpp)
    target_include_directories(test_completion PRIVATE src
                               ${FFMPEG_INCLUDE_DIRS})
    target_compile_options(test_completion PRIVATE -Wall -Wextra)
    target_link_libraries(test_completion PRIVATE cui::cui
                          ${FFMPEG_LIBRARIES})
    add_test(NAME completion COMMAND test_completion)

    add_executable(test_completion_b tests/test_completion_b.cpp
                   src/data/model.cpp src/data/profile.cpp
                   src/data/accounts.cpp src/data/secret_chat.cpp
                   src/media/mpris.cpp src/media/audio.cpp
                   src/media/ffmpeg_util.cpp
                   src/ui/shell.cpp src/api/managers.cpp
                   src/tdlib_client.cpp)
    target_include_directories(test_completion_b PRIVATE src
                               ${FFMPEG_INCLUDE_DIRS} ${PULSE_INCLUDE_DIRS})
    target_compile_options(test_completion_b PRIVATE -Wall -Wextra)
    target_link_libraries(test_completion_b PRIVATE cui::cui
                          ${FFMPEG_LIBRARIES} ${PULSE_LIBRARIES})
    if(TELIM_ENABLE_TDLIB)
        target_link_libraries(test_completion_b PRIVATE Td::TdJson)
    endif()
    add_test(NAME completion_b COMMAND test_completion_b)

    # Completion C: editor timelines (trim math + FFmpeg trim export),
    # live-stream viewer state, OCR pipeline, app-side demo media.
    # No display needed; the OCR run exercises the real tesseract
    # engine when one is installed and asserts the honest
    # Unavailable path when it is not. Tesseract is an OPTIONAL
    # runtime dependency only — never a build dependency (no
    # find_program failure, no link); see the README (OCR section).
    add_executable(test_completion_c tests/test_completion_c.cpp
                   src/ui/editor.cpp src/ui/editor_timelines.cpp
                   src/ui/live_stream.cpp src/media/ocr.cpp
                   src/media/demo_media.cpp src/media/streaming.cpp
                   src/media/audio.cpp src/media/ffmpeg_util.cpp
                   src/ui/fluid_assets.cpp)
    target_include_directories(test_completion_c PRIVATE src
                               ${FFMPEG_INCLUDE_DIRS} ${PULSE_INCLUDE_DIRS})
    target_compile_options(test_completion_c PRIVATE -Wall -Wextra)
    target_link_libraries(test_completion_c PRIVATE cui::cui
                          ${FFMPEG_LIBRARIES} ${PULSE_LIBRARIES})
    add_test(NAME completion_c COMMAND test_completion_c)

    # Stream tranche: live-stream segment feeding. Segment ordering,
    # gap handling (wait/retry/resync), end-of-stream, stream-list
    # parsing + channel pick, base64 Data decode, viewer labels, and
    # the mock segment source driving the real StreamPlayer through
    # the same fetch loop (fragmented MP4 generated in-test). Pure
    # logic + FFmpeg decode — no display, network, or TDLib needed.
    add_executable(test_live_stream tests/test_live_stream.cpp
                   src/ui/live_stream.cpp src/ui/live_stream_feeder.cpp
                   src/media/streaming.cpp src/media/ffmpeg_util.cpp
                   src/media/demo_media.cpp src/media/audio.cpp)
    target_include_directories(test_live_stream PRIVATE src
                               ${FFMPEG_INCLUDE_DIRS} ${PULSE_INCLUDE_DIRS})
    target_compile_options(test_live_stream PRIVATE -Wall -Wextra)
    target_link_libraries(test_live_stream PRIVATE cui::cui
                          ${FFMPEG_LIBRARIES} ${PULSE_LIBRARIES})
    add_test(NAME live_stream COMMAND test_live_stream)

    # Boxes-A: report-box result parsing + state machine, unpin
    # (per-message pinned state + menu flip), saved GIFs plumbing,
    # per-sticker cells, calendar-jump date math. Pure logic only.
    add_executable(test_boxes_a tests/test_boxes_a.cpp
                   src/ui/completion.cpp src/ui/boxes/peer_list_box.cpp
                   src/ui/inline_bots.cpp src/ui/chat_helpers.cpp
                   src/ui/history.cpp src/ui/dialogs.cpp src/ui/menu.cpp
                   src/data/model.cpp src/data/secret_chat.cpp src/data/profile.cpp
                   src/api/managers.cpp src/apiwrap/api_wrap.cpp
                   src/tdlib_client.cpp src/ui/fluid/widgets.cpp
                   src/ui/fluid/theme.cpp src/ui/kit.cpp src/ui/qr.cpp
                   src/ui/fluid_assets.cpp src/media/ffmpeg_util.cpp)
    target_include_directories(test_boxes_a PRIVATE src
                               ${FFMPEG_INCLUDE_DIRS})
    target_compile_options(test_boxes_a PRIVATE -Wall -Wextra)
    target_link_libraries(test_boxes_a PRIVATE cui::cui
                          ${FFMPEG_LIBRARIES})
    add_test(NAME boxes_a COMMAND test_boxes_a)

    # Fluid Asset Pack v2: embedded-table catalogue, base64/PNG validity
    # of every entry (FFmpeg decode + dimensions), file-type mapping,
    # empty-state strings, brand/tray bytes, wallpaper ids. No display
    # needed — texture creation is verified by headless screenshots.
    add_executable(test_fluid_assets tests/test_fluid_assets.cpp
                   src/ui/fluid_assets.cpp src/media/ffmpeg_util.cpp)
    target_include_directories(test_fluid_assets PRIVATE src
                               ${FFMPEG_INCLUDE_DIRS})
    target_compile_options(test_fluid_assets PRIVATE -Wall -Wextra)
    target_link_libraries(test_fluid_assets PRIVATE cui::cui
                          ${FFMPEG_LIBRARIES})
    add_test(NAME fluid_assets COMMAND test_fluid_assets)

    # Boxes B tranche: ringtones (parse/display-name/sound-id
    # mapping), self-destruction TTL labels + option snapping,
    # username local validation + check-result parsing + mock
    # verdicts, translate request/response parsing + mock table +
    # skip list, URL-auth LoginUrlInfo parsing + state machine.
    # Pure logic — no display needed (render functions are
    # link-checked via cui).
    add_executable(test_boxes_b tests/test_boxes_b.cpp
                   src/ui/boxes_b.cpp
                   src/api/managers.cpp src/apiwrap/api_wrap.cpp
                   src/data/model.cpp src/data/secret_chat.cpp
                   src/data/profile.cpp src/tdlib_client.cpp)
    target_include_directories(test_boxes_b PRIVATE src)
    target_compile_options(test_boxes_b PRIVATE -Wall -Wextra)
    target_link_libraries(test_boxes_b PRIVATE cui::cui)
    if(TELIM_ENABLE_TDLIB)
        target_link_libraries(test_boxes_b PRIVATE Td::TdJson)
    endif()
    add_test(NAME boxes_b COMMAND test_boxes_b)
    # Boxes group C: story-draft/privacy state machines, reactions
    # settings model, gift/creator request building, owner-transfer
    # state machine. Pure logic — no display needed; rendering is
    # verified by headless screenshots.
    add_executable(test_boxes_c tests/test_boxes_c.cpp
                   src/ui/boxes_c.cpp
                   src/data/model.cpp src/data/secret_chat.cpp src/data/profile.cpp
                   src/api/managers.cpp src/apiwrap/api_wrap.cpp
                   src/tdlib_client.cpp)
    target_include_directories(test_boxes_c PRIVATE src)
    target_compile_options(test_boxes_c PRIVATE -Wall -Wextra)
    target_link_libraries(test_boxes_c PRIVATE cui::cui)
    if(TELIM_ENABLE_TDLIB)
        target_link_libraries(test_boxes_c PRIVATE Td::TdJson)
    endif()
    add_test(NAME boxes_c COMMAND test_boxes_c)
endif()
