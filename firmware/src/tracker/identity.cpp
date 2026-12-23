#include "identity.h"

#include <Arduino.h>

void Identity::load() {
  store_.begin("unit", false);
  auto text = [this](const char* name) {
    return std::string(store_.getString(name, "").c_str());
  };
  apPassword = text("ap");
  key = text("key");
  deviceId = text("id");
  server = text("server");
  apn = text("apn");
  host = text("host");
  port = store_.getInt("port", 8883);
  username = text("user");
  password = text("pass");
  failedVersion = text("failed");
  tryingVersion = text("trying");
  settingsJson = text("config");
  if (!settingsJson.empty()) buslink::parseSettings(settingsJson, &settings);
}

void Identity::createSecrets() {
  if (key.empty()) {
    uint8_t raw[32];
    esp_fill_random(raw, sizeof raw);
    char hex[65];
    for (int i = 0; i < 32; ++i) snprintf(hex + i * 2, 3, "%02x", raw[i]);
    key = hex;
    store_.putString("key", key.c_str());
  }
  if (apPassword.empty()) {
    // No letters or digits that look alike on a printed label.
    static const char alphabet[] = "abcdefghjkmnpqrstuvwxyz23456789";
    for (int i = 0; i < 10; ++i) {
      apPassword += alphabet[esp_random() % (sizeof alphabet - 1)];
    }
    store_.putString("ap", apPassword.c_str());
  }
}

void Identity::saveRegistration() {
  store_.putString("server", server.c_str());
  store_.putString("apn", apn.c_str());
  store_.putInt("port", port);
  store_.putString("user", username.c_str());
  store_.putString("pass", password.c_str());
  store_.putString("id", deviceId.c_str());
  // Last: the unit counts as registered only when the host is stored.
  store_.putString("host", host.c_str());
}

void Identity::saveSettings(const std::string& json) {
  if (json == settingsJson) return;
  settingsJson = json;
  store_.putString("config", json.c_str());
}

void Identity::saveVersions() {
  store_.putString("failed", failedVersion.c_str());
  store_.putString("trying", tryingVersion.c_str());
}
