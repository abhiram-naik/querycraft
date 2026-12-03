#include "database.h"

#include "parser.h"

namespace qc {

Database::Database(const std::string& path, DatabaseOptions options)
    : pager_(std::make_unique<Pager>(path)), options_(options) {
  pager_->setMaxPages(options.maxPages);
  catalog_ = std::make_unique<Catalog>(*pager_);
}

std::vector<QueryResult> Database::execute(const std::string& sql) {
  std::vector<Statement> statements = parseSql(sql);  // parse everything first
  std::vector<QueryResult> results;
  Executor exec(*pager_, *catalog_, ExecOptions{options_.maxResultRows});
  for (Statement& st : statements) {
    bool writes = !st.explain && !std::holds_alternative<SelectStmt>(st.body);
    results.push_back(exec.execute(st));
    if (writes) {
      catalog_->save();
      pager_->flush();
    }
  }
  return results;
}

std::vector<QueryResult> Database::execute(const std::string& sql, std::string& error) {
  error.clear();
  std::vector<QueryResult> results;
  std::vector<Statement> statements;
  try {
    statements = parseSql(sql);
  } catch (const DbError& e) {
    error = e.what();
    return results;
  }
  Executor exec(*pager_, *catalog_, ExecOptions{options_.maxResultRows});
  for (Statement& st : statements) {
    try {
      bool writes = !st.explain && !std::holds_alternative<SelectStmt>(st.body);
      results.push_back(exec.execute(st));
      if (writes) {
        catalog_->save();
        pager_->flush();
      }
    } catch (const DbError& e) {
      error = e.what();
      break;
    }
  }
  return results;
}

QueryResult Database::query(const std::string& sql) {
  auto results = execute(sql);
  if (results.empty()) return {};
  return std::move(results.back());
}

std::string Database::schemaSql(const std::string& table) {
  TableInfo* t = catalog_->find(table);
  if (!t) throw DbError("no such table: " + table);
  std::string out = "CREATE TABLE " + t->name + " (";
  for (size_t i = 0; i < t->columns.size(); ++i) {
    const ColumnDef& c = t->columns[i];
    out += (i ? ", " : "") + c.name + " " + typeName(c.type);
    if (c.primaryKey) out += " PRIMARY KEY";
    if (c.notNull) out += " NOT NULL";
  }
  return out + ");";
}

}  // namespace qc
