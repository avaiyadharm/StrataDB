#include "stratadb/raft/database_machine.hpp"
#include "stratadb/raft/file_storage.hpp"
#include "stratadb/raft/rpc.hpp"
#include "stratadb/relational/sql.hpp"
#include "stratadb/storage/disk_manager.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <exception>
#include <filesystem>
#include <iostream>
#include <memory>
#include <ratio>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <sys/wait.h>
#include <unistd.h>

namespace {
using namespace stratadb::raft;
using stratadb::relational::Row;
using stratadb::storage::DiskIo;
constexpr std::array<NodeId, 3> voters{1, 2, 3};

struct Fixture {
    Fixture() {
        auto name = (std::filesystem::temp_directory_path() / "stratadb-replication-XXXXXX").string();
        if (!::mkdtemp(name.data())) throw std::runtime_error("mkdtemp failed");
        dir = name;
    }
    ~Fixture() { std::error_code ignored; std::filesystem::remove_all(dir, ignored); }
    std::filesystem::path dir;
};

void require(bool valid, std::source_location loc = std::source_location::current()) {
    if (!valid) throw std::runtime_error("Assertion failed at line " + std::to_string(loc.line()));
}

struct Replica {
    Replica(const std::filesystem::path& root, NodeId id, Millis now)
        : store(root / (std::to_string(id) + ".raft")), machine(root / (std::to_string(id) + ".sdb")),
          node({id, voters}, store, now, now + 15) {
        require(machine.applied() <= node.log().size());
    }
    FileStorage store;
    DatabaseMachine machine;
    Node node;
};

class Cluster {
public:
    Cluster() { for (auto id : voters) start(id); }

    void start(NodeId id) { replicas_.at(id - 1) = std::make_unique<Replica>(directory_.dir, id, now_); }
    void stop(NodeId id) { replicas_.at(id - 1).reset(); }
    Replica& replica(NodeId id) { return *replicas_.at(id - 1); }

    NodeId leader() const {
        for (const auto id : voters) {
            const auto& replica = replicas_[id - 1];
            if (replica && replica->node.role() == Role::leader) return id;
        }
        throw std::runtime_error("Cluster has no leader");
    }

    void step() {
        now_ += 10;
        std::deque<Message> traffic;
        const auto enqueue = [&](std::vector<Message> messages) {
            for (auto& message : messages) traffic.push_back(std::move(message));
        };
        for (auto& replica : replicas_) if (replica) enqueue(replica->node.tick(now_));
        std::size_t delivered = 0;
        while (!traffic.empty()) {
            require(++delivered < 100);
            auto message = std::move(traffic.front());
            traffic.pop_front();
            auto& receiver = replicas_[message.to - 1];
            if (receiver) enqueue(receiver->node.receive(decode_rpc(encode_rpc(message)), now_));
        }
        for (auto& replica : replicas_) if (replica) {
            replica->node.apply([&](Index index, const Entry& entry) { replica->machine.apply(index, entry); });
        }
    }

    void run(int steps) { for (int i = 0; i < steps; ++i) step(); }

    Index propose(const Mutation& mutation) {
        auto& primary = replica(leader());
        const auto index = primary.node.propose(encode_mutation(mutation)).value();
        require(primary.machine.applied() < index);
        for (int i = 0; i < 100 && primary.machine.applied() < index; ++i) step();
        require(primary.machine.applied() >= index && primary.node.committed() >= index);
        return index;
    }
private:
    Fixture directory_;
    Millis now_ = 0;
    std::array<std::unique_ptr<Replica>, 3> replicas_;
};

void convergence() {
    Cluster cluster;
    cluster.run(55);
    cluster.propose({MutationKind::create_table, "items", 0, {}});
    cluster.propose({MutationKind::insert, "items", 10, "alpha"});
    cluster.propose({MutationKind::insert, "items", 20, "beta"});
    cluster.propose({MutationKind::insert, "items", 10, "duplicate"});
    const auto old = cluster.leader();
    cluster.stop(old);
    cluster.run(60);
    require(cluster.leader() != old);
    cluster.propose({MutationKind::update, "items", 10, "replaced"});
    cluster.propose({MutationKind::erase, "items", 20, {}});
    cluster.start(old);
    cluster.run(70);
    for (const auto id : voters) {
        auto& replica = cluster.replica(id);
        require(replica.machine.applied() == replica.node.committed());
        require(replica.machine.inspect_rows("items") == std::vector<Row>{{std::int64_t{10}, std::string("replaced")}});
        const auto indexes = replica.machine.inspect_indexes("items");
        require(indexes.size() == 1 && indexes[0].column == "id");
        replica.machine.validate();
    }
}

class CrashIo final : public DiskIo {
public:
    explicit CrashIo(std::string_view point) : point_(point) {}
    void transaction_event(std::string_view event) override { if (event == point_) ::_exit(89); }
private:
    std::string_view point_;
};

void recovery() {
    for (const auto point : {"before_wal_write", "before_wal_publish", "after_wal_publish",
                             "before_data_page", "after_data_sync", "after_commit"}) {
        Fixture fixture;
        const auto path = fixture.dir / "replica.sdb";
        const Entry create{1, EntryKind::command, encode_mutation({MutationKind::create_table, "items", 0, {}})};
        const Entry insert{1, EntryKind::command, encode_mutation({MutationKind::insert, "items", 42, "persist"})};
        {
            DatabaseMachine initial(path);
            require(initial.apply(1, create) == ApplyResult::applied);
        }
        const auto child = ::fork();
        if (child < 0) throw std::runtime_error("fork failed");
        if (child == 0) {
            try {
                DatabaseMachine machine(path, std::make_shared<CrashIo>(point));
                machine.apply(2, insert);
                if (std::string_view(point) == "after_commit") ::_exit(89);
            } catch (...) { ::_exit(91); }
            ::_exit(90);
        }
        int status = 0;
        pid_t result;
        do { result = ::waitpid(child, &status, 0); } while (result < 0 && errno == EINTR);
        require(result == child && WIFEXITED(status) && WEXITSTATUS(status) == 89);
        const bool published = std::string_view(point) != "before_wal_write" && std::string_view(point) != "before_wal_publish";
        DatabaseMachine reopened(path);
        require(reopened.applied() == (published ? 2u : 1u));
        require(reopened.inspect_rows("items").size() == (published ? 1u : 0u));
        require(reopened.apply(2, insert) == (published ? ApplyResult::already_applied : ApplyResult::applied));
        require(reopened.apply(2, insert) == ApplyResult::already_applied);
        require(reopened.inspect_rows("items") == std::vector<Row>{{std::int64_t{42}, std::string("persist")}});
        reopened.validate();
    }
}

void batch_recovery() {
    using stratadb::relational::compile_replicated_sql;
    const std::vector<Row> statements{
        compile_replicated_sql("CREATE TABLE ledger (id BIGINT PRIMARY KEY, balance BIGINT NOT NULL)"),
        compile_replicated_sql("INSERT INTO ledger VALUES (1, 90)"),
        compile_replicated_sql("INSERT INTO ledger VALUES (2, 110)"),
    };
    const Entry batch{1, EntryKind::command, encode_sql_batch("crash-client", 1, statements)};
    for (const auto point : {"before_wal_publish", "after_wal_publish", "before_data_page", "after_commit"}) {
        Fixture fixture;
        const auto path = fixture.dir / "replica.sdb";
        { DatabaseMachine initialize(path); }
        const auto child = ::fork();
        if (child < 0) throw std::runtime_error("fork failed");
        if (child == 0) {
            try {
                DatabaseMachine machine(path, std::make_shared<CrashIo>(point));
                machine.apply(1, batch);
                if (std::string_view(point) == "after_commit") ::_exit(89);
            } catch (...) { ::_exit(91); }
            ::_exit(90);
        }
        int status = 0;
        pid_t result;
        do { result = ::waitpid(child, &status, 0); } while (result < 0 && errno == EINTR);
        require(result == child && WIFEXITED(status) && WEXITSTATUS(status) == 89);
        DatabaseMachine reopened(path);
        const bool published = std::string_view(point) != "before_wal_publish";
        require(reopened.applied() == (published ? 1u : 0u));
        require(reopened.apply(1, batch) == (published ? ApplyResult::already_applied : ApplyResult::applied));
        require(reopened.apply(2, batch) == ApplyResult::applied);
        const auto rows = reopened.inspect_sql("SELECT * FROM ledger ORDER BY id").rows;
        require(rows == std::vector<Row>{{std::int64_t{1}, std::int64_t{90}}, {std::int64_t{2}, std::int64_t{110}}});
        require(reopened.applied() == 2);
        reopened.validate();
    }
}

void benchmark() {
    using Clock = std::chrono::steady_clock;
    constexpr int repetitions = 100;
    const auto timed = [&](std::string_view mode, const auto& insert) {
        std::array<double, repetitions> samples{};
        const auto started = Clock::now();
        for (int i = 0; i < repetitions; ++i) {
            const auto start = Clock::now();
            insert(i);
            samples[static_cast<std::size_t>(i)] = std::chrono::duration<double, std::micro>(Clock::now() - start).count();
        }
        const auto seconds = std::chrono::duration<double>(Clock::now() - started).count();
        std::ranges::sort(samples);
        std::cout << mode << ',' << repetitions << ',' << samples[49] << ',' << samples[94] << ','
                  << samples[98] << ',' << repetitions / seconds << '\n';
    };
    std::cout << "mode,writes,p50_us,p95_us,p99_us,writes_per_second\n";
    Fixture fixture;
    stratadb::relational::Database standalone(fixture.dir / "single.sdb");
    using stratadb::relational::Type;
    standalone.create_table("items", {{"id", Type::bigint, 0, false, true}, {"value", Type::varchar, 1024, false}});
    timed("standalone_durable", [&](int i) {
        standalone.insert("items", Row{static_cast<std::int64_t>(i), std::string("payload")});
    });

    Cluster cluster;
    cluster.run(55);
    cluster.propose({MutationKind::create_table, "items", 0, {}});
    timed("three_replicas_in_process", [&](int i) {
        cluster.propose({MutationKind::insert, "items", i, "payload"});
    });
    cluster.run(50);
    for (const auto id : voters) {
        require(cluster.replica(id).machine.inspect_rows("items").size() == repetitions);
        cluster.replica(id).machine.validate();
    }
}
}  // namespace

int main(int argc, char** argv) {
    try {
        const std::string_view test = argc == 2 ? argv[1] : "";
        if (test == "convergence") convergence();
        else if (test == "recovery") recovery();
        else if (test == "batch_recovery") batch_recovery();
        else if (test == "benchmark") benchmark();
        else return 1;
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
