#include "fde/expression.hpp"

#include <algorithm>
#include <cctype>
#include <utility>

#include "fde/error.hpp"
#include "fde/number_format.hpp"

namespace fde {
namespace {

// Limits recursion so that hostile input like a million "(" gives an error, not a stack overflow.
constexpr int kMaxDepth = 200;

struct Token {
  enum class Kind { Number, Text, Name, Symbol, End };
  Kind kind;
  std::string text;
  std::size_t position;
  bool in_backticks = false;  // then it is always a column, even if spelled like a keyword
};

[[noreturn]] void fail_at(std::size_t position, const std::string& message) {
  throw Error("in expression, at character " + std::to_string(position + 1) + ": " + message);
}

bool is_name_start(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }
bool is_name_part(char c) {
  return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.';
}
bool is_digit(char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; }

std::vector<Token> tokenize(std::string_view source) {
  std::vector<Token> tokens;
  std::size_t i = 0;
  while (i < source.size()) {
    const std::size_t start = i;
    const char c = source[i];
    if (std::isspace(static_cast<unsigned char>(c))) {
      ++i;
    } else if (is_digit(c) || (c == '.' && i + 1 < source.size() && is_digit(source[i + 1]))) {
      while (i < source.size() &&
             (is_name_part(source[i]) || ((source[i] == '+' || source[i] == '-') &&
                                          (source[i - 1] == 'e' || source[i - 1] == 'E')))) {
        ++i;
      }
      std::string text(source.substr(start, i - start));
      if (!parse_double(text)) fail_at(start, "'" + text + "' is not a number");
      tokens.push_back({Token::Kind::Number, std::move(text), start});
    } else if (is_name_start(c)) {
      while (i < source.size() && is_name_part(source[i])) ++i;
      tokens.push_back({Token::Kind::Name, std::string(source.substr(start, i - start)), start});
    } else if (c == '\'' || c == '"' || c == '`') {
      const std::size_t close = source.find(c, start + 1);
      if (close == std::string_view::npos) fail_at(start, "this quote is never closed");
      const bool backticks = c == '`';
      tokens.push_back({backticks ? Token::Kind::Name : Token::Kind::Text,
                        std::string(source.substr(start + 1, close - start - 1)), start,
                        backticks});
      i = close + 1;
    } else {
      const std::string_view pair = source.substr(i, 2);
      const bool two = pair == "==" || pair == "!=" || pair == "<=" || pair == ">=";
      if (!two && std::string_view("+-*/()<>,").find(c) == std::string_view::npos) {
        fail_at(start, c == '=' ? "use '==' to compare" : "unexpected '" + std::string(1, c) + "'");
      }
      i += two ? 2 : 1;
      tokens.push_back({Token::Kind::Symbol, std::string(source.substr(start, i - start)), start});
    }
  }
  tokens.push_back({Token::Kind::End, "end of expression", source.size()});
  return tokens;
}

// Recursive descent: one function per grammar rule.
class Parser {
 public:
  explicit Parser(std::string_view source) : tokens_(tokenize(source)) {}

  Expr parse() {
    Expr result = parse_or();
    if (peek().kind != Token::Kind::End)
      fail_at(peek().position, "unexpected '" + peek().text + "'");
    return result;
  }

 private:
  const Token& peek() const { return tokens_[next_]; }
  Token take() { return tokens_[next_++]; }

  bool at_symbol(std::string_view symbol) const {
    return peek().kind == Token::Kind::Symbol && peek().text == symbol;
  }
  bool accept_symbol(std::string_view symbol) {
    if (!at_symbol(symbol)) return false;
    ++next_;
    return true;
  }
  bool accept_word(std::string_view word) {
    if (peek().kind != Token::Kind::Name || peek().in_backticks || peek().text != word)
      return false;
    ++next_;
    return true;
  }
  void expect_symbol(std::string_view symbol) {
    if (!accept_symbol(symbol)) {
      fail_at(peek().position,
              "expected '" + std::string(symbol) + "' but found '" + peek().text + "'");
    }
  }

  static Expr node(Expr::Kind kind, std::string text, std::vector<Expr> children,
                   bool negated = false) {
    return Expr{kind, std::move(text), std::move(children), negated};
  }

  Expr parse_or() {
    const DepthGuard guard(*this);
    Expr left = parse_and();
    while (accept_word("or")) left = node(Expr::Kind::Or, "or", {std::move(left), parse_and()});
    return left;
  }

  Expr parse_and() {
    Expr left = parse_not();
    while (accept_word("and")) left = node(Expr::Kind::And, "and", {std::move(left), parse_not()});
    return left;
  }

  Expr parse_not() {
    const DepthGuard guard(*this);
    if (accept_word("not")) return node(Expr::Kind::Not, "not", {parse_not()});
    return parse_comparison();
  }

  Expr parse_comparison() {
    Expr left = parse_sum();
    for (const std::string_view op : {"==", "!=", "<=", ">=", "<", ">"}) {
      if (accept_symbol(op)) {
        return node(Expr::Kind::Compare, std::string(op), {std::move(left), parse_sum()});
      }
    }
    if (accept_word("is")) {
      const bool negated = accept_word("not");
      if (!accept_word("null")) fail_at(peek().position, "expected 'null' after 'is'");
      return node(Expr::Kind::IsNull, "is null", {std::move(left)}, negated);
    }
    const bool negated = accept_word("not");
    if (accept_word("in")) {
      std::vector<Expr> children{std::move(left)};
      expect_symbol("(");
      do {
        children.push_back(parse_literal());
      } while (accept_symbol(","));
      expect_symbol(")");
      return node(Expr::Kind::In, "in", std::move(children), negated);
    }
    if (accept_word("contains")) {
      if (peek().kind != Token::Kind::Text) {
        fail_at(peek().position, "'contains' must be followed by quoted text");
      }
      return node(Expr::Kind::Contains, "contains", {std::move(left), parse_literal()}, negated);
    }
    if (negated) fail_at(peek().position, "expected 'in' or 'contains' after 'not'");
    return left;
  }

  Expr parse_literal() {
    const bool minus = accept_symbol("-");
    if (peek().kind == Token::Kind::Number) {
      return node(Expr::Kind::Number, (minus ? "-" : "") + take().text, {});
    }
    if (!minus && peek().kind == Token::Kind::Text) return node(Expr::Kind::Text, take().text, {});
    fail_at(peek().position, "expected a number or quoted text");
  }

  Expr parse_sum() {
    Expr left = parse_product();
    while (at_symbol("+") || at_symbol("-")) {
      std::string op = take().text;
      left = node(Expr::Kind::Binary, std::move(op), {std::move(left), parse_product()});
    }
    return left;
  }

  Expr parse_product() {
    Expr left = parse_unary();
    while (at_symbol("*") || at_symbol("/")) {
      std::string op = take().text;
      left = node(Expr::Kind::Binary, std::move(op), {std::move(left), parse_unary()});
    }
    return left;
  }

  Expr parse_unary() {
    const DepthGuard guard(*this);
    if (!accept_symbol("-")) return parse_primary();
    // Fold "-5" into one literal, so that it still counts as a plain integer.
    if (peek().kind == Token::Kind::Number) return node(Expr::Kind::Number, "-" + take().text, {});
    return node(Expr::Kind::Negate, "-", {parse_unary()});
  }

  Expr parse_primary() {
    if (accept_symbol("(")) {
      Expr inner = parse_or();
      expect_symbol(")");
      return inner;
    }
    const Token token = take();
    switch (token.kind) {
      case Token::Kind::Number:
        return node(Expr::Kind::Number, token.text, {});
      case Token::Kind::Text:
        return node(Expr::Kind::Text, token.text, {});
      case Token::Kind::Name:
        if (!token.in_backticks && accept_symbol("(")) {
          Expr argument = parse_or();
          expect_symbol(")");
          return node(Expr::Kind::Call, token.text, {std::move(argument)});
        }
        return node(Expr::Kind::Column, token.text, {});
      default:
        fail_at(token.position, "expected a value but found '" + token.text + "'");
    }
  }

  struct DepthGuard {
    explicit DepthGuard(Parser& p) : parser(p) {
      if (++parser.depth_ > kMaxDepth) fail_at(parser.peek().position, "nested too deeply");
    }
    ~DepthGuard() { --parser.depth_; }
    DepthGuard(const DepthGuard&) = delete;
    DepthGuard& operator=(const DepthGuard&) = delete;
    Parser& parser;
  };

  std::vector<Token> tokens_;
  std::size_t next_ = 0;
  int depth_ = 0;
};

}  // namespace

Expr parse_expression(std::string_view source) { return Parser(source).parse(); }

void collect_columns(const Expr& expression, std::vector<std::string>& names) {
  if (expression.kind == Expr::Kind::Column &&
      std::find(names.begin(), names.end(), expression.text) == names.end()) {
    names.push_back(expression.text);
  }
  for (const Expr& child : expression.children) collect_columns(child, names);
}

}  // namespace fde
