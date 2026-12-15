#pragma once

#include "stratadb/raft/node.hpp"

#include <cstddef>
#include <span>
#include <vector>

namespace stratadb::raft {

inline constexpr std::size_t rpc_header_size = 28;
inline constexpr std::size_t max_rpc_payload = 28 + max_batch * (13 + max_command);

// Peer messages have their own protocol and are not compatible with SQL client frames.
std::vector<std::byte> encode_rpc(const Message& message);
std::size_t rpc_payload_size(std::span<const std::byte> header);
Message decode_rpc(std::span<const std::byte> bytes);

}  // namespace stratadb::raft
