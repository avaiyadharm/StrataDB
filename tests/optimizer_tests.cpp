#include "stratadb/relational/session.hpp"

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <random>
#include <source_location>
#include <unistd.h>

namespace {
using namespace stratadb::relational;

struct Fixture {
    Fixture() {
        auto name = (std::filesystem::temp_directory_path() / "stratadb-optimizer-XXXXXX").string();
        if (!::mkdtemp(name.data())) throw std::runtime_error("mkdtemp failed");
        dir = name;
    }
    ~Fixture() {
        std::error_code ignored;
        std::filesystem::remove_all(dir, ignored);
    }
    std::filesystem::path dir;
};
void require(bool valid, std::source_location loc = std::source_location::current()) {
    if (!valid) throw std::runtime_error("Assertion failed at line " + std::to_string(loc.line()));
}

void seed(Session& session) {
    session.execute("CREATE TABLE items (id INTEGER PRIMARY KEY, cost BIGINT, class INTEGER)");
    session.begin();
    for (int i = 0; i < 400; ++i) {
        session.execute("INSERT INTO items VALUES (?, ?, ?)", false,
                        Row{i, std::int64_t{i * 2}, i % 3});
    }
    session.commit();
}

void optimizer() {
    Fixture fixture;
    const auto file = fixture.dir / "test.sdb";
    {
        Database db(file);
        Session session(db);
        seed(session);
        session.execute("ANALYZE");
        const auto stats = session.execute("SHOW STATISTICS FROM items");
        require(stats.rows.size() == 3);
        require(stats.rows[0][1] == Value{std::int64_t{400}});
    }
    Database db(file);
    Session session(db);
    const auto broad = session.execute("EXPLAIN SELECT id FROM items WHERE id >= 0").plan.value();
    require(broad.estimated_table_rows == 400.0 && broad.access == Access::sequential_scan);
    const auto narrow = session.execute(
        "EXPLAIN ANALYZE SELECT id FROM items WHERE id >= 100 AND id < 108 AND class = 1 ORDER BY id").plan.value();
    require(narrow.access == Access::index_range && narrow.range->low == 100 && narrow.range->high == 107);
    require(narrow.actual->scanned == 8 && narrow.actual->matched == 3 && narrow.actual->emitted == 3);
    const std::string_view sql = "SELECT id FROM items WHERE id >= 100 AND id < 108 AND class = 1 ORDER BY id";
    require(session.execute(sql).rows == session.execute(sql, true).rows);
    std::mt19937 random(1729);
    for (int i = 0; i < 80; ++i) {
        const Row parameters{static_cast<int>(random() % 600) - 100,
                             static_cast<int>(random() % 600) - 100,
                             static_cast<int>(random() % 3)};
        const std::string_view query =
            "SELECT id FROM items WHERE ? <= id AND id < ? AND class = ? ORDER BY id";
        require(session.execute(query, false, parameters).rows == session.execute(query, true, parameters).rows);
    }
    require(session.execute("SELECT id FROM items WHERE id > 9223372036854775807").rows.empty());
    require(session.execute("SELECT id FROM items WHERE id < -9223372036854775808").rows.empty());
    require(session.execute("SELECT id FROM items WHERE 102 > id AND 100 <= id ORDER BY id").rows ==
            std::vector<Row>{Row{100}, Row{101}});
    session.begin();
    session.execute("UPDATE items SET cost=777, class=cost / 4 WHERE id BETWEEN 100 AND 100");
    require(session.execute("SHOW STATISTICS FROM items").rows.empty());
    require(session.execute("SELECT cost, class FROM items WHERE id=100").rows ==
            std::vector<Row>{Row{std::int64_t{777}, 50}});
    session.rollback();
    require(session.execute("SHOW STATISTICS FROM items").rows.size() == 3);
    session.execute("DELETE FROM items WHERE id >= 100 AND (class=1 OR class=0)");
    require(session.execute("SHOW STATISTICS FROM items").rows.empty());
    db.validate();
}

void relational() {
    Fixture fixture;
    Database db(fixture.dir / "test.sdb");
    Session session(db);
    session.execute("CREATE TABLE sales (id INTEGER PRIMARY KEY, region INTEGER, units INTEGER)");
    session.execute("CREATE TABLE regions (id INTEGER PRIMARY KEY, country INTEGER)");
    session.execute("CREATE TABLE countries (id INTEGER PRIMARY KEY, name VARCHAR(30))");
    session.execute("INSERT INTO sales VALUES (1,1,3),(2,1,5),(3,2,2),(4,3,100)");
    session.execute("INSERT INTO regions VALUES (1,1),(2,2)");
    session.execute("INSERT INTO countries VALUES (1,'West'),(2,'East')");
    const std::string_view sql =
        "SELECT c.name, SUM(s.units) * 2 + COUNT(*) AS total "
        "FROM sales AS s JOIN regions AS r ON s.region=r.id "
        "JOIN countries AS c ON c.id=r.country GROUP BY c.name "
        "HAVING SUM(s.units) + COUNT(*) > ? ORDER BY total DESC";
    const auto fast = session.execute(sql, false, Row{5});
    const auto scan = session.execute(sql, true, Row{5});
    require(fast.rows == scan.rows && fast.rows == std::vector<Row>{Row{std::string("West"), std::int64_t{18}}});
    const auto absent = session.execute(
        "SELECT s.id FROM sales AS s LEFT JOIN regions AS r ON s.region=r.id "
        "LEFT JOIN countries AS c ON c.id=r.country WHERE c.id IS NULL");
    require(absent.rows == std::vector<Row>{Row{4}});
    require(session.execute("SELECT SUM(NULL) + 1 AS n FROM sales").rows == std::vector<Row>{Row{Value{}}});
    require(session.execute("SELECT COUNT(*) AS n FROM sales HAVING MIN(NULL) > 1").rows.empty());
    session.execute("BEGIN READ ONLY");
    require(session.execute("EXPLAIN ANALYZE SELECT COUNT(*) FROM sales").plan->actual->emitted == 1);
    session.commit();

    session.execute("CREATE TABLE payloads (id INTEGER, body VARCHAR(1024))");
    std::vector<Row> payloads;
    for (int i = 0; i < 250; ++i) payloads.push_back({i, std::string(1024, 'x')});
    db.insert("payloads", std::move(payloads));
    const std::string_view buffered =
        "SELECT p.id, q.id, p.body FROM payloads AS p JOIN payloads AS q ON p.id >= 0 ORDER BY p.id, q.id";
    try {
        session.stream(buffered, [](const auto&) {}, [](const auto&) { return true; });
        throw std::runtime_error("Buffered query exceeded the shared budget");
    } catch (const std::length_error& error) {
        require(std::string_view(error.what()).find("shared memory budget") != std::string_view::npos);
    }
    require(session.execute("SELECT COUNT(*) AS n FROM payloads").rows == std::vector<Row>{Row{std::int64_t{250}}});
}

}  // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2) return 1;
        if (std::string_view(argv[1]) == "optimizer") optimizer();
        else if (std::string_view(argv[1]) == "relational") relational();
        else return 1;
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
