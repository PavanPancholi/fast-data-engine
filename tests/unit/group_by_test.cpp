#include "fde/group_by.hpp"

#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "fde/moments.hpp"
#include "test_helpers.hpp"

namespace fde {
namespace {

using testing::expect_error;
using testing::pool;
using testing::table_from;
using testing::to_csv;
using Names = std::vector<std::string>;

TEST(GroupBy, AllAggregates) {
  const Table table = table_from("t,x\na,1\nb,5\na,3\nb,\n");
  const Table out = group_by(
      table, Names{"t"},
      parse_aggregates("count(), count(x), sum(x), mean(x), min(x), max(x), var(x)"), pool());
  EXPECT_EQ(to_csv(out),
            "t,count,count_x,sum_x,mean_x,min_x,max_x,var_x\n"
            "a,2,2,4,2,1,3,2\n"
            "b,2,1,5,5,5,5,\n");
}

TEST(GroupBy, MissingKeysFormTheirOwnGroup) {
  const Table table = table_from("k,x\n0,1\n,2\n0,3\n,4\n");
  EXPECT_EQ(to_csv(group_by(table, Names{"k"}, parse_aggregates("sum(x)"), pool())),
            "k,sum_x\n0,4\n,6\n");
}

TEST(GroupBy, SeveralKeysOfDifferentTypes) {
  const Table table = table_from("a,b,x\nu,1.5,1\nu,2.5,1\nv,1.5,1\nu,1.5,1\n");
  EXPECT_EQ(to_csv(group_by(table, Names{"a", "b"}, parse_aggregates("count()"), pool())),
            "a,b,count\nu,1.5,2\nu,2.5,1\nv,1.5,1\n");
}

TEST(GroupBy, EmptyTable) {
  EXPECT_EQ(group_by(table_from("a,x\n"), Names{"a"}, parse_aggregates("count(), mean(x)"), pool())
                .row_count(),
            0U);
}

TEST(GroupBy, MatchesASimpleMapAndIsIdenticalForAnyThreadCount) {
  std::mt19937 random(9);
  std::vector<std::int64_t> a(300000);
  std::vector<std::int64_t> b(a.size());
  std::vector<double> x(a.size());
  std::map<std::pair<std::int64_t, std::int64_t>, Moments> expected;
  for (std::size_t i = 0; i < a.size(); ++i) {
    a[i] = static_cast<std::int64_t>(random() % 50) - 25;
    b[i] = static_cast<std::int64_t>(random() % 40);
    x[i] = static_cast<double>(random()) / 1e6;
    expected[{a[i], b[i]}].add(x[i]);
  }
  Table table;
  table.add_column("a", Column(std::move(a)));
  table.add_column("b", Column(std::move(b)));
  table.add_column("x", Column(std::move(x)));

  const auto aggregates = parse_aggregates("count(), mean(x), std(x)");
  const Table out = group_by(table, Names{"a", "b"}, aggregates, pool());
  ASSERT_EQ(out.row_count(), expected.size());
  for (std::size_t i = 0; i < out.row_count(); ++i) {
    const Moments& group = expected.at({out.column("a").ints()[i], out.column("b").ints()[i]});
    ASSERT_EQ(out.column("count").ints()[i], static_cast<std::int64_t>(group.count));
    ASSERT_NEAR(out.column("mean_x").doubles()[i], group.mean, 1e-10 * group.mean);
    ASSERT_NEAR(out.column("std_x").doubles()[i], *group.standard_deviation(), 1e-8 * group.mean);
  }
  ThreadPool one(1);
  EXPECT_EQ(to_csv(group_by(table, Names{"a", "b"}, aggregates, one)), to_csv(out));
}

TEST(ParseAggregates, ReportsMistakes) {
  expect_error([] { parse_aggregates("mean"); }, "write them like");
  expect_error([] { parse_aggregates("median(x)"); }, "unknown aggregate 'median'");
  expect_error([] { parse_aggregates("mean()"); }, "needs a column");
  expect_error([] { parse_aggregates("count() sum(x)"); }, "expected ','");
  expect_error(
      [] { group_by(table_from("a,t\n1,x\n"), Names{"a"}, parse_aggregates("mean(t)"), pool()); },
      "'t' is text");
}

}  // namespace
}  // namespace fde
