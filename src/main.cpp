// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 tvjay
// sdiscribe_test: verify SDI audio de-embedding. Prints per-channel peak meters once a second and
// optionally writes each channel to a mono 48 kHz WAV so you can listen and find the speech channel.
//
//   sdiscribe_test --list
//   sdiscribe_test [--device 1]   (inputs are numbered from 1) [--channels 16] [--seconds 10] [--out-dir ./wav]
//   sdiscribe_test --wav sample48k.wav [--out-dir ./wav]     (no card needed)
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <vector>

#include "audio_source.h"

static std::atomic<bool> g_stop{false};

struct WavWriter {
  std::ofstream f;
  uint32_t bytes = 0;
  bool open(const std::string& path) {
    f.open(path, std::ios::binary);
    if (!f) return false;
    char hdr[44] = {};
    f.write(hdr, 44);
    return true;
  }
  void write(const int16_t* s, size_t n) {
    f.write(reinterpret_cast<const char*>(s), n * 2);
    bytes += (uint32_t)(n * 2);
  }
  void close() {
    uint32_t riff = 36 + bytes, fmtSize = 16, rate = 48000, byteRate = 96000, dsize = bytes;
    uint16_t pcm = 1, ch = 1, align = 2, bits = 16;
    f.seekp(0);
    f.write("RIFF", 4); f.write((char*)&riff, 4); f.write("WAVEfmt ", 8);
    f.write((char*)&fmtSize, 4); f.write((char*)&pcm, 2); f.write((char*)&ch, 2);
    f.write((char*)&rate, 4); f.write((char*)&byteRate, 4); f.write((char*)&align, 2); f.write((char*)&bits, 2);
    f.write("data", 4); f.write((char*)&dsize, 4);
    f.close();
  }
};

int main(int argc, char** argv) {
  int device = 0, channels = 16, seconds = 0;
  std::string wav, outDir;
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    auto next = [&] { return i + 1 < argc ? argv[++i] : (fprintf(stderr, "missing value for %s\n", a.c_str()), exit(2), nullptr); };
    if (a == "--list") { listDeckLinkDevices(); return 0; }
    else if (a == "--device") device = std::max(1, atoi(next())) - 1;  // inputs are numbered from 1
    else if (a == "--channels") channels = atoi(next());
    else if (a == "--seconds") seconds = atoi(next());
    else if (a == "--wav") wav = next();
    else if (a == "--out-dir") outDir = next();
    else { fprintf(stderr, "unknown option %s\n", a.c_str()); return 2; }
  }
  signal(SIGINT, [](int) { g_stop = true; });

  std::mutex mu;
  std::vector<float> peak;               // per channel, since last print
  std::vector<WavWriter> writers;        // per channel, if --out-dir
  int nch = 0;
  uint64_t totalFrames = 0;

  auto src = wav.empty() ? makeDeckLinkSource(device, channels) : makeWavSource(wav);
  bool ok = src->start([&](const int16_t* s, size_t frames, int ch) {
    std::lock_guard<std::mutex> lk(mu);
    if (nch == 0) {
      nch = ch;
      peak.assign(ch, 0.f);
      if (!outDir.empty()) {
        mkdir(outDir.c_str(), 0755);
        writers.resize(ch);
        for (int c = 0; c < ch; ++c) {
          if (!writers[c].open(outDir + "/ch" + std::to_string(c + 1) + ".wav"))
            fprintf(stderr, "cannot write to %s\n", outDir.c_str());
        }
      }
      fprintf(stderr, "receiving %d audio channels @ 48 kHz\n", ch);
    }
    std::vector<int16_t> mono(frames);
    for (int c = 0; c < nch; ++c) {
      float pk = 0.f;
      for (size_t i = 0; i < frames; ++i) {
        int16_t v = s[i * nch + c];
        mono[i] = v;
        pk = std::max(pk, std::fabs(v / 32768.f));
      }
      peak[c] = std::max(peak[c], pk);
      if (!writers.empty() && writers[c].f) writers[c].write(mono.data(), frames);
    }
    totalFrames += frames;
  });
  if (!ok) return 1;

  auto t0 = std::chrono::steady_clock::now();
  while (!g_stop) {
    std::this_thread::sleep_for(std::chrono::seconds(1));
    std::lock_guard<std::mutex> lk(mu);
    if (nch == 0) { fprintf(stderr, "waiting for audio...\n"); }
    else {
      printf("t=%3.0fs ", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
      for (int c = 0; c < nch; ++c) {
        float db = peak[c] > 1e-6f ? 20.f * std::log10(peak[c]) : -99.f;
        printf("%s%3.0f", c ? " " : "", db);
        peak[c] = 0.f;
      }
      printf("  dBFS (ch1..ch%d)\n", nch);
      fflush(stdout);
    }
    if (seconds && std::chrono::steady_clock::now() - t0 >= std::chrono::seconds(seconds)) break;
  }
  src->stop();
  for (auto& w : writers) if (w.f) w.close();
  fprintf(stderr, "captured %.1f s of audio\n", totalFrames / 48000.0);
  return 0;
}
