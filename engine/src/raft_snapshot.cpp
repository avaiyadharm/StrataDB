#include "stratadb/raft/database_machine.hpp"
#include "stratadb/raft/file_storage.hpp"
#include "stratadb/raft/snapshot.hpp"
#include "stratadb/storage/page.hpp"

#include "encoding.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace stratadb::raft {
namespace {

using storage::encoding::read;
using storage::encoding::write;

constexpr std::uint64_t magic = 0x3150414e53445453ULL;  // STDSNAP1
constexpr std::uint32_t version = 1;
constexpr std::size_t database_limit = 64 * 1024 * 1024;
constexpr std::size_t uuid_offset = sizeof(magic) + sizeof(version);
constexpr std::size_t node_offset = uuid_offset + cluster_uuid_size;
constexpr std::size_t index_offset = node_offset + sizeof(NodeId);
constexpr std::size_t term_offset = index_offset + sizeof(Index);
constexpr std::size_t size_offset = term_offset + sizeof(Term);
using Header = std::array<std::byte, size_offset + sizeof(std::uint64_t)>;
using Footer = std::array<std::byte, sizeof(std::uint64_t)>;

[[noreturn]] void fail(const char* operation) {
    throw std::system_error(errno, std::generic_category(), operation);
}

struct Descriptor {
    explicit Descriptor(int value) : fd(value) {}
    ~Descriptor() { if (fd >= 0) ::close(fd); }
    Descriptor(const Descriptor&) = delete;
    Descriptor& operator=(const Descriptor&) = delete;
    int fd;
};

struct Pending {
    std::string path;
    ~Pending() { if (!path.empty()) ::unlink(path.c_str()); }
};

void sync(int fd) {
    while (::fsync(fd) != 0) {
        if (errno != EINTR) fail("synchronize snapshot");
    }
}

void write_all(int fd, std::span<const std::byte> bytes) {
    while (!bytes.empty()) {
        const auto count = ::write(fd, bytes.data(), bytes.size());
        if (count < 0) {
            if (errno == EINTR) continue;
            fail("write snapshot");
        }
        if (!count) throw std::runtime_error("No progress writing snapshot");
        bytes = bytes.subspan(static_cast<std::size_t>(count));
    }
}

void read_all(int fd, std::span<std::byte> bytes) {
    while (!bytes.empty()) {
        const auto count = ::read(fd, bytes.data(), bytes.size());
        if (count < 0) {
            if (errno == EINTR) continue;
            fail("read snapshot");
        }
        if (!count) throw std::runtime_error("Truncated snapshot");
        bytes = bytes.subspan(static_cast<std::size_t>(count));
    }
}

std::uint64_t fingerprint(const Header& header, std::span<const std::byte> database) {
    std::uint64_t result = 14695981039346656037ULL;
    for (const auto bytes : {std::span<const std::byte>(header), database}) {
        for (const auto byte : bytes) {
            result ^= std::to_integer<std::uint8_t>(byte);
            result *= 1099511628211ULL;
        }
    }
    return result;
}

std::string snapshot_name(Index index) {
    return "snapshot-" + std::to_string(index) + ".raftsnap";
}

std::uint64_t publish(const std::filesystem::path& directory, const SnapshotInfo& info,
             std::span<const std::byte> database) {
    Header header{};
    write(header, 0, magic);
    write(header, sizeof(magic), version);
    std::ranges::copy(std::as_bytes(std::span(info.cluster_uuid)), header.begin() + uuid_offset);
    write(header, node_offset, info.node);
    write(header, index_offset, info.index);
    write(header, term_offset, info.term);
    write(header, size_offset, info.database_bytes);
    Footer footer{};
    const auto checksum = fingerprint(header, database);
    write(footer, 0, checksum);

    Descriptor parent(::open(directory.c_str(), O_RDONLY | O_CLOEXEC | O_DIRECTORY));
    if (parent.fd < 0) fail("open snapshot directory");
    auto pattern = (directory / ".snapshot.pending.XXXXXX").string();
    Descriptor file(::mkstemp(pattern.data()));
    if (file.fd < 0) fail("create pending snapshot");
    Pending pending{std::move(pattern)};
    if (::fcntl(file.fd, F_SETFD, FD_CLOEXEC) != 0) fail("configure pending snapshot");
    write_all(file.fd, header);
#ifdef STRATADB_INSTALL_TESTS
    const char* full = std::getenv("STRATADB_TEST_INSTALL_FULL");
    if (full && std::string_view(full) == "archive")
        throw std::system_error(ENOSPC, std::generic_category(), "archive");
#endif
    write_all(file.fd, database);
    write_all(file.fd, footer);
    sync(file.fd);
    const auto name = snapshot_name(info.index);
    if (::linkat(AT_FDCWD, pending.path.c_str(), parent.fd, name.c_str(), 0) != 0) {
        fail("publish immutable snapshot");
    }
    if (::unlink(pending.path.c_str()) != 0) fail("remove pending snapshot name");
    pending.path.clear();
    sync(parent.fd);
    return checksum;
}

}  // namespace

std::filesystem::path DatabaseMachine::stage_snapshot(const std::filesystem::path& file,
                                                       const std::filesystem::path& root,
                                                       std::string_view uuid, const Membership& recipient,
                                                       NodeId source, const SnapshotBoundary& expected) {
    validate_membership(recipient);
    if (recipient.self == source || std::ranges::find(recipient.voters, source) == recipient.voters.end()) {
        throw std::invalid_argument("Snapshot source must be another voter");
    }
    const auto image = read_snapshot(file, uuid, source);
    if (image.info.boundary() != expected) throw std::runtime_error("Unexpected snapshot boundary");

    Descriptor parent(::open(root.c_str(), O_RDONLY | O_CLOEXEC | O_DIRECTORY));
    if (parent.fd < 0) fail("open replica directory");
    auto pattern = (root / "generation-XXXXXX").string();
    if (!::mkdtemp(pattern.data())) fail("create private snapshot generation");
    const std::filesystem::path generation(pattern);
    try {
        const auto path = generation / "replica.sdb";
        {
            Descriptor database(::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600));
            if (database.fd < 0) fail("create staged snapshot database");
#ifdef STRATADB_INSTALL_TESTS
            const char* full = std::getenv("STRATADB_TEST_INSTALL_FULL");
            if (full && std::string_view(full) == "generation") {
                write_all(database.fd, std::span(image.database).first(storage::page_size));
                throw std::system_error(ENOSPC, std::generic_category(), "generation");
            }
#endif
            write_all(database.fd, image.database);
            sync(database.fd);
        }
        {
            DatabaseMachine staged(path, {}, uuid, source);
            if (staged.applied() != expected.index) throw std::runtime_error("Snapshot catalog progress differs");
            staged.validate();
            staged.database_.rebind_staged_replica(uuid, source, recipient.self);
            staged.database_.sync();
        }
        {
            DatabaseMachine reopened(path, {}, uuid, recipient.self);
            if (reopened.applied() != expected.index) throw std::runtime_error("Rebound snapshot progress differs");
            reopened.validate();
        }
        Descriptor directory(::open(generation.c_str(), O_RDONLY | O_CLOEXEC | O_DIRECTORY));
        if (directory.fd < 0) fail("open snapshot generation");
        sync(directory.fd);
        sync(parent.fd);
        return generation;
    } catch (...) {
        std::error_code ignored;
        std::filesystem::remove_all(generation, ignored);
        throw;
    }
}

SnapshotBoundary DatabaseMachine::publish_rebound(const std::filesystem::path& directory, Term term) const {
    if (!term || !applied() || cluster_uuid_.empty()) throw std::logic_error("Invalid rebound snapshot");
    const auto database = database_.replica_image(database_limit);
    SnapshotInfo info{cluster_uuid_, node_, applied(), term, database.size(), 0};
    info.checksum = publish(directory, info, database);
    verify_snapshot_boundary(info.boundary(), directory);
    return info.boundary();
}

SnapshotInfo DatabaseMachine::create_snapshot(const Node& node, const std::filesystem::path& directory) const {
    if (cluster_uuid_.empty() || node.id() != node_) {
        throw std::invalid_argument("Snapshot requires a matching identified replica");
    }
    const auto index = applied();
    if (index != node.applied()) throw std::logic_error("Snapshot requires matching database and Raft apply positions");
    const auto term = node.applied_term(index);
    const auto database = database_.replica_image(database_limit);
    SnapshotInfo info{cluster_uuid_, node_, index, term, database.size(), 0};
    info.checksum = publish(directory, info, database);
    return info;
}

void DatabaseMachine::verify_snapshot_boundary(const SnapshotBoundary& boundary,
                                               const std::filesystem::path& directory) const {
    if (applied() < boundary.index) throw std::runtime_error("Database is behind the Raft snapshot boundary");
    const auto image = read_snapshot(directory / snapshot_name(boundary.index), cluster_uuid_, node_);
    if (image.info.boundary() != boundary) throw std::runtime_error("Snapshot differs from its Raft boundary");
}

SnapshotImage read_snapshot(const std::filesystem::path& file, std::string_view cluster_uuid, NodeId node) {
    validate_cluster_uuid(cluster_uuid);
    Descriptor fd(::open(file.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
    if (fd.fd < 0) fail("open snapshot");
    struct stat status {};
    if (::fstat(fd.fd, &status) != 0) fail("stat snapshot");
    if (!S_ISREG(status.st_mode) ||
        status.st_size < static_cast<off_t>(sizeof(Header) + storage::page_size + sizeof(Footer)) ||
        status.st_size > static_cast<off_t>(sizeof(Header) + database_limit + sizeof(Footer))) {
        throw std::runtime_error("Invalid snapshot file length or type");
    }
    Header header{};
    read_all(fd.fd, header);
    if (read<std::uint64_t>(header, 0) != magic || read<std::uint32_t>(header, sizeof(magic)) != version) {
        throw std::runtime_error("Unknown snapshot format");
    }
    const std::string_view stored_uuid(reinterpret_cast<const char*>(header.data() + uuid_offset), cluster_uuid_size);
    const auto stored_node = read<NodeId>(header, node_offset);
    if (!node || stored_node != node || stored_uuid != cluster_uuid) {
        throw std::runtime_error("Snapshot UUID or source node differs");
    }
    const auto index = read<Index>(header, index_offset);
    const auto term = read<Term>(header, term_offset);
    const auto bytes = read<std::uint64_t>(header, size_offset);
    if (!index || index > max_log_index || !term || bytes % storage::page_size != 0 ||
        bytes != static_cast<std::uint64_t>(status.st_size) - sizeof(Header) - sizeof(Footer)) {
        throw std::runtime_error("Invalid snapshot index, term, or database length");
    }
    SnapshotImage image{{std::string(stored_uuid), node, index, term, bytes, 0},
                        std::vector<std::byte>(static_cast<std::size_t>(bytes))};
    read_all(fd.fd, image.database);
    Footer footer{};
    read_all(fd.fd, footer);
    image.info.checksum = read<std::uint64_t>(footer, 0);
    if (image.info.checksum != fingerprint(header, image.database)) {
        throw std::runtime_error("Invalid snapshot checksum");
    }
    return image;
}

}  // namespace stratadb::raft
