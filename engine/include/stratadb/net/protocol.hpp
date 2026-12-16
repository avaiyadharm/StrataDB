#pragma once

#include "stratadb/relational/database.hpp"

#include <optional>
#include <stdexcept>

namespace stratadb::net {

inline constexpr std::size_t max_frame = 1024 * 1024;
inline constexpr std::uint8_t version = 1;

enum class Message : std::uint8_t { execute = 1, stream = 2, telemetry = 3, inspect = 4,
                                    columns = 16, row = 17, complete = 18, error = 19, plan = 20 };
enum class Error : std::uint8_t { protocol = 1, sql = 2, constraint = 3, session = 4, engine = 5 };

class ProtocolError : public std::runtime_error { using std::runtime_error::runtime_error; };

struct Frame {
    Message type;
    std::uint32_t request;
    storage::Bytes payload;
};

class Encoder {
public:
    void u8(std::uint8_t value);
    void u32(std::uint32_t value);
    void u64(std::uint64_t value);
    void string(std::string_view value);
    void row(std::span<const relational::Value> values);
    void columns(std::span<const std::string> names);
    void plan(const relational::Plan& value);
    storage::Bytes take() && { return std::move(bytes_); }
private:
    void append(std::span<const std::byte> bytes);
    storage::Bytes bytes_;
};

class Decoder {
public:
    explicit Decoder(std::span<const std::byte> bytes) : bytes_(bytes) {}
    std::uint8_t u8();
    std::uint32_t u32();
    std::uint64_t u64();
    std::string string();
    relational::Row row(std::size_t maximum = 1024);
    std::vector<std::string> columns();
    relational::Plan plan();
    void end() const;
private:
    std::span<const std::byte> take(std::size_t size);
    std::span<const std::byte> bytes_;
};

class Socket {
public:
    explicit Socket(int fd = -1) : fd_(fd) {}
    ~Socket();
    Socket(Socket&& other) noexcept;
    Socket& operator=(Socket&& other) noexcept;
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    int get() const noexcept { return fd_; }
private:
    int fd_;
};

void configure_connection(int fd);
Socket connect_local(std::uint16_t port);
std::optional<Frame> receive(int fd);
std::size_t send(int fd, const Frame& frame);

}  // namespace stratadb::net
