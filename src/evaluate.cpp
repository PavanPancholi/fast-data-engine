// Turns a syntax tree into a tree of evaluators and runs it over a table.
//
// Evaluators work on batches of 1024 rows instead of single rows. The virtual call then happens
// once per batch, and the loop inside each evaluator is simple enough for the compiler to use SIMD
// instructions. The intermediate buffers also stay in the L1 cache. (Databases such as DuckDB call
// this vectorized execution.)
//
// Inside this file a missing number is represented as NaN, which arithmetic passes along for free.
// Outside this file columns never contain NaN; see Column.

#include "fde/evaluate.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <numeric>
#include <string>
#include <utility>

#include "fde/error.hpp"
#include "fde/number_format.hpp"

namespace fde {
namespace {

constexpr std::size_t kBatch = 1024;
constexpr double kMissing = std::numeric_limits<double>::quiet_NaN();

using NumberBatch = std::array<double, kBatch>;
using MaskBatch = std::array<std::uint8_t, kBatch>;

// Evaluators are immutable once built, so all threads share one tree.
class NumberEvaluator {
 public:
  virtual ~NumberEvaluator() = default;
  virtual void run(std::size_t begin, std::size_t count, double* out) const = 0;
};

class MaskEvaluator {
 public:
  virtual ~MaskEvaluator() = default;
  virtual void run(std::size_t begin, std::size_t count, std::uint8_t* out) const = 0;
};

using NumberPtr = std::unique_ptr<NumberEvaluator>;
using MaskPtr = std::unique_ptr<MaskEvaluator>;

// ---------------------------------------------------------------------------------------------
// Numbers

class ConstantNumber final : public NumberEvaluator {
 public:
  explicit ConstantNumber(double value) : value_(value) {}
  void run(std::size_t, std::size_t count, double* out) const override {
    std::fill_n(out, count, value_);
  }

 private:
  double value_;
};

class ColumnNumbers final : public NumberEvaluator {
 public:
  explicit ColumnNumbers(const Column& column) : column_(column) {}
  void run(std::size_t begin, std::size_t count, double* out) const override {
    if (column_.type() == DataType::Int64) {
      const auto values = column_.ints().subspan(begin, count);
      std::transform(values.begin(), values.end(), out,
                     [](std::int64_t value) { return static_cast<double>(value); });
    } else {
      const auto values = column_.doubles().subspan(begin, count);
      std::copy(values.begin(), values.end(), out);
    }
    if (!column_.has_nulls()) return;
    for (std::size_t i = 0; i < count; ++i) {
      if (column_.is_null(begin + i)) out[i] = kMissing;
    }
  }

 private:
  const Column& column_;
};

template <typename Operation>
class BinaryNumbers final : public NumberEvaluator {
 public:
  BinaryNumbers(NumberPtr left, NumberPtr right)
      : left_(std::move(left)), right_(std::move(right)) {}
  void run(std::size_t begin, std::size_t count, double* out) const override {
    NumberBatch right;
    left_->run(begin, count, out);
    right_->run(begin, count, right.data());
    for (std::size_t i = 0; i < count; ++i) out[i] = Operation{}(out[i], right[i]);
  }

 private:
  NumberPtr left_;
  NumberPtr right_;
};

class FunctionNumbers final : public NumberEvaluator {
 public:
  using Function = double (*)(double);
  FunctionNumbers(Function function, NumberPtr argument)
      : function_(function), argument_(std::move(argument)) {}
  void run(std::size_t begin, std::size_t count, double* out) const override {
    argument_->run(begin, count, out);
    for (std::size_t i = 0; i < count; ++i) out[i] = function_(out[i]);
  }

 private:
  Function function_;
  NumberPtr argument_;
};

FunctionNumbers::Function find_function(const std::string& name) {
  static constexpr std::array<std::pair<std::string_view, FunctionNumbers::Function>, 9> kFunctions{
      {
          {"abs", [](double x) { return std::fabs(x); }},
          {"sqrt", [](double x) { return std::sqrt(x); }},
          {"exp", [](double x) { return std::exp(x); }},
          {"ln", [](double x) { return std::log(x); }},
          {"log2", [](double x) { return std::log2(x); }},
          {"log10", [](double x) { return std::log10(x); }},
          {"round", [](double x) { return std::round(x); }},
          {"floor", [](double x) { return std::floor(x); }},
          {"ceil", [](double x) { return std::ceil(x); }},
      }};
  for (const auto& [known, function] : kFunctions) {
    if (known == name) return function;
  }
  throw Error("unknown function '" + name +
              "' (available: abs, sqrt, exp, ln, log2, log10, round, floor, ceil)");
}

// ---------------------------------------------------------------------------------------------
// Conditions

// Every comparison with NaN is false, except !=, which would wrongly accept missing values.
struct NotEqual {
  template <typename Value>
  bool operator()(Value a, Value b) const {
    return a < b || a > b;
  }
};

template <typename Comparison>
class CompareNumbers final : public MaskEvaluator {
 public:
  CompareNumbers(NumberPtr left, NumberPtr right)
      : left_(std::move(left)), right_(std::move(right)) {}
  void run(std::size_t begin, std::size_t count, std::uint8_t* out) const override {
    NumberBatch left;
    NumberBatch right;
    left_->run(begin, count, left.data());
    right_->run(begin, count, right.data());
    for (std::size_t i = 0; i < count; ++i) out[i] = Comparison{}(left[i], right[i]) ? 1 : 0;
  }

 private:
  NumberPtr left_;
  NumberPtr right_;
};

// Comparing an integer column with an integer constant stays in 64-bit integers. Going through
// double would confuse large IDs: 9007199254740993 would equal 9007199254740992.
template <typename Comparison>
class CompareIntColumn final : public MaskEvaluator {
 public:
  CompareIntColumn(const Column& column, std::int64_t constant)
      : column_(column), constant_(constant) {}
  void run(std::size_t begin, std::size_t count, std::uint8_t* out) const override {
    const auto values = column_.ints().subspan(begin, count);
    for (std::size_t i = 0; i < count; ++i) out[i] = Comparison{}(values[i], constant_) ? 1 : 0;
    if (!column_.has_nulls()) return;
    for (std::size_t i = 0; i < count; ++i) {
      if (column_.is_null(begin + i)) out[i] = 0;
    }
  }

 private:
  const Column& column_;
  std::int64_t constant_;
};

// Any condition on a text column: the answer is computed once per distinct string, and each row
// then only looks up the answer for its code. A million rows with 50 tissues need 50 string
// comparisons.
class MatchText final : public MaskEvaluator {
 public:
  template <typename Predicate>
  MatchText(const Column& column, Predicate predicate) : column_(column) {
    const StringDictionary& dictionary = column.dictionary();
    answers_.assign(std::max<std::size_t>(1, dictionary.size()), 0);
    for (std::size_t code = 0; code < dictionary.size(); ++code) {
      answers_[code] = predicate(dictionary.at(static_cast<StringDictionary::Code>(code))) ? 1 : 0;
    }
  }
  void run(std::size_t begin, std::size_t count, std::uint8_t* out) const override {
    const auto codes = column_.codes().subspan(begin, count);
    for (std::size_t i = 0; i < count; ++i) out[i] = answers_[codes[i]];
    if (!column_.has_nulls()) return;
    for (std::size_t i = 0; i < count; ++i) {
      if (column_.is_null(begin + i)) out[i] = 0;
    }
  }

 private:
  const Column& column_;
  std::vector<std::uint8_t> answers_;
};

class TextIsNull final : public MaskEvaluator {
 public:
  TextIsNull(const Column& column, bool negated) : column_(column), negated_(negated) {}
  void run(std::size_t begin, std::size_t count, std::uint8_t* out) const override {
    for (std::size_t i = 0; i < count; ++i) out[i] = column_.is_null(begin + i) != negated_ ? 1 : 0;
  }

 private:
  const Column& column_;
  bool negated_;
};

class NumberIsNull final : public MaskEvaluator {
 public:
  NumberIsNull(NumberPtr argument, bool negated)
      : argument_(std::move(argument)), negated_(negated) {}
  void run(std::size_t begin, std::size_t count, std::uint8_t* out) const override {
    NumberBatch values;
    argument_->run(begin, count, values.data());
    for (std::size_t i = 0; i < count; ++i) out[i] = std::isnan(values[i]) != negated_ ? 1 : 0;
  }

 private:
  NumberPtr argument_;
  bool negated_;
};

class Combine final : public MaskEvaluator {
 public:
  Combine(bool is_and, MaskPtr left, MaskPtr right)
      : is_and_(is_and), left_(std::move(left)), right_(std::move(right)) {}
  void run(std::size_t begin, std::size_t count, std::uint8_t* out) const override {
    MaskBatch right;
    left_->run(begin, count, out);
    right_->run(begin, count, right.data());
    for (std::size_t i = 0; i < count; ++i) {
      out[i] = is_and_ ? static_cast<std::uint8_t>(out[i] & right[i])
                       : static_cast<std::uint8_t>(out[i] | right[i]);
    }
  }

 private:
  bool is_and_;
  MaskPtr left_;
  MaskPtr right_;
};

// ---------------------------------------------------------------------------------------------
// Compiling the syntax tree

std::string negate_operator(const std::string& op) {
  if (op == "==") return "!=";
  if (op == "!=") return "==";
  if (op == "<") return ">=";
  if (op == ">=") return "<";
  if (op == ">") return "<=";
  return ">";  // "<="
}

// The operator to use after swapping the two sides: 5 < x means x > 5.
std::string mirror_operator(const std::string& op) {
  if (op == "<") return ">";
  if (op == ">") return "<";
  if (op == "<=") return ">=";
  if (op == ">=") return "<=";
  return op;
}

// Builds Evaluator<Comparison> for the comparison named by `op`.
template <template <typename> class Evaluator, typename... Arguments>
MaskPtr make_comparison(const std::string& op, Arguments&&... arguments) {
  if (op == "==")
    return std::make_unique<Evaluator<std::equal_to<>>>(std::forward<Arguments>(arguments)...);
  if (op == "!=")
    return std::make_unique<Evaluator<NotEqual>>(std::forward<Arguments>(arguments)...);
  if (op == "<")
    return std::make_unique<Evaluator<std::less<>>>(std::forward<Arguments>(arguments)...);
  if (op == "<=")
    return std::make_unique<Evaluator<std::less_equal<>>>(std::forward<Arguments>(arguments)...);
  if (op == ">")
    return std::make_unique<Evaluator<std::greater<>>>(std::forward<Arguments>(arguments)...);
  return std::make_unique<Evaluator<std::greater_equal<>>>(std::forward<Arguments>(arguments)...);
}

bool compare_text(std::string_view left, const std::string& op, std::string_view right) {
  if (op == "==") return left == right;
  if (op == "!=") return left != right;
  if (op == "<") return left < right;
  if (op == "<=") return left <= right;
  if (op == ">") return left > right;
  return left >= right;
}

class Compiler {
 public:
  explicit Compiler(const Table& table) : table_(table) {}

  NumberPtr number(const Expr& expr) const {
    switch (expr.kind) {
      case Expr::Kind::Number:
        return std::make_unique<ConstantNumber>(*parse_double(expr.text));
      case Expr::Kind::Column: {
        const Column& column = table_.column(expr.text);
        if (!column.is_numeric()) throw Error("column '" + expr.text + "' is text, not a number");
        return std::make_unique<ColumnNumbers>(column);
      }
      case Expr::Kind::Negate:
        return std::make_unique<FunctionNumbers>([](double x) { return -x; },
                                                 number(expr.children[0]));
      case Expr::Kind::Call: {
        const auto function = find_function(expr.text);
        return std::make_unique<FunctionNumbers>(function, number(expr.children[0]));
      }
      case Expr::Kind::Binary: {
        NumberPtr left = number(expr.children[0]);
        NumberPtr right = number(expr.children[1]);
        if (expr.text == "+") return binary<std::plus<>>(std::move(left), std::move(right));
        if (expr.text == "-") return binary<std::minus<>>(std::move(left), std::move(right));
        if (expr.text == "*") return binary<std::multiplies<>>(std::move(left), std::move(right));
        return binary<std::divides<>>(std::move(left), std::move(right));
      }
      case Expr::Kind::Text:
        throw Error("expected a number but found the text '" + expr.text + "'");
      default:
        throw Error("expected a number but found a condition ('" + expr.text + "')");
    }
  }

  // `negate` pushes "not" down to the comparisons (De Morgan's laws). Without this, a comparison
  // that is false only because of a missing value would turn true under "not".
  MaskPtr condition(const Expr& expr, bool negate = false) const {
    switch (expr.kind) {
      case Expr::Kind::Not:
        return condition(expr.children[0], !negate);
      case Expr::Kind::And:
      case Expr::Kind::Or:
        return std::make_unique<Combine>((expr.kind == Expr::Kind::And) != negate,
                                         condition(expr.children[0], negate),
                                         condition(expr.children[1], negate));
      case Expr::Kind::Compare:
        return compare(expr.children[0], negate ? negate_operator(expr.text) : expr.text,
                       expr.children[1]);
      case Expr::Kind::IsNull: {
        const bool negated = expr.negated != negate;
        const Expr& argument = expr.children[0];
        if (const Column* column = text_column(argument)) {
          return std::make_unique<TextIsNull>(*column, negated);
        }
        return std::make_unique<NumberIsNull>(number(argument), negated);
      }
      case Expr::Kind::Contains: {
        const bool negated = expr.negated != negate;
        const Column* column = text_column(expr.children[0]);
        if (column == nullptr) throw Error("'contains' only works on text columns");
        const std::string& needle = expr.children[1].text;
        return std::make_unique<MatchText>(*column, [&](std::string_view text) {
          return (text.find(needle) != std::string_view::npos) != negated;
        });
      }
      case Expr::Kind::In:
        return in_list(expr, expr.negated != negate);
      default:
        throw Error("expected a condition such as 'x > 5', but '" + expr.text +
                    "' is only a value");
    }
  }

 private:
  template <typename Operation>
  static NumberPtr binary(NumberPtr left, NumberPtr right) {
    return std::make_unique<BinaryNumbers<Operation>>(std::move(left), std::move(right));
  }

  // The column, if this expression is just the name of a text column.
  const Column* text_column(const Expr& expr) const {
    if (expr.kind != Expr::Kind::Column) return nullptr;
    const Column& column = table_.column(expr.text);
    return column.is_numeric() ? nullptr : &column;
  }

  MaskPtr compare(const Expr& left, const std::string& op, const Expr& right) const {
    const bool left_is_literal = left.kind == Expr::Kind::Number || left.kind == Expr::Kind::Text;
    if (left_is_literal && right.kind == Expr::Kind::Column) {
      return compare(right, mirror_operator(op), left);
    }
    if (const Column* column = text_column(left)) {
      if (right.kind != Expr::Kind::Text) {
        throw Error("column '" + left.text +
                    "' is text, so compare it with quoted text, for example " + left.text + " " +
                    op + " 'value'");
      }
      return std::make_unique<MatchText>(
          *column, [&](std::string_view text) { return compare_text(text, op, right.text); });
    }
    if (left.kind == Expr::Kind::Column && right.kind == Expr::Kind::Number) {
      const Column& column = table_.column(left.text);
      const auto constant = parse_int64(right.text);
      if (column.type() == DataType::Int64 && constant) {
        return make_comparison<CompareIntColumn>(op, column, *constant);
      }
    }
    return make_comparison<CompareNumbers>(op, number(left), number(right));
  }

  MaskPtr in_list(const Expr& expr, bool negated) const {
    const Expr& subject = expr.children[0];
    if (const Column* column = text_column(subject)) {
      for (std::size_t i = 1; i < expr.children.size(); ++i) {
        if (expr.children[i].kind != Expr::Kind::Text) {
          throw Error("column '" + subject.text + "' is text, so the list must hold quoted text");
        }
      }
      return std::make_unique<MatchText>(*column, [&](std::string_view text) {
        const bool found = std::any_of(expr.children.begin() + 1, expr.children.end(),
                                       [&](const Expr& item) { return item.text == text; });
        return found != negated;
      });
    }
    // For numbers, x in (1, 2) is the same as x == 1 or x == 2.
    MaskPtr result;
    for (std::size_t i = 1; i < expr.children.size(); ++i) {
      MaskPtr one = compare(subject, negated ? "!=" : "==", expr.children[i]);
      result = result ? std::make_unique<Combine>(negated, std::move(result), std::move(one))
                      : std::move(one);
    }
    return result;
  }

  const Table& table_;
};

}  // namespace

std::vector<RowId> filter_rows(const Table& table, const Expr& condition, ThreadPool& pool) {
  const MaskPtr evaluator = Compiler(table).condition(condition);
  const std::size_t rows = table.row_count();

  // Each task collects its own matches. Only when all are done is the final position of each task's
  // matches known, so copying them together is a second parallel step.
  std::vector<std::vector<RowId>> matches(task_count_for(rows));
  pool.parallel_rows(rows, [&](std::size_t begin, std::size_t end) {
    std::vector<RowId> found(end - begin);
    std::size_t found_count = 0;
    MaskBatch mask;
    for (std::size_t start = begin; start < end; start += kBatch) {
      const std::size_t count = std::min(kBatch, end - start);
      evaluator->run(start, count, mask.data());
      // Always write, but only advance on a match. This avoids a branch the CPU cannot predict.
      for (std::size_t i = 0; i < count; ++i) {
        found[found_count] = static_cast<RowId>(start + i);
        found_count += mask[i];
      }
    }
    matches[begin / kRowsPerTask].assign(found.begin(),
                                         found.begin() + static_cast<std::ptrdiff_t>(found_count));
  });

  std::vector<std::size_t> offset(matches.size() + 1, 0);
  for (std::size_t task = 0; task < matches.size(); ++task) {
    offset[task + 1] = offset[task] + matches[task].size();
  }
  std::vector<RowId> selected(offset.back());
  pool.parallel_for(matches.size(), [&](std::size_t task) {
    std::copy(matches[task].begin(), matches[task].end(),
              selected.begin() + static_cast<std::ptrdiff_t>(offset[task]));
  });
  return selected;
}

Column compute_column(const Table& table, const Expr& expression, ThreadPool& pool) {
  if (expression.kind == Expr::Kind::Column) return table.column(expression.text);  // plain copy

  const NumberPtr evaluator = Compiler(table).number(expression);
  std::vector<double> values(table.row_count());
  Bitmap nulls(table.row_count());
  pool.parallel_rows(table.row_count(), [&](std::size_t begin, std::size_t end) {
    for (std::size_t start = begin; start < end; start += kBatch) {
      const std::size_t count = std::min(kBatch, end - start);
      evaluator->run(start, count, values.data() + start);
      for (std::size_t row = start; row < start + count; ++row) {
        if (std::isnan(values[row])) {
          values[row] = 0;
          nulls.set(row);
        }
      }
    }
  });
  return Column(std::move(values), std::move(nulls));
}

}  // namespace fde
