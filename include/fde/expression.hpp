#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace fde {

// A parsed expression such as:  tissue == 'liver' and log2(expression + 1) > 3
//
// Grammar, from loosest to tightest binding:
//   or         := and ("or" and)*
//   and        := not ("and" not)*
//   not        := "not" not | comparison
//   comparison := sum [ ("==" | "!=" | "<" | "<=" | ">" | ">=") sum
//                     | "is" ["not"] "null"
//                     | ["not"] "in" "(" literal ("," literal)* ")"
//                     | ["not"] "contains" text ]
//   sum        := product (("+" | "-") product)*
//   product    := unary (("*" | "/") unary)*
//   unary      := "-" unary | primary
//   primary    := number | text | column | function "(" or ")" | "(" or ")"
//
// Text is written 'like this' or "like this". Column names with unusual characters go in backticks.
struct Expr {
  enum class Kind {
    Number,    // text = the literal as written
    Text,      // text = the string
    Column,    // text = column name
    Negate,    // children[0]
    Binary,    // text = "+", "-", "*" or "/"
    Call,      // text = function name
    Compare,   // text = comparison operator
    IsNull,    // children[0], negated
    In,        // children[0] is searched for in the remaining children, negated
    Contains,  // children[0] contains children[1], negated
    And,
    Or,
    Not,
  };

  Kind kind;
  std::string text;
  std::vector<Expr> children;
  bool negated = false;
};

// Only checks syntax. Whether columns exist and types match is checked when the expression meets a
// table. Keeping the two apart lets the command line ask which columns a query needs before it
// reads the file, and then load only those.
Expr parse_expression(std::string_view source);

// Adds every column the expression mentions to `names`, without duplicates.
void collect_columns(const Expr& expression, std::vector<std::string>& names);

}  // namespace fde
