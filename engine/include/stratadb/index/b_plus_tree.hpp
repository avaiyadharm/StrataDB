#pragma once

#include "stratadb/buffer/buffer_pool.hpp"

#include <compare>  // IWYU pragma: keep (required by IndexEntry::operator<=>)
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>
#include <string>
#include <string_view>

namespace stratadb::index {

struct IndexEntry {
    std::int64_t key;
    storage::RecordId record;
    auto operator<=>(const IndexEntry&) const = default;
};

class BPlusTree {
public:
    static std::unique_ptr<BPlusTree> create(std::shared_ptr<buffer::BufferPool> pages,
                                             std::uint16_t capacity = 64);
    BPlusTree(std::shared_ptr<buffer::BufferPool> pages, storage::PageId anchor);

    storage::PageId anchor() const noexcept { return anchor_; }
    bool insert(std::int64_t key, storage::RecordId record);
    bool erase(std::int64_t key, storage::RecordId record);
    std::vector<storage::RecordId> find(std::int64_t key) const;
    std::optional<IndexEntry> lower_bound(std::int64_t key) const;
    std::optional<IndexEntry> upper_bound(std::int64_t key) const;
    std::vector<IndexEntry> range(std::int64_t lower, std::int64_t upper) const;
    // The optional predicate independently verifies record references against the owning heap.
    void validate(const std::function<bool(storage::RecordId)>& record_exists = {}) const;
    void for_each(const std::function<bool(IndexEntry)>& visit) const;
    void for_each_from(std::int64_t key, const std::function<bool(IndexEntry)>& visit) const;
    struct NodeInfo {
        storage::PageId id;
        bool leaf;
        storage::PageId next;
        std::vector<IndexEntry> keys;
        std::vector<storage::PageId> children;
        std::string path;
        std::size_t depth;
        std::uint16_t capacity;
    };
    std::vector<NodeInfo> topology(std::size_t limit = 128, std::string_view path = {}) const;
    void drop();
    void sync();

private:
    struct Node;
    struct Insertion;
    struct Bounds;

    BPlusTree(std::shared_ptr<buffer::BufferPool> pages, storage::PageId anchor,
              std::uint16_t capacity);
    Node read_node(storage::PageId id) const;
    void write_node(const Node& node);
    storage::PageId allocate_node(bool leaf);
    void set_root(storage::PageId id);
    void require_operable() const;
    storage::PageId leaf_for(IndexEntry entry) const;
    IndexEntry minimum(storage::PageId id) const;
    void refresh(Node& node) const;
    bool underfull(const Node& node) const;
    Insertion insert_into(storage::PageId id, IndexEntry entry);
    bool erase_from(storage::PageId id, IndexEntry entry);
    void rebalance(Node& parent, std::size_t child);
    void visit_from(IndexEntry entry, const std::function<bool(IndexEntry)>& visit) const;

    std::shared_ptr<buffer::BufferPool> pages_;
    std::shared_ptr<const void> lease_;
    storage::PageId anchor_;
    storage::PageId root_ = 0;
    std::uint16_t capacity_ = 0;
    bool failed_ = false;
    mutable std::mutex mutex_;
};

}  // namespace stratadb::index
