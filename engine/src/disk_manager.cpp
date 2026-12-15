#include "stratadb/storage/disk_manager.hpp"

#include <cerrno>
#include <fcntl.h>
#include <limits>
#include <stdexcept>
#include <sys/file.h>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <utility>

namespace stratadb::storage {
namespace {

[[noreturn]] void fail_io(const char* operation) {
    throw std::system_error(errno, std::generic_category(), operation);
}

off_t offset_for(PageId id, std::size_t bytes = 0) {
    return static_cast<off_t>(static_cast<std::uint64_t>(id) * page_size + bytes);
}

}  // namespace

ssize_t DiskIo::read(int fd, std::span<std::byte> bytes, off_t offset) {
    return ::pread(fd, bytes.data(), bytes.size(), offset);
}

ssize_t DiskIo::write(int fd, std::span<const std::byte> bytes, off_t offset) {
    return ::pwrite(fd, bytes.data(), bytes.size(), offset);
}

int DiskIo::sync(int fd) { return ::fsync(fd); }

DiskManager::DiskManager(const std::filesystem::path& path, std::shared_ptr<DiskIo> io, FileFormat format)
    : io_(io ? std::move(io) : std::make_shared<DiskIo>()), format_(format) {
    if (format_ != FileFormat::storage && format_ != FileFormat::relational) {
        throw std::invalid_argument("Invalid database format option");
    }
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
            write_image(0, Page::metadata(format_).encode());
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
        if (read(0).file_format() != format_) {
            throw std::invalid_argument("Database format mismatch. Use the matching storage API");
        }
        for (std::uint64_t index = 1; index < page_count_; ++index) {
            const auto id = static_cast<PageId>(index);
            const auto page = read(id);
            if (page.type() == PageType::free) free_pages_.insert(id);
            if (page.type() == PageType::heap) {
                if ((page.heap_owner() == 0) != (format_ == FileFormat::storage)) {
                    throw CorruptionError("Heap owner incompatible with file format");
                }
                heap_directory_[page.heap_owner()].insert(id);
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
        const auto result = io_->read(fd_, std::span(image).subspan(done), offset_for(id, done));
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
    require_writable();
    try {
        std::size_t done = 0;
        while (done < image.size()) {
            const auto result = io_->write(fd_, std::span(image).subspan(done), offset_for(id, done));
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
    } catch (...) {
        poisoned_ = true;
        throw;
    }
}

void DiskManager::require_writable() const {
    if (poisoned_) {
        throw std::logic_error("Database writes disabled after a failed write or sync");
    }
}

std::uint64_t DiskManager::generation(PageId id) const {
    const auto found = generations_.find(id);
    return found == generations_.end() ? 0 : found->second;
}

bool DiskManager::owns(const Page& page) const {
    return page.id() < page_count_ && !free_pages_.contains(page.id()) &&
           page.owner_.lock() == identity_ && page.generation_ == generation(page.id());
}

Page DiskManager::bind(Page page) const {
    page.owner_ = identity_;
    page.generation_ = generation(page.id());
    return page;
}

Page DiskManager::read(PageId id) const {
    require_page(id);
    return bind(Page::decode(read_image(id), id));
}

std::vector<PageId> DiskManager::heap_pages(HeapOwner owner) const {
    const auto found = heap_directory_.find(owner);
    if (found == heap_directory_.end()) return {};
    return {found->second.begin(), found->second.end()};
}

std::vector<HeapOwner> DiskManager::heap_owners() const {
    std::vector<HeapOwner> result;
    for (const auto& [owner, pages] : heap_directory_) {
        if (!pages.empty()) result.push_back(owner);
    }
    return result;
}

Page DiskManager::allocate(PageType type, HeapOwner owner) {
    if ((!is_index_page(type) && type != PageType::heap) ||
        (type != PageType::heap && owner != 0) ||
        (type == PageType::heap && (owner == 0) != (format_ == FileFormat::storage))) {
        throw std::invalid_argument("Invalid page type or heap owner");
    }
    require_writable();
    const bool reused = !free_pages_.empty();
    if (!reused && page_count_ > std::numeric_limits<PageId>::max()) {
        throw std::length_error("Database is out of page IDs");
    }
    const auto id = reused ? *free_pages_.begin() : static_cast<PageId>(page_count_);
    auto page = Page::create(id, type, owner);
    auto* directory = type == PageType::heap ? &heap_directory_[owner] : nullptr;
    if (directory) directory->insert(id);
    try {
        write_image(id, page.encode());
    } catch (...) {
        if (directory) directory->erase(id);
        throw;
    }
    if (reused) free_pages_.erase(id);
    else ++page_count_;
    return bind(std::move(page));
}

void DiskManager::write(const Page& page) {
    require_page(page.id());
    if ((page.type() != PageType::heap && !is_index_page(page.type())) || free_pages_.contains(page.id())) {
        throw std::invalid_argument("Cannot overwrite a metadata or free page");
    }
    if (!owns(page)) {
        throw std::invalid_argument("Cannot write a stale or foreign page");
    }
    write_image(page.id(), page.encode());
}

void DiskManager::deallocate(PageId id) {
    require_writable();
    require_page(id);
    if (id == 0 || free_pages_.contains(id)) {
        throw std::invalid_argument("Cannot deallocate metadata or an already free page");
    }
    const auto previous = read(id);
    auto& allocation = generations_[id];
    if (allocation == std::numeric_limits<std::uint64_t>::max()) {
        throw std::length_error("Page allocation generation exhausted");
    }
    const auto page = Page::create(id, PageType::free);
    const auto entry = free_pages_.insert(id).first;
    try {
        write_image(id, page.encode());
        ++allocation;
        if (previous.type() == PageType::heap) heap_directory_.at(previous.heap_owner()).erase(id);
    } catch (...) {
        free_pages_.erase(entry);
        throw;
    }
}

void DiskManager::sync() const {
    require_writable();
    try {
        while (io_->sync(fd_) == -1) {
            if (errno != EINTR) {
                fail_io("sync database");
            }
        }
    } catch (...) {
        poisoned_ = true;
        throw;
    }
}

}  // namespace stratadb::storage
