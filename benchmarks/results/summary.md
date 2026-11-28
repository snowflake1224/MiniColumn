# MiniColumn benchmark results

- dataset rows: 1000000, row group size: 65536, batch size: 2048, seed: 42
- repetitions per measurement: 5 (after 1 warm-up); reported time is the **median**
- hardware threads on this machine: 2
- build: optimised (NDEBUG)
- compiler: 13.3.0

## row_vs_columnar

| query | variant | threads | median ms | min ms | max ms | Mrows/s | speed-up vs first variant | row groups skipped | MB read |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Q1 | row_baseline | 1 | 193.07 | 191.55 | 205.81 | 5.2 | 1.00x | 0 / 16 | 53.6 |
| Q1 | columnar_unoptimized | 1 | 115.88 | 115.25 | 118.23 | 8.6 | 1.67x | 0 / 16 | 53.6 |
| Q1 | columnar_optimized | 1 | 68.99 | 67.35 | 73.87 | 14.5 | 2.80x | 0 / 16 | 17.1 |
| Q2 | row_baseline | 1 | 175.75 | 169.83 | 250.88 | 5.7 | 1.00x | 0 / 16 | 53.6 |
| Q2 | columnar_unoptimized | 1 | 135.99 | 110.52 | 147.54 | 7.4 | 1.29x | 0 / 16 | 53.6 |
| Q2 | columnar_optimized | 1 | 60.73 | 60.67 | 75.79 | 16.5 | 2.89x | 0 / 16 | 19.2 |
| Q3 | row_baseline | 1 | 202.01 | 201.04 | 281.33 | 5.0 | 1.00x | 0 / 16 | 53.6 |
| Q3 | columnar_unoptimized | 1 | 143.46 | 141.65 | 156.53 | 7.0 | 1.41x | 0 / 16 | 53.6 |
| Q3 | columnar_optimized | 1 | 88.94 | 86.85 | 95.21 | 11.2 | 2.27x | 0 / 16 | 26.3 |
| Q4 | row_baseline | 1 | 146.36 | 145.68 | 153.24 | 6.8 | 1.00x | 0 / 16 | 53.6 |
| Q4 | columnar_unoptimized | 1 | 86.69 | 84.48 | 88.11 | 11.5 | 1.69x | 0 / 16 | 53.6 |
| Q4 | columnar_optimized | 1 | 11.98 | 11.92 | 12.25 | 83.5 | 12.21x | 0 / 16 | 8.1 |
| Q5 | row_baseline | 1 | 190.41 | 188.79 | 194.62 | 5.3 | 1.00x | 0 / 16 | 53.6 |
| Q5 | columnar_unoptimized | 1 | 115.41 | 115.03 | 117.11 | 8.7 | 1.65x | 0 / 16 | 53.6 |
| Q5 | columnar_optimized | 1 | 76.45 | 75.87 | 79.10 | 13.1 | 2.49x | 0 / 16 | 19.2 |

## threads

| query | variant | threads | median ms | min ms | max ms | Mrows/s | speed-up vs first variant | row groups skipped | MB read |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Q1 | 1_thread | 1 | 66.99 | 66.96 | 67.51 | 14.9 | 1.00x | 0 / 16 | 17.1 |
| Q1 | 2_threads | 2 | 50.66 | 37.17 | 56.39 | 19.7 | 1.32x | 0 / 16 | 17.1 |
| Q1 | 4_threads | 4 | 36.31 | 36.00 | 37.33 | 27.5 | 1.84x | 0 / 16 | 17.1 |
| Q2 | 1_thread | 1 | 59.94 | 59.85 | 60.15 | 16.7 | 1.00x | 0 / 16 | 19.2 |
| Q2 | 2_threads | 2 | 44.58 | 42.22 | 61.01 | 22.4 | 1.34x | 0 / 16 | 19.2 |
| Q2 | 4_threads | 4 | 33.67 | 32.11 | 44.44 | 29.7 | 1.78x | 0 / 16 | 19.2 |
| Q3 | 1_thread | 1 | 86.96 | 86.64 | 87.28 | 11.5 | 1.00x | 0 / 16 | 26.3 |
| Q3 | 2_threads | 2 | 51.31 | 48.78 | 56.03 | 19.5 | 1.69x | 0 / 16 | 26.3 |
| Q3 | 4_threads | 4 | 52.97 | 50.40 | 60.74 | 18.9 | 1.64x | 0 / 16 | 26.3 |
| Q4 | 1_thread | 1 | 11.96 | 11.74 | 12.06 | 83.6 | 1.00x | 0 / 16 | 8.1 |
| Q4 | 2_threads | 2 | 6.37 | 6.29 | 6.66 | 157.0 | 1.88x | 0 / 16 | 8.1 |
| Q4 | 4_threads | 4 | 6.45 | 6.40 | 6.65 | 155.0 | 1.85x | 0 / 16 | 8.1 |
| Q5 | 1_thread | 1 | 76.10 | 76.00 | 77.30 | 13.1 | 1.00x | 0 / 16 | 19.2 |
| Q5 | 2_threads | 2 | 40.66 | 40.16 | 42.19 | 24.6 | 1.87x | 0 / 16 | 19.2 |
| Q5 | 4_threads | 4 | 41.70 | 39.85 | 43.52 | 24.0 | 1.82x | 0 / 16 | 19.2 |

## optimizer

| query | variant | threads | median ms | min ms | max ms | Mrows/s | speed-up vs first variant | row groups skipped | MB read |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Q1 | none | 1 | 117.82 | 113.92 | 162.43 | 8.5 | 1.00x | 0 / 16 | 53.6 |
| Q1 | projection_pushdown_only | 1 | 67.14 | 66.79 | 67.26 | 14.9 | 1.75x | 0 / 16 | 17.1 |
| Q1 | predicate_pushdown_only | 1 | 114.30 | 113.58 | 120.99 | 8.7 | 1.03x | 0 / 16 | 53.6 |
| Q1 | all_rules | 1 | 67.20 | 66.88 | 67.77 | 14.9 | 1.75x | 0 / 16 | 17.1 |
| Q2 | none | 1 | 108.65 | 107.99 | 109.20 | 9.2 | 1.00x | 0 / 16 | 53.6 |
| Q2 | projection_pushdown_only | 1 | 59.81 | 59.70 | 59.98 | 16.7 | 1.82x | 0 / 16 | 19.2 |
| Q2 | predicate_pushdown_only | 1 | 109.24 | 108.41 | 125.73 | 9.2 | 0.99x | 0 / 16 | 53.6 |
| Q2 | all_rules | 1 | 60.32 | 59.91 | 68.99 | 16.6 | 1.80x | 0 / 16 | 19.2 |
| Q3 | none | 1 | 149.84 | 141.47 | 158.43 | 6.7 | 1.00x | 0 / 16 | 53.6 |
| Q3 | projection_pushdown_only | 1 | 87.31 | 86.45 | 107.74 | 11.5 | 1.72x | 0 / 16 | 26.3 |
| Q3 | predicate_pushdown_only | 1 | 145.71 | 140.73 | 183.88 | 6.9 | 1.03x | 0 / 16 | 53.6 |
| Q3 | all_rules | 1 | 87.25 | 87.13 | 90.29 | 11.5 | 1.72x | 0 / 16 | 26.3 |
| Q4 | none | 1 | 85.55 | 84.93 | 88.65 | 11.7 | 1.00x | 0 / 16 | 53.6 |
| Q4 | projection_pushdown_only | 1 | 12.20 | 11.92 | 12.26 | 82.0 | 7.01x | 0 / 16 | 8.1 |
| Q4 | predicate_pushdown_only | 1 | 88.35 | 86.44 | 113.43 | 11.3 | 0.97x | 0 / 16 | 53.6 |
| Q4 | all_rules | 1 | 14.65 | 14.31 | 15.01 | 68.3 | 5.84x | 0 / 16 | 8.1 |
| Q5 | none | 1 | 135.69 | 125.70 | 148.80 | 7.4 | 1.00x | 0 / 16 | 53.6 |
| Q5 | projection_pushdown_only | 1 | 78.13 | 76.57 | 79.58 | 12.8 | 1.74x | 0 / 16 | 19.2 |
| Q5 | predicate_pushdown_only | 1 | 116.36 | 116.09 | 118.45 | 8.6 | 1.17x | 0 / 16 | 53.6 |
| Q5 | all_rules | 1 | 77.40 | 76.56 | 78.05 | 12.9 | 1.75x | 0 / 16 | 19.2 |

## projection

| query | variant | threads | median ms | min ms | max ms | Mrows/s | speed-up vs first variant | row groups skipped | MB read |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Q1 | all_columns_read | 1 | 116.76 | 115.03 | 119.33 | 8.6 | 1.00x | 0 / 16 | 53.6 |
| Q1 | required_columns_only | 1 | 67.68 | 67.25 | 77.68 | 14.8 | 1.73x | 0 / 16 | 17.1 |
| Q2 | all_columns_read | 1 | 112.14 | 108.39 | 147.61 | 8.9 | 1.00x | 0 / 16 | 53.6 |
| Q2 | required_columns_only | 1 | 82.22 | 59.88 | 83.81 | 12.2 | 1.36x | 0 / 16 | 19.2 |
| Q3 | all_columns_read | 1 | 168.44 | 157.39 | 189.20 | 5.9 | 1.00x | 0 / 16 | 53.6 |
| Q3 | required_columns_only | 1 | 93.64 | 89.25 | 95.33 | 10.7 | 1.80x | 0 / 16 | 26.3 |
| Q4 | all_columns_read | 1 | 88.38 | 85.80 | 109.35 | 11.3 | 1.00x | 0 / 16 | 53.6 |
| Q4 | required_columns_only | 1 | 12.30 | 12.01 | 12.65 | 81.3 | 7.18x | 0 / 16 | 8.1 |
| Q5 | all_columns_read | 1 | 127.30 | 118.37 | 153.55 | 7.9 | 1.00x | 0 / 16 | 53.6 |
| Q5 | required_columns_only | 1 | 84.35 | 78.56 | 89.92 | 11.9 | 1.51x | 0 / 16 | 19.2 |

## pruning

| query | variant | threads | median ms | min ms | max ms | Mrows/s | speed-up vs first variant | row groups skipped | MB read |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| P1 | pruning_off | 1 | 8.23 | 7.53 | 9.02 | 121.5 | 1.00x | 0 / 16 | 8.1 |
| P1 | pruning_on | 1 | 1.63 | 1.60 | 1.66 | 612.2 | 5.04x | 13 / 16 | 1.2 |
| P2 | pruning_off | 1 | 36.24 | 34.31 | 45.69 | 27.6 | 1.00x | 0 / 16 | 25.2 |
| P2 | pruning_on | 1 | 7.21 | 7.17 | 7.67 | 138.8 | 5.03x | 14 / 16 | 3.3 |

## Queries

- **P1**: `SELECT COUNT(*) FROM sales WHERE order_id > 900000`
- **P2**: `SELECT region, SUM(amount) AS total FROM sales WHERE order_id >= 500000 AND order_id < 550000 GROUP BY region`
- **Q1**: `SELECT region, SUM(amount) AS total FROM sales GROUP BY region`
- **Q2**: `SELECT category, COUNT(*) AS total FROM sales WHERE amount > 500 GROUP BY category`
- **Q3**: `SELECT region, AVG(amount) AS avg_amount FROM sales WHERE quantity >= 3 AND cancelled = false GROUP BY region`
- **Q4**: `SELECT COUNT(*) FROM sales WHERE amount > 1000`
- **Q5**: `SELECT category, MIN(amount) AS minimum, MAX(amount) AS maximum FROM sales GROUP BY category`
