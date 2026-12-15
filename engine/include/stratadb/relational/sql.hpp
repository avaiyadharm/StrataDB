#pragma once

#include "stratadb/relational/database.hpp"

#include <stdexcept>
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
SqlMode sql_mode(std::string_view sql);

SqlResult execute_sql(Database& database, std::string_view sql, bool force_scan = false);

void stream_sql(Database& database, std::string_view sql,
                const std::function<void(const std::vector<std::string>&)>& columns,
                const std::function<bool(Row)>& rows, bool force_scan = false, std::stop_token stop = {});

}  // namespace stratadb::relational
