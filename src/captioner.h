// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 tvjay
#pragma once
// Turns a mono 48 kHz audio stream into captions:
//   feed() -> 16 kHz resample -> energy VAD -> speech segments -> whisper-server /inference -> text
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <ctime>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct Caption {
  uint64_t id;
  long long epoch;  // seconds since 1970, when the text arrived
  std::string text;
  int audioMs;  // length of the speech segment
  int procMs;   // time the Whisper server took (request round trip)
  long long startMs, endMs;  // when the speech was heard, wall clock, ms since 1970
};

// SRT helpers (shared by the log writer and the web export).
std::string srtTimestamp(long long ms);        // "HH:MM:SS,mmm"
std::string srtWrap(const std::string& text);  // break long lines into two for readability

class Captioner {
 public:
  struct Status {
    bool enabled, ok, inSpeech;
    std::string error;
    int queue, lastProcMs, lastAudioMs;
    uint64_t dropped, count;
    float noiseDb;
  };

  Captioner(std::string host, int port) : host_(std::move(host)), port_(port) {}
  ~Captioner() { stop(); }

  void start();
  void stop();
  // Called from the capture thread with the selected-channel mix. Cheap, never blocks on the network.
  void feed(const float* mono48k, size_t n);
  void setEnabled(bool on);
  // Append every caption to <dir>/captions-YYYY-MM-DD.log (one file per day, local time). Creates the directory.
  void setLogDir(const std::string& dir);
  // Longest chunk sent to Whisper (3-15 s). Shorter = lower delay, but more mid-sentence cuts.
  void setMaxSegSeconds(double s) { maxSegFrames_ = (int)(std::max(3.0, std::min(15.0, s)) * 50); }
  std::vector<Caption> since(uint64_t id, size_t maxItems = 200);
  Status status();
  std::string url() const {
    std::lock_guard<std::mutex> lk(beMu_);
    return "http://" + host_ + ":" + std::to_string(port_);
  }
  // Point the captioner at a different Whisper server while running (takes effect from the next chunk).
  void setBackend(const std::string& host, int port);
  // "host", "host:port", "http://host:port/" -> host + port (default port 8080). False + err if it can't be used.
  static bool parseBackend(const std::string& text, std::string& host, int& port, std::string& err);
  // Can a TCP connection to host:port be made within ~3 s? (Does not send anything.)
  static bool probeBackend(const std::string& host, int port, std::string& err);

 private:
  void chunkLoop();
  void workLoop();
  void processFrame(const std::vector<int16_t>& frame, float db);
  void finalizeSegment(bool end);
  // tailFrames = 20 ms frames already received after the end of this segment (used to date its end).
  void enqueue(std::vector<int16_t> seg, int tailFrames);
  void logCaption(time_t t, const std::string& text, long long startMs, long long endMs);
  std::string logDir_;
  std::string srtDay_;       // day the open .srt counter belongs to
  int srtIdx_ = 0;           // cues already in today's .srt
  long long srtLastEnd_ = 0; // ms of day: end of the previous cue (keeps cues from overlapping)

  struct Job {
    std::vector<int16_t> pcm;
    long long endMs = 0;
    long long startMs = 0;
  };

  mutable std::mutex beMu_;  // guards host_ / port_ (changed from the web thread, read by the worker)
  std::string host_;
  int port_;
  std::atomic<bool> running_{false}, enabled_{true};
  std::thread chunkThread_, workThread_;

  // capture thread -> chunker
  std::mutex inMu_;
  std::condition_variable inCv_;
  std::vector<float> in_;
  float accSum_ = 0.f;
  int accN_ = 0;

  // chunker state (chunk thread only)
  std::vector<int16_t> seg_;
  std::deque<std::vector<int16_t>> pre_;
  std::deque<float> preDb_;      // dB of each pre-roll frame
  std::deque<float> dbHist_;     // dB of the last 5 s of frames, for the noise-floor estimate
  int histTick_ = 0;
  std::vector<float> segDb_;     // dB of each 20 ms frame in seg_ (to find the quietest point for a forced cut)
  std::atomic<int> maxSegFrames_{350};  // 7 s
  std::string lastText_;         // previous caption, passed to Whisper as context (guarded by capMu_)
  bool inSpeech_ = false;
  int silentRun_ = 0, speechFrames_ = 0;
  std::atomic<float> noiseDb_{-60.f};
  std::atomic<bool> inSpeechPub_{false};

  // chunker -> worker
  std::mutex jobMu_;
  std::condition_variable jobCv_;
  std::deque<Job> jobs_;
  std::atomic<uint64_t> dropped_{0};

  // results
  std::mutex capMu_;
  std::deque<Caption> caps_;
  uint64_t nextId_ = 1;
  bool ok_ = true;
  std::string error_;
  int lastProcMs_ = 0, lastAudioMs_ = 0;
};
