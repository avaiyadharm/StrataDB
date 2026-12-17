#pragma once

#include <array>
#include <compare>  // IWYU pragma: keep (required by RecordId::operator<=>)
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <vector>

namespace stratadb::storage {

inline constexpr std::size_t page_size = 4096;
inline constexpr std::size_t page_header_size = 32;
inline constexpr std::size_t slot_size = 16;
inline constexpr std::size_t max_record_size = page_size - page_header_size - slot_size;

using PageId = std::uint32_t;
using HeapOwner = std::uint32_t;
enum class FileFormat : std::uint32_t { storage = 1, relational = 2, transactional = 3 };
inline constexpr HeapOwner catalog_owner = 1;
using SlotId = std::uint16_t;
using Bytes = std::vector<std::byte>;
using DatabaseIdentity = std::array<std::byte, 16>;
using PageImage = std::array<std::byte, page_size>;

enum class PageType : std::uint16_t {
    metadata = 1, heap = 2, free = 3, index_anchor = 4, index_leaf = 5, index_internal = 6
};

constexpr bool is_index_page(PageType type) {
    return type == PageType::index_anchor || type == PageType::index_leaf ||
           type == PageType::index_internal;
}
enum class SlotState : std::uint8_t { deleted, live, forwarding, internal };

struct RecordId {
    PageId page;
    SlotId slot;
    auto operator<=>(const RecordId&) const = default;
};

class CorruptionError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class Page {
public:
    static Page create(PageId id, PageType type, HeapOwner owner = 0);
    static Page metadata(FileFormat format);
    static Page decode(PageImage image, PageId expected_id);

    PageId id() const;
    PageType type() const;
    HeapOwner heap_owner() const;
    FileFormat file_format() const;
    DatabaseIdentity database_identity() const;
    std::size_t count() const;
    std::size_t free_space() const;
    PageImage encode() const;
    std::span<const std::byte> index_payload() const;
    void set_index_payload(std::span<const std::byte> payload);

    std::size_t payload_offset(SlotId slot) const;
    SlotState state(SlotId slot) const;
    RecordId target(SlotId slot) const;
    // The returned span borrows this page until it is mutated or destroyed.
    std::span<const std::byte> record(SlotId slot) const;
    SlotId insert(std::span<const std::byte> payload, SlotState state = SlotState::live);
    void replace(SlotId slot, std::span<const std::byte> payload);
    void erase(SlotId slot);
    void redirect(SlotId slot, RecordId target);

private:
    explicit Page(PageImage image) : image_(image) {}
    void require_slot(SlotId slot) const;
    void rewrite(SlotId slot, SlotState state, std::span<const std::byte> payload,
                 RecordId target = {});
    void validate() const;

    friend class DiskManager;
    std::weak_ptr<const void> owner_;
    std::uint64_t generation_ = 0;
    PageImage image_;
};

}  // namespace stratadb::storage
