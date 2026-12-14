#include "stratadb/storage/record.hpp"

#include "encoding.hpp"

#include <bit>
#include <limits>
#include <stdexcept>
#include <type_traits>

namespace stratadb::storage {
namespace {

static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559);

enum class FieldTag : std::uint8_t { null, boolean, integer, bigint, real, varchar };

template <typename T>
void append_number(Bytes& bytes, T value) {
    const auto offset = bytes.size();
    bytes.resize(offset + sizeof(T));
    encoding::write(bytes, offset, value);
}

void append_tag(Bytes& bytes, FieldTag tag) {
    bytes.push_back(static_cast<std::byte>(tag));
}

class RecordReader {
public:
    explicit RecordReader(std::span<const std::byte> bytes) : remaining_(bytes) {}

    template <typename T>
    T number() {
        return encoding::read<T>(take(sizeof(T)), 0);
    }

    std::span<const std::byte> take(std::size_t size) {
        if (size > remaining_.size()) {
            throw CorruptionError("Truncated record field");
        }
        const auto result = remaining_.first(size);
        remaining_ = remaining_.subspan(size);
        return result;
    }

    std::size_t remaining() const { return remaining_.size(); }

private:
    std::span<const std::byte> remaining_;
};

Field decode_field(RecordReader& reader) {
    switch (static_cast<FieldTag>(reader.number<std::uint8_t>())) {
    case FieldTag::null:
        return std::monostate{};
    case FieldTag::boolean: {
        const auto value = reader.number<std::uint8_t>();
        if (value > 1) {
            throw CorruptionError("Invalid BOOLEAN value");
        }
        return value == 1;
    }
    case FieldTag::integer:
        return std::bit_cast<std::int32_t>(reader.number<std::uint32_t>());
    case FieldTag::bigint:
        return std::bit_cast<std::int64_t>(reader.number<std::uint64_t>());
    case FieldTag::real:
        return std::bit_cast<double>(reader.number<std::uint64_t>());
    case FieldTag::varchar: {
        const auto bytes = reader.take(reader.number<std::uint32_t>());
        return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    }
    }
    throw CorruptionError("Unknown field tag");
}

}  // namespace

Bytes encode_record(std::span<const Field> fields) {
    if (fields.size() > max_record_size - sizeof(std::uint16_t)) {
        throw std::length_error("Too many fields for a heap record");
    }
    Bytes bytes;
    append_number(bytes, static_cast<std::uint16_t>(fields.size()));
    for (const auto& field : fields) {
        std::visit([&](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, std::monostate>) {
                append_tag(bytes, FieldTag::null);
            } else if constexpr (std::is_same_v<T, bool>) {
                append_tag(bytes, FieldTag::boolean);
                append_number(bytes, static_cast<std::uint8_t>(value));
            } else if constexpr (std::is_same_v<T, std::int32_t>) {
                append_tag(bytes, FieldTag::integer);
                append_number(bytes, std::bit_cast<std::uint32_t>(value));
            } else if constexpr (std::is_same_v<T, std::int64_t>) {
                append_tag(bytes, FieldTag::bigint);
                append_number(bytes, std::bit_cast<std::uint64_t>(value));
            } else if constexpr (std::is_same_v<T, double>) {
                append_tag(bytes, FieldTag::real);
                append_number(bytes, std::bit_cast<std::uint64_t>(value));
            } else {
                if (value.size() > max_record_size) {
                    throw std::length_error("VARCHAR is larger than a heap record");
                }
                append_tag(bytes, FieldTag::varchar);
                append_number(bytes, static_cast<std::uint32_t>(value.size()));
                const auto data = std::as_bytes(std::span(value));
                bytes.insert(bytes.end(), data.begin(), data.end());
            }
        }, field);
        if (bytes.size() > max_record_size) {
            throw std::length_error("Encoded record is larger than a heap record");
        }
    }
    return bytes;
}

std::vector<Field> decode_record(std::span<const std::byte> bytes) {
    if (bytes.size() > max_record_size) {
        throw CorruptionError("Encoded record exceeds heap size limit");
    }
    RecordReader reader(bytes);
    const auto count = reader.number<std::uint16_t>();
    if (count > reader.remaining()) {
        throw CorruptionError("Invalid encoded record field count");
    }
    std::vector<Field> fields;
    fields.reserve(count);
    for (std::uint16_t index = 0; index < count; ++index) {
        fields.push_back(decode_field(reader));
    }
    if (reader.remaining() != 0) {
        throw CorruptionError("Trailing bytes in encoded record");
    }
    return fields;
}

}  // namespace stratadb::storage
