#include "fde/generator.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <memory>
#include <numbers>
#include <string_view>
#include <utility>
#include <vector>

#include "fde/error.hpp"

namespace fde {
namespace {

// Small random generator (splitmix64). The distributions in <random> may give different numbers
// with different standard libraries, which would make benchmarks on two machines use different
// data.
class Random {
 public:
  explicit Random(std::uint64_t seed) : state_(seed) {}
  std::uint64_t bits() {
    std::uint64_t x = (state_ += 0x9E3779B97F4A7C15ULL);
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
  }
  double uniform() { return static_cast<double>(bits() >> 11) * 0x1.0p-53; }  // [0, 1)
  std::size_t below(std::size_t limit) {
    return std::min(static_cast<std::size_t>(uniform() * static_cast<double>(limit)), limit - 1);
  }
  double normal() {  // Box-Muller transform
    const double radius = std::sqrt(-2.0 * std::log(1.0 - uniform()));
    return radius * std::cos(2.0 * std::numbers::pi * uniform());
  }

 private:
  std::uint64_t state_;
};

double round_to(double value, double scale) { return std::round(value * scale) / scale; }

template <typename Names>
std::shared_ptr<const StringDictionary> dictionary_of(const Names& names) {
  auto dictionary = std::make_shared<StringDictionary>();
  for (const auto& name : names) dictionary->intern(name);
  return dictionary;
}

}  // namespace

Table generate_expression_data(const GeneratorOptions& options, ThreadPool& pool) {
  if (options.genes == 0) throw Error("the number of genes must be at least 1");
  static constexpr std::array<std::string_view, 8> kTissues = {
      "liver", "lung",       "brain, cortex", "heart", "kidney", "muscle, skeletal",
      "skin",  "whole blood"};
  static constexpr std::array<std::string_view, 2> kConditions = {"control", "treated"};

  std::vector<std::string> gene_names;
  std::vector<double> baseline;  // typical log2 expression of each gene
  std::vector<double> effect;    // change under treatment; zero for most genes
  Random gene_random(options.seed);
  for (std::size_t gene = 0; gene < options.genes; ++gene) {
    std::array<char, 32> name{};
    std::snprintf(name.data(), name.size(), "GENE%06zu", gene + 1);
    gene_names.emplace_back(name.data());
    baseline.push_back(4.0 + 2.0 * gene_random.normal());
    const bool responds = gene_random.uniform() < 0.1;
    effect.push_back(responds ? 1.5 * gene_random.normal() : 0.0);
  }

  const std::size_t rows = options.rows;
  std::vector<std::int64_t> sample_id(rows);
  std::vector<StringDictionary::Code> gene(rows);
  std::vector<StringDictionary::Code> tissue(rows);
  std::vector<StringDictionary::Code> condition(rows);
  std::vector<std::int64_t> age(rows);
  std::vector<double> expression(rows);
  std::vector<double> p_value(rows);
  Bitmap expression_missing(rows);
  pool.parallel_rows(rows, [&](std::size_t begin, std::size_t end) {
    // Each block has its own generator, seeded by its position, so blocks can run in any order.
    Random random(Random(options.seed ^ (begin + 1)).bits());
    for (std::size_t row = begin; row < end; ++row) {
      const std::size_t g = random.below(options.genes);
      sample_id[row] = static_cast<std::int64_t>(row + 1);
      gene[row] = static_cast<StringDictionary::Code>(g);
      tissue[row] = static_cast<StringDictionary::Code>(random.below(kTissues.size()));
      condition[row] = static_cast<StringDictionary::Code>(random.below(kConditions.size()));
      age[row] = static_cast<std::int64_t>(18 + random.below(70));
      const double log_expression =
          baseline[g] + (condition[row] == 1 ? effect[g] : 0.0) + 0.5 * random.normal();
      p_value[row] = round_to(random.uniform(), 1e6);
      if (random.uniform() < 0.01) {
        expression_missing.set(row);
      } else {
        expression[row] = round_to(std::exp2(log_expression), 1e4);
      }
    }
  });

  Table table;
  table.add_column("sample_id", Column(std::move(sample_id)));
  table.add_column("gene", Column(StringValues{std::move(gene), dictionary_of(gene_names)}));
  table.add_column("tissue", Column(StringValues{std::move(tissue), dictionary_of(kTissues)}));
  table.add_column("condition",
                   Column(StringValues{std::move(condition), dictionary_of(kConditions)}));
  table.add_column("age", Column(std::move(age)));
  table.add_column("expression", Column(std::move(expression), std::move(expression_missing)));
  table.add_column("p_value", Column(std::move(p_value)));
  return table;
}

}  // namespace fde
