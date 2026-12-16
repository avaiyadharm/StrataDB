#include "stratadb/raft/node.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace stratadb::raft {
namespace {

Millis after(Millis now, Millis delay) {
    return now + std::min(delay, std::numeric_limits<Millis>::max() - now);
}

bool valid_entry(const Entry& entry, Term previous, Term current) {
    return entry.term != 0 && entry.term >= previous && entry.term <= current &&
        (entry.kind == EntryKind::barrier ? entry.payload.empty() :
         entry.kind == EntryKind::command && entry.payload.size() <= max_command);
}

}  // namespace

void validate_membership(const Membership& membership) {
    auto voters = membership.voters;
    std::ranges::sort(voters);
    if (voters.front() == 0 || std::ranges::adjacent_find(voters) != voters.end() ||
        !std::ranges::binary_search(voters, membership.self)) throw std::invalid_argument("Invalid Raft membership");
}

void validate_state(const Membership& membership, const PersistentState& state) {
    if (!state.generation.empty() && (!state.snapshot || state.generation.size() != 17 ||
        !state.generation.starts_with("generation-") ||
        state.generation.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789", 11)
            != std::string::npos)) throw std::runtime_error("Invalid database generation");
    const auto base = state.snapshot ? state.snapshot->index : Index{0};
    if (state.snapshot && (!base || base > max_log_index || !state.snapshot->term ||
                           state.snapshot->term > state.term || !state.snapshot->database_bytes)) {
        throw std::runtime_error("Invalid persistent Raft snapshot boundary");
    }
    if ((state.vote && (state.term == 0 ||
            std::ranges::find(membership.voters, *state.vote) == membership.voters.end())) ||
        state.log.size() > max_log_entries || state.log.size() > max_log_index - base) {
        throw std::runtime_error("Invalid persistent Raft state");
    }
    Term previous = state.snapshot ? state.snapshot->term : Term{0};
    for (const auto& entry : state.log) {
        if (!valid_entry(entry, previous, state.term)) throw std::runtime_error("Invalid persistent Raft entry");
        previous = entry.term;
    }
}

Node::Node(Membership membership, Storage& storage, Millis now, std::uint64_t seed, Timing timing,
           SnapshotVerifier verify_snapshot)
    : membership_(membership), storage_(storage), timing_(timing), now_(now),
      random_(seed ^ (static_cast<std::uint64_t>(membership.self) << 32)),
      verify_snapshot_(std::move(verify_snapshot)) {
    validate_membership(membership_);
    std::ranges::sort(membership_.voters);
    if (timing_.heartbeat == 0 || timing_.heartbeat >= timing_.election_min ||
        timing_.election_min > timing_.election_max || timing_.batch_entries == 0 ||
        timing_.batch_entries > max_batch) throw std::invalid_argument("Invalid Raft timing");
    state_ = storage_.load(membership_);
    validate_state(membership_, state_);
    if (state_.snapshot) {
        if (!verify_snapshot_) throw std::runtime_error("Raft snapshot recovery is unavailable");
        verify_snapshot_(*state_.snapshot);
        applied_ = committed_ = base();
    }
    reset_election();
}

void Node::observe_time(Millis now) {
    if (failed_) throw std::logic_error("Raft storage failed, restart required");
    if (now < now_) throw std::invalid_argument("Raft time moved backward");
    now_ = now;
}

std::size_t Node::position(NodeId id) const {
    const auto found = std::ranges::find(membership_.voters, id);
    if (found == membership_.voters.end()) throw std::invalid_argument("Unknown Raft voter");
    return static_cast<std::size_t>(found - membership_.voters.begin());
}

Progress Node::progress(NodeId peer) const { return peers_[position(peer)]; }

Index Node::base() const noexcept { return state_.snapshot ? state_.snapshot->index : 0; }
Index Node::last_index() const noexcept { return base() + state_.log.size(); }

std::size_t Node::offset_after(Index index) const {
    if (index < base() || index > last_index()) throw std::out_of_range("Raft index outside retained log");
    return static_cast<std::size_t>(index - base());
}

Term Node::at(Index index) const {
    if (index == base()) return state_.snapshot ? state_.snapshot->term : 0;
    return state_.log.at(offset_after(index) - 1).term;
}

Term Node::applied_term(Index index) const {
    if (!index || index < base() || index > applied_ || failed_) {
        throw std::logic_error("Snapshot index must be committed and applied in the current Raft process");
    }
    return at(index);
}

void Node::probe_installed(NodeId peer, Term term, const SnapshotBoundary& sent) {
    observe_time(now_);
    if (term != state_.term || snapshot_required(peer) != sent) return;
    peers_[position(peer)].next = sent.index + 1;
    heartbeat_at_ = now_;
}

bool Node::snapshot_contact(NodeId leader, Term term, Millis now) {
    observe_time(now);
    if (!term || term < state_.term || leader == id() ||
        std::ranges::find(membership_.voters, leader) == membership_.voters.end()) return false;
    if (term == state_.term && (role_ == Role::leader || (leader_ && *leader_ != leader))) return false;
    follow(term);
    leader_ = leader;
    return true;
}

void Node::install(NodeId leader, Term term, SnapshotBoundary boundary, std::string generation) {
    observe_time(now_);
    if (role_ != Role::follower || leader_ != leader || term != state_.term ||
        boundary.index <= committed_ || boundary.term > term || boundary.term < at(committed_) ||
        generation.empty()) throw std::logic_error("Unsafe snapshot installation");
    auto next = state_;
    if (boundary.index <= last_index() && at(boundary.index) == boundary.term) {
        const auto count = static_cast<std::ptrdiff_t>(offset_after(boundary.index));
        next.log.erase(next.log.begin(), next.log.begin() + count);
    } else {
        next.log.clear();
    }
    next.snapshot = boundary;
    next.generation = std::move(generation);
    validate_state(membership_, next);
    save(std::move(next));
    committed_ = applied_ = boundary.index;
}

void Node::compact(const SnapshotBoundary& boundary) {
    observe_time(now_);
    if (!verify_snapshot_ || boundary.index <= base() || !boundary.database_bytes ||
        boundary.term != applied_term(boundary.index)) {
        throw std::invalid_argument("Compaction requires a verified new applied snapshot boundary");
    }
    verify_snapshot_(boundary);
    auto next = state_;
    const auto remove = static_cast<std::ptrdiff_t>(offset_after(boundary.index));
    next.log.erase(next.log.begin(), next.log.begin() + remove);
    next.snapshot = boundary;
    save(std::move(next));
}

std::optional<SnapshotBoundary> Node::snapshot_required(NodeId peer) const {
    const auto next = progress(peer).next;
    if (role_ == Role::leader && peer != membership_.self && next <= base()) return state_.snapshot;
    return {};
}

void Node::save(PersistentState state) {
    try { storage_.save(membership_, state); }
    catch (...) { failed_ = true; throw; }
    state_ = std::move(state);
}

void Node::reset_election() {
    deadline_ = after(now_, std::uniform_int_distribution<Millis>(timing_.election_min, timing_.election_max)(random_));
}

void Node::follow(Term term) {
    if (term > state_.term) {
        auto next = state_;
        next.term = term;
        next.vote.reset();
        save(std::move(next));
    }
    role_ = Role::follower;
    leader_.reset();
    reset_election();
}

Message Node::message(NodeId peer, Rpc rpc) const {
    return {membership_.self, peer, state_.term, std::move(rpc)};
}

void Node::become_leader() {
    if (state_.log.size() == max_log_entries || last_index() == max_log_index) {
        throw std::length_error("Raft log is full");
    }
    auto next = state_;
    next.log.push_back({state_.term, EntryKind::barrier, {}});
    save(std::move(next));
    role_ = Role::leader;
    leader_ = membership_.self;
    peers_.fill({last_index(), 0});
    peers_[position(membership_.self)] = {last_index() + 1, last_index()};
    heartbeat_at_ = after(now_, timing_.heartbeat);
}

void Node::advance_commit() {
    auto peers = peers_;
    std::ranges::sort(peers, {}, &Progress::matched);
    const auto majority = peers[1].matched;
    if (majority > committed_ && at(majority) == state_.term) committed_ = majority;
}

std::vector<Message> Node::replication() const {
    std::vector<Message> result;
    for (const auto peer : membership_.voters) {
        if (peer == membership_.self) continue;
        const auto previous = peers_[position(peer)].next - 1;
        if (previous < base()) continue;
        const auto end = std::min(last_index(), previous + timing_.batch_entries);
        const auto begin_it = state_.log.begin() + static_cast<std::ptrdiff_t>(offset_after(previous));
        const auto end_it = state_.log.begin() + static_cast<std::ptrdiff_t>(offset_after(end));
        result.push_back(message(peer, Append{previous, at(previous), committed_, {begin_it, end_it}}));
    }
    return result;
}

std::vector<Message> Node::tick(Millis now) {
    observe_time(now);
    if (role_ == Role::leader) {
        if (now < heartbeat_at_) return {};
        heartbeat_at_ = after(now, timing_.heartbeat);
        return replication();
    }
    if (now < deadline_) return {};
    if (state_.term == std::numeric_limits<Term>::max()) throw std::overflow_error("Raft term exhausted");
    auto next = state_;
    ++next.term;
    next.vote = membership_.self;
    save(std::move(next));
    role_ = Role::candidate;
    leader_.reset();
    reset_election();
    votes_.fill(false);
    votes_[position(membership_.self)] = true;
    std::vector<Message> result;
    for (const auto peer : membership_.voters) {
        if (peer != membership_.self) result.push_back(message(peer, Vote{last_index(), at(last_index())}));
    }
    return result;
}

std::vector<Message> Node::receive(const Message& incoming, Millis now) {
    observe_time(now);
    if (incoming.to != membership_.self || incoming.from == membership_.self || incoming.term == 0 ||
        std::ranges::find(membership_.voters, incoming.from) == membership_.voters.end()) return {};
    if (const auto* vote = std::get_if<Vote>(&incoming.rpc);
        vote && (vote->last > max_log_index || vote->last_term > incoming.term ||
                 ((vote->last == 0) != (vote->last_term == 0)))) return {};
    if (const auto* append = std::get_if<Append>(&incoming.rpc)) {
        if (append->previous > max_log_index || append->previous_term > incoming.term ||
            ((append->previous == 0) != (append->previous_term == 0)) ||
            append->committed > max_log_index || append->entries.size() > max_batch ||
            append->entries.size() > max_log_index - append->previous) return {};
        auto previous = append->previous_term;
        for (const auto& entry : append->entries) {
            if (!valid_entry(entry, previous, incoming.term)) return {};
            previous = entry.term;
        }
    }
    if (incoming.term > state_.term) follow(incoming.term);
    const bool current = incoming.term == state_.term;
    if (const auto* vote = std::get_if<Vote>(&incoming.rpc)) {
        const bool granted = current && (!state_.vote || state_.vote == incoming.from) &&
            std::pair(vote->last_term, vote->last) >= std::pair(at(last_index()), last_index());
        if (granted) {
            if (!state_.vote) {
                auto next = state_;
                next.vote = incoming.from;
                save(std::move(next));
            }
            reset_election();
        }
        return {message(incoming.from, VoteReply{granted})};
    }
    if (const auto* reply = std::get_if<VoteReply>(&incoming.rpc)) {
        if (current && role_ == Role::candidate && reply->granted) {
            votes_[position(incoming.from)] = true;
            if (std::ranges::count(votes_, true) >= 2) {
                become_leader();
                return replication();
            }
        }
        return {};
    }
    if (const auto* append = std::get_if<Append>(&incoming.rpc)) {
        const auto previous = append->previous;
        if (!current) return {message(incoming.from, AppendReply{previous, 0, last_index() + 1, false})};
        if (role_ == Role::leader) throw std::logic_error("Two leaders in the same Raft term");
        role_ = Role::follower;
        leader_ = incoming.from;
        reset_election();
        if (previous < base()) return {message(incoming.from, AppendReply{previous, 0, base() + 1, false})};
        if (previous > last_index() || at(previous) != append->previous_term) {
            auto hint = std::min(previous, last_index() + 1);
            if (previous <= last_index()) {
                const auto conflict = at(previous);
                while (hint > base() + 1 && at(hint - 1) == conflict) --hint;
            }
            return {message(incoming.from, AppendReply{previous, 0, hint, false})};
        }
        auto index = previous + 1;
        auto first = append->entries.begin();
        for (; first != append->entries.end() && index <= last_index(); ++first, ++index) {
            const auto& local = state_.log.at(offset_after(index) - 1);
            if (local.term != first->term) break;
            if (local != *first) throw std::logic_error("Raft log matching violated");
        }
        if (first != append->entries.end()) {
            if (index <= committed_) throw std::logic_error("Cannot replace a committed Raft entry");
            auto next = state_;
            const auto keep = offset_after(index - 1);
            const auto add = static_cast<std::size_t>(append->entries.end() - first);
            if (add > max_log_entries - keep) {
                throw std::length_error("Raft retained log limit exceeded");
            }
            next.log.resize(keep);
            next.log.insert(next.log.end(), first, append->entries.end());
            save(std::move(next));
        }
        const auto matched = previous + append->entries.size();
        committed_ = std::max(committed_, std::min(matched, append->committed));
        return {message(incoming.from, AppendReply{previous, matched, 0, true})};
    }
    const auto& reply = std::get<AppendReply>(incoming.rpc);
    if (!current || role_ != Role::leader || reply.previous > last_index()) return {};
    auto& peer = peers_[position(incoming.from)];
    if (reply.accepted) {
        if (reply.matched < reply.previous || reply.matched > last_index() ||
            reply.matched - reply.previous > max_batch) return {};
        peer.matched = std::max(peer.matched, reply.matched);
        peer.next = std::max(peer.next, peer.matched + 1);
        advance_commit();
    } else if (peer.next == reply.previous + 1 &&
               reply.next_hint > 0 && reply.next_hint <= last_index() + 1 &&
               reply.next_hint != peer.next &&
               (reply.next_hint > peer.next || reply.previous > peer.matched)) {
        // A compacted follower may request a forward probe. It earns no match credit
        // until it acknowledges a subsequent AppendEntries at that position.
        peer.next = std::max(peer.matched + 1, reply.next_hint);
    }
    return {};
}

std::optional<Index> Node::propose(std::string command) {
    return append(EntryKind::command, std::move(command));
}

std::optional<Index> Node::propose_barrier() {
    return append(EntryKind::barrier, {});
}

std::optional<Index> Node::append(EntryKind kind, std::string command) {
    observe_time(now_);
    if (role_ != Role::leader) return {};
    if (command.size() > max_command || state_.log.size() >= max_log_entries - 1 ||
        last_index() >= max_log_index - 1) throw std::length_error("Raft log limit exceeded");
    auto next = state_;
    next.log.push_back({state_.term, kind, std::move(command)});
    save(std::move(next));
    peers_[position(membership_.self)] = {last_index() + 1, last_index()};
    heartbeat_at_ = now_;
    return last_index();
}

void Node::apply(const std::function<void(Index, const Entry&)>& visitor, std::size_t limit) {
    observe_time(now_);
    const auto end = applied_ + std::min<Index>(committed_ - applied_, limit);
    while (applied_ < end) {
        const auto index = applied_ + 1;
        visitor(index, state_.log.at(offset_after(index) - 1));
        applied_ = index;
    }
}

}  // namespace stratadb::raft
