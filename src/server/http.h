// http.h - a deliberately small HTTP/1.1 server on POSIX sockets.
//
// One request per connection (Connection: close), one thread per connection,
// bounded by a concurrency cap. Enough for a demo playground; no TLS (Render
// terminates HTTPS in front of the service).
#pragma once

#include <functional>
#include <map>
#include <string>

namespace qc::http {

struct Request {
  std::string method;
  std::string path;   // without the query string
  std::string query;  // raw query string (after '?')
  std::map<std::string, std::string> headers;  // names lower-cased
  std::string body;
  std::string header(const std::string& name) const {
    auto it = headers.find(name);
    return it == headers.end() ? "" : it->second;
  }
};

struct Response {
  int status = 200;
  std::string contentType = "text/plain; charset=utf-8";
  std::string body;
  std::map<std::string, std::string> headers;
};

using Handler = std::function<Response(const Request&)>;

struct ServerOptions {
  int port = 8080;
  size_t maxHeaderBytes = 8 * 1024;
  size_t maxBodyBytes = 16 * 1024;
  int maxConcurrent = 64;
  int socketTimeoutSeconds = 10;
};

// Blocks forever serving requests. Throws std::runtime_error if the port cannot be bound.
void serve(const ServerOptions& options, const Handler& handler);

std::string statusText(int status);

}  // namespace qc::http
