// lexer.h - turns a SQL string into a flat list of tokens.
#pragma once

#include <string>
#include <vector>

namespace qc {

enum class TokenKind {
  Identifier,  // table / column names and keywords (keywords are matched by the parser)
  Integer,     // 42
  Real,        // 3.14, 1e3
  String,      // 'it''s'  (text holds the unescaped contents)
  Symbol,      // ( ) , ; * + - / % = != <> < <= > >=
  End,
};

struct Token {
  TokenKind kind;
  std::string text;  // raw text; for String the unescaped literal
  size_t pos;        // byte offset in the input, used for error messages
  bool quoted = false;  // identifier written as "name" (never treated as a keyword)
};

// Throws DbError on an unterminated string or an unexpected character.
std::vector<Token> tokenize(const std::string& sql);

}  // namespace qc
