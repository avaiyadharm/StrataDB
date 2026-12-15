"""Compare StrataDB's supported SQL with SQLite over deterministic statements."""

import random
import sqlite3
import subprocess
import sys
import tempfile
from pathlib import Path


def cell(value):
    if value is None:
        return "NULL"
    if isinstance(value, float):
        return format(value, ".17g")
    return str(value)


def verify(shell, file, oracle, statement):
    cursor = oracle.execute(statement)
    result = subprocess.run([shell, str(file)], input=statement, text=True,
                            capture_output=True, check=False)
    if result.returncode:
        raise AssertionError(f"{statement}\n{result.stderr}")
    lines = result.stdout.splitlines()
    if cursor.description:
        expected_header = "\t".join(column[0] for column in cursor.description)
        expected_rows = sorted("\t".join(map(cell, row)) for row in cursor)
        assert lines[0] == expected_header, (statement, lines[0], expected_header)
        assert sorted(lines[1:]) == expected_rows, (statement, lines[1:], expected_rows)
    else:
        assert lines == [f"OK {max(0, cursor.rowcount)}"], (statement, lines)


def main(shell):
    with tempfile.TemporaryDirectory(prefix="stratadb-differential-") as directory:
        file = Path(directory) / "test.sdb"
        with sqlite3.connect(":memory:") as oracle:
            statements = [
                "CREATE TABLE students (id INTEGER PRIMARY KEY, name VARCHAR(30), cgpa DOUBLE)",
                "CREATE TABLE tallies (id BIGINT, score INTEGER)",
                "INSERT INTO tallies VALUES (9007199254740993, 17)",
                "INSERT INTO students VALUES (1, 'Alice', 8.5), (2, 'O''Brien', NULL)",
                "SELECT name, cgpa FROM students WHERE cgpa > 8.0",
                "SELECT id FROM students WHERE cgpa IS NULL",
                "SELECT * FROM tallies WHERE id = 9007199254740993",
                "UPDATE students SET cgpa = 9.25 WHERE id = 2",
                "SELECT * FROM students WHERE id = 2",
                "CREATE INDEX score_idx ON tallies (score)",
                "SELECT * FROM tallies WHERE score = 17",
                "DROP INDEX score_idx",
                "INSERT INTO students (name, id) VALUES ('Casey', 99)",
                "UPDATE students SET cgpa = cgpa + 0.5 WHERE id <= 2",
                "SELECT * FROM students WHERE id > 1",
            ]
            generator = random.Random(1729)
            for i in range(3, 13):
                score = generator.randrange(20, 41) / 4
                statements.append(f"INSERT INTO students VALUES ({i}, 'student_{i}', {score})")
            for _ in range(8):
                i = generator.randrange(3, 13)
                statements.append(f"SELECT name, cgpa FROM students WHERE id = {i}")
                if generator.randrange(2):
                    statements.append(f"DELETE FROM students WHERE id = {i}")
            statements.extend([
                "SELECT * FROM students WHERE cgpa >= 8.0",
                "UPDATE students SET cgpa = 7.5 WHERE cgpa > 9",
                "SELECT * FROM students WHERE cgpa IS NOT NULL",
                "DROP TABLE tallies",
            ])
            for statement in statements:
                verify(shell, file, oracle, statement + ";")
    print(f"SQLite differential check passed for {len(statements)} statements")


if __name__ == "__main__":
    main(sys.argv[1])
