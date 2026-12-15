#pragma once

#include "sql_expression.hpp"

#include <algorithm>
#include <map>
#include <stdexcept>
#include <span>

namespace stratadb::relational::detail {

struct RowLess {
    bool operator()(const Row& a, const Row& b) const;
};

std::size_t row_memory(const Row& row);

inline constexpr std::size_t query_budget = 64 * 1024 * 1024;

class QueryMemory {
public:
    void charge(std::size_t bytes) {
        if (bytes > query_budget - used_) throw std::length_error("Query exceeds shared memory budget");
        used_ += bytes;
        peak_ = std::max(peak_, used_);
    }
    void release(std::size_t bytes) { used_ -= bytes; }
    std::size_t peak() const { return peak_; }
private:
    std::size_t used_ = 0;
    std::size_t peak_ = 0;
};

class Groups {
public:
    Groups(const std::vector<Expression>& grouping, std::span<const Expr* const> projection,
           const std::vector<SourceColumn>& source, QueryMemory& memory);
    ~Groups();
    void add(const Row& row);
    void emit(const std::function<bool(Row)>& visitor) const;

private:
    struct Aggregate;
    struct Cell;
    std::vector<BoundExpression> keys_;
    std::vector<Aggregate> projection_;
    std::map<Row, std::vector<Cell>, RowLess> groups_;
    QueryMemory& memory_;
};

}  // namespace stratadb::relational::detail
