-- Run with:  ./build/querycraft demo.db < examples/demo.sql
CREATE TABLE IF NOT EXISTS students (
  id INTEGER PRIMARY KEY,
  name TEXT NOT NULL,
  branch TEXT NOT NULL,
  cgpa REAL,
  year INTEGER
);

INSERT INTO students VALUES
  (1, 'Aditi', 'CSE', 9.1, 3),
  (2, 'Rahul', 'ECE', 8.4, 3),
  (3, 'Sana', 'CSE', 8.8, 2),
  (4, 'Vikram', 'ME', 7.9, 4),
  (5, 'Ishaan', 'CSE', NULL, 1);

SELECT name, cgpa FROM students WHERE branch = 'CSE' ORDER BY cgpa DESC;
SELECT branch, COUNT(*) AS students, AVG(cgpa) AS avg_cgpa FROM students GROUP BY branch;
UPDATE students SET cgpa = 8.2 WHERE id = 5;
DELETE FROM students WHERE year = 4;
EXPLAIN SELECT * FROM students WHERE id = 3;
EXPLAIN SELECT * FROM students WHERE branch = 'CSE';
