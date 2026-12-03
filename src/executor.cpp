#include "executor.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <map>
#include <set>
#include <unordered_set>

#include "btree.h"
#include "table_heap.h"

namespace qc {

// =================================================================== expressions

void bindExpr(Expr& e, const TableInfo* t) {
  switch (e.kind) {
    case Expr::Kind::Literal: return;
    case Expr::Kind::Column: {
      if (!t) throw DbError("column reference '" + e.name + "' is not allowed here");
      e.columnIndex = t->findColumn(e.name);
      if (e.columnIndex < 0) throw DbError("no such column: " + e.name);
      return;
    }
    case Expr::Kind::Aggregate:
    case Expr::Kind::Unary:
    case Expr::Kind::IsNull:
      if (e.lhs) bindExpr(*e.lhs, t);
      return;
    case Expr::Kind::Binary:
      bindExpr(*e.lhs, t);
      bindExpr(*e.rhs, t);
      return;
  }
}

bool isTrue(const Value& v) {
  switch (v.type()) {
    case Type::Null: return false;
    case Type::Integer: return v.asInt() != 0;
    case Type::Real: return v.asReal() != 0.0;
    case Type::Text: throw DbError("a TEXT value cannot be used as a condition");
  }
  return false;
}

namespace {

// SQL three-valued logic: returns 1 (true), 0 (false) or -1 (unknown/NULL).
int truth(const Value& v) { return v.isNull() ? -1 : (isTrue(v) ? 1 : 0); }
Value fromTruth(int t) { return t < 0 ? Value::null() : Value::integer(t); }

Value arithmetic(const std::string& op, const Value& a, const Value& b) {
  if (a.isNull() || b.isNull()) return Value::null();
  if (!a.isNumeric() || !b.isNumeric())
    throw DbError("cannot apply '" + op + "' to " + typeName(a.type()) + " and " + typeName(b.type()));
  if (a.type() == Type::Integer && b.type() == Type::Integer) {
    int64_t x = a.asInt(), y = b.asInt(), r = 0;
    bool overflow = false;
    if (op == "+") overflow = __builtin_add_overflow(x, y, &r);
    else if (op == "-") overflow = __builtin_sub_overflow(x, y, &r);
    else if (op == "*") overflow = __builtin_mul_overflow(x, y, &r);
    else {
      if (y == 0) throw DbError("division by zero");
      if (x == INT64_MIN && y == -1) overflow = true;
      else r = op == "/" ? x / y : x % y;
    }
    if (overflow) throw DbError("integer overflow");
    return Value::integer(r);
  }
  double x = a.toDouble(), y = b.toDouble();
  if (op == "+") return Value::real(x + y);
  if (op == "-") return Value::real(x - y);
  if (op == "*") return Value::real(x * y);
  if (y == 0.0) throw DbError("division by zero");
  if (op == "/") return Value::real(x / y);
  return Value::real(std::fmod(x, y));
}

}  // namespace

Value evalExpr(const Expr& e, const Row& row) {
  switch (e.kind) {
    case Expr::Kind::Literal: return e.literal;
    case Expr::Kind::Column: return row.at(static_cast<size_t>(e.columnIndex));
    case Expr::Kind::IsNull: {
      bool isNull = evalExpr(*e.lhs, row).isNull();
      return Value::integer(isNull != e.negated ? 1 : 0);
    }
    case Expr::Kind::Unary: {
      Value v = evalExpr(*e.lhs, row);
      if (e.op == "NOT") {
        int t = truth(v);
        return fromTruth(t < 0 ? -1 : 1 - t);
      }
      if (v.isNull()) return v;
      if (v.type() == Type::Integer) {
        if (v.asInt() == INT64_MIN) throw DbError("integer overflow");
        return Value::integer(-v.asInt());
      }
      if (v.type() == Type::Real) return Value::real(-v.asReal());
      throw DbError("cannot negate a TEXT value");
    }
    case Expr::Kind::Binary: {
      if (e.op == "AND") {
        int l = truth(evalExpr(*e.lhs, row));
        if (l == 0) return Value::integer(0);  // short-circuit
        int r = truth(evalExpr(*e.rhs, row));
        if (r == 0) return Value::integer(0);
        return fromTruth(l < 0 || r < 0 ? -1 : 1);
      }
      if (e.op == "OR") {
        int l = truth(evalExpr(*e.lhs, row));
        if (l == 1) return Value::integer(1);
        int r = truth(evalExpr(*e.rhs, row));
        if (r == 1) return Value::integer(1);
        return fromTruth(l < 0 || r < 0 ? -1 : 0);
      }
      Value a = evalExpr(*e.lhs, row);
      Value b = evalExpr(*e.rhs, row);
      const std::string& op = e.op;
      if (op == "+" || op == "-" || op == "*" || op == "/" || op == "%") return arithmetic(op, a, b);
      if (a.isNull() || b.isNull()) return Value::null();  // comparisons with NULL are unknown
      int c = a.compare(b);
      bool r = op == "=" ? c == 0 : op == "!=" ? c != 0 : op == "<" ? c < 0
             : op == "<=" ? c <= 0 : op == ">" ? c > 0 : c >= 0;
      return Value::integer(r ? 1 : 0);
    }
    case Expr::Kind::Aggregate: throw DbError("aggregate used outside of SELECT list");
  }
  return Value::null();
}

// =================================================================== planning

namespace {

void collectConjuncts(const Expr* e, std::vector<const Expr*>& out) {
  if (!e) return;
  if (e->kind == Expr::Kind::Binary && e->op == "AND") {
    collectConjuncts(e->lhs.get(), out);
    collectConjuncts(e->rhs.get(), out);
  } else {
    out.push_back(e);
  }
}

std::string flipOp(const std::string& op) {
  if (op == "<") return ">";
  if (op == "<=") return ">=";
  if (op == ">") return "<";
  if (op == ">=") return "<=";
  return op;
}

}  // namespace

std::string AccessPath::describe(const TableInfo& t) const {
  int pk = t.primaryKey();
  std::string key = pk >= 0 ? t.columns[static_cast<size_t>(pk)].name : "";
  switch (kind) {
    case Kind::FullScan: return "SCAN TABLE " + t.name + " (full table scan)";
    case Kind::Empty: return "NO ROWS (WHERE clause on " + key + " can never be true)";
    case Kind::IndexLookup:
      return "SEARCH TABLE " + t.name + " USING PRIMARY KEY INDEX (" + key + " = " +
             std::to_string(point) + ")";
    case Kind::IndexRange: {
      std::string r;
      if (lo) r += key + (loInclusive ? " >= " : " > ") + std::to_string(*lo);
      if (hi) r += std::string(lo ? " AND " : "") + key + (hiInclusive ? " <= " : " < ") + std::to_string(*hi);
      return "SEARCH TABLE " + t.name + " USING PRIMARY KEY INDEX (" + r + ")";
    }
  }
  return "";
}

AccessPath Executor::chooseAccessPath(const TableInfo& t, const Expr* where) {
  AccessPath path;
  int pk = t.primaryKey();
  if (pk < 0 || t.indexRoot == kNoPage || !where) return path;

  std::vector<const Expr*> conjuncts;
  collectConjuncts(where, conjuncts);
  std::optional<int64_t> point;
  bool contradiction = false;
  bool usedIndex = false;

  for (const Expr* c : conjuncts) {
    if (c->kind != Expr::Kind::Binary) continue;
    std::string op = c->op;
    if (op != "=" && op != "<" && op != "<=" && op != ">" && op != ">=") continue;
    const Expr* col = c->lhs.get();
    const Expr* lit = c->rhs.get();
    if (col->kind != Expr::Kind::Column) {
      std::swap(col, lit);
      op = flipOp(op);
    }
    if (col->kind != Expr::Kind::Column || col->columnIndex != pk) continue;
    if (lit->kind != Expr::Kind::Literal || lit->literal.type() != Type::Integer) continue;
    int64_t v = lit->literal.asInt();
    usedIndex = true;
    if (op == "=") {
      if (point && *point != v) contradiction = true;
      point = v;
    } else if (op == ">" || op == ">=") {
      bool incl = op == ">=";
      if (!path.lo || v > *path.lo || (v == *path.lo && !incl)) {
        path.lo = v;
        path.loInclusive = incl;
      }
    } else {
      bool incl = op == "<=";
      if (!path.hi || v < *path.hi || (v == *path.hi && !incl)) {
        path.hi = v;
        path.hiInclusive = incl;
      }
    }
  }
  if (!usedIndex) return path;

  auto inRange = [&](int64_t v) {
    if (path.lo && (v < *path.lo || (v == *path.lo && !path.loInclusive))) return false;
    if (path.hi && (v > *path.hi || (v == *path.hi && !path.hiInclusive))) return false;
    return true;
  };
  if (contradiction || (point && !inRange(*point))) {
    path.kind = AccessPath::Kind::Empty;
  } else if (point) {
    path.kind = AccessPath::Kind::IndexLookup;
    path.point = *point;
  } else if (path.lo && path.hi &&
             (*path.lo > *path.hi ||
              (*path.lo == *path.hi && !(path.loInclusive && path.hiInclusive)))) {
    path.kind = AccessPath::Kind::Empty;
  } else {
    path.kind = AccessPath::Kind::IndexRange;
  }
  return path;
}

template <typename Fn>
void Executor::forEachMatch(TableInfo& t, const Expr* where, Fn fn) {
  AccessPath path = chooseAccessPath(t, where);
  TableHeap heap(pager_, t.heapFirst, t.heapLast);
  auto visit = [&](RowId rid, const Row& row) {
    if (!where || isTrue(evalExpr(*where, row))) fn(rid, row);
  };
  switch (path.kind) {
    case AccessPath::Kind::Empty: return;
    case AccessPath::Kind::FullScan:
      heap.scan([&](RowId rid, std::string_view bytes) {
        visit(rid, decodeRow(bytes));
        return true;
      });
      return;
    case AccessPath::Kind::IndexLookup: {
      BPlusTree tree(pager_, t.indexRoot);
      if (auto rid = tree.find(path.point)) {
        auto bytes = heap.get(*rid);
        if (!bytes) throw DbError("index points at a missing row (corrupt database)");
        visit(*rid, decodeRow(*bytes));
      }
      return;
    }
    case AccessPath::Kind::IndexRange: {
      BPlusTree tree(pager_, t.indexRoot);
      std::vector<RowId> rids;  // collect first: rows are visited in key order
      tree.scan(path.lo, path.loInclusive, path.hi, path.hiInclusive, [&](int64_t, uint64_t rid) {
        rids.push_back(rid);
        return true;
      });
      for (RowId rid : rids) {
        auto bytes = heap.get(rid);
        if (!bytes) throw DbError("index points at a missing row (corrupt database)");
        visit(rid, decodeRow(*bytes));
      }
      return;
    }
  }
}

// =================================================================== statements

QueryResult Executor::execute(Statement& stmt) {
  return std::visit(
      [&](auto& s) -> QueryResult {
        using T = std::decay_t<decltype(s)>;
        if constexpr (std::is_same_v<T, SelectStmt>) return select(s, stmt.explain);
        else if constexpr (std::is_same_v<T, UpdateStmt>) return update(s, stmt.explain);
        else if constexpr (std::is_same_v<T, DeleteStmt>) return remove(s, stmt.explain);
        else {
          if (stmt.explain) throw DbError("EXPLAIN supports SELECT, UPDATE and DELETE");
          if constexpr (std::is_same_v<T, CreateTableStmt>) return createTable(s);
          else if constexpr (std::is_same_v<T, DropTableStmt>) return dropTable(s);
          else return insert(s);
        }
      },
      stmt.body);
}

TableInfo& Executor::table(const std::string& name) {
  TableInfo* t = catalog_.find(name);
  if (!t) throw DbError("no such table: " + name);
  return *t;
}

Value Executor::coerce(const Value& v, const TableInfo& t, int col) {
  const ColumnDef& c = t.columns[static_cast<size_t>(col)];
  if (v.isNull()) {
    if (c.notNull || c.primaryKey) throw DbError("NOT NULL constraint failed: " + t.name + "." + c.name);
    return v;
  }
  switch (c.type) {
    case Type::Integer:
      if (v.type() == Type::Integer) return v;
      if (v.type() == Type::Real && v.asReal() == std::floor(v.asReal()) && std::fabs(v.asReal()) < 9e18)
        return Value::integer(static_cast<int64_t>(v.asReal()));
      break;
    case Type::Real:
      if (v.isNumeric()) return Value::real(v.toDouble());
      break;
    case Type::Text:
      if (v.type() == Type::Text) return v;
      break;
    case Type::Null: break;
  }
  throw DbError("type mismatch: " + t.name + "." + c.name + " is " + typeName(c.type) + " but got " +
                typeName(v.type()) + " value " + v.toString());
}

QueryResult Executor::createTable(CreateTableStmt& s) {
  QueryResult r;
  if (catalog_.find(s.table)) {
    if (s.ifNotExists) {
      r.message = "table " + s.table + " already exists, skipped";
      return r;
    }
    throw DbError("table " + s.table + " already exists");
  }
  TableInfo t;
  t.name = s.table;
  t.columns = s.columns;
  std::set<std::string> names;
  int pkCount = 0;
  for (const ColumnDef& c : t.columns) {
    if (!names.insert(lower(c.name)).second) throw DbError("duplicate column name: " + c.name);
    if (c.primaryKey) {
      ++pkCount;
      if (c.type != Type::Integer) throw DbError("PRIMARY KEY column must be INTEGER");
    }
  }
  if (pkCount > 1) throw DbError("a table can have only one PRIMARY KEY column");
  if (t.columns.size() > 1000) throw DbError("too many columns");
  t.heapFirst = t.heapLast = TableHeap::create(pager_);
  if (pkCount) t.indexRoot = BPlusTree::create(pager_);
  catalog_.add(std::move(t));
  r.message = "table " + s.table + " created";
  return r;
}

QueryResult Executor::dropTable(DropTableStmt& s) {
  QueryResult r;
  TableInfo* t = catalog_.find(s.table);
  if (!t) {
    if (s.ifExists) {
      r.message = "table " + s.table + " does not exist, skipped";
      return r;
    }
    throw DbError("no such table: " + s.table);
  }
  TableHeap(pager_, t->heapFirst, t->heapLast).destroy();
  if (t->indexRoot != kNoPage) BPlusTree(pager_, t->indexRoot).destroy();
  catalog_.remove(s.table);
  r.message = "table " + s.table + " dropped";
  return r;
}

QueryResult Executor::insert(InsertStmt& s) {
  TableInfo& t = table(s.table);
  std::vector<int> target;  // value position -> column index
  if (s.columns.empty()) {
    for (size_t i = 0; i < t.columns.size(); ++i) target.push_back(static_cast<int>(i));
  } else {
    std::set<int> seen;
    for (const std::string& name : s.columns) {
      int idx = t.findColumn(name);
      if (idx < 0) throw DbError("no such column: " + name);
      if (!seen.insert(idx).second) throw DbError("column " + name + " listed twice");
      target.push_back(idx);
    }
  }

  // Phase 1: build and validate every row, so a bad row in a multi-row
  // INSERT leaves the table untouched.
  int pk = t.primaryKey();
  std::vector<Row> rows;
  std::unordered_set<int64_t> newKeys;
  BPlusTree tree(pager_, t.indexRoot);
  for (auto& exprs : s.rows) {
    if (exprs.size() != target.size())
      throw DbError("expected " + std::to_string(target.size()) + " values but got " +
                    std::to_string(exprs.size()));
    Row row(t.columns.size());
    for (size_t i = 0; i < exprs.size(); ++i) {
      bindExpr(*exprs[i], nullptr);
      row[static_cast<size_t>(target[i])] = evalExpr(*exprs[i], {});
    }
    for (size_t c = 0; c < row.size(); ++c) row[c] = coerce(row[c], t, static_cast<int>(c));
    if (pk >= 0) {
      int64_t key = row[static_cast<size_t>(pk)].asInt();
      if (!newKeys.insert(key).second || tree.find(key))
        throw DbError("UNIQUE constraint failed: " + t.name + "." + t.columns[static_cast<size_t>(pk)].name +
                      " (duplicate key " + std::to_string(key) + ")");
    }
    rows.push_back(std::move(row));
  }

  // Phase 2: write.
  TableHeap heap(pager_, t.heapFirst, t.heapLast);
  for (const Row& row : rows) {
    RowId rid = heap.insert(encodeRow(row));
    if (pk >= 0) tree.insert(row[static_cast<size_t>(pk)].asInt(), rid);
  }
  QueryResult r;
  r.rowsAffected = static_cast<int64_t>(rows.size());
  r.message = std::to_string(rows.size()) + (rows.size() == 1 ? " row" : " rows") + " inserted";
  return r;
}

namespace {

struct Accumulator {
  int64_t count = 0;
  bool sumIsReal = false;
  int64_t intSum = 0;
  double realSum = 0;
  Value best;  // MIN / MAX
};

void accumulate(Accumulator& acc, const Expr& agg, const Row& row) {
  if (!agg.lhs) {  // COUNT(*)
    ++acc.count;
    return;
  }
  Value v = evalExpr(*agg.lhs, row);
  if (v.isNull()) return;
  ++acc.count;
  if (agg.name == "SUM" || agg.name == "AVG") {
    if (!v.isNumeric()) throw DbError(agg.name + "() of a TEXT value");
    if (v.type() == Type::Real && !acc.sumIsReal) {
      acc.sumIsReal = true;
      acc.realSum = static_cast<double>(acc.intSum);
    }
    if (acc.sumIsReal) acc.realSum += v.toDouble();
    else if (__builtin_add_overflow(acc.intSum, v.asInt(), &acc.intSum)) throw DbError("integer overflow in SUM");
  } else if (agg.name == "MIN") {
    if (acc.count == 1 || v.compare(acc.best) < 0) acc.best = v;
  } else if (agg.name == "MAX") {
    if (acc.count == 1 || v.compare(acc.best) > 0) acc.best = v;
  }
}

Value finish(const Accumulator& acc, const Expr& agg) {
  if (agg.name == "COUNT") return Value::integer(acc.count);
  if (acc.count == 0) return Value::null();
  if (agg.name == "SUM") return acc.sumIsReal ? Value::real(acc.realSum) : Value::integer(acc.intSum);
  if (agg.name == "AVG") {
    double total = acc.sumIsReal ? acc.realSum : static_cast<double>(acc.intSum);
    return Value::real(total / static_cast<double>(acc.count));
  }
  return acc.best;
}

struct OutputRow {
  Row values;
  Row sortKeys;
};

}  // namespace

QueryResult Executor::select(SelectStmt& s, bool explain) {
  TableInfo& t = table(s.table);

  // Expand '*' and bind expressions to column positions.
  std::vector<ExprPtr> starExprs;  // owns expressions created for '*'
  std::vector<Expr*> items;
  std::vector<std::string> labels;
  bool aggregate = !s.groupBy.empty();
  for (SelectItem& item : s.items) {
    if (item.star) {
      for (const ColumnDef& c : t.columns) {
        starExprs.push_back(Expr::makeColumn(c.name));
        bindExpr(*starExprs.back(), &t);
        items.push_back(starExprs.back().get());
        labels.push_back(c.name);
      }
      continue;
    }
    bindExpr(*item.expr, &t);
    if (item.expr->kind == Expr::Kind::Aggregate) aggregate = true;
    items.push_back(item.expr.get());
    labels.push_back(item.alias.empty() ? exprToString(*item.expr) : item.alias);
  }
  if (s.where) bindExpr(*s.where, &t);
  for (ExprPtr& g : s.groupBy) {
    bindExpr(*g, &t);
    if (g->kind == Expr::Kind::Aggregate) throw DbError("aggregates are not allowed in GROUP BY");
  }

  // ORDER BY terms refer to an output column (by position, alias or matching
  // text) or, for non-aggregate queries, to any expression over the table.
  std::vector<int> orderOutput(s.orderBy.size(), -1);
  for (size_t i = 0; i < s.orderBy.size(); ++i) {
    Expr& e = *s.orderBy[i].expr;
    if (e.kind == Expr::Kind::Literal && e.literal.type() == Type::Integer) {
      int64_t n = e.literal.asInt();
      if (n < 1 || n > static_cast<int64_t>(items.size()))
        throw DbError("ORDER BY position " + std::to_string(n) + " is out of range");
      orderOutput[i] = static_cast<int>(n - 1);
      continue;
    }
    std::string text = lower(exprToString(e));
    for (size_t j = 0; j < labels.size(); ++j) {
      if (lower(labels[j]) == text) {
        orderOutput[i] = static_cast<int>(j);
        break;
      }
    }
    if (orderOutput[i] < 0) {
      if (aggregate) throw DbError("ORDER BY in an aggregate query must name a selected column");
      bindExpr(e, &t);
    }
  }

  if (explain) {
    QueryResult r;
    r.columns = {"plan"};
    r.rows.push_back({Value::text(chooseAccessPath(t, s.where.get()).describe(t))});
    if (s.where) r.rows.push_back({Value::text("FILTER " + exprToString(*s.where))});
    if (aggregate) {
      std::string g = "AGGREGATE";
      if (!s.groupBy.empty()) {
        g += " GROUP BY ";
        for (size_t i = 0; i < s.groupBy.size(); ++i) g += (i ? ", " : "") + exprToString(*s.groupBy[i]);
      }
      r.rows.push_back({Value::text(g)});
    }
    if (!s.orderBy.empty()) {
      std::string o = "SORT BY ";
      for (size_t i = 0; i < s.orderBy.size(); ++i)
        o += (i ? ", " : "") + exprToString(*s.orderBy[i].expr) + (s.orderBy[i].desc ? " DESC" : "");
      r.rows.push_back({Value::text(o)});
    }
    if (s.limit) r.rows.push_back({Value::text("LIMIT " + std::to_string(*s.limit) +
                                               (s.offset ? " OFFSET " + std::to_string(s.offset) : ""))});
    return r;
  }

  std::vector<OutputRow> out;
  auto makeSortKeys = [&](OutputRow& o, const Row* source) {
    for (size_t i = 0; i < s.orderBy.size(); ++i)
      o.sortKeys.push_back(orderOutput[i] >= 0 ? o.values[static_cast<size_t>(orderOutput[i])]
                                               : evalExpr(*s.orderBy[i].expr, *source));
  };

  if (!aggregate) {
    forEachMatch(t, s.where.get(), [&](RowId, const Row& row) {
      OutputRow o;
      for (Expr* e : items) o.values.push_back(evalExpr(*e, row));
      makeSortKeys(o, &row);
      out.push_back(std::move(o));
    });
  } else {
    struct Group {
      Row firstRow;
      std::vector<Accumulator> accs;
    };
    std::map<Row, Group> groups;  // ordered by group key -> deterministic output
    forEachMatch(t, s.where.get(), [&](RowId, const Row& row) {
      Row key;
      for (ExprPtr& g : s.groupBy) key.push_back(evalExpr(*g, row));
      auto [it, fresh] = groups.try_emplace(key);
      if (fresh) {
        it->second.firstRow = row;
        it->second.accs.resize(items.size());
      }
      for (size_t i = 0; i < items.size(); ++i)
        if (items[i]->kind == Expr::Kind::Aggregate) accumulate(it->second.accs[i], *items[i], row);
    });
    if (groups.empty() && s.groupBy.empty()) {  // SELECT COUNT(*) FROM empty -> one row
      Group& g = groups[Row{}];
      g.firstRow = Row(t.columns.size());
      g.accs.resize(items.size());
    }
    for (auto& [_, g] : groups) {
      OutputRow o;
      for (size_t i = 0; i < items.size(); ++i)
        o.values.push_back(items[i]->kind == Expr::Kind::Aggregate ? finish(g.accs[i], *items[i])
                                                                   : evalExpr(*items[i], g.firstRow));
      makeSortKeys(o, nullptr);
      out.push_back(std::move(o));
    }
  }

  if (!s.orderBy.empty()) {
    std::stable_sort(out.begin(), out.end(), [&](const OutputRow& a, const OutputRow& b) {
      for (size_t i = 0; i < s.orderBy.size(); ++i) {
        int c = a.sortKeys[i].compare(b.sortKeys[i]);
        if (c != 0) return s.orderBy[i].desc ? c > 0 : c < 0;
      }
      return false;
    });
  }

  QueryResult r;
  r.columns = labels;
  size_t begin = std::min(out.size(), static_cast<size_t>(s.offset));
  size_t end = out.size();
  if (s.limit) end = std::min(end, begin + static_cast<size_t>(*s.limit));
  for (size_t i = begin; i < end; ++i) {
    if (options_.maxResultRows && r.rows.size() >= options_.maxResultRows) {
      r.truncated = true;
      break;
    }
    r.rows.push_back(std::move(out[i].values));
  }
  r.rowsAffected = static_cast<int64_t>(r.rows.size());
  return r;
}

QueryResult Executor::update(UpdateStmt& s, bool explain) {
  TableInfo& t = table(s.table);
  std::vector<std::pair<int, Expr*>> sets;
  std::set<int> seen;
  for (auto& [name, expr] : s.assignments) {
    int idx = t.findColumn(name);
    if (idx < 0) throw DbError("no such column: " + name);
    if (!seen.insert(idx).second) throw DbError("column " + name + " assigned twice");
    bindExpr(*expr, &t);
    sets.emplace_back(idx, expr.get());
  }
  if (s.where) bindExpr(*s.where, &t);
  if (explain) {
    QueryResult r;
    r.columns = {"plan"};
    r.rows.push_back({Value::text(chooseAccessPath(t, s.where.get()).describe(t))});
    if (s.where) r.rows.push_back({Value::text("FILTER " + exprToString(*s.where))});
    r.rows.push_back({Value::text("UPDATE ROWS")});
    return r;
  }

  // Phase 1: compute every new row (all SET expressions see the OLD row).
  struct Change {
    RowId rid;
    Row oldRow, newRow;
  };
  std::vector<Change> changes;
  forEachMatch(t, s.where.get(), [&](RowId rid, const Row& row) {
    Row next = row;
    for (auto& [idx, expr] : sets) next[static_cast<size_t>(idx)] = evalExpr(*expr, row);
    for (auto& [idx, expr] : sets) next[static_cast<size_t>(idx)] = coerce(next[static_cast<size_t>(idx)], t, idx);
    changes.push_back({rid, row, std::move(next)});
  });

  // Phase 2: check primary-key uniqueness against the final state.
  int pk = t.primaryKey();
  BPlusTree tree(pager_, t.indexRoot);
  if (pk >= 0) {
    std::unordered_set<int64_t> oldKeys, newKeys;
    for (const Change& c : changes) oldKeys.insert(c.oldRow[static_cast<size_t>(pk)].asInt());
    for (const Change& c : changes) {
      int64_t k = c.newRow[static_cast<size_t>(pk)].asInt();
      if (!newKeys.insert(k).second || (!oldKeys.count(k) && tree.find(k)))
        throw DbError("UNIQUE constraint failed: " + t.name + "." + t.columns[static_cast<size_t>(pk)].name +
                      " (duplicate key " + std::to_string(k) + ")");
    }
  }

  // Phase 3: apply. Remove all old keys before adding new ones so swaps like
  // SET id = 3 - id work.
  TableHeap heap(pager_, t.heapFirst, t.heapLast);
  if (pk >= 0)
    for (const Change& c : changes) tree.erase(c.oldRow[static_cast<size_t>(pk)].asInt());
  for (Change& c : changes) {
    RowId newRid = heap.update(c.rid, encodeRow(c.newRow));
    if (pk >= 0) tree.insert(c.newRow[static_cast<size_t>(pk)].asInt(), newRid);
  }
  QueryResult r;
  r.rowsAffected = static_cast<int64_t>(changes.size());
  r.message = std::to_string(changes.size()) + (changes.size() == 1 ? " row" : " rows") + " updated";
  return r;
}

QueryResult Executor::remove(DeleteStmt& s, bool explain) {
  TableInfo& t = table(s.table);
  if (s.where) bindExpr(*s.where, &t);
  if (explain) {
    QueryResult r;
    r.columns = {"plan"};
    r.rows.push_back({Value::text(chooseAccessPath(t, s.where.get()).describe(t))});
    if (s.where) r.rows.push_back({Value::text("FILTER " + exprToString(*s.where))});
    r.rows.push_back({Value::text("DELETE ROWS")});
    return r;
  }
  std::vector<std::pair<RowId, Row>> victims;
  forEachMatch(t, s.where.get(), [&](RowId rid, const Row& row) { victims.emplace_back(rid, row); });
  TableHeap heap(pager_, t.heapFirst, t.heapLast);
  BPlusTree tree(pager_, t.indexRoot);
  int pk = t.primaryKey();
  for (auto& [rid, row] : victims) {
    heap.erase(rid);
    if (pk >= 0) tree.erase(row[static_cast<size_t>(pk)].asInt());
  }
  QueryResult r;
  r.rowsAffected = static_cast<int64_t>(victims.size());
  r.message = std::to_string(victims.size()) + (victims.size() == 1 ? " row" : " rows") + " deleted";
  return r;
}

}  // namespace qc
