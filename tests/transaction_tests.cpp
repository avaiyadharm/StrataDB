#include "stratadb/relational/sql.hpp"
#include "stratadb/storage/disk_manager.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <source_location>
#include <string_view>
#include <sys/wait.h>
#include <thread>
#include <utility>
#include <unistd.h>

namespace {
using namespace stratadb::relational;
using stratadb::storage::DiskIo;
using stratadb::storage::CorruptionError;

struct Fixture {
    Fixture() {
        auto name = (std::filesystem::temp_directory_path() / "stratadb-wal-XXXXXX").string();
        if (!::mkdtemp(name.data())) throw std::runtime_error("mkdtemp failed");
        directory = name;
    }
    ~Fixture() {
        std::error_code ignored;
        std::filesystem::remove_all(directory, ignored);
    }
    std::filesystem::path db() const { return directory / "test.sdb"; }
    std::filesystem::path wal() const { return directory / "test.sdb.wal"; }
    std::filesystem::path directory;
};

void require(bool valid, std::source_location loc = std::source_location::current()) {
    if (!valid) throw std::runtime_error("Assertion failed at line " + std::to_string(loc.line()));
}

template<class Error, class Body>
void rejects(Body body, std::source_location loc = std::source_location::current()) {
    try { body(); } catch (const Error&) { return; }
    require(false, loc);
}

class Faults : public DiskIo {
public:
    explicit Faults(std::string_view point = {}) : crash(point) {}

    void transaction_event(std::string_view event) override {
        if (event == crash) ::_exit(89);
        if (event == "before_wal_write" && fail_log) fail_write = true;
        if (event == "after_wal_write" && fail_log_sync) fail_sync = true;
        if (event == "before_data_page" && tear_data) remaining_writes = 1;
    }

    ssize_t read(int fd, std::span<std::byte> bytes, off_t offset) override {
        if (std::exchange(interrupt_read, false)) { errno = EINTR; return -1; }
        return DiskIo::read(fd, bytes.first(std::min(bytes.size(), limit)), offset);
    }

    ssize_t write(int fd, std::span<const std::byte> bytes, off_t offset) override {
        if (std::exchange(interrupt_write, false)) { errno = EINTR; return -1; }
        if (fail_write || remaining_writes == 0) { errno = ENOSPC; return -1; }
        if (remaining_writes > 0) --remaining_writes;
        return DiskIo::write(fd, bytes.first(std::min(bytes.size(), limit)), offset);
    }

    int sync(int fd) override {
        if (fail_sync) { errno = EIO; return -1; }
        return DiskIo::sync(fd);
    }

    std::string_view crash;
    std::size_t limit = 4096;
    int remaining_writes = -1;
    bool interrupt_read = false;
    bool interrupt_write = false;
    bool fail_log = false;
    bool fail_log_sync = false;
    bool fail_write = false;
    bool fail_sync = false;
    bool tear_data = false;
};

void seed(const Fixture& fixture) {
    Database db(fixture.db(), 2);
    execute_sql(db, "CREATE TABLE accounts (id INTEGER PRIMARY KEY, balance BIGINT NOT NULL)");
    execute_sql(db, "INSERT INTO accounts VALUES (1,1000),(2,2000)");
}

void balances(Database& db, std::int64_t first, std::int64_t second) {
    require(execute_sql(db, "SELECT balance FROM accounts WHERE id = 1").rows == std::vector<Row>{Row{first}});
    require(execute_sql(db, "SELECT balance FROM accounts WHERE id = 2").rows == std::vector<Row>{Row{second}});
}

void transfer(Database& db) {
    execute_sql(db, "BEGIN");
    require(execute_sql(db, "UPDATE accounts SET balance=balance-100 WHERE id = 1").affected == 1);
    require(execute_sql(db, "UPDATE accounts SET balance = balance + 100 WHERE id = 2").affected == 1);
}

template<class Body>
void crash_child(Body body) {
    const auto child = ::fork();
    if (child == 0) {
        try { body(); }
        catch (const std::exception& error) { std::cerr << error.what() << '\n'; }
        ::_exit(90);
    }
    require(child > 0);
    int status = 0;
    pid_t result;
    do result = ::waitpid(child, &status, 0); while (result < 0 && errno == EINTR);
    require(result == child && WIFEXITED(status) && WEXITSTATUS(status) == 89);
}

void sql_transactions() {
    Fixture fixture;
    seed(fixture);
    {
        Database db(fixture.db(), 1);
        transfer(db);
        balances(db, 900, 2100);
        bool busy = false;
        std::thread visitor([&] {
            try { execute_sql(db, "SELECT * FROM accounts"); }
            catch (const std::logic_error&) { busy = true; }
        });
        visitor.join();
        require(busy);
        execute_sql(db, "ROLLBACK");
        balances(db, 1000, 2000);
        transfer(db);
        rejects<std::invalid_argument>([&] { execute_sql(db, "INSERT INTO accounts VALUES (1,1)"); });
        balances(db, 1000, 2000);
        transfer(db);
        rejects<SqlError>([&] { execute_sql(db, "SELECT ;"); });
        balances(db, 1000, 2000);
        transfer(db);
        execute_sql(db, "COMMIT");
    }
    {
        Database db(fixture.db());
        balances(db, 900, 2100);
        db.validate();
        transfer(db);
    }
    Database reopened(fixture.db());
    balances(reopened, 900, 2100);
    std::thread abandoned([&] { reopened.begin(); });
    abandoned.join();
    bool kept_ownership = false;
    std::thread replacement([&] {
        try { reopened.commit(); }
        catch (const std::logic_error&) { kept_ownership = true; }
    });
    replacement.join();
    require(kept_ownership);
    require(!std::filesystem::exists(fixture.wal()));
}

void crash_recovery() {
    for (const std::string_view point : {"before_wal_write", "after_wal_write", "before_wal_publish",
                                        "after_wal_publish", "before_data_page", "after_data_page",
                                        "after_data_sync"}) {
        Fixture fixture;
        seed(fixture);
        crash_child([&] {
            Database db(fixture.db(), 2, std::make_shared<Faults>(point));
            transfer(db);
            execute_sql(db, "COMMIT");
        });
        const auto committed = point == "after_wal_publish" || point == "before_data_page" ||
                               point == "after_data_page" || point == "after_data_sync";
        require(std::filesystem::exists(fixture.wal()) == committed);
        if (point == "after_wal_publish") {
            crash_child([&] {
                Database recover(fixture.db(), 2, std::make_shared<Faults>("after_data_page"));
            });
            require(std::filesystem::exists(fixture.wal()));
        }
        for (int attempt = 0; attempt < 2; ++attempt) {
            Database recovered(fixture.db(), 1);
            balances(recovered, committed ? 900 : 1000, committed ? 2100 : 2000);
            recovered.validate();
            require(!std::filesystem::exists(fixture.wal()));
        }
    }
}

void structural_recovery() {
    Fixture fixture;
    seed(fixture);
    {
        Database db(fixture.db(), 2);
        execute_sql(db, "BEGIN");
        execute_sql(db, "CREATE TABLE old (id INTEGER PRIMARY KEY)");
        execute_sql(db, "INSERT INTO old VALUES (1),(2)");
        execute_sql(db, "CREATE TABLE messages (id INTEGER PRIMARY KEY, payload VARCHAR(3500))");
        for (int i = 0; i < 5; ++i) db.insert("messages", Row{i, std::string(700, 'a')});
        execute_sql(db, "COMMIT");
    }
    for (const auto point : {"before_wal_publish", "after_data_page"}) {
        crash_child([&] {
            Database db(fixture.db(), 2, std::make_shared<Faults>(point));
            transfer(db);
            execute_sql(db, "DROP TABLE old");
            execute_sql(db, "CREATE TABLE new_table (id INTEGER PRIMARY KEY)");
            for (int i = 0; i < 160; ++i) db.insert("new_table", Row{i});
            require(execute_sql(db, "DELETE FROM new_table WHERE id >= 18").affected == 142);
            require(db.update("messages", "payload", std::string(3200, 'b'),
                              Predicate{"id", Compare::equal, 0}) == 1);
            execute_sql(db, "COMMIT");
        });
        Database db(fixture.db(), 2);
        const bool committed = std::string_view(point) == "after_data_page";
        balances(db, committed ? 900 : 1000, committed ? 2100 : 2000);
        db.validate();
        const auto row = execute_sql(db, "SELECT payload FROM messages WHERE id = 0").rows;
        require(std::get<std::string>(row.at(0).at(0)).size() == (committed ? 3200 : 700));
        if (committed) {
            require(db.select("new_table").size() == 18);
            rejects<std::invalid_argument>([&] { db.table("old"); });
        } else {
            require(db.select("old").size() == 2);
            rejects<std::invalid_argument>([&] { db.table("new_table"); });
        }
    }
}

void failures() {
    for (int mode = 0; mode < 3; ++mode) {
        Fixture fixture;
        seed(fixture);
        {
            auto io = std::make_shared<Faults>();
            io->limit = 137;
            io->interrupt_read = true;
            Database db(fixture.db(), 2, io);
            transfer(db);
            io->interrupt_write = true;
            io->fail_log = mode == 0;
            io->fail_log_sync = mode == 1;
            io->tear_data = mode == 2;
            rejects<std::system_error>([&] { execute_sql(db, "COMMIT"); });
            rejects<std::logic_error>([&] { db.select("accounts"); });
        }
        Database recovered(fixture.db());
        balances(recovered, mode == 2 ? 900 : 1000, mode == 2 ? 2100 : 2000);
        recovered.validate();
    }
    Fixture fixture;
    seed(fixture);
    crash_child([&] {
        Database db(fixture.db(), 2, std::make_shared<Faults>("after_wal_publish"));
        transfer(db);
        execute_sql(db, "COMMIT");
    });
    Fixture other;
    seed(other);
    std::filesystem::copy_file(fixture.wal(), other.wal());
    rejects<CorruptionError>([&] { Database foreign(other.db()); });
    require(std::filesystem::exists(other.wal()));
    {
        std::fstream wal(fixture.wal(), std::ios::binary | std::ios::in | std::ios::out);
        wal.seekg(100);
        char original{};
        wal.get(original);
        wal.seekp(100);
        wal.put(static_cast<char>(static_cast<unsigned char>(original) ^ 1u));
        require(wal.good());
    }
    rejects<CorruptionError>([&] { Database bad_checksum(fixture.db()); });
    std::filesystem::resize_file(fixture.wal(), std::filesystem::file_size(fixture.wal()) - 7);
    rejects<CorruptionError>([&] { Database damaged(fixture.db()); });
    require(std::filesystem::exists(fixture.wal()));
}

void compatibility() {
    Fixture fixture;
    { stratadb::storage::DiskManager legacy(fixture.db(), {}, stratadb::storage::FileFormat::relational); }
    rejects<std::invalid_argument>([&] { Database rejected(fixture.db()); });
    stratadb::storage::DiskManager legacy(fixture.db(), {}, stratadb::storage::FileFormat::relational);
    require(legacy.page_count() == 1);
}

}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 2) return EXIT_FAILURE;
        const std::string_view test = argv[1];
        if (test == "sql") sql_transactions();
        else if (test == "recovery") crash_recovery();
        else if (test == "structural") structural_recovery();
        else if (test == "failures") failures();
        else if (test == "compatibility") compatibility();
        else return EXIT_FAILURE;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
