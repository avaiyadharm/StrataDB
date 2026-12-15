#pragma once

#include "stratadb/storage/disk_manager.hpp"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace stratadb::buffer { class BufferPool; }

namespace stratadb::storage {

struct HeapRecord {
    RecordId id;
    Bytes payload;
};

class HeapFile {
public:
    explicit HeapFile(const std::filesystem::path& path, std::shared_ptr<DiskIo> io = {});
    explicit HeapFile(std::shared_ptr<buffer::BufferPool> pages, HeapOwner owner = 0);
    HeapFile(const HeapFile&) = delete;
    HeapFile& operator=(const HeapFile&) = delete;

    RecordId insert(std::span<const std::byte> payload);
    std::optional<Bytes> get(RecordId id) const;
    bool update(RecordId id, std::span<const std::byte> payload);
    bool erase(RecordId id);
    // Stop when the visitor returns false. The visitor must not mutate this heap.
    void for_each(const std::function<bool(HeapRecord)>& visitor) const;
    std::vector<HeapRecord> scan() const;
    void sync() const;

private:
    RecordId append(std::span<const std::byte> payload, SlotState state, PageId excluded = 0);
    std::optional<Page> find_home(RecordId id) const;
    void persist(const Page& page);

    Page read_page(PageId id) const;

    std::shared_ptr<buffer::BufferPool> pages_;
    HeapOwner owner_;
    std::shared_ptr<const void> lease_;
    std::map<PageId, std::size_t> free_space_;
};

}  // namespace stratadb::storage
