cmake_minimum_required(VERSION 3.28...3.30)

# Fork build: the provider list is fetched from upstream and it carries
# upstream's curated providers, their ingest endpoints and each provider's
# multitrack-video configuration URL — a remote document then decides where
# this build connects. The repository's own plugins/rtmp-services/data/services.json
# is the authoritative list here, so the download is off by default (see
# plugins/rtmp-services/rtmp-server-additional.c). Re-enable it only against a
# fork-owned services package.
option(ENABLE_SERVICE_UPDATES "Checks for service updates" OFF)

set(
  RTMP_SERVICES_URL
  "https://raw.githubusercontent.com/TheB1gG/obs-studio/HEAD/update/rtmp-services"
  CACHE STRING
  "Default services package URL"
  FORCE
)

# The URL is FORCE'd above, so an old tree can never keep a cached obsproject.com destination -
# the host is the fork's whatever the cache says. What a cache CAN keep is the ON that predates
# this change (AGENTS.md section 3h's lesson about reusing a cache), and that leaves a request to
# a path the fork has not published yet on every start. It is harmless and it is noise, so the
# decision is spoken in the configure log instead of being left to the person reading a session
# log for a 404: re-configure the tree (cmake -B <dir> -DENABLE_SERVICE_UPDATES=OFF) or start
# from an empty cache to make the OFF default true for it.
if(ENABLE_SERVICE_UPDATES)
  message(STATUS "the RTMP provider list will be downloaded from '${RTMP_SERVICES_URL}'")
endif()
mark_as_advanced(RTMP_SERVICES_URL)

if(NOT TARGET OBS::file-updater)
  add_subdirectory("${CMAKE_SOURCE_DIR}/shared/file-updater" "${CMAKE_BINARY_DIR}/shared/file-updater")
endif()

find_package(jansson REQUIRED)

add_library(rtmp-services MODULE)
add_library(OBS::rtmp-services ALIAS rtmp-services)

target_sources(
  rtmp-services
  PRIVATE
    rtmp-common.c
    rtmp-custom.c
    rtmp-format-ver.h
    rtmp-services-main.c
    service-specific/amazon-ivs.c
    service-specific/amazon-ivs.h
    service-specific/dacast.c
    service-specific/dacast.h
    service-specific/nimotv.c
    service-specific/nimotv.h
    service-specific/service-ingest.c
    service-specific/service-ingest.h
    service-specific/showroom.c
    service-specific/showroom.h
    service-specific/twitch.c
    service-specific/twitch.h
)

target_compile_definitions(
  rtmp-services
  PRIVATE SERVICES_URL="${RTMP_SERVICES_URL}" $<$<BOOL:${ENABLE_SERVICE_UPDATES}>:ENABLE_SERVICE_UPDATES>
)

target_link_libraries(rtmp-services PRIVATE OBS::libobs OBS::file-updater jansson::jansson)

# Remove once jansson has been fixed on obs-deps
target_link_options(rtmp-services PRIVATE $<$<PLATFORM_ID:Windows>:/IGNORE:4098>)

if(OS_WINDOWS)
  configure_file(cmake/windows/obs-module.rc.in rtmp-services.rc)
  target_sources(rtmp-services PRIVATE rtmp-services.rc)
endif()

set_target_properties_obs(rtmp-services PROPERTIES FOLDER plugins PREFIX "")
