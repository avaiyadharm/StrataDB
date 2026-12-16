#include "stratadb/raft/database_machine.hpp"
#include "stratadb/raft/file_storage.hpp"
#include "stratadb/relational/sql.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace stratadb::raft {
namespace {

using namespace relational;

constexpr std::int32_t version = 1;
constexpr std::int32_t batch_version = 2;
constexpr std::size_t batch_payload_limit = 1800;
constexpr std::uint32_t max_value = 1024;

bool letter(char c) { return (c >= 'a' && c <= 'z') || c == '_'; }

void validate_mutation(const Mutation& mutation) {
    if (mutation.table.empty() || mutation.table.size() > 63 || !letter(mutation.table.front()) ||
        !std::ranges::all_of(mutation.table, [](char c) { return letter(c) || (c >= '0' && c <= '9'); })) {
        throw std::invalid_argument("Invalid replicated table identifier");
    }
    switch (mutation.kind) {
    case MutationKind::create_table:
        if (mutation.key != 0 || !mutation.value.empty()) throw std::invalid_argument("Invalid replicated CREATE");
        break;
    case MutationKind::erase:
        if (!mutation.value.empty()) throw std::invalid_argument("Invalid replicated DELETE");
        break;
    case MutationKind::insert: case MutationKind::update:
        if (mutation.value.size() > max_value) throw std::invalid_argument("Replicated value exceeds size limit");
        break;
    default: throw std::invalid_argument("Unknown replicated mutation");
    }
}

Mutation decode_mutation(std::string_view payload) {
    if (payload.size() > max_command) throw std::invalid_argument("Replicated command exceeds size limit");
    const auto fields = storage::decode_record(std::as_bytes(std::span(payload)));
    if (fields.size() != 5 || fields[0] != Value{version}) {
        throw std::invalid_argument("Unsupported replicated command format");
    }
    Mutation result{static_cast<MutationKind>(std::get<std::int32_t>(fields[1])),
                    std::get<std::string>(fields[2]), std::get<std::int64_t>(fields[3]),
                    std::get<std::string>(fields[4])};
    validate_mutation(result);
    return result;
}

void validate_batch(std::string_view client, std::int64_t sequence, std::size_t size) {
    if (client.empty() || client.size() > 64 || sequence <= 0 || !size || size > sql_batch_limit ||
        !std::ranges::all_of(client, [](char c) {
            return letter(c) || (c >= '0' && c <= '9') || c == '-';
        })) throw std::invalid_argument("Invalid replicated batch identity or statement count");
}

bool fixed_schema(const TableInfo& table) {
    const auto& cols = table.columns;
    return cols.size() == 2 && cols[0].name == "id" && cols[0].type == Type::bigint && cols[0].primary &&
        cols[1].name == "value" && cols[1].type == Type::varchar && cols[1].length == max_value &&
        !cols[1].nullable;
}

std::string encode_fields(std::span<const Value> fields) {
    const auto bytes = storage::encode_record(fields);
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

}  // namespace

std::string encode_mutation(const Mutation& mutation) {
    validate_mutation(mutation);
    const auto bytes = storage::encode_record(relational::Row{
        version, static_cast<std::int32_t>(mutation.kind), mutation.table, mutation.key, mutation.value});
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

std::string encode_sql_batch(std::string_view client, std::int64_t sequence, std::span<const Row> operations) {
    validate_batch(client, sequence, operations.size());
    Row fields{batch_version, std::string(client), sequence};
    for (const auto& operation : operations) fields.emplace_back(encode_fields(operation));
    auto payload = encode_fields(fields);
    if (payload.size() > batch_payload_limit) throw std::length_error("Canonical batch exceeds 1800 bytes");
    return payload;
}

DatabaseMachine::DatabaseMachine(const std::filesystem::path& path, std::shared_ptr<storage::DiskIo> io,
                                 std::string_view cluster_uuid, NodeId node)
    : database_(path, 64, std::move(io)), cluster_uuid_(cluster_uuid), node_(node) {
    if (!cluster_uuid.empty()) {
        validate_cluster_uuid(cluster_uuid);
        if (!node) throw std::invalid_argument("Replica database node must be nonzero");
    }
    database_.bind_replica_identity(cluster_uuid, node);
    if (applied() == 0 && !database_.tables().empty()) {
        throw std::invalid_argument("Replica initialization requires an empty relational database");
    }
}

Index DatabaseMachine::applied() const { return database_.replica_applied_index(); }

std::vector<relational::Row> DatabaseMachine::inspect_rows(std::string_view table, std::size_t limit) const {
    if (!fixed_schema(database_.table(table))) throw std::invalid_argument("Use a SQL read for this schema");
    std::vector<Row> rows;
    if (limit == 0) return rows;
    database_.scan(std::string(table), {}, true, [&](Row row) {
        rows.push_back(std::move(row));
        return rows.size() < limit;
    });
    std::ranges::sort(rows, {}, [](const Row& row) { return std::get<std::int64_t>(row.front()); });
    return rows;
}

std::vector<relational::IndexInfo> DatabaseMachine::inspect_indexes(std::string_view table) const {
    return database_.indexes(table);
}

void DatabaseMachine::validate() const { database_.validate(); }

QueryPreview DatabaseMachine::inspect_sql(std::string_view sql, std::span<const Value> parameters) {
    QueryPreview result;
    std::size_t bytes = 0;
    constexpr std::size_t row_limit = 64;
    constexpr std::size_t byte_limit = 128 * 1024;
    stream_sql(database_, sql, [&](const auto& columns) { result.columns = columns; }, [&](Row row) {
        bytes += 4 + row.size() * 9;
        for (const auto& value : row) {
            if (const auto* string = std::get_if<std::string>(&value)) bytes += string->size();
        }
        if (result.rows.size() == row_limit || bytes > byte_limit) {
            result.truncated = true;
            return false;
        }
        result.rows.push_back(std::move(row));
        return true;
    }, false, {}, parameters);
    return result;
}

ApplyResult DatabaseMachine::apply_batch(Index index, const Row& fields, const std::string& payload) {
    if (fields.size() < 4 || payload.size() > batch_payload_limit) throw std::logic_error("Invalid durable batch");
    const auto& client = std::get<std::string>(fields[1]);
    const auto sequence = std::get<std::int64_t>(fields[2]);
    validate_batch(client, sequence, fields.size() - 3);
    const auto receipt = database_.replica_receipt(client);
    const auto last = receipt ? receipt->sequence : 0;
    const auto mark = [&](ApplyResult result) {
        database_.statement([&] { database_.advance_replica_index(index); });
        return result;
    };
    if (sequence < last) return mark(ApplyResult::stale);
    if (sequence == last) {
        if (receipt->command != payload) return mark(ApplyResult::conflict);
        return mark(receipt->accepted ? ApplyResult::applied : ApplyResult::rejected);
    }
    if (sequence - last != 1) return mark(ApplyResult::gap);
    if (!receipt && database_.replica_receipts_full()) return mark(ApplyResult::full);

    std::vector<Row> operations;
    for (std::size_t i = 3; i < fields.size(); ++i) {
        const auto& raw = std::get<std::string>(fields[i]);
        operations.push_back(storage::decode_record(std::as_bytes(std::span(raw))));
    }
    const auto persist = [&](bool accepted) {
        database_.advance_replica_index(index);
        database_.put_replica_receipt(client, {sequence, index, payload, accepted});
    };
    // Only logical SQL rejections roll back the batch and receive a durable rejection.
    // Physical faults escape to the replica's fail-stop path.
    struct LogicalRejection {};
    try {
        database_.statement([&] {
            try {
                for (const auto& operation : operations) apply_replicated_sql(database_, operation);
            } catch (const std::invalid_argument&) { throw LogicalRejection{}; }
            persist(true);
        });
    } catch (const LogicalRejection&) {
        database_.statement([&] { persist(false); });
        return ApplyResult::rejected;
    }
    return ApplyResult::applied;
}

ApplyResult DatabaseMachine::apply(Index index, const Entry& entry) {
    if (index == 0 || index > max_log_entries || entry.term == 0) throw std::invalid_argument("Invalid committed entry");
    const auto previous = applied();
    if (index <= previous) return ApplyResult::already_applied;
    if (index != previous + 1) throw std::logic_error("Gap in replicated database application");
    auto result = ApplyResult::no_change;
    if (entry.kind != EntryKind::command && (entry.kind != EntryKind::barrier || !entry.payload.empty())) {
        throw std::invalid_argument("Invalid replicated command kind");
    }
    if (entry.kind == EntryKind::command) {
        const auto fields = storage::decode_record(std::as_bytes(std::span(entry.payload)));
        if (!fields.empty() && fields.front() == Value{batch_version}) return apply_batch(index, fields, entry.payload);
    }
    const auto command = entry.kind == EntryKind::command ? std::optional{decode_mutation(entry.payload)} : std::nullopt;
    database_.statement([&] {
        if (command) result = mutate(*command);
        database_.advance_replica_index(index);
    });
    return result;
}

ApplyResult DatabaseMachine::mutate(const Mutation& command) {
    const auto& name = command.table;
    const auto tables = database_.tables();
    const auto found = std::ranges::find(tables, name, &TableInfo::name);
    const bool exists = found != tables.end();
    if (exists && !fixed_schema(*found)) return ApplyResult::no_change;
    const Predicate key{"id", Compare::equal, command.key};
    switch (command.kind) {
    case MutationKind::create_table:
        if (exists) return ApplyResult::no_change;
        database_.create_table(name, {{"id", Type::bigint, 0, false, true},
                                     {"value", Type::varchar, max_value, false}});
        break;
    case MutationKind::insert:
        if (!exists || !database_.select(name, {"id"}, key).empty()) return ApplyResult::no_change;
        database_.insert(name, Row{command.key, command.value});
        break;
    case MutationKind::update:
        if (!exists || database_.update(name, "value", command.value, key) == 0) return ApplyResult::no_change;
        break;
    case MutationKind::erase:
        if (!exists || database_.erase(name, key) == 0) return ApplyResult::no_change;
        break;
    }
    return ApplyResult::applied;
}

}  // namespace stratadb::raft
