// parser.h - hand-written recursive-descent SQL parser.
#pragma once

#include <string>
#include <vector>

#include "ast.h"
#include "lexer.h"

namespace qc {

// Grammar (simplified):
//   script     := statement (';' statement)* [';']
//   statement  := [EXPLAIN] (create | drop | insert | select | update | delete)
//   create     := CREATE TABLE [IF NOT EXISTS] name '(' coldef (',' coldef)* ')'
//   coldef     := name (INTEGER|INT|REAL|FLOAT|DOUBLE|TEXT|VARCHAR['(' n ')'])
//                 [PRIMARY KEY] [NOT NULL]
//   drop       := DROP TABLE [IF EXISTS] name
//   insert     := INSERT INTO name ['(' cols ')'] VALUES '(' exprs ')' (',' '(' exprs ')')*
//   select     := SELECT item (',' item)* FROM name [WHERE expr]
//                 [GROUP BY expr (',' expr)*] [ORDER BY expr [ASC|DESC], ...]
//                 [LIMIT n [OFFSET m]]
//   update     := UPDATE name SET col '=' expr (',' col '=' expr)* [WHERE expr]
//   delete     := DELETE FROM name [WHERE expr]
//
// Expression precedence, lowest to highest:
//   OR < AND < NOT < comparison / IS [NOT] NULL < + - < * / % < unary - < primary
class Parser {
 public:
  explicit Parser(const std::string& sql);

  // Parses every statement in the input. Throws DbError on a syntax error.
  std::vector<Statement> parseScript();

 private:
  Statement parseStatement();
  CreateTableStmt parseCreate();
  DropTableStmt parseDrop();
  InsertStmt parseInsert();
  SelectStmt parseSelect();
  UpdateStmt parseUpdate();
  DeleteStmt parseDelete();

  ExprPtr parseExpr();
  ExprPtr parseOr();
  ExprPtr parseAnd();
  ExprPtr parseNot();
  ExprPtr parseComparison();
  ExprPtr parseAdditive();
  ExprPtr parseMultiplicative();
  ExprPtr parseUnary();
  ExprPtr parsePrimary(bool allowAggregate);

  const Token& peek(size_t ahead = 0) const;
  const Token& advance();
  bool isKeyword(const char* kw, size_t ahead = 0) const;
  bool matchKeyword(const char* kw);
  void expectKeyword(const char* kw);
  bool isSymbol(const char* s) const;
  bool matchSymbol(const char* s);
  void expectSymbol(const char* s);
  std::string expectIdentifier(const char* what);
  int64_t expectInteger(const char* what);
  [[noreturn]] void fail(const std::string& msg) const;

  std::vector<Token> tokens_;
  size_t pos_ = 0;
};

// Convenience wrapper.
std::vector<Statement> parseSql(const std::string& sql);

}  // namespace qc
