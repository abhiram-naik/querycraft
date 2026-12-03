// database.h - public entry point: open a file, run SQL, get results.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "catalog.h"
#include "executor.h"
#include "pager.h"

namespace qc {

struct DatabaseOptions {
  uint32_t maxPages = 0;       // 0 = unlimited (see Pager::setMaxPages)
  size_t maxResultRows = 0;    // 0 = unlimited
};

class Database {
 public:
  // Empty path = in-memory database.
  explicit Database(const std::string& path = "", DatabaseOptions options = {});

  // Runs every statement in `sql` in order and returns one result per
  // statement. Stops at (and throws) the first error; statements before it
  // stay applied. Each write statement is flushed to disk before the next runs.
  std::vector<QueryResult> execute(const std::string& sql);

  // Same, but instead of throwing, stops at the first error, stores its
  // message in `error` and returns the results of the statements before it.
  std::vector<QueryResult> execute(const std::string& sql, std::string& error);

  // Convenience for a single statement; returns the last statement's result.
  QueryResult query(const std::string& sql);

  std::vector<std::string> tableNames() const { return catalog_->tableNames(); }
  // CREATE TABLE statement text for `table` (throws if it doesn't exist).
  std::string schemaSql(const std::string& table);

  Pager& pager() { return *pager_; }

 private:
  std::unique_ptr<Pager> pager_;
  std::unique_ptr<Catalog> catalog_;
  DatabaseOptions options_;
};

}  // namespace qc
