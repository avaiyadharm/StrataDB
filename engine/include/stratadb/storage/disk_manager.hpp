#pragma once

#include "stratadb/storage/page.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string_view>
#include <sys/types.h>

namespace stratadb::storage {

// A POSIX I/O seam. Overrides must honor the syscall return and errno contracts.
class DiskIo {
public:
    virtual ~DiskIo() = default;
    virtual ssize_t read(int fd, std::span<std::byte> bytes, off_t offset);
    virtual ssize_t write(int fd, std::span<const std::byte> bytes, off_t offset);
    virtual int sync(int fd);
    virtual void recovery_event(std::string_view, std::uint64_t, std::uint64_t) {}
    virtual void transaction_event(std::string_view event);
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
    std::vector<std::byte> committed_image(std::size_t byte_limit) const;
    void begin();
    void commit();
    void rollback();
    void require_writable() const;
    void require_page_edit() const;
    bool owns(const Page& page) const;

private:
    PageImage read_image(PageId id) const;
    void load_directory();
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
    std::filesystem::path path_;
    DatabaseIdentity database_id_{};
    std::map<PageId, PageImage> overlay_;
    std::uint64_t committed_pages_ = 0;
    bool active_ = false;
};

}  // namespace stratadb::storage
