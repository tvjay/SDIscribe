// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 tvjay
// sdiscribe: live captions from SDI audio. Web GUI with channel meters, channel selection and input switching;
// the selected audio is sent to a Whisper server and the captions are shown, saved and exportable (.txt, .srt).
//
//   sdiscribe [--port 8300] [--device 2]   (inputs are numbered from 1: see sdiscribe_test --list) [--wav test48k.wav]
//                [--backend http://host:8080]   where Whisper runs (any machine; can also be changed on the web page)
//                [--settings FILE]              where the address set on the web page is kept (default sdiscribe.conf)
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <ctime>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef SDISCRIBE_VERSION
#define SDISCRIBE_VERSION "dev"  // set at build time: VERSION=0.1.2 ./build.sh
#endif

#include "audio_source.h"
#include "captioner.h"
#include "http_server.h"
#include "sysstats.h"
#include "web_ui.h"

namespace {

std::atomic<bool> g_stop{false};

float toDb(float v) { return v > 1e-5f ? 20.f * std::log10(v) : -99.f; }

std::string jsonEscape(const std::string& s) {
  std::string o;
  for (char c : s) {
    if (c == '"' || c == '\\') { o += '\\'; o += c; }
    else if ((unsigned char)c < 0x20) o += ' ';
    else o += c;
  }
  return o;
}

// Settings file: one "key=value" per line. Only keys this program writes are kept.
std::string readSetting(const std::string& path, const std::string& key) {
  std::ifstream f(path);
  std::string line;
  while (std::getline(f, line)) {
    if (line.compare(0, key.size() + 1, key + "=") == 0) {
      std::string v = line.substr(key.size() + 1);
      while (!v.empty() && (v.back() == '\r' || v.back() == ' ')) v.pop_back();
      return v;
    }
  }
  return "";
}

bool writeSetting(const std::string& path, const std::string& key, const std::string& value) {
  std::vector<std::string> lines;
  {
    std::ifstream f(path);
    std::string line;
    while (std::getline(f, line))
      if (line.compare(0, key.size() + 1, key + "=") != 0 && !line.empty()) lines.push_back(line);
  }
  lines.push_back(key + "=" + value);
  const std::string tmp = path + ".tmp";
  {
    std::ofstream o(tmp, std::ios::trunc);
    for (const auto& l : lines) o << l << "\n";
    if (!o.good()) return false;
  }
  return std::rename(tmp.c_str(), path.c_str()) == 0;  // replace in one step so a crash cannot leave half a file
}

struct App {
  std::mutex mu;  // guards src/device/error/wavPath (start/stop of the capture source)
  std::unique_ptr<AudioSource> src;
  int device = -1;
  std::string error, wavPath, backend;
  std::vector<std::string> devices;
  std::unique_ptr<Captioner> cap;  // declared after src so it is destroyed first
  std::vector<float> mix_;         // selected-channel mix for the current packet (audio thread only)

  std::atomic<int> reqChannels{16};  // embedded audio channels to capture: 2, 8 or 16
  std::atomic<int> nch{0};
  std::atomic<uint32_t> mask{0x3};  // default: channels 1+2
  std::atomic<bool> signal{false};
  std::mutex fmtMu;
  std::string format;
  std::atomic<float> level[16];
  std::atomic<float> selLevel{0.f};
  SysStats sys;  // CPU and GPU load for the header meters
  std::atomic<float> gainDb{0.f}, gainLin{1.f};  // boost applied to the selected mix before the meter and Whisper
  std::atomic<int64_t> lastAudioMs{0};  // steady-clock ms of the last audio packet (0 = none yet)

  static int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  }

  App() { for (auto& l : level) l = 0.f; }

  void onAudio(const int16_t* s, size_t frames, int ch) {
    if (ch > 16) ch = 16;  // meters/mask support up to 16 channels (stride below uses the real count)
    nch = ch;
    lastAudioMs = nowMs();
    const uint32_t m = mask;
    const float g = gainLin;
    int selCount = 0;
    for (int c = 0; c < ch; ++c) if (m & (1u << c)) ++selCount;
    float pk[16] = {0}, selPk = 0.f;
    const int stride = ch;
    mix_.resize(frames);
    for (size_t i = 0; i < frames; ++i) {
      float sum = 0.f;
      for (int c = 0; c < ch; ++c) {
        float v = s[i * stride + c] / 32768.f;
        pk[c] = std::max(pk[c], std::fabs(v));
        if (m & (1u << c)) sum += v;
      }
      mix_[i] = selCount ? std::max(-1.f, std::min(1.f, sum / selCount * g)) : 0.f;
      if (selCount) selPk = std::max(selPk, std::fabs(mix_[i]));
    }
    if (selCount && cap) cap->feed(mix_.data(), frames);  // goes to VAD -> Whisper
    for (int c = 0; c < ch; ++c) level[c] = std::max(pk[c], level[c] * 0.85f);  // fast attack, smooth decay
    selLevel = selCount ? std::max(selPk, selLevel * 0.85f) : 0.f;
  }

  // Returns "" on success, else an error message. Caller must not hold mu.
  std::string switchDevice(int idx) {
    std::lock_guard<std::mutex> lk(mu);
    if (src) { src->stop(); src.reset(); }
    nch = 0; signal = false; lastAudioMs = 0;
    for (auto& l : level) l = 0.f;
    selLevel = 0.f;
    { std::lock_guard<std::mutex> f(fmtMu); format.clear(); }
    device = idx;
    error.clear();

    src = wavPath.empty() ? makeDeckLinkSource(idx, reqChannels) : makeWavSource(wavPath);
    src->onSignal = [this](bool sig, const std::string& fmt) {
      signal = sig;
      if (!fmt.empty()) { std::lock_guard<std::mutex> f(fmtMu); format = fmt; }
    };
    if (!wavPath.empty()) signal = true;
    bool ok = src->start([this](const int16_t* s, size_t n, int ch) { onAudio(s, n, ch); });
    if (!ok) {
      src.reset();
      error = wavPath.empty()
                  ? "Could not open input " + std::to_string(idx + 1) + " (in use by another application, or not an input)"
                  : "Could not open the test WAV file";
    }
    return error;
  }

  std::string stateJson(bool withDevices) {
    std::string fmt;
    { std::lock_guard<std::mutex> f(fmtMu); fmt = format; }
    std::string err;
    int dev;
    { std::lock_guard<std::mutex> lk(mu); err = error; dev = device; }
    std::string j = "{\"device\":" + std::to_string(dev) + ",\"nch\":" + std::to_string(nch.load()) +
                    ",\"signal\":" + (signal ? "true" : "false") + ",\"mask\":" + std::to_string(mask.load()) +
                    ",\"format\":\"" + jsonEscape(fmt) + "\",\"error\":\"" + jsonEscape(err) +
                    "\",\"backend\":\"" + jsonEscape(cap ? cap->url() : backend) + "\",\"levels\":[";
    // No audio packets for 0.5 s (source stopped, card stalled): show silence instead of frozen levels.
    const int64_t last = lastAudioMs;
    const bool stale = last == 0 || nowMs() - last > 500;
    char b[128];
    for (int c = 0; c < 16; ++c) {
      snprintf(b, sizeof b, "%s%.1f", c ? "," : "", stale ? -99.f : toDb(level[c]));
      j += b;
    }
    snprintf(b, sizeof b, "],\"sel\":%.1f,\"gain\":%.0f,\"channels\":%d,\"cpu\":%.0f,\"gpu\":%.0f", stale ? -99.f : toDb(selLevel),
             gainDb.load(), reqChannels.load(), sys.cpu(), sys.gpu());
    j += b;
    if (cap) {
      Captioner::Status w = cap->status();
      char wb[320];
      snprintf(wb, sizeof wb,
               ",\"whisper\":{\"on\":%s,\"ok\":%s,\"queue\":%d,\"proc\":%d,\"audio\":%d,\"dropped\":%llu,\"speech\":%s,\"noise\":%.0f,\"error\":\"",
               w.enabled ? "true" : "false", w.ok ? "true" : "false", w.queue, w.lastProcMs, w.lastAudioMs,
               (unsigned long long)w.dropped, w.inSpeech ? "true" : "false", w.noiseDb);
      j += wb + jsonEscape(w.error) + "\"}";
    }
    if (withDevices) {
      j += ",\"devices\":[";
      for (size_t i = 0; i < devices.size(); ++i) j += (i ? ",\"" : "\"") + jsonEscape(devices[i]) + "\"";
      j += "]";
    }
    return j + "}";
  }
};

HttpResponse json(const std::string& body, int status = 200) {
  HttpResponse r;
  r.status = status;
  r.contentType = "application/json";
  r.body = body;
  return r;
}

}  // namespace

int main(int argc, char** argv) {
  int port = 8300, device = 1;
  double maxSeg = 7.0;  // seconds: longest chunk sent to Whisper
  std::string logDir;   // if set, every caption is appended to <logDir>/captions-YYYY-MM-DD.log
  std::string settingsPath = "sdiscribe.conf";  // settings changed from the web page (the Whisper address) are kept here
  App app;
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    auto next = [&]() -> const char* {
      if (i + 1 >= argc) { fprintf(stderr, "missing value for %s\n", a.c_str()); exit(2); }
      return argv[++i];
    };
    if (a == "--port") port = atoi(next());
    else if (a == "--device") device = std::max(1, atoi(next())) - 1;  // inputs are numbered from 1
    else if (a == "--wav") app.wavPath = next();
    else if (a == "--backend") app.backend = next();
    else if (a == "--max-seg") maxSeg = atof(next());
    else if (a == "--log-dir") logDir = next();
    else if (a == "--settings") settingsPath = next();
    else if (a == "--channels") {
      int n = atoi(next());
      if (n != 2 && n != 8 && n != 16) { fprintf(stderr, "--channels must be 2, 8 or 16\n"); return 2; }
      app.reqChannels = n;
    }
    else if (a == "--gain") {
      float db = std::max(0.f, std::min(60.f, (float)atof(next())));
      app.gainDb = db;
      app.gainLin = std::pow(10.f, db / 20.f);
    }
    else if (a == "--version") { printf("sdiscribe %s\n", SDISCRIBE_VERSION); return 0; }
    else if (a == "--help" || a == "-h") {
      printf("sdiscribe %s: live captions from SDI audio\n"
             "usage: sdiscribe [--port 8300] [--device 1] [--channels 2|8|16] [--gain dB] [--max-seg S]\n"
             "                 [--backend http://host:8080] [--log-dir DIR] [--settings FILE] [--wav FILE]\n"
             "Then open http://<this machine>:8300/ in a browser. See /usr/share/doc/sdiscribe/README.md\n",
             SDISCRIBE_VERSION);
      return 0;
    }
    else { fprintf(stderr, "unknown option %s (try --help)\n", a.c_str()); return 2; }
  }
  signal(SIGINT, [](int) { g_stop = true; });
  signal(SIGTERM, [](int) { g_stop = true; });

  app.devices = app.wavPath.empty() ? deckLinkDeviceNames() : std::vector<std::string>{"WAV test file"};
  if (app.wavPath.empty() && app.devices.empty()) fprintf(stderr, "warning: no DeckLink devices found\n");
  if (!app.wavPath.empty()) device = 0;

  // Whisper backend: where whisper-server runs, which may be another machine. Order of precedence:
  //   1. the address saved from the web page (settings file),  2. --backend,  3. http://127.0.0.1:8080
  {
    std::string saved = readSetting(settingsPath, "backend");
    std::string host, perr;
    int bport = 0;
    if (!saved.empty() && Captioner::parseBackend(saved, host, bport, perr)) {
      fprintf(stderr, "Whisper address %s (saved in %s)\n", saved.c_str(), settingsPath.c_str());
    } else if (!app.backend.empty() && Captioner::parseBackend(app.backend, host, bport, perr)) {
    } else {
      if (!app.backend.empty()) fprintf(stderr, "bad --backend \"%s\": %s\n", app.backend.c_str(), perr.c_str());
      host = "127.0.0.1";
      bport = 8080;
    }
    app.cap = std::make_unique<Captioner>(host, bport);
    app.cap->setMaxSegSeconds(maxSeg);
    if (!logDir.empty()) {
      app.cap->setLogDir(logDir);
      fprintf(stderr, "saving captions to %s/captions-YYYY-MM-DD.log\n", logDir.c_str());
    }
    app.cap->start();
  }

  std::string err = app.switchDevice(device);
  if (!err.empty()) fprintf(stderr, "input %d: %s\n", device + 1, err.c_str());

  HttpServer http;
  http.route("/", [](const HttpRequest&) {
    HttpResponse r;
    r.contentType = "text/html; charset=utf-8";
    r.body = kIndexHtml;
    return r;
  });
  http.route("/api/state", [&](const HttpRequest&) { return json(app.stateJson(true)); });
  http.route("/api/select", [&](const HttpRequest& r) {
    auto it = r.query.find("mask");
    if (r.method != "POST" || it == r.query.end()) return json("{\"ok\":false}", 400);
    app.mask = (uint32_t)(strtoul(it->second.c_str(), nullptr, 10) & 0xFFFF);
    return json("{\"ok\":true}");
  });
  http.route("/api/device", [&](const HttpRequest& r) {
    auto it = r.query.find("index");
    int idx = it == r.query.end() ? -1 : atoi(it->second.c_str());
    if (r.method != "POST" || idx < 0 || idx >= (int)app.devices.size()) return json("{\"ok\":false,\"error\":\"bad device\"}", 400);
    std::string e = app.switchDevice(idx);
    return json(e.empty() ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"" + jsonEscape(e) + "\"}");
  });
  http.route("/api/channels", [&](const HttpRequest& r) {
    auto it = r.query.find("count");
    int n = it == r.query.end() ? 0 : atoi(it->second.c_str());
    if (r.method != "POST" || (n != 2 && n != 8 && n != 16)) return json("{\"ok\":false,\"error\":\"channels must be 2, 8 or 16\"}", 400);
    app.reqChannels = n;
    int dev;
    { std::lock_guard<std::mutex> lk(app.mu); dev = app.device; }
    std::string e = app.switchDevice(dev);  // the card must be re-opened to change the audio channel count
    return json(e.empty() ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"" + jsonEscape(e) + "\"}");
  });
  // Change where Whisper is (POST ?url=host:port). The address is checked first so a typo cannot silence the captions;
  // &force=1 saves it anyway (for a server that is not up yet). The choice is kept across restarts.
  http.route("/api/backend", [&](const HttpRequest& r) {
    auto it = r.query.find("url");
    if (r.method != "POST" || it == r.query.end()) return json("{\"ok\":false,\"error\":\"missing url\"}", 400);
    std::string host, err;
    int port = 0;
    if (!Captioner::parseBackend(it->second, host, port, err))
      return json("{\"ok\":false,\"error\":\"" + jsonEscape(err) + "\"}", 400);
    const bool force = r.query.count("force") && r.query.at("force") == "1";
    if (!force && !Captioner::probeBackend(host, port, err))
      return json("{\"ok\":false,\"canForce\":true,\"error\":\"" + jsonEscape(err) + "\"}", 400);
    app.cap->setBackend(host, port);
    const std::string url = app.cap->url();
    fprintf(stderr, "Whisper address changed to %s\n", url.c_str());
    if (!writeSetting(settingsPath, "backend", url))
      return json("{\"ok\":true,\"warning\":\"in use now, but could not be saved to " + jsonEscape(settingsPath) + "\"}");
    return json("{\"ok\":true}");
  });
  http.route("/api/gain", [&](const HttpRequest& r) {
    auto it = r.query.find("db");
    if (r.method != "POST" || it == r.query.end()) return json("{\"ok\":false}", 400);
    float db = std::max(0.f, std::min(60.f, (float)atof(it->second.c_str())));
    app.gainDb = db;
    app.gainLin = std::pow(10.f, db / 20.f);
    return json("{\"ok\":true}");
  });
  http.route("/api/captions", [&](const HttpRequest& r) {
    auto it = r.query.find("since");
    uint64_t since = it == r.query.end() ? 0 : strtoull(it->second.c_str(), nullptr, 10);
    std::string j = "{\"last\":" + std::to_string(app.cap->status().count) + ",\"captions\":[";
    bool first = true;
    for (const Caption& c : app.cap->since(since)) {
      j += (first ? "" : ",") + std::string("{\"id\":") + std::to_string(c.id) + ",\"t\":" + std::to_string(c.epoch) +
           ",\"audio\":" + std::to_string(c.audioMs) + ",\"proc\":" + std::to_string(c.procMs) + ",\"text\":\"" +
           jsonEscape(c.text) + "\"}";
      first = false;
    }
    return json(j + "]}");
  });
  http.route("/api/captions.txt", [&](const HttpRequest&) {  // recent captions (up to the last 500) as a text download
    std::string out;
    for (const Caption& c : app.cap->since(0, 500)) {
      time_t t = (time_t)c.epoch;
      tm lt;
      localtime_r(&t, &lt);
      char ts[32];
      strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", &lt);
      out += std::string(ts) + "  " + c.text + "\n";
    }
    HttpResponse r;
    r.body = out;
    r.headers = "Content-Disposition: attachment; filename=\"captions.txt\"\r\n";
    return r;
  });
  // SRT of the recent captions (last 500). By default the times are the real time of day (this machine's local
  // clock), the same as the daily .srt files, so a cue at 14:03:22 was spoken at 14:03:22.
  //   ?origin=<epoch seconds>  makes 00:00:00 that moment instead (e.g. when a recording started)
  //   ?zero=1                  makes 00:00:00 the start of the first caption
  http.route("/api/captions.srt", [&](const HttpRequest& r) {
    const std::vector<Caption> caps = app.cap->since(0, 500);
    auto it = r.query.find("origin");
    const double originSec = it == r.query.end() ? 0.0 : atof(it->second.c_str());
    long long origin = 0;
    if (originSec > 0) origin = (long long)(originSec * 1000.0);
    else if (!caps.empty()) {
      if (r.query.count("zero")) origin = caps.front().startMs;
      else {  // local midnight of the day of the first caption
        time_t t = (time_t)(caps.front().startMs / 1000);
        tm lt;
        localtime_r(&t, &lt);
        lt.tm_hour = lt.tm_min = lt.tm_sec = 0;
        lt.tm_isdst = -1;
        origin = (long long)mktime(&lt) * 1000LL;
      }
    }
    std::string out;
    long long prevEnd = 0;
    int n = 0;
    for (const Caption& c : caps) {
      long long s = std::max(c.startMs - origin, prevEnd), e = c.endMs - origin;
      if (e < s + 500) e = s + 500;
      prevEnd = e;
      out += std::to_string(++n) + "\n" + srtTimestamp(s) + " --> " + srtTimestamp(e) + "\n" + srtWrap(c.text) + "\n\n";
    }
    HttpResponse res;
    res.contentType = "application/x-subrip; charset=utf-8";
    res.body = out;
    res.headers = "Content-Disposition: attachment; filename=\"captions.srt\"\r\n";
    return res;
  });
  http.route("/api/captions_enable", [&](const HttpRequest& r) {
    auto it = r.query.find("on");
    if (r.method != "POST" || it == r.query.end()) return json("{\"ok\":false}", 400);
    app.cap->setEnabled(it->second == "1");
    return json("{\"ok\":true}");
  });
  http.sse("/events", [&] { return app.stateJson(false); }, 100);

  if (!http.start(port)) return 1;
  fprintf(stderr, "web UI on http://0.0.0.0:%d/\n", port);
  while (!g_stop) std::this_thread::sleep_for(std::chrono::milliseconds(200));

  http.stop();
  {
    std::lock_guard<std::mutex> lk(app.mu);
    if (app.src) app.src->stop();
  }
  app.cap->stop();
  return 0;
}
