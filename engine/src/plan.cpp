#include "stratadb/relational/plan.hpp"

#include <locale>
#include <sstream>
#include <utility>

namespace stratadb::relational {
Plan::Plan(Access access, std::string table, std::string index)
    : access(access), table(std::move(table)), index(std::move(index)) {}

std::string_view access_name(Access access) {
    switch (access) {
    case Access::sequential_scan: return "sequential_scan";
    case Access::index_lookup: return "index_lookup";
    case Access::index_range: return "index_range";
    case Access::nested_loop_join: return "nested_loop_join";
    case Access::hash_join: return "hash_join";
    }
    return "unknown";
}

std::string explain_text(const Plan& plan) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << access_name(plan.access) << '\t' << plan.table << '\t' << plan.index;
    if (plan.range) out << "\nbounds\t" << plan.range->column << '\t' << plan.range->low << '\t' << plan.range->high;
    if (plan.estimated_table_rows || plan.estimated_access_rows || plan.estimated_cost) {
        out << "\nestimate";
        if (plan.estimated_table_rows) out << "\ttable_rows=" << *plan.estimated_table_rows;
        if (plan.estimated_access_rows) out << "\taccess_rows=" << *plan.estimated_access_rows;
        if (plan.estimated_cost) out << "\tcost=" << *plan.estimated_cost;
    }
    for (const auto& step : plan.steps) {
        out << "\noperator\t" << step.operation << '\t' << step.relation;
        if (step.input_rows) out << "\tin=" << *step.input_rows;
        if (step.output_rows) out << "\tout=" << *step.output_rows;
    }
    if (plan.actual) {
        const auto& m = *plan.actual;
        out << "\nactual\tscanned=" << m.scanned << "\tmatched=" << m.matched
            << "\temitted=" << m.emitted << "\tjoin_candidates=" << m.join_candidates
            << "\ttracked_bytes=" << m.memory_bytes << "\telapsed_us=" << m.elapsed_microseconds;
    }
    return out.str();
}
}  // namespace stratadb::relational
