#include "fde/evaluate.hpp"

#include <cmath>
#include <random>
#include <vector>

#include "test_helpers.hpp"

namespace fde {
namespace {

using testing::expect_error;
using testing::pool;
using testing::table_from;
using Rows = std::vector<RowId>;

const Table& sample() {
  static const Table table = table_from(
      "gene,tissue,age,level\n"
      "A,liver,30,1.5\n"  // 0
      "B,lung,40,\n"      // 1
      "C,,50,0\n"         // 2
      "D,liver,,-2\n"     // 3
      "E,brain,60,8\n");  // 4
  return table;
}

Rows where(const std::string& condition) {
  return filter_rows(sample(), parse_expression(condition), pool());
}

TEST(Filter, NumbersAndText) {
  EXPECT_EQ(where("age > 40"), (Rows{2, 4}));
  EXPECT_EQ(where("40 >= age"), (Rows{0, 1}));
  EXPECT_EQ(where("age >= 30.5 and age != 50"), (Rows{1, 4}));
  EXPECT_EQ(where("tissue == 'liver'"), (Rows{0, 3}));
  EXPECT_EQ(where("'liver' < tissue"), (Rows{1}));
  EXPECT_EQ(where("tissue == 'nowhere'"), Rows{});
  EXPECT_EQ(where("tissue contains 'l'"), (Rows{0, 1, 3}));
  EXPECT_EQ(where("gene in ('A', 'E', 'Z')"), (Rows{0, 4}));
  EXPECT_EQ(where("age in (30, 60) or level == -2"), (Rows{0, 3, 4}));
  EXPECT_EQ(where("log2(level) == 3"), (Rows{4}));
  EXPECT_EQ(where("level < age / 20"), (Rows{2}));
}

TEST(Filter, MissingValuesNeverMatchEvenWhenNegated) {
  EXPECT_EQ(where("tissue != 'liver'"), (Rows{1, 4}));
  EXPECT_EQ(where("not tissue == 'liver'"), (Rows{1, 4}));
  EXPECT_EQ(where("tissue not in ('liver')"), (Rows{1, 4}));
  EXPECT_EQ(where("tissue not contains 'liver'"), (Rows{1, 4}));
  EXPECT_EQ(where("not (age > 40)"), (Rows{0, 1}));
  EXPECT_EQ(where("level != 0"), (Rows{0, 3, 4}));
  EXPECT_EQ(where("age not in (30, 40)"), (Rows{2, 4}));
}

TEST(Filter, NotFollowsDeMorgan) {
  EXPECT_EQ(where("not (age > 40 or tissue == 'lung')"), (Rows{0}));
  // Row 2 has no tissue, so its answer is unknown. Row 3 has no age, but a liver is certainly not a
  // brain, so the condition in parentheses is false no matter what the age is.
  EXPECT_EQ(where("not (age > 40 and tissue == 'brain')"), (Rows{0, 1, 3}));
  EXPECT_EQ(where("not not age > 40"), (Rows{2, 4}));
}

TEST(Filter, NullChecks) {
  EXPECT_EQ(where("tissue is null"), (Rows{2}));
  EXPECT_EQ(where("level is null"), (Rows{1}));
  EXPECT_EQ(where("not level is null"), (Rows{0, 2, 3, 4}));
  EXPECT_EQ(where("log2(level) is null"), (Rows{1, 3}));  // log2(-2) is undefined
}

TEST(Filter, LargeIntegersAreComparedExactly) {
  const Table table = table_from("id\n9007199254740992\n9007199254740993\n");
  EXPECT_EQ(filter_rows(table, parse_expression("id == 9007199254740993"), pool()), (Rows{1}));
}

TEST(Filter, TypeErrorsAreExplained) {
  expect_error([] { where("tissue > 5"); }, "'tissue' is text");
  expect_error([] { where("tissue + 1 > 5"); }, "'tissue' is text");
  expect_error([] { where("age == 'old'"); }, "expected a number but found the text 'old'");
  expect_error([] { where("age"); }, "expected a condition");
  expect_error([] { where("(age > 5) + 1 > 2"); }, "expected a number but found a condition");
  expect_error([] { where("age contains '5'"); }, "only works on text");
  expect_error([] { where("sin(age) > 0"); }, "unknown function 'sin'");
  expect_error([] { where("nope > 0"); }, "unknown column 'nope'");
}

// The filter works in batches of 1024 rows and tasks of 65536. This crosses both boundaries.
TEST(Filter, MatchesASimpleLoopOnManyRows) {
  std::mt19937 random(3);
  std::vector<std::optional<std::int64_t>> cells;
  for (int i = 0; i < 200003; ++i) {
    cells.push_back(random() % 10 == 0 ? std::nullopt
                                       : std::optional<std::int64_t>(random() % 100));
  }
  Table table;
  table.add_column("x", testing::int_column(cells));
  Rows expected;
  for (std::size_t i = 0; i < cells.size(); ++i) {
    if (cells[i] && (*cells[i] < 10 || *cells[i] * 2 > 190))
      expected.push_back(static_cast<RowId>(i));
  }
  EXPECT_EQ(filter_rows(table, parse_expression("x < 10 or x * 2 > 190"), pool()), expected);
}

TEST(Compute, ArithmeticAndMissingValues) {
  const Column column =
      compute_column(sample(), parse_expression("(level + 1) * 2 - age / 10"), pool());
  EXPECT_DOUBLE_EQ(column.doubles()[0], 2.0);
  EXPECT_TRUE(column.is_null(1));
  EXPECT_TRUE(column.is_null(3));
  EXPECT_DOUBLE_EQ(column.doubles()[4], 12.0);
}

TEST(Compute, UndefinedResultsBecomeMissing) {
  const Column root = compute_column(sample(), parse_expression("sqrt(level)"), pool());
  EXPECT_TRUE(root.is_null(3));
  const Column ratio = compute_column(sample(), parse_expression("level / level"), pool());
  EXPECT_TRUE(ratio.is_null(2));  // 0 / 0
  const Column inverse = compute_column(sample(), parse_expression("1 / level"), pool());
  EXPECT_TRUE(std::isinf(inverse.doubles()[2]));
}

TEST(Compute, PlainColumnKeepsItsType) {
  EXPECT_EQ(compute_column(sample(), parse_expression("gene"), pool()).type(), DataType::String);
}

}  // namespace
}  // namespace fde
