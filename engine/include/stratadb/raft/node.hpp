#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <random>
#include <string>
#include <vector>
#include <variant>

namespace stratadb::raft {

using NodeId = std::uint32_t;
using Term = std::uint64_t;
using Index = std::uint64_t;
using Millis = std::uint64_t;
inline constexpr std::size_t max_command = 64 * 1024;
inline constexpr std::size_t max_batch = 32;
inline constexpr std::size_t max_log_entries = 100'000;

struct Membership {
    NodeId self;
    std::array<NodeId, 3> voters;
    bool operator==(const Membership&) const = default;
};

enum class EntryKind : std::uint8_t { barrier, command };
struct Entry {
    Term term;
    EntryKind kind;
    std::string payload;
    bool operator==(const Entry&) const = default;
};

struct PersistentState {
    Term term = 0;
    std::optional<NodeId> vote;
    std::vector<Entry> log;
    bool operator==(const PersistentState&) const = default;
};

class Storage {
public:
    virtual ~Storage() = default;
    virtual PersistentState load(const Membership& membership) = 0;
    virtual void save(const Membership& membership, const PersistentState& state) = 0;
};

struct Vote { Index last; Term last_term; };
struct VoteReply { bool granted; };
struct Append { Index previous; Term previous_term; Index committed; std::vector<Entry> entries; };
struct AppendReply { Index previous; Index matched; Index next_hint; bool accepted; };
using Rpc = std::variant<Vote, VoteReply, Append, AppendReply>;

struct Message {
    NodeId from;
    NodeId to;
    Term term;
    Rpc rpc;
};

enum class Role { follower, candidate, leader };

struct Timing {
    Millis election_min = 150;
    Millis election_max = 300;
    Millis heartbeat = 40;
    std::size_t batch_entries = max_batch;
};

struct Progress { Index next = 1; Index matched = 0; };

// The caller owns scheduling and serializes all calls. Clock values are monotonic milliseconds.
class Node {
public:
    Node(Membership membership, Storage& storage, Millis now, std::uint64_t seed, Timing timing = {});
    std::vector<Message> tick(Millis now);
    std::vector<Message> receive(const Message& message, Millis now);
    std::optional<Index> propose(std::string command);
    std::optional<Index> propose_barrier();
    void apply(const std::function<void(Index, const Entry&)>& visitor, std::size_t limit = max_log_entries);
    Role role() const noexcept { return role_; }
    Term term() const noexcept { return state_.term; }
    std::optional<NodeId> leader() const noexcept { return leader_; }
    Index committed() const noexcept { return committed_; }
    Index applied() const noexcept { return applied_; }
    NodeId id() const noexcept { return membership_.self; }
    Term applied_term(Index index) const;
    const std::vector<Entry>& log() const noexcept { return state_.log; }
    Progress progress(NodeId peer) const;
private:
    void observe_time(Millis now);
    std::optional<Index> append(EntryKind kind, std::string command);
    std::size_t position(NodeId id) const;
    Index last() const;
    Term at(Index index) const;
    void save(PersistentState state);
    void reset_election();
    void follow(Term term);
    void become_leader();
    void advance_commit();
    std::vector<Message> replication() const;
    Message message(NodeId peer, Rpc rpc) const;

    Membership membership_;
    Storage& storage_;
    Timing timing_;
    Millis now_;
    Millis deadline_ = 0;
    Millis heartbeat_at_ = 0;
    std::mt19937_64 random_;
    PersistentState state_;
    Role role_ = Role::follower;
    std::optional<NodeId> leader_;
    std::array<bool, 3> votes_{};
    std::array<Progress, 3> peers_{};
    Index committed_ = 0;
    Index applied_ = 0;
    bool failed_ = false;
};

void validate_membership(const Membership& membership);
void validate_state(const Membership& membership, const PersistentState& state);

}  // namespace stratadb::raft
