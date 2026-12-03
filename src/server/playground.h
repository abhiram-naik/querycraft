// playground.h - the web SQL playground's request handling.
//
// Every browser gets its own in-memory database, identified by a random id
// the page sends in the X-Session-Id header. Databases are seeded with
// sample tables, capped in size, and dropped after inactivity or when the
// session table is full (least recently used first). Nothing a visitor does
// can affect another visitor or the server's disk.
#pragma once

#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <string>

#include "database.h"
#include "http.h"

namespace qc {

struct PlaygroundOptions {
  size_t maxSessions = 500;
  std::chrono::minutes idleTimeout{30};
  uint32_t maxPagesPerSession = 2048;  // 8 MiB
  size_t maxResultRows = 500;
  std::string indexHtml;               // the page served at "/"
};

class Playground {
 public:
  explicit Playground(PlaygroundOptions options);
  http::Response handle(const http::Request& req);

  size_t sessionCount();
  static const char* seedSql();

 private:
  struct Session {
    std::unique_ptr<Database> db;
    std::chrono::steady_clock::time_point lastUsed;
  };
  Database& sessionFor(const std::string& id, bool reset);
  http::Response runQuery(const http::Request& req);
  http::Response schema(const http::Request& req);
  http::Response resetSession(const http::Request& req);

  PlaygroundOptions options_;
  std::mutex mu_;  // guards sessions_ and every Database in it
  std::map<std::string, Session> sessions_;
};

}  // namespace qc
