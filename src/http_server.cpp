// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 tvjay
#include "http_server.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>

namespace {

bool sendAll(int fd, const std::string& s) {
  size_t off = 0;
  while (off < s.size()) {
    ssize_t n = send(fd, s.data() + off, s.size() - off, MSG_NOSIGNAL);
    if (n <= 0) return false;
    off += (size_t)n;
  }
  return true;
}

const char* reason(int status) {
  switch (status) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    default: return "Error";
  }
}

// %XX and '+' as sent by encodeURIComponent / form encoding (a malformed %-escape is kept as it is).
std::string urlDecode(const std::string& s) {
  std::string o;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '%' && i + 2 < s.size() && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) {
      o += (char)strtol(s.substr(i + 1, 2).c_str(), nullptr, 16);
      i += 2;
    } else if (s[i] == '+') o += ' ';
    else o += s[i];
  }
  return o;
}

void parseQuery(const std::string& q, std::map<std::string, std::string>& out) {
  size_t pos = 0;
  while (pos < q.size()) {
    size_t amp = q.find('&', pos);
    if (amp == std::string::npos) amp = q.size();
    std::string kv = q.substr(pos, amp - pos);
    size_t eq = kv.find('=');
    if (eq == std::string::npos) out[urlDecode(kv)] = "";
    else out[urlDecode(kv.substr(0, eq))] = urlDecode(kv.substr(eq + 1));
    pos = amp + 1;
  }
}

}  // namespace

bool HttpServer::start(int port) {
  signal(SIGPIPE, SIG_IGN);
  listenFd_ = socket(AF_INET, SOCK_STREAM, 0);
  if (listenFd_ < 0) return false;
  int one = 1;
  setsockopt(listenFd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_ANY);
  a.sin_port = htons((uint16_t)port);
  if (bind(listenFd_, (sockaddr*)&a, sizeof a) < 0 || listen(listenFd_, 32) < 0) {
    fprintf(stderr, "cannot listen on port %d: %s\n", port, strerror(errno));
    close(listenFd_);
    listenFd_ = -1;
    return false;
  }
  running_ = true;
  acceptThread_ = std::thread([this] {
    while (running_) {
      pollfd p{listenFd_, POLLIN, 0};
      if (poll(&p, 1, 200) <= 0) continue;
      int fd = accept(listenFd_, nullptr, nullptr);
      if (fd < 0) continue;
      ++active_;
      std::thread([this, fd] {
        serve(fd);
        close(fd);
        --active_;
      }).detach();
    }
  });
  return true;
}

void HttpServer::stop() {
  if (!running_.exchange(false)) return;
  if (acceptThread_.joinable()) acceptThread_.join();
  if (listenFd_ >= 0) close(listenFd_);
  listenFd_ = -1;
  for (int i = 0; i < 50 && active_ > 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
}

void HttpServer::serve(int fd) {
  timeval tv{5, 0};
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);

  std::string req;
  char buf[2048];
  while (req.find("\r\n\r\n") == std::string::npos && req.size() < 16384) {
    ssize_t n = recv(fd, buf, sizeof buf, 0);
    if (n <= 0) return;
    req.append(buf, (size_t)n);
  }
  size_t eol = req.find("\r\n");
  std::string line = req.substr(0, eol);
  size_t s1 = line.find(' '), s2 = line.find(' ', s1 + 1);
  HttpResponse res;
  if (s1 == std::string::npos || s2 == std::string::npos) {
    res.status = 400;
    res.body = "bad request";
  } else {
    HttpRequest r;
    r.method = line.substr(0, s1);
    std::string target = line.substr(s1 + 1, s2 - s1 - 1);
    size_t qm = target.find('?');
    r.path = target.substr(0, qm);
    if (qm != std::string::npos) parseQuery(target.substr(qm + 1), r.query);

    auto sit = sse_.find(r.path);
    if (sit != sse_.end()) {
      if (!sendAll(fd, "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-cache\r\n"
                       "Connection: keep-alive\r\nX-Accel-Buffering: no\r\n\r\n"))
        return;
      while (running_) {
        if (!sendAll(fd, "data: " + sit->second.producer() + "\n\n")) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(sit->second.intervalMs));
      }
      return;
    }
    auto it = routes_.find(r.path);
    if (it == routes_.end()) {
      res.status = 404;
      res.body = "not found";
    } else if (r.method != "GET" && r.method != "POST") {
      res.status = 405;
      res.body = "method not allowed";
    } else {
      res = it->second(r);
    }
  }
  std::string head = "HTTP/1.1 " + std::to_string(res.status) + " " + reason(res.status) +
                     "\r\nContent-Type: " + res.contentType + "\r\nContent-Length: " + std::to_string(res.body.size()) +
                     "\r\nCache-Control: no-store\r\nConnection: close\r\n" + res.headers + "\r\n";
  sendAll(fd, head + res.body);
}
