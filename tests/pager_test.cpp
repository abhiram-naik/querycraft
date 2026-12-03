#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <filesystem>

#include "pager.h"
#include "value.h"

using namespace qc;

namespace {
std::string tempPath(const char* name) {
  auto p = std::filesystem::temp_directory_path() / name;
  std::filesystem::remove(p);
  return p.string();
}
}  // namespace

TEST(Pager, AllocateGrowsFile) {
  Pager p("");
  EXPECT_EQ(p.pageCount(), 1u);  // header only
  EXPECT_EQ(p.allocate(), 1u);
  EXPECT_EQ(p.allocate(), 2u);
  EXPECT_EQ(p.pageCount(), 3u);
}

TEST(Pager, FreeListReusesPages) {
  Pager p("");
  PageId a = p.allocate();
  PageId b = p.allocate();
  p.free(a);
  p.free(b);
  EXPECT_EQ(p.freeListLength(), 2u);
  EXPECT_EQ(p.allocate(), b);  // LIFO
  EXPECT_EQ(p.allocate(), a);
  EXPECT_EQ(p.freeListLength(), 0u);
  EXPECT_EQ(p.pageCount(), 3u);
}

TEST(Pager, PagesSurviveReopen) {
  std::string path = tempPath("qc_pager_test.db");
  {
    Pager p(path);
    PageId id = p.allocate();
    std::strcpy(p.get(id) + 100, "hello pages");
    p.markDirty(id);
    p.flush();
  }
  {
    Pager p(path);
    EXPECT_EQ(p.pageCount(), 2u);
    EXPECT_STREQ(p.get(1) + 100, "hello pages");
  }
  std::filesystem::remove(path);
}

TEST(Pager, RejectsForeignFiles) {
  std::string path = tempPath("qc_not_a_db.db");
  {
    FILE* f = std::fopen(path.c_str(), "wb");
    std::string junk(kPageSize, 'x');
    std::fwrite(junk.data(), 1, junk.size(), f);
    std::fclose(f);
  }
  EXPECT_THROW(Pager p(path), DbError);
  std::filesystem::remove(path);
}

TEST(Pager, MaxPagesLimit) {
  Pager p("");
  p.setMaxPages(3);
  p.allocate();
  p.allocate();
  EXPECT_THROW(p.allocate(), DbError);
}
