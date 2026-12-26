#include <cstdio>
#include <exception>
#include <new>
#include <string>
#include <vector>

#include "commands.hpp"
#include "fde/error.hpp"

int main(int argc, char** argv) {
  try {
    return fde::cli::run(std::vector<std::string>(argv + 1, argv + argc));
  } catch (const fde::Error& error) {
    std::fprintf(stderr, "fde: %s\n", error.what());
    return 1;
  } catch (const std::bad_alloc&) {
    std::fprintf(stderr, "fde: out of memory; try loading fewer columns with --select\n");
    return 2;
  } catch (const std::exception& error) {
    std::fprintf(stderr, "fde: internal error: %s\n", error.what());
    return 2;
  }
}
