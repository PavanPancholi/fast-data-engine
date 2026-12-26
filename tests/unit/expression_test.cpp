#include "fde/expression.hpp"

#include <string>
#include <vector>

#include "test_helpers.hpp"

namespace fde {
namespace {

using testing::expect_error;

// Writes the tree with explicit parentheses, which makes precedence visible.
std::string show(const Expr& e) {
  if (e.children.empty()) return e.kind == Expr::Kind::Text ? "'" + e.text + "'" : e.text;
  std::string out = std::string("(") + (e.negated ? "not-" : "") + e.text;
  for (const Expr& child : e.children) out += " " + show(child);
  return out + ")";
}
std::string parse(const std::string& source) { return show(parse_expression(source)); }

TEST(Expression, Precedence) {
  EXPECT_EQ(parse("1 + 2 * 3"), "(+ 1 (* 2 3))");
  EXPECT_EQ(parse("(1 + 2) * 3"), "(* (+ 1 2) 3)");
  EXPECT_EQ(parse("8 - 4 - 2"), "(- (- 8 4) 2)");
  EXPECT_EQ(parse("a == 1 or b == 2 and not c == 3"),
            "(or (== a 1) (and (== b 2) (not (== c 3))))");
  EXPECT_EQ(parse("-x * 2"), "(* (- x) 2)");
  EXPECT_EQ(parse("x - -5"), "(- x -5)");
}

TEST(Expression, SpecialForms) {
  EXPECT_EQ(parse("x is null"), "(is null x)");
  EXPECT_EQ(parse("x is not null"), "(not-is null x)");
  EXPECT_EQ(parse("x not in (1, -2.5)"), "(not-in x 1 -2.5)");
  EXPECT_EQ(parse("t contains \"brain\""), "(contains t 'brain')");
  EXPECT_EQ(parse("log2(x + 1) >= 1e-3"), "(>= (log2 (+ x 1)) 1e-3)");
}

TEST(Expression, BackticksAllowAnyColumnName) {
  EXPECT_EQ(parse_expression("`p value` < 0.05").children[0].text, "p value");
  EXPECT_EQ(parse_expression("`and`").kind, Expr::Kind::Column);
}

TEST(Expression, CollectsColumnsOnce) {
  std::vector<std::string> names;
  collect_columns(parse_expression("a > b + a and log2(c) < 1 and t in ('x')"), names);
  EXPECT_EQ(names, (std::vector<std::string>{"a", "b", "c", "t"}));
}

TEST(Expression, SyntaxErrorsSayWhere) {
  expect_error([] { parse_expression("x = 5"); }, "character 3: use '=='");
  expect_error([] { parse_expression("x > "); }, "expected a value but found 'end of expression'");
  expect_error([] { parse_expression("(x > 5"); }, "expected ')'");
  expect_error([] { parse_expression("x > 5 5"); }, "unexpected '5'");
  expect_error([] { parse_expression("x == 'abc"); }, "never closed");
  expect_error([] { parse_expression("1.2.3 > 1"); }, "not a number");
  expect_error([] { parse_expression("x not 5"); }, "expected 'in' or 'contains'");
  expect_error([] { parse_expression(""); }, "expected a value");
  expect_error([] { parse_expression("x # 5"); }, "unexpected '#'");
}

TEST(Expression, ExtremeNestingIsAnErrorNotACrash) {
  expect_error([] { parse_expression(std::string(100000, '(')); }, "nested too deeply");
  expect_error([] { parse_expression(std::string(100000, '-') + "x"); }, "nested too deeply");
}

}  // namespace
}  // namespace fde
