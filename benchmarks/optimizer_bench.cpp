#include "stratadb/relational/session.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <vector>

using namespace stratadb::relational;

int main(int argc, char** argv) {
    if (argc != 2) return EXIT_FAILURE;
    try {
        Database database(argv[1]);
        Session session(database);
        session.execute("CREATE TABLE items (id INTEGER PRIMARY KEY, bucket INTEGER)");
        std::vector<Row> rows;
        for (int id = 0; id < 6000; ++id) rows.push_back({id, id % 4});
        database.insert("items", std::move(rows));
        session.execute("ANALYZE items");

        constexpr auto query = "SELECT id FROM items WHERE 1000 <= id AND id <= 1020 AND bucket = 1 ORDER BY id";
        const auto expected = session.execute(query, true).rows;
        if (expected.size() != 5) throw std::runtime_error("Incorrect scan result");
        std::cout << "mode,access,repetitions,rows,scanned,median_us\n";
        for (const bool force_scan : {false, true}) {
            const auto result = session.execute(std::string("EXPLAIN ANALYZE ") + query, force_scan);
            const auto& plan = result.plan.value();
            std::array<double, 101> durations{};
            for (auto& duration : durations) {
                const auto start = std::chrono::steady_clock::now();
                const auto actual = session.execute(query, force_scan);
                duration = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
                if (actual.rows != expected) throw std::runtime_error("Results disagree");
            }
            std::ranges::sort(durations);
            std::cout << (force_scan ? "forced_scan" : "cost_based") << ',' << access_name(plan.access)
                      << ',' << durations.size() << ',' << expected.size() << ',' << plan.actual.value().scanned
                      << ',' << durations[durations.size() / 2] << '\n';
        }
        const auto broad = session.execute("EXPLAIN ANALYZE SELECT COUNT(*) FROM items WHERE id >= 0").plan.value();
        if (broad.access != Access::sequential_scan || broad.actual.value().scanned != 6000) {
            throw std::runtime_error("Broad predicate did not use a table scan");
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
