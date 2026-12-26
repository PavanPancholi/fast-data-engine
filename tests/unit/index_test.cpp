#include "fde/index.hpp"

#include <random>
#include <string>
#include <vector>

#include "test_helpers.hpp"

namespace fde {
namespace {

using testing::pool;
using testing::table_from;
using Rows = std::vector<RowId>;

Rows to_rows(std::span<const RowId> rows) { return {rows.begin(), rows.end()}; }

TEST(KeyMap, NumbersKeysInOrderOfAppearance) {
  KeyMap map;
  for (std::uint64_t i = 0; i < 10000; ++i) ASSERT_EQ(map.id_for(i << 40), i);
  for (std::uint64_t i = 0; i < 10000; ++i) ASSERT_EQ(map.find(i << 40), i);
  EXPECT_EQ(map.find(12345), std::nullopt);
  EXPECT_EQ(map.size(), 10000U);
}

TEST(Index, TextColumn) {
  const Table table = table_from("g\nb\na\nNA\nb\n");
  const Column& column = table.column("g");
  const HashIndex hash(column);
  const SortedIndex sorted(column, pool());
  EXPECT_EQ(to_rows(hash.find("b")), (Rows{0, 3}));
  EXPECT_EQ(to_rows(sorted.find("b")), (Rows{0, 3}));
  EXPECT_EQ(scan_for(column, "b"), (Rows{0, 3}));
  EXPECT_TRUE(hash.find("zzz").empty());
  EXPECT_TRUE(sorted.find("zzz").empty());
}

TEST(Index, MissingRowsAreNotZero) {
  const Table table = table_from("x,y\n0,1\n,1\n");
  EXPECT_EQ(to_rows(HashIndex(table.column("x")).find("0")), (Rows{0}));
  EXPECT_EQ(scan_for(table.column("x"), "0"), (Rows{0}));
  EXPECT_TRUE(HashIndex(table.column("x")).find("").empty());
}

TEST(Index, AllMethodsAgreeOnRandomData) {
  std::mt19937 random(5);
  std::vector<std::optional<double>> cells;
  for (int i = 0; i < 20000; ++i) {
    cells.push_back(random() % 20 == 0
                        ? std::nullopt
                        : std::optional<double>((static_cast<int>(random() % 401) - 200) / 4.0));
  }
  const Column column = testing::double_column(cells);
  const HashIndex hash(column);
  const SortedIndex sorted(column, pool());
  for (int i = -205; i <= 205; ++i) {
    const std::string value = std::to_string(i / 4.0);
    const Rows expected = scan_for(column, value);
    ASSERT_EQ(to_rows(hash.find(value)), expected) << value;
    ASSERT_EQ(to_rows(sorted.find(value)), expected) << value;
  }
}

TEST(SortedIndex, Ranges) {
  const Table table = table_from("i,f\n5,0.5\n-3,1.5\n9,2.5\n,\n");
  const SortedIndex ints(table.column("i"), pool());
  EXPECT_EQ(to_rows(ints.find_range(-3, 5)), (Rows{1, 0}));
  EXPECT_EQ(to_rows(ints.find_range(-2.5, 100)), (Rows{0, 2}));
  EXPECT_EQ(to_rows(ints.find_range(-1e300, 1e300)), (Rows{1, 0, 2}));
  EXPECT_TRUE(ints.find_range(6, 8).empty());
  EXPECT_TRUE(ints.find_range(8, 6).empty());
  EXPECT_TRUE(ints.find_range(1e300, 1e301).empty());
  const SortedIndex floats(table.column("f"), pool());
  EXPECT_EQ(to_rows(floats.find_range(1, 2.5)), (Rows{1, 2}));
}

}  // namespace
}  // namespace fde
