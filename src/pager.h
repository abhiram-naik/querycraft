// pager.h - fixed-size page I/O on top of a single database file.
//
// File layout: the file is an array of 4 KiB pages. Page 0 is the header:
//   [0..8)   magic "QCRAFT01"
//   [8..12)  u32 page count
//   [12..16) u32 head of the free-page list (0 = empty)
//   [16..20) u32 first page of the catalog chain (0 = no catalog yet)
// A free page stores the id of the next free page in its first 4 bytes.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace qc {

constexpr uint32_t kPageSize = 4096;
using PageId = uint32_t;
// Page 0 is always the header, so 0 doubles as "no page".
constexpr PageId kNoPage = 0;

class Pager {
 public:
  // Opens (or creates) the file at `path`. An empty path gives a purely
  // in-memory database that is never written to disk.
  explicit Pager(const std::string& path);
  ~Pager();
  Pager(const Pager&) = delete;
  Pager& operator=(const Pager&) = delete;

  // Returns a pointer to the cached page, reading it from disk on first use.
  // Pages stay cached for the lifetime of the Pager, so the pointer remains
  // valid (no eviction; see INTERVIEW_NOTES.md for the trade-off).
  char* get(PageId id);

  // Must be called after modifying a page so flush() writes it back.
  void markDirty(PageId id);

  // Returns a zeroed page, reusing one from the free list when possible.
  PageId allocate();

  // Puts a page on the free list.
  void free(PageId id);

  // Writes all dirty pages and fsyncs the file.
  void flush();

  uint32_t pageCount() const;
  uint32_t freeListLength();
  PageId catalogPage();
  void setCatalogPage(PageId id);
  bool inMemory() const { return fd_ < 0; }

  // Caps the file at `n` pages (0 = unlimited). Used by the web playground
  // so one visitor cannot exhaust server memory.
  void setMaxPages(uint32_t n) { maxPages_ = n; }

  // Statistics (handy for tests and EXPLAIN-style debugging).
  uint64_t diskReads() const { return diskReads_; }
  uint64_t diskWrites() const { return diskWrites_; }

 private:
  uint32_t readU32(PageId page, uint32_t offset);
  void writeU32(PageId page, uint32_t offset, uint32_t value);

  int fd_ = -1;
  uint32_t maxPages_ = 0;
  std::unordered_map<PageId, std::unique_ptr<char[]>> cache_;
  std::unordered_set<PageId> dirty_;
  uint64_t diskReads_ = 0;
  uint64_t diskWrites_ = 0;
};

}  // namespace qc
