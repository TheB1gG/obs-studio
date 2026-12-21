cmake_minimum_required(VERSION 3.28...3.30)

if(NOT TARGET OBS::obfuscate)
  add_subdirectory("${CMAKE_SOURCE_DIR}/libobs" "${CMAKE_BINARY_DIR}/libobs")
endif()

if(NOT TARGET OBS::inject-library)
  add_subdirectory("${CMAKE_SOURCE_DIR}/shared/obs-inject-library" "${CMAKE_BINARY_DIR}/shared/obs-inject-library")
endif()

# Fork build: game capture downloads its GPU/driver compatibility package from upstream at
# startup, and the warnings that package feeds link back to upstream's knowledge base. The
# bundled plugins/win-capture/data/compatibility.json carries the same data in the repository,
# so the download is off by default; the URL is the fork's own path for a packager who hosts a
# newer package than the one committed here.
option(ENABLE_COMPAT_UPDATES "Checks for capture compatibility data updates" OFF)

set(COMPAT_URL "https://raw.githubusercontent.com/TheB1gG/obs-studio/HEAD/update/win-capture" CACHE STRING "Default services package URL")

# The default above is not enough on its own, and this is not theory: a tree configured before
# this retarget carries ENABLE_COMPAT_UPDATES=ON and COMPAT_URL=https://obsproject.com/... in its
# cache, and a cache entry outranks the default (AGENTS.md section 3h's empty-cache rule, one
# layer down into an egress decision). Measured 2026-12-21 on such a tree - the source said OFF,
# the plugin was still built with the fetch compiled in and dialling the old host. So the rule is
# stated where it can be enforced: the package is fetched only from a host this fork owns, and a
# cached value that names anything else - upstream included - turns the fetch off, and says so in
# the configure log rather than quietly keeping a request alive.
if(ENABLE_COMPAT_UPDATES AND NOT COMPAT_URL MATCHES "^https://raw\\.githubusercontent\\.com/TheB1gG/")
  message(STATUS "COMPAT_URL '${COMPAT_URL}' is not a fork-owned package path - disabling the compatibility-data download")
  set(ENABLE_COMPAT_UPDATES OFF CACHE BOOL "Checks for capture compatibility data updates" FORCE)
endif()
mark_as_advanced(COMPAT_URL)

if(NOT TARGET OBS::ipc-util)
  add_subdirectory("${CMAKE_SOURCE_DIR}/shared/ipc-util" "${CMAKE_BINARY_DIR}/shared/ipc-util")
endif()

if(NOT TARGET OBS::file-updater)
  add_subdirectory("${CMAKE_SOURCE_DIR}/shared/file-updater" "${CMAKE_BINARY_DIR}/shared/file-updater")
endif()

find_package(jansson REQUIRED)

add_library(win-capture MODULE)
add_library(OBS::capture ALIAS win-capture)

target_sources(
  win-capture
  PRIVATE
    app-helpers.c
    app-helpers.h
    audio-helpers.c
    audio-helpers.h
    compat-format-ver.h
    compat-helpers.c
    compat-helpers.h
    cursor-capture.c
    cursor-capture.h
    dc-capture.c
    dc-capture.h
    duplicator-monitor-capture.c
    game-capture-file-init.c
    game-capture.c
    load-graphics-offsets.c
    monitor-capture.c
    nt-stuff.c
    nt-stuff.h
    plugin-main.c
    window-capture.c
)

target_compile_definitions(
  win-capture
  PRIVATE
    COMPAT_URL="${COMPAT_URL}"
    "$<$<BOOL:${ENABLE_COMPAT_UPDATES}>:ENABLE_COMPAT_UPDATES>"
    OBS_VERSION="${OBS_VERSION_CANONICAL}"
)

target_link_libraries(
  win-capture
  PRIVATE
    OBS::file-updater
    OBS::hook-config
    OBS::inject-library
    OBS::ipc-util
    OBS::libobs
    OBS::obfuscate
    OBS::w32-pthreads
    OBS::winrt-headers
    jansson::jansson
)

# Remove once jansson has been fixed on obs-deps
target_link_options(win-capture PRIVATE /IGNORE:4098)

set_target_properties_obs(win-capture PROPERTIES FOLDER plugins/win-capture PREFIX "")

add_subdirectory(graphics-hook)
add_subdirectory(get-graphics-offsets)
add_subdirectory(inject-helper)
