#include "stratadb/relational/session.hpp"

#include "session_scheduler.hpp"

#include <atomic>
#include <mutex>

namespace stratadb::relational {
namespace {
std::atomic<std::uint64_t> next_session{1};
std::atomic<std::uint64_t> next_transaction{1};
}

struct Session::State {
    State(Database& parent, std::chrono::milliseconds timeout)
        : database(parent.impl_, std::make_shared<int>(0)), timeout(timeout), id(next_session++) {
        if (timeout < std::chrono::milliseconds::zero() || timeout > std::chrono::hours(24)) {
            throw std::invalid_argument("Session timeout must be between zero and 24 hours");
        }
    }

    void require_open() const {
        if (kind == SessionTransaction::closed || stop.stop_requested()) {
            throw std::logic_error("Session is closed or cancelled");
        }
    }

    void begin(bool read_only) {
        require_open();
        if (lease) throw std::logic_error("Session already has a transaction");
        auto admitted = database.scheduler().acquire(read_only, timeout, stop.get_token());
        if (read_only) database.open_read_transaction();
        else database.begin();
        lease.emplace(std::move(admitted));
        kind = read_only ? SessionTransaction::read_only : SessionTransaction::write;
        transaction = next_transaction++;
    }

    void release() {
        lease.reset();
        transaction.reset();
        kind = SessionTransaction::idle;
    }

    void finish(bool commit) {
        if (!lease) throw std::logic_error("Session has no active transaction");
        try {
            if (kind == SessionTransaction::read_only) database.close_read_transaction();
            else if (commit) database.commit();
            else database.rollback();
        } catch (...) {
            release();
            kind = SessionTransaction::closed;
            throw;
        }
        release();
    }

    void abort_if_active() {
        if (kind == SessionTransaction::read_only) {
            finish(false);
        } else if (kind == SessionTransaction::write) {
            try {
                database.abort_statement();
            } catch (...) {
                release();
                kind = SessionTransaction::closed;
                throw;
            }
            release();
        }
    }

    Database database;
    std::chrono::milliseconds timeout;
    const std::uint64_t id;
    mutable std::mutex mutex;
    std::stop_source stop;
    std::optional<SessionScheduler::Lease> lease;
    std::optional<std::uint64_t> transaction;
    SessionTransaction kind = SessionTransaction::idle;
};

Session::Session(Database& database, std::chrono::milliseconds timeout)
    : state_(std::make_unique<State>(database, timeout)) {}

Session::~Session() {
    try { close(); } catch (...) { /* Failed rollback is surfaced by close or subsequent database access. */ }
}

SqlResult Session::execute(std::string_view sql, bool force_scan, std::span<const Value> parameters) {
    std::lock_guard lock(state_->mutex);
    state_->require_open();
    SqlMode mode;
    try {
        mode = sql_mode(sql, parameters);
    } catch (...) {
        state_->abort_if_active();
        throw;
    }
    switch (mode) {
    case SqlMode::begin_read: state_->begin(true); return {};
    case SqlMode::begin_write: state_->begin(false); return {};
    case SqlMode::commit: state_->finish(true); return {};
    case SqlMode::rollback: state_->finish(false); return {};
    default: break;
    }
    const bool read = mode == SqlMode::read;
    if (!state_->lease) {
        const auto lease = state_->database.scheduler().acquire(read, state_->timeout, state_->stop.get_token());
        return execute_sql(state_->database, sql, force_scan, parameters, state_->stop.get_token());
    }
    try {
        if (!read && state_->kind == SessionTransaction::read_only) {
            throw std::logic_error("Write requested in read-only transaction");
        }
        return execute_sql(state_->database, sql, force_scan, parameters, state_->stop.get_token());
    } catch (...) {
        state_->abort_if_active();
        throw;
    }
}

void Session::stream(std::string_view sql,
                     const std::function<void(const std::vector<std::string>&)>& columns,
                     const std::function<bool(Row)>& rows, bool force_scan, std::span<const Value> parameters) {
    std::lock_guard lock(state_->mutex);
    state_->require_open();
    const auto stop = state_->stop.get_token();
    if (!state_->lease) {
        const auto lease = state_->database.scheduler().acquire(true, state_->timeout, stop);
        stream_sql(state_->database, sql, columns, rows, force_scan, stop, parameters);
        return;
    }
    try {
        stream_sql(state_->database, sql, columns, rows, force_scan, stop, parameters);
    } catch (...) {
        state_->abort_if_active();
        throw;
    }
}

void Session::begin(bool read_only) {
    std::lock_guard lock(state_->mutex);
    state_->begin(read_only);
}

void Session::commit() {
    std::lock_guard lock(state_->mutex);
    state_->require_open();
    state_->finish(true);
}

void Session::rollback() {
    std::lock_guard lock(state_->mutex);
    state_->require_open();
    state_->finish(false);
}

void Session::close() {
    state_->stop.request_stop();
    std::lock_guard lock(state_->mutex);
    if (state_->lease) state_->finish(false);
    state_->kind = SessionTransaction::closed;
}

void Session::cancel() { close(); }

void Session::request_cancel() noexcept { state_->stop.request_stop(); }

std::uint64_t Session::id() const noexcept { return state_->id; }

std::optional<std::uint64_t> Session::transaction_id() const {
    std::lock_guard lock(state_->mutex);
    return state_->transaction;
}

SessionTransaction Session::state() const {
    std::lock_guard lock(state_->mutex);
    return state_->kind;
}
}  // namespace stratadb::relational
