#pragma once

#include "sql_expression.hpp"

#include <map>
#include <span>

namespace stratadb::relational::detail {

struct RowLess {
    bool operator()(const Row& a, const Row& b) const;
};

std::size_t row_memory(const Row& row);

class Groups {
public:
    Groups(const std::vector<Expression>& grouping, std::span<const Expr* const> projection,
           const std::vector<SourceColumn>& source);
    ~Groups();
    void add(const Row& row);
    void emit(const std::function<bool(Row)>& visitor) const;

private:
    struct Aggregate;
    struct Cell;
    std::vector<BoundExpression> keys_;
    std::vector<Aggregate> projection_;
    std::map<Row, std::vector<Cell>, RowLess> groups_;
    std::size_t bytes_ = 0;
};

inline constexpr std::size_t query_budget = 64 * 1024 * 1024;

}  // namespace stratadb::relational::detail
