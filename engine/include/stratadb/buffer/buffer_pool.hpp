#pragma once

#include "stratadb/storage/disk_manager.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <vector>

namespace stratadb::storage { class HeapFile; }

namespace stratadb::buffer {

enum class ReplacementPolicy { lru, clock };

struct FrameInfo {
    std::size_t frame;
    std::optional<storage::PageId> page;
    storage::PageType type;
    std::size_t pins;
    bool dirty;
    bool referenced;
};

struct PageInfo {
    storage::PageId id;
    storage::PageType type;
    storage::HeapOwner owner = 0;
    std::size_t free_bytes = 0;
    std::vector<storage::SlotState> slots{};
    std::vector<std::size_t> offsets{}, lengths{};
};

struct BufferStats {
    std::uint64_t hits = 0;
    std::uint64_t misses = 0;
    std::uint64_t evictions = 0;
    std::uint64_t dirty_flushes = 0;
    std::uint64_t disk_reads = 0;
    std::uint64_t disk_writes = 0;
};

namespace detail { struct BufferState; }

class BasicPageGuard {
public:
    BasicPageGuard() = default;
    ~BasicPageGuard();
    BasicPageGuard(BasicPageGuard&& other) noexcept;
    BasicPageGuard& operator=(BasicPageGuard&& other) noexcept;
    BasicPageGuard(const BasicPageGuard&) = delete;
    BasicPageGuard& operator=(const BasicPageGuard&) = delete;
    explicit operator bool() const noexcept { return static_cast<bool>(state_); }

private:
    friend class BufferPool;
    friend class ReadPageGuard;
    friend class WritePageGuard;
    BasicPageGuard(std::shared_ptr<detail::BufferState> state, std::size_t frame);
    void release() noexcept;

    std::shared_ptr<detail::BufferState> state_;
    std::size_t frame_ = 0;
};

class ReadPageGuard {
public:
    ReadPageGuard() = default;
    ReadPageGuard(ReadPageGuard&&) noexcept = default;
    ReadPageGuard& operator=(ReadPageGuard&& other) noexcept;
    const storage::Page& page() const;

private:
    friend class BufferPool;
    explicit ReadPageGuard(BasicPageGuard pin);
    BasicPageGuard pin_;
    std::shared_lock<std::shared_mutex> latch_;
};

class WritePageGuard {
public:
    WritePageGuard() = default;
    WritePageGuard(WritePageGuard&&) noexcept = default;
    WritePageGuard& operator=(WritePageGuard&& other) noexcept;
    const storage::Page& page() const;
    storage::SlotId insert(std::span<const std::byte> payload);
    void replace(storage::SlotId slot, std::span<const std::byte> payload);
    void erase(storage::SlotId slot);
    void redirect(storage::SlotId slot, storage::RecordId target);
    void set_index_payload(std::span<const std::byte> payload);

private:
    friend class storage::HeapFile;
    void overwrite(const storage::Page& page);
    storage::Page& dirty_page();
    friend class BufferPool;
    explicit WritePageGuard(BasicPageGuard pin);
    BasicPageGuard pin_;
    std::unique_lock<std::shared_mutex> latch_;
};

class BufferPool {
public:
    explicit BufferPool(const std::filesystem::path& path, std::size_t capacity,
                        ReplacementPolicy policy = ReplacementPolicy::lru,
                        std::shared_ptr<storage::DiskIo> io = {},
                        storage::FileFormat format = storage::FileFormat::storage);
    BufferPool(const BufferPool&) = delete;
    BufferPool& operator=(const BufferPool&) = delete;

    BasicPageGuard pin(storage::PageId id);
    ReadPageGuard read(storage::PageId id);
    std::optional<ReadPageGuard> read_if_allocated(storage::PageId id);
    WritePageGuard write(storage::PageId id);
    WritePageGuard allocate(storage::PageType type = storage::PageType::heap, storage::HeapOwner owner = 0);
    std::vector<storage::PageId> heap_pages(storage::HeapOwner owner) const;
    std::vector<storage::HeapOwner> heap_owners() const;
    storage::FileFormat format() const noexcept;
    void deallocate(storage::PageId id);
    void flush(storage::PageId id);
    void flush_all();
    void sync();
    std::vector<std::byte> committed_image(std::size_t byte_limit) const;
    void begin();
    void commit();
    void rollback();
    std::uint64_t page_count() const;
    storage::PageType page_type(storage::PageId id) const;
    BufferStats stats() const;
    std::vector<FrameInfo> inspect_frames(std::size_t first = 0, std::size_t limit = 128) const;
    PageInfo inspect_page(storage::PageId id);

    // A logical owner is exclusive for the lifetime of its lease.
    std::shared_ptr<const void> claim_heap(storage::HeapOwner owner = 0);
    std::shared_ptr<const void> claim_index(storage::PageId anchor);

private:
    BasicPageGuard pin_if_allocated(storage::PageId id);
    std::shared_ptr<detail::BufferState> state_;
};

}  // namespace stratadb::buffer
