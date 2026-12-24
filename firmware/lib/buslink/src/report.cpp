#include "report.h"

#include <ArduinoJson.h>

#include <cstdio>

#include "a7672.h"

namespace buslink {

namespace {
int limit(int v, int low, int high) { return v < low ? low : v > high ? high : v; }

bool hexString(const std::string& s, size_t length) {
  return s.size() == length &&
         s.find_first_not_of("0123456789abcdef") == std::string::npos;
}

std::string text(JsonVariantConst v) {
  const char* s = v.as<const char*>();
  return s ? s : "";
}

bool readSettings(JsonVariantConst doc, Settings* out) {
  if (!doc.is<JsonObjectConst>() || doc["v"].as<int>() > 1) return false;
  Settings s;
  s.revision = doc["rev"] | 0;
  s.moveSeconds = limit(doc["move_s"] | s.moveSeconds, 5, 300);
  s.parkSeconds = limit(doc["park_s"] | s.parkSeconds, 10, 3600);
  s.batch = limit(doc["batch"] | s.batch, 1, 10);
  JsonVariantConst fw = doc["fw"];
  if (fw.is<JsonObjectConst>()) {
    Update u;
    u.version = text(fw["ver"]);
    u.url = text(fw["url"]);
    u.sha256 = text(fw["sha256"]);
    u.signature = text(fw["sig"]);
    u.size = fw["size"] | 0u;
    // A faulty update must not stop the other settings from working.
    s.hasUpdate = !u.version.empty() && u.version.size() <= 15 &&
                  u.url.compare(0, 8, "https://") == 0 && safeForAt(u.url) &&
                  hexString(u.sha256, 64) && !u.signature.empty() && u.size > 0;
    if (s.hasUpdate) s.update = u;
  }
  *out = s;
  return true;
}
}  // namespace

std::string reportJson(const std::vector<Reading>& readings) {
  std::string out = "{\"v\":1,\"r\":[";
  char buf[160];
  for (size_t i = 0; i < readings.size(); ++i) {
    const Reading& r = readings[i];
    snprintf(buf, sizeof buf,
             "%s{\"t\":%lld,\"la\":%.5f,\"lo\":%.5f,\"sp\":%.1f,\"hd\":%d,"
             "\"sat\":%d,\"sig\":%d",
             i ? "," : "", static_cast<long long>(r.time), r.lat, r.lon,
             static_cast<double>(r.speedKmh),
             static_cast<int>(r.heading + 0.5f) % 360, r.satellites, r.csq);
    out += buf;
    if (r.ignition >= 0) out += r.ignition ? ",\"ig\":1" : ",\"ig\":0";
    if (r.onBattery >= 0) out += r.onBattery ? ",\"bat\":1" : ",\"bat\":0";
    out += "}";
  }
  return out + "]}";
}

bool parseSettings(const std::string& json, Settings* out) {
  JsonDocument doc;
  if (deserializeJson(doc, json)) return false;
  return readSettings(doc.as<JsonVariantConst>(), out);
}

bool parseRegistration(const std::string& json, Registration* out) {
  JsonDocument doc;
  if (deserializeJson(doc, json)) return false;
  JsonVariantConst mqtt = doc["mqtt"];
  Registration r;
  r.host = text(mqtt["host"]);
  r.port = mqtt["port"] | 8883;
  r.username = text(mqtt["username"]);
  r.password = text(mqtt["password"]);
  if (r.host.empty() || r.username.empty() || r.password.empty() ||
      r.port < 1 || r.port > 65535 || !safeForAt(r.host) ||
      !safeForAt(r.username) || !safeForAt(r.password)) {
    return false;
  }
  r.hasSettings = readSettings(doc["config"], &r.settings);
  *out = r;
  return true;
}

bool validDeviceId(const std::string& id) {
  return id.size() >= 3 && id.size() <= 20 &&
         id.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-") ==
             std::string::npos;
}

bool validSetupCode(const std::string& code) {
  if (code.size() < 4 || code.size() > 32) return false;
  for (char c : code) {
    const bool ok = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
                    (c >= 'a' && c <= 'z') || c == '-';
    if (!ok) return false;
  }
  return true;
}

}  // namespace buslink
