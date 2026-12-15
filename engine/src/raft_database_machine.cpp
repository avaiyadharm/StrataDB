#include "stratadb/raft/database_machine.hpp"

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

}  // namespace

std::string encode_mutation(const Mutation& mutation) {
    validate_mutation(mutation);
    const auto bytes = storage::encode_record(relational::Row{
        version, static_cast<std::int32_t>(mutation.kind), mutation.table, mutation.key, mutation.value});
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

DatabaseMachine::DatabaseMachine(const std::filesystem::path& path, std::shared_ptr<storage::DiskIo> io)
    : database_(path, 64, std::move(io)) {
    if (applied() == 0 && !database_.tables().empty()) {
        throw std::invalid_argument("Replica initialization requires an empty relational database");
    }
}

Index DatabaseMachine::applied() const { return database_.replica_applied_index(); }

std::vector<relational::Row> DatabaseMachine::inspect_rows(std::string_view table, std::size_t limit) const {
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

ApplyResult DatabaseMachine::apply(Index index, const Entry& entry) {
    if (index == 0 || index > max_log_entries || entry.term == 0) throw std::invalid_argument("Invalid committed entry");
    const auto previous = applied();
    if (index <= previous) return ApplyResult::already_applied;
    if (index != previous + 1) throw std::logic_error("Gap in replicated database application");
    auto result = ApplyResult::no_change;
    if (entry.kind != EntryKind::command && (entry.kind != EntryKind::barrier || !entry.payload.empty())) {
        throw std::invalid_argument("Invalid replicated command kind");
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
    const auto exists = std::ranges::find(tables, name, &TableInfo::name) != tables.end();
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
