// Splits an uploaded update into the firmware image and the signature that
// tools/release.py adds to its end:
//   image | DER signature | 1 byte signature length | "BLS1"
#pragma once
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>

namespace buslink {

class SignedFile {
 public:
  using Sink = std::function<bool(const uint8_t*, size_t)>;
  explicit SignedFile(Sink sink) : sink_(std::move(sink)) {}

  // Passes image bytes on, holding back what might be the signature.
  bool write(const uint8_t* data, size_t len) {
    tail_.append(reinterpret_cast<const char*>(data), len);
    if (tail_.size() <= kMaxTail) return true;
    return flush(tail_.size() - kMaxTail);
  }

  // Passes on the last image bytes and returns the signature.
  bool finish(std::string* signature) {
    const size_t n = tail_.size();
    if (n < 5 || std::memcmp(tail_.data() + n - 4, "BLS1", 4) != 0) return false;
    const size_t length = static_cast<uint8_t>(tail_[n - 5]);
    if (length < 8 || length > 72 || length + 5 > n) return false;
    *signature = tail_.substr(n - 5 - length, length);
    return flush(n - 5 - length);
  }

 private:
  static constexpr size_t kMaxTail = 72 + 5;
  bool flush(size_t n) {
    const bool ok = n == 0 || sink_(reinterpret_cast<const uint8_t*>(tail_.data()), n);
    tail_.erase(0, n);
    return ok;
  }
  Sink sink_;
  std::string tail_;
};

}  // namespace buslink
