#include "fde/number_format.hpp"

#include <array>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <system_error>

namespace fde {
namespace {

std::string_view trim(std::string_view text) {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
  return text;
}

// std::from_chars rejects a leading '+', which some instruments and spreadsheets write.
std::string_view strip_plus(std::string_view text) {
  if (text.size() > 1 && text[0] == '+' && text[1] != '-' && text[1] != '+') text.remove_prefix(1);
  return text;
}

std::optional<double> parse_with_strtod(std::string_view text) {
  const std::string copy(text);
  char* end = nullptr;
  const double value = std::strtod(copy.c_str(), &end);
  if (end != copy.c_str() + copy.size() || copy.empty()) return std::nullopt;
  return value;
}

template <typename Number>
void append_with_to_chars(std::string& out, Number value) {
  std::array<char, 32> buffer;
  const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
  out.append(buffer.data(), result.ptr);
}

}  // namespace

std::optional<std::int64_t> parse_int64(std::string_view text) {
  text = strip_plus(trim(text));
  std::int64_t value = 0;
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc{} || end != text.data() + text.size()) return std::nullopt;
  return value;
}

std::optional<double> parse_double(std::string_view text) {
  text = strip_plus(trim(text));
  if (text.empty()) return std::nullopt;
  double value = 0;
#if defined(__cpp_lib_to_chars)
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (error == std::errc::result_out_of_range && end == text.data() + text.size()) {
    // from_chars refuses values such as 1e-400. Tiny p-values like that are common in scientific
    // data, so round them to zero (or infinity) the way strtod does.
    return parse_with_strtod(text);
  }
  if (error != std::errc{} || end != text.data() + text.size()) return std::nullopt;
#else
  // Older standard libraries (for example Apple's) have no floating-point from_chars.
  const std::optional<double> parsed = parse_with_strtod(text);
  if (!parsed) return std::nullopt;
  value = *parsed;
#endif
  if (std::isnan(value)) return std::nullopt;  // columns never hold NaN; missing values are nulls
  return value;
}

void append_number(std::string& out, std::int64_t value) { append_with_to_chars(out, value); }
void append_number(std::string& out, double value) { append_with_to_chars(out, value); }

}  // namespace fde
