#pragma once

#include <string>
#include <vector>

namespace fde::cli {

// Runs one command, for example {"stats", "data.csv", "--threads", "4"}. Returns the exit code.
// Throws fde::Error for anything the user can fix.
int run(const std::vector<std::string>& arguments);

}  // namespace fde::cli
