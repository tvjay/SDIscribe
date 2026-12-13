#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 tvjay
# Build whisper.cpp + download an English model + install whisper-server as a systemd service.
# Usage:
#   sudo ./install-whisper.sh gpu            # NVIDIA GPU host (CUDA), model ggml-large-v3-turbo
#   sudo ./install-whisper.sh cpu            # CPU-only VM, model ggml-small.en (q5_1)
#   sudo MODEL=base.en ./install-whisper.sh cpu   # override model
# Tested target: Debian 13 / Ubuntu 22.04+. For GPU, install the NVIDIA driver + CUDA toolkit first
# (check with: nvidia-smi && nvcc --version).
set -euo pipefail

MODE="${1:-}"
[[ "$MODE" == "gpu" || "$MODE" == "cpu" ]] || { echo "usage: $0 gpu|cpu"; exit 1; }
[[ $EUID -eq 0 ]] || { echo "run as root (sudo)"; exit 1; }

PREFIX=/opt/whisper.cpp
PORT="${PORT:-8080}"
HOST="${HOST:-0.0.0.0}"          # use HOST=127.0.0.1 when only a program on this machine talks to it
# GPU build knobs (optional):
#   CUDA_ARCH=50       compute capability without the dot (5.0 = Maxwell, e.g. Quadro K2200); default: auto-detect
#   CUDA_HOST_CC=g++-13  host compiler for nvcc (CUDA 12.4 rejects gcc 14)
THREADS="${THREADS:-$(nproc)}"
if [[ "$MODE" == "gpu" ]]; then MODEL="${MODEL:-large-v3-turbo}"; else MODEL="${MODEL:-small.en-q5_1}"; fi

apt-get update
apt-get install -y build-essential cmake git curl ffmpeg pkg-config libcurl4-openssl-dev

if [[ ! -d "$PREFIX" ]]; then git clone https://github.com/ggml-org/whisper.cpp "$PREFIX"; else git -C "$PREFIX" pull --ff-only; fi

CMAKE_ARGS=(-DCMAKE_BUILD_TYPE=Release -DWHISPER_BUILD_SERVER=ON)
if [[ "$MODE" == "gpu" ]]; then
  command -v nvcc >/dev/null || { echo "nvcc not found: install the CUDA toolkit first"; exit 1; }
  CMAKE_ARGS+=(-DGGML_CUDA=1)
  [[ -n "${CUDA_ARCH:-}" ]] && CMAKE_ARGS+=(-DCMAKE_CUDA_ARCHITECTURES="$CUDA_ARCH")
  [[ -n "${CUDA_HOST_CC:-}" ]] && CMAKE_ARGS+=(-DCMAKE_CUDA_HOST_COMPILER="$(command -v "$CUDA_HOST_CC")")
else
  CMAKE_ARGS+=(-DGGML_NATIVE=ON)   # uses AVX2/AVX512 etc. of THIS VM's CPU; make sure the hypervisor exposes them (CPU type "host")
fi
cmake -S "$PREFIX" -B "$PREFIX/build" "${CMAKE_ARGS[@]}"
cmake --build "$PREFIX/build" -j"$(nproc)" --config Release

# Model download (script ships with whisper.cpp)
bash "$PREFIX/models/download-ggml-model.sh" "$MODEL"
MODEL_PATH="$PREFIX/models/ggml-$MODEL.bin"
[[ -f "$MODEL_PATH" ]] || { echo "model not found at $MODEL_PATH"; exit 1; }

id whisper &>/dev/null || useradd --system --home "$PREFIX" --shell /usr/sbin/nologin whisper
chown -R whisper:whisper "$PREFIX/models"

cat >/etc/systemd/system/whisper-server.service <<EOF
[Unit]
Description=whisper.cpp HTTP server
After=network-online.target
Wants=network-online.target

[Service]
User=whisper
# --convert shells out to ffmpeg and writes temp files into the working directory.
# systemd's default is "/", which the whisper user can't write to -> "FFmpeg conversion failed".
WorkingDirectory=/var/lib/whisper
StateDirectory=whisper
ExecStart=$PREFIX/build/bin/whisper-server -m $MODEL_PATH --host $HOST --port $PORT -t $THREADS -l en --convert
Restart=always
RestartSec=2

[Install]
WantedBy=multi-user.target
EOF

systemctl daemon-reload
systemctl enable whisper-server
systemctl restart whisper-server   # restart (not just --now) so re-runs pick up the new unit/model
echo "whisper-server running on port $PORT with model $MODEL ($MODE). Run ./smoke-test.sh <host>:$PORT"
