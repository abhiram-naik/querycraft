// table_heap.h - unordered row storage in a linked list of slotted pages.
//
// Heap page layout:
//   [0..4)  u32 next page in this table's chain (0 = last)
//   [4..6)  u16 slot count
//   [6..8)  u16 start of row data (data grows down from the end of the page)
//   [8..)   slot array, 4 bytes per slot: u16 offset, u16 length (0 = deleted)
//
// A row is addressed by a RowId = (page id << 16) | slot number. RowIds are
// stable while a row lives in place, which is what the B+tree index stores.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "pager.h"

namespace qc {

using RowId = uint64_t;

inline RowId makeRowId(PageId page, uint16_t slot) { return (static_cast<uint64_t>(page) << 16) | slot; }
inline PageId rowIdPage(RowId r) { return static_cast<PageId>(r >> 16); }
inline uint16_t rowIdSlot(RowId r) { return static_cast<uint16_t>(r & 0xFFFF); }

// Largest encoded row that fits in an empty page together with its slot.
constexpr uint32_t kMaxRowSize = kPageSize - 8 - 4;

class TableHeap {
 public:
  // `first` / `last` are the table's heap chain endpoints (stored in the
  // catalog). They are updated in place when the chain grows.
  TableHeap(Pager& pager, PageId& first, PageId& last) : pager_(pager), first_(first), last_(last) {}

  // Creates an empty heap (one page) and returns its id.
  static PageId create(Pager& pager);

  RowId insert(std::string_view bytes);
  std::optional<std::string> get(RowId rid);
  void erase(RowId rid);

  // Rewrites a row. Stays in place when the new bytes fit in the old slot,
  // otherwise moves the row and returns its new RowId.
  RowId update(RowId rid, std::string_view bytes);

  // Visits every live row in storage order. Return false from the callback to stop.
  void scan(const std::function<bool(RowId, std::string_view)>& fn);

  // Returns every page of the chain to the pager's free list.
  void destroy();

 private:
  bool tryInsertInto(PageId page, std::string_view bytes, RowId& out);
  void compact(PageId page);

  Pager& pager_;
  PageId& first_;
  PageId& last_;
};

}  // namespace qc
