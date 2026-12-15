#pragma once

#include "stratadb/relational/database.hpp"

#include <stdexcept>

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

SqlResult execute_sql(Database& database, std::string_view sql, bool force_scan = false);

}  // namespace stratadb::relational
