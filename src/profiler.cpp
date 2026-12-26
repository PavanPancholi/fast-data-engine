#include "fde/profiler.hpp"

#include <sys/resource.h>

#include <array>
#include <cstdio>
#include <string_view>

namespace fde {
namespace {

constexpr double kMegabyte = 1e6;

template <typename... Arguments>
std::string format(const char* pattern, Arguments... arguments) {
  std::array<char, 256> buffer{};
  std::snprintf(buffer.data(), buffer.size(), pattern, arguments...);
  return buffer.data();
}

std::string json_text(std::string_view text) {
  std::string out = "\"";
  for (const char c : text) {
    if (c == '"' || c == '\\') out += '\\';
    out += static_cast<unsigned char>(c) < 0x20 ? ' ' : c;
  }
  return out + "\"";
}

}  // namespace

std::size_t peak_memory_bytes() {
  rusage usage{};
  if (getrusage(RUSAGE_SELF, &usage) != 0) return 0;
#ifdef __APPLE__
  return static_cast<std::size_t>(usage.ru_maxrss);  // bytes
#else
  return static_cast<std::size_t>(usage.ru_maxrss) * 1024;  // kilobytes
#endif
}

double Profiler::total_seconds() const {
  double total = 0;
  for (const Stage& stage : stages_) total += stage.seconds;
  return total;
}

std::string Profiler::to_text(std::size_t threads) const {
  std::string out =
      format("%-12s %10s %8s %14s %12s\n", "step", "time (ms)", "share", "rows out", "MB/s");
  const double total = total_seconds();
  for (const Stage& stage : stages_) {
    out += format("%-12s %10.1f %7.1f%% %14zu ", stage.name.c_str(), stage.seconds * 1e3,
                  total > 0 ? 100 * stage.seconds / total : 0.0, stage.rows);
    out += stage.bytes > 0 && stage.seconds > 0
               ? format("%12.0f\n", static_cast<double>(stage.bytes) / kMegabyte / stage.seconds)
               : format("%12s\n", "-");
  }
  out += format("total %.1f ms with %zu thread(s), peak memory %.0f MB\n", total * 1e3, threads,
                static_cast<double>(peak_memory_bytes()) / kMegabyte);
  return out;
}

std::string Profiler::to_json(const std::string& command, std::size_t threads) const {
  std::string out = "{\n  \"command\": " + json_text(command) + ",\n";
  out += format("  \"threads\": %zu,\n  \"total_seconds\": %.6f,\n  \"peak_memory_bytes\": %zu,\n",
                threads, total_seconds(), peak_memory_bytes());
  out += "  \"stages\": [";
  for (std::size_t i = 0; i < stages_.size(); ++i) {
    const Stage& stage = stages_[i];
    out += (i > 0 ? ",\n    " : "\n    ");
    out += "{\"name\": " + json_text(stage.name) +
           format(", \"seconds\": %.6f, \"rows\": %zu, \"input_bytes\": %zu}", stage.seconds,
                  stage.rows, stage.bytes);
  }
  return out + "\n  ]\n}\n";
}

}  // namespace fde
