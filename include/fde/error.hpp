#pragma once

#include <stdexcept>
#include <string>

namespace fde {

// Every failure a user can cause (bad file, bad query, unknown column) is reported with this type,
// so the command line can tell "you gave me bad input" apart from "the program has a bug".
class Error : public std::runtime_error {
 public:
  explicit Error(const std::string& message) : std::runtime_error(message) {}
};

}  // namespace fde
