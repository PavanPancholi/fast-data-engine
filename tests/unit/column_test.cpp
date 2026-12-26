#include "fde/column.hpp"

#include <random>
#include <set>
#include <string>
#include <vector>

#include "test_helpers.hpp"

namespace fde {
namespace {

using testing::double_column;
using testing::expect_error;
using testing::int_column;
using testing::pool;

TEST(Bitmap, SetsCountsAndVisits) {
  Bitmap bitmap(200);
  const std::vector<std::size_t> expected{0, 63, 64, 127, 199};
  for (const std::size_t i : expected) bitmap.set(i);
  EXPECT_EQ(bitmap.count(), expected.size());
  EXPECT_TRUE(bitmap.test(63));
  EXPECT_FALSE(bitmap.test(65));
  std::vector<std::size_t> visited;
  bitmap.for_each_set([&](std::size_t i) { visited.push_back(i); });
  EXPECT_EQ(visited, expected);
}

TEST(Bitmap, PushBackAcrossWordBoundary) {
  Bitmap bitmap;
  for (std::size_t i = 0; i < 130; ++i) bitmap.push_back(i % 3 == 0);
  EXPECT_EQ(bitmap.size(), 130U);
  for (std::size_t i = 0; i < 130; ++i) EXPECT_EQ(bitmap.test(i), i % 3 == 0) << i;
}

TEST(StringDictionary, StoresEachStringOnce) {
  StringDictionary dictionary;
  EXPECT_EQ(dictionary.intern("liver"), 0U);
  EXPECT_EQ(dictionary.intern("lung"), 1U);
  EXPECT_EQ(dictionary.intern("liver"), 0U);
  EXPECT_EQ(dictionary.intern(""), 2U);
  EXPECT_EQ(dictionary.size(), 3U);
  EXPECT_EQ(dictionary.at(1), "lung");
  EXPECT_EQ(dictionary.find("lung"), 1U);
  EXPECT_EQ(dictionary.find("heart"), std::nullopt);
}

TEST(StringDictionary, StaysCorrectWhileGrowing) {
  StringDictionary dictionary;
  for (int i = 0; i < 20000; ++i) {
    ASSERT_EQ(dictionary.intern("gene" + std::to_string(i)), static_cast<std::uint32_t>(i));
  }
  for (int i = 0; i < 20000; ++i) {
    ASSERT_EQ(dictionary.find("gene" + std::to_string(i)), static_cast<std::uint32_t>(i));
  }
}

TEST(StringDictionary, MergeTranslatesCodes) {
  StringDictionary a;
  a.intern("x");
  a.intern("y");
  StringDictionary b;
  b.intern("y");
  b.intern("z");
  EXPECT_EQ(a.merge(b), (std::vector<StringDictionary::Code>{1, 2}));
  EXPECT_EQ(a.at(2), "z");
}

TEST(StringDictionary, RanksFollowAlphabeticalOrder) {
  StringDictionary dictionary;
  for (const char* text : {"pear", "apple", "zebra", "banana"}) dictionary.intern(text);
  EXPECT_EQ(dictionary.ranks(), (std::vector<StringDictionary::Code>{2, 0, 3, 1}));
}

TEST(Column, DropsTheBitmapWhenNothingIsMissing) {
  const Column column = int_column({1, 2, 3});
  EXPECT_FALSE(column.has_nulls());
  EXPECT_FALSE(column.is_null(1));
}

TEST(Column, TakeReordersValuesAndMissingMarks) {
  const Column column = double_column({1.5, std::nullopt, 3.5});
  const std::vector<RowId> rows{2, 1, 1, 0};
  const Column taken = column.take(rows, pool());
  EXPECT_EQ(taken.size(), 4U);
  EXPECT_EQ(taken.null_count(), 2U);
  EXPECT_EQ(taken.doubles()[0], 3.5);
  EXPECT_TRUE(taken.is_null(1));
  EXPECT_EQ(taken.doubles()[3], 1.5);
}

TEST(Column, FilteredTextSharesTheDictionary) {
  const Table table = testing::table_from("t\na\nb\nc\n");
  const std::vector<RowId> rows{2};
  const Table taken = table.take(rows, pool());
  EXPECT_EQ(&taken.column("t").dictionary(), &table.column("t").dictionary());
  EXPECT_EQ(taken.column("t").string_at(0), "c");
}

TEST(Table, RejectsInconsistentColumns) {
  Table table;
  table.add_column("a", int_column({1, 2}));
  expect_error([&] { table.add_column("a", int_column({1, 2})); }, "already exists");
  expect_error([&] { table.add_column("b", int_column({1})); }, "1 rows but the table has 2");
}

TEST(Table, UnknownColumnListsTheAlternatives) {
  const Table table = testing::table_from("gene,tissue\nA,liver\n");
  expect_error([&] { table.column("genes"); },
               "unknown column 'genes'; available columns: gene, tissue");
}

TEST(Table, HeadHandlesShortTables) {
  const Table table = testing::table_from("a\n1\n2\n");
  EXPECT_EQ(table.head(1, pool()).row_count(), 1U);
  EXPECT_EQ(table.head(10, pool()).row_count(), 2U);
}

}  // namespace
}  // namespace fde
