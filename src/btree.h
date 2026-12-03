// btree.h - disk-resident B+tree mapping INTEGER keys to RowIds.
//
// Used as the primary-key index of a table. Every node is one page:
//   [0]     u8  1 = leaf, 0 = internal
//   [2..4)  u16 key count n
//   [4..8)  u32 next leaf (leaves only; links leaves left-to-right for range scans)
//   [8..)   keys: int64[capacity]
//   then    leaf:     values  uint64[capacity]  (RowIds)
//           internal: children u32[capacity + 1]
//
// Internal node invariant: child[i] holds keys k with key[i-1] <= k < key[i].
// Deletes are "lazy": the key is removed from its leaf but nodes are never
// merged or rebalanced (same trade-off several production engines make);
// lookups and scans stay correct, the tree just doesn't shrink.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>

#include "pager.h"

namespace qc {

class BPlusTree {
 public:
  // Maximum fan-out that fits in a 4 KiB page.
  static constexpr int kLeafCapacity = (kPageSize - 8) / 16;          // 255
  static constexpr int kInternalCapacity = (kPageSize - 8 - 4) / 12;  // 340

  // `root` is updated in place when the root splits. Smaller capacities can
  // be passed by tests to force deep trees with few keys.
  BPlusTree(Pager& pager, PageId& root, int leafCapacity = kLeafCapacity,
            int internalCapacity = kInternalCapacity);

  // Allocates an empty tree (a single leaf) and returns its root page.
  static PageId create(Pager& pager);

  // Returns false (and changes nothing) if the key already exists.
  bool insert(int64_t key, uint64_t value);
  std::optional<uint64_t> find(int64_t key);
  // Returns false if the key was not present.
  bool erase(int64_t key);

  // Visits keys in ascending order within the optional bounds.
  // Return false from the callback to stop early.
  void scan(std::optional<int64_t> lo, bool loInclusive, std::optional<int64_t> hi, bool hiInclusive,
            const std::function<bool(int64_t key, uint64_t value)>& fn);

  // Frees every page of the tree.
  void destroy();

  int height();  // 1 = just a root leaf
  // Checks ordering and separator invariants; throws on corruption. For tests.
  void validate();

 private:
  struct Split {
    int64_t separator;
    PageId right;
  };
  std::optional<Split> insertInto(PageId node, int64_t key, uint64_t value, bool& inserted);
  PageId findLeaf(int64_t key);
  PageId leftmostLeaf();
  void destroyRec(PageId node);
  void validateRec(PageId node, std::optional<int64_t> lo, std::optional<int64_t> hi, int depth,
                   int& leafDepth);

  Pager& pager_;
  PageId& root_;
  int leafCap_;
  int internalCap_;
};

}  // namespace qc
