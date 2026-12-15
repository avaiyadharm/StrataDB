#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace stratadb::relational {

enum class Access { sequential_scan, index_lookup, index_range, nested_loop_join, hash_join };

struct IntegerRange {
    std::string column;
    std::int64_t low;
    std::int64_t high;
};

struct ColumnStatistics {
    std::string column;
    std::uint64_t rows = 0;
    std::uint64_t nulls = 0;
    std::vector<std::int64_t> sample;
};

struct PlanStep {
    std::string operation;
    std::string relation;
    std::optional<std::size_t> input_rows;
    std::optional<std::size_t> output_rows;
};

struct ExecutionMetrics {
    std::size_t scanned = 0;
    std::size_t matched = 0;
    std::size_t emitted = 0;
    std::size_t join_candidates = 0;
    std::size_t memory_bytes = 0;
    std::uint64_t elapsed_microseconds = 0;
};

struct Plan {
    Plan(Access access, std::string table, std::string index = {});
    Access access;
    std::string table;
    std::string index;
    std::optional<IntegerRange> range;
    std::optional<double> estimated_table_rows;
    std::optional<double> estimated_access_rows;
    std::optional<double> estimated_cost;
    std::vector<PlanStep> steps;
    std::optional<ExecutionMetrics> actual;
};

std::string_view access_name(Access access);
std::string explain_text(const Plan& plan);

}  // namespace stratadb::relational
