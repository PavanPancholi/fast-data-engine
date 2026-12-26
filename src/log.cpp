#include "fde/log.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>

#include "fde/error.hpp"

namespace fde {
namespace {

std::atomic<LogLevel> g_level{LogLevel::Warning};

const char* name_of(LogLevel level) {
  switch (level) {
    case LogLevel::Debug:
      return "debug";
    case LogLevel::Info:
      return "info";
    case LogLevel::Warning:
      return "warning";
    default:
      return "error";
  }
}

}  // namespace

void set_log_level(LogLevel level) { g_level = level; }
LogLevel log_level() { return g_level; }

LogLevel parse_log_level(std::string_view name) {
  if (name == "debug") return LogLevel::Debug;
  if (name == "info") return LogLevel::Info;
  if (name == "warning") return LogLevel::Warning;
  if (name == "error") return LogLevel::Error;
  if (name == "off") return LogLevel::Off;
  throw Error("unknown log level '" + std::string(name) +
              "' (expected debug, info, warning, error or off)");
}

void log(LogLevel level, std::string_view message) {
  if (level < g_level.load() || level == LogLevel::Off) return;
  static const auto start = std::chrono::steady_clock::now();
  const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
  // A single fprintf call is atomic with respect to other stdio calls, so lines never interleave.
  std::fprintf(stderr, "[%8.3fs] %s: %.*s\n", elapsed.count(), name_of(level),
               static_cast<int>(message.size()), message.data());
}

}  // namespace fde
