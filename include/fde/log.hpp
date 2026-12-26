#pragma once

#include <string_view>

namespace fde {

enum class LogLevel { Debug, Info, Warning, Error, Off };

// Messages below this level are dropped. The default is Warning, so normal runs are quiet.
void set_log_level(LogLevel level);
LogLevel log_level();
LogLevel parse_log_level(std::string_view name);

// Thread-safe. Always writes to stderr, because stdout carries query results.
void log(LogLevel level, std::string_view message);

}  // namespace fde
