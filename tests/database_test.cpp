#include <gtest/gtest.h>

#include "database.h"
#include "parser.h"

using namespace qc;

namespace {

// Runs a query and returns its rows rendered as strings, e.g. {"1|alice", "2|bob"}.
std::vector<std::string> rows(Database& db, const std::string& sql) {
  std::vector<std::string> out;
  for (const Row& r : db.query(sql).rows) {
    std::string line;
    for (size_t i = 0; i < r.size(); ++i) line += (i ? "|" : "") + r[i].toString();
    out.push_back(line);
  }
  return out;
}

class DatabaseTest : public ::testing::Test {
 protected:
  void SetUp() override {
    db.execute(
        "CREATE TABLE emp (id INTEGER PRIMARY KEY, name TEXT NOT NULL, dept TEXT, salary REAL);"
        "INSERT INTO emp VALUES (1, 'asha', 'eng', 120.0), (2, 'bilal', 'eng', 100.0),"
        "  (3, 'chen', 'sales', 80.0), (4, 'dia', 'sales', NULL), (5, 'eli', 'hr', 70.0);");
  }
  Database db;
};

}  // namespace

TEST_F(DatabaseTest, SelectStarAndProjection) {
  auto r = db.query("SELECT * FROM emp WHERE id = 1");
  EXPECT_EQ(r.columns, (std::vector<std::string>{"id", "name", "dept", "salary"}));
  EXPECT_EQ(rows(db, "SELECT name, salary * 2 AS double_pay FROM emp WHERE id = 2"),
            std::vector<std::string>{"bilal|200.0"});
  EXPECT_EQ(db.query("SELECT salary * 2 FROM emp WHERE id = 2").columns[0], "salary * 2");
}

TEST_F(DatabaseTest, WhereWithNullSemantics) {
  // NULL salary is neither > 75 nor <= 75.
  EXPECT_EQ(rows(db, "SELECT id FROM emp WHERE salary > 75 ORDER BY id"),
            (std::vector<std::string>{"1", "2", "3"}));
  EXPECT_EQ(rows(db, "SELECT id FROM emp WHERE NOT salary > 75"), std::vector<std::string>{"5"});
  EXPECT_EQ(rows(db, "SELECT id FROM emp WHERE salary IS NULL"), std::vector<std::string>{"4"});
  EXPECT_EQ(rows(db, "SELECT id FROM emp WHERE salary IS NULL OR dept = 'hr' ORDER BY id"),
            (std::vector<std::string>{"4", "5"}));
}

TEST_F(DatabaseTest, OrderByLimitOffset) {
  EXPECT_EQ(rows(db, "SELECT name FROM emp ORDER BY salary DESC LIMIT 2"),
            (std::vector<std::string>{"asha", "bilal"}));
  EXPECT_EQ(rows(db, "SELECT name FROM emp ORDER BY dept, name DESC LIMIT 2 OFFSET 1"),
            (std::vector<std::string>{"asha", "eli"}));
  EXPECT_EQ(rows(db, "SELECT name, salary FROM emp ORDER BY 2 LIMIT 1"),  // NULL sorts first
            std::vector<std::string>{"dia|NULL"});
}

TEST_F(DatabaseTest, Aggregates) {
  EXPECT_EQ(rows(db, "SELECT COUNT(*), COUNT(salary), SUM(salary), MIN(salary), MAX(name) FROM emp"),
            std::vector<std::string>{"5|4|370.0|70.0|eli"});
  EXPECT_EQ(rows(db, "SELECT AVG(salary) FROM emp WHERE dept = 'eng'"), std::vector<std::string>{"110.0"});
  EXPECT_EQ(rows(db, "SELECT COUNT(*), SUM(salary) FROM emp WHERE id > 100"),
            std::vector<std::string>{"0|NULL"});
  EXPECT_EQ(rows(db, "SELECT SUM(id) FROM emp"), std::vector<std::string>{"15"});  // stays INTEGER
}

TEST_F(DatabaseTest, GroupBy) {
  EXPECT_EQ(rows(db, "SELECT dept, COUNT(*) AS n, SUM(salary) FROM emp GROUP BY dept ORDER BY n DESC, dept"),
            (std::vector<std::string>{"eng|2|220.0", "sales|2|80.0", "hr|1|70.0"}));
  EXPECT_THROW(db.query("SELECT dept, COUNT(*) FROM emp GROUP BY dept ORDER BY salary"), DbError);
}

TEST_F(DatabaseTest, UpdateAndDelete) {
  auto r = db.query("UPDATE emp SET salary = salary + 10, dept = 'eng' WHERE dept = 'sales'");
  EXPECT_EQ(r.rowsAffected, 2);
  EXPECT_EQ(rows(db, "SELECT id, salary FROM emp WHERE dept = 'eng' ORDER BY id"),
            (std::vector<std::string>{"1|120.0", "2|100.0", "3|90.0", "4|NULL"}));
  EXPECT_EQ(db.query("DELETE FROM emp WHERE salary IS NULL OR salary < 95").rowsAffected, 3);
  EXPECT_EQ(rows(db, "SELECT id FROM emp ORDER BY id"), (std::vector<std::string>{"1", "2"}));
  EXPECT_EQ(db.query("DELETE FROM emp").rowsAffected, 2);
  EXPECT_EQ(rows(db, "SELECT COUNT(*) FROM emp"), std::vector<std::string>{"0"});
}

TEST_F(DatabaseTest, UpdateGrowsRowAndKeepsIndexInSync) {
  db.query("UPDATE emp SET name = 'a much much longer name than before' WHERE id = 3");
  EXPECT_EQ(rows(db, "SELECT name FROM emp WHERE id = 3"),
            std::vector<std::string>{"a much much longer name than before"});
}

TEST_F(DatabaseTest, PrimaryKeySwapAndUniqueness) {
  db.query("UPDATE emp SET id = 3 - id WHERE id <= 2");  // swap 1 <-> 2
  EXPECT_EQ(rows(db, "SELECT name FROM emp WHERE id = 1"), std::vector<std::string>{"bilal"});
  EXPECT_EQ(rows(db, "SELECT name FROM emp WHERE id = 2"), std::vector<std::string>{"asha"});
  EXPECT_THROW(db.query("UPDATE emp SET id = 5 WHERE id = 4"), DbError);
  EXPECT_THROW(db.query("UPDATE emp SET id = 9"), DbError);  // all rows -> same key
  EXPECT_THROW(db.query("INSERT INTO emp VALUES (5, 'dup', 'x', 1.0)"), DbError);
  // A failing multi-row INSERT is all-or-nothing.
  EXPECT_THROW(db.query("INSERT INTO emp VALUES (10, 'ok', 'x', 1.0), (10, 'dup', 'x', 1.0)"), DbError);
  EXPECT_EQ(rows(db, "SELECT COUNT(*) FROM emp"), std::vector<std::string>{"5"});
}

TEST_F(DatabaseTest, Constraints) {
  EXPECT_THROW(db.query("INSERT INTO emp (id, dept) VALUES (9, 'x')"), DbError);   // name NOT NULL
  EXPECT_THROW(db.query("INSERT INTO emp VALUES (NULL, 'x', 'x', 1.0)"), DbError);  // PK NULL
  EXPECT_THROW(db.query("INSERT INTO emp VALUES ('nine', 'x', 'x', 1.0)"), DbError);
  EXPECT_THROW(db.query("INSERT INTO emp VALUES (9, 'x')"), DbError);  // wrong arity
  db.query("INSERT INTO emp (name, id) VALUES ('zed', 9)");            // column list, any order
  EXPECT_EQ(rows(db, "SELECT name, dept FROM emp WHERE id = 9"), std::vector<std::string>{"zed|NULL"});
  db.query("INSERT INTO emp VALUES (10, 'int salary', NULL, 50)");  // INTEGER coerced to REAL
  EXPECT_EQ(rows(db, "SELECT salary FROM emp WHERE id = 10"), std::vector<std::string>{"50.0"});
}

TEST_F(DatabaseTest, Errors) {
  EXPECT_THROW(db.query("SELECT * FROM nope"), DbError);
  EXPECT_THROW(db.query("SELECT nope FROM emp"), DbError);
  EXPECT_THROW(db.query("SELECT 1 / 0 FROM emp"), DbError);
  EXPECT_THROW(db.query("SELECT name + 1 FROM emp"), DbError);
  EXPECT_THROW(db.query("CREATE TABLE emp (a INTEGER)"), DbError);
  EXPECT_THROW(db.query("CREATE TABLE t (a TEXT PRIMARY KEY)"), DbError);
  EXPECT_THROW(db.query("CREATE TABLE t (a INTEGER, A TEXT)"), DbError);
  EXPECT_NO_THROW(db.query("CREATE TABLE IF NOT EXISTS emp (a INTEGER)"));
  EXPECT_NO_THROW(db.query("DROP TABLE IF EXISTS nope"));
}

TEST_F(DatabaseTest, ExplainShowsIndexUsage) {
  auto plan = [&](const std::string& sql) { return db.query("EXPLAIN " + sql).rows[0][0].toString(); };
  EXPECT_EQ(plan("SELECT * FROM emp WHERE id = 3"),
            "SEARCH TABLE emp USING PRIMARY KEY INDEX (id = 3)");
  EXPECT_EQ(plan("SELECT * FROM emp WHERE id > 1 AND id <= 4 AND dept = 'eng'"),
            "SEARCH TABLE emp USING PRIMARY KEY INDEX (id > 1 AND id <= 4)");
  EXPECT_EQ(plan("SELECT * FROM emp WHERE 2 < id"), "SEARCH TABLE emp USING PRIMARY KEY INDEX (id > 2)");
  EXPECT_EQ(plan("SELECT * FROM emp WHERE dept = 'eng'"), "SCAN TABLE emp (full table scan)");
  EXPECT_EQ(plan("SELECT * FROM emp WHERE id = 1 OR id = 2"), "SCAN TABLE emp (full table scan)");
  EXPECT_EQ(plan("DELETE FROM emp WHERE id = 1 AND id = 2"),
            "NO ROWS (WHERE clause on id can never be true)");
}

TEST_F(DatabaseTest, IndexAndScanAgree) {
  // The same predicate answered through the index and through a full scan
  // (by hiding the key behind arithmetic) must return the same rows.
  for (int i = 6; i < 600; ++i)
    db.query("INSERT INTO emp VALUES (" + std::to_string(i * 3) + ", 'n', 'd', 1.0)");
  for (std::string cond : {"id = 300", "id > 1500", "id >= 30 AND id < 90", "id < 4", "id > 10 AND id < 5"}) {
    std::string scanCond = cond;
    for (size_t p = 0; (p = scanCond.find("id", p)) != std::string::npos; p += 6) scanCond.replace(p, 2, "id + 0");
    EXPECT_EQ(rows(db, "SELECT id FROM emp WHERE " + cond + " ORDER BY id"),
              rows(db, "SELECT id FROM emp WHERE " + scanCond + " ORDER BY id"))
        << cond;
  }
}

TEST_F(DatabaseTest, DropTableReusesPages) {
  for (int i = 6; i < 2000; ++i) db.query("INSERT INTO emp VALUES (" + std::to_string(i) + ", 'n', 'd', 1.0)");
  uint32_t before = db.pager().pageCount();
  db.query("DROP TABLE emp");
  EXPECT_THROW(db.query("SELECT * FROM emp"), DbError);
  db.execute("CREATE TABLE emp2 (id INTEGER PRIMARY KEY, v TEXT)");
  for (int i = 0; i < 1500; ++i) db.query("INSERT INTO emp2 VALUES (" + std::to_string(i) + ", 'x')");
  EXPECT_EQ(db.pager().pageCount(), before);  // freed pages were recycled, file did not grow
}

TEST(Database, TableWithoutPrimaryKey) {
  Database db;
  db.execute("CREATE TABLE log (msg TEXT, level INTEGER); INSERT INTO log VALUES ('a', 1), ('b', 2), ('a', 3);");
  EXPECT_EQ(rows(db, "SELECT msg, SUM(level) FROM log GROUP BY msg"),
            (std::vector<std::string>{"a|4", "b|2"}));
  EXPECT_EQ(db.query("EXPLAIN SELECT * FROM log WHERE level = 1").rows[0][0].toString(),
            "SCAN TABLE log (full table scan)");
}

TEST(Database, ResultRowLimit) {
  DatabaseOptions opts;
  opts.maxResultRows = 3;
  Database db("", opts);
  db.execute("CREATE TABLE t (a INTEGER); INSERT INTO t VALUES (1),(2),(3),(4),(5);");
  auto r = db.query("SELECT * FROM t");
  EXPECT_EQ(r.rows.size(), 3u);
  EXPECT_TRUE(r.truncated);
}
