#include "playground.h"

#include <cctype>

#include "format.h"

namespace qc {

namespace {

http::Response json(int status, std::string body) {
  http::Response r;
  r.status = status;
  r.contentType = "application/json; charset=utf-8";
  r.body = std::move(body);
  r.headers["Cache-Control"] = "no-store";
  return r;
}

http::Response jsonError(int status, const std::string& msg) {
  return json(status, "{\"error\":\"" + jsonEscape(msg) + "\"}");
}

bool validSessionId(const std::string& id) {
  if (id.size() < 8 || id.size() > 64) return false;
  for (char c : id)
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-') return false;
  return true;
}

}  // namespace

// Small, made-up sample data so visitors have something to query straight away.
const char* Playground::seedSql() {
  return R"SQL(
CREATE TABLE employees (
  id INTEGER PRIMARY KEY, name TEXT NOT NULL, dept TEXT NOT NULL,
  role TEXT, salary INTEGER, joined INTEGER
);
INSERT INTO employees VALUES
  (1, 'Aarav', 'Engineering', 'Backend Engineer', 1800000, 2021),
  (2, 'Diya', 'Engineering', 'Frontend Engineer', 1500000, 2022),
  (3, 'Kabir', 'Engineering', 'SRE', 1700000, 2020),
  (4, 'Meera', 'Engineering', 'Engineering Manager', 3200000, 2018),
  (5, 'Rohan', 'Engineering', 'Intern', 600000, 2024),
  (6, 'Ananya', 'Data', 'Data Analyst', 1200000, 2022),
  (7, 'Vihaan', 'Data', 'Data Scientist', 2100000, 2019),
  (8, 'Isha', 'Data', 'ML Engineer', 2400000, 2021),
  (9, 'Arjun', 'Sales', 'Account Executive', 1100000, 2023),
  (10, 'Saanvi', 'Sales', 'Sales Manager', 2000000, 2017),
  (11, 'Reyansh', 'Sales', 'Account Executive', 1000000, 2024),
  (12, 'Tara', 'HR', 'HR Partner', 1300000, 2020),
  (13, 'Neel', 'HR', 'Recruiter', 900000, 2023),
  (14, 'Zoya', 'Finance', 'Accountant', 1150000, 2021),
  (15, 'Kiaan', 'Finance', 'Finance Lead', 2600000, 2016),
  (16, 'Pari', 'Engineering', 'Backend Engineer', 1650000, 2023),
  (17, 'Advik', 'Engineering', 'Intern', 550000, 2025),
  (18, 'Myra', 'Data', 'Data Analyst', NULL, 2025);

CREATE TABLE orders (
  id INTEGER PRIMARY KEY, customer TEXT NOT NULL, city TEXT,
  product TEXT NOT NULL, quantity INTEGER NOT NULL, unit_price REAL NOT NULL
);
INSERT INTO orders VALUES
  (1001, 'Priya', 'Mumbai', 'Keyboard', 2, 1499.0),
  (1002, 'Rahul', 'Delhi', 'Monitor', 1, 12999.0),
  (1003, 'Sneha', 'Bengaluru', 'Mouse', 3, 699.0),
  (1004, 'Amit', 'Kolkata', 'Laptop Stand', 1, 1899.0),
  (1005, 'Priya', 'Mumbai', 'Monitor', 2, 12999.0),
  (1006, 'Karan', 'Pune', 'Headphones', 1, 3499.0),
  (1007, 'Sneha', 'Bengaluru', 'Webcam', 1, 2799.0),
  (1008, 'Fatima', 'Hyderabad', 'Keyboard', 1, 1499.0),
  (1009, 'Rahul', 'Delhi', 'Mouse', 2, 699.0),
  (1010, 'Neha', 'Chennai', 'Laptop Stand', 2, 1899.0),
  (1011, 'Amit', 'Kolkata', 'Headphones', 2, 3499.0),
  (1012, 'Karan', 'Pune', 'Monitor', 1, 12999.0),
  (1013, 'Fatima', 'Hyderabad', 'Webcam', 2, 2799.0),
  (1014, 'Neha', 'Chennai', 'Keyboard', 1, 1499.0),
  (1015, 'Priya', 'Mumbai', 'Mouse', 1, 699.0),
  (1016, 'Vikram', 'Delhi', 'Laptop Stand', 1, 1899.0),
  (1017, 'Sneha', 'Bengaluru', 'Headphones', 1, 3499.0),
  (1018, 'Vikram', 'Delhi', 'Monitor', 1, 12999.0),
  (1019, 'Rahul', 'Delhi', 'Webcam', 1, 2799.0),
  (1020, 'Amit', 'Kolkata', 'Keyboard', 3, 1499.0);
)SQL";
}

Playground::Playground(PlaygroundOptions options) : options_(std::move(options)) {}

size_t Playground::sessionCount() {
  std::lock_guard<std::mutex> lock(mu_);
  return sessions_.size();
}

Database& Playground::sessionFor(const std::string& id, bool reset) {
  auto now = std::chrono::steady_clock::now();
  auto it = sessions_.find(id);
  if (it == sessions_.end() || reset) {
    bool exists = it != sessions_.end();
    // Drop idle sessions, then the least recently used one if still full.
    for (auto i = sessions_.begin(); i != sessions_.end();) {
      if (now - i->second.lastUsed > options_.idleTimeout) i = sessions_.erase(i);
      else ++i;
    }
    if (sessions_.size() >= options_.maxSessions && !(exists && sessions_.count(id))) {
      auto oldest = sessions_.begin();
      for (auto i = sessions_.begin(); i != sessions_.end(); ++i)
        if (i->second.lastUsed < oldest->second.lastUsed) oldest = i;
      sessions_.erase(oldest);
    }
    DatabaseOptions dbOpts;
    dbOpts.maxPages = options_.maxPagesPerSession;
    dbOpts.maxResultRows = options_.maxResultRows;
    Session s;
    s.db = std::make_unique<Database>("", dbOpts);
    s.db->execute(seedSql());
    it = sessions_.insert_or_assign(id, std::move(s)).first;
  }
  it->second.lastUsed = now;
  return *it->second.db;
}

http::Response Playground::handle(const http::Request& req) {
  const std::string& p = req.path;
  if (p == "/" || p == "/index.html") {
    if (req.method != "GET" && req.method != "HEAD") return jsonError(405, "use GET");
    http::Response r;
    r.contentType = "text/html; charset=utf-8";
    r.body = options_.indexHtml;
    return r;
  }
  if (p == "/healthz") {
    http::Response r;
    r.body = "ok\n";
    return r;
  }
  if (p == "/api/query") {
    if (req.method != "POST") return jsonError(405, "use POST");
    return runQuery(req);
  }
  if (p == "/api/schema") {
    if (req.method != "GET") return jsonError(405, "use GET");
    return schema(req);
  }
  if (p == "/api/reset") {
    if (req.method != "POST") return jsonError(405, "use POST");
    return resetSession(req);
  }
  return jsonError(404, "not found");
}

http::Response Playground::runQuery(const http::Request& req) {
  std::string id = req.header("x-session-id");
  if (!validSessionId(id)) return jsonError(400, "missing or invalid X-Session-Id header");
  if (req.body.find_first_not_of(" \t\r\n") == std::string::npos) return jsonError(400, "empty query");

  std::lock_guard<std::mutex> lock(mu_);
  Database& db = sessionFor(id, false);
  auto start = std::chrono::steady_clock::now();
  std::string error;
  std::vector<QueryResult> results = db.execute(req.body, error);
  double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();

  std::string body = "{\"results\":[";
  for (size_t i = 0; i < results.size(); ++i) body += (i ? "," : "") + resultToJson(results[i]);
  body += "],\"error\":" + (error.empty() ? std::string("null") : "\"" + jsonEscape(error) + "\"");
  body += ",\"elapsedMs\":" + std::to_string(ms) + "}";
  return json(200, body);
}

http::Response Playground::schema(const http::Request& req) {
  std::string id = req.header("x-session-id");
  if (!validSessionId(id)) return jsonError(400, "missing or invalid X-Session-Id header");
  std::lock_guard<std::mutex> lock(mu_);
  Database& db = sessionFor(id, false);
  std::string body = "{\"tables\":[";
  auto names = db.tableNames();
  for (size_t i = 0; i < names.size(); ++i) {
    body += (i ? "," : "");
    body += "{\"name\":\"" + jsonEscape(names[i]) + "\",\"sql\":\"" + jsonEscape(db.schemaSql(names[i])) + "\"}";
  }
  return json(200, body + "]}");
}

http::Response Playground::resetSession(const http::Request& req) {
  std::string id = req.header("x-session-id");
  if (!validSessionId(id)) return jsonError(400, "missing or invalid X-Session-Id header");
  std::lock_guard<std::mutex> lock(mu_);
  sessionFor(id, true);
  return json(200, "{\"ok\":true}");
}

}  // namespace qc
