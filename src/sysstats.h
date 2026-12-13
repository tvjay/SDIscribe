// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 tvjay
// Whole-machine CPU and GPU load for the meters in the page header. Sampled once a second by a small thread.
#pragma once
#include <atomic>
#include <thread>

class SysStats {
 public:
  SysStats();
  ~SysStats();
  SysStats(const SysStats&) = delete;
  SysStats& operator=(const SysStats&) = delete;

  float cpu() const { return cpu_; }  // 0-100 over the last second (all cores together); -1 until the first sample
  float gpu() const { return gpu_; }  // 0-100 (first NVIDIA GPU, via the driver's NVML library); -1 if there is none

 private:
  void run();
  std::atomic<float> cpu_{-1.f}, gpu_{-1.f};
  std::atomic<bool> stop_{false};
  std::thread th_;
};
