#include <gtest/gtest.h>

#include <map>

#include "table_heap.h"
#include "value.h"

using namespace qc;

TEST(TableHeap, InsertGetEraseUpdate) {
  Pager pager("");
  PageId first = TableHeap::create(pager), last = first;
  TableHeap heap(pager, first, last);
  RowId a = heap.insert("alpha");
  RowId b = heap.insert("beta");
  EXPECT_EQ(*heap.get(a), "alpha");
  EXPECT_EQ(*heap.get(b), "beta");
  heap.erase(a);
  EXPECT_FALSE(heap.get(a).has_value());
  EXPECT_EQ(heap.update(b, "bet"), b);  // shrinks in place
  EXPECT_EQ(*heap.get(b), "bet");
  RowId moved = heap.update(b, std::string(500, 'z'));
  EXPECT_EQ(heap.get(moved)->size(), 500u);
}

TEST(TableHeap, SpillsAcrossPagesAndScansEverything) {
  Pager pager("");
  PageId first = TableHeap::create(pager), last = first;
  TableHeap heap(pager, first, last);
  std::map<RowId, std::string> expected;
  for (int i = 0; i < 2000; ++i) {
    std::string row = "row-" + std::to_string(i) + std::string(static_cast<size_t>(i % 50), '.');
    expected[heap.insert(row)] = row;
  }
  EXPECT_NE(first, last);  // needed more than one page
  std::map<RowId, std::string> seen;
  heap.scan([&](RowId rid, std::string_view bytes) {
    seen[rid] = std::string(bytes);
    return true;
  });
  EXPECT_EQ(seen, expected);
}

TEST(TableHeap, CompactionReclaimsDeletedSpace) {
  Pager pager("");
  PageId first = TableHeap::create(pager), last = first;
  TableHeap heap(pager, first, last);
  std::vector<RowId> rids;
  for (int i = 0; i < 30; ++i) rids.push_back(heap.insert(std::string(100, 'a')));
  ASSERT_EQ(first, last);  // 30 * 104 bytes fits in one page
  for (int i = 0; i < 30; i += 2) heap.erase(rids[static_cast<size_t>(i)]);
  // These only fit if the page compacts the holes left by the deletes.
  for (int i = 0; i < 10; ++i) heap.insert(std::string(150, 'b'));
  EXPECT_EQ(first, last);
  for (int i = 1; i < 30; i += 2) EXPECT_EQ(*heap.get(rids[static_cast<size_t>(i)]), std::string(100, 'a'));
}

TEST(TableHeap, RejectsOversizedRow) {
  Pager pager("");
  PageId first = TableHeap::create(pager), last = first;
  TableHeap heap(pager, first, last);
  EXPECT_THROW(heap.insert(std::string(kPageSize, 'x')), DbError);
}

TEST(TableHeap, RowEncodingRoundTrip) {
  Row row = {Value::integer(-7), Value::real(2.5), Value::text("hi 'there'"), Value::null()};
  EXPECT_EQ(decodeRow(encodeRow(row)), row);
}
