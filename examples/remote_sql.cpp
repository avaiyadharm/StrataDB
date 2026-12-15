#include "stratadb/net/protocol.hpp"

#include <charconv>
#include <iostream>
#include <iomanip>
#include <limits>
#include <utility>

namespace {
using namespace stratadb::net;
using stratadb::relational::Value;

void print(const Value& value) {
    std::visit([](const auto& item) {
        using T = std::decay_t<decltype(item)>;
        if constexpr (std::is_same_v<T, std::monostate>) std::cout << "NULL";
        else if constexpr (std::is_same_v<T, bool>) std::cout << (item ? "true" : "false");
        else if constexpr (std::is_same_v<T, double>) std::cout << std::setprecision(17) << item;
        else std::cout << item;
    }, value);
}

template<class Items>
void line(const Items& items) {
    bool first = true;
    for (const auto& item : items) {
        if (!std::exchange(first, false)) std::cout << '\t';
        print(item);
    }
    std::cout << '\n';
}

bool request(int fd, std::string_view sql, std::uint32_t id) {
    Encoder out;
    out.string(sql);
    out.row({});
    send(fd, {Message::execute, id, std::move(out).take()});
    bool has_rows = false;
    while (const auto frame = receive(fd)) {
        if (frame->request != id) throw ProtocolError("Wrong response request ID");
        Decoder data(frame->payload);
        switch (frame->type) {
        case Message::columns: line(data.columns()); has_rows = true; break;
        case Message::row: line(data.row()); break;
        case Message::plan: std::cout << explain_text(data.plan()) << '\n'; has_rows = true; break;
        case Message::complete: {
            const auto affected = data.u64();
            data.end();
            if (!has_rows) std::cout << "OK " << affected << '\n';
            return true;
        }
        case Message::error: {
            const auto code = data.u8();
            const auto offset = data.u32();
            std::cerr << "Error " << static_cast<unsigned>(code);
            if (offset != std::numeric_limits<std::uint32_t>::max()) std::cerr << " at SQL byte " << offset;
            std::cerr << ' ' << data.string() << '\n';
            data.end();
            return false;
        }
        default: throw ProtocolError("Unexpected response");
        }
        data.end();
    }
    throw ProtocolError("Connection closed before response ended");
}
}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc < 2 || argc > 3) throw std::invalid_argument("Usage: stratadb_remote PORT [SQL]");
        const std::string_view text(argv[1]);
        unsigned port = 0;
        const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), port);
        if (ec != std::errc{} || end != text.data() + text.size() || port == 0 || port > 65535) {
            throw std::invalid_argument("Invalid port");
        }
        const auto socket = connect_local(static_cast<std::uint16_t>(port));
        if (argc == 3) return request(socket.get(), argv[2], 1) ? 0 : 1;
        std::string statement;
        bool quoted = false;
        bool failed = false;
        std::uint32_t id = 1;
        const auto execute = [&] {
            if (statement.find_first_not_of(" \t\r\n;") != std::string::npos) {
                if (!request(socket.get(), statement, id++)) failed = true;
            }
            statement.clear();
        };
        char c;
        while (std::cin.get(c)) {
            if (statement.size() >= max_frame - 8) throw std::length_error("SQL exceeds frame budget");
            statement.push_back(c);
            if (c == '\'') quoted = !quoted;
            if (c == ';' && !quoted) execute();
        }
        if (!std::cin.eof()) throw std::runtime_error("Cannot read SQL input");
        execute();
        return failed ? 1 : 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
