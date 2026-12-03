# QueryCraft

**A relational database engine written from scratch in C++17.** It has a hand-written SQL parser, a disk-backed paged storage engine, a B+tree primary-key index with a simple query planner, an interactive REPL, and a web SQL playground served by its own small HTTP server.

[![CI](https://github.com/abhiram-naik/querycraft/actions/workflows/ci.yml/badge.svg)](https://github.com/abhiram-naik/querycraft/actions/workflows/ci.yml)

**Live playground:** https://querycraft-yb51.onrender.com

```
querycraft> CREATE TABLE users (id INTEGER PRIMARY KEY, name TEXT NOT NULL, age INTEGER);
table users created
querycraft> INSERT INTO users VALUES (1, 'asha', 21), (2, 'bilal', 25), (3, 'chen', 30);
3 rows inserted
querycraft> SELECT * FROM users WHERE age > 22 ORDER BY age DESC;
+----+-------+-----+
| id | name  | age |
+----+-------+-----+
| 3  | chen  | 30  |
| 2  | bilal | 25  |
+----+-------+-----+
(2 rows)
querycraft> EXPLAIN SELECT name FROM users WHERE id = 2;
+-----------------------------------------------------+
| plan                                                |
+-----------------------------------------------------+
| SEARCH TABLE users USING PRIMARY KEY INDEX (id = 2) |
| FILTER id = 2                                       |
+-----------------------------------------------------+
(2 rows)
```

## Features

- **SQL**: `CREATE TABLE`, `DROP TABLE`, `INSERT` (multi-row, column lists), `SELECT` with `WHERE`, `GROUP BY`, `ORDER BY` (multiple keys, `ASC`/`DESC`, by alias or position), `LIMIT`/`OFFSET`, `COUNT/SUM/AVG/MIN/MAX`, `UPDATE`, `DELETE`, and `EXPLAIN`.
- **Types**: `INTEGER` (64-bit), `REAL` (double), `TEXT`, and `NULL`, with proper three-valued logic (`NULL = NULL` is unknown, `IS NULL`, `IS NOT NULL`).
- **Constraints**: `INTEGER PRIMARY KEY` (unique and indexed), `NOT NULL`, and type checks. A multi-row `INSERT` or `UPDATE` that breaks a constraint changes nothing.
- **Persistence**: one database file of 4 KiB pages. Data survives restarts and every write statement is `fsync`ed.
- **Indexing**: a disk-resident **B+tree** on the primary key. The planner turns `id = 5`, `id > 10 AND id <= 20` and similar predicates into index lookups or range scans, and `EXPLAIN` shows which one it picked.
- **Space reuse**: a free-page list recycles the pages of dropped tables, and slotted heap pages compact themselves to reuse space left by deleted rows.
- **Web playground**: a dependency-free HTTP server (POSIX sockets plus threads) with a single-page UI. Every visitor gets a private, size-capped, in-memory database seeded with sample data.
- **Tested**: 52 GoogleTest cases, including a randomized B+tree test against `std::map`, an index-vs-full-scan equivalence test, and a reopen-from-disk test. CI builds with GCC and Clang under AddressSanitizer and UBSan, and also builds and smoke-tests the Docker image.

## Architecture

```mermaid
flowchart TD
    A[REPL  src/main.cpp] --> D
    W[Web playground  src/server/] --> D
    D[Database  database.cpp] --> L[Lexer  lexer.cpp]
    L --> P[Recursive-descent parser  parser.cpp]
    P -->|AST| E[Executor + planner  executor.cpp]
    E --> C[Catalog  catalog.cpp]
    E --> H[Table heap  table_heap.cpp]
    E --> B[B+tree index  btree.cpp]
    C --> PG[Pager  pager.cpp]
    H --> PG
    B --> PG
    PG --> F[(database file of 4 KiB pages)]
```

| Layer | What it does |
|---|---|
| **Lexer** | Turns SQL text into tokens: identifiers, numbers, `'strings'` with `''` escapes, operators and `--` comments. |
| **Parser** | A hand-written recursive-descent parser with precedence climbing (`OR` < `AND` < `NOT` < comparison < `+ -` < `* / %` < unary). Errors report the position. |
| **Executor** | Binds column names, evaluates expressions, and runs scans, filters, grouping, sorting and limits. Writes are two-phase: validate everything, then apply. |
| **Planner** | Splits `WHERE` on `AND`, finds primary-key comparisons against integer literals, and picks a point lookup, a range scan, "no rows", or a full scan. |
| **Table heap** | Slotted pages linked in a chain. A row's address (RowId) is `(page << 16) \| slot`. |
| **B+tree** | Maps a key to a RowId. Leaves are linked for range scans, nodes split on overflow, and the root grows upward. |
| **Catalog** | Table schemas serialized into a chain of pages that page 0 points to. |
| **Pager** | Fixed-size page I/O (`pread`/`pwrite`/`fsync`), a page cache, dirty tracking, and a free-page list. |

### On-disk format

```
page 0 (header)  "QCRAFT01" | page count | free-list head | catalog page
heap page        next page | slot count | data start | slots[(offset,len)] ... free ... row data
B+tree leaf      is_leaf | n | next leaf | keys[255] | RowIds[255]
B+tree internal  is_leaf | n |           | keys[340] | children[341]
free page        next free page
```

Rows use a compact binary encoding: a column count, then for each value a type tag and its payload.

## Quick start

Requirements: a C++17 compiler (GCC 9+ or Clang 10+), CMake 3.16+, and Linux or macOS. GoogleTest is used from the system if installed, otherwise it is downloaded automatically.

```bash
git clone https://github.com/abhiram-naik/querycraft.git
cd querycraft
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j

./build/querycraft mydata.db              # interactive REPL (omit the file for in-memory)
./build/querycraft demo.db < examples/demo.sql   # run a script

ctest --test-dir build --output-on-failure      # run the unit tests
./build/qc_bench                                # micro benchmark
./build/querycraft_server --port 8080           # web playground at http://localhost:8080
```

REPL meta commands: `.help`, `.tables`, `.schema [table]`, `.timer on|off`, `.exit`.

Run with Docker:

```bash
docker build -t querycraft .
docker run -p 10000:10000 querycraft      # open http://localhost:10000
```

## Benchmark

`./build/qc_bench` (Release build, in-memory database, 100,000 rows, run on a 4-vCPU cloud Linux VM):

| Operation | Time |
|---|---|
| Insert 100,000 rows (batches of 500) | ~310 ms |
| Point lookup by primary key (B+tree) | **~3 µs** per query |
| Same-size table, filter on a non-indexed column (full scan) | ~10 ms per query |
| Range scan of 1,000 keys (B+tree) | ~0.26 ms |

The index makes point lookups roughly **3,000× faster** than a full scan at this size. Numbers vary by machine.

## Web playground API

| Method and path | Description |
|---|---|
| `GET /` | The playground page |
| `POST /api/query` | Body: SQL text. Header `X-Session-Id`. Returns `{"results":[{"columns","rows","message","rowsAffected","truncated"}], "error", "elapsedMs"}` |
| `GET /api/schema` | Tables in the session's database |
| `POST /api/reset` | Restore the sample data |
| `GET /healthz` | Health check |

Sandboxing: there is one in-memory database per session id, capped at 8 MiB. Results are capped at 500 rows, request bodies at 16 KiB, and the server allows at most 64 concurrent connections. Idle sessions are dropped after 30 minutes, and the least recently used session is evicted when 500 are active.

## Project layout

```
src/            engine: value, lexer, parser, pager, table_heap, btree, catalog, executor, database, format
src/main.cpp    REPL
src/server/     HTTP server + playground (session sandboxing)
web/index.html  playground UI (plain HTML/CSS/JS, no build step)
tests/          GoogleTest suites
tools/bench.cpp micro benchmark
examples/       sample SQL script
```

## Limitations and roadmap

These are deliberate scope cuts. [INTERVIEW_NOTES.md](INTERVIEW_NOTES.md) explains the trade-offs.

- No `JOIN`s, subqueries or `DISTINCT` yet. Each query reads a single table.
- Only an `INTEGER PRIMARY KEY` index. There is no `CREATE INDEX` on other columns.
- No transactions or write-ahead log. Each statement is flushed and `fsync`ed, but a crash in the middle of a flush can leave the file inconsistent.
- The page cache never evicts, so the working set must fit in RAM.
- B+tree deletes are lazy: nodes are not merged, so the tree never shrinks.
- Single writer. The REPL is single-threaded, and the playground serializes queries with a mutex.

Planned next: a WAL with `BEGIN/COMMIT/ROLLBACK`, an LRU buffer pool with pin counts, secondary indexes, and nested-loop and hash joins.

## License

MIT
