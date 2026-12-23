#include "ota.h"

#include <Arduino.h>
#include <mbedtls/base64.h>
#include <mbedtls/pk.h>

#include <cstring>

#include "update_key.h"

// Tells the Arduino core to leave a new version on trial. Without this it
// accepts the version at start-up, before the connection has been proven.
extern "C" bool verifyRollbackLater() { return true; }

bool OtaWriter::fail(const char* why) {
  error_ = why;
  abort();
  return false;
}

bool OtaWriter::begin() {
  abort();
  written_ = 0;
  error_ = "";
  if (!ota::keyInstalled()) return fail("this build has no update key");
  slot_ = esp_ota_get_next_update_partition(nullptr);
  if (!slot_) return fail("no spare firmware slot");
  // Sequential writes erase as they go, so the modem's UART isn't starved.
  if (esp_ota_begin(slot_, OTA_WITH_SEQUENTIAL_WRITES, &handle_) != ESP_OK) {
    return fail("could not open the spare slot");
  }
  mbedtls_sha256_init(&sha_);
  mbedtls_sha256_starts(&sha_, 0);
  open_ = true;
  return true;
}

bool OtaWriter::write(const uint8_t* data, size_t len) {
  if (!open_) return false;
  if (written_ + len > slot_->size) return fail("the update is too big");
  mbedtls_sha256_update(&sha_, data, len);
  if (esp_ota_write(handle_, data, len) != ESP_OK) return fail("flash write failed");
  written_ += len;
  return true;
}

bool OtaWriter::finish(const std::string& der) {
  if (!open_) return false;
  uint8_t hash[32];
  mbedtls_sha256_finish(&sha_, hash);
  if (!ota::signatureValid(hash, der)) return fail("the signature is not genuine");
  mbedtls_sha256_free(&sha_);
  open_ = false;
  if (esp_ota_end(handle_) != ESP_OK) {
    error_ = "the update is damaged";
    return false;
  }
  if (esp_ota_set_boot_partition(slot_) != ESP_OK) {
    error_ = "could not select the update";
    return false;
  }
  return true;
}

void OtaWriter::abort() {
  if (!open_) return;
  esp_ota_abort(handle_);
  mbedtls_sha256_free(&sha_);
  open_ = false;
}

namespace ota {

bool keyInstalled() { return std::strlen(UPDATE_PUBLIC_KEY) > 0; }

bool signatureValid(const uint8_t hash[32], const std::string& der) {
  if (!keyInstalled() || der.empty()) return false;
  mbedtls_pk_context key;
  mbedtls_pk_init(&key);
  const char* pem = UPDATE_PUBLIC_KEY;
  bool ok = mbedtls_pk_parse_public_key(&key, reinterpret_cast<const uint8_t*>(pem),
                                        std::strlen(pem) + 1) == 0 &&
            mbedtls_pk_can_do(&key, MBEDTLS_PK_ECDSA) &&
            mbedtls_pk_verify(&key, MBEDTLS_MD_SHA256, hash, 32,
                              reinterpret_cast<const uint8_t*>(der.data()),
                              der.size()) == 0;
  mbedtls_pk_free(&key);
  return ok;
}

bool fromHex(const std::string& hex, uint8_t* out, size_t size) {
  if (hex.size() != size * 2) return false;
  for (size_t i = 0; i < size; ++i) {
    unsigned v;
    if (sscanf(hex.c_str() + i * 2, "%2x", &v) != 1) return false;
    out[i] = static_cast<uint8_t>(v);
  }
  return true;
}

std::string fromBase64(const std::string& text) {
  uint8_t out[128];
  size_t n = 0;
  if (mbedtls_base64_decode(out, sizeof out, &n,
                            reinterpret_cast<const uint8_t*>(text.data()),
                            text.size()) != 0) {
    return std::string();
  }
  return std::string(reinterpret_cast<const char*>(out), n);
}

bool onTrial() {
  esp_ota_img_states_t state;
  return esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) ==
             ESP_OK &&
         state == ESP_OTA_IMG_PENDING_VERIFY;
}

void accept() { esp_ota_mark_app_valid_cancel_rollback(); }

void rollBack() {
  esp_ota_mark_app_invalid_rollback_and_reboot();
  ESP.restart();  // only reached when there is no older version
  for (;;) {
  }
}

}  // namespace ota
