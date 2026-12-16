#pragma once

#include "stratadb/relational/database.hpp"

#include <stdexcept>
#include <span>
#include <stop_token>

namespace stratadb::relational {

class SqlError : public std::runtime_error {
public:
    SqlError(std::size_t offset, std::string message);
    std::size_t offset() const noexcept { return offset_; }

private:
    std::size_t offset_;
};

struct SqlResult {
    std::vector<std::string> columns;
    std::vector<Row> rows;
    std::optional<Plan> plan;
    std::size_t affected = 0;
};

enum class SqlMode { read, write, begin_write, begin_read, commit, rollback };
SqlMode sql_mode(std::string_view sql, std::span<const Value> parameters = {});
bool sql_is_streaming_select(std::string_view sql, std::span<const Value> parameters = {});

// Canonical logical operations for the deterministic replicated subset.
Row compile_replicated_sql(std::string_view sql, std::span<const Value> parameters = {});
void apply_replicated_sql(Database& database, const Row& operation);

SqlResult execute_sql(Database& database, std::string_view sql, bool force_scan = false, std::span<const Value> parameters = {},
                      std::stop_token stop = {});

void stream_sql(Database& database, std::string_view sql,
                const std::function<void(const std::vector<std::string>&)>& columns,
                const std::function<bool(Row)>& rows, bool force_scan = false, std::stop_token stop = {},
                std::span<const Value> parameters = {});

}  // namespace stratadb::relational
