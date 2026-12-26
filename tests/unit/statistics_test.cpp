#include "fde/statistics.hpp"

#include <array>
#include <cmath>
#include <random>
#include <vector>

#include "test_helpers.hpp"

namespace fde {
namespace {

using testing::double_column;
using testing::expect_error;
using testing::pool;
using testing::table_from;

TEST(Moments, KnownValues) {
  Moments moments;
  for (const double value : {2.0, 4.0, 4.0, 4.0, 5.0, 5.0, 7.0, 9.0}) moments.add(value);
  EXPECT_DOUBLE_EQ(moments.mean, 5.0);
  EXPECT_DOUBLE_EQ(*moments.variance(), 32.0 / 7.0);
  EXPECT_EQ(moments.min, 2.0);
  EXPECT_EQ(moments.max, 9.0);
}

TEST(Moments, MergeEqualsAddingEverything) {
  std::mt19937 random(1);
  std::normal_distribution<double> normal(100, 15);
  Moments all, left, right;
  for (int i = 0; i < 1000; ++i) {
    const double value = normal(random);
    all.add(value);
    (i < 300 ? left : right).add(value);
  }
  left.merge(right);
  left.merge(Moments{});
  EXPECT_EQ(left.count, all.count);
  EXPECT_NEAR(left.mean, all.mean, 1e-12 * all.mean);
  EXPECT_NEAR(*left.variance(), *all.variance(), 1e-11 * *all.variance());
}

// The textbook formula mean(x^2) - mean(x)^2 returns nonsense here.
TEST(Moments, AccurateForLargeValuesWithSmallSpread) {
  const Column column = double_column({1e9 + 4, 1e9 + 7, 1e9 + 13, 1e9 + 16});
  EXPECT_DOUBLE_EQ(*compute_moments(column, pool()).variance(), 30.0);
  Moments streaming;
  for (const double value : column.doubles()) streaming.add(value);
  EXPECT_DOUBLE_EQ(*streaming.variance(), 30.0);
}

TEST(Moments, SameBitsForAnyThreadCount) {
  std::mt19937 random(2);
  std::lognormal_distribution<double> values(0, 3);
  std::vector<double> data(500000);
  for (double& value : data) value = values(random);
  const Column column(std::move(data));
  ThreadPool one(1);
  const Moments expected = compute_moments(column, one);
  for (const std::size_t threads : {2, 3, 8}) {
    ThreadPool many(threads);
    const Moments actual = compute_moments(column, many);
    EXPECT_EQ(actual.sum, expected.sum);
    EXPECT_EQ(actual.squared_deviations, expected.squared_deviations);
  }
}

TEST(Moments, EmptyAndSingleValues) {
  EXPECT_EQ(compute_moments(double_column({std::nullopt}), pool()).count, 0U);
  const Moments one = compute_moments(double_column({5.0, std::nullopt}), pool());
  EXPECT_EQ(one.mean, 5.0);
  EXPECT_EQ(one.variance(), std::nullopt);
}

TEST(Quantiles, InterpolateBetweenValues) {
  constexpr std::array probabilities{0.0, 0.25, 0.5, 0.75, 1.0};
  const auto quantiles =
      compute_quantiles(double_column({4, 1, std::nullopt, 3, 2}), probabilities, pool());
  EXPECT_EQ(quantiles, (std::vector<double>{1, 1.75, 2.5, 3.25, 4}));
  EXPECT_TRUE(compute_quantiles(double_column({std::nullopt}), probabilities, pool()).empty());
}

TEST(Describe, OneRowPerColumn) {
  const Table summary = describe(table_from("x,t\n1,a\n3,b\n,a\n"), pool());
  EXPECT_EQ(testing::to_csv(summary),
            "column,type,count,missing,distinct,mean,std,min,p25,median,p75,max\n"
            "x,int,2,1,,2,1.4142135623730951,1,1.5,2,2.5,3\n"
            "t,string,3,0,2,,,,,,,\n");
}

TEST(Describe, DistinctIgnoresTextThatWasFilteredAway) {
  const Table table = table_from("t\na\nb\nc\n");
  const std::vector<RowId> rows{0};
  EXPECT_EQ(describe(table.take(rows, pool()), pool()).column("distinct").doubles()[0], 1.0);
}

TEST(Correlation, PerfectAndUndefined) {
  const Table table = table_from("x,y,z,constant\n1,2,-1,5\n2,4,-2,5\n3,6,-3,5\n,100,1,5\n");
  const std::vector<std::string> names{"x", "y", "z", "constant"};
  const Table matrix = correlation_matrix(table, names, pool());
  EXPECT_DOUBLE_EQ(matrix.column("x").doubles()[0], 1.0);
  EXPECT_DOUBLE_EQ(matrix.column("y").doubles()[0], 1.0);  // the row with a missing x is ignored
  EXPECT_DOUBLE_EQ(matrix.column("z").doubles()[0], -1.0);
  EXPECT_TRUE(matrix.column("constant").is_null(0));
}

TEST(Correlation, RejectsText) {
  const Table table = table_from("t\na\n");
  expect_error([&] { correlation_matrix(table, std::vector<std::string>{"t"}, pool()); },
               "'t' is text");
}

}  // namespace
}  // namespace fde
