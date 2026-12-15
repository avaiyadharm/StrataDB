#include "sql_expression.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace stratadb::relational::detail {
namespace {

bool null(const Value& value) { return std::holds_alternative<std::monostate>(value); }

ValueType column_type(Type type) {
    switch (type) {
    case Type::integer:
    case Type::bigint: return ValueType::integer;
    case Type::real: return ValueType::real;
    case Type::boolean: return ValueType::boolean;
    case Type::varchar: return ValueType::text;
    }
    throw std::logic_error("Unknown column type");
}

ValueType value_type(const Value& value) {
    switch (value.index()) {
    case 0: return ValueType::null;
    case 1: return ValueType::boolean;
    case 2:
    case 3: return ValueType::integer;
    case 4: return ValueType::real;
    case 5: return ValueType::text;
    default: throw std::logic_error("Unknown value type");
    }
}

bool numeric(ValueType type) { return type == ValueType::integer || type == ValueType::real; }
bool compatible(ValueType a, ValueType b) {
    return a == ValueType::null || b == ValueType::null || a == b || (numeric(a) && numeric(b));
}
bool accepts(ValueType actual, ValueType expected) {
    return actual == expected || actual == ValueType::null;
}

std::int64_t integer(const Value& value) {
    if (const auto* small = std::get_if<std::int32_t>(&value)) return *small;
    return std::get<std::int64_t>(value);
}

double real(const Value& value) {
    if (const auto* number = std::get_if<double>(&value)) return *number;
    return static_cast<double>(integer(value));
}

// Compare without converting a wide integer to double and losing low bits.
int compare_integer_real(std::int64_t a, double b) {
    if (b >= 0x1p63) return -1;
    if (b < -0x1p63) return 1;
    const auto truncated = static_cast<std::int64_t>(b);
    if (const int order = (a > truncated) - (a < truncated); order != 0) return order;
    const auto fragment = b - std::trunc(b);
    return (fragment < 0) - (fragment > 0);
}

int compare(const Value& a, const Value& b) {
    const auto left = value_type(a);
    const auto right = value_type(b);
    if (left == ValueType::integer && right == ValueType::real) return compare_integer_real(integer(a), real(b));
    if (left == ValueType::real && right == ValueType::integer) return -compare_integer_real(integer(b), real(a));
    if (left == ValueType::integer) return (integer(a) > integer(b)) - (integer(a) < integer(b));
    return (a > b) - (a < b);
}

Value arithmetic(Op op, const Value& a, const Value& b) {
    if (null(a) || null(b)) return {};
    if (value_type(a) == ValueType::real || value_type(b) == ValueType::real) {
        const auto x = real(a);
        const auto y = real(b);
        if (op == Op::divide && y == 0.0) throw std::invalid_argument("Division by zero");
        const auto result = op == Op::add ? x + y : op == Op::subtract ? x - y
                          : op == Op::multiply ? x * y : x / y;
        if (!std::isfinite(result)) throw std::invalid_argument("Non-finite arithmetic result");
        return result;
    }
    const auto x = integer(a);
    const auto y = integer(b);
    std::int64_t result = 0;
    bool overflow = false;
    switch (op) {
    case Op::add: overflow = __builtin_add_overflow(x, y, &result); break;
    case Op::subtract: overflow = __builtin_sub_overflow(x, y, &result); break;
    case Op::multiply: overflow = __builtin_mul_overflow(x, y, &result); break;
    case Op::divide:
        if (y == 0) throw std::invalid_argument("Division by zero");
        overflow = x == std::numeric_limits<std::int64_t>::min() && y == -1;
        if (!overflow) result = x / y;
        break;
    default: throw std::logic_error("Invalid arithmetic operator");
    }
    if (overflow) throw std::invalid_argument("Integer arithmetic overflow");
    return result;
}

std::optional<Compare> comparison(Op op) {
    switch (op) {
    case Op::eq: return Compare::equal;
    case Op::ne: return Compare::unequal;
    case Op::lt: return Compare::less;
    case Op::le: return Compare::less_equal;
    case Op::gt: return Compare::greater;
    case Op::ge: return Compare::greater_equal;
    default: return {};
    }
}

}  // namespace

bool truth(const Value& value) { return !null(value) && std::get<bool>(value); }

bool less(const Value& lhs, const Value& rhs) {
    if (null(lhs) || null(rhs)) return null(lhs) && !null(rhs);
    return compare(lhs, rhs) < 0;
}

std::vector<SourceColumn> source_columns(const TableInfo& table, std::string_view alias) {
    std::vector<SourceColumn> result;
    for (const auto& col : table.columns) result.push_back({col, alias.empty() ? table.name : std::string(alias)});
    return result;
}

bool same_expression(const Expr& a, const Expr& b) {
    if (a.op != b.op || a.value != b.value || a.name != b.name || a.qualifier != b.qualifier ||
        a.args.size() != b.args.size()) return false;
    for (std::size_t i = 0; i < a.args.size(); ++i) {
        if (!same_expression(*a.args[i], *b.args[i])) return false;
    }
    return true;
}

BoundExpression bind_expression(const Expr& expr, const std::vector<SourceColumn>& source) {
    const auto op = expr.op;
    if (op == Op::constant) {
        return {value_type(expr.value), [value = expr.value](const Row&) { return value; }};
    }
    if (op == Op::aggregate) throw std::invalid_argument("Aggregate not allowed in this expression");
    if (op == Op::column) {
        std::optional<std::size_t> position;
        for (std::size_t i = 0; i < source.size(); ++i) {
            if (source[i].column.name != expr.name ||
                (!expr.qualifier.empty() && expr.qualifier != source[i].qualifier)) continue;
            if (position) throw std::invalid_argument("Ambiguous column " + expr.name);
            position = i;
        }
        if (!position) throw std::invalid_argument("Unknown column " + expr.name);
        const auto& column = source[*position];
        return {column.expression_type.value_or(column_type(column.column.type)),
                [index = *position](const Row& row) { return row[index]; }};
    }
    auto left = bind_expression(*expr.args[0], source);
    if (op == Op::is_null || op == Op::is_not_null || op == Op::negate || op == Op::plus || op == Op::minus) {
        if (op == Op::negate && !accepts(left.type, ValueType::boolean)) {
            throw std::invalid_argument("NOT requires a Boolean operand");
        }
        const bool sign = op == Op::plus || op == Op::minus;
        if (sign && !numeric(left.type) && left.type != ValueType::null) {
            throw std::invalid_argument("Sign requires a numeric operand");
        }
        return {sign ? left.type : ValueType::boolean,
            [op, evaluate = std::move(left.evaluate)](const Row& row) -> Value {
                auto value = evaluate(row);
                if (op == Op::is_null) return null(value);
                if (op == Op::is_not_null) return !null(value);
                if (null(value)) return {};
                if (op == Op::negate) return !truth(value);
                if (op == Op::plus) return value;
                return arithmetic(Op::subtract, std::int64_t{0}, value);
            }};
    }
    auto right = bind_expression(*expr.args[1], source);
    if (op == Op::both || op == Op::either) {
        if (!accepts(left.type, ValueType::boolean) || !accepts(right.type, ValueType::boolean)) {
            throw std::invalid_argument("AND and OR require Boolean operands");
        }
        return {ValueType::boolean, [op, a = std::move(left.evaluate), b = std::move(right.evaluate)](const Row& row) -> Value {
            const auto first = a(row);
            const bool decisive = op == Op::either;
            if (!null(first) && truth(first) == decisive) return decisive;
            const auto second = b(row);
            if (!null(second) && truth(second) == decisive) return decisive;
            if (null(first) || null(second)) return {};
            return !decisive;
        }};
    }
    if (op == Op::between) {
        auto upper = bind_expression(*expr.args[2], source);
        if (!compatible(left.type, right.type) || !compatible(left.type, upper.type)) {
            throw std::invalid_argument("Incompatible BETWEEN operands");
        }
        return {ValueType::boolean, [a = std::move(left.evaluate), b = std::move(right.evaluate),
                                    c = std::move(upper.evaluate)](const Row& row) -> Value {
            const auto x = a(row);
            const auto lower = b(row);
            if (!null(x) && !null(lower) && compare(x, lower) < 0) return false;
            const auto upper = c(row);
            if (!null(x) && !null(upper) && compare(x, upper) > 0) return false;
            if (null(x) || null(lower) || null(upper)) return {};
            return true;
        }};
    }
    if (comparison(op)) {
        if (!compatible(left.type, right.type)) throw std::invalid_argument("Incompatible comparison operands");
        return {ValueType::boolean, [op, a = std::move(left.evaluate), b = std::move(right.evaluate)](const Row& row) -> Value {
            const auto x = a(row);
            const auto y = b(row);
            if (null(x) || null(y)) return {};
            const int order = compare(x, y);
            switch (op) {
            case Op::eq: return order == 0;
            case Op::ne: return order != 0;
            case Op::lt: return order < 0;
            case Op::le: return order <= 0;
            case Op::gt: return order > 0;
            case Op::ge: return order >= 0;
            default: throw std::logic_error("Invalid comparison");
            }
        }};
    }
    if ((!numeric(left.type) && left.type != ValueType::null) ||
        (!numeric(right.type) && right.type != ValueType::null)) {
        throw std::invalid_argument("Arithmetic requires numeric operands");
    }
    return {left.type == ValueType::real || right.type == ValueType::real ? ValueType::real : ValueType::integer,
        [op, a = std::move(left.evaluate), b = std::move(right.evaluate)](const Row& row) {
            return arithmetic(op, a(row), b(row));
        }};
}

std::optional<Predicate> search_predicate(const Expr& expr, const TableInfo& table) {
    const auto operator_ = comparison(expr.op);
    if (!operator_ || *operator_ == Compare::unequal) return {};
    const auto& lhs = *expr.args[0];
    const auto& rhs = *expr.args[1];
    if (lhs.op != Op::column || rhs.op != Op::constant || value_type(rhs.value) != ValueType::integer) return {};
    const auto col = std::ranges::find(table.columns, lhs.name, &Column::name);
    const auto value = integer(rhs.value);
    if (col == table.columns.end() || (col->type != Type::bigint && col->type != Type::integer) ||
        (col->type == Type::integer && !std::in_range<std::int32_t>(value))) return {};
    return Predicate{lhs.name, *operator_, value};
}

}  // namespace stratadb::relational::detail
