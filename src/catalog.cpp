#include "catalog.h"

#include <algorithm>
#include <cctype>
#include <cstring>

#include "value.h"

namespace qc {

// Catalog chain page layout: u32 next page, u32 bytes used, then payload.
namespace {
constexpr uint32_t kChainHeader = 8;
constexpr uint32_t kChainPayload = kPageSize - kChainHeader;

void putU32(std::string& out, uint32_t v) { out.append(reinterpret_cast<const char*>(&v), 4); }
void putStr(std::string& out, const std::string& s) {
  putU32(out, static_cast<uint32_t>(s.size()));
  out += s;
}

struct Reader {
  const std::string& buf;
  size_t pos = 0;
  uint32_t u32() {
    if (pos + 4 > buf.size()) throw DbError("corrupt catalog");
    uint32_t v;
    std::memcpy(&v, buf.data() + pos, 4);
    pos += 4;
    return v;
  }
  uint8_t u8() {
    if (pos + 1 > buf.size()) throw DbError("corrupt catalog");
    return static_cast<uint8_t>(buf[pos++]);
  }
  std::string str() {
    uint32_t n = u32();
    if (pos + n > buf.size()) throw DbError("corrupt catalog");
    std::string s = buf.substr(pos, n);
    pos += n;
    return s;
  }
};
}  // namespace

std::string lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

int TableInfo::primaryKey() const {
  for (size_t i = 0; i < columns.size(); ++i)
    if (columns[i].primaryKey) return static_cast<int>(i);
  return -1;
}

int TableInfo::findColumn(const std::string& n) const {
  std::string l = lower(n);
  for (size_t i = 0; i < columns.size(); ++i)
    if (lower(columns[i].name) == l) return static_cast<int>(i);
  return -1;
}

Catalog::Catalog(Pager& pager) : pager_(pager) { load(); }

TableInfo* Catalog::find(const std::string& name) {
  auto it = tables_.find(lower(name));
  return it == tables_.end() ? nullptr : &it->second;
}

TableInfo& Catalog::add(TableInfo info) {
  std::string key = lower(info.name);
  return tables_[key] = std::move(info);
}

void Catalog::remove(const std::string& name) { tables_.erase(lower(name)); }

std::vector<std::string> Catalog::tableNames() const {
  std::vector<std::string> out;
  for (const auto& [_, t] : tables_) out.push_back(t.name);
  return out;
}

void Catalog::load() {
  std::string blob;
  for (PageId p = pager_.catalogPage(); p != kNoPage;) {
    const char* page = pager_.get(p);
    uint32_t next, used;
    std::memcpy(&next, page, 4);
    std::memcpy(&used, page + 4, 4);
    if (used > kChainPayload) throw DbError("corrupt catalog page");
    blob.append(page + kChainHeader, used);
    p = next;
  }
  if (blob.empty()) return;
  Reader r{blob};
  uint32_t count = r.u32();
  for (uint32_t i = 0; i < count; ++i) {
    TableInfo t;
    t.name = r.str();
    t.heapFirst = r.u32();
    t.heapLast = r.u32();
    t.indexRoot = r.u32();
    uint32_t ncols = r.u32();
    for (uint32_t c = 0; c < ncols; ++c) {
      ColumnDef col;
      col.name = r.str();
      col.type = static_cast<Type>(r.u8());
      uint8_t flags = r.u8();
      col.primaryKey = flags & 1;
      col.notNull = flags & 2;
      t.columns.push_back(std::move(col));
    }
    add(std::move(t));
  }
}

void Catalog::save() {
  std::string blob;
  putU32(blob, static_cast<uint32_t>(tables_.size()));
  for (const auto& [_, t] : tables_) {
    putStr(blob, t.name);
    putU32(blob, t.heapFirst);
    putU32(blob, t.heapLast);
    putU32(blob, t.indexRoot);
    putU32(blob, static_cast<uint32_t>(t.columns.size()));
    for (const ColumnDef& c : t.columns) {
      putStr(blob, c.name);
      blob.push_back(static_cast<char>(c.type));
      blob.push_back(static_cast<char>((c.primaryKey ? 1 : 0) | (c.notNull ? 2 : 0)));
    }
  }

  // Free the old chain, then write the new one.
  for (PageId p = pager_.catalogPage(); p != kNoPage;) {
    uint32_t next;
    std::memcpy(&next, pager_.get(p), 4);
    pager_.free(p);
    p = next;
  }
  PageId first = kNoPage, prev = kNoPage;
  for (size_t off = 0; off < blob.size(); off += kChainPayload) {
    PageId id = pager_.allocate();
    char* page = pager_.get(id);
    auto used = static_cast<uint32_t>(std::min<size_t>(kChainPayload, blob.size() - off));
    std::memcpy(page + 4, &used, 4);
    std::memcpy(page + kChainHeader, blob.data() + off, used);
    pager_.markDirty(id);
    if (prev == kNoPage) first = id;
    else {
      std::memcpy(pager_.get(prev), &id, 4);
      pager_.markDirty(prev);
    }
    prev = id;
  }
  pager_.setCatalogPage(first);
}

}  // namespace qc
