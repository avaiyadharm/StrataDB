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
                "SELECT id, (id + 1) * 2 AS adjusted FROM students WHERE id >= 1 "
                "ORDER BY adjusted DESC LIMIT 3 OFFSET 1",
                "SELECT id, name FROM students WHERE cgpa BETWEEN 8.0 AND 9.5 AND NOT name = 'Alice'",
                "SELECT id FROM students WHERE cgpa IS NULL OR (cgpa > 8.0 AND id < 5)",
                "SELECT id FROM students WHERE NOT (cgpa >= 8.0 OR cgpa IS NULL)",
                "SELECT id FROM students WHERE cgpa IS NULL AND (NULL OR id > 3)",
                "SELECT s.id, s.name FROM students AS s ORDER BY s.cgpa ASC, s.id DESC LIMIT 2",
                "SELECT id, (id + 3) / 2 AS cut FROM students WHERE id > 1",
                "CREATE TABLE departments (id INTEGER PRIMARY KEY, name VARCHAR(30))",
                "INSERT INTO departments VALUES (1, 'Engineering'), (2, 'Research'), (99, 'No match')",
                "SELECT d.name AS department, COUNT(*) AS n, AVG(s.cgpa) AS average "
                "FROM students AS s INNER JOIN departments AS d ON s.id = d.id GROUP BY d.name",
                "SELECT d.name AS department, COUNT(s.id) AS n, MIN(s.cgpa) AS minimum "
                "FROM departments AS d LEFT JOIN students AS s ON s.id = d.id GROUP BY d.name",
                "SELECT DISTINCT cgpa FROM students ORDER BY cgpa DESC LIMIT 3",
                "SELECT COUNT(*) AS n, SUM(id) AS total, MIN(id) AS low, MAX(id) AS high, AVG(id) AS mean FROM students WHERE id < 5",
                "CREATE TABLE faculties (id INTEGER PRIMARY KEY, label VARCHAR(30))",
                "INSERT INTO faculties VALUES (1, 'Science'), (2, 'Arts')",
                "SELECT f.label AS label, SUM(s.id) * 2 + COUNT(*) AS total "
                "FROM students AS s JOIN departments AS d ON s.id = d.id "
                "JOIN faculties AS f ON d.id = f.id GROUP BY f.label HAVING SUM(s.id) + COUNT(*) > 1",
                "SELECT d.id AS id, f.label AS label FROM departments AS d "
                "LEFT JOIN students AS s ON d.id = s.id LEFT JOIN faculties AS f ON s.id = f.id",
                "SELECT SUM(NULL) + 1 AS n FROM students",
                "SELECT COUNT(*) AS n FROM students HAVING MIN(NULL) > 1",
                "UPDATE students SET name = 'updated', cgpa = (id + cgpa) / 2 WHERE id > 1 AND cgpa IS NOT NULL",
                "SELECT id, name, cgpa FROM students",
                "DELETE FROM students WHERE (id + 1) < 7 OR cgpa BETWEEN 3 AND 4",
                "SELECT id, name, cgpa FROM students",
                "DROP TABLE tallies",
            ])
            for statement in statements:
                verify(shell, file, oracle, statement + ";")
    print(f"SQLite differential check passed for {len(statements)} statements")


if __name__ == "__main__":
    main(sys.argv[1])
