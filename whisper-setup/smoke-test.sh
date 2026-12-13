#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 tvjay
# Usage: ./smoke-test.sh <host:port> [file.wav]
# Sends a WAV to whisper-server and prints the transcript and the real-time factor.
# RTF must be well under 1.0 (e.g. < 0.5) for live use; if not, use a smaller/quantized model.
set -euo pipefail
HOSTPORT="${1:?usage: $0 host:port [file.wav]}"
WAV="${2:-}"
if [[ -z "$WAV" ]]; then
  WAV=/tmp/jfk.wav
  [[ -f "$WAV" ]] || curl -sL -o "$WAV" https://raw.githubusercontent.com/ggml-org/whisper.cpp/master/samples/jfk.wav
fi
DUR=$(ffprobe -v error -show_entries format=duration -of csv=p=0 "$WAV")
START=$(date +%s.%N)
curl -sf "http://$HOSTPORT/inference" \
  -F file=@"$WAV" -F temperature=0.0 -F response_format=json -F language=en
END=$(date +%s.%N)
echo
awk -v s="$START" -v e="$END" -v d="$DUR" 'BEGIN{printf "audio %.1fs, took %.2fs, RTF %.2f\n", d, e-s, (e-s)/d}'
