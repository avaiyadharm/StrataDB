#pragma once

#include "stratadb/relational/sql.hpp"

#include <chrono>
#include <cstdint>

namespace stratadb::relational {

enum class SessionTransaction { idle, read_only, write, closed };

// A session can be handed between threads. Calls on one session are serialized.
class Session {
public:
    explicit Session(Database& database, std::chrono::milliseconds timeout = std::chrono::seconds(5));
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    SqlResult execute(std::string_view sql, bool force_scan = false, std::span<const Value> parameters = {});
    // Return false from the row callback to stop the scan. Callbacks cannot reenter this session.
    void stream(std::string_view sql, const std::function<void(const std::vector<std::string>&)>& columns,
                const std::function<bool(Row)>& rows, bool force_scan = false, std::span<const Value> parameters = {});
    void begin(bool read_only = false);
    void commit();
    void rollback();
    void close();
    void cancel();
    void request_cancel() noexcept;
    std::uint64_t id() const noexcept;
    std::optional<std::uint64_t> transaction_id() const;
    SessionTransaction state() const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

}  // namespace stratadb::relational
