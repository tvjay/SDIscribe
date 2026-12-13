#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 tvjay
# Build without cmake: ./build.sh   (override SDK location with DECKLINK_SDK_DIR=/path/to/sdk, version with VERSION=0.1.2)
set -euo pipefail
SDK="${DECKLINK_SDK_DIR:-$HOME/LinuxSDK}/include"
cd "$(dirname "$0")"
mkdir -p build
COMMON=(-std=c++17 -O2 -Wall -Isrc -I"$SDK" src/decklink_source.cpp src/wav_source.cpp "$SDK/DeckLinkAPIDispatch.cpp" -lpthread -ldl)
g++ src/main.cpp "${COMMON[@]}" -o build/sdiscribe_test
g++ -DSDISCRIBE_VERSION="\"${VERSION:-dev}\"" src/web_main.cpp src/http_server.cpp src/captioner.cpp src/sysstats.cpp "${COMMON[@]}" -o build/sdiscribe
echo "built: build/sdiscribe_test build/sdiscribe"
