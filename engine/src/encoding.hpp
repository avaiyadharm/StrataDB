#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace stratadb::storage::encoding {

template <typename T>
T read(std::span<const std::byte> bytes, std::size_t offset) {
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        value |= std::to_integer<std::uint64_t>(bytes[offset + i]) << (i * 8);
    }
    return static_cast<T>(value);
}

template <typename T>
void write(std::span<std::byte> bytes, std::size_t offset, T value) {
    const auto bits = static_cast<std::uint64_t>(value);
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        bytes[offset + i] = static_cast<std::byte>((bits >> (i * 8)) & 0xff);
    }
}

}  // namespace stratadb::storage::encoding
