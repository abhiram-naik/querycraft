#include <gtest/gtest.h>

#include "parser.h"

using namespace qc;

TEST(Parser, CreateTable) {
  auto s = parseSql("CREATE TABLE IF NOT EXISTS users (id INTEGER PRIMARY KEY, name VARCHAR(40) NOT NULL, score REAL)");
  ASSERT_EQ(s.size(), 1u);
  auto& c = std::get<CreateTableStmt>(s[0].body);
  EXPECT_TRUE(c.ifNotExists);
  EXPECT_EQ(c.table, "users");
  ASSERT_EQ(c.columns.size(), 3u);
  EXPECT_TRUE(c.columns[0].primaryKey);
  EXPECT_EQ(c.columns[1].type, Type::Text);
  EXPECT_TRUE(c.columns[1].notNull);
  EXPECT_EQ(c.columns[2].type, Type::Real);
}

TEST(Parser, InsertMultipleRows) {
  auto s = parseSql("INSERT INTO t (a, b) VALUES (1, 'x'), (-2, NULL)");
  auto& i = std::get<InsertStmt>(s[0].body);
  EXPECT_EQ(i.columns.size(), 2u);
  ASSERT_EQ(i.rows.size(), 2u);
  EXPECT_EQ(i.rows[1][0]->kind, Expr::Kind::Literal);  // -2 folded into a literal
  EXPECT_EQ(i.rows[1][0]->literal.asInt(), -2);
  EXPECT_TRUE(i.rows[1][1]->literal.isNull());
}

TEST(Parser, OperatorPrecedence) {
  auto s = parseSql("SELECT * FROM t WHERE a = 1 OR b = 2 AND NOT c + 2 * 3 > 4");
  auto& sel = std::get<SelectStmt>(s[0].body);
  // OR binds loosest, then AND, then NOT, then comparison, then + and *.
  EXPECT_EQ(exprToString(*sel.where), "a = 1 OR b = 2 AND NOT c + 2 * 3 > 4");
  EXPECT_EQ(sel.where->op, "OR");
  EXPECT_EQ(sel.where->rhs->op, "AND");
  EXPECT_EQ(sel.where->rhs->rhs->op, "NOT");
  EXPECT_EQ(sel.where->rhs->rhs->lhs->op, ">");
  EXPECT_EQ(sel.where->rhs->rhs->lhs->lhs->op, "+");
  EXPECT_EQ(sel.where->rhs->rhs->lhs->lhs->rhs->op, "*");
}

TEST(Parser, SelectClauses) {
  auto s = parseSql(
      "SELECT dept, COUNT(*) AS n, AVG(salary) avg_sal FROM emp WHERE salary IS NOT NULL "
      "GROUP BY dept ORDER BY n DESC, dept LIMIT 5 OFFSET 2");
  auto& sel = std::get<SelectStmt>(s[0].body);
  ASSERT_EQ(sel.items.size(), 3u);
  EXPECT_EQ(sel.items[1].expr->kind, Expr::Kind::Aggregate);
  EXPECT_EQ(sel.items[1].alias, "n");
  EXPECT_EQ(sel.items[2].alias, "avg_sal");
  EXPECT_EQ(sel.where->kind, Expr::Kind::IsNull);
  EXPECT_TRUE(sel.where->negated);
  EXPECT_EQ(sel.groupBy.size(), 1u);
  ASSERT_EQ(sel.orderBy.size(), 2u);
  EXPECT_TRUE(sel.orderBy[0].desc);
  EXPECT_FALSE(sel.orderBy[1].desc);
  EXPECT_EQ(*sel.limit, 5);
  EXPECT_EQ(sel.offset, 2);
}

TEST(Parser, UpdateDeleteExplainAndScripts) {
  auto s = parseSql("UPDATE t SET a = a + 1, b = 'x' WHERE id = 3; DELETE FROM t; EXPLAIN SELECT * FROM t;");
  ASSERT_EQ(s.size(), 3u);
  EXPECT_EQ(std::get<UpdateStmt>(s[0].body).assignments.size(), 2u);
  EXPECT_EQ(std::get<DeleteStmt>(s[1].body).where, nullptr);
  EXPECT_TRUE(s[2].explain);
}

TEST(Parser, KeywordsAreCaseInsensitive) {
  EXPECT_NO_THROW(parseSql("select * from t where a is null order by a desc limit 1"));
}

TEST(Parser, SyntaxErrors) {
  EXPECT_THROW(parseSql("SELECT FROM t"), DbError);
  EXPECT_THROW(parseSql("SELECT * FROM"), DbError);
  EXPECT_THROW(parseSql("CREATE TABLE t (a BLOB)"), DbError);
  EXPECT_THROW(parseSql("INSERT INTO t VALUES (1"), DbError);
  EXPECT_THROW(parseSql("SELECT * FROM t WHERE SUM(a) > 1"), DbError);  // aggregate in WHERE
  EXPECT_THROW(parseSql("SELECT * FROM t LIMIT -1"), DbError);
  EXPECT_THROW(parseSql("SELECT * FROM t SELECT"), DbError);
  EXPECT_THROW(parseSql("FROBNICATE"), DbError);
  try {
    parseSql("SELECT * FORM t");
    FAIL();
  } catch (const DbError& e) {
    EXPECT_NE(std::string(e.what()).find("position"), std::string::npos);
  }
}
