# QueryCraft: interview notes

## 30-second pitch

> "QueryCraft is a small relational database I wrote from scratch in C++17. SQL goes through a hand-written lexer and recursive-descent parser into an AST. The executor runs it against a page-based storage engine: rows live in slotted heap pages, and the primary key is indexed by a disk-resident B+tree. A simple planner looks at the WHERE clause and picks an index lookup, a range scan, or a full table scan, and `EXPLAIN` shows the choice. Everything is stored in one file of 4 KB pages, so data survives restarts. On 100k rows an indexed lookup takes about 3 µs against about 10 ms for a full scan. There are 52 GoogleTest tests running under AddressSanitizer in CI. I also wrote a small HTTP server for it, so there's a live web playground where every visitor gets a sandboxed database."

## How a query flows (be able to draw this)

1. **Lexer** (`lexer.cpp`): characters become tokens. Keywords are plain identifiers; the parser matches them case-insensitively.
2. **Parser** (`parser.cpp`): recursive descent, one function per grammar rule. Expression precedence comes from the call chain: `parseOr → parseAnd → parseNot → parseComparison → parseAdditive → parseMultiplicative → parseUnary → parsePrimary`. A deeper function binds tighter. `-5` is folded into a literal so the planner can use it as an index bound.
3. **Binder** (`bindExpr`): resolves column names to indexes once per query, so evaluation doesn't do string lookups for every row.
4. **Planner** (`chooseAccessPath`): splits WHERE on top-level `AND`, collects `pk <op> integer-literal` terms, and tightens a `[lo, hi]` range. `id = 3 AND id = 4` becomes "no rows". `OR` falls back to a full scan.
5. **Executor**: fetches candidate rows (index or scan), re-checks the full WHERE (the index only has to return a superset), then projects, groups, sorts, and applies OFFSET/LIMIT.
6. **Storage**: the heap, B+tree and catalog all read and write pages through the **Pager**. After each write statement the catalog is saved and dirty pages are flushed and `fsync`ed.

## Design decisions and trade-offs (the most likely questions)

**Why a B+tree and not a hash index?**
A B+tree supports range queries (`id BETWEEN`, `ORDER BY id`) because the leaves are sorted and linked. A hash index only answers equality. A B+tree also has a high fan-out (255 keys per leaf, 340 per internal node in a 4 KB page), so 100k keys fit in a height of 3, which means about 3 page reads per lookup.

**Why B+tree rather than B-tree?**
All values live in the leaves, so internal nodes hold only keys and fit more of them per page. That gives a shorter tree, and a range scan is just walking the leaf chain.

**Leaf split vs internal split.**
In a leaf split, the first key of the new right leaf is *copied* up, because the key must stay in a leaf. In an internal split, the middle key *moves* up and is not kept in either half. The root splitting is the only way the tree gets taller, so all leaves stay at the same depth.

**Deletes don't rebalance. Isn't that wrong?**
It's a deliberate simplification. Lookups and scans stay correct; underfull leaves just waste some space. Some production systems make similar trade-offs and rely on periodic rebuilds or vacuuming instead of eager merging. Adding merge and borrow is the next step.

**Slotted pages: why?**
Rows are variable-length. A slot array at the front of the page, with row data growing from the back, lets a row move *inside* its page (during compaction) without its RowId changing. The index stores RowIds, so stable RowIds mean compaction never has to touch the index.

**What happens when an UPDATE makes a row bigger?**
If the new row fits in the old slot it's rewritten in place. Otherwise it's deleted and re-inserted, which gives it a new RowId, so the index entry is updated too.

**How is `UPDATE t SET id = 3 - id` (swapping keys) handled?**
UPDATE runs in phases: (1) compute every new row from the *old* rows; (2) check primary-key uniqueness against the final state; (3) erase all old keys from the index, then write rows and insert all new keys. Doing per-row checks would wrongly reject the swap.

**Atomicity.**
A statement is validated before it writes anything, so a constraint error in row 3 of a 5-row INSERT changes nothing. There is **no WAL**, so a power cut in the middle of a flush could corrupt the file. The pager writes data pages before the header to make that less likely, but that is not a guarantee. The real fix is a write-ahead log: append page images or redo records, fsync the log, then apply, and replay the log on startup.

**Buffer pool.**
The pager caches every page it has touched and never evicts, so pointers into pages stay valid without pin counts. This is simple and fast, but memory grows with the database. The production approach is a fixed-size buffer pool with LRU or clock eviction, pin/unpin, and write-back of dirty pages on eviction.

**NULL semantics.**
Three-valued logic: comparisons with NULL give NULL, `NULL AND false = false`, `NULL OR true = true`, and WHERE keeps only rows where the condition is *true*. So `WHERE NOT salary > 75` does not return rows with NULL salary. `COUNT(*)` counts rows; `COUNT(col)`, `SUM` and `AVG` skip NULLs.

**Why not use a parser generator (yacc/ANTLR)?**
SQL's subset here is small. A hand-written parser gives better error messages (with positions), has no build-time dependency, and shows I understand grammars and precedence.

**Why write my own HTTP server instead of using a library?**
The playground only needs three endpoints, and I wanted to show the socket layer: `bind/listen/accept`, reading until `\r\n\r\n`, honouring `Content-Length`, timeouts with `SO_RCVTIMEO`, and a cap on concurrent connection threads. It is intentionally minimal (one request per connection, no keep-alive, no TLS, because Render terminates HTTPS in front of it).

**How is the playground made safe for strangers?**
Each visitor's id maps to their own **in-memory** database, so nobody touches disk or anyone else's data. There are hard caps: 8 MiB of pages per database, 500 result rows, 16 KiB request body, and 64 concurrent connections. Idle sessions expire after 30 minutes, and the least recently used session is evicted at 500 sessions. Queries can't loop (no recursion or joins), so the size cap also bounds CPU time.

## Complexity cheat sheet

| Operation | Cost |
|---|---|
| PK point lookup | O(log_f n) page reads (f ≈ 255) |
| PK range scan returning k rows | O(log_f n + k) |
| Non-indexed filter | O(n) |
| INSERT | O(log_f n) index + O(1) heap (append to last page) |
| ORDER BY | O(m log m) on m matching rows (in memory) |
| GROUP BY | O(m log g) with an ordered map over g groups |

## Testing story

- **Randomized B+tree test**: 6,000 random inserts and erases compared against `std::map`, run with fan-outs of 3, 4/5 and the real 255/340. Small fan-outs force deep trees and many splits. A `validate()` method checks key order, separator bounds, equal leaf depth, and the sorted leaf chain.
- **Index vs scan equivalence**: the same predicate answered through the index (`id > 1500`) and through a forced full scan (`id + 0 > 1500`) must return identical rows.
- **Persistence**: write 3,000 rows, delete and update some, close, reopen twice, and verify the data, the schema and that the index still enforces uniqueness.
- **Page reuse**: after `DROP TABLE`, new data reuses freed pages and the file doesn't grow.
- **Playground**: session isolation, reset, LRU eviction, size and row limits, and bad requests.
- CI runs everything under **AddressSanitizer + UBSan** with GCC and Clang, and also builds and curls the Docker image.

## Demo script (2 minutes)

1. Open the live playground and click **Revenue per city** to show GROUP BY, SUM and ORDER BY.
2. Click **Range scan vs full scan** to show the planner choosing the index vs a full scan.
3. Click **Constraint error** to show the duplicate primary key being rejected.
4. In a terminal: `./build/querycraft test.db`, insert some rows, `.exit`, reopen, and `SELECT` to show persistence.
5. Run `./build/qc_bench` to show about 3 µs indexed vs about 10 ms scanned.

## If asked "what would you build next?"

1. **WAL + transactions** (`BEGIN/COMMIT/ROLLBACK`) with crash recovery.
2. **Buffer pool** with LRU eviction and pin counts.
3. **Secondary indexes** (`CREATE INDEX`), using a composite key of (value, RowId) for non-unique columns.
4. **Joins**: a nested-loop join first, then a hash join, with the planner choosing the build side.
5. **Volcano-style iterators** (`open/next/close`) instead of materializing all rows, so `LIMIT` stops early and memory stays bounded.

## Numbers to remember

- Page size **4 KiB**, leaf fan-out **255**, internal fan-out **340**.
- 100k rows: insert **~310 ms**, PK lookup **~3 µs**, full scan **~10 ms**.
- **52** unit tests, **2** compilers, sanitizers on.
