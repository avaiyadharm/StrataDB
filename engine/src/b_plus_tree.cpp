#include "stratadb/index/b_plus_tree.hpp"

#include "encoding.hpp"

#include <algorithm>
#include <charconv>
#include <array>
#include <bit>
#include <limits>
#include <set>
#include <span>
#include <stdexcept>
#include <utility>

namespace stratadb::index {
using namespace storage;
using encoding::read;
using encoding::write;

namespace {
constexpr std::uint32_t anchor_magic = 0x58444953;  // SIDX
constexpr std::uint32_t node_magic = 0x444e4953;    // SIND
constexpr std::uint16_t index_format = 1;
constexpr std::size_t node_header = 16;
constexpr std::size_t entry_size = 14;
constexpr std::size_t branch_size = entry_size + sizeof(PageId);
constexpr auto max_capacity = (page_size - page_header_size - node_header) / branch_size;
constexpr unsigned max_depth = std::numeric_limits<PageId>::digits;

bool valid_record(RecordId record) {
    return record.page != 0 && record.slot < (page_size - page_header_size) / slot_size;
}

IndexEntry read_entry(std::span<const std::byte> bytes, std::size_t at) {
    return {std::bit_cast<std::int64_t>(read<std::uint64_t>(bytes, at)),
            {read<PageId>(bytes, at + 8), read<SlotId>(bytes, at + 12)}};
}

void write_entry(std::span<std::byte> bytes, std::size_t at, IndexEntry entry) {
    write(bytes, at, std::bit_cast<std::uint64_t>(entry.key));
    write(bytes, at + 8, entry.record.page);
    write(bytes, at + 12, entry.record.slot);
}

std::size_t child_for(const std::vector<IndexEntry>& separators, IndexEntry entry) {
    return static_cast<std::size_t>(std::ranges::upper_bound(separators, entry) - separators.begin());
}

bool zero_padding(std::span<const std::byte> bytes) {
    return std::ranges::all_of(bytes, [](auto byte) { return byte == std::byte{0}; });
}
}  // namespace

struct BPlusTree::Node {
    PageId id;
    bool leaf;
    PageId next = 0;
    std::vector<IndexEntry> keys;
    std::vector<PageId> children;
};

struct BPlusTree::Insertion {
    bool inserted = false;
    bool minimum_changed = false;
    PageId right = 0;
};

struct BPlusTree::Bounds {
    std::optional<IndexEntry> minimum;
    std::optional<IndexEntry> maximum;
    unsigned depth;
};

BPlusTree::BPlusTree(std::shared_ptr<buffer::BufferPool> pages, PageId anchor,
                     std::uint16_t capacity)
    : pages_(std::move(pages)), anchor_(anchor), capacity_(capacity) {
    if (!pages_ || anchor_ == 0) throw std::invalid_argument("Index requires a pool and anchor");
    lease_ = pages_->claim_index(anchor_);
}

BPlusTree::BPlusTree(std::shared_ptr<buffer::BufferPool> pages, PageId anchor)
    : BPlusTree(std::move(pages), anchor, 0) {
    {
        const auto guard = pages_->read(anchor_);
        if (guard.page().type() != PageType::index_anchor) throw CorruptionError("Invalid index anchor");
        const auto bytes = guard.page().index_payload();
        capacity_ = read<std::uint16_t>(bytes, 6);
        root_ = read<PageId>(bytes, 8);
        if (read<std::uint32_t>(bytes, 0) != anchor_magic ||
            read<std::uint16_t>(bytes, 4) != index_format ||
            capacity_ < 3 || capacity_ > max_capacity || !zero_padding(bytes.subspan(12)) ||
            root_ == 0 || root_ >= pages_->page_count()) {
            throw CorruptionError("Malformed or unsupported index anchor");
        }
    }
    validate();
}

std::unique_ptr<BPlusTree> BPlusTree::create(std::shared_ptr<buffer::BufferPool> pages,
                                             std::uint16_t capacity) {
    if (!pages || capacity < 3 || capacity > max_capacity) {
        throw std::invalid_argument("Invalid B+ Tree capacity or buffer pool");
    }
    const PageId anchor = pages->allocate(PageType::index_anchor).page().id();
    auto tree = std::unique_ptr<BPlusTree>(new BPlusTree(std::move(pages), anchor, capacity));
    const auto root = tree->allocate_node(true);
    tree->write_node({root, true, 0, {}, {}});
    tree->set_root(root);
    return tree;
}

void BPlusTree::require_operable() const {
    if (failed_) throw std::logic_error("Index is unavailable after a failed mutation or sync");
}

PageId BPlusTree::allocate_node(bool leaf) {
    return pages_->allocate(leaf ? PageType::index_leaf : PageType::index_internal).page().id();
}

void BPlusTree::set_root(PageId id) {
    std::array<std::byte, 12> bytes{};
    write(bytes, 0, anchor_magic);
    write(bytes, 4, index_format);
    write(bytes, 6, capacity_);
    write(bytes, 8, id);
    pages_->write(anchor_).set_index_payload(bytes);
    root_ = id;
}

BPlusTree::Node BPlusTree::read_node(PageId id) const {
    if (id == 0 || id >= pages_->page_count()) throw CorruptionError("Invalid index node reference");
    const auto guard = pages_->read_if_allocated(id);
    if (!guard) throw CorruptionError("Index references an unallocated page");
    const auto type = guard->page().type();
    if (type != PageType::index_leaf && type != PageType::index_internal) {
        throw CorruptionError("Unexpected index node page type");
    }
    const bool leaf = type == PageType::index_leaf;
    const auto bytes = guard->page().index_payload();
    const auto count = read<std::uint16_t>(bytes, 8);
    const auto link = read<PageId>(bytes, 12);
    if (read<std::uint32_t>(bytes, 0) != node_magic || read<PageId>(bytes, 4) != anchor_ ||
        count > capacity_ || read<std::uint16_t>(bytes, 10) != 0) {
        throw CorruptionError("Invalid index node header or ownership");
    }
    Node node{id, leaf, leaf ? link : 0, {}, {}};
    node.keys.reserve(count);
    if (!leaf) {
        node.children.reserve(static_cast<std::size_t>(count) + 1);
        node.children.push_back(link);
    }
    const auto stride = leaf ? entry_size : branch_size;
    for (std::size_t i = 0; i < count; ++i) {
        const auto at = node_header + i * stride;
        const auto key = read_entry(bytes, at);
        if (!valid_record(key.record) || (!node.keys.empty() && node.keys.back() >= key)) {
            throw CorruptionError("Unsorted or invalid index entry");
        }
        node.keys.push_back(key);
        if (!leaf) node.children.push_back(read<PageId>(bytes, at + entry_size));
    }
    if (!zero_padding(bytes.subspan(node_header + count * stride))) {
        throw CorruptionError("Bad index node padding");
    }
    return node;
}

void BPlusTree::write_node(const Node& node) {
    const auto stride = node.leaf ? entry_size : branch_size;
    Bytes bytes(node_header + node.keys.size() * stride);
    write(bytes, 0, node_magic);
    write(bytes, 4, anchor_);
    write(bytes, 8, static_cast<std::uint16_t>(node.keys.size()));
    write(bytes, 12, node.leaf ? node.next : node.children.front());
    for (std::size_t i = 0; i < node.keys.size(); ++i) {
        const auto at = node_header + i * stride;
        write_entry(bytes, at, node.keys[i]);
        if (!node.leaf) write(bytes, at + entry_size, node.children[i + 1]);
    }
    pages_->write(node.id).set_index_payload(bytes);
}

PageId BPlusTree::leaf_for(IndexEntry entry) const {
    auto id = root_;
    for (unsigned depth = 0; depth <= max_depth; ++depth) {
        const auto node = read_node(id);
        if (node.leaf) return id;
        id = node.children[child_for(node.keys, entry)];
    }
    throw CorruptionError("Index descent exceeded maximum depth");
}

IndexEntry BPlusTree::minimum(PageId id) const {
    for (unsigned depth = 0; depth <= max_depth; ++depth) {
        const auto node = read_node(id);
        if (node.leaf) {
            if (node.keys.empty()) throw CorruptionError("Empty non-root leaf");
            return node.keys.front();
        }
        id = node.children.front();
    }
    throw CorruptionError("Index descent exceeded maximum depth");
}

void BPlusTree::refresh(Node& node) const {
    node.keys.clear();
    for (std::size_t i = 1; i < node.children.size(); ++i) {
        node.keys.push_back(minimum(node.children[i]));
    }
}

BPlusTree::Insertion BPlusTree::insert_into(PageId id, IndexEntry entry) {
    auto node = read_node(id);
    Insertion result{true, false, 0};
    if (node.leaf) {
        const auto pos = std::ranges::lower_bound(node.keys, entry);
        if (pos != node.keys.end() && *pos == entry) return {};
        result.minimum_changed = pos == node.keys.begin();
        node.keys.insert(pos, entry);
    } else {
        const auto child = child_for(node.keys, entry);
        const auto nested = insert_into(node.children[child], entry);
        if (!nested.inserted || (!nested.minimum_changed && !nested.right)) return nested;
        result.minimum_changed = child == 0 && nested.minimum_changed;
        if (nested.right) {
            node.children.insert(node.children.begin() + static_cast<std::ptrdiff_t>(child + 1),
                                 nested.right);
        }
        refresh(node);
    }
    if (node.keys.size() <= capacity_) {
        write_node(node);
        return result;
    }

    Node right{allocate_node(node.leaf), node.leaf, node.next, {}, {}};
    if (node.leaf) {
        const auto middle = node.keys.begin() + static_cast<std::ptrdiff_t>(node.keys.size() / 2);
        right.keys.assign(middle, node.keys.end());
        node.keys.erase(middle, node.keys.end());
        node.next = right.id;
    } else {
        const auto middle = node.children.begin() + static_cast<std::ptrdiff_t>(node.children.size() / 2);
        right.children.assign(middle, node.children.end());
        node.children.erase(middle, node.children.end());
        refresh(node);
        refresh(right);
    }
    write_node(right);
    write_node(node);
    result.right = right.id;
    return result;
}

bool BPlusTree::insert(std::int64_t key, RecordId record) {
    if (!valid_record(record)) throw std::invalid_argument("Invalid index record ID");
    std::lock_guard lock(mutex_);
    require_operable();
    try {
        const auto result = insert_into(root_, {key, record});
        if (result.right) {
            Node root{allocate_node(false), false, 0, {}, {root_, result.right}};
            refresh(root);
            write_node(root);
            set_root(root.id);
        }
        return result.inserted;
    } catch (...) {
        failed_ = true;
        throw;
    }
}

bool BPlusTree::underfull(const Node& node) const {
    return node.keys.size() < (node.leaf ? (static_cast<std::size_t>(capacity_) + 1) / 2
                                         : static_cast<std::size_t>(capacity_) / 2);
}

void BPlusTree::rebalance(Node& parent, std::size_t child_index) {
    auto child = read_node(parent.children[child_index]);
    if (!underfull(child)) return;

    const auto borrow = [&](Node& sibling, bool from_left) {
        if (child.leaf) {
            if (from_left) {
                child.keys.insert(child.keys.begin(), sibling.keys.back());
                sibling.keys.pop_back();
            } else {
                child.keys.push_back(sibling.keys.front());
                sibling.keys.erase(sibling.keys.begin());
            }
        } else {
            if (from_left) {
                child.children.insert(child.children.begin(), sibling.children.back());
                sibling.children.pop_back();
            } else {
                child.children.push_back(sibling.children.front());
                sibling.children.erase(sibling.children.begin());
            }
            refresh(sibling);
            refresh(child);
        }
        write_node(sibling);
        write_node(child);
    };
    const auto can_lend = [&](const Node& sibling) {
        const auto min_keys = child.leaf ? (static_cast<std::size_t>(capacity_) + 1) / 2
                                        : static_cast<std::size_t>(capacity_) / 2;
        return sibling.keys.size() > min_keys;
    };

    std::optional<Node> left;
    if (child_index != 0) {
        left = read_node(parent.children[child_index - 1]);
        if (can_lend(*left)) return borrow(*left, true);
    }
    std::optional<Node> right;
    if (child_index + 1 < parent.children.size()) {
        right = read_node(parent.children[child_index + 1]);
        if (can_lend(*right)) return borrow(*right, false);
    }
    if (!left && !right) throw CorruptionError("Underfull index node has no sibling");
    auto& survivor = left ? *left : child;
    const auto& removed = left ? child : *right;
    if (child.leaf) {
        survivor.keys.insert(survivor.keys.end(), removed.keys.begin(), removed.keys.end());
        survivor.next = removed.next;
    } else {
        survivor.children.insert(survivor.children.end(), removed.children.begin(), removed.children.end());
        refresh(survivor);
    }
    write_node(survivor);
    parent.children.erase(parent.children.begin() + static_cast<std::ptrdiff_t>(left ? child_index : child_index + 1));
    pages_->deallocate(removed.id);
}

bool BPlusTree::erase_from(PageId id, IndexEntry entry) {
    auto node = read_node(id);
    if (node.leaf) {
        const auto pos = std::ranges::lower_bound(node.keys, entry);
        if (pos == node.keys.end() || *pos != entry) return false;
        node.keys.erase(pos);
    } else {
        const auto child = child_for(node.keys, entry);
        if (!erase_from(node.children[child], entry)) return false;
        rebalance(node, child);
        refresh(node);
    }
    write_node(node);
    return true;
}

bool BPlusTree::erase(std::int64_t key, RecordId record) {
    std::lock_guard lock(mutex_);
    require_operable();
    try {
        if (!erase_from(root_, {key, record})) return false;
        const auto root = read_node(root_);
        if (!root.leaf && root.children.size() == 1) {
            set_root(root.children.front());
            pages_->deallocate(root.id);
        }
        return true;
    } catch (...) {
        failed_ = true;
        throw;
    }
}

void BPlusTree::visit_from(IndexEntry entry, const std::function<bool(IndexEntry)>& visit) const {
    auto id = leaf_for(entry);
    auto remaining = pages_->page_count();
    while (id != 0) {
        if (remaining-- == 0) throw CorruptionError("Cycle in index leaf chain");
        const auto node = read_node(id);
        if (!node.leaf) throw CorruptionError("Index leaf links to an internal node");
        for (auto i = std::ranges::lower_bound(node.keys, entry); i != node.keys.end(); ++i) {
            if (!visit(*i)) return;
        }
        id = node.next;
    }
}

std::vector<RecordId> BPlusTree::find(std::int64_t key) const {
    std::lock_guard lock(mutex_);
    require_operable();
    std::vector<RecordId> result;
    visit_from({key, {}}, [&](IndexEntry entry) {
        if (entry.key != key) return false;
        result.push_back(entry.record);
        return true;
    });
    return result;
}

std::optional<IndexEntry> BPlusTree::lower_bound(std::int64_t key) const {
    std::lock_guard lock(mutex_);
    require_operable();
    std::optional<IndexEntry> result;
    visit_from({key, {}}, [&](IndexEntry entry) { result = entry; return false; });
    return result;
}

std::optional<IndexEntry> BPlusTree::upper_bound(std::int64_t key) const {
    std::lock_guard lock(mutex_);
    require_operable();
    if (key == std::numeric_limits<std::int64_t>::max()) return {};
    std::optional<IndexEntry> result;
    visit_from({key + 1, {}}, [&](IndexEntry entry) { result = entry; return false; });
    return result;
}

std::vector<IndexEntry> BPlusTree::range(std::int64_t lower, std::int64_t upper) const {
    std::lock_guard lock(mutex_);
    require_operable();
    std::vector<IndexEntry> result;
    if (lower < upper) {
        visit_from({lower, {}}, [&](IndexEntry entry) {
            if (entry.key >= upper) return false;
            result.push_back(entry);
            return true;
        });
    }
    return result;
}

void BPlusTree::validate(const std::function<bool(RecordId)>& record_exists) const {
    std::lock_guard lock(mutex_);
    require_operable();
    std::set<PageId> visited;
    std::vector<std::pair<PageId, PageId>> leaves;
    const auto inspect = [&](auto&& self, PageId id, unsigned depth) -> Bounds {
        if (depth > max_depth || !visited.insert(id).second) {
            throw CorruptionError("Index cycle, duplicate child, or excessive depth");
        }
        const auto node = read_node(id);
        if ((depth != 0 && underfull(node)) || (depth == 0 && !node.leaf && node.keys.empty())) {
            throw CorruptionError("Invalid index node occupancy");
        }
        if (node.leaf) {
            leaves.emplace_back(id, node.next);
            for (const auto& key : node.keys) {
                if (record_exists && !record_exists(key.record)) {
                    throw CorruptionError("Index references an absent record");
                }
            }
            if (node.keys.empty()) return {{}, {}, depth};
            return {node.keys.front(), node.keys.back(), depth};
        }
        auto bounds = self(self, node.children.front(), depth + 1);
        for (std::size_t i = 1; i < node.children.size(); ++i) {
            const auto right = self(self, node.children[i], depth + 1);
            if (!bounds.maximum || !right.minimum || !right.maximum ||
                node.keys[i - 1] != *right.minimum || *bounds.maximum >= *right.minimum ||
                bounds.depth != right.depth) {
                throw CorruptionError("Invalid index separator, order, or leaf depth");
            }
            bounds.maximum = right.maximum;
        }
        return bounds;
    };
    inspect(inspect, root_, 0);
    for (std::size_t i = 0; i < leaves.size(); ++i) {
        const auto expected = i + 1 < leaves.size() ? leaves[i + 1].first : 0;
        if (leaves[i].second != expected) throw CorruptionError("Invalid index leaf chain");
    }
    const auto count = pages_->page_count();
    for (std::uint64_t i = 1; i < count; ++i) {
        const auto id = static_cast<PageId>(i);
        const auto type = pages_->page_type(id);
        if (type != PageType::index_leaf && type != PageType::index_internal) continue;
        const auto guard = pages_->read(id);
        const auto bytes = guard.page().index_payload();
        if (read<std::uint32_t>(bytes, 0) != node_magic ||
            (read<PageId>(bytes, 4) == anchor_ && !visited.contains(id))) {
            throw CorruptionError("Uninitialized or unreachable index node");
        }
    }
}

void BPlusTree::for_each(const std::function<bool(IndexEntry)>& visit) const {
    for_each_from(std::numeric_limits<std::int64_t>::min(), visit);
}

void BPlusTree::for_each_from(std::int64_t key, const std::function<bool(IndexEntry)>& visit) const {
    std::lock_guard lock(mutex_);
    require_operable();
    visit_from({key, {}}, visit);
}

std::vector<BPlusTree::NodeInfo> BPlusTree::topology(std::size_t limit, std::string_view path) const {
    if (!limit || limit > 256) throw std::invalid_argument("Expected a topology limit of 1 to 256 nodes");
    std::lock_guard lock(mutex_);
    require_operable();
    struct Visit { PageId page; std::string path; std::size_t depth; };
    Visit root{root_, "", 0};
    while (!path.empty()) {
        if (path.front() != '/' || root.depth >= 16) throw std::invalid_argument("Invalid subtree path");
        path.remove_prefix(1);
        std::size_t ordinal{};
        const auto [end, error] = std::from_chars(path.data(), path.data() + path.size(), ordinal);
        const auto parent = read_node(root.page);
        if (error != std::errc{} || ordinal >= parent.children.size())
            throw std::invalid_argument("Unknown subtree");
        path.remove_prefix(static_cast<std::size_t>(end - path.data()));
        root = {parent.children[ordinal], root.path + "/" + std::to_string(ordinal), root.depth + 1};
    }
    std::vector<Visit> queue{root};
    std::vector<NodeInfo> nodes;
    for (std::size_t i = 0; i < queue.size(); ++i) {
        const auto visit = queue[i];
        auto node = read_node(visit.page);
        for (std::size_t j = 0; j < node.children.size() && queue.size() < limit; ++j)
            queue.push_back({node.children[j], visit.path + "/" + std::to_string(j), visit.depth + 1});
        nodes.push_back({node.id, node.leaf, node.next, std::move(node.keys), std::move(node.children),
                         visit.path, visit.depth, capacity_});
    }
    return nodes;
}

void BPlusTree::drop() {
    validate();
    std::lock_guard lock(mutex_);
    require_operable();
    std::vector<PageId> ids{root_};
    for (std::size_t i = 0; i < ids.size(); ++i) {
        const auto node = read_node(ids[i]);
        ids.insert(ids.end(), node.children.begin(), node.children.end());
    }
    failed_ = true;
    for (const auto id : ids) pages_->deallocate(id);
    pages_->deallocate(anchor_);
    lease_.reset();
}

void BPlusTree::sync() {
    std::lock_guard lock(mutex_);
    require_operable();
    try {
        pages_->sync();
    } catch (...) {
        failed_ = true;
        throw;
    }
}
}  // namespace stratadb::index
