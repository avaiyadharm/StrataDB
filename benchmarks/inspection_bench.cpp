#include "stratadb/relational/session.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <stdexcept>

int main(int argc, char** argv) {
    if (argc != 2) return 1;
    using namespace stratadb::relational;
    Database db(argv[1]);
    Session session(db);
    session.execute("CREATE TABLE items (id INTEGER PRIMARY KEY, amount INTEGER)");
    session.execute("INSERT INTO items VALUES (1, 200)");
    using Clock = std::chrono::steady_clock;
    auto sample = [](const char* name, auto operation) {
        std::array<double, 501> times{};
        operation();
        for (auto& elapsed : times) {
            const auto start = Clock::now();
            operation();
            elapsed = std::chrono::duration<double, std::micro>(Clock::now() - start).count();
        }
        std::ranges::sort(times);
        std::cout << name << ",501," << times[250] << ',' << times[475] << '\n';
    };
    std::cout << "operation,samples,median_us,p95_us\n";
    sample("native_frames", [&] {
        if (db.inspect("frames", "", 0, 32).rows.empty()) throw std::runtime_error("Missing frames");
    });
    sample("native_lookup", [&] {
        if (session.execute("SELECT amount FROM items WHERE id = 1").rows.size() != 1)
            throw std::runtime_error("Missing row");
    });
}
