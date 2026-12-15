#include "stratadb/relational/sql.hpp"
#include "stratadb/storage/heap_file.hpp"
#include "stratadb/index/b_plus_tree.hpp"

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <limits>
#include <source_location>
#include <string_view>
#include <unistd.h>

namespace {
using namespace stratadb::relational;
namespace storage = stratadb::storage;

struct Fixture {
    Fixture() {
        auto pattern = (std::filesystem::temp_directory_path() / "stratadb-relational-XXXXXX").string();
        if (!::mkdtemp(pattern.data())) throw std::runtime_error("mkdtemp failed");
        directory = pattern;
    }
    ~Fixture() {
        std::error_code ignored;
        std::filesystem::remove_all(directory, ignored);
    }
    std::filesystem::path file() const { return directory / "data.sdb"; }
    std::filesystem::path directory;
};

void require(bool valid, std::source_location loc = std::source_location::current()) {
    if (!valid) throw std::runtime_error("Assertion failed at line " + std::to_string(loc.line()));
}

template<class Error, class Operation>
void rejects(Operation operation, std::source_location loc = std::source_location::current()) {
    try {
        operation();
    } catch (const Error&) {
        return;
    }
    require(false, loc);
}

void persistence() {
    Fixture fixture;
    RowId original{};
    RowId other{};
    {
        Database db(fixture.file(), 2);
        db.create_table("employee", {{"id", Type::bigint, 0, false, true}, {"name", Type::varchar, 3000}});
        db.create_table("guest", {{"id", Type::bigint, 0, false, true}, {"name", Type::varchar, 3000}});
        original = db.insert("employee", Row{std::int64_t{7}, std::string(400, 'a')});
        for (std::int64_t i = 8; i < 16; ++i) {
            db.insert("employee", Row{i, std::string(400, 'b')});
        }
        other = db.insert("guest", Row{std::int64_t{7}, std::string("same key")});
        require(!db.get({other.table, original.record}));
        require(original.table != other.table && original.record.page != other.record.page);
        require(db.update("employee", "name", std::string(2800, 'x'), Predicate{"id", Compare::equal, 7}) == 1);
        require(std::get<std::string>(db.get(original)->at(1)).size() == 2800);
        db.create_index("employee_id", "employee", "id");
        db.validate();
        db.sync();
    }
    {
        Database db(fixture.file(), 2);
        require(db.tables().size() == 2 && db.indexes("employee").size() == 2);
        require(std::get<std::string>(db.get(original)->at(1)).size() == 2800);
        require(db.get(other)->at(1) == Value{std::string("same key")});
        db.drop_index("employee_id");
        db.drop_table("employee");
        require(!db.get(original));
        const auto id = db.create_table("employee", {{"id", Type::bigint}});
        require(id > other.table && id != original.table);
        db.insert("employee", Row{std::int64_t{7}});
        require(!db.get(original));
        db.validate();
        db.sync();
    }
    Database reopened(fixture.file());
    require(reopened.indexes("employee").empty());
    require(reopened.select("guest").size() == 1);
    require(!reopened.get(original));
    require(reopened.select("employee") == std::vector<Row>{Row{std::int64_t{7}}});
}

void page_reuse() {
    Fixture fixture;
    RowId stale{};
    {
        Database db(fixture.file(), 1);
        db.create_table("old", {{"payload", Type::varchar, 100}});
        stale = db.insert("old", Row{std::string("old row")});
        db.drop_table("old");
        db.sync();
    }
    {
        Database db(fixture.file(), 1);
        const auto id = db.create_table("old", {{"payload", Type::varchar, 100}});
        const auto fresh = db.insert("old", Row{std::string("new row")});
        require(fresh.table == id && fresh.table != stale.table);
        require(fresh.record == stale.record);
        require(!db.get(stale));
        require(db.get(fresh) == Row{std::string("new row")});
        for (int i = 0; i < 50; ++i) {
            db.create_table("extra_" + std::to_string(i), {{"payload", Type::varchar, 100}});
        }
        db.sync();
    }
    Database db(fixture.file(), 1);
    require(db.tables().size() == 51);
    require(db.table("extra_49").columns[0].name == "payload");
}

void constraints() {
    Fixture fixture;
    Database db(fixture.file(), 3);
    db.create_table("t", {{"id", Type::integer, 0, true, true}, {"code", Type::varchar, 3, true, false, true},
                           {"score", Type::real}, {"active", Type::boolean}});
    db.insert("t", Row{1, std::monostate{}, 8.0, true});
    db.insert("t", Row{2, std::monostate{}, 9.0, false});
    db.insert("t", Row{3, std::string("xyz"), 8.5, true});
    rejects<std::invalid_argument>([&] { db.insert("t", Row{4, std::string("abcd"), 8.5, true}); });
    rejects<std::invalid_argument>([&] { db.insert("t", Row{4, std::string("xyz"), 8.5, true}); });
    rejects<std::invalid_argument>([&] { db.insert("t", Row{std::monostate{}, std::monostate{}, 8.5, true}); });
    rejects<std::invalid_argument>([&] { db.insert("t", Row{std::int64_t{2147483648}, std::monostate{}, 1.5, true}); });
    rejects<std::invalid_argument>([&] { db.insert("t", Row{4, std::monostate{},
                                                       std::numeric_limits<double>::infinity(), true}); });
    rejects<std::invalid_argument>([&] {
        db.insert("t", std::vector<Row>{{4, std::monostate{}, 8.5, true}, {3, std::monostate{}, 9.0, true}});
    });
    rejects<std::invalid_argument>([&] { db.update("t", "id", 4); });
    require(db.select("t").size() == 3);
    require(db.select("t", {}, Predicate{"id", Compare::equal, 4}).empty());
    require(db.update("t", "id", 4, Predicate{"id", Compare::equal, 2}) == 1);
    require(db.select("t", {}, Predicate{"id", Compare::equal, 2}).empty());
    require(db.erase("t", Predicate{"id", Compare::equal, 4}) == 1);
    db.validate();
}

void sql() {
    Fixture fixture;
    Database db(fixture.file());
    execute_sql(db, "CREATE TABLE Students (id INTEGER PRIMARY KEY, name VARCHAR(100), cgpa DOUBLE);");
    execute_sql(db, "INSERT INTO students VALUES (1, 'Alice', 8.5), (2, 'O''Brien', 9.1);");
    const auto select = execute_sql(db, "SELECT name, cgpa FROM students WHERE cgpa > 8.0;");
    require(select.columns == std::vector<std::string>({"name", "cgpa"}));
    require(select.rows == std::vector<Row>({{std::string("Alice"), 8.5}, {std::string("O'Brien"), 9.1}}));
    require(execute_sql(db, "EXPLAIN SELECT * FROM students WHERE id = 1;").plan->access == Access::index_lookup);
    require(execute_sql(db, "EXPLAIN SELECT * FROM students WHERE cgpa > 8.0;").plan->access == Access::sequential_scan);
    require(execute_sql(db, "UPDATE students SET cgpa = 9.0 WHERE id = 1;").affected == 1);
    const std::string_view query = "SELECT * FROM students WHERE id = 1;";
    require(execute_sql(db, query).rows == execute_sql(db, query, true).rows);
    require(execute_sql(db, query).rows.at(0).at(2) == Value{9.0});
    rejects<SqlError>([&] { execute_sql(db, "DELETE FROM students; SELECT * FROM students;"); });
    rejects<SqlError>([&] { execute_sql(db, "INSERT INTO students VALUES (7, 'bad, 10);"); });
    rejects<SqlError>([&] { execute_sql(db, "SELECT id FROM students WHERE id = 9223372036854775808;"); });
    rejects<std::invalid_argument>([&] { execute_sql(db, "EXPLAIN SELECT missing FROM students;"); });
    require(execute_sql(db, "SELECT * FROM students WHERE id = NULL;").rows.empty());
    require(execute_sql(db, "SELECT * FROM students;").rows.size() == 2);
    require(execute_sql(db, "INSERT INTO students (name,id) VALUES ('Carol', 3);").affected == 1);
    require(execute_sql(db, "UPDATE students SET cgpa = cgpa + 0.5 WHERE id <= 2;").affected == 2);
    require(execute_sql(db, "SELECT * FROM students WHERE id >= 2;").rows ==
            execute_sql(db, "SELECT * FROM students WHERE id >= 2;", true).rows);
    require(execute_sql(db, "EXPLAIN SELECT * FROM students WHERE id < 3;").plan->access == Access::index_range);
    require(execute_sql(db, "SELECT cgpa FROM students WHERE id = 3;").rows ==
            std::vector<Row>{Row{std::monostate{}}});
    require(execute_sql(db, "SHOW TABLES;").rows.size() == 1);
    require(execute_sql(db, "SHOW INDEXES FROM students;").rows.size() == 1);
    require(execute_sql(db, "DESCRIBE students;").rows.size() == 3);
    rejects<std::invalid_argument>([&] { execute_sql(db, "UPDATE students SET id = id + 2147483647;"); });
    require(execute_sql(db, "SELECT * FROM students;").rows.size() == 3);
    execute_sql(db, "CREATE TABLE edges (id BIGINT PRIMARY KEY);");
    execute_sql(db, "INSERT INTO edges VALUES (-9223372036854775808), (9223372036854775807);");
    require(execute_sql(db, "SELECT * FROM edges WHERE id > 9223372036854775807;").rows.empty());
    require(execute_sql(db, "SELECT * FROM edges WHERE id <= -9223372036854775808;").rows.size() == 1);
    rejects<std::invalid_argument>([&] {
        execute_sql(db, "UPDATE edges SET id = id + 1 WHERE id = 9223372036854775807;");
    });
    db.sync();
}

void corruption() {
    Fixture fixture;
    RowId row{};
    {
        Database db(fixture.file());
        db.create_table("people", {{"id", Type::bigint, 0, false, true}});
        row = db.insert("people", Row{std::int64_t{17}});
        db.sync();
    }
    {
        using namespace stratadb::buffer;
        auto pool = std::make_shared<BufferPool>(fixture.file(), 8, ReplacementPolicy::lru,
                                                 nullptr, storage::FileFormat::transactional);
        for (storage::PageId id = 1; id < pool->page_count(); ++id) {
            if (pool->page_type(id) != storage::PageType::index_anchor) continue;
            stratadb::index::BPlusTree tree(pool, id);
            pool->begin();
            require(tree.insert(19, row.record));
            pool->commit();
            break;
        }
    }
    rejects<storage::CorruptionError>([&] { Database corrupt(fixture.file()); });

    Fixture orphan;
    { Database db(orphan.file()); db.sync(); }
    {
        using namespace stratadb::buffer;
        auto pool = std::make_shared<BufferPool>(orphan.file(), 2, ReplacementPolicy::lru,
                                                 nullptr, storage::FileFormat::transactional);
        pool->begin();
        auto tree = stratadb::index::BPlusTree::create(pool);
        pool->commit();
    }
    rejects<storage::CorruptionError>([&] { Database corrupt(orphan.file()); });
}

void compatibility() {
    Fixture fixture;
    {
        storage::HeapFile old(fixture.file());
        old.insert(storage::Bytes{std::byte{21}});
        old.sync();
    }
    rejects<std::invalid_argument>([&] { Database db(fixture.file()); });
    require(storage::HeapFile(fixture.file()).scan().size() == 1);
    Fixture relational;
    { Database db(relational.file()); db.sync(); }
    rejects<std::invalid_argument>([&] { storage::HeapFile old(relational.file()); });
    const auto legacy = storage::Page::metadata(storage::FileFormat::storage).encode();
    const auto metadata = storage::Page::metadata(storage::FileFormat::relational).encode();
    require(legacy[40] == std::byte{1} && legacy[48] == std::byte{0});
    require(metadata[40] == std::byte{2} && metadata[48] == std::byte{1});
    auto page = storage::Page::create(3, storage::PageType::heap, 8);
    page.insert(storage::Bytes{std::byte{12}});
    page.replace(0, storage::Bytes{std::byte{13}});
    require(storage::Page::decode(page.encode(), 3).heap_owner() == 8);
}
}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 2) return EXIT_FAILURE;
        const std::string_view test = argv[1];
        if (test == "persistence") persistence();
        else if (test == "page_reuse") page_reuse();
        else if (test == "constraints") constraints();
        else if (test == "sql") sql();
        else if (test == "corruption") corruption();
        else if (test == "compatibility") compatibility();
        else return EXIT_FAILURE;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
