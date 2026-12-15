# Embedded SQL

Run the shell against a fresh path. It accepts semicolon-separated statements across lines and also accepts a final statement without a semicolon. Output is tab-separated, with escaped tab, newline, carriage return, and backslash characters in text fields.

```sh
./build/stratadb_sql school.sdb <<'SQL'
CREATE TABLE students (
    id INTEGER PRIMARY KEY,
    name VARCHAR(100) NOT NULL,
    cgpa DOUBLE
);
INSERT INTO students VALUES (1, 'Alice', 8.5), (2, 'Bob', 9.1);
EXPLAIN SELECT name FROM students WHERE id = 1;
SELECT name, cgpa FROM students WHERE cgpa > 8.0;
UPDATE students SET cgpa = cgpa + 0.5 WHERE id = 1;
SELECT * FROM students WHERE id = 1;
SQL
```

## Supported statements

| Statement | Scope |
| --- | --- |
| `CREATE TABLE`, `DROP TABLE` | Named columns, inline `PRIMARY KEY`, `NOT NULL`, and `UNIQUE` |
| `CREATE INDEX`, `DROP INDEX` | Single `INTEGER` or `BIGINT` column |
| `INSERT INTO ... VALUES` | One or more rows, optional column list, omitted columns receive NULL |
| `SELECT ... FROM ...` | Expression projections, aliases, WHERE, ORDER BY, LIMIT/OFFSET, DISTINCT, GROUP BY, and two-table INNER/LEFT JOIN |
| `UPDATE ... SET` | One target column with a literal or numeric column plus or minus a literal, optional `WHERE` |
| `DELETE FROM` | One table, optional `WHERE` |
| `EXPLAIN SELECT` | Returns `sequential_scan`, `index_lookup`, `index_range`, `hash_join`, or `nested_loop_join`, plus the table and index names |
| `SHOW TABLES`, `SHOW INDEXES FROM`, `DESCRIBE` | Persistent catalog metadata |
| `BEGIN`, `BEGIN READ ONLY`, `COMMIT`, `ROLLBACK` | Explicit single-owner transactions |
| `SYNC` | Synchronize the database outside a transaction |

`WHERE` supports a column compared to a literal with `=`, `<>`, `!=`, `<`, `<=`, `>`, or `>=`, as well as `IS NULL` and `IS NOT NULL`. Ordinary comparisons against NULL exclude the row. Integers are signed. Floating-point values must be finite. Identifiers are unquoted and case-insensitive in SQL. Strings use single quotes and double an embedded single quote. SQL statements are limited to 1 MiB.

HAVING, multiway joins, composite keys, defaults, comments, savepoints, and general expressions in UPDATE and DELETE predicates remain unsupported. Row order is unspecified. Syntax errors include a byte offset. Schema and constraint errors identify the incompatible name or column. The Python differential test uses SQLite as an independent oracle for the shared SQL subset. The shell executes against StrataDB's own database file.

Standalone SQL statements run in autocommit. A failed ordinary statement aborts its explicit transaction. Errors in transaction-control commands such as an extra BEGIN leave the current transaction unchanged. An input stream ending with an open transaction exits with an error and discards it. See [transaction semantics](TRANSACTIONS.md).

See [session admission](SESSIONS.md) and [expression and execution semantics](QUERY_EXECUTION.md).
