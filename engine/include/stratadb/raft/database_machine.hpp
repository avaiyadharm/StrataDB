#pragma once

#include "stratadb/raft/node.hpp"
#include "stratadb/relational/database.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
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

enum class ApplyResult { applied, no_change, already_applied };

// Owns the replica database exclusively. Calls must be serialized by its owner.
class DatabaseMachine {
public:
    explicit DatabaseMachine(const std::filesystem::path& path, std::shared_ptr<storage::DiskIo> io = {});
    ApplyResult apply(Index index, const Entry& entry);
    Index applied() const;
    std::vector<relational::Row> inspect_rows(std::string_view table, std::size_t limit = max_log_entries) const;
    std::vector<relational::IndexInfo> inspect_indexes(std::string_view table) const;
    void validate() const;
private:
    ApplyResult mutate(const Mutation& command);
    relational::Database database_;
};

}  // namespace stratadb::raft
