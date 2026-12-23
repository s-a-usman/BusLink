// Writes a new firmware version to the spare slot, but only starts it when
// its signature is genuine.
#pragma once
#include <esp_ota_ops.h>
#include <mbedtls/sha256.h>

#include <string>

class OtaWriter {
 public:
  ~OtaWriter() { abort(); }
  bool begin();
  bool write(const uint8_t* data, size_t len);
  // Checks the signature over what was written, then selects it for next boot.
  bool finish(const std::string& derSignature);
  void abort();
  size_t written() const { return written_; }
  const char* error() const { return error_; }

 private:
  bool fail(const char* why);
  const esp_partition_t* slot_ = nullptr;
  esp_ota_handle_t handle_ = 0;
  mbedtls_sha256_context sha_;
  bool open_ = false;
  size_t written_ = 0;
  const char* error_ = "";
};

namespace ota {
bool keyInstalled();
bool signatureValid(const uint8_t hash[32], const std::string& der);
bool fromHex(const std::string& hex, uint8_t* out, size_t size);
std::string fromBase64(const std::string& text);
// True while a new version is on trial and hasn't reached the server yet.
bool onTrial();
void accept();
[[noreturn]] void rollBack();
}  // namespace ota
