#pragma once

#include "stratadb/net/protocol.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace stratadb::replica {

enum class Operation : std::uint8_t { status = 1, local_rows = 2, quorum_rows = 3, mutate = 4,
                                     sql_batch = 5, local_sql = 6, quorum_sql = 7, snapshots = 8 };
enum class Status : std::uint8_t { ok, committed, no_change, not_leader, unknown, rejected,
                                   resource_exhausted, unavailable, identity_conflict, stale_request, sequence_gap };

class Endpoint {
public:
    using Ticket = std::uint64_t;
    using Dispatch = std::function<void(Ticket, net::Decoder&)>;
    explicit Endpoint(std::uint16_t port);
    void pump(std::uint64_t now, const Dispatch& dispatch);
    void reply(Ticket ticket, net::Encoder response);

private:
    static constexpr std::size_t header_size = 16;
    static constexpr std::size_t request_limit = 2048;
    struct Connection {
        net::Socket socket;
        Ticket ticket;
        std::uint64_t deadline;
        std::array<std::byte, header_size + request_limit> request{};
        std::size_t used = 0;
        std::size_t expected = header_size;
        std::uint32_t request_id = 0;
        storage::Bytes response{};
        std::size_t sent = 0;
        bool dispatched = false;
        bool closed = false;
    };
    void accept(std::uint64_t now);
    void advance(Connection& connection, const Dispatch& dispatch);

    net::Socket listener_;
    std::vector<Connection> connections_;
    Ticket next_ticket_ = 0;
};

}  // namespace stratadb::replica
