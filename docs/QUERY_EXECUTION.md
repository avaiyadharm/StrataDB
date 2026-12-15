# Query execution

SELECT expressions are parsed into syntax trees. The binder resolves columns to row positions, checks operand types, and binds typed parameters. Qualified names use the source table or its alias. Arithmetic rejects overflow and division by zero and propagates NULL. Integer division truncates toward zero. WHERE and HAVING retain only TRUE, and Boolean operators follow SQL three-valued logic.

## Access paths and statistics

`ANALYZE table` scans the table and persists one statistics record per column in the relational catalog. `ANALYZE` covers every table. The records hold exact row and null counts plus a sorted reservoir of up to 128 non-null values per integer column. `SHOW STATISTICS FROM table` exposes the counts and sample size. Writes invalidate a changed table's statistics within the same transaction, so rollback restores the prior statistics. Run ANALYZE again after changes to refresh estimates.

The scan planner intersects eligible integer comparisons in a conjunction, including BETWEEN and reversed operands. It compares the heap scan cost, estimated as the table row count, with each available single-column B+ Tree path. The sample fraction within the inclusive bounds estimates candidates among non-null values. For a valid range the estimate is floored at one and capped at the non-null count. Index cost is `log2(rows + 1) + 3 * candidates`, and contradictory bounds can skip the scan. An index plan always evaluates the original bound filter, including predicates on other columns. For unanalyzed tables, eligible index lookups and range scans use the existing rule-based fallback. Residual predicates do not contribute independent selectivity estimates.

## Joins and aggregates

Up to eight tables can form a left-deep INNER or LEFT JOIN in written order. The executor materializes each right input and streams the left side. An eligible integer equality can use a hash index over the right rows. For the first join, when both inputs have statistics, the optimizer compares `left_rows * right_rows` with `1.5 * (left_rows + right_rows)`. Other joins select the algorithm from the available predicate. Both algorithms check the full ON expression, including residual comparisons. LEFT JOIN emits a NULL-extended row for a missing match.

GROUP BY keeps an aggregate state per key. COUNT, SUM, AVG, MIN and MAX ignore NULL except COUNT(*), which counts rows. On empty input a global COUNT is zero and other aggregates are NULL. Aggregate results can appear in arithmetic expressions, HAVING, and ORDER BY. Ungrouped column references must be part of an aggregate argument.

## Resource limits and plans

`Session::stream` sends column names and delivers rows one at a time. A visitor can stop upstream work. ORDER BY, DISTINCT, groups, hash builds, and collected results share a 64 MiB accounting budget for retained query state. This budget measures tracked structures and does not represent process RSS. Operators fail when they exceed the budget. External spilling is currently unsupported. The executor also limits joins to ten million candidate pairs per statement.

`EXPLAIN SELECT` returns the structured plan with access path, optional integer bounds, optional estimates, and ordered operators. `EXPLAIN ANALYZE SELECT` executes the query and includes candidate rows read from storage, rows passing WHERE, rows that would reach the visitor after LIMIT and OFFSET, join candidate pairs, tracked memory and elapsed microseconds. Candidates are logical rows, so these counts do not measure physical I/O. The TCP protocol transports this structure to clients.

Statistics reuse the existing catalog and redo commit path. This engine reads earlier database files. Earlier engines do not understand statistics catalog entries written by ANALYZE.
