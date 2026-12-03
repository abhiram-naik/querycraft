#include "lexer.h"

#include <cctype>

#include "value.h"

namespace qc {

std::vector<Token> tokenize(const std::string& sql) {
  std::vector<Token> out;
  size_t i = 0, n = sql.size();
  auto isIdentStart = [](char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; };
  auto isIdentChar = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; };
  auto isDigit = [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; };

  while (i < n) {
    char c = sql[i];
    if (std::isspace(static_cast<unsigned char>(c))) { ++i; continue; }

    // -- line comment
    if (c == '-' && i + 1 < n && sql[i + 1] == '-') {
      while (i < n && sql[i] != '\n') ++i;
      continue;
    }

    size_t start = i;
    if (isIdentStart(c)) {
      while (i < n && isIdentChar(sql[i])) ++i;
      out.push_back({TokenKind::Identifier, sql.substr(start, i - start), start});
      continue;
    }

    if (c == '"') {  // quoted identifier
      ++i;
      std::string text;
      while (i < n && sql[i] != '"') text += sql[i++];
      if (i >= n) throw DbError("unterminated quoted identifier at position " + std::to_string(start));
      ++i;
      if (text.empty()) throw DbError("empty quoted identifier at position " + std::to_string(start));
      Token t{TokenKind::Identifier, text, start};
      t.quoted = true;
      out.push_back(t);
      continue;
    }

    if (isDigit(c) || (c == '.' && i + 1 < n && isDigit(sql[i + 1]))) {
      bool real = false;
      while (i < n && isDigit(sql[i])) ++i;
      if (i < n && sql[i] == '.') {
        real = true;
        ++i;
        while (i < n && isDigit(sql[i])) ++i;
      }
      if (i < n && (sql[i] == 'e' || sql[i] == 'E')) {
        size_t save = i;
        ++i;
        if (i < n && (sql[i] == '+' || sql[i] == '-')) ++i;
        if (i < n && isDigit(sql[i])) {
          real = true;
          while (i < n && isDigit(sql[i])) ++i;
        } else {
          i = save;  // not an exponent after all
        }
      }
      if (i < n && isIdentStart(sql[i]))
        throw DbError("malformed number at position " + std::to_string(start));
      out.push_back({real ? TokenKind::Real : TokenKind::Integer, sql.substr(start, i - start), start});
      continue;
    }

    if (c == '\'') {  // string literal, '' escapes a quote
      ++i;
      std::string text;
      while (true) {
        if (i >= n) throw DbError("unterminated string literal at position " + std::to_string(start));
        if (sql[i] == '\'') {
          if (i + 1 < n && sql[i + 1] == '\'') { text += '\''; i += 2; continue; }
          ++i;
          break;
        }
        text += sql[i++];
      }
      out.push_back({TokenKind::String, text, start});
      continue;
    }

    // two-character operators first
    if (i + 1 < n) {
      std::string two = sql.substr(i, 2);
      if (two == "!=" || two == "<>" || two == "<=" || two == ">=") {
        out.push_back({TokenKind::Symbol, two == "<>" ? "!=" : two, start});
        i += 2;
        continue;
      }
    }
    switch (c) {
      case '(': case ')': case ',': case ';': case '*': case '+':
      case '-': case '/': case '%': case '=': case '<': case '>':
        out.push_back({TokenKind::Symbol, std::string(1, c), start});
        ++i;
        continue;
      default:
        throw DbError(std::string("unexpected character '") + c + "' at position " + std::to_string(start));
    }
  }
  out.push_back({TokenKind::End, "", n});
  return out;
}

}  // namespace qc
