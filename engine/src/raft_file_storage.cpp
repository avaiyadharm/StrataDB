#include "stratadb/raft/file_storage.hpp"

#include "encoding.hpp"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace stratadb::raft {
namespace {

using Bytes = std::vector<std::byte>;
using storage::encoding::read;
using storage::encoding::write;
constexpr std::uint64_t magic = 0x3154464152445453ULL;
constexpr std::uint32_t format_version = 1;
constexpr std::uint32_t identified_format_version = 2;
constexpr std::uint32_t snapshot_format_version = 3;
constexpr std::uint32_t generation_version = 4;
constexpr std::size_t file_limit = 64 * 1024 * 1024;
constexpr std::size_t header_size = 44;
constexpr std::size_t footer_size = 8;

[[noreturn]] void fail(const char* operation) {
    throw std::system_error(errno, std::generic_category(), operation);
}

struct Descriptor {
    explicit Descriptor(int fd) : fd(fd) {}
    ~Descriptor() { if (fd >= 0) ::close(fd); }
    Descriptor(const Descriptor&) = delete;
    Descriptor& operator=(const Descriptor&) = delete;
    int fd;
};

struct TempName {
    std::string path;
    ~TempName() { if (!path.empty()) ::unlink(path.c_str()); }
};

void sync_file(int fd) {
    while (::fsync(fd) != 0) if (errno != EINTR) fail("synchronize Raft storage");
}

template<class T>
void append(Bytes& bytes, T value) {
    const auto offset = bytes.size();
    bytes.resize(offset + sizeof(value));
    write<T>(bytes, offset, value);
}

std::uint64_t fingerprint(std::span<const std::byte> bytes) {
    std::uint64_t result = 14695981039346656037ULL;
    for (const auto byte : bytes) {
        result ^= std::to_integer<std::uint8_t>(byte);
        result *= 1099511628211ULL;
    }
    return result;
}

Bytes encode(const Membership& membership, const PersistentState& state, std::string_view cluster_uuid) {
    validate_membership(membership);
    validate_state(membership, state);
    if (state.snapshot && cluster_uuid.empty()) throw std::invalid_argument("Raft snapshots require cluster identity");
    Bytes bytes;
    append(bytes, magic);
    append(bytes, !state.generation.empty() ? generation_version : state.snapshot ? snapshot_format_version :
           cluster_uuid.empty() ? format_version : identified_format_version);
    const auto identity = std::as_bytes(std::span(cluster_uuid));
    bytes.insert(bytes.end(), identity.begin(), identity.end());
    append(bytes, membership.self);
    auto voters = membership.voters;
    std::ranges::sort(voters);
    for (const auto id : voters) append(bytes, id);
    append(bytes, state.term);
    append(bytes, state.vote.value_or(0));
    if (state.snapshot) {
        append(bytes, state.snapshot->index);
        append(bytes, state.snapshot->term);
        append(bytes, state.snapshot->database_bytes);
        append(bytes, state.snapshot->checksum);
        const auto name = std::as_bytes(std::span(state.generation));
        bytes.insert(bytes.end(), name.begin(), name.end());
    }
    append(bytes, static_cast<std::uint32_t>(state.log.size()));
    Index index = state.snapshot ? state.snapshot->index : 0;
    for (const auto& entry : state.log) {
        if (bytes.size() + 21 + entry.payload.size() + footer_size > file_limit) {
            throw std::length_error("Raft state file exceeds size limit");
        }
        append(bytes, ++index);
        append(bytes, entry.term);
        append(bytes, static_cast<std::uint8_t>(entry.kind));
        append(bytes, static_cast<std::uint32_t>(entry.payload.size()));
        const auto payload = std::as_bytes(std::span(entry.payload));
        bytes.insert(bytes.end(), payload.begin(), payload.end());
    }
    append(bytes, fingerprint(bytes));
    return bytes;
}

class Reader {
public:
    explicit Reader(std::span<const std::byte> bytes) : bytes_(bytes) {}
    template<class T> T number() { return read<T>(take(sizeof(T)), 0); }
    std::span<const std::byte> take(std::size_t size) {
        if (size > bytes_.size()) throw std::runtime_error("Incomplete published Raft state");
        auto part = bytes_.first(size);
        bytes_ = bytes_.subspan(size);
        return part;
    }
    std::size_t remaining() const { return bytes_.size(); }
private:
    std::span<const std::byte> bytes_;
};

PersistentState decode(const Membership& membership, std::span<const std::byte> bytes,
                       std::string_view cluster_uuid) {
    if (bytes.size() < header_size + footer_size ||
        read<std::uint64_t>(bytes, bytes.size() - footer_size) != fingerprint(bytes.first(bytes.size() - footer_size))) {
        throw std::runtime_error("Invalid Raft state checksum");
    }
    Reader in(bytes.first(bytes.size() - footer_size));
    if (in.number<std::uint64_t>() != magic) {
        throw std::runtime_error("Unsupported Raft storage format");
    }
    const auto version = in.number<std::uint32_t>();
    if (version != format_version && version != identified_format_version && version != snapshot_format_version &&
        version != generation_version) {
        throw std::runtime_error("Unsupported Raft storage format");
    }
    if ((version == format_version) != cluster_uuid.empty()) {
        throw std::runtime_error("Raft cluster identity mode differs from the state file");
    }
    if (version != format_version) {
        const auto stored = in.take(cluster_uuid_size);
        if (!std::ranges::equal(stored, std::as_bytes(std::span(cluster_uuid)))) {
            throw std::runtime_error("Raft cluster UUID differs from the state file");
        }
    }
    Membership stored{in.number<NodeId>(), {in.number<NodeId>(), in.number<NodeId>(), in.number<NodeId>()}};
    auto expected = membership;
    std::ranges::sort(expected.voters);
    if (stored != expected) throw std::runtime_error("Raft state membership differs from configuration");
    PersistentState state;
    state.term = in.number<Term>();
    if (const auto vote = in.number<NodeId>()) state.vote = vote;
    if (version >= snapshot_format_version) {
        state.snapshot = SnapshotBoundary{in.number<Index>(), in.number<Term>(),
                                          in.number<std::uint64_t>(), in.number<std::uint64_t>()};
    }
    if (version == generation_version) {
        const auto name = in.take(17);
        state.generation.assign(reinterpret_cast<const char*>(name.data()), name.size());
    }
    const auto count = in.number<std::uint32_t>();
    const auto base = state.snapshot ? state.snapshot->index : Index{0};
    if (base > max_log_index || count > max_log_index - base || count > max_log_entries || count > in.remaining() / 21) {
        throw std::runtime_error("Invalid Raft log count or base index");
    }
    state.log.reserve(count);
    for (Index offset = 1; offset <= count; ++offset) {
        if (in.number<Index>() != base + offset) throw std::runtime_error("Invalid Raft log index");
        const auto term = in.number<Term>();
        const auto kind = static_cast<EntryKind>(in.number<std::uint8_t>());
        const auto size = in.number<std::uint32_t>();
        if (size > max_command) throw std::runtime_error("Invalid Raft payload length");
        const auto payload = in.take(size);
        state.log.push_back({term, kind, std::string(reinterpret_cast<const char*>(payload.data()), payload.size())});
    }
    if (in.remaining() != 0) throw std::runtime_error("Trailing data in Raft state");
    validate_state(membership, state);
    return state;
}

}  // namespace

void validate_cluster_uuid(std::string_view uuid) {
    if (uuid.size() != cluster_uuid_size || uuid == "00000000-0000-0000-0000-000000000000") {
        throw std::invalid_argument("Expected a nonzero, lowercase cluster UUID");
    }
    for (std::size_t i = 0; i < uuid.size(); ++i) {
        const char c = uuid[i];
        const bool separator = i == 8 || i == 13 || i == 18 || i == 23;
        if (separator ? c != '-' : !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            throw std::invalid_argument("Expected a nonzero, lowercase cluster UUID");
        }
    }
}

FileStorage::FileStorage(std::filesystem::path file, std::string cluster_uuid)
    : file_(std::filesystem::absolute(file)), cluster_uuid_(std::move(cluster_uuid)) {
    if (!cluster_uuid_.empty()) validate_cluster_uuid(cluster_uuid_);
    file_ = std::filesystem::canonical(file_.parent_path()) / file_.filename();
    auto lock_path = file_;
    lock_path += ".lock";
    Descriptor fd(::open(lock_path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600));
    if (fd.fd < 0) fail("open Raft lock");
    struct stat status {};
    if (::fstat(fd.fd, &status) != 0) fail("stat Raft lock");
    if (!S_ISREG(status.st_mode)) throw std::runtime_error("Raft lock is not a regular file");
    if (::flock(fd.fd, LOCK_EX | LOCK_NB) != 0) fail("lock Raft state");
    lock_ = fd.fd;
    fd.fd = -1;
}

FileStorage::~FileStorage() { if (lock_ >= 0) ::close(lock_); }

PersistentState FileStorage::load(const Membership& membership) {
    validate_membership(membership);
    Descriptor fd(::open(file_.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
    if (fd.fd < 0) {
        if (errno == ENOENT) return {};
        fail("open Raft state");
    }
    struct stat status {};
    if (::fstat(fd.fd, &status) != 0) fail("stat Raft state");
    if (!S_ISREG(status.st_mode) || status.st_size < 0 || static_cast<std::uint64_t>(status.st_size) > file_limit) {
        throw std::runtime_error("Invalid Raft state file size or type");
    }
    Bytes bytes(static_cast<std::size_t>(status.st_size));
    std::size_t done = 0;
    while (done < bytes.size()) {
        const auto n = ::read(fd.fd, bytes.data() + done, bytes.size() - done);
        if (n < 0) { if (errno == EINTR) continue; fail("read Raft state"); }
        if (n == 0) throw std::runtime_error("Incomplete published Raft state");
        done += static_cast<std::size_t>(n);
    }
    return decode(membership, bytes, cluster_uuid_);
}

void FileStorage::save(const Membership& membership, const PersistentState& state) {
    const auto bytes = encode(membership, state, cluster_uuid_);
    Descriptor directory(::open(file_.parent_path().c_str(), O_RDONLY | O_CLOEXEC | O_DIRECTORY));
    if (directory.fd < 0) fail("open Raft state directory");
    auto pattern = file_.string() + ".pending.XXXXXX";
    Descriptor fd(::mkstemp(pattern.data()));
    if (fd.fd < 0) fail("create pending Raft state");
    TempName pending{std::move(pattern)};
    if (::fcntl(fd.fd, F_SETFD, FD_CLOEXEC) != 0) fail("configure pending Raft state");
    std::size_t done = 0;
    while (done < bytes.size()) {
        const auto n = ::write(fd.fd, bytes.data() + done, bytes.size() - done);
        if (n < 0) { if (errno == EINTR) continue; fail("write pending Raft state"); }
        if (n == 0) throw std::runtime_error("No progress writing pending Raft state");
        done += static_cast<std::size_t>(n);
    }
    sync_file(fd.fd);
#ifdef STRATADB_INSTALL_TESTS
    const char* full = std::getenv("STRATADB_TEST_INSTALL_FULL");
    if (!state.generation.empty() && full && std::string_view(full) == "metadata")
        throw std::system_error(ENOSPC, std::generic_category(), "metadata");
#endif
    if (::rename(pending.path.c_str(), file_.c_str()) != 0) fail("publish Raft state");
    pending.path.clear();
    sync_file(directory.fd);
}

}  // namespace stratadb::raft
