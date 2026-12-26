#include "fde/mapped_file.hpp"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstring>
#include <utility>

#include "fde/error.hpp"

namespace fde {
namespace {

// Closes the descriptor on every exit path, including exceptions.
class FileDescriptor {
 public:
  explicit FileDescriptor(int fd) : fd_(fd) {}
  ~FileDescriptor() {
    if (fd_ > STDERR_FILENO) ::close(fd_);
  }
  FileDescriptor(const FileDescriptor&) = delete;
  FileDescriptor& operator=(const FileDescriptor&) = delete;
  int get() const { return fd_; }

 private:
  int fd_;
};

[[noreturn]] void fail(const std::string& action, const std::string& path) {
  throw Error("cannot " + action + " '" + path + "': " + std::strerror(errno));
}

}  // namespace

MappedFile::MappedFile(const std::string& path) {
  const FileDescriptor fd(path == "-" ? STDIN_FILENO : ::open(path.c_str(), O_RDONLY | O_CLOEXEC));
  if (fd.get() < 0) fail("open", path);

  struct stat info {};
  if (::fstat(fd.get(), &info) != 0) fail("inspect", path);
  if (S_ISDIR(info.st_mode)) throw Error("cannot read '" + path + "': it is a directory");

  if (S_ISREG(info.st_mode) && path != "-") {
    if (info.st_size == 0) return;  // mmap rejects empty files
    const auto size = static_cast<std::size_t>(info.st_size);
    void* address = ::mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd.get(), 0);
    if (address == MAP_FAILED) fail("map", path);
    mapping_ = static_cast<const char*>(address);
    mapping_size_ = size;
    return;
  }

  std::array<char, 1 << 16> block{};
  while (true) {
    const ssize_t received = ::read(fd.get(), block.data(), block.size());
    if (received < 0 && errno == EINTR) continue;
    if (received < 0) fail("read", path);
    if (received == 0) break;
    buffer_.append(block.data(), static_cast<std::size_t>(received));
  }
}

MappedFile::MappedFile(MappedFile&& other) noexcept
    : mapping_(std::exchange(other.mapping_, nullptr)),
      mapping_size_(std::exchange(other.mapping_size_, 0)),
      buffer_(std::move(other.buffer_)) {}

MappedFile::~MappedFile() {
  if (mapping_ != nullptr) ::munmap(const_cast<char*>(mapping_), mapping_size_);
}

}  // namespace fde
