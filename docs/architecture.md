# Architecture

## Overview

The engine is a library (`src/`, `include/fde/`). The command line (`apps/`) only parses arguments and
calls the library.

```mermaid
flowchart TD
  main[apps: arguments, commands] --> csv[csv_reader]
  main --> eval[expression, evaluate]
  main --> sort[sort]
  main --> group[group_by]
  main --> stats[statistics, correlation]
  main --> index[index]
  main --> writer[writer]
  csv --> mapped[mapped_file]
  csv & eval & sort & group & stats & index & writer --> table[table, column, dictionary, bitmap]
  sort & index & group --> key[order_key]
  group & index --> map[key_map]
  csv & eval & sort & group & stats & writer --> pool[thread_pool]
```

## Data layout

A table stores each column in its own contiguous array instead of storing row after row.

- A query that uses 2 of 7 columns only touches the memory of those 2.
- Neighbouring values have the same type, so loops are simple and the compiler can use SIMD.

**Text** is dictionary-encoded. Each distinct string is stored once, and rows hold a 4-byte code. For
5 million rows, the `tissue` column takes 20 MB. As `std::string` objects it would take 160 MB for the
32-byte objects alone. Text conditions also get fast: `tissue contains 'brain'` is evaluated once per
distinct tissue, and every row just looks up the answer. The cost is one hash lookup per row while
reading, and little benefit when every string is different.

**Missing values** are marked in a bitmap, one bit per row. Columns without missing values have no
bitmap, so the common case can skip the check. Columns never contain NaN, because NaN is not equal to
itself and breaks sorting and grouping.

## Reading CSV in parallel

Cutting a file into pieces is hard because of quotes. In this file, the second line break does not end
a record:

```
id,comment
1,"first line
second line"
```

A thread that starts in the middle cannot tell whether it is inside quotes. The reader uses a simple
fact: a position is inside quotes exactly when the number of quote characters before it is odd.

1. Every thread counts the quotes in its chunk.
2. A running total gives the state at the start of each chunk.
3. From there, the reader moves to the first line break outside quotes. Records start right after it.

This needs quotes to be well-formed, so a stray quote in an unquoted field is an error with a line
number. Accepting it could silently shift records.

**Types** are guessed from the first 1000 records. If a later value does not fit, for example `1.5` in
an integer column, the chunk notes the type it really needs, and only that column is parsed again. This
happens at most once per column, because the first pass has seen every value.

**Assembly.** Each chunk fills private arrays, so parsing needs no locks. Once all row counts are known,
each chunk's destination is known too, and the copies run in parallel. Text chunks have their own
dictionaries, which are merged in file order.

## Threads

`ThreadPool::parallel_for(n, body)` runs `body(0..n-1)`. Threads take the next task from an atomic
counter, so a thread with slow tasks simply takes fewer.

- **The caller works too.** Nested calls therefore cannot deadlock: when all workers are busy, the
  caller finishes its own tasks.
- **Errors are deterministic.** If several tasks fail, the error of the first task in order is
  reported. For a bad CSV file, that is always the first bad line of the file.
- **No shared writes.** Tasks write to separate ranges and results are combined afterwards. The only
  locks are in the pool itself. Tasks cover multiples of 64 rows, so two threads never write to the
  same word of a bitmap.
- **Results do not depend on the thread count.** Floating-point addition gives slightly different
  results in a different order. So the rows are always cut at the same places, whatever the number of
  threads, and partial results are merged in a fixed order.

## Expressions

`parse_expression` is a recursive descent parser that produces a syntax tree. The command line first
asks the tree which columns it needs and loads only those. The tree is then compiled into evaluators
that process batches of 1024 rows: one virtual call per batch, and simple loops inside.

`not` is moved down to the comparisons with De Morgan's laws. That makes missing values behave like in
SQL: `not (x > 5)` becomes `x <= 5`, which is also not true for a missing `x`.

## Algorithms and their cost

n is the number of rows, g the number of groups, m the number of matching rows, k the number of
aggregated columns, and p the number of threads.

| Operation | Time (one thread) | Extra memory | Notes |
|---|---|---|---|
| Read CSV | O(bytes) | up to one more copy of the columns | parallel by chunk |
| Filter | O(n) | O(m) | parallel by row range |
| Radix sort | O(b · n) | O(n) | b = key bytes that differ, at most 8 |
| Merge sort | O(n log n) | O(n) | merges are split between threads |
| Group by | O(n) expected | O(p' · g · k) | p' = partitions, at most 16 |
| Mean, variance | O(n) | O(1) per task | merged with Chan's formula |
| Quantiles | O(n) expected | O(n) | `nth_element` instead of sorting |
| Correlation of c columns | O(c² · n) | O(c²) | parallel by pair |
| Build hash index | O(n) expected | O(n) | |
| Look up in hash index | O(1 + m) expected | | |
| Look up in sorted index | O(log n + m) | | also answers ranges |

### Sorting

Every value is first mapped to a 64-bit unsigned integer that sorts the same way (`order_key.hpp`).
Integers get their sign bit flipped. Doubles get their sign bit flipped if positive, and all bits if
negative. Text uses its rank in the sorted dictionary. One sorting routine then handles all types, and
descending order just inverts the bits.

- **Radix sort** goes through the keys byte by byte, from the lowest, with a stable counting sort for
  each. Bytes that are equal in all keys are skipped, so dictionary ranks need only 1 to 3 passes.
- **Merge sort** gives each thread a part to sort and then merges. A naive parallel merge sort ends with
  one thread merging everything. Here, a binary search finds where each thread's share of the output
  begins in both inputs ("merge path"), so all threads work until the end.

To sort by several columns, the engine sorts by the last one first. Because every sort is stable, ties
keep the earlier order.

### Grouping

Each row first gets a dense group number (0, 1, 2, ...). The aggregates then index plain arrays. For
several columns, the pair (group so far, group in the next column) becomes the next key. Dictionary
codes and small key ranges use an array lookup, everything else uses the hash table in `key_map.hpp`.

Every partition of rows has its own arrays, merged at the end. With very many groups, merging would cost
more than it saves, so fewer partitions are used. In the extreme, when almost every row is its own
group, this step runs on one thread.

### Statistics

The textbook formula for variance, `mean(x²) - mean(x)²`, subtracts two large, nearly equal numbers. For
values around 10⁹ it can lose every correct digit. The engine sums squared deviations from the mean
instead, and there is a test for exactly this case.

## Decisions and alternatives

| Decision | Alternative | Reason |
|---|---|---|
| Contiguous columns | Lists of chunks, as in Apache Arrow | Simpler operators. The price is one copy after parsing. |
| Memory-mapped input | `read()` into a buffer | No second copy of the text. Pipes still use a buffer. |
| 32-bit row numbers | `size_t` | Half the memory for selections. The limit is 4 billion rows. |
| Each step finishes before the next | Streaming between operators | Easier to understand and measure. Needs more memory. |
| Write to a temporary file, then rename | Write in place | A crash never leaves half a result, and the output may replace the input. |
