#include "parser.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <unordered_set>

namespace qc {

namespace {

std::string upper(std::string s) {
  for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return s;
}

// Words that can never be used as an unquoted table/column name.
const std::unordered_set<std::string>& reservedWords() {
  static const std::unordered_set<std::string> words = {
      "SELECT", "FROM", "WHERE", "INSERT", "INTO", "VALUES", "UPDATE", "SET",
      "DELETE", "CREATE", "TABLE", "DROP", "AND", "OR", "NOT", "NULL", "IS",
      "ORDER", "BY", "GROUP", "LIMIT", "OFFSET", "ASC", "DESC", "AS",
      "PRIMARY", "KEY", "EXPLAIN", "IF", "EXISTS"};
  return words;
}

bool isAggregateName(const std::string& u) {
  return u == "COUNT" || u == "SUM" || u == "AVG" || u == "MIN" || u == "MAX";
}

}  // namespace

std::string exprToString(const Expr& e) {
  switch (e.kind) {
    case Expr::Kind::Literal:
      if (e.literal.type() == Type::Text) return "'" + e.literal.asText() + "'";
      return e.literal.toString();
    case Expr::Kind::Column: return e.name;
    case Expr::Kind::Unary:
      return e.op == "NOT" ? "NOT " + exprToString(*e.lhs) : e.op + exprToString(*e.lhs);
    case Expr::Kind::Binary:
      return exprToString(*e.lhs) + " " + e.op + " " + exprToString(*e.rhs);
    case Expr::Kind::IsNull:
      return exprToString(*e.lhs) + (e.negated ? " IS NOT NULL" : " IS NULL");
    case Expr::Kind::Aggregate:
      return e.name + "(" + (e.lhs ? exprToString(*e.lhs) : "*") + ")";
  }
  return "?";
}

Parser::Parser(const std::string& sql) : tokens_(tokenize(sql)) {}

std::vector<Statement> parseSql(const std::string& sql) { return Parser(sql).parseScript(); }

// ---------------------------------------------------------------- helpers

const Token& Parser::peek(size_t ahead) const {
  size_t i = std::min(pos_ + ahead, tokens_.size() - 1);
  return tokens_[i];
}

const Token& Parser::advance() {
  const Token& t = tokens_[pos_];
  if (pos_ < tokens_.size() - 1) ++pos_;
  return t;
}

bool Parser::isKeyword(const char* kw, size_t ahead) const {
  const Token& t = peek(ahead);
  return t.kind == TokenKind::Identifier && !t.quoted && upper(t.text) == kw;
}

bool Parser::matchKeyword(const char* kw) {
  if (!isKeyword(kw)) return false;
  advance();
  return true;
}

void Parser::expectKeyword(const char* kw) {
  if (!matchKeyword(kw)) fail(std::string("expected ") + kw);
}

bool Parser::isSymbol(const char* s) const {
  return peek().kind == TokenKind::Symbol && peek().text == s;
}

bool Parser::matchSymbol(const char* s) {
  if (!isSymbol(s)) return false;
  advance();
  return true;
}

void Parser::expectSymbol(const char* s) {
  if (!matchSymbol(s)) fail(std::string("expected '") + s + "'");
}

std::string Parser::expectIdentifier(const char* what) {
  const Token& t = peek();
  if (t.kind != TokenKind::Identifier) fail(std::string("expected ") + what);
  if (!t.quoted && reservedWords().count(upper(t.text)))
    fail(std::string("expected ") + what + ", found keyword " + upper(t.text));
  return advance().text;
}

int64_t Parser::expectInteger(const char* what) {
  bool negative = matchSymbol("-");
  if (peek().kind != TokenKind::Integer) fail(std::string("expected integer for ") + what);
  errno = 0;
  long long v = std::strtoll(advance().text.c_str(), nullptr, 10);
  if (errno == ERANGE) fail("integer out of range");
  return negative ? -v : v;
}

void Parser::fail(const std::string& msg) const {
  const Token& t = peek();
  std::string near = t.kind == TokenKind::End ? "end of input" : "'" + t.text + "'";
  throw DbError("syntax error: " + msg + " near " + near + " (position " + std::to_string(t.pos) + ")");
}

// ---------------------------------------------------------------- statements

std::vector<Statement> Parser::parseScript() {
  std::vector<Statement> out;
  while (true) {
    while (matchSymbol(";")) {}
    if (peek().kind == TokenKind::End) break;
    out.push_back(parseStatement());
    if (peek().kind != TokenKind::End && !isSymbol(";")) fail("expected ';' between statements");
  }
  return out;
}

Statement Parser::parseStatement() {
  Statement st;
  if (matchKeyword("EXPLAIN")) st.explain = true;
  if (isKeyword("CREATE")) st.body = parseCreate();
  else if (isKeyword("DROP")) st.body = parseDrop();
  else if (isKeyword("INSERT")) st.body = parseInsert();
  else if (isKeyword("SELECT")) st.body = parseSelect();
  else if (isKeyword("UPDATE")) st.body = parseUpdate();
  else if (isKeyword("DELETE")) st.body = parseDelete();
  else fail("expected a statement (CREATE, DROP, INSERT, SELECT, UPDATE, DELETE)");
  return st;
}

CreateTableStmt Parser::parseCreate() {
  CreateTableStmt s;
  expectKeyword("CREATE");
  expectKeyword("TABLE");
  if (matchKeyword("IF")) {
    expectKeyword("NOT");
    expectKeyword("EXISTS");
    s.ifNotExists = true;
  }
  s.table = expectIdentifier("table name");
  expectSymbol("(");
  do {
    ColumnDef c;
    c.name = expectIdentifier("column name");
    if (peek().kind != TokenKind::Identifier) fail("expected column type");
    std::string t = upper(advance().text);
    if (t == "INTEGER" || t == "INT" || t == "BIGINT") c.type = Type::Integer;
    else if (t == "REAL" || t == "FLOAT" || t == "DOUBLE") c.type = Type::Real;
    else if (t == "TEXT" || t == "VARCHAR" || t == "CHAR" || t == "STRING") c.type = Type::Text;
    else throw DbError("unknown column type '" + t + "' (supported: INTEGER, REAL, TEXT)");
    if (matchSymbol("(")) {  // VARCHAR(255): length accepted but not enforced
      expectInteger("type length");
      expectSymbol(")");
    }
    while (true) {
      if (matchKeyword("PRIMARY")) {
        expectKeyword("KEY");
        c.primaryKey = true;
      } else if (matchKeyword("NOT")) {
        expectKeyword("NULL");
        c.notNull = true;
      } else {
        break;
      }
    }
    s.columns.push_back(std::move(c));
  } while (matchSymbol(","));
  expectSymbol(")");
  return s;
}

DropTableStmt Parser::parseDrop() {
  DropTableStmt s;
  expectKeyword("DROP");
  expectKeyword("TABLE");
  if (matchKeyword("IF")) {
    expectKeyword("EXISTS");
    s.ifExists = true;
  }
  s.table = expectIdentifier("table name");
  return s;
}

InsertStmt Parser::parseInsert() {
  InsertStmt s;
  expectKeyword("INSERT");
  expectKeyword("INTO");
  s.table = expectIdentifier("table name");
  if (matchSymbol("(")) {
    do s.columns.push_back(expectIdentifier("column name"));
    while (matchSymbol(","));
    expectSymbol(")");
  }
  expectKeyword("VALUES");
  do {
    expectSymbol("(");
    std::vector<ExprPtr> row;
    do row.push_back(parseExpr());
    while (matchSymbol(","));
    expectSymbol(")");
    s.rows.push_back(std::move(row));
  } while (matchSymbol(","));
  return s;
}

SelectStmt Parser::parseSelect() {
  SelectStmt s;
  expectKeyword("SELECT");
  do {
    SelectItem item;
    if (matchSymbol("*")) {
      item.star = true;
    } else {
      // An aggregate is only allowed as the whole item, e.g. SUM(x) AS total.
      if (peek().kind == TokenKind::Identifier && !peek().quoted &&
          isAggregateName(upper(peek().text)) && peek(1).kind == TokenKind::Symbol &&
          peek(1).text == "(") {
        item.expr = parsePrimary(true);
      } else {
        item.expr = parseExpr();
      }
      if (matchKeyword("AS")) {
        item.alias = expectIdentifier("alias");
      } else if (peek().kind == TokenKind::Identifier &&
                 (peek().quoted || !reservedWords().count(upper(peek().text)))) {
        item.alias = advance().text;  // SELECT x total
      }
    }
    s.items.push_back(std::move(item));
  } while (matchSymbol(","));

  expectKeyword("FROM");
  s.table = expectIdentifier("table name");
  if (matchKeyword("WHERE")) s.where = parseExpr();
  if (matchKeyword("GROUP")) {
    expectKeyword("BY");
    do s.groupBy.push_back(parseExpr());
    while (matchSymbol(","));
  }
  if (matchKeyword("ORDER")) {
    expectKeyword("BY");
    do {
      OrderItem o;
      o.expr = parseExpr();
      if (matchKeyword("DESC")) o.desc = true;
      else matchKeyword("ASC");
      s.orderBy.push_back(std::move(o));
    } while (matchSymbol(","));
  }
  if (matchKeyword("LIMIT")) {
    s.limit = expectInteger("LIMIT");
    if (*s.limit < 0) throw DbError("LIMIT must not be negative");
    if (matchKeyword("OFFSET")) {
      s.offset = expectInteger("OFFSET");
      if (s.offset < 0) throw DbError("OFFSET must not be negative");
    }
  }
  return s;
}

UpdateStmt Parser::parseUpdate() {
  UpdateStmt s;
  expectKeyword("UPDATE");
  s.table = expectIdentifier("table name");
  expectKeyword("SET");
  do {
    std::string col = expectIdentifier("column name");
    expectSymbol("=");
    s.assignments.emplace_back(col, parseExpr());
  } while (matchSymbol(","));
  if (matchKeyword("WHERE")) s.where = parseExpr();
  return s;
}

DeleteStmt Parser::parseDelete() {
  DeleteStmt s;
  expectKeyword("DELETE");
  expectKeyword("FROM");
  s.table = expectIdentifier("table name");
  if (matchKeyword("WHERE")) s.where = parseExpr();
  return s;
}

// ---------------------------------------------------------------- expressions

ExprPtr Parser::parseExpr() { return parseOr(); }

ExprPtr Parser::parseOr() {
  ExprPtr left = parseAnd();
  while (matchKeyword("OR")) left = Expr::makeBinary("OR", std::move(left), parseAnd());
  return left;
}

ExprPtr Parser::parseAnd() {
  ExprPtr left = parseNot();
  while (matchKeyword("AND")) left = Expr::makeBinary("AND", std::move(left), parseNot());
  return left;
}

ExprPtr Parser::parseNot() {
  if (matchKeyword("NOT")) return Expr::makeUnary("NOT", parseNot());
  return parseComparison();
}

ExprPtr Parser::parseComparison() {
  ExprPtr left = parseAdditive();
  while (true) {
    if (isKeyword("IS")) {
      advance();
      auto e = std::make_unique<Expr>();
      e->kind = Expr::Kind::IsNull;
      e->negated = matchKeyword("NOT");
      expectKeyword("NULL");
      e->lhs = std::move(left);
      left = std::move(e);
      continue;
    }
    static const char* ops[] = {"=", "!=", "<", "<=", ">", ">="};
    bool matched = false;
    for (const char* op : ops) {
      if (isSymbol(op)) {
        advance();
        left = Expr::makeBinary(op, std::move(left), parseAdditive());
        matched = true;
        break;
      }
    }
    if (!matched) return left;
  }
}

ExprPtr Parser::parseAdditive() {
  ExprPtr left = parseMultiplicative();
  while (isSymbol("+") || isSymbol("-")) {
    std::string op = advance().text;
    left = Expr::makeBinary(op, std::move(left), parseMultiplicative());
  }
  return left;
}

ExprPtr Parser::parseMultiplicative() {
  ExprPtr left = parseUnary();
  while (isSymbol("*") || isSymbol("/") || isSymbol("%")) {
    std::string op = advance().text;
    left = Expr::makeBinary(op, std::move(left), parseUnary());
  }
  return left;
}

ExprPtr Parser::parseUnary() {
  if (matchSymbol("-")) {
    ExprPtr inner = parseUnary();
    // Fold "-5" into a literal so the planner can use it as an index bound.
    if (inner->kind == Expr::Kind::Literal && inner->literal.type() == Type::Integer &&
        inner->literal.asInt() != INT64_MIN) {
      return Expr::makeLiteral(Value::integer(-inner->literal.asInt()));
    }
    if (inner->kind == Expr::Kind::Literal && inner->literal.type() == Type::Real) {
      return Expr::makeLiteral(Value::real(-inner->literal.asReal()));
    }
    return Expr::makeUnary("-", std::move(inner));
  }
  if (matchSymbol("+")) return parseUnary();
  return parsePrimary(false);
}

ExprPtr Parser::parsePrimary(bool allowAggregate) {
  const Token& t = peek();
  switch (t.kind) {
    case TokenKind::Integer: {
      errno = 0;
      long long v = std::strtoll(t.text.c_str(), nullptr, 10);
      if (errno == ERANGE) fail("integer literal out of range");
      advance();
      return Expr::makeLiteral(Value::integer(v));
    }
    case TokenKind::Real: {
      double v = std::strtod(t.text.c_str(), nullptr);
      advance();
      return Expr::makeLiteral(Value::real(v));
    }
    case TokenKind::String: {
      std::string v = t.text;
      advance();
      return Expr::makeLiteral(Value::text(std::move(v)));
    }
    case TokenKind::Symbol:
      if (t.text == "(") {
        advance();
        ExprPtr e = parseExpr();
        expectSymbol(")");
        return e;
      }
      fail("expected an expression");
    case TokenKind::Identifier: {
      std::string u = upper(t.text);
      if (!t.quoted && u == "NULL") {
        advance();
        return Expr::makeLiteral(Value::null());
      }
      if (!t.quoted && peek(1).kind == TokenKind::Symbol && peek(1).text == "(") {
        if (!isAggregateName(u)) fail("unknown function " + u);
        if (!allowAggregate)
          fail("aggregate " + u + "() is only allowed as a top-level SELECT item");
        advance();
        advance();  // '('
        auto e = std::make_unique<Expr>();
        e->kind = Expr::Kind::Aggregate;
        e->name = u;
        if (matchSymbol("*")) {
          if (u != "COUNT") fail(u + "(*) is not supported, only COUNT(*)");
        } else {
          e->lhs = parseExpr();
        }
        expectSymbol(")");
        return e;
      }
      return Expr::makeColumn(expectIdentifier("column name"));
    }
    case TokenKind::End: fail("unexpected end of input");
  }
  fail("expected an expression");
}

}  // namespace qc
