// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 tvjay
#include "sysstats.h"

#include <dlfcn.h>

#include <chrono>
#include <cstdio>

namespace {

// CPU: /proc/stat first line = "cpu user nice system idle iowait irq softirq steal ..." in clock ticks, all cores summed.
bool readCpuTicks(unsigned long long& busy, unsigned long long& total) {
  FILE* f = fopen("/proc/stat", "r");
  if (!f) return false;
  unsigned long long v[8] = {0};
  const int n = fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]);
  fclose(f);
  if (n < 4) return false;
  total = 0;
  for (int i = 0; i < 8; ++i) total += v[i];
  busy = total - v[3] - v[4];  // not idle, not waiting on I/O
  return true;
}

// GPU: NVIDIA's NVML library ships with the driver; load it if it is there (no build-time dependency, no nvidia-smi needed).
struct NvmlUtilization { unsigned int gpu, memory; };
struct Nvml {
  void* lib = nullptr;
  void* dev = nullptr;
  int (*getUtil)(void*, NvmlUtilization*) = nullptr;

  Nvml() {
    lib = dlopen("libnvidia-ml.so.1", RTLD_LAZY);
    if (!lib) return;
    auto init = (int (*)())dlsym(lib, "nvmlInit_v2");
    auto byIndex = (int (*)(unsigned int, void**))dlsym(lib, "nvmlDeviceGetHandleByIndex_v2");
    getUtil = (int (*)(void*, NvmlUtilization*))dlsym(lib, "nvmlDeviceGetUtilizationRates");
    if (!init || !byIndex || !getUtil || init() != 0 || byIndex(0, &dev) != 0) { getUtil = nullptr; dev = nullptr; }
  }
  ~Nvml() { if (lib) dlclose(lib); }
  bool ok() const { return getUtil && dev; }
  float percent() const {
    NvmlUtilization u{};
    return getUtil(dev, &u) == 0 ? (float)u.gpu : -1.f;
  }
};

}  // namespace

SysStats::SysStats() : th_([this] { run(); }) {}

SysStats::~SysStats() {
  stop_ = true;
  if (th_.joinable()) th_.join();
}

void SysStats::run() {
  Nvml nvml;
  unsigned long long busy0 = 0, total0 = 0;
  bool have0 = readCpuTicks(busy0, total0);
  while (!stop_) {
    for (int i = 0; i < 10 && !stop_; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    unsigned long long busy = 0, total = 0;
    if (have0 && readCpuTicks(busy, total) && total > total0) {
      cpu_ = 100.f * (float)(busy - busy0) / (float)(total - total0);
      busy0 = busy;
      total0 = total;
    } else {
      have0 = readCpuTicks(busy0, total0);
    }
    gpu_ = nvml.ok() ? nvml.percent() : -1.f;
  }
}
