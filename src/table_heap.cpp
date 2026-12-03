#include "table_heap.h"

#include <cstring>
#include <vector>

#include "value.h"

namespace qc {

namespace {

constexpr uint32_t kHeaderSize = 8;
constexpr uint32_t kSlotSize = 4;

template <typename T>
T rd(const char* p, uint32_t off) {
  T v;
  std::memcpy(&v, p + off, sizeof(T));
  return v;
}

template <typename T>
void wr(char* p, uint32_t off, T v) {
  std::memcpy(p + off, &v, sizeof(T));
}

struct PageView {
  char* p;
  PageId next() const { return rd<uint32_t>(p, 0); }
  void setNext(PageId n) { wr<uint32_t>(p, 0, n); }
  uint16_t slotCount() const { return rd<uint16_t>(p, 4); }
  void setSlotCount(uint16_t n) { wr<uint16_t>(p, 4, n); }
  uint32_t dataStart() const {
    uint16_t v = rd<uint16_t>(p, 6);
    return v == 0 ? kPageSize : v;  // 0 encodes "end of page" for a fresh page
  }
  void setDataStart(uint32_t v) { wr<uint16_t>(p, 6, static_cast<uint16_t>(v == kPageSize ? 0 : v)); }
  uint16_t slotOffset(uint16_t s) const { return rd<uint16_t>(p, kHeaderSize + s * kSlotSize); }
  uint16_t slotLength(uint16_t s) const { return rd<uint16_t>(p, kHeaderSize + s * kSlotSize + 2); }
  void setSlot(uint16_t s, uint16_t off, uint16_t len) {
    wr<uint16_t>(p, kHeaderSize + s * kSlotSize, off);
    wr<uint16_t>(p, kHeaderSize + s * kSlotSize + 2, len);
  }
  uint32_t freeSpace() const { return dataStart() - (kHeaderSize + slotCount() * kSlotSize); }
};

}  // namespace

PageId TableHeap::create(Pager& pager) { return pager.allocate(); }

bool TableHeap::tryInsertInto(PageId page, std::string_view bytes, RowId& out) {
  PageView v{pager_.get(page)};
  // Reuse a deleted slot if there is one, otherwise we need a new slot entry.
  int reuse = -1;
  for (uint16_t s = 0; s < v.slotCount(); ++s) {
    if (v.slotLength(s) == 0) { reuse = s; break; }
  }
  uint32_t need = static_cast<uint32_t>(bytes.size()) + (reuse < 0 ? kSlotSize : 0);
  if (v.freeSpace() < need) {
    compact(page);
    if (v.freeSpace() < need) return false;
  }
  uint16_t slot = reuse >= 0 ? static_cast<uint16_t>(reuse) : v.slotCount();
  if (reuse < 0) {
    if (v.slotCount() == 0xFFFF) return false;
    v.setSlotCount(v.slotCount() + 1);
  }
  uint32_t off = v.dataStart() - static_cast<uint32_t>(bytes.size());
  std::memcpy(v.p + off, bytes.data(), bytes.size());
  v.setDataStart(off);
  v.setSlot(slot, static_cast<uint16_t>(off), static_cast<uint16_t>(bytes.size()));
  pager_.markDirty(page);
  out = makeRowId(page, slot);
  return true;
}

// Slides live rows to the end of the page to merge the holes left by deletes.
// Slot numbers do not change, so RowIds stay valid.
void TableHeap::compact(PageId page) {
  PageView v{pager_.get(page)};
  std::vector<char> copy(v.p, v.p + kPageSize);
  PageView old{copy.data()};
  uint32_t end = kPageSize;
  for (uint16_t s = 0; s < old.slotCount(); ++s) {
    uint16_t len = old.slotLength(s);
    if (len == 0) continue;
    end -= len;
    std::memcpy(v.p + end, copy.data() + old.slotOffset(s), len);
    v.setSlot(s, static_cast<uint16_t>(end), len);
  }
  v.setDataStart(end);
  pager_.markDirty(page);
}

RowId TableHeap::insert(std::string_view bytes) {
  if (bytes.size() > kMaxRowSize)
    throw DbError("row too large (" + std::to_string(bytes.size()) + " bytes, max " +
                  std::to_string(kMaxRowSize) + ")");
  RowId rid;
  if (tryInsertInto(last_, bytes, rid)) return rid;
  PageId fresh = pager_.allocate();
  PageView{pager_.get(last_)}.setNext(fresh);
  pager_.markDirty(last_);
  last_ = fresh;
  if (!tryInsertInto(fresh, bytes, rid)) throw DbError("internal error: row does not fit in empty page");
  return rid;
}

std::optional<std::string> TableHeap::get(RowId rid) {
  PageId page = rowIdPage(rid);
  uint16_t slot = rowIdSlot(rid);
  if (page == kNoPage || page >= pager_.pageCount()) return std::nullopt;
  PageView v{pager_.get(page)};
  if (slot >= v.slotCount() || v.slotLength(slot) == 0) return std::nullopt;
  return std::string(v.p + v.slotOffset(slot), v.slotLength(slot));
}

void TableHeap::erase(RowId rid) {
  PageId page = rowIdPage(rid);
  uint16_t slot = rowIdSlot(rid);
  PageView v{pager_.get(page)};
  if (slot >= v.slotCount() || v.slotLength(slot) == 0) throw DbError("internal error: erase of missing row");
  v.setSlot(slot, 0, 0);
  pager_.markDirty(page);
}

RowId TableHeap::update(RowId rid, std::string_view bytes) {
  if (bytes.size() > kMaxRowSize) throw DbError("row too large");
  PageId page = rowIdPage(rid);
  uint16_t slot = rowIdSlot(rid);
  PageView v{pager_.get(page)};
  uint16_t oldLen = v.slotLength(slot);
  if (bytes.size() <= oldLen) {  // fits where it is
    std::memcpy(v.p + v.slotOffset(slot), bytes.data(), bytes.size());
    v.setSlot(slot, v.slotOffset(slot), static_cast<uint16_t>(bytes.size()));
    pager_.markDirty(page);
    return rid;
  }
  erase(rid);
  return insert(bytes);
}

void TableHeap::scan(const std::function<bool(RowId, std::string_view)>& fn) {
  for (PageId page = first_; page != kNoPage;) {
    PageView v{pager_.get(page)};
    PageId next = v.next();
    for (uint16_t s = 0; s < v.slotCount(); ++s) {
      uint16_t len = v.slotLength(s);
      if (len == 0) continue;
      if (!fn(makeRowId(page, s), std::string_view(v.p + v.slotOffset(s), len))) return;
    }
    page = next;
  }
}

void TableHeap::destroy() {
  for (PageId page = first_; page != kNoPage;) {
    PageId next = PageView{pager_.get(page)}.next();
    pager_.free(page);
    page = next;
  }
  first_ = last_ = kNoPage;
}

}  // namespace qc
