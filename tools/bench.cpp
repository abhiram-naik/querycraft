// bench.cpp - rough micro-benchmark: primary-key index lookup vs full table scan.
//
//   qc_bench [rows]     (default 100000)
//
// Uses an in-memory database so the numbers measure the engine, not the disk.
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <random>
#include <string>

#include "database.h"

using Clock = std::chrono::steady_clock;

static double ms(Clock::time_point a, Clock::time_point b) {
  return std::chrono::duration<double, std::milli>(b - a).count();
}

int main(int argc, char** argv) {
  int rows = argc > 1 ? std::atoi(argv[1]) : 100000;
  if (rows <= 0) rows = 100000;
  qc::Database db;
  db.query("CREATE TABLE users (id INTEGER PRIMARY KEY, name TEXT, age INTEGER)");

  auto t0 = Clock::now();
  const int batch = 500;
  for (int i = 0; i < rows; i += batch) {
    std::string sql = "INSERT INTO users VALUES ";
    for (int j = i; j < std::min(rows, i + batch); ++j) {
      if (j > i) sql += ",";
      sql += "(" + std::to_string(j) + ",'user" + std::to_string(j) + "'," + std::to_string(18 + j % 60) + ")";
    }
    db.query(sql);
  }
  auto t1 = Clock::now();
  std::cout << "insert " << rows << " rows:            " << ms(t0, t1) << " ms\n";

  std::mt19937 rng(42);
  std::uniform_int_distribution<int> pick(0, rows - 1);
  const int lookups = 1000;
  auto t2 = Clock::now();
  for (int i = 0; i < lookups; ++i) db.query("SELECT name FROM users WHERE id = " + std::to_string(pick(rng)));
  auto t3 = Clock::now();
  std::cout << "1000 point lookups (index):     " << ms(t2, t3) << " ms  ("
            << ms(t2, t3) * 1000.0 / lookups << " us each)\n";

  const int scans = 20;
  auto t4 = Clock::now();
  for (int i = 0; i < scans; ++i) db.query("SELECT name FROM users WHERE age = -1");
  auto t5 = Clock::now();
  std::cout << "20 full scans (no index):       " << ms(t4, t5) << " ms  (" << ms(t4, t5) / scans
            << " ms each)\n";

  auto t6 = Clock::now();
  auto r = db.query("SELECT COUNT(*) FROM users WHERE id >= 1000 AND id < 2000");
  auto t7 = Clock::now();
  std::cout << "range scan of 1000 keys (index): " << ms(t6, t7) << " ms  (count="
            << r.rows[0][0].toString() << ")\n";
  return 0;
}
