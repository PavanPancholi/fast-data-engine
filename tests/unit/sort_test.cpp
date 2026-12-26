#include "fde/sort.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>
#include <string>
#include <vector>

#include "fde/order_key.hpp"
#include "test_helpers.hpp"

namespace fde {
namespace {

using testing::pool;
using testing::table_from;
using Rows = std::vector<RowId>;

TEST(OrderKey, PreservesOrderOfIntegers) {
  const std::vector<std::int64_t> sorted = {
      std::numeric_limits<std::int64_t>::min(), -5, -1, 0, 1, 7,
      std::numeric_limits<std::int64_t>::max()};
  for (std::size_t i = 1; i < sorted.size(); ++i) {
    EXPECT_LT(order_key(sorted[i - 1]), order_key(sorted[i]));
  }
}

TEST(OrderKey, PreservesOrderOfDoubles) {
  const double infinity = std::numeric_limits<double>::infinity();
  const std::vector<double> sorted = {-infinity, -1e300, -1.5,  -1e-310, 0.0,
                                      1e-310,    1.5,    1e300, infinity};
  for (std::size_t i = 1; i < sorted.size(); ++i) {
    EXPECT_LT(order_key(sorted[i - 1]), order_key(sorted[i])) << sorted[i];
  }
  EXPECT_EQ(order_key(-0.0), order_key(0.0));
}

struct SortCase {
  const char* name;
  SortAlgorithm algorithm;
  std::size_t threads;
};

class SortAlgorithms : public ::testing::TestWithParam<SortCase> {};

// Compares with std::stable_sort, including the order of equal keys, for sizes around every
// internal threshold and for keys with many, few and no duplicates.
TEST_P(SortAlgorithms, AgreeWithStableSort) {
  ThreadPool threads(GetParam().threads);
  std::mt19937_64 random(11);
  for (const std::size_t size : {0, 1, 2, 31, 32, 33, 1000, 4096, 40001, 300007}) {
    for (const std::uint64_t mask :
         {std::uint64_t{0}, std::uint64_t{0xF}, std::uint64_t{0xFF00FF}, ~std::uint64_t{0}}) {
      std::vector<KeyedRow> rows(size);
      for (std::size_t i = 0; i < size; ++i) rows[i] = {random() & mask, static_cast<RowId>(i)};
      std::vector<KeyedRow> expected = rows;
      std::stable_sort(expected.begin(), expected.end(),
                       [](const KeyedRow& a, const KeyedRow& b) { return a.key < b.key; });
      sort_keyed_rows(rows, GetParam().algorithm, threads);
      const bool same = std::equal(
          rows.begin(), rows.end(), expected.begin(), expected.end(),
          [](const KeyedRow& a, const KeyedRow& b) { return a.key == b.key && a.row == b.row; });
      ASSERT_TRUE(same) << "size " << size << ", mask " << mask;
    }
  }
}

INSTANTIATE_TEST_SUITE_P(All, SortAlgorithms,
                         ::testing::Values(SortCase{"Auto4", SortAlgorithm::Auto, 4},
                                           SortCase{"Merge1", SortAlgorithm::Merge, 1},
                                           SortCase{"Merge2", SortAlgorithm::Merge, 2},
                                           SortCase{"Merge7", SortAlgorithm::Merge, 7},
                                           SortCase{"Radix1", SortAlgorithm::Radix, 1},
                                           SortCase{"Radix7", SortAlgorithm::Radix, 7}),
                         [](const auto& test) { return std::string(test.param.name); });

TEST(SortedRows, SeveralColumnsAndDirections) {
  const Table table = table_from("t,x\nb,1\na,2\nb,3\na,-4\n");
  const std::vector<SortColumn> keys{{"t", false}, {"x", true}};
  EXPECT_EQ(sorted_rows(table, keys, pool()), (Rows{1, 3, 2, 0}));
}

TEST(SortedRows, MissingValuesComeLastInBothDirections) {
  const Table table = table_from("x,y\n,1\n2,1\n1,1\n,2\n");
  EXPECT_EQ(sorted_rows(table, std::vector<SortColumn>{{"x", false}}, pool()), (Rows{2, 1, 0, 3}));
  EXPECT_EQ(sorted_rows(table, std::vector<SortColumn>{{"x", true}}, pool()), (Rows{1, 2, 0, 3}));
}

TEST(SortedRows, TiesKeepTheirOrder) {
  const Table table = table_from("x\n1\n1\n0\n1\n");
  EXPECT_EQ(sorted_rows(table, std::vector<SortColumn>{{"x", true}}, pool()), (Rows{0, 1, 3, 2}));
}

}  // namespace
}  // namespace fde
