#pragma once

#include "stratadb/relational/database.hpp"

namespace stratadb::relational::detail {

enum class Op {
    constant, column, aggregate, plus, minus, add, subtract, multiply, divide,
    eq, ne, lt, le, gt, ge, both, either, negate, is_null, is_not_null, between
};

struct Expr {
    Op op;
    Value value{};
    std::string name{};
    std::string qualifier{};
    std::vector<std::unique_ptr<Expr>> args{};
};

using Expression = std::unique_ptr<Expr>;

enum class ValueType { null, integer, real, boolean, text };
struct BoundExpression {
    ValueType type;
    std::function<Value(const Row&)> evaluate;
};

struct SourceColumn {
    Column column;
    std::string qualifier;
    std::optional<ValueType> expression_type{};
};

std::vector<SourceColumn> source_columns(const TableInfo& table, std::string_view alias);
BoundExpression bind_expression(const Expr& expr, const std::vector<SourceColumn>& source);
bool same_expression(const Expr& a, const Expr& b);
std::optional<Predicate> search_predicate(const Expr& expr, const TableInfo& table);
bool truth(const Value& value);
bool less(const Value& lhs, const Value& rhs);

}  // namespace stratadb::relational::detail
