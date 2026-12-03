// ast.h - abstract syntax tree produced by the parser.
#pragma once

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "value.h"

namespace qc {

struct Expr;
using ExprPtr = std::unique_ptr<Expr>;

struct Expr {
  enum class Kind {
    Literal,    // 42, 'abc', NULL
    Column,     // name
    Unary,      // -x, NOT x
    Binary,     // x + y, x = y, x AND y, ...
    IsNull,     // x IS [NOT] NULL
    Aggregate,  // COUNT(*), SUM(x) ... (only allowed as a top-level SELECT item)
  };

  Kind kind;
  Value literal;        // Literal
  std::string name;     // Column name, or aggregate function name (upper case)
  std::string op;       // Unary / Binary operator ("+", "=", "AND", "NOT", ...)
  ExprPtr lhs, rhs;     // operands; Aggregate argument is lhs (null for COUNT(*))
  bool negated = false; // IS NOT NULL
  int columnIndex = -1; // filled in by the binder before execution

  static ExprPtr makeLiteral(Value v) {
    auto e = std::make_unique<Expr>();
    e->kind = Kind::Literal;
    e->literal = std::move(v);
    return e;
  }
  static ExprPtr makeColumn(std::string n) {
    auto e = std::make_unique<Expr>();
    e->kind = Kind::Column;
    e->name = std::move(n);
    return e;
  }
  static ExprPtr makeUnary(std::string o, ExprPtr x) {
    auto e = std::make_unique<Expr>();
    e->kind = Kind::Unary;
    e->op = std::move(o);
    e->lhs = std::move(x);
    return e;
  }
  static ExprPtr makeBinary(std::string o, ExprPtr a, ExprPtr b) {
    auto e = std::make_unique<Expr>();
    e->kind = Kind::Binary;
    e->op = std::move(o);
    e->lhs = std::move(a);
    e->rhs = std::move(b);
    return e;
  }
};

// Renders an expression back to SQL-ish text (used for column headers and EXPLAIN).
std::string exprToString(const Expr& e);

// ------------------------------------------------------------------ statements

struct ColumnDef {
  std::string name;
  Type type = Type::Text;
  bool primaryKey = false;
  bool notNull = false;
};

struct CreateTableStmt {
  std::string table;
  std::vector<ColumnDef> columns;
  bool ifNotExists = false;
};

struct DropTableStmt {
  std::string table;
  bool ifExists = false;
};

struct InsertStmt {
  std::string table;
  std::vector<std::string> columns;            // empty = all columns in order
  std::vector<std::vector<ExprPtr>> rows;      // VALUES (...), (...)
};

struct SelectItem {
  bool star = false;   // SELECT *
  ExprPtr expr;        // otherwise the expression (may be an Aggregate)
  std::string alias;   // AS alias
};

struct OrderItem {
  ExprPtr expr;
  bool desc = false;
};

struct SelectStmt {
  std::vector<SelectItem> items;
  std::string table;
  ExprPtr where;
  std::vector<ExprPtr> groupBy;
  std::vector<OrderItem> orderBy;
  std::optional<int64_t> limit;
  int64_t offset = 0;
};

struct UpdateStmt {
  std::string table;
  std::vector<std::pair<std::string, ExprPtr>> assignments;
  ExprPtr where;
};

struct DeleteStmt {
  std::string table;
  ExprPtr where;
};

using StatementBody =
    std::variant<CreateTableStmt, DropTableStmt, InsertStmt, SelectStmt, UpdateStmt, DeleteStmt>;

struct Statement {
  StatementBody body;
  bool explain = false;  // EXPLAIN <stmt>: show the plan instead of running it
};

}  // namespace qc
