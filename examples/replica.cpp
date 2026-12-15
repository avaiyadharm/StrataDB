#include "stratadb/raft/database_machine.hpp"
#include "stratadb/raft/file_storage.hpp"
#include "stratadb/raft/rpc.hpp"
#include "replica_endpoint.hpp"

#include <algorithm>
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
#include <unistd.h>

namespace {
using namespace stratadb::raft;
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
            std::uint16_t client_port)
        : id_(id), peers_(ports), state_file_(root / "state.raft"), store_(state_file_),
          node_({id, voters}, store_, now(), std::random_device{}(), {200, 400, 35, 1}),
          machine_(root / "replica.sdb"), endpoint_(client_port) {
        if (machine_.applied() > node_.log().size() || std::ranges::any_of(node_.log(), [](const Entry& entry) {
                return entry.payload.size() > command_limit;
            })) throw std::runtime_error("Replica database or log does not match this transport configuration");
        if (::fcntl(socket_.fd, F_SETFL, O_NONBLOCK) != 0 || ::fcntl(socket_.fd, F_SETFD, FD_CLOEXEC) != 0) {
            fail("configure peer socket");
        }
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
                const auto result = machine_.apply(index, entry);
                if (pending_ && pending_->index == index) {
                    if (!pending_->ticket) {
                        std::cout << "COMMITTED " << index << ' '
                                  << (result == ApplyResult::applied ? "applied" : "no_change") << std::endl;
                    } else if (pending_->table) {
                        rows(pending_->ticket, *pending_->table, true);
                    } else {
                        endpoint_.reply(pending_->ticket, response(
                            result == ApplyResult::applied ? Status::committed : Status::no_change, index));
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
    struct Pending {
        Index index;
        Term term;
        Endpoint::Ticket ticket = 0;
        Millis deadline = 0;
        std::optional<std::string> table{};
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

    void status(Endpoint::Ticket ticket) {
        auto out = response(Status::ok, machine_.applied());
        out.u8(static_cast<std::uint8_t>(node_.role()));
        out.u64(node_.log().size());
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
            const auto found = machine_.inspect_rows(table, limit + 1);
            auto out = response(Status::ok, machine_.applied());
            out.u8(quorum ? 1 : 0);
            out.u8(found.size() > limit ? 1 : 0);
            out.u32(static_cast<std::uint32_t>(std::min(found.size(), limit)));
            for (const auto& row : std::span(found).first(std::min(found.size(), limit))) out.row(row);
            endpoint_.reply(ticket, std::move(out));
        } catch (const std::invalid_argument& e) {
            error(ticket, Status::rejected, e.what());
        }
    }

    void dispatch(Endpoint::Ticket ticket, net::Decoder& input) {
        Operation op;
        std::string payload;
        std::optional<std::string> table;
        try {
            op = static_cast<Operation>(input.u8());
            switch (op) {
            case Operation::status: break;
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
            default: throw std::invalid_argument("Unsupported replica client operation");
            }
            input.end();
        } catch (const net::ProtocolError& e) {
            error(ticket, Status::rejected, e.what());
            return;
        } catch (const std::invalid_argument& e) {
            error(ticket, Status::rejected, e.what());
            return;
        }
        if (op == Operation::status) { status(ticket); return; }
        if (op == Operation::local_rows) { rows(ticket, *table, false); return; }
        if (node_.role() != Role::leader) {
            error(ticket, Status::not_leader, "This replica is not the leader");
            return;
        }
        if (pending_ || node_.log().size() >= max_log_entries - 1) {
            error(ticket, Status::resource_exhausted, "Another proposal is pending or the Raft log is full");
            return;
        }
        const auto index = table ? node_.propose_barrier() : node_.propose(std::move(payload));
        pending_ = Pending{index.value(), node_.term(), ticket, now() + 3000, std::move(table)};
    }

    void send(const std::vector<Message>& messages) {
        for (const auto& message : messages) {
            if (const auto* append = std::get_if<Append>(&message.rpc); append && append->entries.empty()) ++heartbeats_;
            const auto bytes = encode_rpc(message);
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
            std::optional<Message> message;
            try { message = decode_rpc(std::span(bytes).first(static_cast<std::size_t>(size))); }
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
                      << node_.leader().value_or(0) << ' ' << node_.log().size() << ' ' << node_.committed()
                      << ' ' << machine_.applied() << ' ' << dropped_ << std::endl;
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
        if (verb == "rows") {
            try {
                const auto rows = machine_.inspect_rows(name, 128);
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
    std::filesystem::path state_file_;
    FileStorage store_;
    Node node_;
    DatabaseMachine machine_;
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
        if (argc != 6 && argc != 7) {
            throw std::invalid_argument("usage: stratadb_replica NODE DIRECTORY PORT1 PORT2 PORT3 [CLIENT_PORT]");
        }
        const auto id = number(argv[1], 3);
        std::array<std::uint16_t, 3> ports{};
        for (std::size_t i = 0; i < ports.size(); ++i) ports[i] = static_cast<std::uint16_t>(number(argv[i + 3], 65535));
        auto sorted = ports;
        std::ranges::sort(sorted);
        if (std::ranges::adjacent_find(sorted) != sorted.end()) throw std::invalid_argument("Peer ports must be distinct");
        const auto client_port = argc == 7 ? static_cast<std::uint16_t>(number(argv[6], 65535)) : std::uint16_t{0};
        if (std::ranges::find(ports, client_port) != ports.end()) {
            throw std::invalid_argument("Client port must be distinct from peer ports");
        }
        Replica replica(id, argv[2], ports, client_port);
        replica.run();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
