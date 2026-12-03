#include "btree.h"

#include <algorithm>
#include <cstring>
#include <vector>

#include "value.h"

namespace qc {

namespace {

constexpr uint32_t kKeysOffset = 8;
constexpr uint32_t kLeafValuesOffset = kKeysOffset + BPlusTree::kLeafCapacity * 8;
constexpr uint32_t kChildrenOffset = kKeysOffset + BPlusTree::kInternalCapacity * 8;

// In-memory copy of a node. Nodes are small (one page), so decoding into
// vectors keeps the split logic simple and readable.
struct Node {
  bool leaf = true;
  PageId next = kNoPage;
  std::vector<int64_t> keys;
  std::vector<uint64_t> values;   // leaf
  std::vector<PageId> children;   // internal (keys.size() + 1 entries)
};

Node load(Pager& pager, PageId id) {
  const char* p = pager.get(id);
  Node n;
  n.leaf = p[0] == 1;
  uint16_t count;
  std::memcpy(&count, p + 2, 2);
  std::memcpy(&n.next, p + 4, 4);
  n.keys.resize(count);
  if (count) std::memcpy(n.keys.data(), p + kKeysOffset, count * 8);
  if (n.leaf) {
    n.values.resize(count);
    if (count) std::memcpy(n.values.data(), p + kLeafValuesOffset, count * 8);
  } else {
    n.children.resize(count + 1u);
    std::memcpy(n.children.data(), p + kChildrenOffset, (count + 1u) * 4);
  }
  return n;
}

void store(Pager& pager, PageId id, const Node& n) {
  char* p = pager.get(id);
  std::memset(p, 0, kPageSize);
  p[0] = n.leaf ? 1 : 0;
  auto count = static_cast<uint16_t>(n.keys.size());
  std::memcpy(p + 2, &count, 2);
  std::memcpy(p + 4, &n.next, 4);
  if (count) std::memcpy(p + kKeysOffset, n.keys.data(), count * 8);
  if (n.leaf) {
    if (count) std::memcpy(p + kLeafValuesOffset, n.values.data(), count * 8);
  } else {
    std::memcpy(p + kChildrenOffset, n.children.data(), n.children.size() * 4);
  }
  pager.markDirty(id);
}

// Index of the child that may contain `key`: the number of separators <= key.
size_t childIndex(const Node& n, int64_t key) {
  return static_cast<size_t>(std::upper_bound(n.keys.begin(), n.keys.end(), key) - n.keys.begin());
}

}  // namespace

BPlusTree::BPlusTree(Pager& pager, PageId& root, int leafCapacity, int internalCapacity)
    : pager_(pager), root_(root), leafCap_(leafCapacity), internalCap_(internalCapacity) {
  if (leafCap_ < 3 || leafCap_ > kLeafCapacity || internalCap_ < 3 || internalCap_ > kInternalCapacity)
    throw DbError("internal error: bad B+tree capacity");
}

PageId BPlusTree::create(Pager& pager) {
  PageId id = pager.allocate();
  Node leaf;
  store(pager, id, leaf);
  return id;
}

PageId BPlusTree::findLeaf(int64_t key) {
  PageId id = root_;
  while (true) {
    Node n = load(pager_, id);
    if (n.leaf) return id;
    id = n.children[childIndex(n, key)];
  }
}

PageId BPlusTree::leftmostLeaf() {
  PageId id = root_;
  while (true) {
    Node n = load(pager_, id);
    if (n.leaf) return id;
    id = n.children[0];
  }
}

std::optional<uint64_t> BPlusTree::find(int64_t key) {
  Node n = load(pager_, findLeaf(key));
  auto it = std::lower_bound(n.keys.begin(), n.keys.end(), key);
  if (it == n.keys.end() || *it != key) return std::nullopt;
  return n.values[static_cast<size_t>(it - n.keys.begin())];
}

bool BPlusTree::insert(int64_t key, uint64_t value) {
  bool inserted = false;
  std::optional<Split> split = insertInto(root_, key, value, inserted);
  if (split) {
    // The root split: grow the tree by one level.
    Node newRoot;
    newRoot.leaf = false;
    newRoot.keys = {split->separator};
    newRoot.children = {root_, split->right};
    PageId id = pager_.allocate();
    store(pager_, id, newRoot);
    root_ = id;
  }
  return inserted;
}

std::optional<BPlusTree::Split> BPlusTree::insertInto(PageId id, int64_t key, uint64_t value,
                                                      bool& inserted) {
  Node n = load(pager_, id);
  if (n.leaf) {
    auto it = std::lower_bound(n.keys.begin(), n.keys.end(), key);
    if (it != n.keys.end() && *it == key) return std::nullopt;  // duplicate
    auto pos = it - n.keys.begin();
    n.keys.insert(it, key);
    n.values.insert(n.values.begin() + pos, value);
    inserted = true;
    if (static_cast<int>(n.keys.size()) <= leafCap_) {
      store(pager_, id, n);
      return std::nullopt;
    }
    // Leaf split: right half moves to a new page; the first key of the right
    // half is *copied* up as the separator.
    size_t mid = n.keys.size() / 2;
    Node right;
    right.leaf = true;
    right.keys.assign(n.keys.begin() + static_cast<long>(mid), n.keys.end());
    right.values.assign(n.values.begin() + static_cast<long>(mid), n.values.end());
    right.next = n.next;
    n.keys.resize(mid);
    n.values.resize(mid);
    PageId rightId = pager_.allocate();
    n.next = rightId;
    store(pager_, rightId, right);
    store(pager_, id, n);
    return Split{right.keys.front(), rightId};
  }

  size_t ci = childIndex(n, key);
  std::optional<Split> childSplit = insertInto(n.children[ci], key, value, inserted);
  if (!childSplit) return std::nullopt;
  n.keys.insert(n.keys.begin() + static_cast<long>(ci), childSplit->separator);
  n.children.insert(n.children.begin() + static_cast<long>(ci) + 1, childSplit->right);
  if (static_cast<int>(n.keys.size()) <= internalCap_) {
    store(pager_, id, n);
    return std::nullopt;
  }
  // Internal split: the middle key *moves* up (it is not kept in either half).
  size_t mid = n.keys.size() / 2;
  int64_t up = n.keys[mid];
  Node right;
  right.leaf = false;
  right.keys.assign(n.keys.begin() + static_cast<long>(mid) + 1, n.keys.end());
  right.children.assign(n.children.begin() + static_cast<long>(mid) + 1, n.children.end());
  n.keys.resize(mid);
  n.children.resize(mid + 1);
  PageId rightId = pager_.allocate();
  store(pager_, rightId, right);
  store(pager_, id, n);
  return Split{up, rightId};
}

bool BPlusTree::erase(int64_t key) {
  PageId leafId = findLeaf(key);
  Node n = load(pager_, leafId);
  auto it = std::lower_bound(n.keys.begin(), n.keys.end(), key);
  if (it == n.keys.end() || *it != key) return false;
  auto pos = it - n.keys.begin();
  n.keys.erase(it);
  n.values.erase(n.values.begin() + pos);
  store(pager_, leafId, n);
  return true;
}

void BPlusTree::scan(std::optional<int64_t> lo, bool loInclusive, std::optional<int64_t> hi,
                     bool hiInclusive, const std::function<bool(int64_t, uint64_t)>& fn) {
  PageId id = lo ? findLeaf(*lo) : leftmostLeaf();
  while (id != kNoPage) {
    Node n = load(pager_, id);
    for (size_t i = 0; i < n.keys.size(); ++i) {
      int64_t k = n.keys[i];
      if (lo && (k < *lo || (!loInclusive && k == *lo))) continue;
      if (hi && (k > *hi || (!hiInclusive && k == *hi))) return;
      if (!fn(k, n.values[i])) return;
    }
    id = n.next;
  }
}

void BPlusTree::destroy() {
  destroyRec(root_);
  root_ = kNoPage;
}

void BPlusTree::destroyRec(PageId id) {
  Node n = load(pager_, id);
  if (!n.leaf)
    for (PageId c : n.children) destroyRec(c);
  pager_.free(id);
}

int BPlusTree::height() {
  int h = 1;
  for (PageId id = root_;; ++h) {
    Node n = load(pager_, id);
    if (n.leaf) return h;
    id = n.children[0];
  }
}

void BPlusTree::validate() {
  int leafDepth = -1;
  validateRec(root_, std::nullopt, std::nullopt, 1, leafDepth);
  // Leaf chain must be globally sorted.
  std::optional<int64_t> prev;
  for (PageId id = leftmostLeaf(); id != kNoPage;) {
    Node n = load(pager_, id);
    for (int64_t k : n.keys) {
      if (prev && k <= *prev) throw DbError("btree corrupt: leaf chain out of order");
      prev = k;
    }
    id = n.next;
  }
}

void BPlusTree::validateRec(PageId id, std::optional<int64_t> lo, std::optional<int64_t> hi,
                            int depth, int& leafDepth) {
  Node n = load(pager_, id);
  for (size_t i = 0; i < n.keys.size(); ++i) {
    if (i > 0 && n.keys[i] <= n.keys[i - 1]) throw DbError("btree corrupt: keys out of order");
    if (lo && n.keys[i] < *lo) throw DbError("btree corrupt: key below lower bound");
    if (hi && n.keys[i] >= *hi) throw DbError("btree corrupt: key above upper bound");
  }
  if (n.leaf) {
    if (static_cast<int>(n.keys.size()) > leafCap_) throw DbError("btree corrupt: leaf overflow");
    if (leafDepth == -1) leafDepth = depth;
    if (leafDepth != depth) throw DbError("btree corrupt: leaves at different depths");
    return;
  }
  if (static_cast<int>(n.keys.size()) > internalCap_) throw DbError("btree corrupt: node overflow");
  for (size_t i = 0; i < n.children.size(); ++i) {
    std::optional<int64_t> clo = i == 0 ? lo : std::optional<int64_t>(n.keys[i - 1]);
    std::optional<int64_t> chi = i == n.keys.size() ? hi : std::optional<int64_t>(n.keys[i]);
    validateRec(n.children[i], clo, chi, depth + 1, leafDepth);
  }
}

}  // namespace qc
