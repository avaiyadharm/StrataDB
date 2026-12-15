#include "stratadb/relational/session.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <iostream>
#include <source_location>
#include <thread>
#include <unistd.h>

namespace {
using namespace std::chrono_literals;
using namespace stratadb::relational;

struct Fixture {
    Fixture() {
        auto name = (std::filesystem::temp_directory_path() / "stratadb-session-XXXXXX").string();
        if (!::mkdtemp(name.data())) throw std::runtime_error("mkdtemp failed");
        directory = name;
    }
    ~Fixture() {
        std::error_code ignored;
        std::filesystem::remove_all(directory, ignored);
    }
    std::filesystem::path directory;
};

void require(bool valid, std::source_location loc = std::source_location::current()) {
    if (!valid) throw std::runtime_error("Assertion failed at line " + std::to_string(loc.line()));
}

template<class Error, class Operation>
void rejects(Operation operation) {
    try { operation(); } catch (const Error&) { return; }
    throw std::runtime_error("Expected rejection");
}

void seed(Session& session) {
    session.execute("CREATE TABLE employees (id INTEGER PRIMARY KEY, name VARCHAR(30), salary BIGINT)");
    session.execute("INSERT INTO employees VALUES (1, 'Alice', 75000), (2, 'Bob', 85000), "
                    "(3, 'Charlie', 90000), (4, 'Dana', NULL)");
}

void wait_for_queue(Database& database, std::size_t size) {
    const auto end = std::chrono::steady_clock::now() + 2s;
    while (database.waiting_sessions() < size && std::chrono::steady_clock::now() < end) {
        std::this_thread::yield();
    }
    require(database.waiting_sessions() == size);
}

void ownership() {
    Fixture fixture;
    Database database(fixture.directory / "test.sdb");
    Session observer(database, 30ms);
    seed(observer);
    {
        Session writer(database);
        require(writer.id() != observer.id());
        writer.begin();
        const auto id = writer.transaction_id();
        require(id.has_value());
        auto update = std::async(std::launch::async, [&] {
            return writer.execute("UPDATE employees SET salary = 1 WHERE id = 1").affected;
        });
        require(update.get() == 1 && writer.transaction_id() == id);
        rejects<std::logic_error>([&] { observer.commit(); });
        rejects<std::runtime_error>([&] { observer.execute("SELECT salary FROM employees WHERE id = 1"); });
        require(writer.execute("SELECT salary FROM employees WHERE id = 1").rows ==
                std::vector<Row>{Row{std::int64_t{1}}});
    }
    require(observer.execute("SELECT salary FROM employees WHERE id = 1").rows ==
            std::vector<Row>{Row{std::int64_t{75000}}});
    observer.begin();
    auto transaction = observer.transaction_id();
    observer.execute("UPDATE employees SET salary = 82000 WHERE id = 1");
    std::async(std::launch::async, [&] { observer.commit(); }).get();
    require(transaction.has_value() && !observer.transaction_id());
    Session reader(database);
    reader.execute("BEGIN READ ONLY");
    rejects<std::logic_error>([&] { reader.execute("DELETE FROM employees"); });
    require(reader.state() == SessionTransaction::idle);
    require(reader.execute("SELECT salary FROM employees WHERE id = 1").rows ==
            std::vector<Row>{Row{std::int64_t{82000}}});
}

void admission() {
    Fixture fixture;
    Database database(fixture.directory / "test.sdb");
    Session reader(database);
    seed(reader);
    reader.begin(true);
    Session second(database), writer(database), cancelled(database), late(database);
    second.begin(true);
    auto update = std::async(std::launch::async, [&] {
        writer.begin();
        writer.execute("UPDATE employees SET salary = 999 WHERE id = 1");
        writer.commit();
    });
    wait_for_queue(database, 1);
    auto blocked = std::async(std::launch::async, [&] {
        rejects<std::runtime_error>([&] { cancelled.execute("SELECT * FROM employees"); });
    });
    wait_for_queue(database, 2);
    auto read = std::async(std::launch::async, [&] {
        return late.execute("SELECT salary FROM employees WHERE id = 1").rows;
    });
    wait_for_queue(database, 3);
    cancelled.cancel();
    blocked.get();
    require(cancelled.state() == SessionTransaction::closed);
    require(reader.execute("SELECT salary FROM employees WHERE id = 1").rows ==
            std::vector<Row>{Row{std::int64_t{75000}}});
    rejects<std::logic_error>([&] { database.insert("employees", Row{5, std::string("Eve"), 100}); });
    reader.close();
    second.commit();
    update.get();
    require(read.get() == std::vector<Row>{Row{std::int64_t{999}}});
    require(database.waiting_sessions() == 0);
}

void expressions() {
    Fixture fixture;
    Database database(fixture.directory / "test.sdb");
    Session session(database);
    seed(session);
    const auto annual = session.execute(
        "SELECT e.name, (salary * 12) AS annual_salary FROM employees AS e "
        "WHERE NOT (salary < 80000 OR salary IS NULL) ORDER BY annual_salary DESC LIMIT 1 OFFSET 1");
    require(annual.columns == std::vector<std::string>({"name", "annual_salary"}));
    require(annual.rows == std::vector<Row>{Row{std::string("Bob"), std::int64_t{1020000}}});
    const auto truth = session.execute(
        "SELECT TRUE AND NULL, FALSE AND NULL, TRUE OR NULL, FALSE OR NULL, NOT NULL, "
        "NULL = NULL, NULL IS NULL, 1 IS NOT NULL FROM employees LIMIT 1");
    require(truth.rows == std::vector<Row>{Row{{}, false, true, {}, {}, {}, true, true}});
    require(session.execute("SELECT id FROM employees WHERE id BETWEEN 2 AND 3 ORDER BY id").rows ==
            std::vector<Row>{Row{2}, Row{3}});
    require(session.execute("SELECT id FROM employees ORDER BY salary LIMIT 1").rows ==
            std::vector<Row>{Row{4}});
    const auto numeric = session.execute(
        "SELECT 2 + 3 * 4, (2 + 3) * 4, 7 / 2, 7 / 2.0, 9007199254740993 > 9007199254740992.0 "
        "FROM employees LIMIT 1");
    require(numeric.rows == std::vector<Row>{Row{std::int64_t{14}, std::int64_t{20},
                                                std::int64_t{3}, 3.5, true}});
    const auto query = "SELECT name FROM employees WHERE id >= 2 ORDER BY id";
    require(session.execute(query).rows == session.execute(query, true).rows);
    require(session.execute(std::string("EXPLAIN ") + query).plan->access == Access::index_range);
    rejects<std::invalid_argument>([&] { session.execute("SELECT 9223372036854775807 + 1 FROM employees"); });
    rejects<std::invalid_argument>([&] { session.execute("SELECT -9223372036854775808 / -1 FROM employees"); });
    rejects<std::invalid_argument>([&] { session.execute("SELECT 7 / 0 FROM employees"); });
    rejects<std::invalid_argument>([&] { session.execute("SELECT * FROM employees WHERE salary"); });
    rejects<std::invalid_argument>([&] { session.execute("SELECT bad.id FROM employees"); });
    rejects<SqlError>([&] { session.execute("SELECT 1 + ( FROM employees"); });
    std::string too_large = "SELECT NULL";
    for (int i = 0; i < 400; ++i) too_large += " IS NULL";
    rejects<SqlError>([&] { session.execute(too_large + " FROM employees"); });
}

void relational_operators() {
    Fixture fixture;
    Database database(fixture.directory / "test.sdb");
    Session session(database);
    seed(session);
    session.execute("CREATE TABLE assignments (employee INTEGER, division INTEGER)");
    session.execute("CREATE TABLE divisions (id INTEGER PRIMARY KEY, name VARCHAR(30))");
    session.execute("INSERT INTO assignments VALUES (1,1),(2,1),(3,2),(4,9)");
    session.execute("INSERT INTO divisions VALUES (1,'Engineering'),(2,'Research'),(3,'Legal')");
    const auto query = "SELECT d.name AS department, COUNT(*) AS employees, AVG(e.salary) AS avg_salary "
                       "FROM employees AS e INNER JOIN assignments AS d ON e.id = d.employee ";
    rejects<std::invalid_argument>([&] { session.execute(query); });
    const auto result = session.execute(
        "SELECT d.name AS department, COUNT(*) AS employees, AVG(a.division) AS average "
        "FROM assignments AS a INNER JOIN divisions AS d ON a.division = d.id "
        "GROUP BY d.name ORDER BY department");
    require(result.rows == std::vector<Row>{
        Row{std::string("Engineering"), std::int64_t{2}, 1.0},
        Row{std::string("Research"), std::int64_t{1}, 2.0}});
    const auto outer = session.execute(
        "SELECT d.name AS department, COUNT(a.employee) AS employees, COUNT(*) AS rows "
        "FROM divisions AS d LEFT JOIN assignments AS a ON a.division = d.id "
        "GROUP BY d.name ORDER BY department");
    require(outer.rows == std::vector<Row>{
        Row{std::string("Engineering"), std::int64_t{2}, std::int64_t{2}},
        Row{std::string("Legal"), std::int64_t{0}, std::int64_t{1}},
        Row{std::string("Research"), std::int64_t{1}, std::int64_t{1}}});
    require(session.execute("SELECT DISTINCT division FROM assignments ORDER BY division LIMIT 2 OFFSET 1").rows ==
            std::vector<Row>{Row{2}, Row{9}});
    require(session.execute("SELECT COUNT(salary), SUM(salary), MIN(salary), MAX(salary) FROM employees").rows ==
            std::vector<Row>{Row{std::int64_t{3}, std::int64_t{250000}, std::int64_t{75000}, std::int64_t{90000}}});
    require(session.execute("SELECT COUNT(*), AVG(salary) FROM employees WHERE id = 0").rows ==
            std::vector<Row>{Row{std::int64_t{0}, std::monostate{}}});
    constexpr std::string_view join =
        "SELECT a.employee FROM assignments AS a JOIN divisions AS d ON a.division=d.id";
    require(session.execute("EXPLAIN " + std::string(join)).plan->access == Access::hash_join);
    require(session.execute("EXPLAIN " + std::string(join), true).plan->access == Access::nested_loop_join);
    require(session.execute(join).rows == session.execute(join, true).rows);
    rejects<std::invalid_argument>([&] {
        session.execute("SELECT id FROM employees AS e INNER JOIN divisions AS d ON e.id = d.id");
    });
    rejects<std::invalid_argument>([&] { session.execute("SELECT name, COUNT(*) FROM employees"); });
}

void streaming() {
    Fixture fixture;
    Database database(fixture.directory / "test.sdb");
    Session first(database), second(database);
    seed(first);
    std::promise<void> first_row, release;
    auto gate = release.get_future();
    auto entered = first_row.get_future();
    auto operation = std::async(std::launch::async, [&] {
        std::size_t count = 0;
        first.stream("SELECT id FROM employees", [](const auto& cols) {
            require(cols == std::vector<std::string>{"id"});
        }, [&](Row row) {
            ++count;
            require(row == Row{1});
            first_row.set_value();
            gate.wait();
            return false;
        });
        return count;
    });
    entered.wait();
    auto concurrent = std::async(std::launch::async, [&] {
        return second.execute("SELECT id FROM employees WHERE id = 4").rows;
    });
    const auto overlapped = concurrent.wait_for(2s) == std::future_status::ready;
    release.set_value();
    require(operation.get() == 1 && overlapped);
    require(concurrent.get() == std::vector<Row>{Row{4}});
    require(second.execute("UPDATE employees SET salary = 7 WHERE id = 1").affected == 1);
    std::size_t rows = 0;
    second.stream("SELECT 1 / (3-id) FROM employees LIMIT 2", [](const auto&) {},
                  [&](Row) { ++rows; return true; });
    require(rows == 2);
}
}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 2) return EXIT_FAILURE;
        const std::string_view name(argv[1]);
        if (name == "ownership") ownership();
        else if (name == "admission") admission();
        else if (name == "expressions") expressions();
        else if (name == "operators") relational_operators();
        else if (name == "streaming") streaming();
        else return EXIT_FAILURE;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return EXIT_FAILURE;
    }
}
