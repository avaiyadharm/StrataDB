#include "stratadb/net/protocol.hpp"

#include <array>
#include <bit>
#include <cerrno>
#include <cmath>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <system_error>
#include <type_traits>
#include <unistd.h>
#include <utility>

namespace stratadb::net {
namespace {

[[noreturn]] void fail(const char* operation) {
    throw std::system_error(errno, std::generic_category(), operation);
}

bool receive_exact(int fd, std::span<std::byte> bytes, bool allow_eof) {
    std::size_t done = 0;
    while (done < bytes.size()) {
        const auto n = ::recv(fd, bytes.data() + done, bytes.size() - done, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            fail("receive TCP frame");
        }
        if (n == 0) {
            if (done == 0 && allow_eof) return false;
            throw ProtocolError("Truncated TCP frame");
        }
        done += static_cast<std::size_t>(n);
    }
    return true;
}

void send_exact(int fd, std::span<const std::byte> bytes) {
    while (!bytes.empty()) {
#ifdef MSG_NOSIGNAL
        constexpr int flags = MSG_NOSIGNAL;
#else
        constexpr int flags = 0;
#endif
        const auto n = ::send(fd, bytes.data(), bytes.size(), flags);
        if (n < 0) {
            if (errno == EINTR) continue;
            fail("send TCP frame");
        }
        if (n == 0) throw ProtocolError("No progress sending TCP frame");
        bytes = bytes.subspan(static_cast<std::size_t>(n));
    }
}

template<class T>
std::array<std::byte, sizeof(T)> big_endian(T value) {
    std::array<std::byte, sizeof(T)> bytes{};
    for (std::size_t i = bytes.size(); i != 0; --i) {
        bytes[i - 1] = static_cast<std::byte>(value & 255u);
        value = static_cast<T>(value >> 8);
    }
    return bytes;
}

template<class T>
T decode_integer(std::span<const std::byte> bytes) {
    std::uint64_t value = 0;
    for (auto byte : bytes) value = (value << 8) | std::to_integer<std::uint64_t>(byte);
    return static_cast<T>(value);
}

constexpr std::size_t header_size = 12;
}  // namespace

void Encoder::append(std::span<const std::byte> bytes) {
    if (bytes.size() > max_frame - bytes_.size()) throw ProtocolError("Frame exceeds 1 MiB");
    bytes_.insert(bytes_.end(), bytes.begin(), bytes.end());
}
void Encoder::u8(std::uint8_t value) { append(big_endian(value)); }
void Encoder::u32(std::uint32_t value) { append(big_endian(value)); }
void Encoder::u64(std::uint64_t value) { append(big_endian(value)); }
void Encoder::string(std::string_view value) {
    if (value.size() > max_frame) throw ProtocolError("String exceeds frame size");
    u32(static_cast<std::uint32_t>(value.size()));
    append(std::as_bytes(std::span(value)));
}

void Encoder::row(std::span<const relational::Value> values) {
    if (values.size() > 1024) throw ProtocolError("Too many values");
    u32(static_cast<std::uint32_t>(values.size()));
    for (const auto& value : values) {
        u8(static_cast<std::uint8_t>(value.index()));
        std::visit([&](const auto& item) {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, bool>) u8(item ? 1 : 0);
            else if constexpr (std::is_same_v<T, std::int32_t>) u32(std::bit_cast<std::uint32_t>(item));
            else if constexpr (std::is_same_v<T, std::int64_t> || std::is_same_v<T, double>) {
                u64(std::bit_cast<std::uint64_t>(item));
            } else if constexpr (std::is_same_v<T, std::string>) string(item);
        }, value);
    }
}

void Encoder::columns(std::span<const std::string> names) {
    if (names.size() > 1024) throw ProtocolError("Too many column names");
    u32(static_cast<std::uint32_t>(names.size()));
    for (const auto& name : names) string(name);
}

void Encoder::plan(const relational::Plan& value) {
    const auto count = [&](std::optional<std::size_t> n) {
        u8(n.has_value());
        if (n) u64(*n);
    };
    const auto estimate = [&](std::optional<double> n) {
        u8(n.has_value());
        if (n) u64(std::bit_cast<std::uint64_t>(*n));
    };
    u8(static_cast<std::uint8_t>(value.access));
    string(value.table);
    string(value.index);
    u8(value.range.has_value());
    if (value.range) {
        string(value.range->column);
        u64(std::bit_cast<std::uint64_t>(value.range->low));
        u64(std::bit_cast<std::uint64_t>(value.range->high));
    }
    estimate(value.estimated_table_rows);
    estimate(value.estimated_access_rows);
    estimate(value.estimated_cost);
    if (value.steps.size() > 1024) throw ProtocolError("Too many plan steps");
    u32(static_cast<std::uint32_t>(value.steps.size()));
    for (const auto& step : value.steps) {
        string(step.operation);
        string(step.relation);
        count(step.input_rows);
        count(step.output_rows);
    }
    u8(value.actual.has_value());
    if (value.actual) {
        const auto& metrics = *value.actual;
        u64(metrics.scanned);
        u64(metrics.matched);
        u64(metrics.emitted);
        u64(metrics.join_candidates);
        u64(metrics.memory_bytes);
        u64(metrics.elapsed_microseconds);
    }
}

std::span<const std::byte> Decoder::take(std::size_t size) {
    if (size > bytes_.size()) throw ProtocolError("Incomplete frame payload");
    const auto result = bytes_.first(size);
    bytes_ = bytes_.subspan(size);
    return result;
}

std::uint8_t Decoder::u8() { return decode_integer<std::uint8_t>(take(1)); }
std::uint32_t Decoder::u32() { return decode_integer<std::uint32_t>(take(4)); }
std::uint64_t Decoder::u64() { return decode_integer<std::uint64_t>(take(8)); }

std::string Decoder::string() {
    const auto bytes = take(u32());
    if (bytes.empty()) return {};
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

relational::Row Decoder::row(std::size_t maximum) {
    const auto count = u32();
    if (count > maximum) throw ProtocolError("Too many values");
    relational::Row values;
    values.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        switch (u8()) {
        case 0: values.emplace_back(); break;
        case 1: {
            const auto value = u8();
            if (value > 1) throw ProtocolError("Invalid Boolean");
            values.emplace_back(value == 1);
            break;
        }
        case 2: values.emplace_back(std::bit_cast<std::int32_t>(u32())); break;
        case 3: values.emplace_back(std::bit_cast<std::int64_t>(u64())); break;
        case 4: {
            const auto value = std::bit_cast<double>(u64());
            if (!std::isfinite(value)) throw ProtocolError("Non-finite real value");
            values.emplace_back(value);
            break;
        }
        case 5: values.emplace_back(string()); break;
        default: throw ProtocolError("Unknown value type");
        }
    }
    return values;
}

std::vector<std::string> Decoder::columns() {
    const auto size = u32();
    if (size > 1024) throw ProtocolError("Too many column names");
    std::vector<std::string> names;
    names.reserve(size);
    for (std::uint32_t i = 0; i < size; ++i) names.push_back(string());
    return names;
}

relational::Plan Decoder::plan() {
    using namespace relational;
    const auto present = [&] {
        const auto flag = u8();
        if (flag > 1) throw ProtocolError("Invalid plan flag");
        return flag == 1;
    };
    const auto count = [&]() -> std::optional<std::size_t> {
        if (!present()) return {};
        return u64();
    };
    const auto estimate = [&]() -> std::optional<double> {
        if (!present()) return {};
        const auto value = std::bit_cast<double>(u64());
        if (!std::isfinite(value) || value < 0) throw ProtocolError("Invalid plan estimate");
        return value;
    };
    const auto access = u8();
    if (access > static_cast<std::uint8_t>(Access::hash_join)) throw ProtocolError("Invalid plan access path");
    auto table = string();
    auto index = string();
    Plan result(static_cast<Access>(access), std::move(table), std::move(index));
    if (present()) result.range = IntegerRange{string(), std::bit_cast<std::int64_t>(u64()),
                                               std::bit_cast<std::int64_t>(u64())};
    result.estimated_table_rows = estimate();
    result.estimated_access_rows = estimate();
    result.estimated_cost = estimate();
    const auto size = u32();
    if (size > 1024) throw ProtocolError("Too many plan steps");
    result.steps.reserve(size);
    for (std::uint32_t i = 0; i < size; ++i) result.steps.push_back({string(), string(), count(), count()});
    if (present()) result.actual = ExecutionMetrics{u64(), u64(), u64(), u64(), u64(), u64()};
    return result;
}

void Decoder::end() const {
    if (!bytes_.empty()) throw ProtocolError("Trailing frame payload");
}

Socket::~Socket() { if (fd_ >= 0) ::close(fd_); }
Socket::Socket(Socket&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
Socket& Socket::operator=(Socket&& other) noexcept {
    if (this != &other) {
        if (fd_ >= 0) ::close(fd_);
        fd_ = std::exchange(other.fd_, -1);
    }
    return *this;
}

void configure_connection(int fd) {
    const int flags = ::fcntl(fd, F_GETFL);
    if (flags < 0 || ::fcntl(fd, F_SETFL, flags & ~O_NONBLOCK) != 0 ||
        ::fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) fail("configure TCP descriptor");
    const int enable = 1;
    if (::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &enable, sizeof(enable)) != 0) fail("set TCP_NODELAY");
    const timeval timeout{30, 0};
    if (::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) != 0 ||
        ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) != 0) fail("set TCP timeouts");
#ifdef SO_NOSIGPIPE
    if (::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &enable, sizeof(enable)) != 0) fail("set TCP signal option");
#endif
}

Socket connect_local(std::uint16_t port) {
    Socket socket(::socket(AF_INET, SOCK_STREAM, 0));
    if (socket.get() < 0) fail("create TCP client");
    configure_connection(socket.get());
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::connect(socket.get(), reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        fail("connect to StrataDB");
    }
    return socket;
}

std::optional<Frame> receive(int fd) {
    std::array<std::byte, header_size> header{};
    if (!receive_exact(fd, header, true)) return {};
    Decoder in(header);
    if (in.u8() != version) throw ProtocolError("Unsupported protocol version");
    const auto type = static_cast<Message>(in.u8());
    if (in.u8() != 0 || in.u8() != 0) throw ProtocolError("Unsupported frame flags");
    const auto request = in.u32();
    const auto size = in.u32();
    if (request == 0 || size > max_frame) throw ProtocolError("Invalid frame header");
    Frame frame{type, request, storage::Bytes(size)};
    receive_exact(fd, frame.payload, false);
    return frame;
}

std::size_t send(int fd, const Frame& frame) {
    if (frame.payload.size() > max_frame || frame.request == 0) throw ProtocolError("Invalid outgoing frame");
    Encoder head;
    head.u8(version);
    head.u8(static_cast<std::uint8_t>(frame.type));
    head.u8(0);
    head.u8(0);
    head.u32(frame.request);
    head.u32(static_cast<std::uint32_t>(frame.payload.size()));
    send_exact(fd, std::move(head).take());
    send_exact(fd, frame.payload);
    return header_size + frame.payload.size();
}
}  // namespace stratadb::net
