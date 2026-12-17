#pragma once

#include <algorithm>
#include <array>
#include <map>
#include <string_view>
#include <vector>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstddef>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <stop_token>
#include <utility>

namespace stratadb::relational {

class SessionScheduler {
public:
    class Lease {
    public:
        Lease() = default;
        Lease(Lease&& other) noexcept
            : scheduler_(std::exchange(other.scheduler_, nullptr)), read_(other.read_) {}
        Lease& operator=(Lease&&) = delete;
        ~Lease() { if (scheduler_) scheduler_->release(read_); }

    private:
        friend class SessionScheduler;
        Lease(SessionScheduler& scheduler, bool read) : scheduler_(&scheduler), read_(read) {}
        SessionScheduler* scheduler_ = nullptr;
        bool read_ = false;
    };

    using Id = std::uint64_t;
    using Clock = std::chrono::steady_clock;
    static std::int64_t milliseconds() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
    }
    struct SessionInfo {
        Id transaction = 0;
        std::string_view state = "idle", mode = "";
        std::int64_t requested = 0, started = 0, commits = 0, rollbacks = 0;
        std::size_t position = 0;
        bool cancelled = false;
    };
    struct Event {
        Id sequence, session, transaction;
        std::int64_t time;
        std::string_view name, mode;
    };

    void open(Id id) {
        std::lock_guard lock(mutex_);
        if (sessions_.size() < 128) sessions_.try_emplace(id);
        record(id, "opened");
    }
    void mark(Id id, std::string_view name) {
        std::lock_guard lock(mutex_);
        record(id, name);
        if (name == "closed") sessions_.erase(id);
    }
    auto sessions() {
        std::lock_guard lock(mutex_);
        auto copy = sessions_;
        std::size_t position = 0;
        for (auto id : queue_) {
            ++position;
            if (copy.contains(id)) copy.at(id).position = position;
        }
        return copy;
    }
    auto events(std::size_t offset, std::size_t limit) {
        std::lock_guard lock(mutex_);
        std::vector<Event> copy;
        for (auto i = offset; i < history_.size() && i < sequence_ && copy.size() < limit; ++i)
            copy.push_back(history_[(sequence_ - i - 1) % history_.size()]);
        return copy;
    }

    Lease acquire(Id id, Id transaction, bool read, std::chrono::milliseconds timeout, std::stop_token stop) {
        std::unique_lock lock(mutex_);
        if (queue_.size() >= 128) throw std::runtime_error("Session admission queue is full");
        queue_.push_back(id);
        if (sessions_.contains(id)) {
            auto& info = sessions_.at(id);
            info.transaction = transaction;
            info.mode = read ? "read" : "write";
            info.requested = milliseconds();
            info.state = "waiting";
        }
        record(id, "requested");
        const auto remove = [&] {
            const auto position = std::find(queue_.begin(), queue_.end(), id);
            queue_.erase(position);
            changed_.notify_all();
        };
        bool ready;
        try {
            ready = changed_.wait_until(lock, stop, std::chrono::steady_clock::now() + timeout, [&] {
                return queue_.front() == id && !writer_ && (read || readers_ == 0);
            });
        } catch (...) {
            remove();
            record(id, "failed");
            throw;
        }
        remove();
        if (!ready || stop.stop_requested()) record(id, stop.stop_requested() ? "cancelled" : "timeout");
        if (stop.stop_requested()) throw std::runtime_error("Session cancelled");
        if (!ready) throw std::runtime_error("Session admission timed out");
        if (read) ++readers_;
        else writer_ = true;
        ++admissions_;
        record(id, "admitted");
        return Lease(*this, read);
    }

    struct Snapshot {
        std::size_t readers;
        bool writer;
        std::size_t waiting;
        std::uint64_t admissions;
    };

    Snapshot snapshot() {
        std::lock_guard lock(mutex_);
        return {readers_, writer_, queue_.size(), admissions_};
    }

    std::size_t waiting() {
        std::lock_guard lock(mutex_);
        return queue_.size();
    }

private:
    void release(bool read) {
        std::lock_guard lock(mutex_);
        if (read) --readers_;
        else writer_ = false;
        changed_.notify_all();
    }

    std::mutex mutex_;
    std::condition_variable_any changed_;
    std::deque<std::uint64_t> queue_;
    std::uint64_t admissions_ = 0;
    std::map<Id, SessionInfo> sessions_;
    std::array<Event, 128> history_{};
    Id sequence_ = 0;
    void record(Id id, std::string_view name) {
        // Only static event names and modes are retained. Never borrow a Session.
        SessionInfo omitted;
        auto& info = sessions_.contains(id) ? sessions_.at(id) : omitted;
        const auto now = milliseconds();
        const auto n = ++sequence_;
        history_[(n - 1) % history_.size()] = {n, id, info.transaction, now, name, info.mode};
        if (name == "admitted" || name == "started" || name == "committing") {
            info.state = name;
            if (name == "started") info.started = now;
        } else if (name == "cancel_requested") {
            info.cancelled = true;
        } else if (name != "requested") {
            if (name == "committed") ++info.commits;
            if (name == "rolled_back") ++info.rollbacks;
            info.cancelled |= name == "cancelled";
            info.state = "idle";
            info.transaction = 0;
            info.started = info.requested = 0;
            info.mode = "";
        }
    }
    std::size_t readers_ = 0;
    bool writer_ = false;
};

}  // namespace stratadb::relational
