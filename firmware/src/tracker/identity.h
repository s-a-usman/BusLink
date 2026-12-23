// What a unit remembers about itself, kept in the ESP32's own storage.
#pragma once
#include <Preferences.h>

#include <string>

#include "report.h"

struct Identity {
  std::string apPassword;  // printed on the label
  std::string key;         // 64 hex characters, made on the unit
  std::string deviceId, server, apn;
  std::string host, username, password;
  int port = 8883;
  buslink::Settings settings;
  std::string settingsJson;   // last settings message, used again after a restart
  std::string failedVersion;  // an update that was tried and rolled back
  std::string tryingVersion;

  bool registered() const { return !deviceId.empty() && !host.empty(); }
  void load();
  // Makes the key and setup password. Call with WiFi on: the ESP32's random
  // numbers are only unpredictable while its radio runs.
  void createSecrets();
  void saveRegistration();
  void saveSettings(const std::string& json);
  void saveVersions();

 private:
  Preferences store_;
};
