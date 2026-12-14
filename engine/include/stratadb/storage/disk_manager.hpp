#pragma once

#include "stratadb/storage/page.hpp"

#include <cstdint>
#include <filesystem>
#include <set>

namespace stratadb::storage {

class DiskManager {
public:
    explicit DiskManager(const std::filesystem::path& path);
    ~DiskManager();

    DiskManager(const DiskManager&) = delete;
    DiskManager& operator=(const DiskManager&) = delete;

    std::uint64_t page_count() const { return page_count_; }
    Page read(PageId id) const;
    Page allocate();
    void write(const Page& page);
    void deallocate(PageId id);
    void sync() const;

private:
    PageImage read_image(PageId id) const;
    void write_image(PageId id, const PageImage& image);
    void require_page(PageId id) const;

    int fd_ = -1;
    std::uint64_t page_count_ = 0;
    std::set<PageId> free_pages_;
};

}  // namespace stratadb::storage
