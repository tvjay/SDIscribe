// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 tvjay
#pragma once
// Tiny dependency-free HTTP/1.1 server (POSIX sockets): plain routes plus Server-Sent Events.
#include <atomic>
#include <functional>
#include <map>
#include <string>
#include <thread>

struct HttpRequest {
  std::string method, path;
  std::map<std::string, std::string> query;
};

struct HttpResponse {
  int status = 200;
  std::string contentType = "text/plain; charset=utf-8";
  std::string body;
  std::string headers;  // extra response headers, each ending in "\r\n" (e.g. Content-Disposition)
};

class HttpServer {
 public:
  using Handler = std::function<HttpResponse(const HttpRequest&)>;
  ~HttpServer() { stop(); }

  void route(const std::string& path, Handler h) { routes_[path] = std::move(h); }
  // Streams `producer()` as an SSE "data:" line every intervalMs until the client disconnects.
  void sse(const std::string& path, std::function<std::string()> producer, int intervalMs) {
    sse_[path] = {std::move(producer), intervalMs};
  }

  bool start(int port);  // false if the port can't be bound
  void stop();

 private:
  void serve(int fd);
  struct Sse {
    std::function<std::string()> producer;
    int intervalMs;
  };
  std::map<std::string, Handler> routes_;
  std::map<std::string, Sse> sse_;
  int listenFd_ = -1;
  std::atomic<bool> running_{false};
  std::atomic<int> active_{0};
  std::thread acceptThread_;
};
