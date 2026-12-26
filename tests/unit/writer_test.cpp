#include "fde/writer.hpp"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "fde/generator.hpp"
#include "test_helpers.hpp"

namespace fde {
namespace {

using testing::expect_error;
using testing::pool;
using testing::table_from;
using testing::to_csv;

std::string read_file(const std::filesystem::path& path) {
  std::ostringstream text;
  text << std::ifstream(path).rdbuf();
  return text.str();
}

class WriterFiles : public ::testing::Test {
 protected:
  void SetUp() override {
    folder_ = std::filesystem::temp_directory_path() /
              ("fde_writer_" +
               std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
    std::filesystem::create_directories(folder_);
  }
  void TearDown() override { std::filesystem::remove_all(folder_); }
  std::filesystem::path folder_;
};

TEST(Writer, CsvQuotesOnlyWhatNeedsIt) {
  const std::string csv =
      "a,b\n\"x,y\",plain\n\"say \"\"hi\"\"\",\"\"\n\"NA\",\n\"two\nlines\",1\n";
  EXPECT_EQ(to_csv(table_from(csv)), csv);
}

TEST(Writer, SingleColumnKeepsRowsWithMissingValues) {
  const Table table = table_from("x\n1\nNA\n3\n");
  EXPECT_EQ(to_csv(table), "x\n1\nNA\n3\n");
  EXPECT_EQ(table_from(to_csv(table)).row_count(), 3U);
}

TEST(Writer, JsonLines) {
  const Table table = table_from("t,x,n\n\"a\"\"\\\n\",1.5,7\nNA,inf,\n");
  EXPECT_EQ(format_table(table, OutputFormat::JsonLines, ',', pool()),
            "{\"t\":\"a\\\"\\\\\\n\",\"x\":1.5,\"n\":7}\n"
            "{\"t\":null,\"x\":null,\"n\":null}\n");
}

TEST(Writer, TextIsAligned) {
  const Table table = table_from("name,x\nlong name,1\na,2.123456789\n");
  EXPECT_EQ(format_table(table, OutputFormat::Text, ',', pool()),
            "name             x\n"
            "---------  -------\n"
            "long name        1\n"
            "a          2.12346\n");
}

TEST(Writer, LargeTableSurvivesARoundTrip) {
  GeneratorOptions options;
  options.rows = 150000;
  options.genes = 500;
  const Table table = generate_expression_data(options, pool());
  const std::string csv = to_csv(table);
  const Table again = table_from(csv);
  EXPECT_EQ(again.row_count(), options.rows);
  EXPECT_EQ(to_csv(again), csv);
}

TEST(Generator, SameDataForAnyThreadCount) {
  GeneratorOptions options;
  options.rows = 200000;
  options.genes = 100;
  ThreadPool one(1);
  EXPECT_EQ(to_csv(generate_expression_data(options, one)),
            to_csv(generate_expression_data(options, pool())));
}

TEST_F(WriterFiles, ReplacesTheFileAndLeavesNothingElseBehind) {
  const auto path = folder_ / "out.csv";
  std::ofstream(path) << "old";
  write_table(table_from("a\n1\n"), path.string(), OutputFormat::Csv, ',', pool());
  EXPECT_EQ(read_file(path), "a\n1\n");
  const auto files = std::filesystem::directory_iterator(folder_);
  EXPECT_EQ(std::distance(begin(files), end(files)), 1);
}

TEST_F(WriterFiles, ReportsUnwritablePaths) {
  expect_error([&] { write_text((folder_ / "missing" / "out.csv").string(), "x"); },
               "cannot create");
}

}  // namespace
}  // namespace fde
