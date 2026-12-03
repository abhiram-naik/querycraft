// executor.h - runs parsed statements against the storage layer.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "ast.h"
#include "catalog.h"
#include "pager.h"

namespace qc {

struct QueryResult {
  std::vector<std::string> columns;  // empty for statements that return no rows
  std::vector<Row> rows;
  std::string message;               // e.g. "3 rows inserted"
  int64_t rowsAffected = 0;
  bool truncated = false;            // result was cut at ExecOptions::maxResultRows
  bool hasRows() const { return !columns.empty(); }
};

struct ExecOptions {
  size_t maxResultRows = 0;  // 0 = unlimited
};

// How a statement will read its table. Chosen from the WHERE clause:
// predicates on the INTEGER PRIMARY KEY (=, <, <=, >, >=, combined with AND)
// become a B+tree lookup or range scan; anything else is a full scan.
// The full WHERE is still evaluated on every candidate row, so the access
// path only has to return a superset of the matching rows.
struct AccessPath {
  enum class Kind { FullScan, IndexLookup, IndexRange, Empty };
  Kind kind = Kind::FullScan;
  int64_t point = 0;
  std::optional<int64_t> lo, hi;
  bool loInclusive = true, hiInclusive = true;
  std::string describe(const TableInfo& t) const;
};

class Executor {
 public:
  Executor(Pager& pager, Catalog& catalog, ExecOptions options = {})
      : pager_(pager), catalog_(catalog), options_(options) {}

  QueryResult execute(Statement& stmt);

  // Exposed for unit tests.
  static AccessPath chooseAccessPath(const TableInfo& t, const Expr* where);

 private:
  QueryResult createTable(CreateTableStmt& s);
  QueryResult dropTable(DropTableStmt& s);
  QueryResult insert(InsertStmt& s);
  QueryResult select(SelectStmt& s, bool explain);
  QueryResult update(UpdateStmt& s, bool explain);
  QueryResult remove(DeleteStmt& s, bool explain);

  TableInfo& table(const std::string& name);
  // Calls fn(rowId, row) for every row satisfying `where`.
  template <typename Fn>
  void forEachMatch(TableInfo& t, const Expr* where, Fn fn);
  Value coerce(const Value& v, const TableInfo& t, int col);

  Pager& pager_;
  Catalog& catalog_;
  ExecOptions options_;
};

// Expression helpers (also used by tests).
void bindExpr(Expr& e, const TableInfo* table);
Value evalExpr(const Expr& e, const Row& row);
bool isTrue(const Value& v);

}  // namespace qc
