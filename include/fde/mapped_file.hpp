#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace fde {

// Read-only view of a whole file.
//
// Regular files are memory-mapped: the operating system loads pages as they are touched and can
// drop them again under memory pressure, so the raw text is never copied into our own memory. Pipes
// and stdin (path "-") cannot be mapped, so they are read into a buffer instead.
class MappedFile {
 public:
  explicit MappedFile(const std::string& path);
  ~MappedFile();

  MappedFile(MappedFile&& other) noexcept;
  MappedFile& operator=(MappedFile&&) = delete;
  MappedFile(const MappedFile&) = delete;
  MappedFile& operator=(const MappedFile&) = delete;

  std::string_view bytes() const {
    return mapping_ != nullptr ? std::string_view(mapping_, mapping_size_)
                               : std::string_view(buffer_);
  }

 private:
  const char* mapping_ = nullptr;
  std::size_t mapping_size_ = 0;
  std::string buffer_;
};

}  // namespace fde
