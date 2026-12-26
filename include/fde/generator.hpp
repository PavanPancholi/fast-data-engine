#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "fde/table.hpp"
#include "fde/thread_pool.hpp"

namespace fde {

struct GeneratorOptions {
  std::size_t rows = 1'000'000;
  std::size_t genes = 20'000;
  std::uint64_t seed = 42;
};

// Synthetic gene expression measurements with columns sample_id, gene, tissue, condition, age,
// expression and p_value. About 1% of the expression values are missing. The numbers are random and
// have no biological meaning; they exist to test and benchmark with. The same options always
// produce the same data, for any number of threads.
Table generate_expression_data(const GeneratorOptions& options, ThreadPool& pool);

}  // namespace fde
