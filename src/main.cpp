// main.cpp - interactive REPL.
//
//   querycraft [database-file]
//
// Without a file the database lives in memory. Statements end with ';' and
// may span several lines. Lines starting with '.' are meta commands.
#include <unistd.h>

#include <cctype>
#include <chrono>
#include <iostream>
#include <memory>
#include <string>

#include "database.h"
#include "format.h"

namespace {

const char* kHelp =
    "Meta commands:\n"
    "  .help              show this help\n"
    "  .tables            list tables\n"
    "  .schema [table]    show CREATE TABLE statements\n"
    "  .timer on|off      print how long each statement took\n"
    "  .exit / .quit      leave\n"
    "SQL (end each statement with ';'):\n"
    "  CREATE TABLE t (id INTEGER PRIMARY KEY, name TEXT NOT NULL, score REAL);\n"
    "  INSERT INTO t VALUES (1, 'alice', 9.5), (2, 'bob', 7.0);\n"
    "  SELECT name, score FROM t WHERE id >= 1 ORDER BY score DESC LIMIT 10;\n"
    "  SELECT COUNT(*), AVG(score) FROM t;   SELECT ... GROUP BY col;\n"
    "  UPDATE t SET score = score + 1 WHERE id = 2;\n"
    "  DELETE FROM t WHERE score < 5;   DROP TABLE t;\n"
    "  EXPLAIN SELECT * FROM t WHERE id = 1;   -- shows index vs full scan\n";

std::string trim(const std::string& s) {
  size_t b = s.find_first_not_of(" \t\r\n");
  if (b == std::string::npos) return "";
  size_t e = s.find_last_not_of(" \t\r\n");
  return s.substr(b, e - b + 1);
}

// True when `sql` ends with a ';' that is outside any string literal / comment.
bool statementComplete(const std::string& sql) {
  bool inString = false, inQuoted = false, inComment = false, sawSemicolon = false;
  for (size_t i = 0; i < sql.size(); ++i) {
    char c = sql[i];
    if (inComment) {
      if (c == '\n') inComment = false;
      continue;
    }
    if (inString) {
      if (c == '\'') inString = false;
      continue;
    }
    if (inQuoted) {
      if (c == '"') inQuoted = false;
      continue;
    }
    if (c == '-' && i + 1 < sql.size() && sql[i + 1] == '-') { inComment = true; continue; }
    if (c == '\'') { inString = true; sawSemicolon = false; continue; }
    if (c == '"') { inQuoted = true; sawSemicolon = false; continue; }
    if (c == ';') sawSemicolon = true;
    else if (!std::isspace(static_cast<unsigned char>(c))) sawSemicolon = false;
  }
  return sawSemicolon && !inString && !inQuoted;
}

}  // namespace

int main(int argc, char** argv) {
  std::string path = argc > 1 ? argv[1] : "";
  if (argc > 2 || path == "-h" || path == "--help") {
    std::cout << "usage: querycraft [database-file]\n\n" << kHelp;
    return argc > 2 ? 1 : 0;
  }
  bool interactive = ::isatty(STDIN_FILENO);
  std::unique_ptr<qc::Database> db;
  try {
    db = std::make_unique<qc::Database>(path);
  } catch (const qc::DbError& e) {
    std::cerr << "Error: " << e.what() << "\n";
    return 1;
  }
  if (interactive) {
    std::cout << "QueryCraft 1.0 - a tiny SQL database engine in C++\n"
              << (path.empty() ? "Connected to a transient in-memory database.\n"
                               : "Database file: " + path + "\n")
              << "Type .help for help, .exit to quit.\n";
  }

  bool timer = false;
  int exitCode = 0;
  std::string buffer, line;
  while (true) {
    if (interactive) std::cout << (buffer.empty() ? "querycraft> " : "       ...> ") << std::flush;
    if (!std::getline(std::cin, line)) break;
    std::string t = trim(line);
    if (buffer.empty() && !t.empty() && t[0] == '.') {
      if (t == ".exit" || t == ".quit") break;
      if (t == ".help") std::cout << kHelp;
      else if (t == ".tables") {
        for (const auto& name : db->tableNames()) std::cout << name << "\n";
      } else if (t.rfind(".schema", 0) == 0) {
        std::string which = trim(t.substr(7));
        try {
          if (!which.empty()) std::cout << db->schemaSql(which) << "\n";
          else
            for (const auto& name : db->tableNames()) std::cout << db->schemaSql(name) << "\n";
        } catch (const qc::DbError& e) {
          std::cout << "Error: " << e.what() << "\n";
        }
      } else if (t == ".timer on") timer = true;
      else if (t == ".timer off") timer = false;
      else std::cout << "Unknown command " << t << " (try .help)\n";
      continue;
    }
    buffer += line + "\n";
    if (!statementComplete(buffer)) continue;
    auto start = std::chrono::steady_clock::now();
    try {
      for (const auto& result : db->execute(buffer)) std::cout << qc::formatTable(result);
    } catch (const qc::DbError& e) {
      std::cout << "Error: " << e.what() << "\n";
      if (!interactive) exitCode = 1;
    }
    if (timer) {
      auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start);
      std::cout << "Time: " << us.count() / 1000.0 << " ms\n";
    }
    buffer.clear();
  }
  if (!trim(buffer).empty()) {  // trailing statement without ';' (e.g. piped scripts)
    try {
      for (const auto& result : db->execute(buffer)) std::cout << qc::formatTable(result);
    } catch (const qc::DbError& e) {
      std::cout << "Error: " << e.what() << "\n";
      exitCode = 1;
    }
  }
  if (interactive) std::cout << "\n";
  return exitCode;
}
