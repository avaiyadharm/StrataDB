#include "stratadb/raft/file_storage.hpp"
#include "stratadb/raft/rpc.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <random>
#include <ranges>
#include <source_location>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include <unistd.h>

namespace {
using namespace stratadb::raft;
constexpr std::array<NodeId, 3> voters{1, 2, 3};

void require(bool valid, std::source_location loc = std::source_location::current()) {
    if (!valid) throw std::runtime_error("Assertion failed at line " + std::to_string(loc.line()));
}

struct MemoryStorage final : Storage {
    PersistentState state;
    bool fail = false;
    PersistentState load(const Membership&) override { return state; }
    void save(const Membership&, const PersistentState& snapshot) override {
        if (fail) throw std::runtime_error("injected durable write failure");
        state = snapshot;
    }
};

struct Cluster {
    explicit Cluster(std::uint64_t seed = 1) : seed(seed), schedule(seed) {
        for (const auto id : voters) start(id);
    }
    Node& node(NodeId id) { return *nodes.at(id - 1); }

    void start(NodeId id) {
        require(!nodes[id - 1]);
        nodes[id - 1] = std::make_unique<Node>(Membership{id, voters}, stores[id - 1], now, seed + now);
        applied[id - 1].clear();
    }
    void stop(NodeId id) { nodes[id - 1].reset(); }

    void isolate(NodeId id) { isolated = id; }
    void heal() { isolated = 0; }

    void enqueue(std::vector<Message> messages) {
        for (auto& message : messages) queue.push_back(std::move(message));
    }

    void inspect() {
        for (const auto id : voters) {
            if (!nodes[id - 1]) continue;
            auto& value = node(id);
            if (value.role() == Role::leader) {
                const auto [it, inserted] = leaders.emplace(value.term(), id);
                require(inserted || it->second == id);
                // Only the first observation of leadership tests leader completeness.
                if (inserted) {
                    for (const auto& [index, entry] : committed) {
                        require(value.log().size() >= index && value.log()[index - 1] == entry);
                    }
                }
                const auto [log, first] = leader_logs.try_emplace(value.term(), value.log());
                if (!first) {
                    require(std::ranges::equal(log->second, value.log() | std::views::take(log->second.size())));
                    log->second = value.log();
                }
            }
            value.apply([&](Index index, const Entry& entry) {
                require(index <= value.committed());
                require(index == applied[id - 1].size() + 1);
                const auto [it, inserted] = committed.emplace(index, entry);
                require(inserted || it->second == entry);
                applied[id - 1].push_back(entry);
            });
        }
        for (const auto left : voters) for (const auto right : voters) {
            const auto& a = stores[left - 1].state.log;
            const auto& b = stores[right - 1].state.log;
            bool equal_prefix = true;
            for (std::size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
                equal_prefix = equal_prefix && a[i] == b[i];
                if (a[i].term == b[i].term) require(equal_prefix);
            }
        }
    }

    void step(bool unstable = false) {
        now += 10;
        for (const auto id : voters) if (nodes[id - 1]) {
            enqueue(node(id).tick(now));
            inspect();
        }
        const auto count = unstable ? std::min<std::size_t>(3, queue.size()) : queue.size();
        for (std::size_t i = 0; i < count; ++i) {
            const auto offset = unstable ? schedule() % queue.size() : 0;
            auto iter = queue.begin() + static_cast<std::ptrdiff_t>(offset);
            auto message = std::move(*iter);
            queue.erase(iter);
            if (!nodes[message.to - 1] || message.from == isolated || message.to == isolated ||
                (unstable && schedule() % 5 == 0)) continue;
            if (unstable && schedule() % 6 == 0 && queue.size() < 256) queue.push_back(message);
            enqueue(node(message.to).receive(decode_rpc(encode_rpc(message)), now));
            inspect();
        }
        while (queue.size() > 256) queue.pop_front();
    }

    void run(int steps, bool unstable = false) { for (int i = 0; i < steps; ++i) step(unstable); }

    NodeId leader(NodeId exclude = 0) {
        for (const auto id : voters) {
            if (id != exclude && nodes[id - 1] && node(id).role() == Role::leader) return id;
        }
        throw std::runtime_error("No elected leader");
    }

    std::uint64_t seed;
    std::mt19937_64 schedule;
    Millis now = 0;
    NodeId isolated = 0;
    std::array<MemoryStorage, 3> stores;
    std::array<std::unique_ptr<Node>, 3> nodes;
    std::array<std::vector<Entry>, 3> applied;
    std::deque<Message> queue;
    std::map<Term, NodeId> leaders;
    std::map<Term, std::vector<Entry>> leader_logs;
    std::map<Index, Entry> committed;
};

void election() {
    MemoryStorage a, b;
    Node first({1, voters}, a, 0, 4, {100, 100, 20});
    Node second({2, voters}, b, 0, 4, {100, 100, 20});
    require(first.tick(99).empty());
    require(first.tick(100).size() == 2);
    require(second.tick(100).size() == 2);
    require(!std::get<VoteReply>(second.receive({1, 2, 1, Vote{0, 0}}, 101).at(0).rpc).granted);
    require(!std::get<VoteReply>(first.receive({2, 1, 1, Vote{0, 0}}, 101).at(0).rpc).granted);
    auto messages = first.receive({3, 1, 1, VoteReply{true}}, 102);
    require(first.role() == Role::leader && messages.size() == 2 && first.committed() == 0);
    require(first.receive({3, 1, 1, VoteReply{true}}, 102).empty());
    first.receive({3, 1, 1, AppendReply{0, 1, 0, true}}, 103);
    require(first.committed() == 1);
    require(!std::get<VoteReply>(first.receive({2, 1, 2, Vote{0, 0}}, 104).at(0).rpc).granted);
    require(first.role() == Role::follower && first.term() == 2);
    auto bad = first.receive({9, 1, 100, Vote{0, 0}}, 104);
    require(bad.empty() && first.term() == 2);

    // Replicating only an earlier-term entry may not commit it. The current-term barrier can.
    MemoryStorage old;
    old.state = {1, 2, {{1, EntryKind::command, "old"}}};
    Node replacement({1, voters}, old, 0, 4, {100, 100, 20});
    replacement.tick(100);
    replacement.receive({2, 1, 2, VoteReply{true}}, 100);
    replacement.receive({2, 1, 2, AppendReply{1, 1, 0, true}}, 101);
    require(replacement.committed() == 0);
    replacement.receive({2, 1, 2, AppendReply{1, 2, 0, true}}, 102);
    require(replacement.committed() == 2);
    try {
        replacement.apply([](Index, const Entry&) { throw std::runtime_error("apply failed"); });
    } catch (const std::runtime_error&) {}
    require(replacement.applied() == 0);
}

void partition() {
    Cluster cluster;
    cluster.run(100);
    const auto old = cluster.leader();
    const auto first = cluster.node(old).propose("before partition").value();
    cluster.run(70);
    require(cluster.node(old).committed() >= first);

    cluster.isolate(old);
    const auto minority = cluster.node(old).propose("minority must not apply").value();
    cluster.run(100);
    const auto winner = cluster.leader(old);
    require(cluster.node(old).committed() < minority);
    const auto agreed = cluster.node(winner).propose("majority").value();
    cluster.run(100);
    require(cluster.node(winner).committed() >= agreed);
    cluster.heal();
    cluster.run(100);
    for (const auto id : voters) {
        require(cluster.node(id).log() == cluster.node(winner).log());
        require(cluster.applied[id - 1] == cluster.applied[winner - 1]);
        require(std::ranges::none_of(cluster.node(id).log(), [](const auto& entry) {
            return entry.payload == "minority must not apply";
        }));
    }

    cluster.stop(winner);
    cluster.run(100);
    const auto successor = cluster.leader(winner);
    const auto after = cluster.node(successor).propose("after crash").value();
    cluster.run(100);
    require(cluster.node(successor).committed() >= after);
    cluster.start(winner);
    cluster.run(100);
    require(cluster.applied[winner - 1] == cluster.applied[successor - 1]);
    for (const auto id : voters) if (id != successor) cluster.stop(id);
    const auto no_quorum = cluster.node(successor).propose("quorum lost").value();
    cluster.run(100);
    require(cluster.node(successor).committed() < no_quorum);
}

void schedules() {
    for (std::uint64_t seed = 1; seed <= 24; ++seed) {
        try {
            Cluster cluster(seed);
            cluster.run(75);
            for (int round = 0; round < 8; ++round) {
                const auto isolated = static_cast<NodeId>(cluster.schedule() % 3 + 1);
                cluster.isolate(isolated);
                for (const auto id : voters) if (cluster.node(id).role() == Role::leader) {
                    require(cluster.node(id).propose(std::to_string(round)).has_value());
                }
                cluster.run(65, true);
                cluster.stop(isolated);
                cluster.run(10, true);
                cluster.start(isolated);
                cluster.heal();
                cluster.run(80);
            }
            cluster.heal();
            cluster.run(150);
            const auto leader = cluster.leader();
            for (const auto id : voters) {
                require(cluster.node(id).log() == cluster.node(leader).log());
                require(cluster.applied[id - 1] == cluster.applied[leader - 1]);
            }
        } catch (const std::exception& error) {
            throw std::runtime_error("Replay seed " + std::to_string(seed) + ": " + error.what());
        }
    }
}

template<class Test>
void rejects(Test&& test) {
    bool rejected = false;
    try { std::forward<Test>(test)(); }
    catch (const std::exception&) { rejected = true; }
    require(rejected);
}

void persistence() {
    struct Directory {
        std::string path = (std::filesystem::temp_directory_path() / "stratadb-raft-test-XXXXXX").string();
        Directory() { if (!::mkdtemp(path.data())) throw std::runtime_error("mkdtemp failed"); }
        ~Directory() { std::error_code ignored; std::filesystem::remove_all(path, ignored); }
    } directory;
    const auto path = std::filesystem::path(directory.path) / "node.raft";
    {
        FileStorage store(path);
        Node node({1, voters}, store, 0, 7);
        require(std::get<VoteReply>(node.receive({2, 1, 1, Vote{0, 0}}, 0).at(0).rpc).granted);
        require(std::get<AppendReply>(node.receive(
            {2, 1, 1, Append{0, 0, 0, {{1, EntryKind::command, std::string("a\0b", 3)}}}}, 5).at(0).rpc).accepted);
        rejects([&] { FileStorage another(path); });
    }
    std::ofstream(path.string() + ".pending.test") << "truncated temporary image";
    {
        FileStorage store(path);
        Node node({1, voters}, store, 20, 9);
        require(node.term() == 1 && node.log().at(0).payload == std::string("a\0b", 3));
        require(node.committed() == 0 && node.applied() == 0);
        require(!std::get<VoteReply>(node.receive({3, 1, 1, Vote{1, 1}}, 21).at(0).rpc).granted);
        rejects([&] { store.load({3, voters}); });
        const auto earlier_size = std::filesystem::file_size(path);
        std::filesystem::resize_file(path, earlier_size - 1);
        rejects([&] { store.load({1, voters}); });
    }
    MemoryStorage injected;
    Node node({1, voters}, injected, 0, 7);
    injected.fail = true;
    rejects([&] { node.receive({2, 1, 1, Vote{0, 0}}, 0); });
    require(injected.state.term == 0);
    rejects([&] { node.tick(1000); });
}

void rpc() {
    const Message append{1, 2, 9, Append{1, 8, 1, {{9, EntryKind::command, std::string("a\0b", 3)}}}};
    auto bytes = encode_rpc(append);
    const auto parsed = decode_rpc(bytes);
    require(parsed.from == 1 && parsed.to == 2 && parsed.term == 9);
    require(std::get<Append>(parsed.rpc).entries == std::get<Append>(append.rpc).entries);
    require(rpc_payload_size(std::span<const std::byte>(bytes).first(rpc_header_size)) ==
            bytes.size() - rpc_header_size);
    for (std::size_t size = 0; size < bytes.size(); ++size) {
        rejects([&] { decode_rpc(std::span(bytes).first(size)); });
    }
    auto invalid = bytes;
    invalid[4] = std::byte{99};
    rejects([&] { decode_rpc(invalid); });
    invalid = bytes;
    invalid[27] = std::byte{255};
    rejects([&] { decode_rpc(invalid); });
    rejects([] { encode_rpc({1, 2, 1, Append{0, 0, 0,
        std::vector<Entry>(max_batch + 1, {1, EntryKind::barrier, {}})}}); });
}

void compaction() {
    const SnapshotBoundary boundary{max_log_entries + 10, 4, 8192, 17};
    const auto base = boundary.index;
    MemoryStorage storage;
    storage.state = {5, {}, {}, boundary};
    const auto verify = [&](const SnapshotBoundary& actual) { require(actual == boundary); };
    Node follower({1, voters}, storage, 0, 13, {}, verify);
    require(follower.last_index() == base && follower.applied() == base && follower.committed() == base);
    require(!std::get<VoteReply>(follower.receive({2, 1, 6, Vote{base - 1, 4}}, 1).at(0).rpc).granted);
    require(std::get<VoteReply>(follower.receive({2, 1, 6, Vote{base - 1, 5}}, 2).at(0).rpc).granted);
    const auto rejected = follower.receive({2, 1, 6, Append{base - 1, 4, base, {}}}, 3);
    const auto hint = std::get<AppendReply>(decode_rpc(encode_rpc(rejected.at(0))).rpc);
    require(!hint.accepted && hint.next_hint == base + 1);
    require(!std::get<AppendReply>(follower.receive({2, 1, 6, Append{base, 3, base, {}}}, 4).at(0).rpc).accepted);
    const Entry suffix{6, EntryKind::command, "suffix"};
    const auto appended = follower.receive({2, 1, 6, Append{base, 4, base + 1, {suffix}}}, 5);
    require(std::get<AppendReply>(appended.at(0).rpc).matched == base + 1);
    follower.apply([&](Index index, const Entry& entry) { require(index == base + 1 && entry == suffix); });
    require(follower.applied() == base + 1);

    for (const bool compatible : {true, false}) {
        MemoryStorage receiver;
        receiver.state = {7, 2, {{4, EntryKind::barrier, {}}, suffix}};
        Node target({1, voters}, receiver, 0, 24);
        require(target.snapshot_contact(2, 7, 1));
        const SnapshotBoundary incoming{1, compatible ? 4u : 5u, 8192, 18};
        rejects([&] { target.install(2, 6, incoming, "generation-ABC123"); });
        target.install(2, 7, incoming, "generation-ABC123");
        require(target.committed() == 1 && target.applied() == 1 && receiver.state.vote == 2);
        require(target.log().size() == (compatible ? 1u : 0u));
        rejects([&] { target.install(2, 7, incoming, "generation-DEF456"); });
    }

    Node leader({1, voters}, storage, 0, 19, {}, verify);
    const auto election = leader.tick(1000);
    require(std::get<Vote>(election.at(0).rpc).last == base + 1);
    require(std::get<Vote>(election.at(0).rpc).last_term == 6);
    leader.receive({2, 1, 7, VoteReply{true}}, 1001);
    require(leader.role() == Role::leader && leader.last_index() == base + 2);
    leader.receive({2, 1, 7, AppendReply{base + 1, 0, 1, false}}, 1002);
    require(leader.snapshot_required(2) == boundary && leader.progress(2).matched == 0);
    const auto sent = leader.tick(1100);
    require(sent.size() == 1 && sent.front().to == 3);

    // A forward probe is only a hint. An acknowledgment must still prove the match.
    leader.receive({3, 1, 7, AppendReply{base + 1, 0, base + 1, false}}, 1101);
    require(leader.progress(3).next == base + 1);
    leader.receive({3, 1, 7, AppendReply{base, 0, base + 2, false}}, 1102);
    require(leader.progress(3).next == base + 2 && leader.progress(3).matched == 0);
    require(leader.committed() == base);
    leader.receive({3, 1, 7, AppendReply{base + 1, base + 2, 0, true}}, 1103);
    require(leader.committed() == base + 2);

    // A delayed reply must not move a former leader's progress or publish its old image.
    {
        auto copy = storage;
        Node receiver({1, voters}, copy, 0, 42, {}, verify);
        require(receiver.snapshot_contact(2, 8, 1));
        require(receiver.snapshot_contact(3, 9, 2));
        require(!receiver.snapshot_contact(2, 8, 3));
        rejects([&] { receiver.install(2, 8, {base + 3, 8, 8192, 22}, "generation-ABC123"); });
        require(copy.state.snapshot == boundary);
    }
    auto before = storage;
    leader.receive({3, 1, 8, Vote{base + 2, 7}}, 1104);
    require(!leader.snapshot_required(2));
    leader.probe_installed(2, 7, boundary);
    require(leader.role() == Role::follower && !leader.snapshot_required(2));
    storage.state = before.state;
    const SnapshotBoundary latest{base + 2, 7, 8192, 19};
    Node failing({1, voters}, storage, 0, 23, {}, [&](const SnapshotBoundary& actual) {
        require(actual == boundary || actual == latest);
    });
    failing.receive({2, 1, 8, Append{base + 2, 7, base + 2, {}}}, 1);
    failing.apply([](Index, const Entry&) {});
    storage.fail = true;
    rejects([&] { failing.compact(latest); });
    require(storage.state.snapshot == boundary && storage.state.log.size() == 2);
    rejects([&] { failing.tick(1000); });
}
}  // namespace

int main(int argc, char** argv) {
    try {
        const std::string_view test = argc == 2 ? argv[1] : "";
        if (test == "election") election();
        else if (test == "partition") partition();
        else if (test == "schedules") schedules();
        else if (test == "persistence") persistence();
        else if (test == "rpc") rpc();
        else if (test == "compaction") compaction();
        else return 1;
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
