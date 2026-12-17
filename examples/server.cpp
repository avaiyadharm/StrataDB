#include "stratadb/net/protocol.hpp"
#include "stratadb/relational/session.hpp"

#include "stratadb/storage/disk_manager.hpp"

#include <array>
#include <algorithm>
#include <cstdlib>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <deque>
#include <fcntl.h>
#include <iostream>
#include <limits>
#include <mutex>
#include <netinet/in.h>
#include <poll.h>
#include <set>
#include <sys/socket.h>
#include <system_error>
#include <thread>
#include <unistd.h>

namespace {
using namespace stratadb;
using namespace stratadb::net;
using namespace stratadb::relational;

static_assert(std::atomic<int>::is_always_lock_free);
std::atomic<int> signal_fd{-1};
void signal_handler(int) {
    const int saved = errno;
    const char byte = 'q';
    const auto fd = signal_fd.load(std::memory_order_relaxed);
    if (fd >= 0) ::write(fd, &byte, 1);
    errno = saved;
}

[[noreturn]] void fail(const char* operation) {
    throw std::system_error(errno, std::generic_category(), operation);
}

class RedoHistory final : public storage::DiskIo {
    struct Event {
        std::string_view name;
        std::int64_t elapsed_ms;
    };
    std::mutex mutex_;
    std::array<Event, 128> events_{};
    std::uint64_t sequence_ = 0;
    const std::chrono::steady_clock::time_point started_ = std::chrono::steady_clock::now();
public:
    Database::Inspection recovery{{"event", "bytes", "pages", "elapsed_us"}, {}};
    std::chrono::steady_clock::time_point recovery_start{};
    void recovery_event(std::string_view event, std::uint64_t bytes, std::uint64_t pages) override {
        const auto now = std::chrono::steady_clock::now();
        if (event == "started") recovery_start = now;
        if (event == "failed" || event == "corruption")
            std::cerr << "Startup recovery " << event << std::endl;
        recovery.rows.push_back({std::string(event), static_cast<std::int64_t>(bytes),
            static_cast<std::int64_t>(pages),
            std::chrono::duration_cast<std::chrono::microseconds>(now - recovery_start).count()});
    }
    Database::Inspection replay(std::uint32_t offset, std::uint32_t limit) const {
        Database::Inspection out{recovery.columns, {}};
        for (std::size_t i = offset; i < recovery.rows.size() && out.rows.size() < limit; ++i)
            out.rows.push_back(recovery.rows[i]);
        return out;
    }
    void transaction_event(std::string_view event) override {
#ifdef STRATADB_RECOVERY_TESTS
        const auto point = std::getenv("STRATADB_TEST_REDO_CRASH");
        if (point && event == point && (event == "after_wal_publish" || event == "after_data_page"))
            ::_exit(87);
#endif
        // Keep only static engine labels. Never retain caller buffers or SQL.
        for (const auto label : {"before_wal_write", "after_wal_publish", "after_data_sync",
                                 "redo_replay_begin", "redo_replay_complete", "checkpoint_complete"}) {
            if (event != label) continue;
            std::lock_guard lock(mutex_);
            const auto age = std::chrono::steady_clock::now() - started_;
            events_[sequence_++ % events_.size()] = {label, std::chrono::duration_cast<std::chrono::milliseconds>(age).count()};
            return;
        }
    }

    Database::Inspection inspect(std::uint32_t offset, std::uint32_t limit) {
        std::lock_guard lock(mutex_);
        Database::Inspection result{{"sequence", "elapsed_ms", "event"}, {}};
        const auto count = std::min<std::uint64_t>(sequence_, events_.size());
        for (std::uint64_t i = offset; i < count && result.rows.size() < limit; ++i) {
            const auto number = sequence_ - i;
            const auto& event = events_[(number - 1) % events_.size()];
            result.rows.push_back({static_cast<std::int64_t>(number), event.elapsed_ms, std::string(event.name)});
        }
        return result;
    }
};

struct Telemetry {
    std::shared_ptr<RedoHistory> history = std::make_shared<RedoHistory>();
    std::atomic<std::uint64_t> connections{0};
    std::atomic<std::uint64_t> active{0};
    std::atomic<std::uint64_t> refused{0};
    std::atomic<std::uint64_t> requests{0};
    std::atomic<std::uint64_t> errors{0};
    std::atomic<std::uint64_t> rows{0};
    std::atomic<std::uint64_t> sent{0};
    std::atomic<std::uint64_t> query_microseconds{0};
};

Encoder metric_columns() {
    Encoder out;
    out.columns(std::vector<std::string>{"connections", "active", "refused", "requests", "errors",
                                        "rows", "bytes_sent", "query_microseconds", "waiting_sessions"});
    return out;
}

void send_response(int fd, Message kind, std::uint32_t request, Encoder out, Telemetry& telemetry) {
    telemetry.sent += net::send(fd, {kind, request, std::move(out).take()});
}

void send_error(int fd, std::uint32_t request, Error code, std::string_view message,
                Telemetry& telemetry, std::size_t offset = std::numeric_limits<std::uint32_t>::max()) {
    ++telemetry.errors;
    Encoder out;
    out.u8(static_cast<std::uint8_t>(code));
    out.u32(static_cast<std::uint32_t>(offset));
    out.string(message.substr(0, 4096));
    send_response(fd, Message::error, request, std::move(out), telemetry);
}

void watch_disconnect(int fd, Session& session, std::atomic<bool>& executing, std::stop_token stop) {
    using namespace std::chrono_literals;
    while (!stop.stop_requested()) {
        if (executing.load()) {
            pollfd descriptor{fd, POLLIN, 0};
            const auto count = ::poll(&descriptor, 1, 20);
            if (count > 0) {
                const auto events = descriptor.revents;
                std::byte byte{};
                if ((events & (POLLHUP | POLLERR | POLLNVAL)) ||
                    ((events & POLLIN) && ::recv(fd, &byte, 1, MSG_PEEK | MSG_DONTWAIT) == 0)) {
                    session.request_cancel();
                    return;
                }
            }
        }
        std::this_thread::sleep_for(20ms);
    }
}

void serve(Database& database, int fd, Telemetry& telemetry) {
    configure_connection(fd);
    Session session(database);
    std::atomic<bool> executing{false};
    std::jthread watcher([&](std::stop_token stop) { watch_disconnect(fd, session, executing, stop); });
    while (const auto frame = receive(fd)) {
        const auto started = std::chrono::steady_clock::now();
        const auto request = frame->request;
        ++telemetry.requests;
        executing = true;
        try {
            Decoder in(frame->payload);
            std::size_t affected = 0;
            const auto send_columns = [&](const std::vector<std::string>& names) {
                Encoder out;
                out.columns(names);
                send_response(fd, Message::columns, request, std::move(out), telemetry);
            };
            const auto send_row = [&](Row row) {
                Encoder out;
                out.row(row);
                send_response(fd, Message::row, request, std::move(out), telemetry);
                ++telemetry.rows;
                return true;
            };
            if (frame->type == Message::inspect) {
                const auto view = in.string();
                const auto args = in.row(3);
                in.end();
                if (args.size() != 3 || !std::holds_alternative<std::string>(args[0]) ||
                    !std::holds_alternative<std::int64_t>(args[1]) || !std::holds_alternative<std::int64_t>(args[2])) {
                    throw ProtocolError("Expected index name, offset and limit");
                }
                const auto offset = std::get<std::int64_t>(args[1]);
                const auto limit = std::get<std::int64_t>(args[2]);
                if (offset < 0 || offset > UINT32_MAX || limit < 1 || limit > 64) {
                    throw ProtocolError("Invalid inspection bounds");
                }
                const auto first = static_cast<std::uint32_t>(offset);
                const auto count = static_cast<std::uint32_t>(limit);
                auto result = view == "recovery" ? telemetry.history->replay(first, count) :
                    view == "redo" ? telemetry.history->inspect(first, count) :
                    database.inspect(view, std::get<std::string>(args[0]), first, count);
                send_columns(result.columns);
                for (auto& row : result.rows) send_row(std::move(row));
            } else if (frame->type == Message::telemetry) {
                in.end();
                send_response(fd, Message::columns, request, metric_columns(), telemetry);
                const auto number = [](const auto& counter) { return static_cast<std::int64_t>(counter.load()); };
                send_row({number(telemetry.connections), number(telemetry.active), number(telemetry.refused),
                          number(telemetry.requests), number(telemetry.errors), number(telemetry.rows),
                          number(telemetry.sent), number(telemetry.query_microseconds),
                          static_cast<std::int64_t>(database.waiting_sessions())});
            } else {
                if (frame->type != Message::execute && frame->type != Message::stream) {
                    throw ProtocolError("Unknown request type");
                }
                const auto sql = in.string();
                const auto parameters = in.row(256);
                in.end();
                if (frame->type == Message::stream) session.stream(sql, send_columns, send_row, false, parameters);
                else {
                    auto result = session.execute(sql, false, parameters);
                    if (!result.columns.empty()) send_columns(result.columns);
                    for (auto& row : result.rows) send_row(std::move(row));
                    if (result.plan) {
                        Encoder plan;
                        plan.plan(*result.plan);
                        send_response(fd, Message::plan, request, std::move(plan), telemetry);
                    }
                    affected = result.affected;
                }
            }
            Encoder end;
            end.u64(affected);
            send_response(fd, Message::complete, request, std::move(end), telemetry);
        } catch (const ProtocolError& error) {
            send_error(fd, request, Error::protocol, error.what(), telemetry);
            return;
        } catch (const SqlError& error) {
            send_error(fd, request, Error::sql, error.what(), telemetry, error.offset());
        } catch (const std::invalid_argument& error) {
            send_error(fd, request, Error::constraint, error.what(), telemetry);
        } catch (const std::logic_error& error) {
            send_error(fd, request, Error::session, error.what(), telemetry);
        } catch (const std::exception& error) {
            send_error(fd, request, Error::engine, error.what(), telemetry);
        }
        executing = false;
        telemetry.query_microseconds += static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - started).count());
    }
}

class Workers {
public:
    Workers(Database& database, Telemetry& telemetry, unsigned count)
        : database_(database), telemetry_(telemetry) {
        for (unsigned i = 0; i < count; ++i) {
            workers_.emplace_back([&](std::stop_token stop) { run(stop); });
        }
    }
    ~Workers() {
        {
            std::lock_guard lock(mutex_);
            for (auto& worker : workers_) worker.request_stop();
            queue_.clear();
            for (const auto fd : active_) ::shutdown(fd, SHUT_RDWR);
        }
        workers_.clear();
    }

    void accept(Socket socket) {
        std::lock_guard lock(mutex_);
        if (queue_.size() >= 64) { ++telemetry_.refused; return; }
        queue_.push_back(std::move(socket));
        ++telemetry_.connections;
        changed_.notify_one();
    }

private:
    void run(std::stop_token stop) {
        for (;;) {
            Socket socket;
            {
                std::unique_lock lock(mutex_);
                changed_.wait(lock, stop, [&] { return !queue_.empty(); });
                if (stop.stop_requested()) return;
                socket = std::move(queue_.front());
                queue_.pop_front();
                active_.insert(socket.get());
                ++telemetry_.active;
            }
            try { serve(database_, socket.get(), telemetry_); }
            catch (const std::exception& error) {
                ++telemetry_.errors;
                std::lock_guard lock(mutex_);
                std::cerr << "Connection ended: " << error.what() << '\n';
            }
            {
                std::lock_guard lock(mutex_);
                active_.erase(socket.get());
                --telemetry_.active;
            }
        }
    }

    Database& database_;
    Telemetry& telemetry_;
    std::mutex mutex_;
    std::condition_variable_any changed_;
    std::deque<Socket> queue_;
    std::set<int> active_;
    std::vector<std::jthread> workers_;
};

unsigned number(std::string_view input, unsigned maximum) {
    unsigned value = 0;
    const auto end = input.data() + input.size();
    const auto [ptr, error] = std::from_chars(input.data(), end, value);
    if (ptr != end || error != std::errc{} || value > maximum) throw std::invalid_argument("Invalid numeric option");
    return value;
}

void run(Database& database, unsigned port, unsigned count, Telemetry& telemetry) {
    Socket listener(::socket(AF_INET, SOCK_STREAM, 0));
    if (listener.get() < 0) fail("create TCP listener");
    const int reuse = 1;
    if (::setsockopt(listener.get(), SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) != 0 ||
        ::fcntl(listener.get(), F_SETFL, O_NONBLOCK) != 0 ||
        ::fcntl(listener.get(), F_SETFD, FD_CLOEXEC) != 0) fail("configure TCP listener");
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<std::uint16_t>(port));
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::bind(listener.get(), reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 ||
        ::listen(listener.get(), 64) != 0) fail("bind or listen on loopback");
    socklen_t length = sizeof(address);
    if (::getsockname(listener.get(), reinterpret_cast<sockaddr*>(&address), &length) != 0) fail("get listener port");

    int pipe_fds[2];
    if (::pipe(pipe_fds) != 0) fail("create shutdown pipe");
    Socket pipe_read(pipe_fds[0]), pipe_write(pipe_fds[1]);
    if (::fcntl(pipe_write.get(), F_SETFL, O_NONBLOCK) != 0) fail("configure shutdown pipe");
    signal_fd = pipe_write.get();
    struct sigaction handler {};
    handler.sa_handler = signal_handler;
    sigemptyset(&handler.sa_mask);
    if (::sigaction(SIGTERM, &handler, nullptr) != 0 || ::sigaction(SIGINT, &handler, nullptr) != 0) {
        fail("install shutdown signal handlers");
    }
    Workers workers(database, telemetry, count);
    std::cout << "READY " << ntohs(address.sin_port) << std::endl;
    pollfd sockets[] = {{listener.get(), POLLIN, 0}, {pipe_read.get(), POLLIN, 0}};
    for (;;) {
        if (::poll(sockets, 2, -1) < 0) {
            if (errno == EINTR) continue;
            fail("wait for TCP connections");
        }
        if (sockets[1].revents) break;
        if (!(sockets[0].revents & POLLIN)) throw std::runtime_error("TCP listener unavailable");
        const int fd = ::accept(listener.get(), nullptr, nullptr);
        if (fd < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR || errno == ECONNABORTED) continue;
            fail("accept TCP connection");
        }
        workers.accept(Socket(fd));
    }
    signal_fd = -1;
}
}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc < 2 || argc > 4) throw std::invalid_argument("Usage: stratadb_server DATABASE [PORT [WORKERS]]");
        const auto port = argc >= 3 ? number(argv[2], 65535) : 7432;
        const auto workers = argc == 4 ? number(argv[3], 64) : 8;
        if (workers == 0) throw std::invalid_argument("At least one worker is required");
        Telemetry telemetry;
        Database database(argv[1], 64, telemetry.history);
        run(database, port, workers, telemetry);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
