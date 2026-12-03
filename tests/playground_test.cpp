#include <gtest/gtest.h>

#include "playground.h"

using namespace qc;

namespace {
http::Request post(const std::string& path, const std::string& body, const std::string& session) {
  http::Request r;
  r.method = "POST";
  r.path = path;
  r.body = body;
  r.headers["x-session-id"] = session;
  return r;
}
}  // namespace

TEST(Playground, SeedDataIsValidSql) {
  Database db;
  ASSERT_NO_THROW(db.execute(Playground::seedSql()));
  EXPECT_EQ(db.query("SELECT COUNT(*) FROM employees").rows[0][0].asInt(), 18);
  EXPECT_EQ(db.query("SELECT COUNT(*) FROM orders").rows[0][0].asInt(), 20);
}

TEST(Playground, QueryReturnsJson) {
  Playground pg({});
  auto r = pg.handle(post("/api/query", "SELECT name FROM employees WHERE id = 4", "session-aaaa"));
  EXPECT_EQ(r.status, 200);
  EXPECT_EQ(r.body.find("{\"results\":[{\"columns\":[\"name\"],\"rows\":[[\"Meera\"]]"), 0u) << r.body;
  EXPECT_NE(r.body.find("\"error\":null"), std::string::npos);
}

TEST(Playground, ErrorsAreReportedWithEarlierResults) {
  Playground pg({});
  auto r = pg.handle(post("/api/query", "SELECT 1 FROM orders LIMIT 1; SELECT * FROM missing;", "session-aaaa"));
  EXPECT_EQ(r.status, 200);
  EXPECT_NE(r.body.find("\"rows\":[[1]]"), std::string::npos) << r.body;
  EXPECT_NE(r.body.find("\"error\":\"no such table: missing\""), std::string::npos) << r.body;
}

TEST(Playground, SessionsAreIsolatedAndResettable) {
  Playground pg({});
  pg.handle(post("/api/query", "DELETE FROM employees", "visitor-one"));
  auto mine = pg.handle(post("/api/query", "SELECT COUNT(*) FROM employees", "visitor-one"));
  auto theirs = pg.handle(post("/api/query", "SELECT COUNT(*) FROM employees", "visitor-two"));
  EXPECT_NE(mine.body.find("[[0]]"), std::string::npos);
  EXPECT_NE(theirs.body.find("[[18]]"), std::string::npos);
  pg.handle(post("/api/reset", "", "visitor-one"));
  auto after = pg.handle(post("/api/query", "SELECT COUNT(*) FROM employees", "visitor-one"));
  EXPECT_NE(after.body.find("[[18]]"), std::string::npos);
}

TEST(Playground, EvictsLeastRecentlyUsedSession) {
  PlaygroundOptions o;
  o.maxSessions = 2;
  Playground pg(o);
  pg.handle(post("/api/query", "SELECT 1 FROM orders LIMIT 1", "session-1111"));
  pg.handle(post("/api/query", "SELECT 1 FROM orders LIMIT 1", "session-2222"));
  pg.handle(post("/api/query", "SELECT 1 FROM orders LIMIT 1", "session-3333"));
  EXPECT_EQ(pg.sessionCount(), 2u);
}

TEST(Playground, RejectsBadRequests) {
  Playground pg({});
  EXPECT_EQ(pg.handle(post("/api/query", "SELECT 1", "bad id!")).status, 400);
  EXPECT_EQ(pg.handle(post("/api/query", "   ", "session-aaaa")).status, 400);
  http::Request get;
  get.method = "GET";
  get.path = "/api/query";
  EXPECT_EQ(pg.handle(get).status, 405);
  get.path = "/nope";
  EXPECT_EQ(pg.handle(get).status, 404);
}

TEST(Playground, SizeAndRowLimits) {
  PlaygroundOptions o;
  o.maxResultRows = 5;
  o.maxPagesPerSession = 64;
  Playground pg(o);
  auto r = pg.handle(post("/api/query", "SELECT * FROM orders", "session-aaaa"));
  EXPECT_NE(r.body.find("\"truncated\":true"), std::string::npos);
  std::string big = "CREATE TABLE junk (s TEXT);";
  for (int i = 0; i < 200; ++i) big += "INSERT INTO junk VALUES ('" + std::string(3000, 'x') + "');";
  auto full = pg.handle(post("/api/query", big, "session-aaaa"));
  EXPECT_NE(full.body.find("database size limit reached"), std::string::npos);
}
