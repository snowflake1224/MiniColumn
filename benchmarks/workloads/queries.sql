-- Q1
SELECT region, SUM(amount) AS total FROM sales GROUP BY region;
-- Q2
SELECT category, COUNT(*) AS total FROM sales WHERE amount > 500 GROUP BY category;
-- Q3
SELECT region, AVG(amount) AS avg_amount FROM sales WHERE quantity >= 3 AND cancelled = false GROUP BY region;
-- Q4
SELECT COUNT(*) FROM sales WHERE amount > 1000;
-- Q5
SELECT category, MIN(amount) AS minimum, MAX(amount) AS maximum FROM sales GROUP BY category;
-- P1: row-group pruning (order_id is ascending, so row groups cluster by it)
SELECT COUNT(*) FROM sales WHERE order_id > 900000;
-- P2
SELECT region, SUM(amount) AS total FROM sales WHERE order_id >= 500000 AND order_id < 550000 GROUP BY region;
