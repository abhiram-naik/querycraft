#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <random>

#include "btree.h"
#include "value.h"

using namespace qc;

class BTreeTest : public ::testing::TestWithParam<std::pair<int, int>> {};

// Random inserts/erases checked against std::map, with small fan-outs to force
// many splits and a deep tree.
TEST_P(BTreeTest, MatchesStdMap) {
  auto [leafCap, internalCap] = GetParam();
  Pager pager("");
  PageId root = BPlusTree::create(pager);
  BPlusTree tree(pager, root, leafCap, internalCap);
  std::map<int64_t, uint64_t> model;
  std::mt19937_64 rng(1234);
  std::uniform_int_distribution<int64_t> keyDist(-5000, 5000);

  for (int i = 0; i < 6000; ++i) {
    int64_t k = keyDist(rng);
    if (rng() % 4 == 0) {
      EXPECT_EQ(tree.erase(k), model.erase(k) == 1);
    } else {
      uint64_t v = rng();
      bool inserted = model.emplace(k, v).second;
      EXPECT_EQ(tree.insert(k, v), inserted);
    }
  }
  tree.validate();
  if (leafCap < 10) {  // small fan-out must produce a deep tree
    EXPECT_GE(tree.height(), 3);
  }

  for (int64_t k = -5100; k <= 5100; k += 7) {
    auto it = model.find(k);
    auto got = tree.find(k);
    ASSERT_EQ(got.has_value(), it != model.end()) << "key " << k;
    if (got) {
      EXPECT_EQ(*got, it->second);
    }
  }

  std::vector<int64_t> all;
  tree.scan(std::nullopt, true, std::nullopt, true, [&](int64_t k, uint64_t) {
    all.push_back(k);
    return true;
  });
  ASSERT_EQ(all.size(), model.size());
  EXPECT_TRUE(std::is_sorted(all.begin(), all.end()));

  // Range scan with exclusive/inclusive bounds.
  std::vector<int64_t> range, expected;
  tree.scan(-100, false, 250, true, [&](int64_t k, uint64_t) {
    range.push_back(k);
    return true;
  });
  for (auto& [k, v] : model)
    if (k > -100 && k <= 250) expected.push_back(k);
  EXPECT_EQ(range, expected);
}

INSTANTIATE_TEST_SUITE_P(Fanouts, BTreeTest,
                         ::testing::Values(std::make_pair(3, 3), std::make_pair(4, 5),
                                           std::make_pair(BPlusTree::kLeafCapacity,
                                                          BPlusTree::kInternalCapacity)));

TEST(BTree, SequentialInsertsAndEarlyStop) {
  Pager pager("");
  PageId root = BPlusTree::create(pager);
  BPlusTree tree(pager, root);
  for (int64_t k = 0; k < 100000; ++k) ASSERT_TRUE(tree.insert(k, static_cast<uint64_t>(k * 2)));
  tree.validate();
  EXPECT_EQ(tree.height(), 3);  // 100k keys at ~128-255 per leaf
  EXPECT_EQ(*tree.find(77777), 155554u);
  int visited = 0;
  tree.scan(500, true, std::nullopt, true, [&](int64_t, uint64_t) { return ++visited < 10; });
  EXPECT_EQ(visited, 10);
}

TEST(BTree, DestroyFreesAllPages) {
  Pager pager("");
  PageId root = BPlusTree::create(pager);
  BPlusTree tree(pager, root, 4, 4);
  for (int64_t k = 0; k < 500; ++k) tree.insert(k, 0);
  uint32_t used = pager.pageCount() - 1;
  tree.destroy();
  EXPECT_EQ(pager.freeListLength(), used);
}
