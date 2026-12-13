# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 tvjay
cmake_minimum_required(VERSION 3.16)
project(sdiscribe CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# Point this at the unzipped Blackmagic DeckLink SDK (default: $ENV{HOME}/LinuxSDK).
# DeckLinkAPI.h and DeckLinkAPIDispatch.cpp are found anywhere underneath it.
set(DECKLINK_SDK_DIR "$ENV{HOME}/LinuxSDK" CACHE PATH "DeckLink SDK root")

file(GLOB_RECURSE _dl_header "${DECKLINK_SDK_DIR}/*/DeckLinkAPI.h")
file(GLOB_RECURSE _dl_dispatch "${DECKLINK_SDK_DIR}/*/DeckLinkAPIDispatch.cpp")
list(LENGTH _dl_header _n_hdr)
if(_n_hdr EQUAL 0 OR NOT _dl_dispatch)
  message(FATAL_ERROR "DeckLinkAPI.h / DeckLinkAPIDispatch.cpp not found under ${DECKLINK_SDK_DIR}. "
                      "Pass -DDECKLINK_SDK_DIR=<path to unzipped SDK>.")
endif()
list(GET _dl_header 0 _dl_header0)
list(GET _dl_dispatch 0 _dl_dispatch0)
get_filename_component(DECKLINK_INCLUDE_DIR "${_dl_header0}" DIRECTORY)
message(STATUS "DeckLink include dir: ${DECKLINK_INCLUDE_DIR}")

add_executable(sdiscribe_test
  src/main.cpp
  src/decklink_source.cpp
  src/wav_source.cpp
  ${_dl_dispatch0})
target_include_directories(sdiscribe_test PRIVATE src ${DECKLINK_INCLUDE_DIR})
target_link_libraries(sdiscribe_test PRIVATE pthread dl)

add_executable(sdiscribe
  src/web_main.cpp
  src/http_server.cpp
  src/captioner.cpp
  src/sysstats.cpp
  src/decklink_source.cpp
  src/wav_source.cpp
  ${_dl_dispatch0})
target_include_directories(sdiscribe PRIVATE src ${DECKLINK_INCLUDE_DIR})
target_link_libraries(sdiscribe PRIVATE pthread dl)
