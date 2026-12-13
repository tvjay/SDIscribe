// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 tvjay
#include "captioner.h"

#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace {

constexpr int kFrame = 320;            // 20 ms at 16 kHz
constexpr int kPreRollFrames = 15;     // 300 ms kept before speech starts
constexpr int kEndSilenceFrames = 25;  // 500 ms of silence ends a segment
constexpr int kKeepTrailFrames = 10;   // keep 200 ms of that silence in the segment
constexpr int kMinSpeechFrames = 20;   // ignore blips shorter than 400 ms
constexpr size_t kMaxQueue = 4;

std::vector<char> makeWav(const std::vector<int16_t>& pcm) {
  uint32_t dataBytes = (uint32_t)(pcm.size() * 2), riff = 36 + dataBytes, fmtSize = 16, rate = 16000, byteRate = 32000;
  uint16_t pcmFmt = 1, ch = 1, align = 2, bits = 16;
  std::vector<char> w;
  auto put = [&](const void* p, size_t n) { w.insert(w.end(), (const char*)p, (const char*)p + n); };
  put("RIFF", 4); put(&riff, 4); put("WAVEfmt ", 8); put(&fmtSize, 4); put(&pcmFmt, 2); put(&ch, 2);
  put(&rate, 4); put(&byteRate, 4); put(&align, 2); put(&bits, 2); put("data", 4); put(&dataBytes, 4);
  put(pcm.data(), dataBytes);
  return w;
}

// Minimal blocking HTTP/1.1 POST over plain TCP. Returns false and fills err on failure.
bool httpPost(const std::string& host, int port, const std::string& path, const std::string& contentType,
              const std::vector<char>& body, int& status, std::string& resp, std::string& err) {
  addrinfo hints{}, *res = nullptr;
  hints.ai_socktype = SOCK_STREAM;
  if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0 || !res) {
    err = "cannot resolve " + host;
    return false;
  }
  int fd = -1;
  for (addrinfo* rp = res; rp; rp = rp->ai_next) {
    fd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
    if (fd < 0) continue;
    timeval conn{3, 0};  // connect timeout (Linux honours SO_SNDTIMEO for connect)
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &conn, sizeof conn);
    if (connect(fd, rp->ai_addr, rp->ai_addrlen) == 0) break;
    close(fd);
    fd = -1;
  }
  freeaddrinfo(res);
  if (fd < 0) {
    err = "cannot connect to " + host + ":" + std::to_string(port);
    return false;
  }
  timeval io{60, 0};
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &io, sizeof io);
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &io, sizeof io);

  std::string head = "POST " + path + " HTTP/1.1\r\nHost: " + host + ":" + std::to_string(port) +
                     "\r\nContent-Type: " + contentType + "\r\nContent-Length: " + std::to_string(body.size()) +
                     "\r\nConnection: close\r\n\r\n";
  auto sendAll = [&](const char* p, size_t n) {
    while (n) {
      ssize_t k = send(fd, p, n, MSG_NOSIGNAL);
      if (k <= 0) return false;
      p += k;
      n -= (size_t)k;
    }
    return true;
  };
  if (!sendAll(head.data(), head.size()) || !sendAll(body.data(), body.size())) {
    err = "send to Whisper failed";
    close(fd);
    return false;
  }
  std::string raw;
  char buf[8192];
  for (;;) {
    ssize_t n = recv(fd, buf, sizeof buf, 0);
    if (n < 0) {
      err = "timed out waiting for Whisper";
      close(fd);
      return false;
    }
    if (n == 0) break;
    raw.append(buf, (size_t)n);
  }
  close(fd);

  size_t hdrEnd = raw.find("\r\n\r\n");
  if (raw.compare(0, 5, "HTTP/") != 0 || hdrEnd == std::string::npos) {
    err = "bad response from Whisper";
    return false;
  }
  status = atoi(raw.c_str() + raw.find(' ') + 1);
  std::string hdrs = raw.substr(0, hdrEnd);
  std::transform(hdrs.begin(), hdrs.end(), hdrs.begin(), ::tolower);
  std::string payload = raw.substr(hdrEnd + 4);
  if (hdrs.find("transfer-encoding: chunked") != std::string::npos) {
    std::string out;
    size_t pos = 0;
    while (pos < payload.size()) {
      size_t eol = payload.find("\r\n", pos);
      if (eol == std::string::npos) break;
      size_t len = strtoul(payload.c_str() + pos, nullptr, 16);
      if (len == 0) break;
      out.append(payload, eol + 2, len);
      pos = eol + 2 + len + 2;
    }
    payload = out;
  }
  resp = payload;
  return true;
}

// Extracts the string value of "key" from a flat JSON object. Returns false if absent.
bool jsonString(const std::string& j, const std::string& key, std::string& out) {
  size_t k = j.find("\"" + key + "\"");
  if (k == std::string::npos) return false;
  size_t p = j.find(':', k);
  if (p == std::string::npos) return false;
  p = j.find('"', p);
  if (p == std::string::npos) return false;
  out.clear();
  for (++p; p < j.size() && j[p] != '"'; ++p) {
    if (j[p] != '\\') { out += j[p]; continue; }
    if (++p >= j.size()) break;
    switch (j[p]) {
      case 'n': case 't': case 'r': out += ' '; break;
      case 'u':
        if (p + 4 < j.size()) {
          unsigned cp = (unsigned)strtoul(j.substr(p + 1, 4).c_str(), nullptr, 16);
          p += 4;
          if (cp < 0x80) out += (char)cp;
          else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
          else { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
        }
        break;
      default: out += j[p];
    }
  }
  return true;
}

// Trim, collapse whitespace; drop non-speech tags such as "[BLANK_AUDIO]" or "(music)".
std::string cleanText(const std::string& in) {
  std::string t;
  bool sp = true;
  for (char c : in) {
    if (c == ' ' || c == '\n' || c == '\t') { if (!sp) t += ' '; sp = true; }
    else { t += c; sp = false; }
  }
  while (!t.empty() && t.back() == ' ') t.pop_back();
  if (t.empty()) return t;
  char a = t.front(), z = t.back();
  if ((a == '[' && z == ']') || (a == '(' && z == ')') || (a == '*' && z == '*')) return "";
  return t;
}

int64_t nowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

int64_t wallMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

}  // namespace

std::string srtTimestamp(long long ms) {
  if (ms < 0) ms = 0;
  char b[24];
  snprintf(b, sizeof b, "%02lld:%02lld:%02lld,%03lld", ms / 3600000, ms / 60000 % 60, ms / 1000 % 60, ms % 1000);
  return b;
}

std::string srtWrap(const std::string& t) {
  if (t.size() <= 42) return t;
  const size_t mid = t.size() / 2;
  for (size_t d = 0; d < mid; ++d) {  // nearest space to the middle
    if (t[mid - d] == ' ') return t.substr(0, mid - d) + "\n" + t.substr(mid - d + 1);
    if (mid + d < t.size() && t[mid + d] == ' ') return t.substr(0, mid + d) + "\n" + t.substr(mid + d + 1);
  }
  return t;
}

void Captioner::start() {
  if (running_.exchange(true)) return;
  chunkThread_ = std::thread([this] { chunkLoop(); });
  workThread_ = std::thread([this] { workLoop(); });
}

void Captioner::stop() {
  if (!running_.exchange(false)) return;
  inCv_.notify_all();
  jobCv_.notify_all();
  if (chunkThread_.joinable()) chunkThread_.join();
  if (workThread_.joinable()) workThread_.join();
}

void Captioner::setEnabled(bool on) { enabled_ = on; }

void Captioner::setLogDir(const std::string& d) {
  std::string p;  // mkdir -p
  for (size_t i = 0; i <= d.size(); ++i) {
    if (i == d.size() || d[i] == '/') {
      if (!p.empty()) mkdir(p.c_str(), 0755);
    }
    if (i < d.size()) p += d[i];
  }
  logDir_ = d;
}

void Captioner::logCaption(time_t t, const std::string& text, long long startMs, long long endMs) {
  if (logDir_.empty()) return;
  tm lt;
  localtime_r(&t, &lt);
  char day[16], ts[32];
  strftime(day, sizeof day, "%Y-%m-%d", &lt);
  strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", &lt);
  const std::string base = logDir_ + "/captions-" + day;
  if (FILE* f = fopen((base + ".log").c_str(), "a")) {
    fprintf(f, "%s  %s\n", ts, text.c_str());
    fclose(f);
  } else {
    fprintf(stderr, "[captions] cannot write %s.log\n", base.c_str());
  }

  // Daily subtitle file: cue times are the local time of day (00:00:00 = midnight).
  const std::string srtPath = base + ".srt";
  if (srtDay_ != day) {  // new day (or first caption since start): continue numbering from what's on disk
    srtDay_ = day;
    srtIdx_ = 0;
    srtLastEnd_ = 0;
    if (FILE* f = fopen(srtPath.c_str(), "r")) {
      char line[1024];
      while (fgets(line, sizeof line, f)) if (strstr(line, " --> ")) ++srtIdx_;
      fclose(f);
    }
  }
  tm mid = lt;
  mid.tm_hour = mid.tm_min = mid.tm_sec = 0;
  mid.tm_isdst = -1;
  const long long midnightMs = (long long)mktime(&mid) * 1000;
  long long s = std::max(0LL, startMs - midnightMs), e = std::max(0LL, endMs - midnightMs);
  if (s < srtLastEnd_) s = srtLastEnd_;  // never overlap the previous cue
  if (e < s + 500) e = s + 500;
  srtLastEnd_ = e;
  if (FILE* f = fopen(srtPath.c_str(), "a")) {
    fprintf(f, "%d\n%s --> %s\n%s\n\n", ++srtIdx_, srtTimestamp(s).c_str(), srtTimestamp(e).c_str(), srtWrap(text).c_str());
    fclose(f);
  } else {
    fprintf(stderr, "[captions] cannot write %s\n", srtPath.c_str());
  }
}

void Captioner::feed(const float* mono, size_t n) {
  if (!enabled_ || !running_) return;
  std::vector<float> out;
  out.reserve(n / 3 + 1);
  for (size_t i = 0; i < n; ++i) {  // 48k -> 16k: average each group of 3 samples (simple low-pass + decimate)
    accSum_ += mono[i];
    if (++accN_ == 3) {
      out.push_back(accSum_ / 3.f);
      accSum_ = 0.f;
      accN_ = 0;
    }
  }
  std::lock_guard<std::mutex> lk(inMu_);
  in_.insert(in_.end(), out.begin(), out.end());
  inCv_.notify_one();
}

void Captioner::chunkLoop() {
  std::vector<float> pending, acc;
  int64_t lastData = nowMs();
  while (running_) {
    {
      std::unique_lock<std::mutex> lk(inMu_);
      inCv_.wait_for(lk, std::chrono::milliseconds(50), [&] { return !in_.empty() || !running_; });
      pending.swap(in_);
      in_.clear();
    }
    if (!enabled_) {  // paused: drop everything and reset
      pending.clear(); acc.clear(); seg_.clear(); segDb_.clear(); pre_.clear(); preDb_.clear(); dbHist_.clear();
      inSpeech_ = false; speechFrames_ = silentRun_ = 0; inSpeechPub_ = false;
      continue;
    }
    if (pending.empty()) {
      if (inSpeech_ && nowMs() - lastData > 400) finalizeSegment(true);  // audio stopped: flush
      continue;
    }
    lastData = nowMs();
    acc.insert(acc.end(), pending.begin(), pending.end());
    pending.clear();
    size_t pos = 0;
    while (acc.size() - pos >= (size_t)kFrame) {
      std::vector<int16_t> fr(kFrame);
      double e = 0;
      for (int i = 0; i < kFrame; ++i) {
        float v = std::max(-1.f, std::min(1.f, acc[pos + i]));
        fr[i] = (int16_t)std::lrintf(v * 32767.f);
        e += (double)v * v;
      }
      pos += kFrame;
      processFrame(fr, 20.f * std::log10((float)std::sqrt(e / kFrame) + 1e-9f));
    }
    acc.erase(acc.begin(), acc.begin() + pos);
  }
}

void Captioner::processFrame(const std::vector<int16_t>& fr, float db) {
  dbHist_.push_back(db);
  if (dbHist_.size() > 250) dbHist_.pop_front();
  if (dbHist_.size() >= 25 && ++histTick_ % 10 == 0) {  // noise floor = 10th percentile of the last 5 s
    std::vector<float> v(dbHist_.begin(), dbHist_.end());
    std::nth_element(v.begin(), v.begin() + v.size() / 10, v.end());
    noiseDb_ = std::max(-90.f, std::min(-20.f, v[v.size() / 10]));
  }
  const float nf = noiseDb_;
  const bool loud = db > std::max(-70.f, nf + 10.f);  // speech = 10 dB above the noise floor
  if (!inSpeech_) {
    if (loud) {
      inSpeech_ = true;
      inSpeechPub_ = true;
      seg_.clear();
      for (auto& p : pre_) seg_.insert(seg_.end(), p.begin(), p.end());
      segDb_.assign(preDb_.begin(), preDb_.end());
      segDb_.push_back(db);
      pre_.clear();
      preDb_.clear();
      seg_.insert(seg_.end(), fr.begin(), fr.end());
      speechFrames_ = 1;
      silentRun_ = 0;
    } else {
      pre_.push_back(fr);
      preDb_.push_back(db);
      if ((int)pre_.size() > kPreRollFrames) { pre_.pop_front(); preDb_.pop_front(); }
    }
    return;
  }
  seg_.insert(seg_.end(), fr.begin(), fr.end());
  segDb_.push_back(db);
  if (loud) { ++speechFrames_; silentRun_ = 0; }
  else ++silentRun_;
  if (silentRun_ >= kEndSilenceFrames) {
    finalizeSegment(true);
  } else if ((int)segDb_.size() >= maxSegFrames_) {
    // Continuous speech: cut at the quietest frame in the last 2 s (most likely a gap between words),
    // send everything up to it, and carry the rest over into the next segment.
    const size_t maxF = (size_t)maxSegFrames_.load();
    size_t best = maxF > 100 ? maxF - 100 : 0;
    for (size_t i = best; i < segDb_.size(); ++i)
      if (segDb_[i] <= segDb_[best]) best = i;
    const size_t keep = best + 1;
    std::vector<int16_t> head(seg_.begin(), seg_.begin() + keep * kFrame);
    seg_.erase(seg_.begin(), seg_.begin() + keep * kFrame);
    segDb_.erase(segDb_.begin(), segDb_.begin() + keep);
    if (speechFrames_ >= kMinSpeechFrames) enqueue(std::move(head), (int)segDb_.size());
    speechFrames_ = (int)segDb_.size();
    silentRun_ = 0;
  }
}

void Captioner::finalizeSegment(bool end) {
  if (end && silentRun_ > kKeepTrailFrames) {
    size_t cut = (size_t)(silentRun_ - kKeepTrailFrames) * kFrame;
    if (cut < seg_.size()) seg_.resize(seg_.size() - cut);
  }
  const int tail = (end && silentRun_ > kKeepTrailFrames) ? silentRun_ - kKeepTrailFrames : 0;
  if (speechFrames_ >= kMinSpeechFrames) enqueue(std::move(seg_), tail);
  seg_.clear();
  segDb_.clear();
  speechFrames_ = 0;
  silentRun_ = 0;
  if (end) { inSpeech_ = false; inSpeechPub_ = false; }
}

void Captioner::enqueue(std::vector<int16_t> seg, int tailFrames) {
  const long long endMs = wallMs() - (long long)tailFrames * 20;  // when the last speech sample was heard
  std::lock_guard<std::mutex> lk(jobMu_);
  if (jobs_.size() >= kMaxQueue) {  // Whisper can't keep up: drop the oldest audio rather than fall further behind
    jobs_.pop_front();
    ++dropped_;
  }
  const long long startMs = endMs - (long long)(seg.size() / 16);
  jobs_.push_back(Job{std::move(seg), endMs, startMs});
  jobCv_.notify_one();
}

void Captioner::workLoop() {
  while (running_) {
    Job job;
    {
      std::unique_lock<std::mutex> lk(jobMu_);
      jobCv_.wait(lk, [&] { return !jobs_.empty() || !running_; });
      if (!running_) return;
      job = std::move(jobs_.front());
      jobs_.pop_front();
      // Catching up: Whisper's cost is mostly per request, not per second of audio (about 3 s each on this CPU).
      // If more speech is already waiting, send it all in one request (up to 20 s) instead of one by one.
      while (!jobs_.empty() && job.pcm.size() + jobs_.front().pcm.size() <= 20 * 16000) {
        Job& next = jobs_.front();
        job.pcm.insert(job.pcm.end(), next.pcm.begin(), next.pcm.end());
        job.endMs = next.endMs;
        jobs_.pop_front();
      }
    }
    const std::vector<int16_t>& seg = job.pcm;
    const int audioMs = (int)(seg.size() / 16);
    const std::string boundary = "----sdicaptions7f3a9c";
    std::vector<char> body;
    auto text = [&](const std::string& s) { body.insert(body.end(), s.begin(), s.end()); };
    auto field = [&](const char* name, const char* value) {
      text("--" + boundary + "\r\nContent-Disposition: form-data; name=\"" + name + "\"\r\n\r\n" + value + "\r\n");
    };
    text("--" + boundary + "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"chunk.wav\"\r\nContent-Type: audio/wav\r\n\r\n");
    std::vector<char> wav = makeWav(seg);
    body.insert(body.end(), wav.begin(), wav.end());
    text("\r\n");
    field("temperature", "0.0");
    field("response_format", "json");
    field("language", "en");
    {
      std::string ctx;
      { std::lock_guard<std::mutex> lk(capMu_); ctx = lastText_; }
      if (ctx.size() > 200) ctx = ctx.substr(ctx.size() - 200);  // previous caption helps continuity across cuts
      if (!ctx.empty()) field("prompt", ctx.c_str());
    }
    text("--" + boundary + "--\r\n");

    int status = 0;
    std::string resp, err;
    const int64_t t0 = nowMs();
    std::string beHost;
    int bePort;
    { std::lock_guard<std::mutex> lk(beMu_); beHost = host_; bePort = port_; }
    bool ok = httpPost(beHost, bePort, "/inference", "multipart/form-data; boundary=" + boundary, body, status, resp, err);
    const int procMs = (int)(nowMs() - t0);
    std::string txt;
    if (ok && status != 200) { ok = false; err = "Whisper returned HTTP " + std::to_string(status); }
    if (ok) {
      std::string e;
      if (!jsonString(resp, "text", txt) && jsonString(resp, "error", e)) { ok = false; err = "Whisper error: " + e; }
    }
    std::lock_guard<std::mutex> lk(capMu_);
    ok_ = ok;
    error_ = ok ? "" : err;
    if (!ok) { fprintf(stderr, "[whisper] %s\n", err.c_str()); continue; }
    lastProcMs_ = procMs;
    lastAudioMs_ = audioMs;
    std::string clean = cleanText(txt);
    if (clean.empty()) continue;
    lastText_ = clean;
    const time_t now = time(nullptr);
    caps_.push_back({nextId_++, (long long)now, clean, audioMs, procMs, job.startMs, job.endMs});
    logCaption(now, clean, job.startMs, job.endMs);
    if (caps_.size() > 500) caps_.pop_front();
  }
}

std::vector<Caption> Captioner::since(uint64_t id, size_t maxItems) {
  std::lock_guard<std::mutex> lk(capMu_);
  std::vector<Caption> out;
  for (auto& c : caps_) {
    if (c.id > id) out.push_back(c);
    if (out.size() >= maxItems) break;
  }
  return out;
}

void Captioner::setBackend(const std::string& host, int port) {
  {
    std::lock_guard<std::mutex> lk(beMu_);
    host_ = host;
    port_ = port;
  }
  std::lock_guard<std::mutex> lk(capMu_);
  error_.clear();  // the old server's error no longer applies; the next chunk shows the new server's state
  ok_ = true;
  lastText_.clear();
}

bool Captioner::parseBackend(const std::string& text, std::string& host, int& port, std::string& err) {
  std::string s = text;
  while (!s.empty() && isspace((unsigned char)s.front())) s.erase(s.begin());
  while (!s.empty() && isspace((unsigned char)s.back())) s.pop_back();
  if (s.compare(0, 8, "https://") == 0) { err = "https:// is not supported: use http://host:port"; return false; }
  if (s.compare(0, 7, "http://") == 0) s = s.substr(7);
  size_t slash = s.find('/');
  if (slash != std::string::npos) s = s.substr(0, slash);
  if (s.empty()) { err = "enter the address of the Whisper server, for example 192.168.1.20:8080"; return false; }
  port = 8080;  // whisper-server's default
  size_t colon = s.rfind(':');
  if (colon != std::string::npos && s.find(']') == std::string::npos) {  // (bracketed IPv6 is not handled)
    const std::string p = s.substr(colon + 1);
    char* end = nullptr;
    long v = strtol(p.c_str(), &end, 10);
    if (p.empty() || *end || v < 1 || v > 65535) { err = "the port must be a number from 1 to 65535"; return false; }
    port = (int)v;
    s = s.substr(0, colon);
  }
  if (s.empty() || s.find_first_of(" \t\r\n\"\\") != std::string::npos) { err = "that host name is not valid"; return false; }
  host = s;
  return true;
}

bool Captioner::probeBackend(const std::string& host, int port, std::string& err) {
  addrinfo hints{}, *res = nullptr;
  hints.ai_socktype = SOCK_STREAM;
  if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0 || !res) {
    err = "cannot find host \"" + host + "\"";
    return false;
  }
  bool ok = false;
  for (addrinfo* a = res; a && !ok; a = a->ai_next) {
    int fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
    if (fd < 0) continue;
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    int r = connect(fd, a->ai_addr, a->ai_addrlen);
    if (r == 0) ok = true;
    else if (errno == EINPROGRESS) {
      pollfd p{fd, POLLOUT, 0};
      if (poll(&p, 1, 3000) == 1) {
        int soerr = 0;
        socklen_t len = sizeof soerr;
        getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &len);
        ok = soerr == 0;
      }
    }
    close(fd);
  }
  freeaddrinfo(res);
  if (!ok) err = "no answer from " + host + ":" + std::to_string(port) + " (is whisper-server running, and is the port open?)";
  return ok;
}

Captioner::Status Captioner::status() {
  Status s{};
  s.enabled = enabled_;
  s.inSpeech = inSpeechPub_;
  s.noiseDb = noiseDb_;
  s.dropped = dropped_;
  { std::lock_guard<std::mutex> lk(jobMu_); s.queue = (int)jobs_.size(); }
  std::lock_guard<std::mutex> lk(capMu_);
  s.ok = ok_;
  s.error = error_;
  s.lastProcMs = lastProcMs_;
  s.lastAudioMs = lastAudioMs_;
  s.count = nextId_ - 1;
  return s;
}
