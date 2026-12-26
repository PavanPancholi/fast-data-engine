#include "fde/number_format.hpp"

#include <gtest/gtest.h>

#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <random>

namespace fde {
namespace {

TEST(ParseInt64, AcceptsWholeNumbers) {
  EXPECT_EQ(parse_int64("0"), 0);
  EXPECT_EQ(parse_int64("-42"), -42);
  EXPECT_EQ(parse_int64("+7"), 7);
  EXPECT_EQ(parse_int64("  12 "), 12);
  EXPECT_EQ(parse_int64("9223372036854775807"), std::numeric_limits<std::int64_t>::max());
  EXPECT_EQ(parse_int64("-9223372036854775808"), std::numeric_limits<std::int64_t>::min());
}

TEST(ParseInt64, RejectsEverythingElse) {
  for (const char* text :
       {"", " ", "abc", "1.0", "12abc", "1 2", "+-3", "++3", "9223372036854775808"}) {
    EXPECT_EQ(parse_int64(text), std::nullopt) << text;
  }
}

TEST(ParseDouble, AcceptsCommonNotations) {
  EXPECT_EQ(parse_double("1.5"), 1.5);
  EXPECT_EQ(parse_double("+2.5e3"), 2500.0);
  EXPECT_EQ(parse_double("-.5"), -0.5);
  EXPECT_EQ(parse_double("inf"), std::numeric_limits<double>::infinity());
}

TEST(ParseDouble, RejectsEverythingElse) {
  for (const char* text : {"", "-", "1.5x", "1,5", "nan", "0x10", "1e"}) {
    EXPECT_EQ(parse_double(text), std::nullopt) << text;
  }
}

TEST(ParseDouble, TinyPValuesBecomeZeroInsteadOfFailing) {
  EXPECT_EQ(parse_double("1e-400"), 0.0);
  EXPECT_EQ(parse_double("1e400"), std::numeric_limits<double>::infinity());
}

TEST(AppendNumber, RandomDoublesSurviveARoundTrip) {
  std::mt19937_64 random(1);
  for (int i = 0; i < 100000; ++i) {
    const double value = std::bit_cast<double>(random());
    if (std::isnan(value)) continue;
    std::string text;
    append_number(text, value);
    ASSERT_EQ(parse_double(text), value) << text;
  }
}

}  // namespace
}  // namespace fde
