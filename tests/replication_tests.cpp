#include "stratadb/raft/database_machine.hpp"
#include "stratadb/raft/file_storage.hpp"
#include "stratadb/raft/rpc.hpp"
#include "stratadb/relational/sql.hpp"
#include "stratadb/storage/disk_manager.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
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

#include <sys/resource.h>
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

void snapshot() {
    constexpr std::string_view uuid = "bd545505-b52a-4136-a152-8816e743ca36";
    using stratadb::relational::compile_replicated_sql;
    Fixture fixture;
    const auto database = fixture.dir / "replica.sdb";
    const auto published = fixture.dir / "snapshot-1.raftsnap";
    const auto next = fixture.dir / "snapshot-2.raftsnap";
    FileStorage store(fixture.dir / "state.raft", std::string(uuid));
    DatabaseMachine machine(database, {}, uuid, 1);
    const auto verify = [&](const SnapshotBoundary& boundary) {
        machine.verify_snapshot_boundary(boundary, fixture.dir);
    };
    Node node({1, voters}, store, 0, 17, {}, verify);
    const auto check_failure = [](const auto& operation) {
        try { operation(); }
        catch (const std::exception&) { return; }
        require(false);
    };
    check_failure([&] { machine.create_snapshot(node, fixture.dir); });
    const std::vector<Row> statements{
        compile_replicated_sql("CREATE TABLE ledger (id BIGINT PRIMARY KEY, balance BIGINT NOT NULL)"),
        compile_replicated_sql("INSERT INTO ledger VALUES (1, 90)"),
    };
    const Entry batch{1, EntryKind::command, encode_sql_batch("snapshot-client", 1, statements)};
    node.receive({2, 1, 1, Append{0, 0, 1, {batch}}}, 1);
    check_failure([&] { machine.create_snapshot(node, fixture.dir); });
    const auto apply = [&](Index index, const Entry& entry) { machine.apply(index, entry); };
    node.apply(apply);
    const Entry uncommitted{2, EntryKind::command, encode_mutation({MutationKind::create_table, "later", 0, {}})};
    node.receive({2, 1, 2, Append{1, 1, 1, {uncommitted}}}, 2);

    const auto info = machine.create_snapshot(node, fixture.dir);
    const auto image = read_snapshot(published, uuid, 1);
    require(info == image.info && info.index == 1 && info.term == 1);
    require(node.term() == 2 && node.log().size() == 2);
    check_failure([&] { machine.create_snapshot(node, fixture.dir); });
    check_failure([&] { read_snapshot(published, uuid, 2); });
    check_failure([&] { read_snapshot(published, "013efbb7-09d2-4921-b182-e32adb49cf18", 1); });

    node.receive({2, 1, 2, Append{2, 2, 2, {}}}, 3);
    node.apply(apply);
    Node restarted({1, voters}, store, 0, 21);
    check_failure([&] { machine.create_snapshot(restarted, fixture.dir); });

    const auto child = ::fork();
    require(child >= 0);
    if (child == 0) {
        std::signal(SIGXFSZ, SIG_IGN);
        const struct rlimit limit{128, 128};
        if (::setrlimit(RLIMIT_FSIZE, &limit) != 0) ::_exit(92);
        try { machine.create_snapshot(node, fixture.dir); }
        catch (const std::system_error& error) { ::_exit(error.code().value() == EFBIG ? 89 : 93); }
        ::_exit(90);
    }
    int status = 0;
    pid_t waited;
    do { waited = ::waitpid(child, &status, 0); } while (waited < 0 && errno == EINTR);
    require(waited == child && WIFEXITED(status) && WEXITSTATUS(status) == 89);
    require(!std::filesystem::exists(next) && read_snapshot(published, uuid, 1).database == image.database);
    for (const auto& file : std::filesystem::directory_iterator(fixture.dir)) {
        require(!file.path().filename().string().starts_with(".snapshot.pending."));
    }
    const auto interrupted = ::fork();
    require(interrupted >= 0);
    if (interrupted == 0) {
        std::signal(SIGXFSZ, SIG_DFL);
        const struct rlimit limit{128, 128};
        if (::setrlimit(RLIMIT_FSIZE, &limit) != 0) ::_exit(92);
        machine.create_snapshot(node, fixture.dir);
        ::_exit(90);
    }
    do { waited = ::waitpid(interrupted, &status, 0); } while (waited < 0 && errno == EINTR);
    require(waited == interrupted && WIFSIGNALED(status) && WTERMSIG(status) == SIGXFSZ);
    require(!std::filesystem::exists(next) && read_snapshot(published, uuid, 1).database == image.database);
    require(machine.create_snapshot(node, fixture.dir).term == 2);

    const auto damaged = fixture.dir / "damaged.raftsnap";
    std::filesystem::copy_file(published, damaged);
    {
        std::fstream stream(damaged, std::ios::in | std::ios::out | std::ios::binary);
        stream.seekg(100);
        const auto byte = stream.get();
        require(byte != std::char_traits<char>::eof());
        stream.seekp(100);
        stream.put(static_cast<char>(byte ^ 1));
        require(stream.good());
    }
    check_failure([&] { read_snapshot(damaged, uuid, 1); });
    std::filesystem::resize_file(damaged, std::filesystem::file_size(damaged) - 1);
    check_failure([&] { read_snapshot(damaged, uuid, 1); });

    const auto scratch = fixture.dir / "scratch.sdb";
    {
        std::ofstream stream(scratch, std::ios::binary);
        stream.write(reinterpret_cast<const char*>(image.database.data()),
                     static_cast<std::streamsize>(image.database.size()));
        stream.close();
        require(stream.good());
    }
    DatabaseMachine reopened(scratch, {}, uuid, 1);
    require(reopened.applied() == 1);
    require(reopened.inspect_sql("SELECT * FROM ledger").rows ==
            std::vector<Row>{{std::int64_t{1}, std::int64_t{90}}});
    require(!reopened.inspect_indexes("ledger").empty());
    require(reopened.apply(2, batch) == ApplyResult::applied);
    require(reopened.inspect_sql("SELECT * FROM ledger").rows.size() == 1);
    reopened.validate();

    const Membership receiver{2, voters};
    const auto stage = [&](const auto& file, NodeId source, const SnapshotBoundary& boundary) {
        return DatabaseMachine::stage_snapshot(file, fixture.dir, uuid, receiver, source, boundary);
    };
    check_failure([&] { stage(published, 2, info.boundary()); });
    check_failure([&] { stage(published, 4, info.boundary()); });
    check_failure([&] { stage(damaged, 1, info.boundary()); });
    auto mismatch = info.boundary();
    ++mismatch.index;
    check_failure([&] { stage(published, 1, mismatch); });
    const auto candidate = stage(published, 1, info.boundary()) / "replica.sdb";
    check_failure([&] { DatabaseMachine foreign(candidate, {}, uuid, 1); });
    {
        DatabaseMachine target(candidate, {}, uuid, receiver.self);
        require(target.applied() == 1 && !target.inspect_indexes("ledger").empty());
        require(target.apply(2, batch) == ApplyResult::applied);
        require(target.inspect_sql("SELECT * FROM ledger").rows ==
                std::vector<Row>{{std::int64_t{1}, std::int64_t{90}}});
        target.validate();
    }
    require(machine.applied() == 2 && read_snapshot(published, uuid, 1).database == image.database);

    auto wrong = info.boundary();
    wrong.checksum ^= 1;
    check_failure([&] { node.compact(wrong); });
    require(!store.load({1, voters}).snapshot && node.log().size() == 2);
    node.compact(info.boundary());
    require(node.log() == std::vector<Entry>{uncommitted} && node.last_index() == 2);
    require(store.load({1, voters}).snapshot == info.boundary());
    check_failure([&] { Node cannot_recover({1, voters}, store, 0, 31); });
    Node recovered({1, voters}, store, 0, 37, {}, verify);
    require(recovered.applied() == 1 && recovered.committed() == 1 && recovered.applied_term(1) == 1);
    recovered.receive({2, 1, 2, Append{2, 2, 2, {}}}, 1);
    recovered.apply([&](Index index, const Entry& entry) {
        require(index == 2 && entry == uncommitted);
        require(machine.apply(index, entry) == ApplyResult::already_applied);
    });
    require(recovered.applied() == machine.applied());
    std::filesystem::rename(published, fixture.dir / "missing.raftsnap");
    check_failure([&] { Node needs_artifact({1, voters}, store, 0, 41, {}, verify); });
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

void snapshot_benchmark() {
    using Clock = std::chrono::steady_clock;
    constexpr std::string_view uuid = "bd545505-b52a-4136-a152-8816e743ca36";
    constexpr int rows = 1024;
    constexpr std::size_t repetitions = 20;
    Fixture fixture;
    FileStorage store(fixture.dir / "state.raft", std::string(uuid));
    DatabaseMachine machine(fixture.dir / "replica.sdb", {}, uuid, 1);
    Node node({1, voters}, store, 0, 17);
    Index last = 0;
    const auto append = [&](const Entry& entry) {
        node.receive({2, 1, 1, Append{last, last ? 1u : 0u, last + 1, {entry}}}, last + 1);
        ++last;
        node.apply([&](Index index, const Entry& committed) { machine.apply(index, committed); });
    };
    append({1, EntryKind::command, encode_mutation({MutationKind::create_table, "items", 0, {}})});
    const std::string value(1024, 'x');
    for (int i = 0; i < rows; ++i) {
        append({1, EntryKind::command, encode_mutation({MutationKind::insert, "items", i, value})});
    }
    std::array<double, repetitions> capture{};
    std::array<double, repetitions> verify{};
    std::uint64_t database_bytes = 0;
    for (std::size_t i = 0; i < repetitions; ++i) {
        append({1, EntryKind::barrier, {}});
        const auto start = Clock::now();
        const auto info = machine.create_snapshot(node, fixture.dir);
        const auto published = Clock::now();
        const auto file = fixture.dir / ("snapshot-" + std::to_string(info.index) + ".raftsnap");
        require(read_snapshot(file, uuid, 1).info == info);
        const auto checked = Clock::now();
        capture[i] = std::chrono::duration<double, std::micro>(published - start).count();
        verify[i] = std::chrono::duration<double, std::micro>(checked - published).count();
        database_bytes = info.database_bytes;
        std::filesystem::remove(file);
    }
    require(machine.inspect_rows("items").size() == rows);
    std::ranges::sort(capture);
    std::ranges::sort(verify);
    std::cout << "rows,database_bytes,samples,capture_p50_us,capture_p95_us,verify_p50_us,verify_p95_us\n"
              << rows << ',' << database_bytes << ',' << repetitions << ','
              << (capture[9] + capture[10]) / 2 << ',' << capture[18] << ','
              << (verify[9] + verify[10]) / 2 << ',' << verify[18] << '\n';
}
}  // namespace

int main(int argc, char** argv) {
    try {
        const std::string_view test = argc == 2 ? argv[1] : "";
        if (test == "convergence") convergence();
        else if (test == "recovery") recovery();
        else if (test == "batch_recovery") batch_recovery();
        else if (test == "snapshot") snapshot();
        else if (test == "snapshot_benchmark") snapshot_benchmark();
        else if (test == "benchmark") benchmark();
        else return 1;
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
