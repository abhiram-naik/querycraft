#include <gtest/gtest.h>

#include <filesystem>

#include "database.h"

using namespace qc;

namespace {
struct TempFile {
  std::string path;
  explicit TempFile(const char* name) : path((std::filesystem::temp_directory_path() / name).string()) {
    std::filesystem::remove(path);
  }
  ~TempFile() { std::filesystem::remove(path); }
};
}  // namespace

TEST(Persistence, DataSurvivesReopen) {
  TempFile f("qc_persist_test.db");
  {
    Database db(f.path);
    db.execute(
        "CREATE TABLE users (id INTEGER PRIMARY KEY, name TEXT, score REAL);"
        "CREATE TABLE notes (body TEXT);");
    for (int i = 0; i < 3000; ++i)
      db.query("INSERT INTO users VALUES (" + std::to_string(i) + ", 'user" + std::to_string(i) + "', " +
               std::to_string(i % 100) + ".5)");
    db.query("INSERT INTO notes VALUES ('it''s persisted')");
    db.query("DELETE FROM users WHERE id >= 2990");
    db.query("UPDATE users SET name = 'renamed' WHERE id = 42");
  }  // database closed here
  {
    Database db(f.path);
    EXPECT_EQ(db.tableNames(), (std::vector<std::string>{"notes", "users"}));
    EXPECT_EQ(db.query("SELECT COUNT(*) FROM users").rows[0][0].asInt(), 2990);
    EXPECT_EQ(db.query("SELECT name FROM users WHERE id = 42").rows[0][0].asText(), "renamed");
    EXPECT_EQ(db.query("SELECT name FROM users WHERE id = 2500").rows[0][0].asText(), "user2500");
    EXPECT_TRUE(db.query("SELECT * FROM users WHERE id = 2995").rows.empty());
    EXPECT_EQ(db.query("SELECT body FROM notes").rows[0][0].asText(), "it's persisted");
    EXPECT_EQ(db.schemaSql("users"), "CREATE TABLE users (id INTEGER PRIMARY KEY, name TEXT, score REAL);");
    // The index still works after reopening and accepts new keys.
    db.query("INSERT INTO users VALUES (5000, 'new', 1.0)");
    EXPECT_THROW(db.query("INSERT INTO users VALUES (7, 'dup', 1.0)"), DbError);
  }
  {
    Database db(f.path);
    EXPECT_EQ(db.query("SELECT COUNT(*) FROM users WHERE id > 2000").rows[0][0].asInt(), 990);
  }
}

TEST(Persistence, DropTablePersists) {
  TempFile f("qc_persist_drop.db");
  {
    Database db(f.path);
    db.execute("CREATE TABLE a (x INTEGER); CREATE TABLE b (y INTEGER); DROP TABLE a;");
  }
  Database db(f.path);
  EXPECT_EQ(db.tableNames(), std::vector<std::string>{"b"});
}

TEST(Persistence, LargeCatalogSpansPages) {
  TempFile f("qc_persist_catalog.db");
  {
    Database db(f.path);
    for (int i = 0; i < 120; ++i)  // enough schema text to need several catalog pages
      db.query("CREATE TABLE table_with_a_long_name_" + std::to_string(i) +
               " (first_column INTEGER PRIMARY KEY, second_column TEXT, third_column REAL)");
  }
  Database db(f.path);
  EXPECT_EQ(db.tableNames().size(), 120u);
}
