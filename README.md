# fast-data-engine

[![CI](https://github.com/PavanPancholi/fast-data-engine/actions/workflows/ci.yml/badge.svg)](https://github.com/PavanPancholi/fast-data-engine/actions/workflows/ci.yml)

`fde` is a command-line tool, written from scratch in C++20, that filters, transforms, sorts, groups
and summarizes large CSV files on all CPU cores. It has no runtime dependencies beyond the C++
standard library.

On a 5-million-row gene expression file (279 MB) with 4 cores, it answered three typical questions
**6 to 14 times faster than pandas** and 1.2 to 1.7 times faster than Polars.
[How this was measured](#performance)

```console
$ fde generate --rows 5000000 -o data.csv
$ fde query data.csv \
      --where "tissue contains 'brain' and log2(expression + 1) > 3" \
      --group-by gene,condition --agg "count(), mean(expression), std(expression)" \
      --sort -mean_expression --limit 5 --format text --profile
gene        condition  count  mean_expression  std_expression
----------  ---------  -----  ---------------  --------------
GENE008129  treated       13          4418.87         1644.42
GENE006741  treated       16          3633.83         1054.25
GENE007410  treated       12          2675.16         1530.08
GENE017245  treated       17          2456.58         707.221
GENE011193  treated       16          2293.39         420.413
step          time (ms)    share       rows out         MB/s
read              289.7    91.4%        5000000          962
filter             17.9     5.6%         442147            -
group               8.3     2.6%          33682            -
sort                1.2     0.4%              5            -
write               0.1     0.0%              5            -
total 317.1 ms with 4 thread(s), peak memory 536 MB
```

The data is synthetic and has no biological meaning.

## What it does

- **Reads CSV in parallel**, including quoted fields with line breaks inside. Column types are detected
  automatically, and only the columns a query needs are converted.
- **Filters and computes** with a small expression language, with SQL rules for missing values.
- **Sorts** with a parallel radix sort or a parallel merge sort, both written for this project.
- **Groups** by any number of columns, with count, sum, mean, min, max, standard deviation and variance.
- **Summarizes** columns (mean, standard deviation, exact quartiles) and computes correlations.
- **Looks up** rows by value with a hash index, a sorted index or a plain scan.
- **Exports** CSV, JSON Lines or aligned text, and reports the time of every step (`--profile`, `--report`).

Results are identical for any number of threads, down to the last bit.

## Build

You need CMake 3.20 or newer and a C++20 compiler. GCC 13 and Clang 18 on Linux are tested.

```sh
cmake -S . -B build
cmake --build build -j
./build/fde help
```

Or with Docker:

```sh
docker build -t fde .
docker run --rm -v "$PWD:/data" fde stats data.csv
```

## Examples

```sh
fde info data.csv                                  # columns, types, missing values, memory
fde stats data.csv --columns age,expression        # mean, standard deviation, quartiles
fde corr data.csv                                  # correlation matrix
fde lookup data.csv --column gene --values-file genes.txt -o subset.csv
fde query data.csv --where "p_value < 0.05 and condition == 'treated'" --sort p_value -o hits.csv
fde query data.csv --derive "level = log2(expression + 1)" --select gene,level --format jsonl
zcat data.csv.gz | fde stats -                     # read from a pipe
```

`fde help` lists every option.

## Performance

All numbers come from one virtual machine: Intel Xeon at 2.10 GHz, 4 cores, 15 GB RAM, Ubuntu 24.04,
GCC 13.3 with `-O3`, Python 3.13.18, pandas 3.0.5 and Polars 2.2.0. Every run is a new process and
includes start-up and reading the file. The table shows the median of 3 runs on 5 million rows.

| Job | fde, 4 threads | fde, 1 thread | Polars | pandas |
|---|---:|---:|---:|---:|
| Filter, log2, mean per gene, top 10 | **0.30 s** | 1.03 s | 0.44 s | 3.10 s |
| Statistics of 4 columns | **0.44 s** | 1.53 s | 0.51 s | 2.73 s |
| Sort by 2 columns and write a CSV file | **1.33 s** | 3.63 s | 2.19 s | 18.39 s |

Two things to keep in mind. pandas mostly uses one core, so the "1 thread" column is the comparison
per core. And Polars supports far more operations and file formats than this project does.

Run it yourself with `python3 bench/compare_with_python.py --rows 5000000`. The script also checks that
all tools compute the same answer. [docs/performance.md](docs/performance.md) has memory use, results for
each algorithm, and the optimizations that made a difference.

## How it works

```mermaid
flowchart LR
  file[CSV file] -->|memory map| split[Split at record<br/>boundaries]
  split --> p1[Parse chunk 1]
  split --> p2[Parse chunk 2]
  split --> pn[Parse chunk n]
  p1 & p2 & pn --> table[(Column table)]
  table --> filter[Filter] --> derive[Compute] --> group[Group] --> sort[Sort]
  sort --> write[Format blocks<br/>in parallel] --> out[CSV, JSON or text]
  pool{{Thread pool}} -.-> split & filter & group & sort & write
```

[docs/architecture.md](docs/architecture.md) explains the design decisions, the algorithms and their
time and memory costs.

```
include/fde/   public headers, one per component
src/           the engine, a library without any command-line code
apps/          the fde command
tests/         unit tests (GoogleTest) and integration tests (pytest)
bench/         micro-benchmarks (Google Benchmark) and the comparison with Python
docs/          architecture and performance notes
```

## Tests

```sh
pip install -r tests/integration/requirements.txt    # optional, for the integration tests
ctest --test-dir build --output-on-failure
```

- **Unit tests** cover each component, including random CSV files cut into chunks of every awkward size.
- **Integration tests** run the real program on 150,000 random rows and compare its answers with pandas.
- **Sanitizers** check for memory errors, undefined behavior and data races, and Valgrind checks for
  leaks. Try one with `cmake -S . -B build-asan -DFDE_SANITIZE=address,undefined`.

All of this runs on every push with GitHub Actions.

## Limits

- The columns a query uses must fit in memory. The CSV text itself does not have to.
- Arithmetic and statistics use double precision, so integers above 2^53 are rounded there. Comparing,
  sorting and grouping integers is exact.
- There are no joins, and dates are treated as text.
- Linux only so far. macOS should need few changes but has not been tested.

## License

[MIT](LICENSE)
