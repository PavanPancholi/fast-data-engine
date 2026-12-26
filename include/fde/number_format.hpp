#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace fde {

// Both parsers accept the whole text or nothing: "12abc" is not a number.
std::optional<std::int64_t> parse_int64(std::string_view text);
std::optional<double> parse_double(std::string_view text);

// Appends the shortest text that parses back to exactly the same value.
void append_number(std::string& out, std::int64_t value);
void append_number(std::string& out, double value);

}  // namespace fde
