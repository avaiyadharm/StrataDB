#pragma once

#include "stratadb/raft/node.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace stratadb::raft {

struct SnapshotInfo {
    std::string cluster_uuid;
    NodeId node;
    Index index;
    Term term;
    std::uint64_t database_bytes;
    std::uint64_t checksum;
    SnapshotBoundary boundary() const noexcept { return {index, term, database_bytes, checksum}; }
    bool operator==(const SnapshotInfo&) const = default;
};

struct SnapshotImage {
    SnapshotInfo info;
    std::vector<std::byte> database;
};

// Checks the envelope and local identity before returning the committed database image.
SnapshotImage read_snapshot(const std::filesystem::path& file, std::string_view cluster_uuid, NodeId node);

}  // namespace stratadb::raft
