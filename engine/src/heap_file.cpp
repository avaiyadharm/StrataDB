#include "stratadb/storage/heap_file.hpp"

#include <algorithm>
#include <cstdint>
#include <set>
#include <stdexcept>

namespace stratadb::storage {
namespace {

void check_length(std::span<const std::byte> payload) {
    if (payload.size() > max_record_size) {
        throw std::length_error("Record is larger than a heap page payload");
    }
}

Bytes copy_payload(const Page& page, SlotId slot) {
    const auto payload = page.record(slot);
    return {payload.begin(), payload.end()};
}

}  // namespace

HeapFile::HeapFile(const std::filesystem::path& path) : disk_(path) {
    std::set<RecordId> internal_slots;
    std::set<RecordId> forwarding_targets;
    for (std::uint64_t index = 1; index < disk_.page_count(); ++index) {
        const auto page = disk_.read(static_cast<PageId>(index));
        if (page.type() == PageType::free) {
            continue;
        }
        free_space_.emplace(page.id(), page.free_space());
        for (SlotId slot = 0; slot < page.count(); ++slot) {
            if (page.state(slot) == SlotState::internal) {
                internal_slots.insert({page.id(), slot});
            } else if (page.state(slot) == SlotState::forwarding &&
                       !forwarding_targets.insert(page.target(slot)).second) {
                throw CorruptionError("Relocated record has multiple owners");
            }
        }
    }
    if (internal_slots != forwarding_targets) {
        throw CorruptionError("Inconsistent record relocation metadata");
    }
}

RecordId HeapFile::insert(std::span<const std::byte> payload) {
    check_length(payload);
    return append(payload, SlotState::live);
}

RecordId HeapFile::append(std::span<const std::byte> payload, SlotState state, PageId excluded) {
    const auto available = std::ranges::find_if(free_space_, [&](const auto& entry) {
        return entry.first != excluded && entry.second >= slot_size + payload.size();
    });
    if (available != free_space_.end()) {
        auto page = disk_.read(available->first);
        const auto slot = page.insert(payload, state);
        persist(page);
        return {page.id(), slot};
    }

    auto page = disk_.allocate();
    free_space_.emplace(page.id(), page.free_space());
    const auto slot = page.insert(payload, state);
    persist(page);
    return {page.id(), slot};
}

std::optional<Page> HeapFile::find_home(RecordId id) const {
    if (!free_space_.contains(id.page)) {
        return std::nullopt;
    }
    auto page = disk_.read(id.page);
    if (id.slot >= page.count()) {
        return std::nullopt;
    }
    const auto state = page.state(id.slot);
    if (state == SlotState::deleted || state == SlotState::internal) {
        return std::nullopt;
    }
    return page;
}

std::optional<Bytes> HeapFile::get(RecordId id) const {
    const auto page = find_home(id);
    if (!page) {
        return std::nullopt;
    }
    if (page->state(id.slot) == SlotState::forwarding) {
        const auto address = page->target(id.slot);
        return copy_payload(disk_.read(address.page), address.slot);
    }
    return copy_payload(*page, id.slot);
}

bool HeapFile::update(RecordId id, std::span<const std::byte> payload) {
    check_length(payload);
    auto home = find_home(id);
    if (!home) {
        return false;
    }

    if (home->state(id.slot) == SlotState::live) {
        if (payload.size() <= home->free_space() + home->record(id.slot).size()) {
            home->replace(id.slot, payload);
        } else {
            home->redirect(id.slot, append(payload, SlotState::internal, id.page));
        }
        persist(*home);
        return true;
    }

    const auto previous = home->target(id.slot);
    auto relocated = disk_.read(previous.page);
    if (payload.size() <= relocated.free_space() + relocated.record(previous.slot).size()) {
        relocated.replace(previous.slot, payload);
        persist(relocated);
        return true;
    }

    home->redirect(id.slot, append(payload, SlotState::internal, id.page));
    persist(*home);
    relocated.erase(previous.slot);
    persist(relocated);
    return true;
}

bool HeapFile::erase(RecordId id) {
    auto home = find_home(id);
    if (!home) {
        return false;
    }

    std::optional<RecordId> address;
    if (home->state(id.slot) == SlotState::forwarding) {
        address = home->target(id.slot);
    }
    home->erase(id.slot);
    persist(*home);
    if (address) {
        auto relocated = disk_.read(address->page);
        relocated.erase(address->slot);
        persist(relocated);
    }
    return true;
}

std::vector<HeapRecord> HeapFile::scan() const {
    std::vector<HeapRecord> records;
    for (const auto& entry : free_space_) {
        const auto page = disk_.read(entry.first);
        for (SlotId slot = 0; slot < page.count(); ++slot) {
            if (page.state(slot) == SlotState::live) {
                records.push_back({{page.id(), slot}, copy_payload(page, slot)});
            } else if (page.state(slot) == SlotState::forwarding) {
                const auto address = page.target(slot);
                records.push_back({{page.id(), slot},
                                   copy_payload(disk_.read(address.page), address.slot)});
            }
        }
    }
    return records;
}

void HeapFile::persist(const Page& page) {
    disk_.write(page);
    free_space_.at(page.id()) = page.free_space();
}

}  // namespace stratadb::storage
