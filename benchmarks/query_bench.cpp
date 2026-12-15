#include "stratadb/relational/session.hpp"

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string_view>
#include <sys/resource.h>

namespace {
using namespace stratadb::relational;
using Clock = std::chrono::steady_clock;

constexpr int row_count = 12000;

void seed(Database& database, Session& session) {
    session.execute("CREATE TABLE items (id INTEGER, payload VARCHAR(1024))");
    std::vector<Row> rows;
    rows.reserve(row_count);
    for (int i = 0; i < row_count; ++i) rows.push_back({i, std::string(1024, 'p')});
    database.insert("items", std::move(rows));
    session.execute("CREATE TABLE labels (id INTEGER)");
    std::vector<Row> labels;
    for (int i = 0; i < 250; ++i) labels.push_back({i});
    database.insert("labels", std::move(labels));
}
}  // namespace

int main(int argc, char** argv) {
    if (argc != 3) return EXIT_FAILURE;
    try {
        Database database(argv[1]);
        Session session(database);
        const std::string_view mode = argv[2];
        if (mode == "seed") {
            seed(database, session);
            return EXIT_SUCCESS;
        }
        const bool join = mode == "hash_join" || mode == "nested_join";
        if (!join && mode != "collect" && mode != "stream" && mode != "prefix") return EXIT_FAILURE;
        std::size_t seen = 0;
        std::size_t bytes = 0;
        const auto read = [&](const Row& row) {
            ++seen;
            bytes += std::get<std::string>(row[1]).size();
            return mode != "prefix" || seen < 10;
        };
        const auto start = Clock::now();
        if (join) {
            const auto result = session.execute(
                "SELECT COUNT(*) AS n FROM items AS i JOIN labels AS l ON i.id = l.id",
                mode == "nested_join");
            seen = static_cast<std::size_t>(std::get<std::int64_t>(result.rows.at(0).at(0)));
            if (seen != 250) throw std::runtime_error("Incorrect join count");
        } else if (mode == "collect") {
            const auto result = session.execute("SELECT * FROM items");
            for (const auto& row : result.rows) read(row);
        } else {
            session.stream("SELECT * FROM items", [](const auto&) {}, read);
        }
        const auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        if (!join && (seen != (mode == "prefix" ? 10 : row_count) || bytes != seen * 1024)) {
            throw std::runtime_error("Incorrect scan results");
        }
        struct rusage usage {};
        if (::getrusage(RUSAGE_SELF, &usage) != 0) throw std::runtime_error("getrusage failed");
        const auto peak = static_cast<std::uint64_t>(usage.ru_maxrss);
#ifdef __APPLE__
        const auto peak_bytes = peak;
#else
        const auto peak_bytes = peak * 1024;
#endif
        std::cout << mode << ',' << seen << ',' << elapsed << ',' << peak_bytes << '\n';
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
