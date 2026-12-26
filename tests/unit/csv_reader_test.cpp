#include "fde/csv_reader.hpp"

#include <cstdio>
#include <filesystem>
#include <random>
#include <string>
#include <vector>

#include "test_helpers.hpp"

namespace fde {
namespace {

using testing::expect_error;
using testing::pool;
using testing::table_from;
using testing::to_csv;

TEST(CsvReader, InfersTypes) {
  const Table table = table_from("id,score,name\n1,1.5,ann\n2,2,bob\n");
  EXPECT_EQ(table.column("id").type(), DataType::Int64);
  EXPECT_EQ(table.column("score").type(), DataType::Float64);
  EXPECT_EQ(table.column("name").type(), DataType::String);
  EXPECT_EQ(table.column("id").ints()[1], 2);
  EXPECT_EQ(table.column("score").doubles()[1], 2.0);
  EXPECT_EQ(table.column("name").string_at(0), "ann");
}

TEST(CsvReader, QuotedFields) {
  const Table table = table_from("a,b\n\"x,y\",\"say \"\"hi\"\"\"\n\"two\nlines\",plain\n");
  EXPECT_EQ(table.row_count(), 2U);
  EXPECT_EQ(table.column("a").string_at(0), "x,y");
  EXPECT_EQ(table.column("b").string_at(0), "say \"hi\"");
  EXPECT_EQ(table.column("a").string_at(1), "two\nlines");
}

TEST(CsvReader, MissingValues) {
  const Table table = table_from("n,s\n1,a\n,\nNA,NA\n4,\"\"\n5,\"NA\"\n");
  EXPECT_EQ(table.column("n").type(), DataType::Int64);
  EXPECT_EQ(table.column("n").null_count(), 2U);
  EXPECT_EQ(table.column("s").null_count(), 2U);
  // Quotes say "this is really text", so these two are not missing.
  EXPECT_EQ(table.column("s").string_at(3), "");
  EXPECT_EQ(table.column("s").string_at(4), "NA");
}

TEST(CsvReader, ColumnWithoutAnyValueIsNumeric) {
  const Table table = table_from("a,b\n,1\nNA,2\n");
  EXPECT_EQ(table.column("a").type(), DataType::Float64);
  EXPECT_EQ(table.column("a").null_count(), 2U);
}

TEST(CsvReader, LineEndingsBlankLinesAndMissingFinalNewline) {
  const Table table = table_from("a,b\r\n1,x\r\n\r\n\n2,\"y\"\r\n3,z");
  EXPECT_EQ(table.row_count(), 3U);
  EXPECT_EQ(table.column("b").string_at(0), "x");
  EXPECT_EQ(table.column("b").string_at(1), "y");
  EXPECT_EQ(table.column("b").string_at(2), "z");
}

TEST(CsvReader, FileEndingInADelimiterHasOneMoreEmptyField) {
  const Table table = table_from("a,b\n1,2\n3,");
  EXPECT_EQ(table.row_count(), 2U);
  EXPECT_TRUE(table.column("b").is_null(1));
}

TEST(CsvReader, ByteOrderMarkIsNotPartOfTheFirstName) {
  EXPECT_EQ(table_from("\xEF\xBB\xBFid\n1\n").name(0), "id");
}

TEST(CsvReader, RepairsUnnamedAndRepeatedColumns) {
  const Table table = table_from(",x,x\n1,2,3\n");
  EXPECT_EQ(table.names(), (std::vector<std::string>{"column_1", "x", "x_2"}));
}

TEST(CsvReader, WithoutHeader) {
  CsvReadOptions options;
  options.has_header = false;
  const Table table = table_from("1,a\n2,b\n", options);
  EXPECT_EQ(table.row_count(), 2U);
  EXPECT_EQ(table.names(), (std::vector<std::string>{"column_1", "column_2"}));
}

TEST(CsvReader, HeaderOnly) {
  const Table table = table_from("a,b\n");
  EXPECT_EQ(table.row_count(), 0U);
  EXPECT_EQ(table.column_count(), 2U);
}

TEST(CsvReader, OtherDelimiters) {
  CsvReadOptions options;
  options.delimiter = '\t';
  EXPECT_EQ(table_from("a\tb\n1,5\t2\n", options).column("a").string_at(0), "1,5");
}

TEST(CsvReader, LoadsOnlyRequestedColumns) {
  CsvReadOptions options;
  options.columns = {"c", "a"};
  const Table table = table_from("a,b,c\n1,2,3\n", options);
  EXPECT_EQ(table.names(), (std::vector<std::string>{"a", "c"}));
  options.columns = {"zzz"};
  expect_error([&] { table_from("a,b,c\n1,2,3\n", options); }, "unknown column 'zzz'");
}

TEST(CsvReader, RequestedTypeKeepsLeadingZeros) {
  CsvReadOptions options;
  options.types["id"] = DataType::String;
  EXPECT_EQ(table_from("id\n007\n", options).column("id").string_at(0), "007");
  options.types["id"] = DataType::Int64;
  expect_error([&] { table_from("id\n1\nx\n", options); }, "requested as int but contains string");
}

// The type guess only looks at the first 1000 records. These values come later.
TEST(CsvReader, WidensTypesWhenLateValuesDoNotFit) {
  std::string csv = "becomes_float,becomes_text,stays_int\n";
  for (int i = 0; i < 5000; ++i) csv += "1,2,3\n";
  csv += "1.5,2,3\n1,2.5,3\n1,oops,3\n";
  CsvReadOptions options;
  options.chunk_bytes = 1000;
  const Table table = table_from(csv, options);
  EXPECT_EQ(table.row_count(), 5003U);
  EXPECT_EQ(table.column("becomes_float").type(), DataType::Float64);
  EXPECT_EQ(table.column("becomes_float").doubles()[5000], 1.5);
  EXPECT_EQ(table.column("becomes_text").type(), DataType::String);
  EXPECT_EQ(table.column("becomes_text").string_at(0), "2");
  EXPECT_EQ(table.column("becomes_text").string_at(5002), "oops");
  EXPECT_EQ(table.column("stays_int").type(), DataType::Int64);
}

TEST(CsvReader, ErrorsNameTheLine) {
  expect_error([] { table_from("a,b\n1,2\n3\n"); }, "line 3: expected 2 fields but found 1");
  expect_error([] { table_from("a,b\n1,2,3\n"); }, "line 2: expected 2 fields but found 3");
  expect_error([] { table_from("a\n1\n5\"\n"); }, "line 3: unexpected quote");
  expect_error([] { table_from("a\n1\n\"open\n"); }, "line 3: quoted field is never closed");
  expect_error([] { table_from("a\n\"x\"y\n"); }, "line 2: unexpected text after a closing quote");
  expect_error([] { table_from(""); }, "empty");
}

TEST(CsvReader, ErrorIsTheFirstOneInTheFileEvenWithManyChunks) {
  std::string csv = "a,b\n";
  for (int i = 0; i < 2000; ++i) csv += i >= 1000 ? "1\n" : "1,2\n";
  CsvReadOptions options;
  options.chunk_bytes = 64;
  expect_error([&] { table_from(csv, options); }, "line 1002:");
}

TEST(CsvReader, CanSkipBadRows) {
  CsvReadOptions options;
  options.bad_rows = BadRowPolicy::Skip;
  const Table table = table_from("a,b\n1,2\n3\n4,5,6\n7,8\n", options);
  EXPECT_EQ(to_csv(table), "a,b\n1,2\n7,8\n");
}

// Builds random files full of quotes, delimiters and line breaks inside fields, then checks that
// the parser returns exactly the original cells for every way of cutting the file into chunks.
TEST(CsvReader, RandomFilesParseTheSameForAnyChunkSize) {
  std::mt19937 random(7);
  const std::vector<std::string> fragments = {"a", "b", ",", "\"", "\n", "\r\n", " ", "é", "1", ""};
  for (int file = 0; file < 60; ++file) {
    const std::size_t rows = 1 + random() % 40;
    std::vector<std::vector<std::string>> cells(rows, std::vector<std::string>(3));
    std::string csv = "x,y,z\n";
    for (auto& row : cells) {
      for (std::size_t column = 0; column < row.size(); ++column) {
        for (std::size_t i = random() % 6; i > 0; --i)
          row[column] += fragments[random() % fragments.size()];
        csv += column > 0 ? ",\"" : "\"";
        for (const char c : row[column]) csv += c == '"' ? "\"\"" : std::string(1, c);
        csv += '"';
      }
      csv += random() % 2 == 0 ? "\n" : "\r\n";
    }
    for (const std::size_t chunk_bytes : {1, 2, 3, 7, 16, 50, 100000}) {
      CsvReadOptions options;
      options.chunk_bytes = chunk_bytes;
      for (const char* name : {"x", "y", "z"}) options.types[name] = DataType::String;
      const Table table = table_from(csv, options);
      ASSERT_EQ(table.row_count(), rows) << csv;
      for (std::size_t row = 0; row < rows; ++row) {
        for (std::size_t column = 0; column < 3; ++column) {
          ASSERT_EQ(table.column(column).string_at(row), cells[row][column])
              << "chunks of " << chunk_bytes;
        }
      }
    }
  }
}

TEST(CsvReader, ReadsFilesAndReportsMissingOnes) {
  const auto path = std::filesystem::temp_directory_path() / "fde_csv_reader_test.csv";
  std::FILE* file = std::fopen(path.c_str(), "wb");
  ASSERT_NE(file, nullptr);
  std::fputs("a\n1\n", file);
  std::fclose(file);
  EXPECT_EQ(read_csv_file(path.string(), {}, pool()).row_count(), 1U);
  std::filesystem::remove(path);
  expect_error([&] { read_csv_file(path.string(), {}, pool()); }, "No such file");
  expect_error([] { read_csv_file("/", {}, pool()); }, "is a directory");
}

}  // namespace
}  // namespace fde
