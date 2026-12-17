#include "stratadb/storage/page.hpp"

#include "encoding.hpp"

#include <algorithm>
#include <stdexcept>
#include <random>
#include <string_view>

namespace stratadb::storage {
namespace {

using encoding::read;
using encoding::write;

constexpr std::string_view page_magic = "SDPG";
constexpr std::string_view file_magic = "STRATADB";
constexpr std::size_t checksum_offset = 16;

std::size_t entry_offset(std::size_t slot) {
    return page_header_size + slot_size * slot;
}

bool carries_payload(SlotState state) {
    return state == SlotState::live || state == SlotState::internal;
}

bool all_zero(std::span<const std::byte> bytes) {
    return std::ranges::all_of(bytes, [](std::byte byte) { return byte == std::byte{0}; });
}

bool has_magic(std::span<const std::byte> bytes, std::string_view magic) {
    return std::ranges::equal(bytes.first(magic.size()), std::as_bytes(std::span(magic)));
}

std::uint32_t checksum(const PageImage& image) {
    std::uint32_t hash = 2166136261u;
    for (std::size_t i = 0; i < image.size(); ++i) {
        const auto value = (i >= checksum_offset && i < checksum_offset + 4)
                               ? 0u
                               : std::to_integer<std::uint32_t>(image[i]);
        hash = (hash ^ value) * 16777619u;
    }
    return hash;
}

void write_slot(PageImage& image, SlotId slot, SlotState state, std::uint16_t end,
                std::span<const std::byte> payload, RecordId target) {
    auto entry = std::span(image).subspan(entry_offset(slot), slot_size);
    std::ranges::fill(entry, std::byte{0});
    entry[0] = static_cast<std::byte>(state);
    if (carries_payload(state)) {
        const auto start = static_cast<std::uint16_t>(end - payload.size());
        write(entry, 2, start);
        write(entry, 4, static_cast<std::uint16_t>(payload.size()));
        std::ranges::copy(payload, std::span(image).subspan(start).begin());
        write(image, 12, start);
    } else if (state == SlotState::forwarding) {
        write(entry, 6, target.slot);
        write(entry, 8, target.page);
    }
}

}  // namespace

Page Page::create(PageId id, PageType type, HeapOwner owner) {
    if ((owner && type != PageType::heap) || (id == 0) != (type == PageType::metadata) ||
        (type != PageType::metadata && type != PageType::heap && type != PageType::free &&
         !is_index_page(type))) {
        throw std::invalid_argument("Invalid page type or ID");
    }
    PageImage image{};
    std::ranges::copy(std::as_bytes(std::span(page_magic)), image.begin());
    write(image, 4, id);
    write(image, 8, static_cast<std::uint16_t>(type));
    write(image, 12, static_cast<std::uint16_t>(page_size));
    write(image, 28, owner);
    if (type == PageType::metadata) {
        std::ranges::copy(std::as_bytes(std::span(file_magic)), std::span(image).subspan(32).begin());
        write(image, 40, std::uint32_t{1});
        write(image, 44, static_cast<std::uint32_t>(page_size));
    }
    return Page(image);
}

Page Page::metadata(FileFormat format) {
    auto page = create(0, PageType::metadata);
    write(page.image_, 40, static_cast<std::uint32_t>(format));
    if (format != FileFormat::storage) write(page.image_, 48, catalog_owner);
    if (format == FileFormat::transactional) {
        std::random_device random;
        for (std::size_t offset = 52; offset < 68; offset += 4) {
            write(page.image_, offset, static_cast<std::uint32_t>(random()));
        }
        if (all_zero(std::span(page.image_).subspan(52, 16))) page.image_[52] = std::byte{1};
    }
    return page;
}

DatabaseIdentity Page::database_identity() const {
    if (file_format() != FileFormat::transactional) throw std::logic_error("No transactional database ID");
    DatabaseIdentity identity{};
    std::ranges::copy(std::span(image_).subspan(52, identity.size()), identity.begin());
    return identity;
}

HeapOwner Page::heap_owner() const { return read<HeapOwner>(image_, 28); }

FileFormat Page::file_format() const {
    if (type() != PageType::metadata) throw std::logic_error("Expected database metadata");
    return static_cast<FileFormat>(read<std::uint32_t>(image_, 40));
}

Page Page::decode(PageImage image, PageId expected_id) {
    if (!has_magic(image, page_magic) || read<PageId>(image, 4) != expected_id ||
        read<std::uint32_t>(image, checksum_offset) != checksum(image)) {
        throw CorruptionError("Invalid page magic, ID, or checksum");
    }
    Page page(image);
    page.validate();
    return page;
}

PageId Page::id() const { return read<PageId>(image_, 4); }
PageType Page::type() const { return static_cast<PageType>(read<std::uint16_t>(image_, 8)); }
std::size_t Page::count() const { return read<std::uint16_t>(image_, 10); }

std::size_t Page::free_space() const {
    return read<std::uint16_t>(image_, 12) - entry_offset(count());
}

PageImage Page::encode() const {
    auto image = image_;
    write(image, checksum_offset, checksum(image));
    return image;
}

std::span<const std::byte> Page::index_payload() const {
    if (!is_index_page(type())) throw std::logic_error("Page does not hold an index payload");
    return std::span(image_).subspan(page_header_size);
}

void Page::set_index_payload(std::span<const std::byte> payload) {
    if (!is_index_page(type()) || payload.size() > page_size - page_header_size) {
        throw std::invalid_argument("Invalid index payload");
    }
    PageImage next = create(id(), type()).image_;
    std::ranges::copy(payload, next.begin() + page_header_size);
    image_ = next;
}

void Page::require_slot(SlotId slot) const {
    if (type() != PageType::heap || slot >= count()) {
        throw std::out_of_range("Invalid heap slot");
    }
}

std::size_t Page::payload_offset(SlotId slot) const {
    require_slot(slot);
    return read<std::uint16_t>(image_, entry_offset(slot) + 2);
}

SlotState Page::state(SlotId slot) const {
    require_slot(slot);
    return static_cast<SlotState>(std::to_integer<std::uint8_t>(image_[entry_offset(slot)]));
}

RecordId Page::target(SlotId slot) const {
    if (state(slot) != SlotState::forwarding) {
        throw std::logic_error("Slot is not a forwarding slot");
    }
    const auto offset = entry_offset(slot);
    return {read<PageId>(image_, offset + 8), read<SlotId>(image_, offset + 6)};
}

std::span<const std::byte> Page::record(SlotId slot) const {
    if (!carries_payload(state(slot))) {
        throw std::logic_error("Slot has no record payload");
    }
    const auto offset = entry_offset(slot);
    return std::span(image_).subspan(read<std::uint16_t>(image_, offset + 2),
                                     read<std::uint16_t>(image_, offset + 4));
}

SlotId Page::insert(std::span<const std::byte> payload, SlotState state) {
    if (type() != PageType::heap || !carries_payload(state)) {
        throw std::invalid_argument("Invalid page or slot type for insert");
    }
    if (free_space() < slot_size || payload.size() > free_space() - slot_size) {
        throw std::length_error("Record does not fit in page");
    }
    const auto slot = static_cast<SlotId>(count());
    auto next = image_;
    write_slot(next, slot, state, read<std::uint16_t>(next, 12), payload, {});
    write(next, 10, static_cast<std::uint16_t>(slot + 1));
    image_ = next;
    return slot;
}

void Page::replace(SlotId slot, std::span<const std::byte> payload) {
    const auto slot_state = state(slot);
    if (!carries_payload(slot_state)) {
        throw std::logic_error("Cannot replace a slot without a payload");
    }
    if (payload.size() > free_space() + record(slot).size()) {
        throw std::length_error("Replacement record does not fit in page");
    }
    rewrite(slot, slot_state, payload);
}

void Page::erase(SlotId slot) {
    if (state(slot) == SlotState::deleted) {
        throw std::logic_error("Slot already deleted");
    }
    rewrite(slot, SlotState::deleted, {});
}

void Page::redirect(SlotId slot, RecordId address) {
    const auto slot_state = state(slot);
    if ((slot_state != SlotState::live && slot_state != SlotState::forwarding) ||
        address.page == 0 || address.page == id()) {
        throw std::invalid_argument("Invalid record relocation");
    }
    rewrite(slot, SlotState::forwarding, {}, address);
}

void Page::rewrite(SlotId slot, SlotState slot_state, std::span<const std::byte> payload,
                   RecordId address) {
    auto next = create(id(), PageType::heap, heap_owner()).image_;
    write(next, 10, static_cast<std::uint16_t>(count()));
    for (SlotId current = 0; current < count(); ++current) {
        const auto current_state = current == slot ? slot_state : state(current);
        const auto bytes = current == slot ? payload
                          : carries_payload(current_state) ? record(current)
                                                          : std::span<const std::byte>{};
        const auto link = current == slot ? address
                        : current_state == SlotState::forwarding ? target(current)
                                                                : RecordId{};
        write_slot(next, current, current_state, read<std::uint16_t>(next, 12), bytes, link);
    }
    image_ = next;
}

void Page::validate() const {
    const auto bytes = std::span(image_);
    const auto start = read<std::uint16_t>(bytes, 12);
    if (!all_zero(bytes.subspan(14, 2)) || !all_zero(bytes.subspan(20, 8)) ||
        (type() != PageType::heap && heap_owner() != 0) ||
        entry_offset(count()) > start || start > page_size) {
        throw CorruptionError("Invalid page header");
    }
    if (id() == 0) {
        if (type() != PageType::metadata || count() != 0 || start != page_size ||
            !has_magic(bytes.subspan(32), file_magic) || read<std::uint32_t>(bytes, 44) != page_size) {
            throw CorruptionError("Invalid database metadata");
        }
        if (file_format() == FileFormat::storage && all_zero(bytes.subspan(48))) return;
        if (read<HeapOwner>(bytes, 48) == catalog_owner) {
            if (file_format() == FileFormat::relational && all_zero(bytes.subspan(52))) return;
            if (file_format() == FileFormat::transactional && !all_zero(bytes.subspan(52, 16)) &&
                all_zero(bytes.subspan(68))) return;
        }
        throw CorruptionError("Invalid or unsupported database format");
    }
    if (type() == PageType::free) {
        if (count() != 0 || start != page_size || !all_zero(bytes.subspan(page_header_size))) {
            throw CorruptionError("Invalid free page");
        }
        return;
    }
    if (is_index_page(type())) {
        if (count() != 0 || start != page_size) throw CorruptionError("Invalid index page header");
        return;
    }
    if (type() != PageType::heap) {
        throw CorruptionError("Unknown data page type");
    }

    std::array<bool, page_size> occupied{};
    std::size_t length_sum = 0;
    for (SlotId slot = 0; slot < count(); ++slot) {
        const auto entry = bytes.subspan(entry_offset(slot), slot_size);
        const auto slot_state = state(slot);
        if (!all_zero(entry.subspan(1, 1)) || !all_zero(entry.subspan(12)) ||
            slot_state > SlotState::internal) {
            throw CorruptionError("Invalid slot header");
        }
        if (carries_payload(slot_state)) {
            const auto offset = read<std::uint16_t>(entry, 2);
            const auto length = read<std::uint16_t>(entry, 4);
            if (offset < start || static_cast<std::size_t>(offset) + length > page_size ||
                !all_zero(entry.subspan(6, 6))) {
                throw CorruptionError("Invalid slot payload bounds");
            }
            for (std::size_t i = offset; i < static_cast<std::size_t>(offset) + length; ++i) {
                if (occupied[i]) {
                    throw CorruptionError("Overlapping slot payloads");
                }
                occupied[i] = true;
            }
            length_sum += length;
        } else if (slot_state == SlotState::forwarding) {
            const auto address = target(slot);
            if (!all_zero(entry.subspan(2, 4)) || address.page == 0 || address.page == id()) {
                throw CorruptionError("Invalid forwarding slot");
            }
        } else if (!all_zero(entry.subspan(2))) {
            throw CorruptionError("Invalid deleted slot");
        }
    }
    if (length_sum != page_size - start) {
        throw CorruptionError("Page payload is not compact");
    }
}

}  // namespace stratadb::storage
