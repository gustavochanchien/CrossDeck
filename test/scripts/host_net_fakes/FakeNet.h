#pragma once

// Host-only fake network for the download tests (test_free_books_download.py,
// test_neko_lite_download.py).
//
// The real freeink-sdk SecureHttpClient.h is compiled unmodified on top of the
// fake SecureClient transport in this folder. Instead of TLS over Wi-Fi, the
// transport hands each request to the in-process Server below and streams back
// raw HTTP/1.1 bytes (Content-Length, chunked, or close-delimited framing), so
// the real header/body parsing, keep-alive reuse and truncation detection run
// exactly as on the device. Tests script per-URL responses, then assert on the
// recorded requests and the files left on the fake SD card.
//
// delay() advances a virtual clock instead of sleeping, so retry back-offs and
// read timeouts cost no wall-clock time.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace fakenet {

inline uint64_t& clockMs() {
  static uint64_t now = 1000;
  return now;
}

// Live WifiPowerSaveGuard count: Wi-Fi power-save must be off for every transfer.
inline int& powerSaveGuardDepth() {
  static int depth = 0;
  return depth;
}

struct Heap {
  uint32_t freeHeap = 180000;
  uint32_t maxAlloc = 90000;
};

inline Heap& heap() {
  static Heap h;
  return h;
}

inline std::string lowerAscii(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
    return static_cast<char>((c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c);
  });
  return s;
}

struct Request {
  std::string method;
  std::string host;
  std::string target;  // Path + query exactly as sent on the request line
  std::vector<std::pair<std::string, std::string>> headers;  // Lower-cased names
  int connectionId = 0;
  bool tlsVerified = false;  // CA bundle configured and setInsecure() never called
  int powerSaveGuards = 0;
  uint64_t atMs = 0;

  std::string url() const { return "https://" + host + target; }
  bool hasHeader(const std::string& name) const {
    const std::string key = lowerAscii(name);
    return std::any_of(headers.begin(), headers.end(), [&](const auto& h) { return h.first == key; });
  }
  std::string header(const std::string& name) const {
    const std::string key = lowerAscii(name);
    for (const auto& h : headers) {
      if (h.first == key) return h.second;
    }
    return {};
  }
};

struct Response {
  int status = 200;
  std::vector<std::pair<std::string, std::string>> headers;
  std::string body;
  bool chunked = false;         // Transfer-Encoding: chunked instead of Content-Length
  bool closeDelimited = false;  // No framing: the body ends when the server closes
  bool keepAlive = true;
  size_t dropAfter = SIZE_MAX;  // Connection dies after this many body bytes (Wi-Fi/TLS drop)
};

using Handler = std::function<Response(const Request&)>;

class Server {
 public:
  void reset() {
    routes_.clear();
    requests.clear();
    connections = 0;
    bytesRead = 0;
    refuseConnections = false;
  }

  // Exact match on "https://host/path?query".
  void route(const std::string& url, Handler handler) { routes_[url] = std::move(handler); }
  void route(const std::string& url, Response response) {
    routes_[url] = [response](const Request&) { return response; };
  }

  Response handle(const Request& req) {
    requests.push_back(req);
    const auto it = routes_.find(req.url());
    if (it == routes_.end()) {
      Response r;
      r.status = 404;
      r.body = "no fake route for " + req.url();
      return r;
    }
    return it->second(req);
  }

  size_t countFor(const std::string& url) const {
    return static_cast<size_t>(
        std::count_if(requests.begin(), requests.end(), [&](const Request& r) { return r.url() == url; }));
  }

  std::vector<Request> requests;
  int connections = 0;
  uint64_t bytesRead = 0;  // Response bytes (headers + body) the client actually consumed
  bool refuseConnections = false;

 private:
  std::map<std::string, Handler> routes_;
};

inline Server& server() {
  static Server s;
  return s;
}

inline void resetAll() {
  server().reset();
  heap() = Heap{};
  powerSaveGuardDepth() = 0;
}

inline const char* reasonPhrase(int status) {
  switch (status) {
    case 200: return "OK";
    case 206: return "Partial Content";
    case 301: return "Moved Permanently";
    case 302: return "Found";
    case 307: return "Temporary Redirect";
    case 404: return "Not Found";
    case 416: return "Range Not Satisfiable";
    case 429: return "Too Many Requests";
    case 503: return "Service Unavailable";
    default: return "Status";
  }
}

// Status line + headers + framed body, as the server would put them on the wire.
inline std::string serialize(const Response& r, bool& closeAfter) {
  std::string head = "HTTP/1.1 " + std::to_string(r.status) + " " + reasonPhrase(r.status) + "\r\n";
  bool explicitLength = false;
  size_t declaredLength = 0;
  for (const auto& h : r.headers) {
    head += h.first + ": " + h.second + "\r\n";
    if (lowerAscii(h.first) == "content-length") {
      explicitLength = true;
      declaredLength = static_cast<size_t>(std::strtoull(h.second.c_str(), nullptr, 10));
    }
  }

  std::string body;
  if (r.chunked) {
    head += "Transfer-Encoding: chunked\r\n";
    constexpr size_t kChunk = 1500;
    for (size_t pos = 0; pos < r.body.size(); pos += kChunk) {
      const std::string piece = r.body.substr(pos, kChunk);
      char sizeLine[24];
      std::snprintf(sizeLine, sizeof(sizeLine), "%zx\r\n", piece.size());
      body += sizeLine;
      body += piece;
      body += "\r\n";
    }
    body += "0\r\n\r\n";
  } else {
    body = r.body;
    if (!r.closeDelimited && !explicitLength) head += "Content-Length: " + std::to_string(body.size()) + "\r\n";
  }

  // A declared length longer than the body can only end with the server hanging up.
  closeAfter = !r.keepAlive || r.closeDelimited || (explicitLength && declaredLength > body.size());
  if (!r.keepAlive || r.closeDelimited) head += "Connection: close\r\n";
  head += "\r\n";
  if (r.dropAfter < body.size()) {
    body.resize(r.dropAfter);
    closeAfter = true;
  }
  return head + body;
}

// ---------------------------------------------------------------------------
// Response builders
// ---------------------------------------------------------------------------

inline Response textResponse(int status, std::string body = {}, std::string type = "text/plain") {
  Response r;
  r.status = status;
  r.headers = {{"Content-Type", std::move(type)}};
  r.body = std::move(body);
  return r;
}

inline Response redirect(int status, const std::string& location) {
  Response r;
  r.status = status;
  r.headers = {{"Location", location}};
  return r;
}

// Well-behaved static file: ETag plus RFC 9110 Range / If-Range handling.
inline Response serveFile(const Request& req, const std::string& body, const std::string& etag,
                          const std::string& type, bool honorRange = true) {
  Response r;
  r.headers = {{"Content-Type", type}, {"Accept-Ranges", honorRange ? "bytes" : "none"}};
  if (!etag.empty()) r.headers.emplace_back("ETag", etag);
  const std::string range = req.header("range");
  const std::string ifRange = req.header("if-range");
  if (honorRange && range.rfind("bytes=", 0) == 0 && (ifRange.empty() || ifRange == etag)) {
    const uint64_t first = std::strtoull(range.c_str() + 6, nullptr, 10);
    const std::string total = std::to_string(body.size());
    if (first >= body.size()) {
      r.status = 416;
      r.headers.emplace_back("Content-Range", "bytes */" + total);
      return r;
    }
    r.status = 206;
    r.headers.emplace_back("Content-Range",
                           "bytes " + std::to_string(first) + "-" + std::to_string(body.size() - 1) + "/" + total);
    r.body = body.substr(static_cast<size_t>(first));
    return r;
  }
  r.status = 200;
  r.body = body;
  return r;
}

inline Handler staticFile(std::string body, std::string etag = "\"v1\"",
                          std::string type = "application/epub+zip", bool honorRange = true) {
  return [body = std::move(body), etag = std::move(etag), type = std::move(type), honorRange](const Request& req) {
    return serveFile(req, body, etag, type, honorRange);
  };
}

inline Handler constant(Response r) {
  return [r = std::move(r)](const Request&) { return r; };
}

// The n-th request is answered by steps[n]; the last step repeats.
inline Handler sequence(std::vector<Handler> steps) {
  auto calls = std::make_shared<size_t>(0);
  return [steps = std::move(steps), calls](const Request& req) {
    const size_t i = std::min(*calls, steps.size() - 1);
    ++*calls;
    return steps[i](req);
  };
}

inline Handler droppingAfter(Handler inner, size_t bytes) {
  return [inner = std::move(inner), bytes](const Request& req) {
    Response r = inner(req);
    r.dropAfter = bytes;
    return r;
  };
}

}  // namespace fakenet
