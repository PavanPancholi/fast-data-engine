#include "commands.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

#include "arguments.hpp"
#include "fde/csv_reader.hpp"
#include "fde/error.hpp"
#include "fde/evaluate.hpp"
#include "fde/expression.hpp"
#include "fde/generator.hpp"
#include "fde/group_by.hpp"
#include "fde/index.hpp"
#include "fde/log.hpp"
#include "fde/mapped_file.hpp"
#include "fde/profiler.hpp"
#include "fde/sort.hpp"
#include "fde/statistics.hpp"
#include "fde/writer.hpp"

namespace fde::cli {
namespace {

constexpr std::string_view kHelp =
    R"(fde - fast data engine for large CSV files

Usage: fde <command> [file] [options]        (use "-" as the file to read from stdin)

Commands
  info FILE       Show column names, types, missing values and memory use
  stats FILE      Show count, mean, standard deviation and quartiles of every column
  query FILE      Derive, filter, group, sort and export rows
  corr FILE       Show the Pearson correlation between numeric columns
  lookup FILE     Find rows by exact value, using a hash index
  generate        Write a synthetic gene expression data set

Query options, applied in this order
  --derive 'NAME = EXPRESSION'   Add a computed column (repeatable)
  --where CONDITION              Keep only matching rows
  --group-by COLUMNS             Make one row per distinct combination
  --agg AGGREGATES               count(), sum(x), mean(x), min(x), max(x), std(x), var(x)
  --sort COLUMNS                 Sort; put - in front of a name for descending order
  --sort-algorithm NAME          auto (default), std, merge or radix
  --select COLUMNS               Keep only these columns, in this order
  --limit N                      Keep only the first N rows

Expressions
  tissue == 'liver' and log2(expression + 1) > 3
  gene in ('BRCA1', 'TP53') or not (age >= 65)
  expression is not null, gene contains 'BRCA', `odd column name` < 5

Lookup options
  --column NAME                  Column to search
  --values LIST                  Comma-separated values
  --values-file PATH             One value per line
  --method NAME                  hash (default), sorted or scan

Generate options
  --rows N, --genes N, --seed N

Other options
  --columns LIST                 stats, corr: use only these columns
  -o, --output PATH              Write the result to a file instead of stdout
  --format NAME                  csv, jsonl or text
  --delimiter CHAR               Field separator, "tab" for tabs (default: comma)
  --no-header                    The file has no header row
  --type NAME=TYPE               Set a column's type: int, float or string (repeatable)
  --skip-bad-rows                Skip rows with the wrong number of fields
  -t, --threads N                Number of threads (default: all)
  --profile                      Print the time of every step to stderr
  --report PATH                  Write the time of every step to a JSON file
  --log-level NAME               debug, info, warning (default), error or off
)";

const std::vector<OptionSpec> kCommonOptions = {{"output", 'o'},      {"format"}, {"delimiter"},
                                                {"threads", 't'},     {"report"}, {"log-level"},
                                                {"profile", 0, false}};
const std::vector<OptionSpec> kInputOptions = {
    {"no-header", 0, false}, {"type"}, {"skip-bad-rows", 0, false}};

std::vector<OptionSpec> join(std::vector<OptionSpec> first, const std::vector<OptionSpec>& second) {
  first.insert(first.end(), second.begin(), second.end());
  return first;
}

char parse_delimiter(const std::string& text) {
  if (text == "tab" || text == "\\t") return '\t';
  if (text.size() != 1) throw Error("the delimiter must be a single character or 'tab'");
  return text[0];
}

// Everything the commands share: the parsed options, the thread pool, reading, writing, profiling.
class Session {
 public:
  Session(std::string command, const std::vector<std::string>& raw, std::vector<OptionSpec> specs)
      : command_(std::move(command)),
        arguments_(raw, join(std::move(specs), kCommonOptions)),
        delimiter_(parse_delimiter(arguments_.get("delimiter", ","))),
        pool_(thread_count(arguments_)) {
    set_log_level(parse_log_level(arguments_.get("log-level", "warning")));
  }

  const Arguments& arguments() const { return arguments_; }
  ThreadPool& pool() { return pool_; }
  Profiler& profiler() { return profiler_; }

  std::string input_path() const {
    const auto& positional = arguments_.positional();
    if (positional.empty()) throw Error("'" + command_ + "' needs an input file");
    if (positional.size() > 1) throw Error("unexpected argument '" + positional[1] + "'");
    return positional[0];
  }

  // Loads the input file. With `columns`, only those are parsed.
  Table read(std::optional<std::vector<std::string>> columns = std::nullopt) {
    CsvReadOptions options;
    options.delimiter = delimiter_;
    options.has_header = !arguments_.has("no-header");
    options.columns = std::move(columns);
    if (arguments_.has("skip-bad-rows")) options.bad_rows = BadRowPolicy::Skip;
    for (const std::string& setting : arguments_.get_all("type")) {
      const std::size_t equals = setting.rfind('=');
      if (equals == std::string::npos)
        throw Error("write --type as NAME=TYPE, not '" + setting + "'");
      options.types[setting.substr(0, equals)] = parse_type_name(setting.substr(equals + 1));
    }

    const std::string path = input_path();
    std::error_code not_a_file;
    const auto bytes = std::filesystem::file_size(path, not_a_file);
    Table table;
    profiler_.measure(
        "read",
        [&] {
          table = read_csv_file(path, options, pool_);
          return table.row_count();
        },
        not_a_file ? 0 : bytes);
    log(LogLevel::Info, "read " + std::to_string(table.row_count()) + " rows and " +
                            std::to_string(table.column_count()) + " columns from " + path);
    return table;
  }

  // Writes the result, then the profile if one was asked for.
  void finish(const Table& table, const std::string& default_format) {
    const OutputFormat format = parse_output_format(arguments_.get("format", default_format));
    profiler_.measure("write", [&] {
      write_table(table, arguments_.get("output"), format, delimiter_, pool_);
      return table.row_count();
    });
    if (arguments_.has("profile")) {
      std::fputs(profiler_.to_text(pool_.thread_count()).c_str(), stderr);
    }
    if (arguments_.has("report")) {
      write_text(arguments_.get("report"), profiler_.to_json(command_, pool_.thread_count()));
    }
  }

 private:
  static std::size_t thread_count(const Arguments& arguments) {
    constexpr std::size_t kMaxThreads = 1024;
    const std::size_t count = arguments.get_count("threads").value_or(0);
    if (count > kMaxThreads) throw Error("--threads can be at most 1024");
    return count;
  }

  std::string command_;
  Arguments arguments_;
  char delimiter_;
  ThreadPool pool_;
  Profiler profiler_;
};

void add_unique(std::vector<std::string>& names, const std::string& name) {
  if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
}

// ---------------------------------------------------------------------------------------------
// query

struct DerivedColumn {
  std::string name;
  Expr expression;
};

struct Query {
  std::vector<DerivedColumn> derived;
  std::optional<Expr> where;
  std::vector<std::string> group_by;
  std::vector<Aggregate> aggregates;
  std::vector<SortColumn> sort;
  std::vector<std::string> select;
  std::optional<std::size_t> limit;

  bool is_derived(const std::string& name) const {
    return std::any_of(derived.begin(), derived.end(),
                       [&](const DerivedColumn& column) { return column.name == name; });
  }

  // The file columns this query needs, or nothing if it needs all of them.
  std::optional<std::vector<std::string>> input_columns() const {
    if (group_by.empty() && select.empty()) return std::nullopt;
    std::vector<std::string> names;
    if (group_by.empty()) {
      for (const std::string& name : select) add_unique(names, name);
      for (const SortColumn& column : sort) add_unique(names, column.name);
    } else {
      // After grouping, --sort and --select refer to result columns, which are not in the file.
      for (const std::string& name : group_by) add_unique(names, name);
      for (const Aggregate& aggregate : aggregates) {
        if (!aggregate.column.empty()) add_unique(names, aggregate.column);
      }
    }
    if (where) collect_columns(*where, names);
    for (const DerivedColumn& column : derived) collect_columns(column.expression, names);
    std::erase_if(names, [&](const std::string& name) { return is_derived(name); });
    return names;
  }

  // Filtering first means computing derived columns for fewer rows. That is only possible when the
  // condition does not use them.
  bool can_filter_first() const {
    std::vector<std::string> names;
    if (where) collect_columns(*where, names);
    return std::none_of(names.begin(), names.end(),
                        [&](const std::string& name) { return is_derived(name); });
  }
};

DerivedColumn parse_derived(const std::string& text) {
  const std::size_t equals = text.find('=');
  if (equals == std::string::npos || equals + 1 == text.size() || text[equals + 1] == '=') {
    throw Error("write --derive as 'NAME = EXPRESSION', not '" + text + "'");
  }
  const std::vector<std::string> name = split_list(text.substr(0, equals));
  if (name.size() != 1) throw Error("--derive needs one column name before '='");
  return {name[0], parse_expression(text.substr(equals + 1))};
}

Query parse_query(const Arguments& arguments) {
  Query query;
  for (const std::string& text : arguments.get_all("derive")) {
    query.derived.push_back(parse_derived(text));
  }
  if (arguments.has("where")) query.where = parse_expression(arguments.get("where"));
  query.group_by = arguments.get_list("group-by");
  if (arguments.has("agg")) {
    if (query.group_by.empty()) throw Error("--agg needs --group-by (for totals, use 'fde stats')");
    query.aggregates = parse_aggregates(arguments.get("agg"));
  } else if (!query.group_by.empty()) {
    query.aggregates = parse_aggregates("count()");
  }
  for (const std::string& name : arguments.get_list("sort")) {
    const bool descending = name.size() > 1 && name[0] == '-';
    query.sort.push_back({descending ? name.substr(1) : name, descending});
  }
  query.select = arguments.get_list("select");
  query.limit = arguments.get_count("limit");
  return query;
}

int run_query(const std::vector<std::string>& raw) {
  Session session("query", raw,
                  join({{"derive"},
                        {"where"},
                        {"group-by"},
                        {"agg"},
                        {"sort"},
                        {"sort-algorithm"},
                        {"select"},
                        {"limit"}},
                       kInputOptions));
  const Query query = parse_query(session.arguments());
  const SortAlgorithm algorithm =
      parse_sort_algorithm(session.arguments().get("sort-algorithm", "auto"));
  ThreadPool& pool = session.pool();
  Table table = session.read(query.input_columns());

  const auto filter = [&] {
    if (!query.where) return;
    session.profiler().measure("filter", [&] {
      table = table.take(filter_rows(table, *query.where, pool), pool);
      return table.row_count();
    });
  };
  const auto derive = [&] {
    if (query.derived.empty()) return;
    session.profiler().measure("derive", [&] {
      for (const DerivedColumn& column : query.derived) {
        table.add_column(column.name, compute_column(table, column.expression, pool));
      }
      return table.row_count();
    });
  };
  if (query.can_filter_first()) {
    filter();
    derive();
  } else {
    derive();
    filter();
  }

  if (!query.group_by.empty()) {
    session.profiler().measure("group", [&] {
      table = group_by(table, query.group_by, query.aggregates, pool);
      return table.row_count();
    });
  }
  if (!query.sort.empty()) {
    session.profiler().measure("sort", [&] {
      std::vector<RowId> order = sorted_rows(table, query.sort, pool, algorithm);
      // Fetch only the rows that will be shown.
      if (query.limit && *query.limit < order.size()) order.resize(*query.limit);
      table = table.take(order, pool);
      return table.row_count();
    });
  }
  if (!query.select.empty()) table = table.select(query.select);
  if (query.limit && *query.limit < table.row_count()) table = table.head(*query.limit, pool);
  session.finish(table, "csv");
  return 0;
}

// ---------------------------------------------------------------------------------------------
// The other commands

int run_info(const std::vector<std::string>& raw) {
  Session session("info", raw, kInputOptions);
  const Table table = session.read();

  auto names = std::make_shared<StringDictionary>();
  auto types = std::make_shared<StringDictionary>();
  std::vector<StringDictionary::Code> name_codes;
  std::vector<StringDictionary::Code> type_codes;
  std::vector<std::int64_t> missing;
  std::vector<std::int64_t> bytes;
  for (std::size_t i = 0; i < table.column_count(); ++i) {
    name_codes.push_back(names->intern(table.name(i)));
    type_codes.push_back(types->intern(type_name(table.column(i).type())));
    missing.push_back(static_cast<std::int64_t>(table.column(i).null_count()));
    bytes.push_back(static_cast<std::int64_t>(table.column(i).memory_bytes()));
  }
  Table summary;
  summary.add_column("column", Column(StringValues{std::move(name_codes), std::move(names)}));
  summary.add_column("type", Column(StringValues{std::move(type_codes), std::move(types)}));
  summary.add_column("missing", Column(std::move(missing)));
  summary.add_column("memory_bytes", Column(std::move(bytes)));
  std::fprintf(stderr, "%zu rows, %zu columns, %.1f MB in memory\n", table.row_count(),
               table.column_count(), static_cast<double>(table.memory_bytes()) / 1e6);
  session.finish(summary, "text");
  return 0;
}

int run_stats(const std::vector<std::string>& raw) {
  Session session("stats", raw, join({{"columns"}}, kInputOptions));
  std::optional<std::vector<std::string>> columns;
  if (session.arguments().has("columns")) columns = session.arguments().get_list("columns");
  const Table table = session.read(columns);
  Table summary;
  session.profiler().measure("describe", [&] {
    summary = describe(table, session.pool());
    return summary.row_count();
  });
  session.finish(summary, "text");
  return 0;
}

int run_corr(const std::vector<std::string>& raw) {
  Session session("corr", raw, join({{"columns"}}, kInputOptions));
  std::optional<std::vector<std::string>> columns;
  if (session.arguments().has("columns")) columns = session.arguments().get_list("columns");
  const Table table = session.read(columns);
  std::vector<std::string> names = columns.value_or(std::vector<std::string>{});
  if (!columns) {
    for (std::size_t i = 0; i < table.column_count(); ++i) {
      if (table.column(i).is_numeric()) names.push_back(table.name(i));
    }
  }
  if (names.empty()) throw Error("there are no numeric columns to correlate");
  Table matrix;
  session.profiler().measure("correlate", [&] {
    matrix = correlation_matrix(table, names, session.pool());
    return matrix.row_count();
  });
  session.finish(matrix, "text");
  return 0;
}

std::vector<std::string> lookup_values(const Arguments& arguments) {
  std::vector<std::string> values = arguments.get_list("values");
  if (arguments.has("values-file")) {
    const MappedFile file(arguments.get("values-file"));
    std::string_view rest = file.bytes();
    while (!rest.empty()) {
      const std::size_t end = rest.find('\n');
      std::string_view line = rest.substr(0, end);
      if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
      if (!line.empty()) values.emplace_back(line);
      rest.remove_prefix(end == std::string_view::npos ? rest.size() : end + 1);
    }
  }
  if (values.empty()) throw Error("'lookup' needs --values or --values-file");
  // The same value twice should not return its rows twice.
  std::sort(values.begin(), values.end());
  values.erase(std::unique(values.begin(), values.end()), values.end());
  return values;
}

int run_lookup(const std::vector<std::string>& raw) {
  Session session("lookup", raw,
                  join({{"column"}, {"values"}, {"values-file"}, {"method"}}, kInputOptions));
  const Arguments& arguments = session.arguments();
  if (!arguments.has("column")) throw Error("'lookup' needs --column");
  const std::vector<std::string> values = lookup_values(arguments);
  const std::string method = arguments.get("method", "hash");
  if (method != "hash" && method != "sorted" && method != "scan") {
    throw Error("unknown lookup method '" + method + "' (expected hash, sorted or scan)");
  }
  const Table table = session.read();
  const Column& column = table.column(arguments.get("column"));

  std::vector<RowId> found;
  const auto collect = [&](const auto& find) {
    session.profiler().measure("lookup", [&] {
      for (const std::string& value : values) {
        const auto rows = find(value);
        found.insert(found.end(), rows.begin(), rows.end());
      }
      // Numbers can be written in several ways ("1" and "1.0"), so remove repeated rows as well.
      std::sort(found.begin(), found.end());
      found.erase(std::unique(found.begin(), found.end()), found.end());
      return found.size();
    });
  };
  if (method == "hash") {
    std::optional<HashIndex> index;
    session.profiler().measure("build index", [&] {
      index.emplace(column);
      return column.size();
    });
    collect([&](const std::string& value) { return index->find(value); });
  } else if (method == "sorted") {
    std::optional<SortedIndex> index;
    session.profiler().measure("build index", [&] {
      index.emplace(column, session.pool());
      return column.size();
    });
    collect([&](const std::string& value) { return index->find(value); });
  } else {
    collect([&](const std::string& value) { return scan_for(column, value); });
  }
  session.finish(table.take(found, session.pool()), "csv");
  return 0;
}

int run_generate(const std::vector<std::string>& raw) {
  Session session("generate", raw, {{"rows"}, {"genes"}, {"seed"}});
  const Arguments& arguments = session.arguments();
  if (!arguments.positional().empty()) {
    throw Error("unexpected argument '" + arguments.positional()[0] +
                "'; use --output to name the file");
  }
  GeneratorOptions options;
  options.rows = arguments.get_count("rows").value_or(options.rows);
  options.genes = arguments.get_count("genes").value_or(options.genes);
  options.seed = arguments.get_count("seed").value_or(options.seed);
  Table table;
  session.profiler().measure("generate", [&] {
    table = generate_expression_data(options, session.pool());
    return table.row_count();
  });
  session.finish(table, "csv");
  return 0;
}

}  // namespace

int run(const std::vector<std::string>& arguments) {
  const std::string command = arguments.empty() ? "help" : arguments[0];
  if (command == "help" || command == "--help" || command == "-h" ||
      std::find(arguments.begin(), arguments.end(), "--help") != arguments.end()) {
    std::fwrite(kHelp.data(), 1, kHelp.size(), stdout);
    return arguments.empty() ? 1 : 0;
  }
  if (command == "--version") {
    std::puts("fde 1.0.0");
    return 0;
  }
  const std::vector<std::string> rest(arguments.begin() + 1, arguments.end());
  if (command == "info") return run_info(rest);
  if (command == "stats") return run_stats(rest);
  if (command == "query") return run_query(rest);
  if (command == "corr") return run_corr(rest);
  if (command == "lookup") return run_lookup(rest);
  if (command == "generate") return run_generate(rest);
  throw Error("unknown command '" + command + "'; run 'fde help' for a list");
}

}  // namespace fde::cli
