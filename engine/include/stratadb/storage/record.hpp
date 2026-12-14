#pragma once

#include "stratadb/storage/page.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace stratadb::storage {

using Field = std::variant<std::monostate, bool, std::int32_t, std::int64_t, double, std::string>;

Bytes encode_record(std::span<const Field> fields);
std::vector<Field> decode_record(std::span<const std::byte> bytes);

}  // namespace stratadb::storage
