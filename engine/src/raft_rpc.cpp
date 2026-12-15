#include "stratadb/raft/rpc.hpp"

#include "encoding.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace stratadb::raft {
namespace {

using Bytes = std::vector<std::byte>;
using storage::encoding::read;
using storage::encoding::write;
constexpr std::uint32_t magic = 0x54464152;
constexpr std::uint8_t version = 1;

template<class T>
void append(Bytes& bytes, T value) {
    const auto offset = bytes.size();
    bytes.resize(offset + sizeof(value));
    write<T>(bytes, offset, value);
}

class Reader {
public:
    explicit Reader(std::span<const std::byte> bytes) : bytes_(bytes) {}
    template<class T> T number() { return read<T>(take(sizeof(T)), 0); }
    bool flag() {
        const auto value = number<std::uint8_t>();
        if (value > 1) throw std::invalid_argument("Invalid Raft RPC flag");
        return value != 0;
    }
    std::span<const std::byte> take(std::size_t size) {
        if (size > bytes_.size()) throw std::invalid_argument("Truncated Raft RPC");
        const auto result = bytes_.first(size);
        bytes_ = bytes_.subspan(size);
        return result;
    }
    void end() const {
        if (!bytes_.empty()) throw std::invalid_argument("Trailing bytes in Raft RPC");
    }
private:
    std::span<const std::byte> bytes_;
};

void check_log_position(Index index, Term term, Term current) {
    if (index > max_log_entries || term > current || ((index == 0) != (term == 0))) {
        throw std::invalid_argument("Invalid Raft RPC log position");
    }
}

void check_value(const Vote& vote, Term term) { check_log_position(vote.last, vote.last_term, term); }
void check_value(const VoteReply&, Term) {}
void check_value(const Append& batch, Term term) {
    check_log_position(batch.previous, batch.previous_term, term);
    if (batch.committed > max_log_entries || batch.entries.size() > max_batch ||
        batch.entries.size() > max_log_entries - batch.previous) throw std::invalid_argument("Invalid Raft RPC batch");
    auto previous = batch.previous_term;
    for (const auto& entry : batch.entries) {
        if (entry.term == 0 || entry.term > term || entry.term < previous ||
            (entry.kind != EntryKind::barrier && entry.kind != EntryKind::command) ||
            (entry.kind == EntryKind::barrier && !entry.payload.empty()) ||
            entry.payload.size() > max_command) throw std::invalid_argument("Invalid Raft RPC entry");
        previous = entry.term;
    }
}
void check_value(const AppendReply& reply, Term) {
    if (reply.previous > max_log_entries ||
        (reply.accepted ? (reply.matched < reply.previous || reply.matched > max_log_entries ||
                           reply.matched - reply.previous > max_batch || reply.next_hint != 0)
                        : (reply.matched != 0 || reply.next_hint == 0 || reply.next_hint > max_log_entries + 1))) {
        throw std::invalid_argument("Invalid Raft RPC acknowledgment");
    }
}

void check_header(NodeId from, NodeId to, Term term) {
    if (from == 0 || to == 0 || from == to || term == 0) throw std::invalid_argument("Invalid Raft RPC routing");
}

}  // namespace

std::vector<std::byte> encode_rpc(const Message& message) {
    check_header(message.from, message.to, message.term);
    Bytes bytes;
    append(bytes, magic);
    append(bytes, version);
    append(bytes, static_cast<std::uint8_t>(message.rpc.index() + 1));
    append(bytes, std::uint16_t{0});
    append(bytes, message.from);
    append(bytes, message.to);
    append(bytes, message.term);
    constexpr std::size_t length_offset = rpc_header_size - sizeof(std::uint32_t);
    append(bytes, std::uint32_t{0});
    std::visit([&](const auto& value) {
        check_value(value, message.term);
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, Vote>) {
            append(bytes, value.last);
            append(bytes, value.last_term);
        } else if constexpr (std::is_same_v<T, VoteReply>) {
            append(bytes, static_cast<std::uint8_t>(value.granted));
        } else if constexpr (std::is_same_v<T, Append>) {
            append(bytes, value.previous);
            append(bytes, value.previous_term);
            append(bytes, value.committed);
            append(bytes, static_cast<std::uint32_t>(value.entries.size()));
            for (const auto& entry : value.entries) {
                append(bytes, entry.term);
                append(bytes, static_cast<std::uint8_t>(entry.kind));
                append(bytes, static_cast<std::uint32_t>(entry.payload.size()));
                const auto payload = std::as_bytes(std::span(entry.payload));
                bytes.insert(bytes.end(), payload.begin(), payload.end());
            }
        } else {
            append(bytes, value.previous);
            append(bytes, value.matched);
            append(bytes, value.next_hint);
            append(bytes, static_cast<std::uint8_t>(value.accepted));
        }
    }, message.rpc);
    write<std::uint32_t>(bytes, length_offset, static_cast<std::uint32_t>(bytes.size() - rpc_header_size));
    return bytes;
}

std::size_t rpc_payload_size(std::span<const std::byte> header) {
    if (header.size() != rpc_header_size || read<std::uint32_t>(header, 0) != magic ||
        read<std::uint8_t>(header, 4) != version || read<std::uint16_t>(header, 6) != 0 ||
        read<std::uint8_t>(header, 5) < 1 || read<std::uint8_t>(header, 5) > 4) {
        throw std::invalid_argument("Invalid Raft RPC header");
    }
    check_header(read<NodeId>(header, 8), read<NodeId>(header, 12), read<Term>(header, 16));
    const auto size = read<std::uint32_t>(header, 24);
    if (size > max_rpc_payload) throw std::invalid_argument("Raft RPC exceeds message limit");
    return size;
}

Message decode_rpc(std::span<const std::byte> bytes) {
    if (bytes.size() < rpc_header_size || rpc_payload_size(bytes.first(rpc_header_size)) != bytes.size() - rpc_header_size) {
        throw std::invalid_argument("Raft RPC length mismatch");
    }
    Reader in(bytes.subspan(rpc_header_size));
    Message message{read<NodeId>(bytes, 8), read<NodeId>(bytes, 12), read<Term>(bytes, 16), Vote{}};
    switch (read<std::uint8_t>(bytes, 5)) {
    case 1: message.rpc = Vote{in.number<Index>(), in.number<Term>()}; break;
    case 2: message.rpc = VoteReply{in.flag()}; break;
    case 3: {
        Append batch{in.number<Index>(), in.number<Term>(), in.number<Index>(), {}};
        const auto count = in.number<std::uint32_t>();
        if (count > max_batch) throw std::invalid_argument("Raft RPC batch is too large");
        batch.entries.reserve(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto term = in.number<Term>();
            const auto kind = static_cast<EntryKind>(in.number<std::uint8_t>());
            const auto size = in.number<std::uint32_t>();
            if (size > max_command) throw std::invalid_argument("Raft command is too large");
            const auto payload = in.take(size);
            batch.entries.push_back({term, kind, std::string(reinterpret_cast<const char*>(payload.data()), payload.size())});
        }
        message.rpc = std::move(batch);
        break;
    }
    case 4: message.rpc = AppendReply{in.number<Index>(), in.number<Index>(), in.number<Index>(), in.flag()}; break;
    default: throw std::logic_error("Unknown Raft RPC type");
    }
    in.end();
    std::visit([&](const auto& value) { check_value(value, message.term); }, message.rpc);
    return message;
}

}  // namespace stratadb::raft
