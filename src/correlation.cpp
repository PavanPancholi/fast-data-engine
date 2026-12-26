#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>
#include <vector>

#include "fde/error.hpp"
#include "fde/statistics.hpp"

namespace fde {
namespace {

// NaN when undefined: fewer than two shared rows, or a column that never varies.
double pearson(const Column& x, const Column& y) {
  const auto for_each_pair = [&](auto visit) {
    for (std::size_t row = 0; row < x.size(); ++row) {
      if (!x.is_null(row) && !y.is_null(row)) visit(x.number_at(row), y.number_at(row));
    }
  };

  double count = 0;
  double mean_x = 0;
  double mean_y = 0;
  for_each_pair([&](double a, double b) {
    ++count;
    mean_x += a;
    mean_y += b;
  });
  if (count < 2) return std::nan("");
  mean_x /= count;
  mean_y /= count;

  double xx = 0;
  double yy = 0;
  double xy = 0;
  for_each_pair([&](double a, double b) {
    xx += (a - mean_x) * (a - mean_x);
    yy += (b - mean_y) * (b - mean_y);
    xy += (a - mean_x) * (b - mean_y);
  });
  if (xx == 0 || yy == 0) return std::nan("");
  return std::clamp(xy / (std::sqrt(xx) * std::sqrt(yy)), -1.0, 1.0);
}

}  // namespace

Table correlation_matrix(const Table& table, std::span<const std::string> names, ThreadPool& pool) {
  const std::size_t n = names.size();
  for (const std::string& name : names) {
    if (!table.column(name).is_numeric()) {
      throw Error("column '" + name + "' is text; correlation needs numeric columns");
    }
  }

  // The matrix is symmetric, so compute each unordered pair once.
  std::vector<std::pair<std::size_t, std::size_t>> pairs;
  for (std::size_t i = 0; i < n; ++i) {
    for (std::size_t j = i; j < n; ++j) pairs.emplace_back(i, j);
  }
  std::vector<double> matrix(n * n);
  pool.parallel_for(pairs.size(), [&](std::size_t p) {
    const auto [i, j] = pairs[p];
    const double value = pearson(table.column(names[i]), table.column(names[j]));
    matrix[i * n + j] = value;
    matrix[j * n + i] = value;
  });

  Table out;
  auto labels = std::make_shared<StringDictionary>();
  std::vector<StringDictionary::Code> codes;
  for (const std::string& name : names) codes.push_back(labels->intern(name));
  out.add_column("column", Column(StringValues{std::move(codes), std::move(labels)}));
  for (std::size_t j = 0; j < n; ++j) {
    std::vector<double> values(n);
    Bitmap nulls(n);
    for (std::size_t i = 0; i < n; ++i) {
      if (std::isnan(matrix[i * n + j])) {
        nulls.set(i);
      } else {
        values[i] = matrix[i * n + j];
      }
    }
    out.add_column(names[j], Column(std::move(values), std::move(nulls)));
  }
  return out;
}

}  // namespace fde
