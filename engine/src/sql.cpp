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
        if (std::string_view("(),;*=<>!+-/.").find(first) != std::string_view::npos) {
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
                     update, erase, explain, sync, show_tables, show_indexes, describe, begin, begin_read, commit, rollback };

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
    std::optional<std::string> arithmetic_source;
    bool subtract = false;
    std::vector<Column> schema;
    std::vector<std::string> projection;
    std::vector<Row> rows;
    Value value;
    std::optional<Predicate> where;
    Expression filter;
    std::vector<Projection> expressions;
    std::vector<Ordering> ordering;
    std::string alias;
    std::optional<Join> join;
    std::vector<Expression> group;
    bool distinct = false;
    std::optional<std::size_t> limit;
    std::size_t offset = 0;
};

class Parser {
public:
    explicit Parser(std::string_view sql) : lexer_(sql), token_(lexer_.next()) {}

    Statement parse() {
        auto statement = command();
        take(";");
        if (token_.kind != TokenKind::end) fail("Expected end of statement");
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

    std::optional<Predicate> where() {
        if (!take("where")) return {};
        auto column = identifier();
        if (take("is")) {
            const bool negative = take("not");
            expect("null");
            return Predicate{std::move(column), negative ? Compare::is_not_null : Compare::is_null};
        }
        constexpr std::pair<std::string_view, Compare> comparisons[] = {
            {"=", Compare::equal}, {"<>", Compare::unequal}, {"!=", Compare::unequal},
            {"<", Compare::less}, {"<=", Compare::less_equal},
            {">", Compare::greater}, {">=", Compare::greater_equal}};
        for (const auto& [token, comparison] : comparisons) {
            if (take(token)) return Predicate{std::move(column), comparison, literal()};
        }
        fail("Expected comparison operator");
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
        const bool left = take("left");
        const bool inner = !left && take("inner");
        if (left || inner || take("join")) {
            if (left || inner) expect("join");
            Join join{identifier(), {}, left, {}};
            if (take("as")) join.alias = identifier();
            expect("on");
            join.on = expression();
            result.join = std::move(join);
        }
        if (take("where")) result.filter = expression();
        if (take("group")) {
            expect("by");
            do result.group.push_back(expression()); while (take(","));
        }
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
            expect("select");
            return selection(Command::explain);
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
            result.column = identifier();
            expect("=");
            if (token_.kind == TokenKind::word && token_.text != "null" &&
                token_.text != "true" && token_.text != "false") {
                result.arithmetic_source = identifier();
                result.subtract = take("-");
                if (!result.subtract) expect("+");
            }
            result.value = literal();
            result.where = where();
            return result;
        }
        if (take("delete")) {
            Statement result(Command::erase);
            expect("from");
            result.table = identifier();
            result.where = where();
            return result;
        }
        fail("Expected supported SQL statement");
    }

    Lexer lexer_;
    Token token_;
    std::size_t expression_count_ = 0;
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
Statement parse_statement(std::string_view sql) {
    if (sql.size() > 1024 * 1024) throw SqlError(0, "Statement exceeds 1 MiB");
    return Parser(sql).parse();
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

Plan select_query(Database& database, const Statement& command, bool force_scan,
                  const std::function<void(const std::vector<std::string>&)>& columns,
                  const std::function<bool(Row)>& emit, std::stop_token stop = {}) {
    const auto schema = database.table(command.table);
    auto source = source_columns(schema, command.alias);
    std::optional<BoundExpression> join_on;
    std::size_t right_width = 0;
    if (command.join) {
        const auto right = database.table(command.join->table);
        auto right_source = source_columns(right, command.join->alias);
        if (source.front().qualifier == right_source.front().qualifier) {
            throw std::invalid_argument("JOIN requires distinct table names or aliases");
        }
        right_width = right_source.size();
        source.insert(source.end(), right_source.begin(), right_source.end());
        join_on = bind_expression(*command.join->on, source);
        if (join_on->type != ValueType::boolean && join_on->type != ValueType::null) {
            throw std::invalid_argument("JOIN ON requires a Boolean expression");
        }
    }
    const auto filter = command.filter ? std::optional{bind_expression(*command.filter, source)} : std::nullopt;
    if (filter && filter->type != ValueType::boolean && filter->type != ValueType::null) {
        throw std::invalid_argument("WHERE requires a Boolean expression");
    }
    const auto pushed = command.filter && !command.join ? search_predicate(*command.filter, schema) : std::nullopt;
    const auto hash = command.join && !force_scan
        ? hash_keys(*command.join->on, source, schema.columns.size()) : std::nullopt;
    const auto plan = command.join
        ? Plan{hash ? Access::hash_join : Access::nested_loop_join, command.table + " " + command.join->table, {}}
        : database.explain(command.table, pushed, force_scan);
    const bool aggregate = !command.group.empty() ||
        std::ranges::any_of(command.expressions, [](const auto& item) { return item.expr->op == Op::aggregate; });
    std::vector<BoundExpression> projection;
    std::vector<const Expr*> aggregate_projection;
    std::vector<std::string> names;
    for (const auto& item : command.expressions) {
        if (aggregate) aggregate_projection.push_back(item.expr.get());
        else projection.push_back(bind_expression(*item.expr, source));
        names.push_back(!item.alias.empty() ? item.alias
                        : item.expr->op == Op::column || item.expr->op == Op::aggregate
                            ? item.expr->name : "expression" + std::to_string(names.size() + 1));
    }
    if (names.empty()) {
        if (aggregate) throw std::invalid_argument("Grouped SELECT requires an explicit column list");
        for (const auto& col : source) names.push_back(col.column.name);
    }
    std::optional<Groups> groups;
    if (aggregate) groups.emplace(command.group, aggregate_projection, source);

    std::vector<BoundExpression> ordering;
    for (const auto& item : command.ordering) {
        if (item.expr->op == Op::column && item.expr->qualifier.empty()) {
            const auto found = std::ranges::find(names, item.expr->name);
            if (found != names.end() && (aggregate || !projection.empty())) {
                if (std::count(names.begin(), names.end(), item.expr->name) != 1) {
                    throw std::invalid_argument("Ambiguous ORDER BY name");
                }
                const auto pos = static_cast<std::size_t>(found - names.begin());
                if (aggregate) ordering.push_back({ValueType::null, [pos](const Row& row) { return row[pos]; }});
                else ordering.push_back(projection[pos]);
                continue;
            }
        }
        if (aggregate) throw std::invalid_argument("Grouped ORDER BY requires an output name");
        ordering.push_back(bind_expression(*item.expr, source));
    }
    if (command.command == Command::explain) return plan;
    columns(names);
    if (command.limit == 0) return plan;
    const auto check_cancel = [&] {
        if (stop.stop_requested()) throw std::runtime_error("Query cancelled");
    };
    auto offset = command.offset;
    std::size_t emitted = 0;
    std::set<Row, RowLess> distinct;
    std::size_t distinct_bytes = 0;
    const auto output = [&](Row row) {
        check_cancel();
        if (command.distinct && !distinct.contains(row)) {
            distinct_bytes += row_memory(row) + 48;
            if (distinct_bytes > query_budget) throw std::length_error("DISTINCT exceeds query memory budget");
            distinct.insert(row);
        } else if (command.distinct) {
            return true;
        }
        if (offset != 0) {
            --offset;
            return true;
        }
        ++emitted;
        return emit(std::move(row)) && (!command.limit || emitted < *command.limit);
    };
    struct Item { Row row; Row keys; };
    std::vector<Item> items;
    std::size_t sort_bytes = 0;
    const auto keys_for = [&](const Row& row) {
        Row keys;
        keys.reserve(ordering.size());
        for (const auto& expr : ordering) keys.push_back(expr.evaluate(row));
        return keys;
    };
    const auto accept = [&](Row values, Row keys) {
        if (ordering.empty()) return output(std::move(values));
        sort_bytes += row_memory(values) + row_memory(keys) + sizeof(Item);
        if (sort_bytes > query_budget) throw std::length_error("ORDER BY exceeds query memory budget");
        items.push_back({std::move(values), std::move(keys)});
        return true;
    };
    const auto consume = [&](Row row) {
        check_cancel();
        if (filter && !truth(filter->evaluate(row))) return true;
        if (groups) {
            groups->add(row);
            return true;
        }
        if (ordering.empty() && !command.distinct && offset != 0) { --offset; return true; }
        auto keys = keys_for(row);
        if (projection.empty()) return accept(std::move(row), std::move(keys));
        Row values;
        values.reserve(projection.size());
        for (const auto& expr : projection) values.push_back(expr.evaluate(row));
        return accept(std::move(values), std::move(keys));
    };

    if (!command.join) {
        database.scan(command.table, pushed, force_scan, consume);
    } else {
        std::vector<Row> right_rows;
        std::unordered_map<std::int64_t, std::vector<std::size_t>> index;
        std::size_t bytes = 0;
        database.scan(command.join->table, {}, true, [&](Row row) {
            check_cancel();
            bytes += row_memory(row);
            if (hash) {
                if (const auto value = hash_value(row[hash->second])) {
                    bytes += sizeof(std::size_t) * 2;
                    auto [entry, inserted] = index.try_emplace(*value);
                    if (inserted) bytes += 80;
                    entry->second.push_back(right_rows.size());
                }
            }
            if (bytes > query_budget) throw std::length_error("JOIN build exceeds query memory budget");
            right_rows.push_back(std::move(row));
            return true;
        });
        std::size_t probe_count = 0;
        database.scan(command.table, {}, true, [&](Row left) {
            bool matched = false;
            const auto probe = [&](const Row& right) {
                check_cancel();
                if (++probe_count > 10'000'000) throw std::length_error("JOIN exceeds candidate pair budget");
                auto row = left;
                row.insert(row.end(), right.begin(), right.end());
                if (!truth(join_on->evaluate(row))) return true;
                matched = true;
                return consume(std::move(row));
            };
            if (hash) {
                if (const auto key = hash_value(left[hash->first])) {
                    if (const auto found = index.find(*key); found != index.end()) {
                        for (const auto i : found->second) if (!probe(right_rows[i])) return false;
                    }
                }
            } else {
                for (const auto& right : right_rows) if (!probe(right)) return false;
            }
            if (!matched && command.join->left) {
                left.resize(left.size() + right_width);
                return consume(std::move(left));
            }
            return true;
        });
    }
    if (groups) {
        groups->emit([&](Row row) {
            check_cancel();
            auto keys = keys_for(row);
            return accept(std::move(row), std::move(keys));
        });
    }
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
    return plan;
}
}  // namespace

SqlMode sql_mode(std::string_view sql) { return mode(parse_statement(sql).command); }

SqlResult execute_sql(Database& database, std::string_view sql, bool force_scan) {
    Statement command = [&] {
        try {
            return parse_statement(sql);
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
        case Command::update:
            result.affected = database.update(command.table, command.column, std::move(command.value), command.where,
                                              command.arithmetic_source, command.subtract);
            break;
        case Command::erase: result.affected = database.erase(command.table, command.where); break;
        case Command::select:
        case Command::explain: {
            std::size_t bytes = 0;
            const auto plan = select_query(database, command, force_scan,
                [&](const auto& names) { result.columns = names; },
                [&](Row row) {
                    bytes += row_memory(row);
                    if (bytes > query_budget) throw std::length_error("Query result exceeds memory budget");
                    result.rows.push_back(std::move(row));
                    return true;
                });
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
                const std::function<bool(Row)>& rows, bool force_scan, std::stop_token stop) {
    try {
        auto command = parse_statement(sql);
        if (command.command != Command::select) throw std::invalid_argument("Streaming requires SELECT");
        database.read_statement([&] { select_query(database, command, force_scan, columns, rows, stop); });
    } catch (...) {
        database.abort_statement();
        throw;
    }
}
}  // namespace stratadb::relational
