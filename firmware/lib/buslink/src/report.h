// The messages agreed with the server (server/ in this repository).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "gnss.h"

namespace buslink {

struct Reading {
  int64_t time = 0;
  double lat = 0, lon = 0;
  float speedKmh = 0, heading = 0;
  int satellites = 0;
  int csq = 99;
  int ignition = -1;   // 1, 0, or -1 when not wired
  int onBattery = -1;  // likewise
};

// {"v":1,"r":[{"t":..,"la":..,"lo":..,"sp":..,"hd":..,"sat":..,"sig":..}]}
std::string reportJson(const std::vector<Reading>& readings);

struct Update {
  std::string version, url, sha256, signature;  // hex; base64
  size_t size = 0;
};

struct Settings {
  int revision = 0;
  int moveSeconds = 10, parkSeconds = 60, batch = 2;
  bool hasUpdate = false;
  Update update;
};

// Leaves `out` untouched and returns false when the message is malformed.
// Numbers out of range are limited rather than trusted.
bool parseSettings(const std::string& json, Settings* out);

struct Registration {
  Settings settings;
  bool hasSettings = false;
  std::string host, username, password;
  int port = 8883;
};
bool parseRegistration(const std::string& json, Registration* out);

bool validDeviceId(const std::string& id);  // A-Z 0-9 -, 3 to 20 characters
bool validSetupCode(const std::string& code);

}  // namespace buslink
