#include "stratadb/raft/database_machine.hpp"
#include "stratadb/storage/disk_manager.hpp"
#include "stratadb/raft/file_storage.hpp"
#include "stratadb/raft/rpc.hpp"
#include "stratadb/relational/sql.hpp"
#include "replica_endpoint.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <memory>
#include "../engine/src/encoding.hpp"
#include <array>
#include <bit>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iostream>
#include <iterator>
#include <optional>
#include <random>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
using namespace stratadb::raft;

void print_snapshot(const SnapshotInfo& info) {
    std::cout << "SNAPSHOT " << info.cluster_uuid << ' ' << info.node << ' ' << info.index
              << ' ' << info.term << ' ' << info.database_bytes << std::endl;
}
namespace net = stratadb::net;
using stratadb::replica::Endpoint;
using stratadb::replica::Operation;
using stratadb::replica::Status;
constexpr std::array<NodeId, 3> voters{1, 2, 3};
constexpr std::size_t datagram_limit = 4096;
constexpr std::size_t command_limit = datagram_limit - rpc_header_size - 28 - 13;
constexpr int datagrams_per_cycle = 16;

[[noreturn]] void fail(const char* operation) {
    throw std::system_error(errno, std::generic_category(), operation);
}

struct Socket {
    Socket() : fd(::socket(AF_INET, SOCK_DGRAM, 0)) { if (fd < 0) fail("create peer socket"); }
    ~Socket() { ::close(fd); }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    const int fd;
};

Millis now() {
    return static_cast<Millis>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

unsigned number(std::string_view input, unsigned maximum) {
    unsigned value = 0;
    const auto* end = input.data() + input.size();
    const auto [ptr, ec] = std::from_chars(input.data(), end, value);
    if (ptr != end || ec != std::errc{} || value == 0 || value > maximum) throw std::invalid_argument("Invalid node or port");
    return value;
}

sockaddr_in address(std::uint16_t port) {
    sockaddr_in result{};
    result.sin_family = AF_INET;
    result.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    result.sin_port = htons(port);
    return result;
}

std::string_view role_name(Role role) {
    switch (role) {
    case Role::leader: return "leader";
    case Role::candidate: return "candidate";
    case Role::follower: return "follower";
    }
    return "unknown";
}

class Replica {
public:
    Replica(NodeId id, const std::filesystem::path& root, std::array<std::uint16_t, 3> ports,
            std::uint16_t client_port, std::string cluster_uuid)
        : id_(id), peers_(ports), cluster_uuid_(std::move(cluster_uuid)),
          state_file_(root / "state.raft"), store_(state_file_, cluster_uuid_),
          directory_(root),
          node_(initialize_membership(root), store_, now(), std::random_device{}(), {200, 400, 35, 1},
                [this](const SnapshotBoundary& b) { machine_->verify_snapshot_boundary(b, directory_); }),
          endpoint_(client_port) {
        if (machine_->applied() > node_.last_index() || std::ranges::any_of(node_.log(), [this](const Entry& entry) {
                return entry.payload.size() > command_limit - cluster_uuid_.size();
            })) throw std::runtime_error("Replica database or log does not match this transport configuration");
        if (::fcntl(socket_.fd, F_SETFL, O_NONBLOCK) != 0 || ::fcntl(socket_.fd, F_SETFD, FD_CLOEXEC) != 0) {
            fail("configure peer socket");
        }
        collect_candidates();
        const auto bind_address = address(peers_[id_ - 1]);
        if (::bind(socket_.fd, reinterpret_cast<const sockaddr*>(&bind_address), sizeof(bind_address)) != 0) {
            fail("bind loopback peer socket");
        }
    }

    void run() {
        std::cout << "READY " << id_ << std::endl;
        while (running_) {
            pollfd descriptors[] = {{socket_.fd, POLLIN, 0}, {STDIN_FILENO, POLLIN, 0}};
            if (::poll(descriptors, 2, 10) < 0) {
                if (errno == EINTR) continue;
                fail("poll replica endpoints");
            }
            if (descriptors[0].revents & POLLIN) receive();
            const auto previous_term = node_.term();
            send(node_.tick(now()));
            pump_snapshots();
            if (node_.term() > previous_term && node_.role() == Role::candidate) ++elections_;
            if (pending_ && (node_.term() != pending_->term || node_.role() != Role::leader ||
                             (pending_->ticket && now() >= pending_->deadline))) {
                if (!pending_->ticket) std::cout << "UNKNOWN " << pending_->index << std::endl;
                else if (pending_->table) error(pending_->ticket, Status::unavailable,
                                                "Read barrier did not complete", pending_->index);
                else error(pending_->ticket, Status::unknown, "Commit outcome is unknown", pending_->index);
                pending_.reset();
            }
            node_.apply([&](Index index, const Entry& entry) {
                const bool suffix = node_.snapshot() && index == node_.snapshot()->index + 1;
                if (suffix) installation_checkpoint("before_suffix");
                const auto result = machine_->apply(index, entry);
                if (suffix) installation_checkpoint("after_suffix");
                if (pending_ && pending_->index == index) {
                    if (!pending_->ticket) {
                        std::cout << "COMMITTED " << index << ' '
                                  << (result == ApplyResult::applied ? "applied" : "no_change") << std::endl;
                    } else if (pending_->table) {
                        if (pending_->sql) sql_rows(pending_->ticket, *pending_->table, pending_->parameters, true);
                        else rows(pending_->ticket, *pending_->table, true);
                    } else {
                        acknowledge(pending_->ticket, result, index);
                    }
                    pending_.reset();
                }
            }, 1);
            endpoint_.pump(now(), [&](Endpoint::Ticket ticket, net::Decoder& request) {
                dispatch(ticket, request);
            });
            if (descriptors[1].revents & (POLLIN | POLLHUP)) input();
            if ((descriptors[0].revents | descriptors[1].revents) & (POLLNVAL | POLLERR)) {
                throw std::runtime_error("Replica endpoint is unavailable");
            }
        }
    }

private:
    Membership initialize_membership(const std::filesystem::path& root) {
        const Membership membership{id_, voters};
        if (!cluster_uuid_.empty() && !std::filesystem::exists(std::filesystem::symlink_status(state_file_))) {
            if (std::filesystem::exists(std::filesystem::symlink_status(root / "replica.sdb"))) {
                throw std::runtime_error("Refusing to assign a cluster UUID to an existing replica database");
            }
            store_.save(membership, {});
        }
        const auto state = store_.load(membership);
        if (!state.generation.empty()) {
            directory_ /= state.generation;
            if (!std::filesystem::is_directory(std::filesystem::symlink_status(directory_)))
                throw std::runtime_error("Invalid active generation directory");
        }
        const auto database = directory_ / "replica.sdb";
        if (state.snapshot && !std::filesystem::is_regular_file(std::filesystem::symlink_status(database))) {
            throw std::runtime_error("Missing active snapshot database");
        }
        std::shared_ptr<stratadb::storage::DiskIo> io;
#ifdef STRATADB_INSTALL_TESTS
        if (!state.generation.empty()) {
            struct SuffixIo : stratadb::storage::DiskIo {
                void transaction_event(std::string_view event) override {
                    if (event == "after_data_page") installation_checkpoint("suffix_page");
                    if (event == "before_wal_write") installation_checkpoint("suffix_wal");
                }
            };
            io = std::make_shared<SuffixIo>();
        }
#endif
        machine_ = std::make_unique<DatabaseMachine>(database, io, cluster_uuid_, id_);
        return membership;
    }

    struct Pending {
        Index index;
        Term term;
        Endpoint::Ticket ticket = 0;
        Millis deadline = 0;
        std::optional<std::string> table{};
        bool sql = false;
        stratadb::relational::Row parameters{};
    };

    net::Encoder response(Status code, Index index) const {
        net::Encoder out;
        out.u8(static_cast<std::uint8_t>(code));
        out.u32(id_);
        out.u32(node_.leader().value_or(0));
        out.u64(node_.term());
        out.u64(index);
        return out;
    }

    void error(Endpoint::Ticket ticket, Status code, std::string_view message, Index index = 0) {
        auto out = response(code, index);
        out.string(message);
        endpoint_.reply(ticket, std::move(out));
    }

    void acknowledge(Endpoint::Ticket ticket, ApplyResult result, Index index) {
        switch (result) {
        case ApplyResult::applied: endpoint_.reply(ticket, response(Status::committed, index)); return;
        case ApplyResult::no_change: endpoint_.reply(ticket, response(Status::no_change, index)); return;
        case ApplyResult::rejected: error(ticket, Status::rejected, "A statement failed. The batch was rolled back", index); return;
        case ApplyResult::conflict: error(ticket, Status::identity_conflict, "Request identity already has a different batch", index); return;
        case ApplyResult::stale: error(ticket, Status::stale_request, "Request outcome is older than the retained receipt", index); return;
        case ApplyResult::gap: error(ticket, Status::sequence_gap, "Request sequence must immediately follow the latest receipt", index); return;
        case ApplyResult::full: error(ticket, Status::resource_exhausted, "Durable client identity capacity reached", index); return;
        case ApplyResult::already_applied: throw std::logic_error("Fresh proposal already applied");
        }
    }

    void status(Endpoint::Ticket ticket) {
        auto out = response(Status::ok, machine_->applied());
        out.u8(static_cast<std::uint8_t>(node_.role()));
        out.u64(node_.last_index());
        out.u64(node_.committed());
        out.u64(elections_);
        out.u64(heartbeats_);
        out.u64(dropped_);
        out.u8(node_.role() == Role::leader ? static_cast<std::uint8_t>(voters.size()) : 0);
        if (node_.role() == Role::leader) for (const auto peer : voters) {
            const auto progress = node_.progress(peer);
            out.u32(peer);
            out.u64(progress.next);
            out.u64(progress.matched);
        }
        endpoint_.reply(ticket, std::move(out));
    }

    void rows(Endpoint::Ticket ticket, const std::string& table, bool quorum) {
        constexpr std::size_t limit = 64;
        try {
            const auto found = machine_->inspect_rows(table, limit + 1);
            auto out = response(Status::ok, machine_->applied());
            out.u8(quorum ? 1 : 0);
            out.u8(found.size() > limit ? 1 : 0);
            out.u32(static_cast<std::uint32_t>(std::min(found.size(), limit)));
            for (const auto& row : std::span(found).first(std::min(found.size(), limit))) out.row(row);
            endpoint_.reply(ticket, std::move(out));
        } catch (const std::invalid_argument& e) {
            error(ticket, Status::rejected, e.what());
        }
    }

    void sql_rows(Endpoint::Ticket ticket, const std::string& sql, const stratadb::relational::Row& params, bool quorum) {
        try {
            const auto found = machine_->inspect_sql(sql, params);
            auto out = response(Status::ok, machine_->applied());
            out.u8(quorum ? 1 : 0);
            out.u8(found.truncated ? 1 : 0);
            out.columns(found.columns);
            out.u32(static_cast<std::uint32_t>(found.rows.size()));
            for (const auto& row : found.rows) out.row(row);
            endpoint_.reply(ticket, std::move(out));
        } catch (const std::invalid_argument& e) {
            error(ticket, Status::rejected, e.what());
        } catch (const stratadb::relational::SqlError& e) {
            error(ticket, Status::rejected, e.what());
        } catch (const std::length_error& e) {
            error(ticket, Status::resource_exhausted, e.what());
        }
    }

    void dispatch(Endpoint::Ticket ticket, net::Decoder& input) {
        Operation op;
        std::string payload;
        std::optional<std::string> table;
        stratadb::relational::Row parameters;
        try {
            op = static_cast<Operation>(input.u8());
            switch (op) {
            case Operation::status: case Operation::snapshots: break;
            case Operation::local_rows: case Operation::quorum_rows:
                table = input.string();
                (void)encode_mutation({MutationKind::create_table, *table, 0, {}});
                break;
            case Operation::mutate: {
                const auto kind = static_cast<MutationKind>(input.u8());
                auto name = input.string();
                const auto key = std::bit_cast<std::int64_t>(input.u64());
                payload = encode_mutation({kind, std::move(name), key, input.string()});
                break;
            }
            case Operation::sql_batch: {
                const auto client = input.string();
                const auto sequence = std::bit_cast<std::int64_t>(input.u64());
                const auto count = input.u8();
                if (!count || count > sql_batch_limit) throw std::invalid_argument("Batch must contain 1–8 statements");
                std::vector<stratadb::relational::Row> operations;
                for (std::uint8_t i = 0; i < count; ++i) {
                    const auto source = input.string();
                    operations.push_back(stratadb::relational::compile_replicated_sql(source, input.row(64)));
                }
                payload = encode_sql_batch(client, sequence, operations);
                break;
            }
            case Operation::local_sql: case Operation::quorum_sql:
                table = input.string();
                parameters = input.row(64);
                if (!stratadb::relational::sql_is_streaming_select(*table, parameters)) {
                    throw std::invalid_argument("Clustered SQL read requires a SELECT");
                }
                break;
            default: throw std::invalid_argument("Unsupported replica client operation");
            }
            input.end();
        } catch (const net::ProtocolError& e) {
            error(ticket, Status::rejected, e.what());
            return;
        } catch (const std::invalid_argument& e) {
            error(ticket, Status::rejected, e.what());
            return;
        } catch (const stratadb::relational::SqlError& e) {
            error(ticket, Status::rejected, e.what());
            return;
        } catch (const std::length_error& e) {
            error(ticket, Status::resource_exhausted, e.what());
            return;
        }
        if (op == Operation::snapshots) {
            auto out = response(Status::ok, machine_->applied());
            const auto boundary = node_.snapshot().value_or(SnapshotBoundary{});
            out.u64(boundary.index);
            out.u64(boundary.term);
            out.u64(boundary.database_bytes);
            out.u64(node_.log().size());
            out.u64(installed_);
            out.u64(incoming_ ? incoming_->transfer.offset : 0);
            out.u64(incoming_ ? incoming_->transfer.total() : 0);
            for (const auto& tx : outgoing_) {
                out.u64(tx ? tx->offset : 0);
                out.u64(tx ? tx->total() : 0);
            }
            endpoint_.reply(ticket, std::move(out));
            return;
        }
        if (op == Operation::status) { status(ticket); return; }
        if (op == Operation::local_rows) { rows(ticket, *table, false); return; }
        if (op == Operation::local_sql) { sql_rows(ticket, *table, parameters, false); return; }
        if (node_.role() != Role::leader) {
            error(ticket, Status::not_leader, "This replica is not the leader");
            return;
        }
        if (pending_ || node_.log().size() >= max_log_entries - 1) {
            error(ticket, Status::resource_exhausted, "Another proposal is pending or the Raft log is full");
            return;
        }
        const auto index = table ? node_.propose_barrier() : node_.propose(std::move(payload));
        pending_ = Pending{index.value(), node_.term(), ticket, now() + 3000, std::move(table),
                           op == Operation::quorum_sql, std::move(parameters)};
    }

    static constexpr std::uint32_t transfer_magic = 0x31504e53; // SNP1
    static constexpr std::size_t header = 61;
    static constexpr std::size_t chunk = 3500;
    static constexpr std::uint64_t envelope = 84;

    struct Transfer {
        NodeId peer;
        Term term;
        SnapshotBoundary boundary;
        std::uint64_t offset = 0;
        Millis deadline = 0;
        unsigned attempts = 0;
        std::uint64_t total() const { return boundary.database_bytes + envelope; }
    };
    struct Incoming {
        explicit Incoming(Transfer request, const std::filesystem::path& root)
            : transfer(request), path((root / ".receive-XXXXXX").string()) {
            fd = ::mkstemp(path.data());
            if (fd < 0) fail("stage snapshot transfer");
        }
        ~Incoming() { ::close(fd); ::unlink(path.c_str()); }
        Incoming(const Incoming&) = delete;
        Incoming& operator=(const Incoming&) = delete;
        Transfer transfer;
#ifdef STRATADB_INSTALL_TESTS
        std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
#endif
        std::string path;
        int fd;
    };
    std::unique_ptr<Incoming> incoming_;
    std::array<std::optional<Transfer>, 3> outgoing_{};
    std::uint64_t installed_ = 0;

    std::filesystem::path archive(Index index) const {
        return directory_ / ("snapshot-" + std::to_string(index) + ".raftsnap");
    }

    void transmit(const Transfer& t, bool acknowledgment) {
        using stratadb::storage::encoding::write;
        std::array<std::byte, datagram_limit> packet{};
        std::ranges::copy(std::as_bytes(std::span(cluster_uuid_)), packet.begin());
        auto body = std::span(packet).subspan(cluster_uuid_.size());
        write(body, 0, transfer_magic);
        write(body, 4, id_);
        write(body, 8, t.peer);
        write(body, 12, t.term);
        write(body, 20, t.boundary.index);
        write(body, 28, t.boundary.term);
        write(body, 36, t.boundary.database_bytes);
        write(body, 44, t.boundary.checksum);
        write(body, 52, t.offset);
        body[60] = static_cast<std::byte>(acknowledgment);
        std::size_t size = cluster_uuid_.size() + header;
        if (!acknowledgment) {
            const auto count = std::min<std::uint64_t>(chunk, t.total() - t.offset);
            std::ifstream input(archive(t.boundary.index), std::ios::binary);
            input.seekg(static_cast<std::streamoff>(t.offset));
            if (!input.read(reinterpret_cast<char*>(body.data() + header), static_cast<std::streamsize>(count))) {
                throw std::runtime_error("Cannot read active snapshot");
            }
            size += count;
        }
#ifdef STRATADB_INSTALL_TESTS
        if (std::getenv("STRATADB_TEST_SNAPSHOT_LOSS")) {
            static bool lost_data = false, lost_ack = false, lost_final = false;
            auto& lost = !acknowledgment ? lost_data : t.offset == t.total() ? lost_final : lost_ack;
            if (!lost) { lost = true; return; }
        }
#endif
        const auto peer = address(peers_.at(t.peer - 1));
        if (::sendto(socket_.fd, packet.data(), size, 0,
                     reinterpret_cast<const sockaddr*>(&peer), sizeof(peer)) < 0) ++dropped_;
    }

    // An extra link marks only internally created boundaries. Never claim an existing export.
    static std::filesystem::path marker(const std::filesystem::path& dir, Index index) {
        return dir / (".owned-" + std::to_string(index));
    }

    void collect_candidates() const {
        namespace fs = std::filesystem;
        if (!node_.snapshot() || cluster_uuid_.empty()) return;
        // Startup holds the consensus lock and has validated the selected database and archive.
        // No transfer has started. Limit reclamation to unchanged, fully staged candidates.
        std::error_code error;
        fs::directory_iterator it(state_file_.parent_path(), error);
        for (; !error && it != fs::directory_iterator{}; it.increment(error)) {
            const auto dir = it->path();
            try {
                if (!fs::is_directory(it->symlink_status()) || !dir.filename().string().starts_with("generation-")
                    || fs::equivalent(dir, directory_)) continue;
                const auto owner = dir / ".candidate";
                if (!fs::is_regular_file(fs::symlink_status(owner)) || fs::file_size(owner) > 128) continue;
                Index index{};
                std::uint64_t inode{};
                if (!(std::ifstream(owner) >> index >> inode) || !index || index > node_.snapshot()->index) continue;
                const auto db = dir / "replica.sdb";
                const auto file = dir / ("snapshot-" + std::to_string(index) + ".raftsnap");
                const auto tag = marker(dir, index);
                if (!fs::is_regular_file(fs::symlink_status(tag)) || !fs::is_regular_file(fs::symlink_status(file))
                    || !fs::equivalent(tag, file) || fs::hard_link_count(file) != 2 ||
                    std::distance(fs::directory_iterator(dir), fs::directory_iterator{}) != 4) continue;
                struct Lock {
                    int fd;
                    ~Lock() { if (fd >= 0) ::close(fd); }
                } lock{::open(db.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)};
                struct stat st{};
                if (lock.fd < 0 || ::fstat(lock.fd, &st) || !S_ISREG(st.st_mode) || st.st_nlink != 1 ||
                    st.st_ino != inode || ::flock(lock.fd, LOCK_EX | LOCK_NB)) continue;
                const auto image = read_snapshot(file, cluster_uuid_, id_);
                if (image.info.index != index || image.database.size() != static_cast<std::size_t>(st.st_size)) continue;
                std::vector<std::byte> bytes(image.database.size());
                if (::read(lock.fd, bytes.data(), bytes.size()) != st.st_size || bytes != image.database) continue;
                installation_checkpoint("cleanup");
                fs::remove(db);
                fs::remove(file);
                fs::remove(tag);
                fs::remove(owner);
                fs::remove(dir);
            } catch (const std::exception& e) {
                std::cerr << "Candidate cleanup deferred " << e.what() << std::endl;
            }
        }
    }

    void retire_archive(const std::filesystem::path& directory, const SnapshotBoundary& old) const {
        const auto file = directory / ("snapshot-" + std::to_string(old.index) + ".raftsnap");
        try {
            const auto tag = marker(directory, old.index);
            if (std::filesystem::is_regular_file(std::filesystem::symlink_status(tag)) &&
                std::filesystem::equivalent(tag, file) &&
                read_snapshot(file, cluster_uuid_, id_).info.boundary() == old) {
                std::filesystem::remove(file);
                std::filesystem::remove(tag);
            }
        } catch (const std::exception& error) {
            std::cerr << "Snapshot retirement deferred " << error.what() << std::endl;
        }
    }

    void pump_snapshots() {
        const auto time = now();
        if (incoming_ && (incoming_->transfer.deadline <= time || incoming_->transfer.term != node_.term() ||
                          node_.leader() != incoming_->transfer.peer)) incoming_.reset();
        for (auto peer : voters) {
            auto& tx = outgoing_[peer - 1];
            const auto required = node_.snapshot_required(peer);
            if (!required) {
                tx.reset();
                continue;
            }
            if (!tx || tx->term != node_.term() || tx->boundary != *required) {
                tx = Transfer{peer, node_.term(), *required};
            }
            if (time >= tx->deadline) {
                if (tx->attempts == 16) {
                    tx->offset = 0;
                    tx->attempts = 0;
                    tx->deadline = time + 500;
                    continue;
                }
                ++tx->attempts;
                transmit(*tx, false);
                tx->deadline = time + 60;
            }
        }
    }

    static void installation_checkpoint([[maybe_unused]] std::string_view name) {
#ifdef STRATADB_INSTALL_TESTS
        const auto* stop = std::getenv("STRATADB_TEST_INSTALL_CRASH");
        if (stop && name == stop) ::_exit(89);
        const auto* full = std::getenv("STRATADB_TEST_INSTALL_FULL");
        if (full && name == full) throw std::system_error(ENOSPC, std::generic_category(), std::string(name));
#endif
    }

    void snapshot_packet(std::span<const std::byte> body, std::uint16_t port) {
        using stratadb::storage::encoding::read;
        if (body.size() < header) return;
        const auto peer = read<NodeId>(body, 4);
        if (!peer || peer > 3 || peer == id_ || read<NodeId>(body, 8) != id_ ||
            port != htons(peers_[peer - 1])) return;
        const auto term = read<Term>(body, 12);
        const SnapshotBoundary b{read<Index>(body, 20), read<Term>(body, 28),
                                 read<std::uint64_t>(body, 36), read<std::uint64_t>(body, 44)};
        const auto offset = read<std::uint64_t>(body, 52);
        Transfer request{peer, term, b};
        if (!b.index || b.index > max_log_index || !b.term || b.term > term || !b.database_bytes ||
            b.database_bytes > 64 * 1024 * 1024 || b.database_bytes % 4096 || offset > request.total()) return;
        if (body[60] == std::byte{1}) {
            auto& tx = outgoing_[peer - 1];
            if (body.size() != header || !tx || tx->term != term || tx->boundary != b ||
                term != node_.term() || node_.snapshot_required(peer) != b) return;
            if (offset && offset != tx->total() && offset != std::min(tx->offset + chunk, tx->total())) return;
            if (offset == tx->total()) {
                node_.probe_installed(peer, term, b);
                tx.reset();
            } else {
                if (offset > tx->offset) tx->attempts = 0;
                tx->offset = offset;
                tx->deadline = 0;
            }
            return;
        }
        const auto payload = body.subspan(header);
        if (body[60] != std::byte{0} || offset % chunk || payload.empty() ||
            payload.size() != std::min<std::uint64_t>(chunk, request.total() - offset)) return;
        if (term < node_.term()) {
            send({Message{id_, peer, node_.term(), AppendReply{0, 0, 1, false}}});
            return;
        }
        if (!node_.snapshot_contact(peer, term, now())) return;
        if (node_.committed() && node_.committed() == node_.applied() &&
            b.index > node_.committed() && b.term < node_.applied_term(node_.committed())) return;
        if (b.index <= std::max(node_.committed(), machine_->applied())) {
            // Lost final acknowledgment or a follower already ahead. Probe the log to prove the match.
            request.offset = request.total();
            transmit(request, true);
            return;
        }
        if (incoming_ && incoming_->transfer.term == term &&
            incoming_->transfer.boundary.index > b.index) return;
        if (!incoming_ || incoming_->transfer.peer != peer || incoming_->transfer.term != term ||
            incoming_->transfer.boundary != b) {
            if (offset) { transmit(request, true); return; }
            incoming_ = std::make_unique<Incoming>(request, state_file_.parent_path());
        }
        auto& rx = incoming_->transfer;
        rx.deadline = now() + 2000;
#ifdef STRATADB_INSTALL_TESTS
        if (offset && std::getenv("STRATADB_TEST_PAUSE_RECEIVER")) return;
#endif
        if (offset == rx.offset) {
            installation_checkpoint("staging");
            auto remaining = payload;
            while (!remaining.empty()) {
                const auto count = ::write(incoming_->fd, remaining.data(), remaining.size());
                if (count < 0 && errno == EINTR) continue;
                if (count <= 0) { incoming_.reset(); return; }
                remaining = remaining.subspan(static_cast<std::size_t>(count));
            }
            rx.offset += payload.size();
        }
        if (rx.offset != rx.total()) { transmit(rx, true); return; }
#ifdef STRATADB_INSTALL_TESTS
        const auto received = std::chrono::steady_clock::now();
#endif
        std::filesystem::path generation;
        try {
            generation = DatabaseMachine::stage_snapshot(incoming_->path, state_file_.parent_path(),
                                                         cluster_uuid_, {id_, voters}, peer, b);
        } catch (const std::exception& error) {
#ifdef STRATADB_INSTALL_TESTS
            if (std::getenv("STRATADB_TEST_INSTALL_FULL")) throw;
#endif
            std::cerr << "Rejected snapshot " << error.what() << std::endl;
            incoming_.reset();
            transmit(request, true);
            return;
        }
        auto candidate = std::make_unique<DatabaseMachine>(generation / "replica.sdb", nullptr, cluster_uuid_, id_);
        const auto local = candidate->publish_rebound(generation, b.term);
        std::filesystem::create_hard_link(generation / archive(b.index).filename(), marker(generation, b.index));
        struct stat st{};
        if (::lstat((generation / "replica.sdb").c_str(), &st)) fail("stat candidate");
        {
            std::ofstream owner(generation / ".candidate");
            owner << b.index << ' ' << st.st_ino << std::endl;
            if (!owner) fail("record candidate");
        }
        installation_checkpoint("before_publish");
        const auto retired = node_.snapshot();
        node_.install(peer, term, local, generation.filename().string());
        installation_checkpoint("after_publish");

        machine_.swap(candidate);
        directory_.swap(generation);
        ++installed_;
#ifdef STRATADB_INSTALL_TESTS
        if (std::getenv("STRATADB_TEST_INSTALL_TIMING")) {
            const auto end = std::chrono::steady_clock::now();
            std::cerr << "transfer_us="
                      << std::chrono::duration_cast<std::chrono::microseconds>(received - incoming_->started).count()
                      << " install_us=" << std::chrono::duration_cast<std::chrono::microseconds>(end - received).count()
                      << std::endl;
        }
#endif
        outgoing_.fill(std::nullopt);
        // Only retire files from the previously selected generation while its DB lock is held.
        if (retired && generation != state_file_.parent_path()) {
            const auto owner = generation / ".candidate";
            const auto previous = generation / "replica.sdb";
            std::error_code error;
            Index original{};
            std::uint64_t inode{};
            struct stat selected{};
            if (std::filesystem::is_regular_file(std::filesystem::symlink_status(owner, error)) &&
                (std::ifstream(owner) >> original >> inode) && original && original <= retired->index &&
                !::lstat(previous.c_str(), &selected) && S_ISREG(selected.st_mode) && selected.st_ino == inode) {
                retire_archive(generation, *retired);
                if (std::filesystem::remove(previous, error)) std::filesystem::remove(owner, error);
                std::filesystem::remove(generation, error); // succeeds only when empty
            }
        }
        transmit(rx, true);
        incoming_.reset();
    }

    void send(const std::vector<Message>& messages) {
        for (const auto& message : messages) {
            if (const auto* append = std::get_if<Append>(&message.rpc); append && append->entries.empty()) ++heartbeats_;
            auto bytes = encode_rpc(message);
            const auto uuid = std::as_bytes(std::span(cluster_uuid_));
            bytes.insert(bytes.begin(), uuid.begin(), uuid.end());
            if (bytes.size() > datagram_limit) throw std::length_error("Oversized replica datagram");
            const auto peer = address(peers_.at(message.to - 1));
            if (::sendto(socket_.fd, bytes.data(), bytes.size(), 0,
                         reinterpret_cast<const sockaddr*>(&peer), sizeof(peer)) < 0) ++dropped_;
        }
    }

    void receive() {
        std::array<std::byte, datagram_limit + 1> bytes{};
        for (int i = 0; i < datagrams_per_cycle; ++i) {
            sockaddr_in source{};
            socklen_t length = sizeof(source);
            const auto size = ::recvfrom(socket_.fd, bytes.data(), bytes.size(), 0,
                                         reinterpret_cast<sockaddr*>(&source), &length);
            if (size < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return;
                fail("read peer datagram");
            }
            if (static_cast<std::size_t>(size) > datagram_limit || source.sin_family != AF_INET ||
                source.sin_addr.s_addr != htonl(INADDR_LOOPBACK)) { ++dropped_; continue; }
            auto packet = std::span<const std::byte>(bytes).first(static_cast<std::size_t>(size));
            const auto uuid = std::as_bytes(std::span(cluster_uuid_));
            if (packet.size() < uuid.size() || !std::ranges::equal(packet.first(uuid.size()), uuid)) {
                ++dropped_;
                continue;
            }
            const auto body = packet.subspan(uuid.size());
            if (!uuid.empty() && body.size() >= 4 && stratadb::storage::encoding::read<std::uint32_t>(body, 0) == transfer_magic) {
                snapshot_packet(body, source.sin_port);
                continue;
            }
            std::optional<Message> message;
            try { message = decode_rpc(packet.subspan(uuid.size())); }
            catch (const std::invalid_argument&) { ++dropped_; continue; }
            if (message->from > voters.size() || message->to != id_ ||
                htons(peers_[message->from - 1]) != source.sin_port) { ++dropped_; continue; }
            send(node_.receive(*message, now()));
        }
    }

    void input() {
        std::array<char, 1024> buffer{};
        const auto read = ::read(STDIN_FILENO, buffer.data(), buffer.size());
        if (read < 0) { if (errno == EINTR) return; fail("read replica control"); }
        if (read == 0) { running_ = false; return; }
        for (const auto c : std::span(buffer).first(static_cast<std::size_t>(read))) {
            if (c == '\n') {
                if (overflow_) std::cout << "ERROR control line too long" << std::endl;
                else command(line_);
                overflow_ = false;
                line_.clear();
                if (!running_) return;
            } else if (line_.size() < datagram_limit) line_.push_back(c);
            else overflow_ = true;
        }
    }

    void command(const std::string& line) {
        std::istringstream args(line);
        std::string verb;
        args >> verb;
        if (verb == "status") {
            std::cout << "STATUS " << id_ << ' ' << role_name(node_.role()) << ' ' << node_.term() << ' '
                      << node_.leader().value_or(0) << ' ' << node_.last_index() << ' ' << node_.committed()
                      << ' ' << machine_->applied() << ' ' << dropped_ << std::endl;
            return;
        }
        if (verb == "metrics") {
            std::error_code error;
            const auto bytes = std::filesystem::file_size(state_file_, error);
            std::cout << "METRICS " << elections_ << ' ' << heartbeats_ << ' ' << dropped_ << ' ';
            if (error) std::cout << '-';
            else std::cout << bytes;
            if (node_.role() == Role::leader) for (const auto peer : voters) {
                const auto progress = node_.progress(peer);
                std::cout << ' ' << peer << '=' << progress.next << ',' << progress.matched;
            }
            std::cout << std::endl;
            return;
        }
        if (verb == "quit") { running_ = false; return; }
        std::string name;
        args >> name;
        if (verb == "boundary") {
            std::cout << "BOUNDARY " << (node_.snapshot() ? node_.snapshot()->index : 0)
                      << ' ' << node_.log().size() << ' ' << installed_ << std::endl;
            return;
        }
        if (verb == "snapshot" || verb == "compact") {
            try {
                if (!name.empty()) throw std::invalid_argument("Snapshot takes no arguments");
                if (verb == "snapshot") {
                    print_snapshot(machine_->create_snapshot(node_, directory_));
                } else {
                    if (node_.role() != Role::leader || cluster_uuid_.empty() || pending_) {
                        throw std::logic_error("Compaction requires an idle identified leader");
                    }
                    const auto index = machine_->applied();
                    const auto path = archive(index);
                    if (!std::filesystem::exists(path)) {
                        machine_->create_snapshot(node_, directory_);
                        std::filesystem::create_hard_link(path, marker(directory_, index));
                    }
                    const auto image = read_snapshot(path, cluster_uuid_, id_);
                    if (image.info.index != index) throw std::runtime_error("Snapshot index mismatch");
                    const auto old = node_.snapshot();
                    node_.compact(image.info.boundary());
                    outgoing_.fill(std::nullopt);
                    if (old) retire_archive(directory_, *old);
                    std::cout << "COMPACTED " << index << std::endl;
                }
            } catch (const std::exception& error) { std::cout << "ERROR " << error.what() << std::endl; }
            return;
        }
        if (verb == "rows") {
            try {
                const auto rows = machine_->inspect_rows(name, 128);
                std::cout << "LOCAL_ROWS " << rows.size() << '\n';
                for (const auto& row : rows) {
                    std::cout << std::get<std::int64_t>(row[0]) << '\t';
                    constexpr std::string_view hex = "0123456789abcdef";
                    for (const char c : std::get<std::string>(row[1])) {
                        const auto byte = static_cast<unsigned char>(c);
                        std::cout << hex[byte >> 4] << hex[byte & 15];
                    }
                    std::cout << '\n';
                }
                std::cout << std::flush;
            } catch (const std::invalid_argument& error) { std::cout << "ERROR " << error.what() << std::endl; }
            return;
        }
        std::string payload;
        try {
            Mutation mutation{MutationKind::create_table, std::move(name), 0, {}};
            if (verb == "insert" || verb == "update" || verb == "delete") {
                mutation.kind = verb == "insert" ? MutationKind::insert :
                                verb == "update" ? MutationKind::update : MutationKind::erase;
                std::string key;
                args >> key;
                const auto* end = key.data() + key.size();
                const auto [ptr, ec] = std::from_chars(key.data(), end, mutation.key);
                if (ptr != end || ec != std::errc{}) throw std::invalid_argument("Invalid integer key");
                if (verb != "delete") {
                    if (args.peek() == ' ') args.get();
                    std::getline(args, mutation.value);
                }
            } else if (verb != "create") throw std::invalid_argument("Unknown replica command");
            std::string extra;
            if (args >> extra) throw std::invalid_argument("Unexpected argument");
            payload = encode_mutation(mutation);
            if (payload.size() > command_limit) throw std::invalid_argument("Mutation exceeds datagram limit");
        } catch (const std::invalid_argument& error) {
            std::cout << "ERROR " << error.what() << std::endl;
            return;
        }
        if (pending_) { std::cout << "BUSY" << std::endl; return; }
        const auto index = node_.propose(std::move(payload));
        if (!index) {
            std::cout << "NOT_LEADER " << node_.leader().value_or(0) << ' ' << node_.term() << std::endl;
            return;
        }
        pending_ = Pending{*index, node_.term()};
        std::cout << "PENDING " << *index << std::endl;
    }

    NodeId id_;
    std::array<std::uint16_t, 3> peers_;
    std::string cluster_uuid_;
    std::filesystem::path state_file_;
    FileStorage store_;
    std::filesystem::path directory_;
    std::unique_ptr<DatabaseMachine> machine_;
    Node node_;
    Socket socket_;
    Endpoint endpoint_;
    std::optional<Pending> pending_;
    std::string line_;
    bool overflow_ = false;
    bool running_ = true;
    std::uint64_t dropped_ = 0;
    std::uint64_t elections_ = 0;
    std::uint64_t heartbeats_ = 0;
};
}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc > 1 && std::string_view(argv[1]) == "--inspect-snapshot") {
            if (argc != 5) throw std::invalid_argument("usage: stratadb_replica --inspect-snapshot FILE UUID NODE");
            print_snapshot(read_snapshot(argv[2], argv[3], number(argv[4], 3)).info);
            return 0;
        }
        if (argc < 6 || argc > 9) {
            throw std::invalid_argument("usage: stratadb_replica NODE DIRECTORY PORT1 PORT2 PORT3 [CLIENT_PORT] [--cluster-id UUID]");
        }
        const auto id = number(argv[1], 3);
        std::array<std::uint16_t, 3> ports{};
        for (std::size_t i = 0; i < ports.size(); ++i) ports[i] = static_cast<std::uint16_t>(number(argv[i + 3], 65535));
        auto sorted = ports;
        std::ranges::sort(sorted);
        if (std::ranges::adjacent_find(sorted) != sorted.end()) throw std::invalid_argument("Peer ports must be distinct");
        int arg = 6;
        std::uint16_t client_port = 0;
        if (arg < argc && std::string_view(argv[arg]) != "--cluster-id") {
            client_port = static_cast<std::uint16_t>(number(argv[arg++], 65535));
        }
        std::string cluster_uuid;
        if (arg < argc) {
            if (argc - arg != 2 || std::string_view(argv[arg]) != "--cluster-id") {
                throw std::invalid_argument("Expected --cluster-id UUID after the ports");
            }
            cluster_uuid = argv[arg + 1];
            validate_cluster_uuid(cluster_uuid);
        }
        if (std::ranges::find(ports, client_port) != ports.end()) {
            throw std::invalid_argument("Client port must be distinct from peer ports");
        }
        Replica replica(id, argv[2], ports, client_port, std::move(cluster_uuid));
        replica.run();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
