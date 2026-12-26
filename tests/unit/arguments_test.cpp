#include "arguments.hpp"

#include <string>
#include <vector>

#include "test_helpers.hpp"

namespace fde::cli {
namespace {

using testing::expect_error;
using Strings = std::vector<std::string>;

const std::vector<OptionSpec> kSpecs = {{"output", 'o'}, {"limit"}, {"profile", 0, false}};

TEST(Arguments, AllForms) {
  const Arguments arguments(
      {"in.csv", "--limit=5", "-o", "x", "--output", "y", "--profile", "--", "--z"}, kSpecs);
  EXPECT_EQ(arguments.positional(), (Strings{"in.csv", "--z"}));
  EXPECT_EQ(arguments.get_count("limit"), 5U);
  EXPECT_EQ(arguments.get("output"), "y");
  EXPECT_EQ(arguments.get_all("output"), (Strings{"x", "y"}));
  EXPECT_TRUE(arguments.has("profile"));
}

TEST(Arguments, SingleDashMeansStdin) {
  EXPECT_EQ(Arguments({"-"}, kSpecs).positional(), (Strings{"-"}));
}

TEST(Arguments, Mistakes) {
  expect_error([] { Arguments({"--nope"}, kSpecs); }, "unknown option '--nope'");
  expect_error([] { Arguments({"-ox"}, kSpecs); }, "unknown option '-ox'");
  expect_error([] { Arguments({"--limit"}, kSpecs); }, "needs a value");
  expect_error([] { Arguments({"--profile=1"}, kSpecs); }, "does not take a value");
  expect_error([] { Arguments({"--limit", "-3"}, kSpecs).get_count("limit"); },
               "needs a whole number");
}

TEST(SplitList, TrimsAndDropsEmptyItems) {
  EXPECT_EQ(split_list(" a, b ,,c"), (Strings{"a", "b", "c"}));
}

}  // namespace
}  // namespace fde::cli
