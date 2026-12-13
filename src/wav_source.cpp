// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 tvjay
// Test source: plays a 48 kHz 16-bit PCM WAV file through the same callback as the card,
// at real-time speed, so the pipeline can be developed without SDI hardware.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <thread>
#include <vector>

#include "audio_source.h"

namespace {

class WavSource : public AudioSource {
 public:
  explicit WavSource(std::string path) : path_(std::move(path)) {}
  ~WavSource() override { stop(); }

  bool start(AudioCallback cb) override {
    std::ifstream f(path_, std::ios::binary);
    if (!f) {
      fprintf(stderr, "cannot open %s\n", path_.c_str());
      return false;
    }
    char riff[12];
    f.read(riff, 12);
    if (memcmp(riff, "RIFF", 4) != 0 || memcmp(riff + 8, "WAVE", 4) != 0) {
      fprintf(stderr, "not a WAV file\n");
      return false;
    }
    uint16_t fmt = 0, bits = 0;
    uint32_t rate = 0;
    while (f) {
      char id[4];
      uint32_t size = 0;
      f.read(id, 4);
      f.read(reinterpret_cast<char*>(&size), 4);
      if (!f) break;
      if (memcmp(id, "fmt ", 4) == 0) {
        std::vector<char> b(size);
        f.read(b.data(), size);
        memcpy(&fmt, b.data(), 2);
        memcpy(&channels_, b.data() + 2, 2);
        memcpy(&rate, b.data() + 4, 4);
        memcpy(&bits, b.data() + 14, 2);
        // WAVE_FORMAT_EXTENSIBLE (used for >2 channels): the real format code is the first
        // two bytes of the sub-format GUID at offset 24.
        if (fmt == 0xFFFE && size >= 40) memcpy(&fmt, b.data() + 24, 2);
      } else if (memcmp(id, "data", 4) == 0) {
        data_.resize(size / 2);
        f.read(reinterpret_cast<char*>(data_.data()), size);
        break;
      } else {
        f.seekg(size + (size & 1), std::ios::cur);
      }
    }
    if (fmt != 1 || bits != 16 || rate != 48000 || channels_ < 1 || data_.empty()) {
      fprintf(stderr, "WAV must be 48 kHz 16-bit PCM (convert: ffmpeg -i in.wav -ar 48000 -c:a pcm_s16le out.wav)\n");
      return false;
    }
    running_ = true;
    thread_ = std::thread([this, cb = std::move(cb)] {
      const size_t chunk = 480;  // 10 ms
      size_t frames = data_.size() / channels_;
      auto t0 = std::chrono::steady_clock::now();
      for (size_t pos = 0; pos < frames && running_; pos += chunk) {
        size_t n = std::min(chunk, frames - pos);
        cb(data_.data() + pos * channels_, n, channels_);
        std::this_thread::sleep_until(t0 + std::chrono::microseconds((pos + n) * 1000000ULL / 48000));
      }
      done_ = true;
    });
    return true;
  }

  void stop() override {
    running_ = false;
    if (thread_.joinable()) thread_.join();
  }

 private:
  std::string path_;
  uint16_t channels_ = 0;
  std::vector<int16_t> data_;
  std::thread thread_;
  std::atomic<bool> running_{false};
  std::atomic<bool> done_{false};
};

}  // namespace

std::unique_ptr<AudioSource> makeWavSource(const std::string& path) { return std::make_unique<WavSource>(path); }
