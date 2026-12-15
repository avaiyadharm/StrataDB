#include "stratadb/relational/session.hpp"

#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <limits>
#include <type_traits>

namespace {
using namespace stratadb::relational;

void print_value(const Value& value) {
    std::visit([](const auto& item) {
        using T = std::decay_t<decltype(item)>;
        if constexpr (std::is_same_v<T, std::monostate>) std::cout << "NULL";
        else if constexpr (std::is_same_v<T, bool>) std::cout << (item ? "true" : "false");
        else if constexpr (std::is_same_v<T, std::string>) {
            for (char c : item) {
                if (c == '\\') std::cout << "\\\\";
                else if (c == '\t') std::cout << "\\t";
                else if (c == '\n') std::cout << "\\n";
                else if (c == '\r') std::cout << "\\r";
                else std::cout << c;
            }
        } else if constexpr (std::is_same_v<T, double>) {
            std::cout << std::setprecision(std::numeric_limits<double>::max_digits10) << item;
        } else std::cout << item;
    }, value);
}

void print(const SqlResult& result) {
    if (result.plan) {
        const auto access = result.plan->access;
        const char* label = access == Access::index_lookup ? "index_lookup"
                            : access == Access::index_range ? "index_range"
                            : access == Access::nested_loop_join ? "nested_loop_join"
                            : access == Access::hash_join ? "hash_join" : "sequential_scan";
        std::cout << label << '\t' << result.plan->table << '\t' << result.plan->index << '\n';
        return;
    }
    if (result.columns.empty()) {
        std::cout << "OK " << result.affected << '\n';
        return;
    }
    for (std::size_t i = 0; i < result.columns.size(); ++i) {
        if (i) std::cout << '\t';
        std::cout << result.columns[i];
    }
    std::cout << '\n';
    for (const auto& row : result.rows) {
        for (std::size_t i = 0; i < row.size(); ++i) {
            if (i) std::cout << '\t';
            print_value(row[i]);
        }
        std::cout << '\n';
    }
}

bool run(Database& db) {
    Session session(db);
    std::string statement;
    bool quoted = false;
    bool success = true;
    const auto execute = [&] {
        if (statement.find_first_not_of(" \t\n\r;") != std::string::npos) {
            try {
                print(session.execute(statement));
            } catch (const SqlError& error) {
                std::cerr << "SQL byte " << error.offset() << " " << error.what() << '\n';
                success = false;
            } catch (const std::exception& error) {
                std::cerr << error.what() << '\n';
                success = false;
            }
        }
        statement.clear();
    };
    char c;
    while (std::cin.get(c)) {
        if (statement.size() == 1024 * 1024) throw std::length_error("Statement exceeds 1 MiB");
        statement.push_back(c);
        if (c == '\'') quoted = !quoted;
        if (c == ';' && !quoted) execute();
    }
    if (!std::cin.eof()) throw std::runtime_error("Could not read SQL input");
    execute();
    if (session.state() != SessionTransaction::idle) {
        session.close();
        throw std::logic_error("Input ended with an open transaction");
    }
    session.close();
    db.sync();
    return success;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: stratadb_sql DATABASE < statements.sql\n";
        return EXIT_FAILURE;
    }
    try {
        Database db(argv[1]);
        return run(db) ? EXIT_SUCCESS : EXIT_FAILURE;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
