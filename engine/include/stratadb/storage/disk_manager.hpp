#pragma once

#include "stratadb/storage/page.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <sys/types.h>

namespace stratadb::storage {

// A POSIX I/O seam. Overrides must honor the syscall return and errno contracts.
class DiskIo {
public:
    virtual ~DiskIo() = default;
    virtual ssize_t read(int fd, std::span<std::byte> bytes, off_t offset);
    virtual ssize_t write(int fd, std::span<const std::byte> bytes, off_t offset);
    virtual int sync(int fd);
};

class DiskManager {
public:
    explicit DiskManager(const std::filesystem::path& path, std::shared_ptr<DiskIo> io = {},
                         FileFormat format = FileFormat::storage);
    ~DiskManager();

    DiskManager(const DiskManager&) = delete;
    DiskManager& operator=(const DiskManager&) = delete;

    std::uint64_t page_count() const { return page_count_; }
    Page read(PageId id) const;
    Page allocate(PageType type = PageType::heap, HeapOwner owner = 0);
    std::vector<PageId> heap_pages(HeapOwner owner) const;
    std::vector<HeapOwner> heap_owners() const;
    FileFormat format() const noexcept { return format_; }
    void write(const Page& page);
    void deallocate(PageId id);
    void sync() const;
    void require_writable() const;
    bool owns(const Page& page) const;

private:
    PageImage read_image(PageId id) const;
    void write_image(PageId id, const PageImage& image);
    void require_page(PageId id) const;
    Page bind(Page page) const;
    std::uint64_t generation(PageId id) const;

    std::shared_ptr<DiskIo> io_;
    std::shared_ptr<const void> identity_ = std::make_shared<int>(0);
    std::map<PageId, std::uint64_t> generations_;
    mutable bool poisoned_ = false;

    int fd_ = -1;
    std::uint64_t page_count_ = 0;
    std::set<PageId> free_pages_;
    std::map<HeapOwner, std::set<PageId>> heap_directory_;
    FileFormat format_;
};

}  // namespace stratadb::storage
