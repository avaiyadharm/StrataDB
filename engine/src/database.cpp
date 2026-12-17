#include "stratadb/relational/database.hpp"

#include "stratadb/index/b_plus_tree.hpp"
#include "stratadb/storage/heap_file.hpp"

#include "encoding.hpp"
#include "catalog_mutex.hpp"
#include "session_scheduler.hpp"

#include <algorithm>
#include <cmath>
#include <charconv>
#include <limits>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <utility>
#include <type_traits>

namespace stratadb::relational {
namespace {
using namespace storage;
using index::BPlusTree;
using index::IndexEntry;

constexpr std::int32_t table_kind = 1;
constexpr std::int32_t index_kind = 2;
constexpr std::int32_t retired_kind = 3;

bool named(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

void check_name(std::string_view name) {
    if (name.empty() || name.size() > 63 || !named(name.front()) ||
        !std::ranges::all_of(name, [](char c) { return named(c) || (c >= '0' && c <= '9'); })) {
        throw std::invalid_argument("Invalid catalog identifier");
    }
}

void check_columns(std::vector<Column>& columns) {
    if (columns.empty() || columns.size() > 64) throw std::invalid_argument("Invalid column count");
    std::set<std::string> names;
    bool primary = false;
    for (auto& col : columns) {
        check_name(col.name);
        if (col.type < Type::integer || col.type > Type::varchar ||
            !names.insert(col.name).second || (col.primary && std::exchange(primary, true)) ||
            (col.type == Type::varchar ? col.length == 0 || col.length > max_record_size : col.length != 0)) {
            throw std::invalid_argument("Invalid or duplicate column definition");
        }
        if (col.primary) {
            col.nullable = false;
            col.unique = true;
        }
    }
}

std::size_t column_number(const TableInfo& table, std::string_view name) {
    const auto found = std::ranges::find(table.columns, name, &Column::name);
    if (found == table.columns.end()) throw std::invalid_argument("Unknown column " + std::string(name));
    return static_cast<std::size_t>(found - table.columns.begin());
}

bool null(const Value& value) { return std::holds_alternative<std::monostate>(value); }
bool integer_type(Type type) { return type == Type::integer || type == Type::bigint; }

std::optional<std::int64_t> key(const Value& value) {
    if (null(value)) return std::nullopt;
    if (const auto* small = std::get_if<std::int32_t>(&value)) return *small;
    return std::get<std::int64_t>(value);
}

Value coerce(const Column& column, const Value& value, bool predicate = false) {
    if (null(value)) {
        if (column.nullable || predicate) return value;
        throw std::invalid_argument("NULL violates " + column.name);
    }
    const auto* small = std::get_if<std::int32_t>(&value);
    const auto* large = std::get_if<std::int64_t>(&value);
    if (column.type == Type::integer) {
        if (small) return value;
        if (large && std::in_range<std::int32_t>(*large)) return static_cast<std::int32_t>(*large);
    }
    if (column.type == Type::bigint) {
        if (small) return static_cast<std::int64_t>(*small);
        if (large) return value;
    }
    if (column.type == Type::real) {
        if (small) return static_cast<double>(*small);
        if (large) {
            const auto number = static_cast<double>(*large);
            if (number < 0x1p63 && static_cast<std::int64_t>(number) == *large) return number;
        }
        if (const auto* real = std::get_if<double>(&value); real && std::isfinite(*real)) {
            return *real == 0 ? 0.0 : *real;
        }
    }
    if (column.type == Type::boolean && std::holds_alternative<bool>(value)) return value;
    if (column.type == Type::varchar) {
        if (const auto* text = std::get_if<std::string>(&value);
            text && (predicate || text->size() <= column.length)) return value;
    }
    throw std::invalid_argument("Value out of range or incompatible with " + column.name);
}

Value arithmetic(const Value& lhs, const Value& rhs, bool subtract) {
    if (null(lhs) || null(rhs)) return {};
    if (const auto* number = std::get_if<double>(&lhs)) {
        const auto right = std::get<double>(rhs);
        const auto result = subtract ? *number - right : *number + right;
        if (!std::isfinite(result)) throw std::invalid_argument("DOUBLE arithmetic overflow");
        return result;
    }
    const auto a = *key(lhs);
    const auto b = *key(rhs);
    const auto high = std::numeric_limits<std::int64_t>::max();
    const auto low = std::numeric_limits<std::int64_t>::min();
    const bool overflow = subtract
        ? (b < 0 && a > high + b) || (b > 0 && a < low + b)
        : (b > 0 && a > high - b) || (b < 0 && a < low - b);
    if (overflow) throw std::invalid_argument("Integer arithmetic overflow");
    return subtract ? a - b : a + b;
}

Row normalize(const TableInfo& table, Row row) {
    if (row.size() != table.columns.size()) throw std::invalid_argument("Wrong number of column values");
    for (std::size_t i = 0; i < row.size(); ++i) row[i] = coerce(table.columns[i], row[i]);
    return row;
}

Row decode_row(const TableInfo& table, const Bytes& bytes) {
    auto row = decode_record(bytes);
    try {
        if (normalize(table, row) != row) throw CorruptionError("Noncanonical row");
    } catch (const std::invalid_argument&) {
        throw CorruptionError("Stored row violates catalog schema");
    }
    return row;
}

struct Bound {
    std::size_t column;
    Compare comparison;
    Value value;
};

bool matches(const Row& row, const std::optional<Bound>& predicate) {
    if (!predicate) return true;
    const auto& [column, comparison, expected] = *predicate;
    const auto& value = row[column];
    if (comparison == Compare::is_null) return null(value);
    if (comparison == Compare::is_not_null) return !null(value);
    if (null(value) || null(expected)) return false;
    switch (comparison) {
    case Compare::equal: return value == expected;
    case Compare::unequal: return value != expected;
    case Compare::less: return value < expected;
    case Compare::less_equal: return value <= expected;
    case Compare::greater: return value > expected;
    case Compare::greater_equal: return value >= expected;
    default: throw std::invalid_argument("Invalid comparison");
    }
}

std::optional<Bound> bind_predicate(const TableInfo& table, const std::optional<Predicate>& predicate) {
    if (!predicate) return {};
    const auto col = column_number(table, predicate->column);
    return Bound{col, predicate->comparison, coerce(table.columns[col], predicate->value, true)};
}

std::uint32_t unsigned_field(const Value& field) {
    const auto value = std::get<std::int64_t>(field);
    if (!std::in_range<std::uint32_t>(value)) throw CorruptionError("Invalid catalog ID or size");
    return static_cast<std::uint32_t>(value);
}

Bytes table_entry(const TableInfo& info) {
    Row record{table_kind, static_cast<std::int64_t>(info.id), info.name};
    for (const auto& col : info.columns) {
        record.insert(record.end(), {col.name, static_cast<std::int32_t>(col.type),
            static_cast<std::int64_t>(col.length), col.nullable, col.primary, col.unique});
    }
    return encode_record(record);
}
}  // namespace

namespace {
constexpr std::int32_t statistics_kind = 4;
constexpr std::int32_t replica_progress_kind = 5;
constexpr std::int32_t replica_receipt_kind = 6;
constexpr std::int32_t replica_identity_kind = 7;
constexpr std::size_t replica_client_limit = 128;
constexpr std::size_t sample_limit = 128;
}

struct Database::Impl {
    struct Index {
        IndexInfo info;
        std::size_t column;
        RecordId catalog_row;
        std::unique_ptr<BPlusTree> tree;
    };

    struct Table {
        TableInfo info;
        RecordId catalog_row;
        std::unique_ptr<HeapFile> heap;
        std::vector<Index> indexes;
        std::vector<std::pair<RecordId, ColumnStatistics>> statistics{};
    };

    Impl(const std::filesystem::path& path, std::size_t frames, std::shared_ptr<DiskIo> io)
        : pool(std::make_shared<buffer::BufferPool>(path, frames, buffer::ReplacementPolicy::lru,
                                                   std::move(io), FileFormat::transactional)) {
        load_catalog();
    }

    void load_catalog() {
        catalog = std::make_unique<HeapFile>(pool, catalog_owner);
        next_id = catalog_owner + 1;
        replica_progress.reset();
        replica_receipts.clear();
        replica_identity.reset();
        std::vector<std::pair<RecordId, Row>> pending;
        std::vector<std::pair<RecordId, Row>> pending_statistics;
        std::set<std::uint32_t> ids;
        try {
            catalog->for_each([&](HeapRecord record) {
                auto fields = decode_record(record.payload);
                const auto kind = std::get<std::int32_t>(fields.at(0));
                if (kind == replica_identity_kind) {
                    if (fields.size() != 3 || replica_identity) throw CorruptionError("Invalid replica database identity");
                    auto uuid = std::get<std::string>(fields[1]);
                    const auto node = unsigned_field(fields[2]);
                    if (uuid.size() != 36 || !node) throw CorruptionError("Invalid replica database identity");
                    replica_identity = {std::move(uuid), node};
                    return true;
                }
                if (kind == replica_receipt_kind) {
                    if (fields.size() != 6 || replica_receipts.size() >= replica_client_limit) {
                        throw CorruptionError("Invalid replica receipt record");
                    }
                    auto client = std::get<std::string>(fields[1]);
                    const auto sequence = std::get<std::int64_t>(fields[2]);
                    const auto index = std::get<std::int64_t>(fields[3]);
                    if (client.empty() || client.size() > 64 || sequence <= 0 || index <= 0 ||
                        !replica_receipts.emplace(std::move(client), std::pair{record.id, ReplicaReceipt{
                            sequence, static_cast<std::uint64_t>(index), std::get<std::string>(fields[4]),
                            std::get<bool>(fields[5])}}).second) {
                        throw CorruptionError("Invalid or duplicate replica receipt");
                    }
                    return true;
                }
                if (kind == replica_progress_kind) {
                    if (fields.size() != 2 || replica_progress) throw CorruptionError("Invalid replica catalog marker");
                    const auto index = std::get<std::int64_t>(fields[1]);
                    if (index <= 0) throw CorruptionError("Invalid replica applied index");
                    replica_progress = {record.id, static_cast<std::uint64_t>(index)};
                    return true;
                }
                if (kind == statistics_kind) {
                    pending_statistics.emplace_back(record.id, std::move(fields));
                    return true;
                }
                const auto id = unsigned_field(fields.at(1));
                if (id <= catalog_owner || !ids.insert(id).second) throw CorruptionError("Duplicate catalog ID");
                next_id = std::max(next_id, static_cast<std::uint64_t>(id) + 1);
                if (kind == retired_kind && fields.size() == 2) return true;
                if (kind == index_kind && fields.size() == 6) {
                    pending.emplace_back(record.id, std::move(fields));
                    return true;
                }
                if (kind != table_kind || fields.size() < 9 || (fields.size() - 3) % 6) {
                    throw CorruptionError("Malformed catalog table");
                }
                TableInfo info{id, std::get<std::string>(fields[2]), {}};
                check_name(info.name);
                for (std::size_t i = 3; i < fields.size(); i += 6) {
                    info.columns.push_back({std::get<std::string>(fields[i]),
                        static_cast<Type>(std::get<std::int32_t>(fields[i + 1])),
                        unsigned_field(fields[i + 2]), std::get<bool>(fields[i + 3]),
                        std::get<bool>(fields[i + 4]), std::get<bool>(fields[i + 5])});
                }
                check_columns(info.columns);
                const auto name = info.name;
                if (!tables.emplace(name, Table{std::move(info), record.id,
                                                std::make_unique<HeapFile>(pool, id), {}}).second) {
                    throw CorruptionError("Duplicate catalog table name");
                }
                return true;
            });
            for (const auto& [_, stored] : replica_receipts) {
                if (!replica_progress || stored.second.index > replica_progress->second) {
                    throw CorruptionError("Replica receipt extends beyond durable application");
                }
            }
            std::set<PageId> anchors;
            for (const auto& [record, fields] : pending) {
                auto& table = by_id(unsigned_field(fields[3]));
                IndexInfo info{unsigned_field(fields[1]), std::get<std::string>(fields[2]),
                               std::get<std::string>(fields[4])};
                check_name(info.name);
                const auto col = column_number(table.info, info.column);
                const auto anchor = unsigned_field(fields[5]);
                if (!integer_type(table.info.columns[col].type) || find_index(info.name) ||
                    !anchors.insert(anchor).second) throw CorruptionError("Invalid catalog index");
                table.indexes.push_back({std::move(info), col, record,
                                         std::make_unique<BPlusTree>(pool, anchor)});
            }
            for (const auto& [record, fields] : pending_statistics) {
                auto& table = by_id(unsigned_field(fields.at(1)));
                const auto& column = std::get<std::string>(fields.at(2));
                const auto col = column_number(table.info, column);
                const auto rows = std::get<std::int64_t>(fields.at(3));
                const auto nulls = std::get<std::int64_t>(fields.at(4));
                if (rows < 0 || nulls < 0 || nulls > rows || fields.size() > 5 + sample_limit ||
                    (!integer_type(table.info.columns[col].type) && fields.size() != 5) ||
                    std::ranges::any_of(table.statistics, [&](const auto& item) {
                        return item.second.column == column || item.second.rows != static_cast<std::uint64_t>(rows);
                    })) throw CorruptionError("Invalid column statistics");
                ColumnStatistics stats{column, static_cast<std::uint64_t>(rows), static_cast<std::uint64_t>(nulls), {}};
                for (std::size_t i = 5; i < fields.size(); ++i) stats.sample.push_back(std::get<std::int64_t>(fields[i]));
                if (stats.sample.size() > stats.rows - stats.nulls || !std::ranges::is_sorted(stats.sample)) {
                    throw CorruptionError("Invalid statistics sample");
                }
                table.statistics.emplace_back(record, std::move(stats));
            }
            for (const auto id : pool->heap_owners()) if (id != catalog_owner) by_id(id);
            validate();
        } catch (const std::bad_variant_access&) {
            throw CorruptionError("Invalid catalog field type");
        } catch (const std::invalid_argument&) {
            throw CorruptionError("Invalid catalog definition");
        } catch (const std::out_of_range&) {
            throw CorruptionError("Missing catalog field or page");
        }
    }

    Table& by_id(TableId id) {
        for (auto& [name, table] : tables) if (table.info.id == id) return table;
        throw CorruptionError("Heap or index has an unknown table owner");
    }

    Table& by_name(std::string_view name) {
        const auto found = tables.find(name);
        if (found == tables.end()) throw std::invalid_argument("Unknown table " + std::string(name));
        return found->second;
    }

    const Index* find_index(std::string_view name) const {
        for (const auto& [ignored, table] : tables) {
            for (const auto& idx : table.indexes) if (idx.info.name == name) return &idx;
        }
        return nullptr;
    }

    static const Index* choose(const Table& table, const std::optional<Bound>& condition,
                               bool force_scan = false) {
        if (force_scan || !condition || null(condition->value) ||
            condition->comparison == Compare::unequal ||
            condition->comparison == Compare::is_null ||
            condition->comparison == Compare::is_not_null) return nullptr;
        for (const auto& idx : table.indexes) if (idx.column == condition->column) return &idx;
        return nullptr;
    }

    template<class Visitor>
    static void visit_while(const Table& table, const std::optional<Bound>& condition,
                            const Index* idx, Visitor&& visitor) {
        if (idx) {
            const auto limit = *key(condition->value);
            const auto comparison = condition->comparison;
            const bool upper = comparison == Compare::less || comparison == Compare::less_equal;
            const auto start = upper ? std::numeric_limits<std::int64_t>::min() : limit;
            idx->tree->for_each_from(start, [&](IndexEntry entry) {
                if ((comparison == Compare::less && entry.key >= limit) ||
                    ((comparison == Compare::less_equal || comparison == Compare::equal) &&
                     entry.key > limit)) return false;
                if (comparison == Compare::greater && entry.key == limit) return true;
                const auto bytes = table.heap->get(entry.record);
                if (!bytes) throw CorruptionError("Index references a missing row");
                auto row = decode_row(table.info, *bytes);
                if (key(row[idx->column]) != entry.key || !matches(row, condition)) {
                    throw CorruptionError("Index key disagrees with heap");
                }
                return visitor(entry.record, std::move(row));
            });
        } else {
            table.heap->for_each([&](HeapRecord record) {
                auto row = decode_row(table.info, record.payload);
                return !matches(row, condition) || visitor(record.id, std::move(row));
            });
        }
    }

    template<class Visitor>
    static void visit(const Table& table, const std::optional<Bound>& condition,
                      const Index* idx, Visitor&& visitor) {
        visit_while(table, condition, idx, [&](RecordId id, Row row) {
            visitor(id, std::move(row));
            return true;
        });
    }

    template<class Visitor>
    static void visit_plan(const Table& table, const Plan& plan, Visitor&& visitor) {
        if (!plan.range) {
            visit_while(table, {}, nullptr, std::forward<Visitor>(visitor));
            return;
        }
        const auto& bounds = *plan.range;
        if (bounds.low > bounds.high) return;
        const auto idx = std::ranges::find_if(table.indexes, [&](const auto& index) {
            return index.info.name == plan.index && index.info.column == bounds.column;
        });
        if (idx == table.indexes.end()) throw std::invalid_argument("Index access path no longer available");
        idx->tree->for_each_from(bounds.low, [&](IndexEntry entry) {
            if (entry.key > bounds.high) return false;
            const auto bytes = table.heap->get(entry.record);
            if (!bytes) throw CorruptionError("Index references a missing row");
            auto row = decode_row(table.info, *bytes);
            if (key(row[idx->column]) != entry.key) throw CorruptionError("Index key disagrees with heap");
            return visitor(entry.record, std::move(row));
        });
    }

    void invalidate_statistics(Table& table) {
        for (const auto& [record, ignored] : table.statistics) {
            if (!catalog->erase(record)) throw CorruptionError("Missing statistics record");
        }
        table.statistics.clear();
    }

    static void check_constraints(const Table& table, const std::vector<Row>& added,
                                  const std::map<RecordId, Row>& replacements = {}) {
        for (std::size_t col = 0; col < table.info.columns.size(); ++col) {
            if (!table.info.columns[col].unique) continue;
            std::set<Value> values;
            const auto collect = [&](const Row& row) {
                if (!null(row[col]) && !values.insert(row[col]).second) {
                    throw std::invalid_argument("Unique constraint violated on " + table.info.columns[col].name);
                }
            };
            for (const auto& row : added) collect(row);
            for (const auto& [id, row] : replacements) collect(row);
            if (values.empty()) continue;
            const auto index = std::ranges::find(table.indexes, col, &Index::column);
            if (index != table.indexes.end()) {
                for (const auto& value : values) {
                    for (const auto id : index->tree->find(*key(value))) {
                        if (!replacements.contains(id)) {
                            throw std::invalid_argument("Unique constraint violated on " +
                                                        table.info.columns[col].name);
                        }
                    }
                }
            } else {
                visit(table, {}, nullptr, [&](RecordId id, Row row) {
                    if (!replacements.contains(id) && values.contains(row[col])) {
                        throw std::invalid_argument("Unique constraint violated on " + table.info.columns[col].name);
                    }
                });
            }
        }
    }

    static void index_row(const Table& table, RecordId id, const Row& row, bool insert) {
        for (const auto& idx : table.indexes) {
            if (const auto value = key(row[idx.column])) {
                const bool changed = insert ? idx.tree->insert(*value, id) : idx.tree->erase(*value, id);
                if (!changed) throw CorruptionError("Index entry disagrees with heap mutation");
            }
        }
    }

    void validate() const {
        std::set<PageId> anchors;
        for (const auto& [name, table] : tables) {
            for (const auto& idx : table.indexes) anchors.insert(idx.tree->anchor());
        }
        const auto count = pool->page_count();
        for (std::uint64_t page = 1; page < count; ++page) {
            const auto id = static_cast<PageId>(page);
            const auto guard = pool->read_if_allocated(id);
            if (!guard || !is_index_page(guard->page().type())) continue;
            const auto& current = guard->page();
            const auto anchor = current.type() == PageType::index_anchor
                ? id : encoding::read<PageId>(current.index_payload(), 4);
            if (!anchors.contains(anchor)) throw CorruptionError("Uncataloged index page");
        }
        for (const auto& [name, table] : tables) {
            std::vector<std::set<Value>> unique(table.info.columns.size());
            std::vector<std::size_t> expected(table.indexes.size());
            visit(table, {}, nullptr, [&](RecordId, const Row& row) {
                for (std::size_t i = 0; i < row.size(); ++i) {
                    if (table.info.columns[i].unique && !null(row[i]) && !unique[i].insert(row[i]).second) {
                        throw CorruptionError("Stored values violate unique constraint");
                    }
                }
                for (std::size_t i = 0; i < expected.size(); ++i) {
                    if (!null(row[table.indexes[i].column])) ++expected[i];
                }
            });
            for (std::size_t i = 0; i < expected.size(); ++i) {
                const auto& idx = table.indexes[i];
                idx.tree->validate();
                std::size_t actual = 0;
                idx.tree->for_each([&](IndexEntry entry) {
                    const auto bytes = table.heap->get(entry.record);
                    if (!bytes || key(decode_row(table.info, *bytes)[idx.column]) != entry.key) {
                        throw CorruptionError("Catalog index does not match its table");
                    }
                    ++actual;
                    return true;
                });
                if (actual != expected[i]) throw CorruptionError("Catalog index is missing entries");
            }
        }
    }

    std::uint32_t reserve_id() {
        if (!std::in_range<std::uint32_t>(next_id)) throw std::length_error("Catalog IDs exhausted");
        return static_cast<std::uint32_t>(next_id++);
    }

    void add_index(Table& table, std::string name, std::size_t col, std::uint32_t id) {
        auto tree = BPlusTree::create(pool);
        visit(table, {}, nullptr, [&](RecordId record, Row row) {
            if (const auto value = key(row[col]); value && !tree->insert(*value, record)) {
                throw CorruptionError("Duplicate record in index build");
            }
        });
        const auto& column = table.info.columns[col].name;
        const auto bytes = encode_record(Row{index_kind, static_cast<std::int64_t>(id), name,
            static_cast<std::int64_t>(table.info.id), column, static_cast<std::int64_t>(tree->anchor())});
        const auto row = catalog->insert(bytes);
        table.indexes.push_back({{id, std::move(name), column}, col, row, std::move(tree)});
    }

    void retire(RecordId row, std::uint32_t id) {
        if (!catalog->update(row, encode_record(Row{retired_kind, static_cast<std::int64_t>(id)}))) {
            throw CorruptionError("Missing catalog row");
        }
    }

    static const std::shared_ptr<const void>& thread_owner() {
        static thread_local const std::shared_ptr<const void> identity = std::make_shared<int>(0);
        return identity;
    }

    void require_open(const std::shared_ptr<const void>& caller) const {
        if (poisoned) throw std::logic_error("Database must be reopened after a commit or recovery failure");
        if (owner && owner != caller) {
            throw std::logic_error("Database transaction is owned by another caller");
        }
    }

    void begin(const std::shared_ptr<const void>& caller) {
        require_open(caller);
        if (read_transactions != 0) throw std::logic_error("Database has active read transactions");
        if (owner) throw std::logic_error("Transaction already active");
        pool->begin();
        owner = caller;
    }

    void commit(const std::shared_ptr<const void>& caller) {
        require_open(caller);
        if (!owner) throw std::logic_error("No active transaction");
        try {
            pool->commit();
            owner.reset();
        } catch (...) {
            poisoned = true;
            throw;
        }
    }

    void rollback(const std::shared_ptr<const void>& caller) {
        require_open(caller);
        if (!owner) throw std::logic_error("No active transaction");
        try {
            tables.clear();
            catalog.reset();
            pool->rollback();
            load_catalog();
            owner.reset();
        } catch (...) {
            poisoned = true;
            throw;
        }
    }

    template<class Operation>
    auto mutate(const std::shared_ptr<const void>& caller, Operation&& operation) {
        const bool automatic = !owner;
        if (automatic) begin(caller);
        try {
            if constexpr (std::is_void_v<std::invoke_result_t<Operation>>) {
                operation();
                if (automatic) commit(caller);
            } else {
                auto result = operation();
                if (automatic) commit(caller);
                return result;
            }
        } catch (...) {
            if (owner && !poisoned) rollback(caller);
            throw;
        }
    }

    std::shared_ptr<buffer::BufferPool> pool;
    std::unique_ptr<HeapFile> catalog;
    std::optional<std::pair<RecordId, std::uint64_t>> replica_progress;
    std::optional<std::pair<std::string, std::uint32_t>> replica_identity;
    std::map<std::string, std::pair<RecordId, ReplicaReceipt>, std::less<>> replica_receipts;
    std::map<std::string, Table, std::less<>> tables;
    CatalogMutex mutex;
    SessionScheduler scheduler;
    std::size_t read_transactions = 0;
    std::shared_ptr<const void> owner;
    std::uint64_t next_id = catalog_owner + 1;
    bool poisoned = false;
};

Database::Database(const std::filesystem::path& path, std::size_t frames, std::shared_ptr<DiskIo> io)
    : impl_(std::make_shared<Impl>(path, frames, std::move(io))) {}
Database::~Database() = default;

Database::Database(std::shared_ptr<Impl> impl, std::shared_ptr<const void> identity)
    : impl_(std::move(impl)), session_id_(std::move(identity)) {}

const std::shared_ptr<const void>& Database::identity() const {
    return session_id_ ? session_id_ : Impl::thread_owner();
}

SessionScheduler& Database::scheduler() { return impl_->scheduler; }

Database::Inspection Database::inspect(std::string_view view, std::string_view index,
                                       std::uint32_t offset, std::uint32_t limit) const {
    if (!limit || limit > 64 || index.size() > 128) throw std::invalid_argument("Invalid inspection bounds");
    using Number = std::int64_t;
    if (view == "transactions") {
        Inspection out{{"sequence", "session", "transaction", "monotonic_ms", "event", "mode"}, {}};
        for (auto e : impl_->scheduler.events(offset, limit))
            out.rows.push_back({Number(e.sequence), Number(e.session), e.transaction ? Value{Number(e.transaction)} : Value{},
                                e.time, std::string(e.name), std::string(e.mode)});
        return out;
    }
    if (view == "sessions") {
        Inspection out{{"session", "state", "mode", "transaction", "queue_position", "wait_ms",
                        "started_monotonic_ms", "active_ms", "commits", "rollbacks", "cancelled"}, {}};
        for (const auto& [id, s] : impl_->scheduler.sessions()) {
            if (offset) { --offset; continue; }
            if (out.rows.size() == limit) break;
            const auto now = SessionScheduler::milliseconds();
            out.rows.push_back({Number(id), std::string(s.state), std::string(s.mode),
                s.transaction ? Value{Number(s.transaction)} : Value{}, s.position ? Value{Number(s.position)} : Value{},
                s.requested ? Value{(s.started ? s.started : now) - s.requested} : Value{},
                s.started ? Value{s.started} : Value{}, s.started ? Value{now - s.started} : Value{},
                s.commits, s.rollbacks, s.cancelled});
        }
        return out;
    }
    if (view == "scheduler") {
        const auto s = impl_->scheduler.snapshot();
        return {{"readers", "writer", "waiting", "admissions"},
                {{Number(s.readers), s.writer, Number(s.waiting), Number(s.admissions)}}};
    }
    std::shared_lock lock(impl_->mutex);
    impl_->require_open(identity());
    auto& pool = *impl_->pool;
    if (view == "buffer") {
        const auto s = pool.stats();
        return {{"hits", "misses", "evictions", "dirty_flushes", "disk_reads", "disk_writes"},
                {{Number(s.hits), Number(s.misses), Number(s.evictions), Number(s.dirty_flushes),
                  Number(s.disk_reads), Number(s.disk_writes)}}};
    }
    Inspection result;
    if (view == "frames") {
        result.columns = {"frame", "page", "pins", "dirty", "referenced", "evictable"};
        for (const auto& f : pool.inspect_frames(offset, limit)) {
            result.rows.push_back({Number(f.frame), f.page ? Value{Number(*f.page)} : Value{},
                                   Number(f.pins), f.dirty, f.referenced, f.page.has_value() && !f.pins});
        }
    } else if (view == "slots") {
        storage::PageId id{};
        const auto [end, error] = std::from_chars(index.data(), index.data() + index.size(), id);
        if (error != std::errc{} || end != index.data() + index.size() || id >= pool.page_count())
            throw std::invalid_argument("Invalid page identifier");
        const auto page = pool.inspect_page(id);
        if (page.type != storage::PageType::heap) throw std::invalid_argument("Expected heap page");
        result.columns = {"page", "slot", "state", "directory_offset", "payload_offset", "length"};
        for (std::size_t i = offset; i < page.slots.size() && result.rows.size() < limit; ++i) {
            const auto state = page.slots[i];
            const auto name = state == SlotState::live ? "live" : state == SlotState::deleted ? "deleted" :
                              state == SlotState::forwarding ? "forwarding" : "internal";
            result.rows.push_back({Number(id), Number(i), std::string(name), Number(page_header_size + i * slot_size),
                page.lengths[i] ? Value{Number(page.offsets[i])} : Value{}, Number(page.lengths[i])});
        }
    } else if (view == "pages") {
        result.columns = {"page", "type", "heap_owner", "free_bytes", "slots", "live", "deleted", "forwarding", "internal", "free_start", "free_end"};
        const auto count = pool.page_count();
        for (std::uint64_t i = offset; i < count && result.rows.size() < limit; ++i) {
            const auto page = pool.inspect_page(static_cast<storage::PageId>(i));
            const char* type = "unknown";
            switch (page.type) {
                case storage::PageType::metadata: type = "metadata"; break;
                case storage::PageType::heap: type = "heap"; break;
                case storage::PageType::free: type = "free"; break;
                case storage::PageType::index_anchor: type = "index_anchor"; break;
                case storage::PageType::index_leaf: type = "index_leaf"; break;
                case storage::PageType::index_internal: type = "index_internal"; break;
            }
            Row row{Number(i), std::string(type)};
            if (page.type == storage::PageType::heap) {
                row.emplace_back(Number(page.owner));
                row.emplace_back(Number(page.free_bytes));
                row.emplace_back(Number(page.slots.size()));
                for (auto state : {storage::SlotState::live, storage::SlotState::deleted,
                                   storage::SlotState::forwarding, storage::SlotState::internal}) {
                    row.emplace_back(Number(std::ranges::count(page.slots, state)));
                }
                const auto start = page_header_size + page.slots.size() * slot_size;
                row.emplace_back(Number(start));
                row.emplace_back(Number(start + page.free_bytes));
            }
            row.resize(result.columns.size());
            result.rows.push_back(std::move(row));
        }
    } else if (view == "tree") {
        const auto name = index.substr(0, index.find('/'));
        const auto* found = impl_->find_index(name);
        if (!found || offset >= 256) throw std::invalid_argument("Unknown index or topology offset");
        result.columns = {"page", "leaf", "next_leaf", "keys", "children", "depth", "occupancy", "capacity",
                          "path", "has_more", "truncated"};
        const auto nodes = found->tree->topology(256, index.substr(name.size()));
        std::size_t discovered = 1;
        for (const auto& n : nodes) discovered += n.children.size();
        for (std::size_t i = offset; i < nodes.size() && result.rows.size() < limit; ++i) {
            const auto& node = nodes[i];
            std::string keys, children;
            for (const auto& key : node.keys) {
                if (!keys.empty()) keys += ", ";
                keys += std::to_string(key.key);
            }
            for (auto child : node.children) {
                if (!children.empty()) children += ", ";
                children += std::to_string(child);
            }
            result.rows.push_back({Number(node.id), node.leaf, node.next ? Value{Number(node.next)} : Value{},
                                   std::move(keys), std::move(children), Number(node.depth), Number(node.keys.size()),
                                   Number(node.capacity), node.path, nodes.size() > offset + limit,
                                   discovered > nodes.size()});
        }
    } else throw std::invalid_argument("Unknown inspection view");
    return result;
}

std::size_t Database::waiting_sessions() const { return impl_->scheduler.waiting(); }

bool Database::owns_write_transaction() const {
    std::shared_lock lock(impl_->mutex);
    return impl_->owner == identity();
}

void Database::open_read_transaction() {
    std::lock_guard lock(impl_->mutex);
    impl_->require_open(identity());
    if (impl_->owner) throw std::logic_error("Cannot reserve committed state with an active writer");
    ++impl_->read_transactions;
}

void Database::close_read_transaction() {
    std::lock_guard lock(impl_->mutex);
    --impl_->read_transactions;
}

void Database::read_statement(const std::function<void()>& operation) const {
    std::shared_lock lock(impl_->mutex);
    impl_->require_open(identity());
    operation();
}

void Database::abort_statement() {
    std::lock_guard lock(impl_->mutex);
    if (impl_->owner == identity() && !impl_->poisoned) impl_->rollback(identity());
}

void Database::begin() {
    std::lock_guard lock(impl_->mutex);
    impl_->begin(identity());
}

void Database::commit() {
    std::lock_guard lock(impl_->mutex);
    impl_->commit(identity());
}

void Database::rollback() {
    std::lock_guard lock(impl_->mutex);
    impl_->rollback(identity());
}

void Database::statement(const std::function<void()>& operation) {
    std::lock_guard lock(impl_->mutex);
    impl_->require_open(identity());
    impl_->mutate(identity(), operation);
}

std::uint64_t Database::replica_applied_index() const {
    std::shared_lock lock(impl_->mutex);
    impl_->require_open(identity());
    return impl_->replica_progress ? impl_->replica_progress->second : 0;
}

std::vector<std::byte> Database::replica_image(std::size_t byte_limit) const {
    std::shared_lock lock(impl_->mutex);
    impl_->require_open(identity());
    if (impl_->owner) throw std::logic_error("Snapshot requires no active transaction");
    return impl_->pool->committed_image(byte_limit);
}

void Database::rebind_staged_replica(std::string_view uuid, std::uint32_t source, std::uint32_t recipient) {
    std::lock_guard lock(impl_->mutex);
    impl_->require_open(identity());
    if (!impl_->replica_identity || impl_->replica_identity->first != uuid ||
        impl_->replica_identity->second != source || !recipient || recipient == source) {
        throw std::runtime_error("Invalid snapshot source or destination identity");
    }
    std::optional<RecordId> marker;
    impl_->catalog->for_each([&](HeapRecord record) {
        const auto fields = decode_record(record.payload);
        if (std::get<std::int32_t>(fields.at(0)) != replica_identity_kind) return true;
        marker = record.id;
        return false;
    });
    if (!marker) throw CorruptionError("Missing staged replica identity");
    const auto bytes = encode_record(Row{replica_identity_kind, std::string(uuid),
                                         static_cast<std::int64_t>(recipient)});
    impl_->mutate(identity(), [&] {
        if (!impl_->catalog->update(*marker, bytes)) throw CorruptionError("Missing staged identity record");
        impl_->replica_identity->second = recipient;
    });
}

void Database::bind_replica_identity(std::string_view uuid, std::uint32_t node) {
    std::lock_guard lock(impl_->mutex);
    impl_->require_open(identity());
    if (impl_->replica_identity) {
        const auto& [bound_uuid, bound_node] = *impl_->replica_identity;
        if (uuid != bound_uuid || node != bound_node) throw std::runtime_error("Replica database UUID or node differs");
        return;
    }
    if (uuid.empty()) return;
    if (impl_->replica_progress || !impl_->tables.empty()) {
        throw std::runtime_error("Refusing to identify an existing legacy replica database");
    }
    impl_->mutate(identity(), [&] {
        impl_->catalog->insert(encode_record(Row{replica_identity_kind, std::string(uuid),
                                                static_cast<std::int64_t>(node)}));
        impl_->replica_identity = {std::string(uuid), node};
    });
}

std::optional<Database::ReplicaReceipt> Database::replica_receipt(std::string_view client) const {
    std::shared_lock lock(impl_->mutex);
    impl_->require_open(identity());
    const auto found = impl_->replica_receipts.find(client);
    if (found == impl_->replica_receipts.end()) return {};
    return found->second.second;
}

bool Database::replica_receipts_full() const {
    std::shared_lock lock(impl_->mutex);
    impl_->require_open(identity());
    return impl_->replica_receipts.size() >= replica_client_limit;
}

void Database::put_replica_receipt(std::string client, ReplicaReceipt receipt) {
    std::lock_guard lock(impl_->mutex);
    impl_->require_open(identity());
    if (!impl_->owner || !std::in_range<std::int64_t>(receipt.index)) {
        throw std::logic_error("Recording a replica receipt requires a transaction");
    }
    const auto bytes = encode_record(Row{replica_receipt_kind, client, receipt.sequence,
        static_cast<std::int64_t>(receipt.index), receipt.command, receipt.accepted});
    const auto found = impl_->replica_receipts.find(client);
    if (found != impl_->replica_receipts.end()) {
        if (!impl_->catalog->update(found->second.first, bytes)) throw CorruptionError("Missing replica receipt");
        found->second.second = std::move(receipt);
    } else {
        if (impl_->replica_receipts.size() >= replica_client_limit) throw std::logic_error("Replica receipt limit exceeded");
        impl_->replica_receipts.emplace(std::move(client), std::pair{impl_->catalog->insert(bytes), std::move(receipt)});
    }
}

void Database::advance_replica_index(std::uint64_t index) {
    std::lock_guard lock(impl_->mutex);
    impl_->require_open(identity());
    const auto previous = impl_->replica_progress ? impl_->replica_progress->second : 0;
    if (!impl_->owner || index != previous + 1 || !std::in_range<std::int64_t>(index)) {
        throw std::logic_error("Replica progress requires an active transaction and consecutive index");
    }
    const auto bytes = encode_record(Row{replica_progress_kind, static_cast<std::int64_t>(index)});
    if (impl_->replica_progress) {
        auto& [record, applied] = *impl_->replica_progress;
        if (!impl_->catalog->update(record, bytes)) throw CorruptionError("Missing replica catalog marker");
        applied = index;
    } else {
        impl_->replica_progress = {impl_->catalog->insert(bytes), index};
    }
}

TableId Database::create_table(std::string name, std::vector<Column> columns) {
    check_name(name);
    check_columns(columns);
    std::lock_guard lock(impl_->mutex);
    impl_->require_open(identity());
    if (impl_->tables.contains(name)) throw std::invalid_argument("Table already exists");
    const auto id = impl_->reserve_id();
    TableInfo info{id, name, std::move(columns)};
    auto bytes = table_entry(info);
    return impl_->mutate(identity(), [&] {
        const auto row = impl_->catalog->insert(bytes);
        const auto inserted = impl_->tables.emplace(std::move(name), Impl::Table{std::move(info), row,
            std::make_unique<HeapFile>(impl_->pool, id), {}}).first;
        auto& table = inserted->second;
        for (std::size_t i = 0; i < table.info.columns.size(); ++i) {
            const auto& col = table.info.columns[i];
            if (col.primary && integer_type(col.type)) {
                impl_->add_index(table, "_primary_" + std::to_string(id), i, impl_->reserve_id());
            }
        }
        return id;
    });
}

void Database::drop_table(std::string_view name) {
    std::lock_guard lock(impl_->mutex);
    impl_->require_open(identity());
    auto& table = impl_->by_name(name);
    impl_->mutate(identity(), [&] {
        for (const auto& idx : table.indexes) {
            impl_->retire(idx.catalog_row, idx.info.id);
            idx.tree->drop();
        }
        const auto id = table.info.id;
        impl_->invalidate_statistics(table);
        impl_->retire(table.catalog_row, id);
        impl_->tables.erase(impl_->tables.find(name));
        for (const auto page : impl_->pool->heap_pages(id)) impl_->pool->deallocate(page);
    });
}

TableInfo Database::table(std::string_view name) const {
    std::shared_lock lock(impl_->mutex);
    impl_->require_open(identity());
    return impl_->by_name(name).info;
}

std::vector<TableInfo> Database::tables() const {
    std::shared_lock lock(impl_->mutex);
    impl_->require_open(identity());
    std::vector<TableInfo> output;
    for (const auto& [name, table] : impl_->tables) output.push_back(table.info);
    return output;
}

std::vector<IndexInfo> Database::indexes(std::string_view name) const {
    std::shared_lock lock(impl_->mutex);
    impl_->require_open(identity());
    std::vector<IndexInfo> output;
    for (const auto& idx : impl_->by_name(name).indexes) output.push_back(idx.info);
    return output;
}

void Database::create_index(std::string name, std::string_view table_name, std::string_view column) {
    check_name(name);
    std::lock_guard lock(impl_->mutex);
    impl_->require_open(identity());
    auto& table = impl_->by_name(table_name);
    const auto col = column_number(table.info, column);
    if (name.starts_with("_primary_") || impl_->find_index(name) ||
        !integer_type(table.info.columns[col].type)) {
        throw std::invalid_argument("Index name unavailable or column is not an integer type");
    }
    const auto id = impl_->reserve_id();
    impl_->mutate(identity(), [&] { impl_->add_index(table, std::move(name), col, id); });
}

void Database::drop_index(std::string_view name) {
    if (name.starts_with("_primary_")) throw std::invalid_argument("Cannot drop primary-key index");
    std::lock_guard lock(impl_->mutex);
    impl_->require_open(identity());
    for (auto& [table_name, table] : impl_->tables) {
        const auto found = std::ranges::find_if(table.indexes, [&](const auto& idx) { return idx.info.name == name; });
        if (found == table.indexes.end()) continue;
        return impl_->mutate(identity(), [&] {
            impl_->retire(found->catalog_row, found->info.id);
            found->tree->drop();
            table.indexes.erase(found);
        });
    }
    throw std::invalid_argument("Unknown index");
}

RowId Database::insert(std::string_view name, Row row) {
    return insert(name, std::vector<Row>{std::move(row)}).front();
}

std::vector<RowId> Database::insert(std::string_view name, std::vector<Row> rows) {
    std::lock_guard lock(impl_->mutex);
    impl_->require_open(identity());
    auto& table = impl_->by_name(name);
    std::vector<Bytes> bytes;
    for (auto& row : rows) {
        row = normalize(table.info, std::move(row));
        bytes.push_back(encode_record(row));
    }
    Impl::check_constraints(table, rows);
    std::vector<RowId> inserted;
    inserted.reserve(rows.size());
    return impl_->mutate(identity(), [&] {
        if (!rows.empty()) impl_->invalidate_statistics(table);
        for (std::size_t i = 0; i < rows.size(); ++i) {
            const auto id = table.heap->insert(bytes[i]);
            Impl::index_row(table, id, rows[i], true);
            inserted.push_back({table.info.id, id});
        }
        return std::move(inserted);
    });
}

std::optional<Row> Database::get(RowId id) const {
    std::shared_lock lock(impl_->mutex);
    impl_->require_open(identity());
    for (const auto& [name, table] : impl_->tables) {
        if (table.info.id == id.table) {
            const auto bytes = table.heap->get(id.record);
            if (bytes) return decode_row(table.info, *bytes);
            break;
        }
    }
    return {};
}

std::size_t Database::update(std::string_view name, std::string_view column, Value value,
                             const std::optional<Predicate>& predicate,
                             const std::optional<std::string>& arithmetic_source, bool subtract) {
    std::lock_guard lock(impl_->mutex);
    impl_->require_open(identity());
    auto& table = impl_->by_name(name);
    const auto col = column_number(table.info, column);
    std::optional<std::size_t> source;
    if (arithmetic_source) {
        source = column_number(table.info, *arithmetic_source);
        const auto& input = table.info.columns[*source];
        if (!integer_type(input.type) && input.type != Type::real) {
            throw std::invalid_argument("Arithmetic requires a numeric column");
        }
        value = coerce(input, value, true);
    } else {
        value = coerce(table.info.columns[col], value);
    }
    const auto condition = bind_predicate(table.info, predicate);
    std::map<RecordId, Row> changes;
    std::map<RecordId, Row> originals;
    std::map<RecordId, Bytes> encoded;
    Impl::visit(table, condition, Impl::choose(table, condition), [&](RecordId id, Row row) {
        originals.emplace(id, row);
        row[col] = source ? coerce(table.info.columns[col], arithmetic(row[*source], value, subtract)) : value;
        encoded.emplace(id, encode_record(row));
        changes.emplace(id, std::move(row));
    });
    Impl::check_constraints(table, {}, changes);
    return impl_->mutate(identity(), [&] {
        if (!changes.empty()) impl_->invalidate_statistics(table);
        for (const auto& [id, row] : changes) {
            Impl::index_row(table, id, originals.at(id), false);
            if (!table.heap->update(id, encoded.at(id))) throw CorruptionError("Missing row during update");
            Impl::index_row(table, id, row, true);
        }
        return changes.size();
    });
}

std::size_t Database::erase(std::string_view name, const std::optional<Predicate>& predicate) {
    std::lock_guard lock(impl_->mutex);
    impl_->require_open(identity());
    auto& table = impl_->by_name(name);
    const auto condition = bind_predicate(table.info, predicate);
    std::vector<std::pair<RecordId, Row>> rows;
    Impl::visit(table, condition, Impl::choose(table, condition),
                [&](RecordId id, Row row) { rows.emplace_back(id, std::move(row)); });
    return impl_->mutate(identity(), [&] {
        if (!rows.empty()) impl_->invalidate_statistics(table);
        for (const auto& [id, row] : rows) {
            Impl::index_row(table, id, row, false);
            if (!table.heap->erase(id)) throw CorruptionError("Missing row during delete");
        }
        return rows.size();
    });
}

Plan Database::explain(std::string_view name, const std::optional<Predicate>& predicate,
                       bool force_scan) const {
    std::shared_lock lock(impl_->mutex);
    impl_->require_open(identity());
    const auto& table = impl_->by_name(name);
    const auto condition = bind_predicate(table.info, predicate);
    const auto* idx = Impl::choose(table, condition, force_scan);
    const auto access = !idx ? Access::sequential_scan
        : condition->comparison == Compare::equal ? Access::index_lookup : Access::index_range;
    return {access, table.info.name,
            idx ? idx->info.name : std::string{}};
}

std::vector<Row> Database::select(std::string_view name, const std::vector<std::string>& columns,
                                  const std::optional<Predicate>& predicate, bool force_scan) const {
    std::shared_lock lock(impl_->mutex);
    impl_->require_open(identity());
    const auto& table = impl_->by_name(name);
    std::vector<std::size_t> positions;
    for (const auto& column : columns) positions.push_back(column_number(table.info, column));
    const auto condition = bind_predicate(table.info, predicate);
    std::vector<Row> result;
    Impl::visit(table, condition, Impl::choose(table, condition, force_scan), [&](RecordId, Row row) {
        if (positions.empty()) result.push_back(std::move(row));
        else {
            Row projection;
            for (const auto i : positions) projection.push_back(row[i]);
            result.push_back(std::move(projection));
        }
    });
    return result;
}

void Database::scan(const std::string& name, const std::optional<Predicate>& predicate, bool force_scan,
                    const std::function<bool(Row)>& visitor) const {
    std::shared_lock lock(impl_->mutex);
    impl_->require_open(identity());
    const auto& table = impl_->by_name(name);
    const auto condition = bind_predicate(table.info, predicate);
    Impl::visit_while(table, condition, Impl::choose(table, condition, force_scan),
                      [&](RecordId, Row row) { return visitor(std::move(row)); });
}

void Database::analyze(std::string_view name) {
    std::lock_guard lock(impl_->mutex);
    impl_->require_open(identity());
    auto& table = impl_->by_name(name);
    std::vector<ColumnStatistics> stats;
    for (const auto& column : table.info.columns) stats.push_back({column.name, 0, 0, {}});
    std::mt19937_64 random(table.info.id);
    Impl::visit(table, {}, nullptr, [&](RecordId, const Row& row) {
        for (std::size_t i = 0; i < row.size(); ++i) {
            auto& current = stats[i];
            ++current.rows;
            if (null(row[i])) { ++current.nulls; continue; }
            if (!integer_type(table.info.columns[i].type)) continue;
            const auto value = *key(row[i]);
            if (current.sample.size() < sample_limit) current.sample.push_back(value);
            else {
                const auto position = std::uniform_int_distribution<std::uint64_t>(0,
                    current.rows - current.nulls - 1)(random);
                if (position < sample_limit) current.sample[static_cast<std::size_t>(position)] = value;
            }
        }
    });
    impl_->mutate(identity(), [&] {
        impl_->invalidate_statistics(table);
        for (auto& col : stats) {
            std::ranges::sort(col.sample);
            Row fields{statistics_kind, static_cast<std::int64_t>(table.info.id), col.column,
                       static_cast<std::int64_t>(col.rows), static_cast<std::int64_t>(col.nulls)};
            for (const auto value : col.sample) fields.emplace_back(value);
            const auto id = impl_->catalog->insert(encode_record(fields));
            table.statistics.emplace_back(id, std::move(col));
        }
    });
}

std::vector<ColumnStatistics> Database::statistics(std::string_view name) const {
    std::shared_lock lock(impl_->mutex);
    impl_->require_open(identity());
    std::vector<ColumnStatistics> result;
    for (const auto& [id, stats] : impl_->by_name(name).statistics) result.push_back(stats);
    return result;
}

Plan Database::optimize_scan(std::string_view name, const std::vector<IntegerRange>& ranges, bool force_scan) const {
    std::shared_lock lock(impl_->mutex);
    impl_->require_open(identity());
    const auto& table = impl_->by_name(name);
    Plan plan{Access::sequential_scan, table.info.name};
    if (!table.statistics.empty()) {
        const auto rows = static_cast<double>(table.statistics.front().second.rows);
        plan.estimated_table_rows = rows;
        plan.estimated_access_rows = rows;
        plan.estimated_cost = rows;
    }
    if (force_scan) return plan;
    for (const auto& range : ranges) {
        const auto column = column_number(table.info, range.column);
        const auto index = std::ranges::find(table.indexes, column, &Impl::Index::column);
        if (index == table.indexes.end()) continue;
        const auto sample = std::ranges::find_if(table.statistics, [&](const auto& field) {
            return field.second.column == range.column;
        });
        if (sample != table.statistics.end()) {
            const auto& stats = sample->second;
            const auto hits = range.low > range.high ? 0 :
                std::ranges::upper_bound(stats.sample, range.high) - std::ranges::lower_bound(stats.sample, range.low);
            const double fraction = stats.sample.empty() ? 0.0 :
                static_cast<double>(hits) / static_cast<double>(stats.sample.size());
            const auto live = static_cast<double>(stats.rows - stats.nulls);
            const double rows = range.low > range.high ? 0.0 :
                std::min(live, std::max(1.0, fraction * live));
            const double cost = range.low > range.high ? 0.0 :
                std::log2(static_cast<double>(stats.rows) + 1.0) + 3.0 * rows;
            if (cost >= *plan.estimated_cost) continue;
            plan.estimated_access_rows = rows;
            plan.estimated_cost = cost;
        } else if (plan.range) {
            if (plan.access == Access::index_lookup || range.low != range.high) continue;
        }
        plan.range = range;
        plan.index = index->info.name;
        plan.access = range.low == range.high ? Access::index_lookup : Access::index_range;
    }
    return plan;
}

void Database::scan_plan(const Plan& plan, const std::function<bool(Row)>& visitor) const {
    std::shared_lock lock(impl_->mutex);
    impl_->require_open(identity());
    const auto& table = impl_->by_name(plan.table);
    Impl::visit_plan(table, plan, [&](RecordId, Row row) { return visitor(std::move(row)); });
}

std::size_t Database::transform(const Plan& plan, const std::function<bool(const Row&)>& filter,
                                const std::function<Row(const Row&)>& update) {
    std::lock_guard lock(impl_->mutex);
    impl_->require_open(identity());
    auto& table = impl_->by_name(plan.table);
    std::vector<std::pair<RecordId, Row>> originals;
    std::map<RecordId, Row> changes;
    std::map<RecordId, Bytes> encoded;
    std::size_t budget = 0;
    Impl::visit_plan(table, plan, [&](RecordId id, Row row) {
        if (!filter(row)) return true;
        budget += encode_record(row).size() + row.size() * sizeof(Value) + 128;
        if (update) {
            auto changed = normalize(table.info, update(row));
            auto bytes = encode_record(changed);
            budget += 2 * bytes.size() + changed.size() * sizeof(Value) + 128;
            encoded.emplace(id, std::move(bytes));
            changes.emplace(id, std::move(changed));
        }
        if (budget > 64 * 1024 * 1024) throw std::length_error("Mutation exceeds memory budget");
        originals.emplace_back(id, std::move(row));
        return true;
    });
    if (update) Impl::check_constraints(table, {}, changes);
    return impl_->mutate(identity(), [&] {
        if (!originals.empty()) impl_->invalidate_statistics(table);
        for (const auto& [id, original] : originals) {
            Impl::index_row(table, id, original, false);
            if (update) {
                if (!table.heap->update(id, encoded.at(id))) throw CorruptionError("Missing row during update");
                Impl::index_row(table, id, changes.at(id), true);
            } else if (!table.heap->erase(id)) {
                throw CorruptionError("Missing row during delete");
            }
        }
        return originals.size();
    });
}

void Database::validate() const {
    std::shared_lock lock(impl_->mutex);
    impl_->require_open(identity());
    impl_->validate();
}

void Database::sync() {
    std::lock_guard lock(impl_->mutex);
    impl_->require_open(identity());
    if (impl_->owner) throw std::logic_error("SYNC requires no active transaction");
    try {
        impl_->pool->sync();
    } catch (...) {
        impl_->poisoned = true;
        throw;
    }
}
}  // namespace stratadb::relational
