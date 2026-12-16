#include "stratadb/relational/sql.hpp"

#include "sql_expression.hpp"
#include "sql_group.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <locale>
#include <map>
#include <sstream>
#include <set>
#include <utility>
#include <unordered_map>
#include <chrono>

namespace stratadb::relational {
SqlError::SqlError(std::size_t offset, std::string message)
    : std::runtime_error(std::move(message)), offset_(offset) {}

namespace {
using namespace detail;

enum class TokenKind { end, word, number, string, symbol };
struct Token {
    TokenKind kind;
    std::size_t offset;
    std::string text;
};

bool letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
bool digit(char c) { return c >= '0' && c <= '9'; }
bool space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

class Lexer {
public:
    explicit Lexer(std::string_view input) : input_(input) {}

    Token next() {
        while (space(peek())) ++cursor_;
        const auto start = cursor_;
        if (cursor_ == input_.size()) return {TokenKind::end, start, {}};
        const char first = input_[cursor_++];
        if (letter(first)) {
            while (letter(peek()) || digit(peek())) ++cursor_;
            std::string text(input_.substr(start, cursor_ - start));
            for (auto& c : text) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            return {TokenKind::word, start, std::move(text)};
        }
        if (first == '\'') {
            std::string text;
            while (cursor_ < input_.size()) {
                const char c = input_[cursor_++];
                if (c == '\'') {
                    if (peek() != '\'') return {TokenKind::string, start, std::move(text)};
                    ++cursor_;
                }
                text.push_back(c);
            }
            throw SqlError(start, "Unterminated string literal");
        }
        if (digit(first)) {
            while (digit(peek())) ++cursor_;
            if (peek() == '.') {
                ++cursor_;
                while (digit(peek())) ++cursor_;
            }
            if (peek() == 'e' || peek() == 'E') {
                ++cursor_;
                if (peek() == '+' || peek() == '-') ++cursor_;
                if (!digit(peek())) throw SqlError(cursor_, "Expected exponent digits");
                while (digit(peek())) ++cursor_;
            }
            return {TokenKind::number, start, std::string(input_.substr(start, cursor_ - start))};
        }
        if (std::string_view("(),;*=<>!+-/.?").find(first) != std::string_view::npos) {
            if ((first == '<' && (peek() == '>' || peek() == '=')) ||
                ((first == '>' || first == '!') && peek() == '=')) ++cursor_;
            return {TokenKind::symbol, start, std::string(input_.substr(start, cursor_ - start))};
        }
        throw SqlError(start, "Unexpected character");
    }

private:
    char peek() const { return cursor_ < input_.size() ? input_[cursor_] : '\0'; }
    std::string_view input_;
    std::size_t cursor_ = 0;
};

enum class Command { create_table, drop_table, create_index, drop_index, insert, select,
                     update, erase, explain, analyze, show_statistics, sync, show_tables, show_indexes, describe, begin, begin_read, commit, rollback };

struct Projection {
    Expression expr;
    std::string alias;
};
struct Ordering {
    Expression expr;
    bool descending = false;
};

struct Join {
    std::string table;
    std::string alias;
    bool left;
    Expression on;
};
struct Statement {
    explicit Statement(Command command) : command(command) {}
    Command command;
    std::string table;
    std::string index;
    std::string column;
    bool explain_analyze = false;
    std::vector<Projection> assignments;
    std::vector<Column> schema;
    std::vector<std::string> projection;
    std::vector<Row> rows;
    Expression having;
    Expression filter;
    std::vector<Projection> expressions;
    std::vector<Ordering> ordering;
    std::string alias;
    std::vector<Join> joins;
    std::vector<Expression> group;
    bool distinct = false;
    std::optional<std::size_t> limit;
    std::size_t offset = 0;
};

class Parser {
public:
    explicit Parser(std::string_view sql, std::span<const Value> parameters)
        : lexer_(sql), token_(lexer_.next()), parameters_(parameters) {}

    Statement parse() {
        auto statement = command();
        take(";");
        if (token_.kind != TokenKind::end) fail("Expected end of statement");
        if (parameter_ != parameters_.size()) fail("Too many bound parameters");
        return statement;
    }

private:
    [[noreturn]] void fail(std::string message) const { throw SqlError(token_.offset, std::move(message)); }

    void advance() { token_ = lexer_.next(); }

    bool take(std::string_view value) {
        if ((token_.kind != TokenKind::word && token_.kind != TokenKind::symbol) ||
            token_.text != value) return false;
        advance();
        return true;
    }

    void expect(std::string_view value) {
        if (!take(value)) fail("Expected " + std::string(value));
    }

    std::string identifier() {
        if (token_.kind != TokenKind::word) fail("Expected identifier");
        auto name = token_.text;
        advance();
        return name;
    }

    Value literal(bool negative = false) {
        if (!negative && take("?")) {
            if (parameter_ >= parameters_.size()) fail("Missing bound parameter");
            auto value = parameters_[parameter_++];
            if (const auto* real = std::get_if<double>(&value); real && !std::isfinite(*real)) {
                fail("Non-finite bound parameter");
            }
            return value;
        }
        if (take("null")) return {};
        if (take("true")) return true;
        if (take("false")) return false;
        if (token_.kind == TokenKind::string) {
            auto text = std::move(token_.text);
            advance();
            return text;
        }
        negative = negative || take("-");
        if (token_.kind != TokenKind::number) fail("Expected literal");
        const auto text = negative ? "-" + token_.text : token_.text;
        if (text.find_first_of(".eE") == std::string::npos) {
            std::int64_t value{};
            const auto end = text.data() + text.size();
            const auto [ptr, error] = std::from_chars(text.data(), end, value);
            if (ptr != end || error != std::errc{}) fail("Integer literal out of range");
            advance();
            return value;
        }
        std::istringstream stream(text);
        stream.imbue(std::locale::classic());
        double value{};
        if (!(stream >> value) || !stream.eof() || !std::isfinite(value)) fail("Invalid floating-point literal");
        advance();
        return value;
    }

    Column column_definition() {
        Column column{identifier(), Type::integer};
        if (take("integer") || take("int")) column.type = Type::integer;
        else if (take("bigint")) column.type = Type::bigint;
        else if (take("double")) column.type = Type::real;
        else if (take("boolean")) column.type = Type::boolean;
        else if (take("varchar")) {
            column.type = Type::varchar;
            expect("(");
            const auto bound = literal();
            const auto* maximum = std::get_if<std::int64_t>(&bound);
            if (!maximum || *maximum <= 0 || *maximum > static_cast<std::int64_t>(storage::max_record_size)) {
                fail("Invalid VARCHAR length");
            }
            column.length = static_cast<std::uint32_t>(*maximum);
            expect(")");
        } else fail("Expected supported column type");
        for (;;) {
            if (take("primary")) {
                expect("key");
                if (std::exchange(column.primary, true)) fail("Repeated PRIMARY KEY");
            } else if (take("not")) {
                expect("null");
                if (!std::exchange(column.nullable, false)) fail("Repeated NOT NULL");
            } else if (take("unique")) {
                if (std::exchange(column.unique, true)) fail("Repeated UNIQUE");
            } else {
                return column;
            }
        }
    }

    Expression expression(unsigned minimum = 1) {
        if (++expression_count_ > 256) fail("Query expression budget exceeded");
        Expression left;
        if (take("not")) {
            left = std::make_unique<Expr>(Expr{.op = Op::negate});
            left->args.push_back(expression(3));
        } else if (take("(")) {
            left = expression();
            expect(")");
        } else if (take("-")) {
            if (token_.kind == TokenKind::number) {
                left = std::make_unique<Expr>(Expr{.op = Op::constant, .value = literal(true)});
            } else {
                left = std::make_unique<Expr>(Expr{.op = Op::minus});
                left->args.push_back(expression(6));
            }
        } else if (take("+")) {
            left = std::make_unique<Expr>(Expr{.op = Op::plus});
            left->args.push_back(expression(6));
        } else if (token_.kind == TokenKind::word && token_.text != "null" &&
                   token_.text != "true" && token_.text != "false") {
            left = std::make_unique<Expr>(Expr{.op = Op::column, .name = identifier()});
            if (take(".")) {
                left->qualifier = std::move(left->name);
                left->name = identifier();
            } else if (take("(")) {
                left->op = Op::aggregate;
                if (!take("*")) left->args.push_back(expression());
                expect(")");
            }
        } else {
            left = std::make_unique<Expr>(Expr{.op = Op::constant, .value = literal()});
        }

        struct Operator { std::string_view token; Op op; unsigned precedence; };
        constexpr Operator operators[] = {
            {"or", Op::either, 1}, {"and", Op::both, 2},
            {"=", Op::eq, 3}, {"!=", Op::ne, 3}, {"<>", Op::ne, 3},
            {"<", Op::lt, 3}, {"<=", Op::le, 3}, {">", Op::gt, 3}, {">=", Op::ge, 3},
            {"is", Op::is_null, 3}, {"between", Op::between, 3},
            {"+", Op::add, 4}, {"-", Op::subtract, 4},
            {"*", Op::multiply, 5}, {"/", Op::divide, 5}
        };
        while (token_.kind == TokenKind::word || token_.kind == TokenKind::symbol) {
            const auto match = std::ranges::find(operators, token_.text, &Operator::token);
            if (match == std::end(operators) || match->precedence < minimum) break;
            if (++expression_count_ > 256) fail("Query expression budget exceeded");
            advance();
            auto combined = std::make_unique<Expr>(Expr{.op = match->op});
            combined->args.push_back(std::move(left));
            if (match->op == Op::is_null) {
                if (take("not")) combined->op = Op::is_not_null;
                expect("null");
            } else {
                combined->args.push_back(expression(match->precedence + 1));
                if (match->op == Op::between) {
                    expect("and");
                    combined->args.push_back(expression(match->precedence + 1));
                }
            }
            left = std::move(combined);
        }
        return left;
    }

    std::size_t row_count() {
        const auto value = literal();
        const auto* count = std::get_if<std::int64_t>(&value);
        if (!count || !std::in_range<std::size_t>(*count)) fail("Expected nonnegative row count");
        return static_cast<std::size_t>(*count);
    }

    Statement selection(Command kind) {
        Statement result(kind);
        result.distinct = take("distinct");
        if (!take("*")) {
            do {
                auto expr = expression();
                auto alias = take("as") ? identifier() : std::string{};
                result.expressions.push_back({std::move(expr), std::move(alias)});
            } while (take(","));
        }
        expect("from");
        result.table = identifier();
        if (take("as")) result.alias = identifier();
        for (;;) {
            const bool left = take("left");
            const bool inner = !left && take("inner");
            if (!(left || inner || take("join"))) break;
            if (left || inner) expect("join");
            if (result.joins.size() == 7) fail("Too many joined tables");
            Join join{identifier(), {}, left, {}};
            if (take("as")) join.alias = identifier();
            expect("on");
            join.on = expression();
            result.joins.push_back(std::move(join));
        }
        if (take("where")) result.filter = expression();
        if (take("group")) {
            expect("by");
            do result.group.push_back(expression()); while (take(","));
        }
        if (take("having")) result.having = expression();
        if (take("order")) {
            expect("by");
            do {
                auto expr = expression();
                const bool descending = take("desc");
                if (!descending) take("asc");
                result.ordering.push_back({std::move(expr), descending});
            } while (take(","));
        }
        if (take("limit")) {
            result.limit = row_count();
            if (take("offset")) result.offset = row_count();
        }
        return result;
    }

    Statement command() {
        if (take("sync")) return Statement(Command::sync);
        if (take("begin")) {
            if (take("read")) {
                expect("only");
                return Statement(Command::begin_read);
            }
            return Statement(Command::begin);
        }
        if (take("commit")) return Statement(Command::commit);
        if (take("rollback")) return Statement(Command::rollback);
        if (take("show")) {
            if (take("tables")) return Statement(Command::show_tables);
            if (take("statistics")) {
                expect("from");
                Statement result(Command::show_statistics);
                result.table = identifier();
                return result;
            }
            expect("indexes");
            expect("from");
            Statement result(Command::show_indexes);
            result.table = identifier();
            return result;
        }
        if (take("describe")) {
            Statement result(Command::describe);
            result.table = identifier();
            return result;
        }
        if (take("explain")) {
            const bool analyze = take("analyze");
            expect("select");
            auto result = selection(Command::explain);
            result.explain_analyze = analyze;
            return result;
        }
        if (take("analyze")) {
            Statement result(Command::analyze);
            if (token_.kind == TokenKind::word) result.table = identifier();
            return result;
        }
        if (take("select")) return selection(Command::select);
        if (take("create")) {
            if (take("table")) {
                Statement result(Command::create_table);
                result.table = identifier();
                expect("(");
                do result.schema.push_back(column_definition()); while (take(","));
                expect(")");
                return result;
            }
            expect("index");
            Statement result(Command::create_index);
            result.index = identifier();
            expect("on");
            result.table = identifier();
            expect("(");
            result.column = identifier();
            expect(")");
            return result;
        }
        if (take("drop")) {
            if (take("table")) {
                Statement result(Command::drop_table);
                result.table = identifier();
                return result;
            }
            expect("index");
            Statement result(Command::drop_index);
            result.index = identifier();
            return result;
        }
        if (take("insert")) {
            Statement result(Command::insert);
            expect("into");
            result.table = identifier();
            if (take("(")) {
                do result.projection.push_back(identifier()); while (take(","));
                expect(")");
            }
            expect("values");
            do {
                expect("(");
                Row row;
                do row.push_back(literal()); while (take(","));
                expect(")");
                result.rows.push_back(std::move(row));
            } while (take(","));
            return result;
        }
        if (take("update")) {
            Statement result(Command::update);
            result.table = identifier();
            expect("set");
            do {
                auto name = identifier();
                expect("=");
                result.assignments.push_back({expression(), std::move(name)});
            } while (take(","));
            if (take("where")) result.filter = expression();
            return result;
        }
        if (take("delete")) {
            Statement result(Command::erase);
            expect("from");
            result.table = identifier();
            if (take("where")) result.filter = expression();
            return result;
        }
        fail("Expected supported SQL statement");
    }

    Lexer lexer_;
    Token token_;
    std::size_t expression_count_ = 0;
    std::span<const Value> parameters_;
    std::size_t parameter_ = 0;
};
std::string type_name(Type type) {
    switch (type) {
    case Type::integer: return "INTEGER";
    case Type::bigint: return "BIGINT";
    case Type::real: return "DOUBLE";
    case Type::boolean: return "BOOLEAN";
    case Type::varchar: return "VARCHAR";
    }
    throw std::logic_error("Invalid schema type");
}

void bind_insert(Database& database, Statement& statement) {
    if (statement.projection.empty()) return;
    const auto schema = database.table(statement.table);
    std::vector<std::size_t> positions;
    std::set<std::size_t> seen;
    for (const auto& name : statement.projection) {
        const auto found = std::ranges::find(schema.columns, name, &Column::name);
        if (found == schema.columns.end()) throw std::invalid_argument("Unknown insert column " + name);
        const auto position = static_cast<std::size_t>(found - schema.columns.begin());
        if (!seen.insert(position).second) throw std::invalid_argument("Duplicate insert column " + name);
        positions.push_back(position);
    }
    for (auto& row : statement.rows) {
        if (row.size() != positions.size()) throw std::invalid_argument("Wrong number of insert values");
        Row expanded(schema.columns.size());
        for (std::size_t i = 0; i < positions.size(); ++i) expanded[positions[i]] = std::move(row[i]);
        row = std::move(expanded);
    }
}
}  // namespace

namespace {
Statement parse_statement(std::string_view sql, std::span<const Value> parameters) {
    if (sql.size() > 1024 * 1024) throw SqlError(0, "Statement exceeds 1 MiB");
    return Parser(sql, parameters).parse();
}

SqlMode mode(Command command) {
    switch (command) {
    case Command::begin: return SqlMode::begin_write;
    case Command::begin_read: return SqlMode::begin_read;
    case Command::commit: return SqlMode::commit;
    case Command::rollback: return SqlMode::rollback;
    case Command::select:
    case Command::explain:
    case Command::show_tables:
    case Command::show_indexes:
    case Command::show_statistics:
    case Command::describe: return SqlMode::read;
    default: return SqlMode::write;
    }
}
std::optional<std::pair<std::size_t, std::size_t>> hash_keys(
        const Expr& on, const std::vector<SourceColumn>& source, std::size_t left_width) {
    if (on.op != Op::eq) return {};
    const auto find = [&](const Expr& expr) -> std::optional<std::size_t> {
        if (expr.op != Op::column || expr.qualifier.empty()) return {};
        for (std::size_t i = 0; i < source.size(); ++i) {
            const auto& candidate = source[i];
            if (candidate.qualifier == expr.qualifier && candidate.column.name == expr.name &&
                (candidate.column.type == Type::integer || candidate.column.type == Type::bigint)) return i;
        }
        return {};
    };
    auto a = find(*on.args[0]);
    auto b = find(*on.args[1]);
    if (!a || !b || (*a < left_width) == (*b < left_width)) return {};
    if (*a >= left_width) std::swap(a, b);
    return std::pair{*a, *b - left_width};
}

std::optional<std::int64_t> hash_value(const Value& value) {
    if (const auto* v = std::get_if<std::int32_t>(&value)) return *v;
    if (const auto* v = std::get_if<std::int64_t>(&value)) return *v;
    return {};
}

bool contains_aggregate(const Expr& expr) {
    return expr.op == Op::aggregate ||
        std::ranges::any_of(expr.args, [](const auto& child) { return contains_aggregate(*child); });
}

bool nonthrowing_filter(const Expr& expr) {
    switch (expr.op) {
    case Op::plus: case Op::minus: case Op::add: case Op::subtract:
    case Op::multiply: case Op::divide: case Op::aggregate: return false;
    default: return std::ranges::all_of(expr.args, [](const auto& arg) { return nonthrowing_filter(*arg); });
    }
}

void index_ranges(const Expr& expr, const TableInfo& table, std::vector<IntegerRange>& ranges) {
    if (expr.op == Op::both) {
        for (const auto& arg : expr.args) index_ranges(*arg, table, ranges);
        return;
    }
    const auto add = [&](const Expr& name, const Expr& literal, Op op) {
        if (name.op != Op::column || literal.op != Op::constant) return;
        const auto position = std::ranges::find(table.columns, name.name, &Column::name);
        const auto value = hash_value(literal.value);
        if (position == table.columns.end() || !value ||
            (position->type != Type::integer && position->type != Type::bigint)) return;
        const auto minimum = std::numeric_limits<std::int64_t>::min();
        const auto maximum = std::numeric_limits<std::int64_t>::max();
        auto found = std::ranges::find(ranges, name.name, &IntegerRange::column);
        if (found == ranges.end()) found = ranges.insert(ranges.end(), {name.name, minimum, maximum});
        if ((op == Op::gt && *value == maximum) || (op == Op::lt && *value == minimum)) {
            found->low = maximum;
            found->high = minimum;
            return;
        }
        if (op == Op::eq || op == Op::ge || op == Op::gt) {
            found->low = std::max(found->low, op == Op::gt ? *value + 1 : *value);
        }
        if (op == Op::eq || op == Op::le || op == Op::lt) {
            found->high = std::min(found->high, op == Op::lt ? *value - 1 : *value);
        }
    };
    if (expr.op == Op::between) {
        add(*expr.args[0], *expr.args[1], Op::ge);
        add(*expr.args[0], *expr.args[2], Op::le);
    } else if (expr.op == Op::eq || expr.op == Op::ge || expr.op == Op::gt ||
               expr.op == Op::le || expr.op == Op::lt) {
        add(*expr.args[0], *expr.args[1], expr.op);
        const auto reversed = expr.op == Op::ge ? Op::le : expr.op == Op::gt ? Op::lt :
                              expr.op == Op::le ? Op::ge : expr.op == Op::lt ? Op::gt : Op::eq;
        add(*expr.args[1], *expr.args[0], reversed);
    }
}

struct GroupBinding {
    const std::vector<Expression>& keys;
    const std::vector<SourceColumn>& input;
    std::vector<const Expr*> expressions;
    std::vector<SourceColumn> output;

    Expression rewrite(const Expr& expr) {
        const auto found = std::ranges::find_if(expressions, [&](const Expr* item) {
            return same_expression(*item, expr);
        });
        if (found != expressions.end()) return slot(static_cast<std::size_t>(found - expressions.begin()));
        if (expr.op == Op::aggregate) {
            auto type = ValueType::integer;
            if (expr.name == "avg") type = ValueType::real;
            else if (expr.name != "count" && !expr.args.empty()) {
                type = bind_expression(*expr.args.front(), input).type;
            }
            return append(expr, type);
        }
        if (std::ranges::any_of(keys, [&](const auto& key) { return same_expression(*key, expr); })) {
            return append(expr, bind_expression(expr, input).type);
        }
        if (expr.op == Op::column) throw std::invalid_argument("Ungrouped column " + expr.name);
        auto result = std::make_unique<Expr>(Expr{.op = expr.op, .value = expr.value});
        for (const auto& child : expr.args) result->args.push_back(rewrite(*child));
        return result;
    }

    Expression append(const Expr& expr, ValueType type) {
        const auto i = expressions.size();
        expressions.push_back(&expr);
        output.push_back({Column{"_group_" + std::to_string(i), Type::boolean}, "", type});
        return slot(i);
    }

    static Expression slot(std::size_t i) {
        return std::make_unique<Expr>(Expr{.op = Op::column, .name = "_group_" + std::to_string(i)});
    }
};

Plan select_query(Database& database, const Statement& command, bool force_scan,
                  const std::function<void(const std::vector<std::string>&)>& columns,
                  const std::function<bool(Row)>& emit, QueryMemory& memory, std::stop_token stop = {}) {
    const auto started = std::chrono::steady_clock::now();
    const auto schema = database.table(command.table);
    auto source = source_columns(schema, command.alias);
    struct JoinState {
        const Join* syntax;
        BoundExpression on;
        std::size_t width;
        std::optional<std::pair<std::size_t, std::size_t>> hash;
        std::vector<Row> rows{};
        std::unordered_map<std::int64_t, std::vector<std::size_t>> index{};
        std::size_t step = 0;
        std::size_t probes = 0;
        std::size_t outputs = 0;
    };
    std::vector<JoinState> joins;
    auto left_stats = database.statistics(command.table);
    std::optional<double> left_rows;
    if (!left_stats.empty()) left_rows = static_cast<double>(left_stats[0].rows);
    for (const auto& join : command.joins) {
        auto right = source_columns(database.table(join.table), join.alias);
        if (std::ranges::any_of(source, [&](const auto& col) { return col.qualifier == right[0].qualifier; })) {
            throw std::invalid_argument("JOIN requires distinct table names or aliases");
        }
        const auto left_width = source.size();
        source.insert(source.end(), right.begin(), right.end());
        auto on = bind_expression(*join.on, source);
        if (on.type != ValueType::boolean && on.type != ValueType::null) {
            throw std::invalid_argument("JOIN ON requires a Boolean expression");
        }
        auto hash = !force_scan ? hash_keys(*join.on, source, left_width) : std::nullopt;
        const auto stats = database.statistics(join.table);
        if (hash && left_rows && !stats.empty()) {
            const auto right_rows = static_cast<double>(stats[0].rows);
            if (*left_rows * right_rows <= 1.5 * (*left_rows + right_rows)) hash.reset();
        }
        left_rows.reset();
        joins.push_back({&join, std::move(on), right.size(), hash});
    }
    const auto filter = command.filter ? std::optional{bind_expression(*command.filter, source)} : std::nullopt;
    if (filter && filter->type != ValueType::boolean && filter->type != ValueType::null) {
        throw std::invalid_argument("WHERE requires a Boolean expression");
    }
    std::vector<IntegerRange> ranges;
    if (command.filter && nonthrowing_filter(*command.filter) && joins.empty()) index_ranges(*command.filter, schema, ranges);
    const auto access = database.optimize_scan(command.table, ranges, force_scan);
    auto plan = access;
    if (!joins.empty()) {
        plan.access = joins.back().hash ? Access::hash_join : Access::nested_loop_join;
        for (const auto& join : joins) plan.table += " " + join.syntax->table;
    }
    plan.steps.push_back({std::string(access_name(access.access)), command.table, {}, {}});
    for (auto& join : joins) {
        join.step = plan.steps.size();
        plan.steps.push_back({join.hash ? "hash_join" : "nested_loop_join", join.syntax->table, {}, {}});
    }
    const auto filter_step = plan.steps.size();
    if (filter) plan.steps.push_back({"filter", "", {}, {}});

    const auto has_aggregate = [](const auto& item) { return contains_aggregate(*item.expr); };
    const bool aggregate = !command.group.empty() || command.having ||
        std::ranges::any_of(command.expressions, has_aggregate) ||
        std::ranges::any_of(command.ordering, has_aggregate);
    std::vector<BoundExpression> projection;
    std::vector<std::string> names;
    GroupBinding grouped{command.group, source, {}, {}};
    for (const auto& item : command.expressions) {
        if (aggregate) {
            auto rewritten = grouped.rewrite(*item.expr);
            projection.push_back(bind_expression(*rewritten, grouped.output));
        }
        else projection.push_back(bind_expression(*item.expr, source));
        names.push_back(!item.alias.empty() ? item.alias
                        : item.expr->op == Op::column || item.expr->op == Op::aggregate
                            ? item.expr->name : "expression" + std::to_string(names.size() + 1));
    }
    if (names.empty()) {
        if (aggregate) throw std::invalid_argument("Grouped SELECT requires an explicit column list");
        for (const auto& col : source) names.push_back(col.column.name);
    }

    std::optional<BoundExpression> having;
    if (command.having) {
        auto rewritten = grouped.rewrite(*command.having);
        having = bind_expression(*rewritten, grouped.output);
        if (having->type != ValueType::boolean && having->type != ValueType::null) {
            throw std::invalid_argument("HAVING requires a Boolean expression");
        }
    }
    std::vector<BoundExpression> ordering;
    for (const auto& item : command.ordering) {
        if (item.expr->op == Op::column && item.expr->qualifier.empty() && !projection.empty()) {
            const auto found = std::ranges::find(names, item.expr->name);
            if (found != names.end()) {
                if (std::count(names.begin(), names.end(), item.expr->name) != 1) {
                    throw std::invalid_argument("Ambiguous ORDER BY name");
                }
                ordering.push_back(projection[static_cast<std::size_t>(found - names.begin())]);
                continue;
            }
        }
        if (aggregate) {
            auto rewritten = grouped.rewrite(*item.expr);
            ordering.push_back(bind_expression(*rewritten, grouped.output));
        } else ordering.push_back(bind_expression(*item.expr, source));
    }
    std::optional<Groups> groups;
    if (aggregate) {
        groups.emplace(command.group, grouped.expressions, source, memory);
        plan.steps.push_back({"aggregate", "", {}, {}});
    }
    if (having) plan.steps.push_back({"having", "", {}, {}});
    plan.steps.push_back({"project", "", {}, {}});
    if (command.distinct) plan.steps.push_back({"distinct", "", {}, {}});
    if (!ordering.empty()) plan.steps.push_back({"sort", "", {}, {}});
    if (command.limit || command.offset) plan.steps.push_back({"limit", "", {}, {}});
    if (command.command == Command::explain && !command.explain_analyze) return plan;

    ExecutionMetrics metrics;
    const auto finish = [&] {
        if (command.explain_analyze) {
            metrics.memory_bytes = memory.peak();
            metrics.elapsed_microseconds = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - started).count());
            plan.actual = metrics;
            if (filter) plan.steps[filter_step].output_rows = metrics.matched;
        }
        return plan;
    };
    if (!command.explain_analyze) columns(names);
    if (command.limit == 0) return finish();
    const auto check_cancel = [&] {
        if (stop.stop_requested()) throw std::runtime_error("Query cancelled");
    };
    auto offset = command.offset;
    std::set<Row, RowLess> distinct;
    const auto output = [&](Row row) {
        check_cancel();
        if (command.distinct) {
            if (distinct.contains(row)) return true;
            memory.charge(row_memory(row) + 48);
            distinct.insert(row);
        }
        if (offset != 0) { --offset; return true; }
        ++metrics.emitted;
        return (command.explain_analyze || emit(std::move(row))) &&
            (!command.limit || metrics.emitted < *command.limit);
    };
    struct Item { Row row; Row keys; };
    std::vector<Item> items;
    const auto project = [&](Row row) {
        Row keys;
        for (const auto& expr : ordering) keys.push_back(expr.evaluate(row));
        Row values;
        if (projection.empty()) values = std::move(row);
        else for (const auto& expr : projection) values.push_back(expr.evaluate(row));
        if (ordering.empty()) return output(std::move(values));
        memory.charge(row_memory(values) + row_memory(keys) + sizeof(Item));
        items.push_back({std::move(values), std::move(keys)});
        return true;
    };
    const auto consume = [&](Row row) {
        check_cancel();
        if (filter && !truth(filter->evaluate(row))) return true;
        ++metrics.matched;
        if (groups) { groups->add(row); return true; }
        if (ordering.empty() && !command.distinct && offset != 0) { --offset; return true; }
        return project(std::move(row));
    };

    for (auto& join : joins) {
        database.scan(join.syntax->table, {}, true, [&](Row row) {
            check_cancel();
            ++metrics.scanned;
            memory.charge(row_memory(row));
            if (join.hash) {
                if (const auto value = hash_value(row[join.hash->second])) {
                    memory.charge(sizeof(std::size_t) * 2);
                    auto [entry, inserted] = join.index.try_emplace(*value);
                    if (inserted) memory.charge(80);
                    entry->second.push_back(join.rows.size());
                }
            }
            join.rows.push_back(std::move(row));
            return true;
        });
    }
    const auto visit_join = [&](auto&& self, std::size_t i, Row left) -> bool {
        if (i == joins.size()) return consume(std::move(left));
        auto& join = joins[i];
        bool matched = false;
        const auto probe = [&](const Row& right) {
            check_cancel();
            if (++metrics.join_candidates > 10'000'000) throw std::length_error("JOIN exceeds candidate pair budget");
            ++join.probes;
            auto row = left;
            row.insert(row.end(), right.begin(), right.end());
            if (!truth(join.on.evaluate(row))) return true;
            matched = true;
            ++join.outputs;
            return self(self, i + 1, std::move(row));
        };
        if (join.hash) {
            if (const auto key = hash_value(left[join.hash->first])) {
                if (const auto found = join.index.find(*key); found != join.index.end()) {
                    for (const auto position : found->second) if (!probe(join.rows[position])) return false;
                }
            }
        } else for (const auto& row : join.rows) if (!probe(row)) return false;
        if (!matched && join.syntax->left) {
            left.resize(left.size() + join.width);
            ++join.outputs;
            return self(self, i + 1, std::move(left));
        }
        return true;
    };
    std::size_t base_rows = 0;
    database.scan_plan(access, [&](Row row) {
        ++metrics.scanned;
        ++base_rows;
        return visit_join(visit_join, 0, std::move(row));
    });
    if (command.explain_analyze) {
        plan.steps.front().output_rows = base_rows;
        for (const auto& join : joins) {
            plan.steps[join.step].input_rows = join.probes;
            plan.steps[join.step].output_rows = join.outputs;
        }
    }
    if (groups) groups->emit([&](Row row) {
        check_cancel();
        return (having && !truth(having->evaluate(row))) || project(std::move(row));
    });
    if (!ordering.empty()) {
        std::stable_sort(items.begin(), items.end(), [&](const Item& a, const Item& b) {
            check_cancel();
            for (std::size_t i = 0; i < ordering.size(); ++i) {
                if (less(a.keys[i], b.keys[i])) return !command.ordering[i].descending;
                if (less(b.keys[i], a.keys[i])) return command.ordering[i].descending;
            }
            return false;
        });
        for (auto& item : items) if (!output(std::move(item.row))) break;
    }
    return finish();
}
}  // namespace

SqlMode sql_mode(std::string_view sql, std::span<const Value> parameters) {
    return mode(parse_statement(sql, parameters).command);
}

bool sql_is_streaming_select(std::string_view sql, std::span<const Value> parameters) {
    return parse_statement(sql, parameters).command == Command::select;
}

namespace {
enum class LogicalOp : std::int32_t { create = 1, insert = 2, update = 3, erase = 4,
                                      create_index = 5, drop_index = 6, drop_table = 7 };

std::int64_t replica_key(const Value& value) {
    if (const auto* big = std::get_if<std::int64_t>(&value)) return *big;
    if (const auto* small = std::get_if<std::int32_t>(&value)) return *small;
    throw std::invalid_argument("Replicated mutation requires an integer primary key");
}

Predicate replica_predicate(Database& db, std::string_view name, const Row& operation) {
    const auto& column = std::get<std::string>(operation.at(2));
    const auto table = db.table(name);
    const auto found = std::ranges::find(table.columns, column, &Column::name);
    if (found == table.columns.end() || !found->primary ||
        (found->type != Type::integer && found->type != Type::bigint)) {
        throw std::invalid_argument("Replicated mutation must address the integer primary key");
    }
    return {column, Compare::equal, std::get<std::int64_t>(operation.at(3))};
}
}  // namespace

Row compile_replicated_sql(std::string_view sql, std::span<const Value> parameters) {
    const auto parsed = parse_statement(sql, parameters);
    const auto head = [&](LogicalOp op, std::string name) {
        return Row{static_cast<std::int32_t>(op), std::move(name)};
    };
    switch (parsed.command) {
    case Command::create_table: {
        auto result = head(LogicalOp::create, parsed.table);
        if (parsed.schema.size() > 16) throw std::invalid_argument("Replicated schemas are limited to 16 columns");
        std::size_t text_capacity = 0;
        for (const auto& col : parsed.schema) {
            text_capacity += col.length;
            result.insert(result.end(), {col.name, static_cast<std::int32_t>(col.type),
                static_cast<std::int64_t>(col.length), col.nullable, col.primary, col.unique});
        }
        if (text_capacity > 2048) throw std::invalid_argument("Replicated schemas are limited to 2048 VARCHAR bytes per row");
        return result;
    }
    case Command::insert: {
        if (!parsed.projection.empty() || parsed.rows.size() != 1) {
            throw std::invalid_argument("Use one positional VALUES row per replicated INSERT");
        }
        auto result = head(LogicalOp::insert, parsed.table);
        result.insert(result.end(), parsed.rows[0].begin(), parsed.rows[0].end());
        return result;
    }
    case Command::update: case Command::erase: {
        const auto& filter = parsed.filter;
        if (!filter || filter->op != Op::eq || filter->args[0]->op != Op::column ||
            !filter->args[0]->qualifier.empty() || filter->args[1]->op != Op::constant) {
            throw std::invalid_argument("Use WHERE primary_key = literal or parameter");
        }
        auto result = head(parsed.command == Command::update ? LogicalOp::update : LogicalOp::erase, parsed.table);
        result.insert(result.end(), {filter->args[0]->name, replica_key(filter->args[1]->value)});
        if (parsed.command == Command::update) {
            if (parsed.assignments.size() != 1 || parsed.assignments[0].expr->op != Op::constant) {
                throw std::invalid_argument("Use one literal or parameter assignment in replicated UPDATE");
            }
            result.insert(result.end(), {parsed.assignments[0].alias, parsed.assignments[0].expr->value});
        }
        return result;
    }
    case Command::create_index: {
        auto result = head(LogicalOp::create_index, parsed.table);
        result.insert(result.end(), {parsed.index, parsed.column});
        return result;
    }
    case Command::drop_index: return head(LogicalOp::drop_index, parsed.index);
    case Command::drop_table: return head(LogicalOp::drop_table, parsed.table);
    default: throw std::invalid_argument("Statement is outside the deterministic replicated write subset");
    }
}

void apply_replicated_sql(Database& database, const Row& operation) {
    const auto kind = static_cast<LogicalOp>(std::get<std::int32_t>(operation.at(0)));
    const auto& target = std::get<std::string>(operation.at(1));
    switch (kind) {
    case LogicalOp::create: {
        if (operation.size() < 8 || (operation.size() - 2) % 6 != 0) {
            throw std::logic_error("Malformed canonical table definition");
        }
        std::vector<Column> columns;
        for (std::size_t i = 2; i < operation.size(); i += 6) {
            const auto length = std::get<std::int64_t>(operation.at(i + 2));
            if (!std::in_range<std::uint32_t>(length)) throw std::logic_error("Invalid canonical column length");
            columns.push_back({std::get<std::string>(operation.at(i)),
                static_cast<Type>(std::get<std::int32_t>(operation.at(i + 1))), static_cast<std::uint32_t>(length),
                std::get<bool>(operation.at(i + 3)), std::get<bool>(operation.at(i + 4)), std::get<bool>(operation.at(i + 5))});
        }
        database.create_table(target, std::move(columns));
        return;
    }
    case LogicalOp::insert:
        database.insert(target, Row(operation.begin() + 2, operation.end()));
        return;
    case LogicalOp::update:
        database.update(target, std::get<std::string>(operation.at(4)), operation.at(5),
                        replica_predicate(database, target, operation));
        return;
    case LogicalOp::erase:
        database.erase(target, replica_predicate(database, target, operation));
        return;
    case LogicalOp::create_index:
        database.create_index(std::get<std::string>(operation.at(2)), target, std::get<std::string>(operation.at(3)));
        return;
    case LogicalOp::drop_index: database.drop_index(target); return;
    case LogicalOp::drop_table: database.drop_table(target); return;
    }
    throw std::logic_error("Unknown canonical SQL operation");
}

SqlResult execute_sql(Database& database, std::string_view sql, bool force_scan, std::span<const Value> parameters, std::stop_token stop) {
    Statement command = [&] {
        try {
            return parse_statement(sql, parameters);
        } catch (...) {
            database.abort_statement();
            throw;
        }
    }();
    if (command.command == Command::begin) { database.begin(); return {}; }
    if (command.command == Command::begin_read) throw std::invalid_argument("BEGIN READ ONLY requires a session");
    if (command.command == Command::commit) { database.commit(); return {}; }
    if (command.command == Command::rollback) { database.rollback(); return {}; }
    if (command.command == Command::sync) { database.sync(); return {}; }
    SqlResult result;
    const auto execute = [&] {
        if (stop.stop_requested()) throw std::runtime_error("Query cancelled");
        switch (command.command) {
        case Command::create_table:
            database.create_table(std::move(command.table), std::move(command.schema));
            break;
        case Command::drop_table: database.drop_table(command.table); break;
        case Command::create_index:
            database.create_index(std::move(command.index), command.table, command.column);
            break;
        case Command::drop_index: database.drop_index(command.index); break;
        case Command::insert:
            bind_insert(database, command);
            result.affected = database.insert(command.table, std::move(command.rows)).size();
            break;
        case Command::analyze:
            if (!command.table.empty()) database.analyze(command.table);
            else for (const auto& table : database.tables()) database.analyze(table.name);
            break;
        case Command::show_statistics:
            result.columns = {"column", "rows", "nulls", "sample_size"};
            for (const auto& stats : database.statistics(command.table)) {
                result.rows.push_back({stats.column, static_cast<std::int64_t>(stats.rows),
                    static_cast<std::int64_t>(stats.nulls), static_cast<std::int64_t>(stats.sample.size())});
            }
            break;
        case Command::update:
        case Command::erase: {
            const auto table = database.table(command.table);
            const auto source = source_columns(table, {});
            const auto filter = command.filter ? std::optional{bind_expression(*command.filter, source)} : std::nullopt;
            if (filter && filter->type != ValueType::boolean && filter->type != ValueType::null) {
                throw std::invalid_argument("WHERE requires a Boolean expression");
            }
            std::vector<std::pair<std::size_t, BoundExpression>> assignments;
            std::set<std::string> names;
            for (const auto& item : command.assignments) {
                const auto col = std::ranges::find(table.columns, item.alias, &Column::name);
                if (col == table.columns.end() || !names.insert(item.alias).second) {
                    throw std::invalid_argument("Unknown or duplicate UPDATE column " + item.alias);
                }
                assignments.emplace_back(static_cast<std::size_t>(col - table.columns.begin()),
                                         bind_expression(*item.expr, source));
            }
            const auto predicate = [&](const Row& row) {
                if (stop.stop_requested()) throw std::runtime_error("Query cancelled");
                return !filter || truth(filter->evaluate(row));
            };
            std::function<Row(const Row&)> mutation;
            if (command.command == Command::update) {
                mutation = [&](const Row& original) {
                    auto row = original;
                    for (const auto& [col, expr] : assignments) row[col] = expr.evaluate(original);
                    return row;
                };
            }
            std::vector<IntegerRange> ranges;
            if (command.filter && nonthrowing_filter(*command.filter)) index_ranges(*command.filter, table, ranges);
            result.affected = database.transform(database.optimize_scan(command.table, ranges, force_scan),
                                                 predicate, mutation);
            break;
        }
        case Command::select:
        case Command::explain: {
            QueryMemory memory;
            const auto plan = select_query(database, command, force_scan,
                [&](const auto& names) { result.columns = names; },
                [&](Row row) {
                    memory.charge(row_memory(row));
                    result.rows.push_back(std::move(row));
                    return true;
                }, memory, stop);
            if (command.command == Command::explain) result.plan = plan;
            break;
        }
        case Command::show_tables:
            result.columns = {"table"};
            for (const auto& table : database.tables()) result.rows.push_back({table.name});
            break;
        case Command::show_indexes:
            result.columns = {"index", "column"};
            for (const auto& idx : database.indexes(command.table)) result.rows.push_back({idx.name, idx.column});
            break;
        case Command::describe:
            result.columns = {"column", "type", "length", "nullable", "primary", "unique"};
            for (const auto& col : database.table(command.table).columns) {
                result.rows.push_back({col.name, type_name(col.type), static_cast<std::int64_t>(col.length),
                                       col.nullable, col.primary, col.unique});
            }
            break;
        case Command::sync:
        case Command::begin:
        case Command::begin_read:
        case Command::commit:
        case Command::rollback: throw std::logic_error("Unexpected transaction control statement");
        }
    };
    try {
        if (mode(command.command) == SqlMode::read) database.read_statement(execute);
        else database.statement(execute);
    } catch (...) {
        database.abort_statement();
        throw;
    }
    return result;
}
void stream_sql(Database& database, std::string_view sql,
                const std::function<void(const std::vector<std::string>&)>& columns,
                const std::function<bool(Row)>& rows, bool force_scan, std::stop_token stop, std::span<const Value> parameters) {
    try {
        auto command = parse_statement(sql, parameters);
        if (command.command != Command::select) throw std::invalid_argument("Streaming requires SELECT");
        QueryMemory memory;
        database.read_statement([&] { select_query(database, command, force_scan, columns, rows, memory, stop); });
    } catch (...) {
        database.abort_statement();
        throw;
    }
}
}  // namespace stratadb::relational
