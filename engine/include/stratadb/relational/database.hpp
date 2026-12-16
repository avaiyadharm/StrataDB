#pragma once

#include "stratadb/storage/record.hpp"
#include "stratadb/relational/plan.hpp"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>

namespace stratadb::storage { class DiskIo; }
namespace stratadb::raft { class DatabaseMachine; }

namespace stratadb::relational {

using TableId = storage::HeapOwner;
using Value = storage::Field;
using Row = std::vector<Value>;

enum class Type { integer, bigint, real, boolean, varchar };

struct Column {
    std::string name;
    Type type;
    std::uint32_t length = 0;
    bool nullable = true;
    bool primary = false;
    bool unique = false;
};

struct TableInfo {
    TableId id;
    std::string name;
    std::vector<Column> columns;
};

struct IndexInfo {
    std::uint32_t id;
    std::string name;
    std::string column;
};

struct RowId {
    TableId table;
    storage::RecordId record;
    auto operator<=>(const RowId&) const = default;
};

enum class Compare { equal, unequal, less, less_equal, greater, greater_equal, is_null, is_not_null };
struct Predicate {
    std::string column;
    Compare comparison;
    Value value{};
};

class Session;
class SessionScheduler;

class Database {
public:
    explicit Database(const std::filesystem::path& path, std::size_t frames = 64,
                      std::shared_ptr<storage::DiskIo> io = {});
    void begin();
    void commit();
    void rollback();
    void statement(const std::function<void()>& operation);
    void read_statement(const std::function<void()>& operation) const;
    void abort_statement();
    std::size_t waiting_sessions() const;
    struct Inspection {
        std::vector<std::string> columns;
        std::vector<Row> rows;
    };
    Inspection inspect(std::string_view view, std::string_view index, std::uint32_t offset,
                       std::uint32_t limit) const;
    ~Database();
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    TableId create_table(std::string name, std::vector<Column> columns);
    void drop_table(std::string_view table);
    TableInfo table(std::string_view name) const;
    std::vector<TableInfo> tables() const;
    std::vector<IndexInfo> indexes(std::string_view table) const;
    void create_index(std::string name, std::string_view table, std::string_view column);
    void drop_index(std::string_view name);

    RowId insert(std::string_view table, Row row);
    std::vector<RowId> insert(std::string_view table, std::vector<Row> rows);
    std::optional<Row> get(RowId id) const;
    std::size_t update(std::string_view table, std::string_view column, Value value,
                       const std::optional<Predicate>& predicate = {},
                       const std::optional<std::string>& arithmetic_source = {},
                       bool subtract = false);
    std::size_t erase(std::string_view table, const std::optional<Predicate>& predicate = {});
    Plan explain(std::string_view table, const std::optional<Predicate>& predicate = {},
                 bool force_scan = false) const;
    std::vector<Row> select(std::string_view table, const std::vector<std::string>& columns = {},
                            const std::optional<Predicate>& predicate = {}, bool force_scan = false) const;
    void scan(const std::string& table, const std::optional<Predicate>& predicate, bool force_scan,
              const std::function<bool(Row)>& visitor) const;
    void analyze(std::string_view table);
    std::vector<ColumnStatistics> statistics(std::string_view table) const;
    Plan optimize_scan(std::string_view table, const std::vector<IntegerRange>& ranges,
                       bool force_scan = false) const;
    void scan_plan(const Plan& plan, const std::function<bool(Row)>& visitor) const;
    std::size_t transform(const Plan& plan, const std::function<bool(const Row&)>& filter,
                          const std::function<Row(const Row&)>& update = {});
    void validate() const;
    void sync();

private:
    struct Impl;
    friend class Session;
    friend class stratadb::raft::DatabaseMachine;
    std::vector<std::byte> replica_image(std::size_t byte_limit) const;
    std::uint64_t replica_applied_index() const;
    void rebind_staged_replica(std::string_view uuid, std::uint32_t source, std::uint32_t recipient);
    void bind_replica_identity(std::string_view uuid, std::uint32_t node);
    void advance_replica_index(std::uint64_t index);
    struct ReplicaReceipt {
        std::int64_t sequence;
        std::uint64_t index;
        std::string command;
        bool accepted;
    };
    std::optional<ReplicaReceipt> replica_receipt(std::string_view client) const;
    bool replica_receipts_full() const;
    void put_replica_receipt(std::string client, ReplicaReceipt receipt);
    Database(std::shared_ptr<Impl> impl, std::shared_ptr<const void> identity);
    const std::shared_ptr<const void>& identity() const;
    SessionScheduler& scheduler();
    void open_read_transaction();
    void close_read_transaction();
    bool owns_write_transaction() const;
    std::shared_ptr<Impl> impl_;
    std::shared_ptr<const void> session_id_;
};

}  // namespace stratadb::relational
