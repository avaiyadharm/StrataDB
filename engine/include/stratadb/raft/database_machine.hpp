#pragma once

#include "stratadb/raft/node.hpp"
#include "stratadb/raft/snapshot.hpp"
#include "stratadb/relational/database.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace stratadb::raft {

enum class MutationKind : std::int32_t { create_table = 1, insert = 2, update = 3, erase = 4 };
struct Mutation {
    MutationKind kind;
    std::string table;
    std::int64_t key = 0;
    std::string value;
};

std::string encode_mutation(const Mutation& mutation);
inline constexpr std::size_t sql_batch_limit = 8;
std::string encode_sql_batch(std::string_view client, std::int64_t sequence,
                             std::span<const relational::Row> operations);

enum class ApplyResult { applied, no_change, already_applied, rejected, conflict, stale, gap, full };

struct QueryPreview {
    std::vector<std::string> columns;
    std::vector<relational::Row> rows;
    bool truncated = false;
};

// Owns the replica database exclusively. Calls must be serialized by its owner.
class DatabaseMachine {
public:
    explicit DatabaseMachine(const std::filesystem::path& path, std::shared_ptr<storage::DiskIo> io = {},
                             std::string_view cluster_uuid = {}, NodeId node = 0);
    ApplyResult apply(Index index, const Entry& entry);
    Index applied() const;
    std::vector<relational::Row> inspect_rows(std::string_view table, std::size_t limit = max_log_entries) const;
    std::vector<relational::IndexInfo> inspect_indexes(std::string_view table) const;
    QueryPreview inspect_sql(std::string_view sql, std::span<const relational::Value> parameters = {});
    // Produces an isolated, durable candidate. The caller owns publication.
    static std::filesystem::path stage_snapshot(const std::filesystem::path& file,
                                                const std::filesystem::path& root,
                                                std::string_view uuid, const Membership& recipient,
                                                NodeId source, const SnapshotBoundary& expected);
    SnapshotBoundary publish_rebound(const std::filesystem::path& directory, Term term) const;
    SnapshotInfo create_snapshot(const Node& node, const std::filesystem::path& directory) const;
    void verify_snapshot_boundary(const SnapshotBoundary& boundary, const std::filesystem::path& directory) const;
    void validate() const;
private:
    ApplyResult apply_batch(Index index, const relational::Row& fields, const std::string& payload);
    ApplyResult mutate(const Mutation& command);
    relational::Database database_;
    std::string cluster_uuid_;
    NodeId node_;
};

}  // namespace stratadb::raft
