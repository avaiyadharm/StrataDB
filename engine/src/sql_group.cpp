#include "sql_group.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace stratadb::relational::detail {

bool RowLess::operator()(const Row& a, const Row& b) const {
    return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(), less);
}

std::size_t row_memory(const Row& row) {
    std::size_t size = sizeof(Row) + sizeof(Value) * row.size();
    for (const auto& value : row) {
        if (const auto* text = std::get_if<std::string>(&value)) size += text->capacity() + 1;
    }
    return size;
}

namespace {
enum class Function { group, count_all, count, sum, average, minimum, maximum };
bool null_value(const Value& value) { return std::holds_alternative<std::monostate>(value); }

std::int64_t integer_value(const Value& value) {
    if (const auto* number = std::get_if<std::int32_t>(&value)) return *number;
    return std::get<std::int64_t>(value);
}
}  // namespace

struct Groups::Aggregate {
    Function function;
    std::size_t key = 0;
    std::optional<BoundExpression> input;
};

struct Groups::Cell {
    std::int64_t count = 0;
    std::int64_t integer = 0;
    long double real = 0;
    Value extreme;
};

Groups::Groups(const std::vector<Expression>& grouping, std::span<const Expr* const> projection,
               const std::vector<SourceColumn>& source) {
    for (const auto& key : grouping) keys_.push_back(bind_expression(*key, source));
    for (const auto* expr : projection) {
        if (expr->op != Op::aggregate) {
            const auto key = std::ranges::find_if(grouping, [&](const auto& candidate) {
                return same_expression(*candidate, *expr);
            });
            if (key == grouping.end()) throw std::invalid_argument("Projection must match a GROUP BY expression");
            projection_.push_back({Function::group, static_cast<std::size_t>(key - grouping.begin()), {}});
            continue;
        }
        const auto& name = expr->name;
        Function function;
        if (name == "count") function = expr->args.empty() ? Function::count_all : Function::count;
        else if (name == "sum") function = Function::sum;
        else if (name == "avg") function = Function::average;
        else if (name == "min") function = Function::minimum;
        else if (name == "max") function = Function::maximum;
        else throw std::invalid_argument("Unknown aggregate " + name);
        if (function == Function::count_all) {
            projection_.push_back({function, 0, {}});
        } else {
            if (expr->args.size() != 1) throw std::invalid_argument("Aggregate requires one argument");
            auto input = bind_expression(*expr->args.front(), source);
            if ((function == Function::sum || function == Function::average) &&
                input.type != ValueType::integer && input.type != ValueType::real &&
                input.type != ValueType::null) throw std::invalid_argument("SUM and AVG require numeric inputs");
            projection_.push_back({function, 0, std::move(input)});
        }
    }
    if (keys_.empty()) groups_.try_emplace(Row{}, projection_.size());
}

Groups::~Groups() = default;

void Groups::add(const Row& row) {
    Row key;
    for (const auto& expression : keys_) key.push_back(expression.evaluate(row));
    auto entry = groups_.find(key);
    if (entry == groups_.end()) {
        bytes_ += row_memory(key) + projection_.size() * sizeof(Cell) + 64;
        if (bytes_ > query_budget) throw std::length_error("GROUP BY exceeds query memory budget");
        entry = groups_.try_emplace(std::move(key), projection_.size()).first;
    }
    for (std::size_t i = 0; i < projection_.size(); ++i) {
        const auto& aggregate = projection_[i];
        auto& cell = entry->second[i];
        if (aggregate.function == Function::group) continue;
        const auto value = aggregate.input ? aggregate.input->evaluate(row) : Value{true};
        if (null_value(value)) continue;
        if (cell.count == std::numeric_limits<std::int64_t>::max()) throw std::invalid_argument("Aggregate count overflow");
        ++cell.count;
        switch (aggregate.function) {
        case Function::sum:
            if (aggregate.input->type == ValueType::integer) {
                std::int64_t sum;
                if (__builtin_add_overflow(cell.integer, integer_value(value), &sum)) {
                    throw std::invalid_argument("SUM integer overflow");
                }
                cell.integer = sum;
            } else cell.real += std::get<double>(value);
            break;
        case Function::average:
            if (aggregate.input->type == ValueType::integer) cell.real += static_cast<long double>(integer_value(value));
            else cell.real += std::get<double>(value);
            break;
        case Function::minimum:
        case Function::maximum:
            if (cell.count == 1 || (aggregate.function == Function::minimum
                ? less(value, cell.extreme) : less(cell.extreme, value))) {
                if (const auto* old = std::get_if<std::string>(&cell.extreme)) bytes_ -= old->size();
                if (const auto* text = std::get_if<std::string>(&value)) bytes_ += text->size();
                if (bytes_ > query_budget) throw std::length_error("Aggregate exceeds query memory budget");
                cell.extreme = value;
            }
            break;
        default: break;
        }
    }
}

void Groups::emit(const std::function<bool(Row)>& visitor) const {
    for (const auto& [key, cells] : groups_) {
        Row row;
        for (std::size_t i = 0; i < projection_.size(); ++i) {
            const auto& agg = projection_[i];
            const auto& cell = cells[i];
            if (agg.function == Function::group) row.push_back(key[agg.key]);
            else if (agg.function == Function::count || agg.function == Function::count_all) row.push_back(cell.count);
            else if (cell.count == 0) row.emplace_back();
            else if (agg.function == Function::maximum || agg.function == Function::minimum) row.push_back(cell.extreme);
            else if (agg.function == Function::sum && agg.input->type == ValueType::integer) row.push_back(cell.integer);
            else {
                const auto result = static_cast<double>(agg.function == Function::average
                                                       ? cell.real / static_cast<long double>(cell.count)
                                                       : cell.real);
                if (!std::isfinite(result)) throw std::invalid_argument("Non-finite aggregate result");
                row.push_back(result);
            }
        }
        if (!visitor(std::move(row))) return;
    }
}

}  // namespace stratadb::relational::detail
