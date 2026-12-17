#include "redo_log.hpp"

#include "encoding.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <fcntl.h>
#include <limits>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>

namespace stratadb::storage {
namespace {

using encoding::read;
using encoding::write;
constexpr std::uint64_t magic = 0x314f444552544453ULL;
constexpr std::size_t header_size = 72;
constexpr std::size_t entry_size = sizeof(PageId) + page_size;

[[noreturn]] void fail(const char* operation) {
    throw std::system_error(errno, std::generic_category(), operation);
}

class File {
public:
    explicit File(int descriptor) : fd(descriptor) {}
    ~File() { if (fd >= 0) ::close(fd); }
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    const int fd;
};

struct PendingFile {
    std::string name;
    ~PendingFile() { if (!name.empty()) ::unlink(name.c_str()); }
};

struct stat status(int fd) {
    struct stat result {};
    if (::fstat(fd, &result) != 0) fail("stat WAL or database");
    return result;
}

std::filesystem::path log_path(const std::filesystem::path& path) {
    auto log = path;
    return log += ".wal";
}

void sync_file(DiskIo& io, int fd) {
    while (io.sync(fd) != 0) if (errno != EINTR) fail("synchronize WAL, directory, or database");
}

void write_bytes(DiskIo& io, int fd, std::span<const std::byte> bytes, off_t offset) {
    while (!bytes.empty()) {
        const auto size = io.write(fd, bytes, offset);
        if (size < 0) {
            if (errno == EINTR) continue;
            fail("write WAL or database");
        }
        if (size == 0) throw std::runtime_error("No progress writing WAL or database");
        bytes = bytes.subspan(static_cast<std::size_t>(size));
        offset += size;
    }
}

void read_bytes(DiskIo& io, int fd, std::span<std::byte> bytes, off_t offset) {
    while (!bytes.empty()) {
        const auto size = io.read(fd, bytes, offset);
        if (size < 0) {
            if (errno == EINTR) continue;
            fail("read WAL");
        }
        if (size == 0) throw CorruptionError("Incomplete published WAL");
        bytes = bytes.subspan(static_cast<std::size_t>(size));
        offset += size;
    }
}

std::uint64_t hash(std::span<const std::byte> bytes) {
    std::uint64_t value = 14695981039346656037ULL;
    for (auto byte : bytes) {
        value ^= std::to_integer<std::uint8_t>(byte);
        value *= 1099511628211ULL;
    }
    return value;
}

void checkpoint(DiskIo& io, int directory, int database, const std::filesystem::path& log,
                std::span<const std::byte> bytes, std::uint32_t count) {
    for (std::uint32_t index = 0; index < count; ++index) {
        const auto record = bytes.subspan(header_size + index * entry_size, entry_size);
        const auto id = read<PageId>(record, 0);
        io.transaction_event("before_data_page");
        write_bytes(io, database, record.subspan(sizeof(PageId)),
                    static_cast<off_t>(static_cast<std::uint64_t>(id) * page_size));
        io.transaction_event("after_data_page");
    }
    sync_file(io, database);
    io.transaction_event("after_data_sync");
    if (::unlink(log.c_str()) != 0) fail("retire checkpoint WAL");
    sync_file(io, directory);
}

int open_directory(const std::filesystem::path& log) {
    const int directory = ::open(log.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (directory < 0) fail("open database directory");
    return directory;
}

}  // namespace

void recover_redo(const std::filesystem::path& path, int database, DiskIo& io,
                  const DatabaseIdentity& identity) {
    const auto log = log_path(path);
    const File fd(::open(log.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
    if (fd.fd < 0) {
        if (errno == ENOENT) return;
        fail("open committed WAL");
    }
    io.recovery_event("started", 0, 0);
    try {
        const auto log_stat = status(fd.fd);
        io.recovery_event("discovered", static_cast<std::uint64_t>(log_stat.st_size), 0);
        const auto db = status(database);
        if (!S_ISREG(log_stat.st_mode) || log_stat.st_size < static_cast<off_t>(header_size + 8) ||
            log_stat.st_size > static_cast<off_t>(header_size + max_transaction_pages * entry_size + 8)) {
            throw CorruptionError("Invalid published WAL length");
        }
        Bytes bytes(static_cast<std::size_t>(log_stat.st_size));
        read_bytes(io, fd.fd, bytes, 0);
        const auto count = read<std::uint32_t>(bytes, 48);
        const auto original = read<std::uint64_t>(bytes, 32);
        const auto final = read<std::uint64_t>(bytes, 40);
        const auto db_size = static_cast<std::uint64_t>(db.st_size);
        if (read<std::uint64_t>(bytes, 0) != magic || read<std::uint64_t>(bytes, 8) != 1 ||
            read<std::uint64_t>(bytes, 16) != static_cast<std::uint64_t>(db.st_dev) ||
            read<std::uint64_t>(bytes, 24) != static_cast<std::uint64_t>(db.st_ino) ||
            !std::ranges::equal(std::span(bytes).subspan(56, 16), identity) ||
            read<std::uint32_t>(bytes, 52) != 0 || count == 0 || count > max_transaction_pages ||
            bytes.size() != header_size + count * entry_size + 8 ||
            original == 0 || original > final || final > std::uint64_t{1} + std::numeric_limits<PageId>::max() ||
            db_size < original * page_size || db_size > final * page_size ||
            read<std::uint64_t>(bytes, bytes.size() - 8) != hash(std::span(bytes).first(bytes.size() - 8))) {
            throw CorruptionError("Invalid or foreign committed WAL");
        }

        PageId previous = 0;
        auto appended = original;
        for (std::uint32_t index = 0; index < count; ++index) {
            const auto record = std::span(bytes).subspan(header_size + index * entry_size, entry_size);
            const auto id = read<PageId>(record, 0);
            if (id <= previous || id >= final || (id >= original && id != appended++)) {
                throw CorruptionError("Invalid WAL page order or allocation");
            }
            PageImage image{};
            std::ranges::copy(record.subspan(sizeof(PageId)), image.begin());
            const auto page = Page::decode(image, id);
            if (page.type() == PageType::heap && page.heap_owner() == 0) {
                throw CorruptionError("Invalid heap owner in transactional WAL");
            }
            previous = id;
        }
        if (appended != final) throw CorruptionError("WAL omits allocated pages");
        const File directory(open_directory(log));
        sync_file(io, directory.fd);
        io.recovery_event("validated", bytes.size(), count);
        io.transaction_event("redo_replay_begin");
        checkpoint(io, directory.fd, database, log, bytes, count);
        io.transaction_event("redo_replay_complete");
        io.recovery_event("complete", bytes.size(), count);
    } catch (const CorruptionError&) {
        io.recovery_event("corruption", 0, 0);
        throw;
    } catch (...) {
        io.recovery_event("failed", 0, 0);
        throw;
    }
}

void commit_redo(const std::filesystem::path& path, int database, DiskIo& io,
                 const DatabaseIdentity& identity, std::uint64_t previous_pages, std::uint64_t pages, const PageOverlay& overlay) {
    if (overlay.empty()) return;
    const auto log = log_path(path);
    const auto db = status(database);
    const File directory(open_directory(log));
    Bytes bytes(header_size + overlay.size() * entry_size + 8);
    write(bytes, 0, magic);
    write(bytes, 8, std::uint64_t{1});
    write(bytes, 16, static_cast<std::uint64_t>(db.st_dev));
    write(bytes, 24, static_cast<std::uint64_t>(db.st_ino));
    write(bytes, 32, previous_pages);
    write(bytes, 40, pages);
    const auto count = static_cast<std::uint32_t>(overlay.size());
    write(bytes, 48, count);
    std::ranges::copy(identity, std::span(bytes).subspan(56, 16).begin());
    std::size_t offset = header_size;
    for (const auto& [id, image] : overlay) {
        write(bytes, offset, id);
        std::ranges::copy(image, std::span(bytes).subspan(offset + sizeof(PageId)).begin());
        offset += entry_size;
    }
    write(bytes, offset, hash(std::span(bytes).first(offset)));

    auto pattern = log.string() + ".stage.XXXXXX";
    const File fd(::mkstemp(pattern.data()));
    if (fd.fd < 0) fail("create WAL staging file");
    PendingFile pending{std::move(pattern)};
    if (::fcntl(fd.fd, F_SETFD, FD_CLOEXEC) != 0) fail("set WAL close-on-exec");
    io.transaction_event("before_wal_write");
    write_bytes(io, fd.fd, bytes, 0);
    io.transaction_event("after_wal_write");
    sync_file(io, fd.fd);
    io.transaction_event("before_wal_publish");
    if (::link(pending.name.c_str(), log.c_str()) != 0) fail("publish committed WAL");
    if (::unlink(pending.name.c_str()) != 0) fail("remove staged WAL name");
    pending.name.clear();
    sync_file(io, directory.fd);
    io.transaction_event("after_wal_publish");
    checkpoint(io, directory.fd, database, log, bytes, count);
    io.transaction_event("checkpoint_complete");
}

}  // namespace stratadb::storage
