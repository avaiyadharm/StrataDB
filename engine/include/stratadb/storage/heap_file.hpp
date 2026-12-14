#pragma once

#include "stratadb/storage/disk_manager.hpp"

#include <cstddef>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <vector>

namespace stratadb::storage {

struct HeapRecord {
    RecordId id;
    Bytes payload;
};

class HeapFile {
public:
    explicit HeapFile(const std::filesystem::path& path);

    RecordId insert(std::span<const std::byte> payload);
    std::optional<Bytes> get(RecordId id) const;
    bool update(RecordId id, std::span<const std::byte> payload);
    bool erase(RecordId id);
    std::vector<HeapRecord> scan() const;
    void sync() const { disk_.sync(); }

private:
    RecordId append(std::span<const std::byte> payload, SlotState state, PageId excluded = 0);
    std::optional<Page> find_home(RecordId id) const;
    void persist(const Page& page);

    DiskManager disk_;
    std::map<PageId, std::size_t> free_space_;
};

}  // namespace stratadb::storage
