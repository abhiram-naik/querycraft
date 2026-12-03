#include "pager.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

#include "value.h"

namespace qc {

namespace {
constexpr char kMagic[8] = {'Q', 'C', 'R', 'A', 'F', 'T', '0', '1'};
constexpr uint32_t kOffPageCount = 8;
constexpr uint32_t kOffFreeHead = 12;
constexpr uint32_t kOffCatalog = 16;

std::string sysError(const std::string& what) { return what + ": " + std::strerror(errno); }
}  // namespace

Pager::Pager(const std::string& path) {
  if (!path.empty()) {
    fd_ = ::open(path.c_str(), O_RDWR | O_CREAT, 0644);
    if (fd_ < 0) throw DbError(sysError("cannot open '" + path + "'"));
    struct stat st {};
    if (::fstat(fd_, &st) != 0) throw DbError(sysError("cannot stat '" + path + "'"));
    if (st.st_size > 0) {
      if (st.st_size % kPageSize != 0) {
        ::close(fd_);
        throw DbError("'" + path + "' is not a QueryCraft database (bad size)");
      }
      char* header = get(0);
      if (std::memcmp(header, kMagic, sizeof(kMagic)) != 0) {
        ::close(fd_);
        fd_ = -1;
        throw DbError("'" + path + "' is not a QueryCraft database (bad magic)");
      }
      return;
    }
  }
  // Fresh database: build the header page.
  auto page = std::make_unique<char[]>(kPageSize);
  std::memset(page.get(), 0, kPageSize);
  std::memcpy(page.get(), kMagic, sizeof(kMagic));
  cache_[0] = std::move(page);
  writeU32(0, kOffPageCount, 1);
  markDirty(0);
  flush();
}

Pager::~Pager() {
  if (fd_ >= 0) {
    try {
      flush();
    } catch (...) {
      // Destructors must not throw; data from the last statement was
      // already flushed by Database after each write statement.
    }
    ::close(fd_);
  }
}

char* Pager::get(PageId id) {
  auto it = cache_.find(id);
  if (it != cache_.end()) return it->second.get();
  auto page = std::make_unique<char[]>(kPageSize);
  std::memset(page.get(), 0, kPageSize);
  if (fd_ >= 0) {
    ssize_t n = ::pread(fd_, page.get(), kPageSize, static_cast<off_t>(id) * kPageSize);
    if (n < 0) throw DbError(sysError("read failed"));
    // n < kPageSize only happens for a page allocated but never flushed; it stays zeroed.
    ++diskReads_;
  }
  char* raw = page.get();
  cache_[id] = std::move(page);
  return raw;
}

void Pager::markDirty(PageId id) { dirty_.insert(id); }

uint32_t Pager::readU32(PageId page, uint32_t offset) {
  uint32_t v;
  std::memcpy(&v, get(page) + offset, 4);
  return v;
}

void Pager::writeU32(PageId page, uint32_t offset, uint32_t value) {
  std::memcpy(get(page) + offset, &value, 4);
  markDirty(page);
}

uint32_t Pager::pageCount() const {
  uint32_t v;
  std::memcpy(&v, cache_.at(0).get() + kOffPageCount, 4);
  return v;
}

PageId Pager::catalogPage() { return readU32(0, kOffCatalog); }
void Pager::setCatalogPage(PageId id) { writeU32(0, kOffCatalog, id); }

uint32_t Pager::freeListLength() {
  uint32_t n = 0;
  for (PageId p = readU32(0, kOffFreeHead); p != kNoPage; p = readU32(p, 0)) ++n;
  return n;
}

PageId Pager::allocate() {
  PageId id = readU32(0, kOffFreeHead);
  if (id != kNoPage) {
    writeU32(0, kOffFreeHead, readU32(id, 0));  // pop free list
  } else {
    id = pageCount();
    if (maxPages_ != 0 && id >= maxPages_)
      throw DbError("database size limit reached (" + std::to_string(maxPages_) + " pages)");
    writeU32(0, kOffPageCount, id + 1);  // grow the file
  }
  char* p = get(id);
  std::memset(p, 0, kPageSize);
  markDirty(id);
  return id;
}

void Pager::free(PageId id) {
  if (id == kNoPage || id >= pageCount()) throw DbError("internal error: freeing invalid page");
  char* p = get(id);
  std::memset(p, 0, kPageSize);
  writeU32(id, 0, readU32(0, kOffFreeHead));  // push onto free list
  writeU32(0, kOffFreeHead, id);
}

void Pager::flush() {
  if (fd_ < 0) {
    dirty_.clear();
    return;
  }
  if (dirty_.empty()) return;
  // Write data pages first and the header last, so a crash mid-flush is
  // less likely to leave the header pointing at pages that were never written.
  for (PageId id : dirty_) {
    if (id == 0) continue;
    ssize_t n = ::pwrite(fd_, cache_.at(id).get(), kPageSize, static_cast<off_t>(id) * kPageSize);
    if (n != static_cast<ssize_t>(kPageSize)) throw DbError(sysError("write failed"));
    ++diskWrites_;
  }
  if (dirty_.count(0)) {
    ssize_t n = ::pwrite(fd_, cache_.at(0).get(), kPageSize, 0);
    if (n != static_cast<ssize_t>(kPageSize)) throw DbError(sysError("write failed"));
    ++diskWrites_;
  }
  if (::fsync(fd_) != 0) throw DbError(sysError("fsync failed"));
  dirty_.clear();
}

}  // namespace qc
