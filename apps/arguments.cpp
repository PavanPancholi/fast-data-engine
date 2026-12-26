#include "arguments.hpp"

#include <algorithm>

#include "fde/error.hpp"
#include "fde/number_format.hpp"

namespace fde::cli {

Arguments::Arguments(const std::vector<std::string>& raw, const std::vector<OptionSpec>& specs) {
  for (std::size_t i = 0; i < raw.size(); ++i) {
    const std::string& argument = raw[i];
    if (argument == "--") {
      positional_.insert(positional_.end(), raw.begin() + static_cast<std::ptrdiff_t>(i) + 1,
                         raw.end());
      return;
    }
    if (argument.size() < 2 || argument[0] != '-') {  // a lone "-" means stdin
      positional_.push_back(argument);
      continue;
    }

    const bool is_long = argument[1] == '-';
    std::string name = argument.substr(is_long ? 2 : 1);
    std::optional<std::string> value;
    if (const std::size_t equals = name.find('='); is_long && equals != std::string::npos) {
      value = name.substr(equals + 1);
      name.resize(equals);
    }
    const auto spec = std::find_if(specs.begin(), specs.end(), [&](const OptionSpec& candidate) {
      return is_long ? candidate.name == name : name == std::string(1, candidate.short_name);
    });
    if (spec == specs.end()) throw Error("unknown option '" + argument + "'");
    if (!spec->takes_value) {
      if (value) throw Error("option '--" + spec->name + "' does not take a value");
      values_[spec->name].emplace_back();
      continue;
    }
    if (!value) {
      if (i + 1 >= raw.size()) throw Error("option '" + argument + "' needs a value");
      value = raw[++i];
    }
    values_[spec->name].push_back(*value);
  }
}

std::string Arguments::get(const std::string& name, const std::string& fallback) const {
  const auto found = values_.find(name);
  return found == values_.end() ? fallback : found->second.back();
}

std::vector<std::string> Arguments::get_all(const std::string& name) const {
  const auto found = values_.find(name);
  return found == values_.end() ? std::vector<std::string>{} : found->second;
}

std::vector<std::string> Arguments::get_list(const std::string& name) const {
  return has(name) ? split_list(get(name)) : std::vector<std::string>{};
}

std::optional<std::size_t> Arguments::get_count(const std::string& name) const {
  if (!has(name)) return std::nullopt;
  const auto value = parse_int64(get(name));
  if (!value || *value < 0) {
    throw Error("option '--" + name + "' needs a whole number, not '" + get(name) + "'");
  }
  return static_cast<std::size_t>(*value);
}

std::vector<std::string> split_list(std::string_view text) {
  std::vector<std::string> items;
  while (true) {
    const std::size_t comma = text.find(',');
    std::string_view item = text.substr(0, comma);
    while (!item.empty() && item.front() == ' ') item.remove_prefix(1);
    while (!item.empty() && item.back() == ' ') item.remove_suffix(1);
    if (!item.empty()) items.emplace_back(item);
    if (comma == std::string_view::npos) return items;
    text.remove_prefix(comma + 1);
  }
}

}  // namespace fde::cli
