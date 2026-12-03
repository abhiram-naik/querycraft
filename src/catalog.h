// catalog.h - table schemas, persisted in a chain of pages.
#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "ast.h"
#include "pager.h"

namespace qc {

struct TableInfo {
  std::string name;
  std::vector<ColumnDef> columns;
  PageId heapFirst = kNoPage;
  PageId heapLast = kNoPage;
  PageId indexRoot = kNoPage;  // B+tree on the INTEGER PRIMARY KEY, if any

  // Index of the primary-key column, or -1.
  int primaryKey() const;
  // Case-insensitive column lookup; -1 if missing.
  int findColumn(const std::string& name) const;
};

class Catalog {
 public:
  explicit Catalog(Pager& pager);

  TableInfo* find(const std::string& name);  // case-insensitive, nullptr if missing
  TableInfo& add(TableInfo info);
  void remove(const std::string& name);
  std::vector<std::string> tableNames() const;

  // Serialises every schema into a fresh page chain and frees the old one.
  void save();

 private:
  void load();

  Pager& pager_;
  std::map<std::string, TableInfo> tables_;  // key: lower-cased name
};

// Lower-cases ASCII letters (identifiers are case-insensitive).
std::string lower(std::string s);

}  // namespace qc
