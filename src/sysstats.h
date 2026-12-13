// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 tvjay
// Whole-machine CPU and GPU load for the meters in the page header. Sampled by a small thread (CPU once a second, GPU four times a second).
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
  // 0-100: the PEAK of the first NVIDIA GPU over the last kGpuPeakSeconds (via the driver's NVML library), so a short
  // burst stays visible on the meter; -1 if there is no NVIDIA GPU
  float gpu() const { return gpu_; }
  static constexpr int kGpuPeakSeconds = 2;

 private:
  void run();
  std::atomic<float> cpu_{-1.f}, gpu_{-1.f};
  std::atomic<bool> stop_{false};
  std::thread th_;
};
