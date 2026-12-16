#pragma once

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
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

    Lease acquire(bool read, std::chrono::milliseconds timeout, std::stop_token stop) {
        std::unique_lock lock(mutex_);
        if (queue_.size() >= 128) throw std::runtime_error("Session admission queue is full");
        const auto ticket = next_ticket_++;
        queue_.push_back(ticket);
        const auto remove = [&] {
            const auto position = std::find(queue_.begin(), queue_.end(), ticket);
            queue_.erase(position);
            changed_.notify_all();
        };
        bool ready;
        try {
            ready = changed_.wait_until(lock, stop, std::chrono::steady_clock::now() + timeout, [&] {
                return queue_.front() == ticket && !writer_ && (read || readers_ == 0);
            });
        } catch (...) {
            remove();
            throw;
        }
        remove();
        if (stop.stop_requested()) throw std::runtime_error("Session cancelled");
        if (!ready) throw std::runtime_error("Session admission timed out");
        if (read) ++readers_;
        else writer_ = true;
        ++admissions_;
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
    std::uint64_t next_ticket_ = 0;
    std::size_t readers_ = 0;
    bool writer_ = false;
};

}  // namespace stratadb::relational
