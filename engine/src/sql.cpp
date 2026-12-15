#include "stratadb/relational/sql.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <locale>
#include <sstream>
#include <set>
#include <utility>

namespace stratadb::relational {
SqlError::SqlError(std::size_t offset, std::string message)
    : std::runtime_error(std::move(message)), offset_(offset) {}

namespace {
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
        if (std::string_view("(),;*=<>!+-").find(first) != std::string_view::npos) {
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
                     update, erase, explain, sync, show_tables, show_indexes, describe, begin, commit, rollback };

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

    Value literal() {
        if (take("null")) return {};
        if (take("true")) return true;
        if (take("false")) return false;
        if (token_.kind == TokenKind::string) {
            auto text = std::move(token_.text);
            advance();
            return text;
        }
        const bool negative = take("-");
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

    Statement selection(Command kind) {
        Statement result(kind);
        if (!take("*")) {
            do result.projection.push_back(identifier()); while (take(","));
        }
        expect("from");
        result.table = identifier();
        result.where = where();
        return result;
    }

    Statement command() {
        if (take("sync")) return Statement(Command::sync);
        if (take("begin")) return Statement(Command::begin);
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

SqlResult execute_sql(Database& database, std::string_view sql, bool force_scan) {
    Statement command = [&] {
        try {
            if (sql.size() > 1024 * 1024) throw SqlError(0, "Statement exceeds 1 MiB");
            return Parser(sql).parse();
        } catch (...) {
            database.statement([] { throw; });
            throw;
        }
    }();
    if (command.command == Command::begin) { database.begin(); return {}; }
    if (command.command == Command::commit) { database.commit(); return {}; }
    if (command.command == Command::rollback) { database.rollback(); return {}; }
    if (command.command == Command::sync) { database.sync(); return {}; }
    SqlResult result;
    database.statement([&] {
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
            const auto schema = database.table(command.table);
            for (const auto& name : command.projection) {
                if (std::ranges::find(schema.columns, name, &Column::name) == schema.columns.end()) {
                    throw std::invalid_argument("Unknown column " + name);
                }
            }
            if (command.command == Command::explain) {
                result.plan = database.explain(command.table, command.where, force_scan);
                break;
            }
            result.columns = command.projection;
            if (result.columns.empty()) for (const auto& column : schema.columns) result.columns.push_back(column.name);
            result.rows = database.select(command.table, command.projection, command.where, force_scan);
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
        case Command::commit:
        case Command::rollback: throw std::logic_error("Unexpected transaction control statement");
        }
    });
    return result;
}
}  // namespace stratadb::relational
