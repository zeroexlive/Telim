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
