// Micro-benchmarks for the individual building blocks. Run with:
//   build-bench/bench/fde_bench --benchmark_filter=Sort
//
// The number after the slash is the number of threads, unless the benchmark says otherwise. All
// times are wall-clock times ("UseRealTime"), because CPU time would hide the effect of threads.

#include <benchmark/benchmark.h>

#include <algorithm>
#include <cstdint>
#include <numeric>
#include <string>
#include <unordered_map>
#include <vector>

#include "fde/csv_reader.hpp"
#include "fde/evaluate.hpp"
#include "fde/generator.hpp"
#include "fde/group_by.hpp"
#include "fde/index.hpp"
#include "fde/order_key.hpp"
#include "fde/sort.hpp"
#include "fde/statistics.hpp"
#include "fde/writer.hpp"

namespace fde {
namespace {

constexpr std::size_t kRows = 1'000'000;

const Table& data() {
  static const Table table = [] {
    ThreadPool pool;
    return generate_expression_data({.rows = kRows, .genes = 20'000, .seed = 42}, pool);
  }();
  return table;
}

const std::string& csv() {
  static const std::string text = [] {
    ThreadPool pool;
    return format_table(data(), OutputFormat::Csv, ',', pool);
  }();
  return text;
}

std::size_t threads_of(const benchmark::State& state) {
  return static_cast<std::size_t>(state.range(0));
}

void count_rows(benchmark::State& state, std::size_t rows = kRows) {
  state.SetItemsProcessed(state.iterations() * static_cast<std::int64_t>(rows));
}

#define FDE_THREADS ->Arg(1)->Arg(2)->Arg(4)->UseRealTime()->Unit(benchmark::kMillisecond)

// ---------------------------------------------------------------------------------------------
// CSV

void BM_ReadCsv(benchmark::State& state) {
  ThreadPool pool(threads_of(state));
  for (auto _ : state) benchmark::DoNotOptimize(read_csv(csv(), {}, pool));
  state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(csv().size()));
}
BENCHMARK(BM_ReadCsv) FDE_THREADS;

void BM_ReadCsvTwoColumns(benchmark::State& state) {
  ThreadPool pool(threads_of(state));
  CsvReadOptions options;
  options.columns = {"gene", "expression"};
  for (auto _ : state) benchmark::DoNotOptimize(read_csv(csv(), options, pool));
  state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(csv().size()));
}
BENCHMARK(BM_ReadCsvTwoColumns) FDE_THREADS;

void BM_WriteCsv(benchmark::State& state) {
  ThreadPool pool(threads_of(state));
  for (auto _ : state) write_table(data(), "/dev/null", OutputFormat::Csv, ',', pool);
  state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(csv().size()));
}
BENCHMARK(BM_WriteCsv) FDE_THREADS;

// ---------------------------------------------------------------------------------------------
// Filtering and computing

void BM_FilterNumber(benchmark::State& state) {
  ThreadPool pool(threads_of(state));
  const Expr condition = parse_expression("expression > 20 and age <= 40");
  for (auto _ : state) benchmark::DoNotOptimize(filter_rows(data(), condition, pool));
  count_rows(state);
}
BENCHMARK(BM_FilterNumber) FDE_THREADS;

void BM_FilterText(benchmark::State& state) {
  ThreadPool pool(threads_of(state));
  const Expr condition = parse_expression("tissue contains 'brain'");
  for (auto _ : state) benchmark::DoNotOptimize(filter_rows(data(), condition, pool));
  count_rows(state);
}
BENCHMARK(BM_FilterText) FDE_THREADS;

void BM_ComputeLog2(benchmark::State& state) {
  ThreadPool pool(threads_of(state));
  const Expr expression = parse_expression("log2(expression + 1)");
  for (auto _ : state) benchmark::DoNotOptimize(compute_column(data(), expression, pool));
  count_rows(state);
}
BENCHMARK(BM_ComputeLog2) FDE_THREADS;

// ---------------------------------------------------------------------------------------------
// Sorting: the same rows with each algorithm

void sort_benchmark(benchmark::State& state, SortAlgorithm algorithm, const char* column) {
  ThreadPool pool(threads_of(state));
  const OrderKeys keys(data().column(column));
  std::vector<KeyedRow> unsorted(kRows);
  for (std::size_t i = 0; i < kRows; ++i) unsorted[i] = {keys[i], static_cast<RowId>(i)};
  for (auto _ : state) {
    state.PauseTiming();
    std::vector<KeyedRow> rows = unsorted;
    state.ResumeTiming();
    sort_keyed_rows(rows, algorithm, pool);
    benchmark::DoNotOptimize(rows.data());
  }
  count_rows(state);
}
BENCHMARK_CAPTURE(sort_benchmark, FloatStd, SortAlgorithm::Standard, "expression")
    ->Arg(1)
    ->UseRealTime()
    ->Unit(benchmark::kMillisecond);
BENCHMARK_CAPTURE(sort_benchmark, FloatMerge, SortAlgorithm::Merge, "expression") FDE_THREADS;
BENCHMARK_CAPTURE(sort_benchmark, FloatRadix, SortAlgorithm::Radix, "expression") FDE_THREADS;
BENCHMARK_CAPTURE(sort_benchmark, TextStd, SortAlgorithm::Standard, "gene")
    ->Arg(1)
    ->UseRealTime()
    ->Unit(benchmark::kMillisecond);
BENCHMARK_CAPTURE(sort_benchmark, TextMerge, SortAlgorithm::Merge, "gene") FDE_THREADS;
BENCHMARK_CAPTURE(sort_benchmark, TextRadix, SortAlgorithm::Radix, "gene") FDE_THREADS;

// ---------------------------------------------------------------------------------------------
// Searching: one lookup of a sample_id in a million rows

std::vector<std::string> some_ids() {
  std::vector<std::string> ids;
  for (std::size_t i = 0; i < 1024; ++i) ids.push_back(std::to_string(i * 7919 % kRows + 1));
  return ids;
}

void BM_SearchScan(benchmark::State& state) {
  const std::vector<std::string> ids = some_ids();
  std::size_t next = 0;
  for (auto _ : state) {
    benchmark::DoNotOptimize(scan_for(data().column("sample_id"), ids[next++ % ids.size()]));
  }
}
BENCHMARK(BM_SearchScan);

void BM_SearchSortedIndex(benchmark::State& state) {
  ThreadPool pool;
  const SortedIndex index(data().column("sample_id"), pool);
  const std::vector<std::string> ids = some_ids();
  std::size_t next = 0;
  for (auto _ : state) benchmark::DoNotOptimize(index.find(ids[next++ % ids.size()]));
}
BENCHMARK(BM_SearchSortedIndex);

void BM_SearchHashIndex(benchmark::State& state) {
  const HashIndex index(data().column("sample_id"));
  const std::vector<std::string> ids = some_ids();
  std::size_t next = 0;
  for (auto _ : state) benchmark::DoNotOptimize(index.find(ids[next++ % ids.size()]));
}
BENCHMARK(BM_SearchHashIndex);

void BM_BuildSortedIndex(benchmark::State& state) {
  ThreadPool pool(1);
  for (auto _ : state) benchmark::DoNotOptimize(SortedIndex(data().column("sample_id"), pool));
}
BENCHMARK(BM_BuildSortedIndex)->Unit(benchmark::kMillisecond);

void BM_BuildHashIndex(benchmark::State& state) {
  for (auto _ : state) benchmark::DoNotOptimize(HashIndex(data().column("sample_id")));
}
BENCHMARK(BM_BuildHashIndex)->Unit(benchmark::kMillisecond);

// ---------------------------------------------------------------------------------------------
// Our hash table against the standard one: number a million keys. The argument is the number of
// distinct keys.

template <typename NumberKey>
void number_keys(benchmark::State& state, NumberKey make_map) {
  const auto distinct = static_cast<std::uint64_t>(state.range(0));
  std::vector<std::uint64_t> keys(kRows);
  for (std::size_t i = 0; i < kRows; ++i) keys[i] = i * 2654435761U % distinct;
  for (auto _ : state) {
    auto number = make_map();
    std::uint64_t total = 0;
    for (const std::uint64_t key : keys) total += number(key);
    benchmark::DoNotOptimize(total);
  }
  count_rows(state);
}
void BM_KeyMap(benchmark::State& state) {
  number_keys(state, [] {
    return [map = KeyMap()](std::uint64_t key) mutable { return map.id_for(key); };
  });
}
void BM_StdUnorderedMap(benchmark::State& state) {
  number_keys(state, [] {
    return [map = std::unordered_map<std::uint64_t, std::uint32_t>()](std::uint64_t key) mutable {
      return map.try_emplace(key, static_cast<std::uint32_t>(map.size())).first->second;
    };
  });
}
BENCHMARK(BM_KeyMap)->Arg(100)->Arg(20'000)->Arg(1'000'000)->Unit(benchmark::kMillisecond);
BENCHMARK(BM_StdUnorderedMap)->Arg(100)->Arg(20'000)->Arg(1'000'000)->Unit(benchmark::kMillisecond);

// ---------------------------------------------------------------------------------------------
// Statistics

void BM_MomentsTwoPass(benchmark::State& state) {
  ThreadPool pool(threads_of(state));
  for (auto _ : state) benchmark::DoNotOptimize(compute_moments(data().column("p_value"), pool));
  count_rows(state);
}
BENCHMARK(BM_MomentsTwoPass) FDE_THREADS;

void BM_MomentsWelford(benchmark::State& state) {
  const auto values = data().column("p_value").doubles();
  for (auto _ : state) {
    Moments moments;
    for (const double value : values) moments.add(value);
    benchmark::DoNotOptimize(moments);
  }
  count_rows(state);
}
BENCHMARK(BM_MomentsWelford)->Unit(benchmark::kMillisecond);

void BM_GroupBy(benchmark::State& state) {
  ThreadPool pool(threads_of(state));
  const std::vector<std::string> keys{"gene", "condition"};
  const auto aggregates = parse_aggregates("count(), mean(expression), std(expression)");
  for (auto _ : state) benchmark::DoNotOptimize(group_by(data(), keys, aggregates, pool));
  count_rows(state);
}
BENCHMARK(BM_GroupBy) FDE_THREADS;

}  // namespace

// Creates the shared data now, so that the first benchmark is not charged for it.
void prepare_data() { benchmark::DoNotOptimize(csv().data()); }

}  // namespace fde

int main(int argc, char** argv) {
  benchmark::Initialize(&argc, argv);
  if (benchmark::ReportUnrecognizedArguments(argc, argv)) return 1;
  fde::prepare_data();
  benchmark::RunSpecifiedBenchmarks();
  return 0;
}
