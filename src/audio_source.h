// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 tvjay
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// Interleaved signed 16-bit PCM at 48 kHz, `channels` channels, `frames` sample frames.
// Called from the capture thread: keep it fast and never block.
using AudioCallback = std::function<void(const int16_t* samples, size_t frames, int channels)>;

class AudioSource {
 public:
  virtual ~AudioSource() = default;
  virtual bool start(AudioCallback cb) = 0;  // false on failure (error printed to stderr)
  virtual void stop() = 0;

  // Optional: set before start(). Called when the input signal appears/disappears or the
  // detected video format changes (format may be empty if unknown).
  std::function<void(bool signal, const std::string& format)> onSignal;
};

// Defined in decklink_source.cpp / wav_source.cpp
std::unique_ptr<AudioSource> makeDeckLinkSource(int deviceIndex, int channels);
std::unique_ptr<AudioSource> makeWavSource(const std::string& path);
void listDeckLinkDevices();
std::vector<std::string> deckLinkDeviceNames();
