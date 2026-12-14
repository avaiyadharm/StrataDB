#include "stratadb/storage/disk_manager.hpp"

#include <cerrno>
#include <fcntl.h>
#include <limits>
#include <stdexcept>
#include <sys/file.h>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>

namespace stratadb::storage {
namespace {

[[noreturn]] void fail_io(const char* operation) {
    throw std::system_error(errno, std::generic_category(), operation);
}

off_t offset_for(PageId id, std::size_t bytes = 0) {
    return static_cast<off_t>(static_cast<std::uint64_t>(id) * page_size + bytes);
}

}  // namespace

DiskManager::DiskManager(const std::filesystem::path& path) {
    constexpr int flags = O_RDWR | O_CLOEXEC | O_NONBLOCK;
    fd_ = ::open(path.c_str(), flags | O_CREAT | O_EXCL, 0600);
    const bool created = fd_ >= 0;
    if (!created && errno == EEXIST) {
        fd_ = ::open(path.c_str(), flags);
    }
    if (fd_ < 0) {
        fail_io("open database");
    }

    try {
        struct stat status {};
        if (::fstat(fd_, &status) == -1) {
            fail_io("stat database");
        }
        if (!S_ISREG(status.st_mode)) {
            throw std::invalid_argument("Database path must refer to a regular file");
        }
        if (::flock(fd_, LOCK_EX | LOCK_NB) == -1) {
            fail_io("lock database");
        }
        if (::fstat(fd_, &status) == -1) {
            fail_io("stat locked database");
        }
        if (created && status.st_size == 0) {
            write_image(0, Page::create(0, PageType::metadata).encode());
            page_count_ = 1;
            sync();
            return;
        }

        if (status.st_size < static_cast<off_t>(page_size) ||
            status.st_size % static_cast<off_t>(page_size) != 0) {
            throw CorruptionError("Invalid database file length");
        }
        page_count_ = static_cast<std::uint64_t>(status.st_size) / page_size;
        if (page_count_ - 1 > std::numeric_limits<PageId>::max()) {
            throw CorruptionError("Database exceeds page ID capacity");
        }
        for (std::uint64_t index = 0; index < page_count_; ++index) {
            const auto id = static_cast<PageId>(index);
            if (read(id).type() == PageType::free) {
                free_pages_.insert(id);
            }
        }
    } catch (...) {
        ::close(fd_);
        throw;
    }
}

DiskManager::~DiskManager() { ::close(fd_); }

void DiskManager::require_page(PageId id) const {
    if (id >= page_count_) {
        throw std::out_of_range("Page ID is outside the database");
    }
}

PageImage DiskManager::read_image(PageId id) const {
    PageImage image{};
    std::size_t done = 0;
    while (done < image.size()) {
        const auto result = ::pread(fd_, image.data() + done, image.size() - done,
                                    offset_for(id, done));
        if (result < 0) {
            if (errno == EINTR) {
                continue;
            }
            fail_io("read page");
        }
        if (result == 0) {
            throw CorruptionError("Unexpected end of database page");
        }
        done += static_cast<std::size_t>(result);
    }
    return image;
}

void DiskManager::write_image(PageId id, const PageImage& image) {
    std::size_t done = 0;
    while (done < image.size()) {
        const auto result = ::pwrite(fd_, image.data() + done, image.size() - done,
                                     offset_for(id, done));
        if (result < 0) {
            if (errno == EINTR) {
                continue;
            }
            fail_io("write page");
        }
        if (result == 0) {
            throw std::runtime_error("Page write made no progress");
        }
        done += static_cast<std::size_t>(result);
    }
}

Page DiskManager::read(PageId id) const {
    require_page(id);
    return Page::decode(read_image(id), id);
}

Page DiskManager::allocate() {
    if (!free_pages_.empty()) {
        const auto id = *free_pages_.begin();
        auto page = Page::create(id, PageType::heap);
        write_image(id, page.encode());
        free_pages_.erase(id);
        return page;
    }
    if (page_count_ > std::numeric_limits<PageId>::max()) {
        throw std::length_error("Database is out of page IDs");
    }
    auto page = Page::create(static_cast<PageId>(page_count_), PageType::heap);
    write_image(page.id(), page.encode());
    ++page_count_;
    return page;
}

void DiskManager::write(const Page& page) {
    require_page(page.id());
    if (page.type() != PageType::heap || free_pages_.contains(page.id())) {
        throw std::invalid_argument("Cannot overwrite a metadata or free page");
    }
    write_image(page.id(), page.encode());
}

void DiskManager::deallocate(PageId id) {
    require_page(id);
    if (id == 0 || free_pages_.contains(id)) {
        throw std::invalid_argument("Cannot deallocate metadata or an already free page");
    }
    const auto page = Page::create(id, PageType::free);
    const auto entry = free_pages_.insert(id).first;
    try {
        write_image(id, page.encode());
    } catch (...) {
        free_pages_.erase(entry);
        throw;
    }
}

void DiskManager::sync() const {
    while (::fsync(fd_) == -1) {
        if (errno != EINTR) {
            fail_io("sync database");
        }
    }
}

}  // namespace stratadb::storage
