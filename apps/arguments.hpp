#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fde::cli {

// The options a command accepts, by long name without the dashes.
struct OptionSpec {
  std::string name;
  char short_name = 0;  // 0 if there is none
  bool takes_value = true;
};

// Command-line arguments split into options and positional arguments.
class Arguments {
 public:
  // Accepts --name value, --name=value and -n value. Everything after "--" is positional. Throws on
  // unknown options and missing values.
  Arguments(const std::vector<std::string>& raw, const std::vector<OptionSpec>& specs);

  const std::vector<std::string>& positional() const { return positional_; }

  bool has(const std::string& name) const { return values_.count(name) != 0; }
  std::string get(const std::string& name, const std::string& fallback = "") const;
  std::vector<std::string> get_all(const std::string& name) const;   // for repeatable options
  std::vector<std::string> get_list(const std::string& name) const;  // comma-separated
  std::optional<std::size_t> get_count(const std::string& name) const;

 private:
  std::vector<std::string> positional_;
  std::map<std::string, std::vector<std::string>> values_;
};

std::vector<std::string> split_list(std::string_view text);

}  // namespace fde::cli
