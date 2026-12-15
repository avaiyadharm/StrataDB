#pragma once

#include <algorithm>
#include <array>
#include <span>
#include <shared_mutex>
#include <stdexcept>

namespace stratadb::relational {

// Nested API calls reuse the outer statement's catalog lock.
class CatalogMutex {
public:
    void lock() { acquire(false); }
    void lock_shared() { acquire(true); }
    void unlock() noexcept { release(); }
    void unlock_shared() noexcept { release(); }

private:
    struct Hold {
        const CatalogMutex* mutex;
        bool shared;
        unsigned depth;
    };

    void acquire(bool shared) {
        const auto active = std::span(holds_).first(held_);
        const auto found = std::ranges::find(active, this, &Hold::mutex);
        if (found != active.end()) {
            if (found->shared && !shared) throw std::logic_error("Cannot upgrade a catalog read lock");
            ++found->depth;
            return;
        }
        if (held_ == holds_.size()) throw std::logic_error("Too many nested catalog locks");
        if (shared) mutex_.lock_shared();
        else mutex_.lock();
        holds_[held_++] = {this, shared, 1};
    }

    void release() noexcept {
        const auto found = std::ranges::find(std::span(holds_).first(held_), this, &Hold::mutex);
        if (--found->depth != 0) return;
        const bool shared = found->shared;
        *found = holds_[--held_];
        if (shared) mutex_.unlock_shared();
        else mutex_.unlock();
    }

    inline static thread_local std::array<Hold, 64> holds_{};
    inline static thread_local std::size_t held_ = 0;
    std::shared_mutex mutex_;
};

}  // namespace stratadb::relational
