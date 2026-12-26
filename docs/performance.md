# Performance

**Machine for all numbers:** virtual machine with an Intel Xeon at 2.10 GHz, 4 cores, 15 GB RAM,
Ubuntu 24.04, GCC 13.3 with `-O3`. Measured on 26 December 2026. Other machines will give other numbers,
and small differences between two runs are normal.

## Comparison with Python

`python3 bench/compare_with_python.py` with Python 3.13.18, pandas 3.0.5 and Polars 2.2.0. The median of
3 runs. Each run is a new process and includes start-up and reading the file, which was already in the
file cache. Memory is the highest physical memory use. For `fde` this includes the memory-mapped input
file, which the system can take back at any time.

### 5 million rows (279 MB)

#### Filter by tissue, compute log2, average per gene, show the top 10

| Tool | Time (s) | Compared with fde | Peak memory (MB) |
|---|---:|---:|---:|
| fde, 4 threads | 0.300 | 1.0x | 495 |
| fde, 1 thread | 1.031 | 3.4x | 432 |
| polars | 0.437 | 1.5x | 422 |
| pandas | 3.098 | 10.3x | 361 |

#### Count, mean, standard deviation and quartiles of 4 numeric columns

| Tool | Time (s) | Compared with fde | Peak memory (MB) |
|---|---:|---:|---:|
| fde, 4 threads | 0.443 | 1.0x | 637 |
| fde, 1 thread | 1.533 | 3.5x | 554 |
| polars | 0.512 | 1.2x | 558 |
| pandas | 2.734 | 6.2x | 389 |

#### Sort all rows by tissue and descending expression, write a CSV file

| Tool | Time (s) | Compared with fde | Peak memory (MB) |
|---|---:|---:|---:|
| fde, 4 threads | 1.329 | 1.0x | 765 |
| fde, 1 thread | 3.633 | 2.7x | 668 |
| polars | 2.193 | 1.7x | 1429 |
| pandas | 18.390 | 13.8x | 782 |

### 1 million rows (55 MB)

#### Filter by tissue, compute log2, average per gene, show the top 10

| Tool | Time (s) | Compared with fde | Peak memory (MB) |
|---|---:|---:|---:|
| fde, 4 threads | 0.073 | 1.0x | 108 |
| fde, 1 thread | 0.215 | 2.9x | 98 |
| polars | 0.268 | 3.7x | 165 |
| pandas | 0.930 | 12.7x | 129 |
| python | 1.493 | 20.4x | 71 |

#### Count, mean, standard deviation and quartiles of 4 numeric columns

| Tool | Time (s) | Compared with fde | Peak memory (MB) |
|---|---:|---:|---:|
| fde, 4 threads | 0.094 | 1.0x | 125 |
| fde, 1 thread | 0.302 | 3.2x | 101 |
| polars | 0.294 | 3.1x | 167 |
| pandas | 0.858 | 9.1x | 133 |
| python | 3.316 | 35.3x | 184 |

#### Sort all rows by tissue and descending expression, write a CSV file

| Tool | Time (s) | Compared with fde | Peak memory (MB) |
|---|---:|---:|---:|
| fde, 4 threads | 0.254 | 1.0x | 156 |
| fde, 1 thread | 0.636 | 2.5x | 134 |
| polars | 0.543 | 2.1x | 357 |
| pandas | 3.729 | 14.7x | 217 |
| python | 5.439 | 21.4x | 643 |

At 1 million rows, a noticeable part of the Python times is starting Python and importing libraries. The
5-million-row table is the better guide for large files.

## Individual algorithms

From `fde_bench` on 1 million rows. Times are in milliseconds.

| Operation | 1 thread | 2 threads | 4 threads | Speedup |
|---|---:|---:|---:|---:|
| Read CSV, all 7 columns (55 MB) | 282 | 136 | 73.5 | 3.8x |
| Read CSV, 2 of 7 columns | 168 | 87.1 | 48.9 | 3.4x |
| Write CSV | 211 | 110 | 56.4 | 3.7x |
| Filter with two number conditions | 2.86 | 1.37 | 0.83 | 3.5x |
| Filter text with `contains` | 0.94 | 0.56 | 0.37 | 2.6x |
| Compute `log2(expression + 1)` | 6.22 | 3.48 | 2.14 | 2.9x |
| Group by two columns, 3 aggregates | 35.4 | 22.1 | 16.2 | 2.2x |

Group by gains the least from threads: about 40,000 groups have to be merged by one thread at the end.

### Sorting algorithms

| 1 million rows | 1 thread | 2 threads | 4 threads |
|---|---:|---:|---:|
| Decimal numbers, `std::stable_sort` | 99.5 | | |
| Decimal numbers, merge sort | 106 | 54.5 | 28.6 |
| Decimal numbers, radix sort | 46.5 | 25.7 | 14.7 |
| Text (20,000 genes), `std::stable_sort` | 93.7 | | |
| Text, merge sort | 93.4 | 48.0 | 25.1 |
| Text, radix sort | 12.1 | 7.1 | 4.9 |

Radix sort is the default for this reason. Text sorts fastest because ranks of 20,000 genes differ in
only 2 of 8 bytes, so 6 of 8 passes are skipped.

### Search methods

Finding one ID among 1 million rows:

| Method | One lookup | Building the index |
|---|---:|---:|
| Scan every row | 1,537 µs | none |
| Sorted index (binary search) | 0.29 µs | 37.7 ms |
| Hash index | 0.025 µs | 93.4 ms |

Building the hash index costs as much as about 60 scans, so for a few lookups a scan is faster.

### Hash tables

Numbering 1 million keys, by number of distinct keys:

| | 100 | 20,000 | 1,000,000 |
|---|---:|---:|---:|
| `KeyMap` (this project) | 2.67 ms | 6.26 ms | 68.1 ms |
| `std::unordered_map` | 3.26 ms | 4.22 ms | 119 ms |

`KeyMap` wins clearly with many keys but loses in the middle. The keys in this test are the whole numbers
below the limit. The standard library uses such numbers directly as the bucket position, without mixing
them, which is ideal for exactly this input.

## What made a difference

**False sharing in the writer.** At first, writing 5 million rows took 980 ms with 1 thread and 1,137 ms
with 4. Each thread appended to its own `std::string`, but these strings sat next to each other in a
vector. Every append updates the string's size, and several of those sizes share one 64-byte cache line,
so the cores kept taking that line from each other. Building the text in a local variable and moving it
into the vector at the end reduced 1,137 ms to 356 ms.

**An array instead of a hash table.** Grouping by gene and condition took 94 ms with 1 thread. The keys
are dictionary codes, which are already small whole numbers, so hashing them was wasted work. Indexing an
array directly brought it down to 35 ms.

**Two passes instead of Welford's method.** Welford's formula for variance needs one division per value
(7.4 ms for 1 million rows). Computing each block's mean first and the deviations second takes 1.9 ms,
because both loops are simple and the block is still in the cache for the second one.

## Profiling

`--profile` prints the time of every step, and `--report FILE` writes the same as JSON:

```
step          time (ms)    share       rows out         MB/s
read              289.7    91.4%        5000000          962
filter             17.9     5.6%         442147            -
group               8.3     2.6%          33682            -
sort                1.2     0.4%              5            -
write               0.1     0.0%              5            -
total 317.1 ms with 4 thread(s), peak memory 536 MB
```

Reading takes most of the time in almost every query, which is why the reader got the most attention.

## Reproducing

```sh
cmake -S . -B build-bench -DFDE_BUILD_TESTS=OFF -DFDE_BUILD_BENCHMARKS=ON
cmake --build build-bench -j
build-bench/bench/fde_bench
pip install pandas polars
python3 bench/compare_with_python.py --fde build-bench/fde --rows 5000000
```
