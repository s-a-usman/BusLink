// BusLink tracker: reports where a vehicle is, reliably. Routes, stops and
// arrival times belong to the server, so every vehicle runs this same build.
#include <Arduino.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <esp_task_wdt.h>

#include "a7672.h"
#include "board.h"
#include "esp_port.h"
#include "identity.h"
#include "motion.h"
#include "ota.h"
#include "portal.h"
#include "record_store.h"
#include "report.h"
#include "roots.h"
#include "server.h"

using namespace buslink;

namespace {

constexpr uint32_t kSecond = 1000, kMinute = 60 * kSecond;
constexpr uint32_t kWatchdogMs = 90 * kSecond;
constexpr uint32_t kTrialMs = 10 * kMinute;
constexpr uint32_t kPortalIdleMs = 10 * kMinute;
constexpr uint32_t kUpdateRetryMs = 30 * kMinute;
constexpr size_t kSavedPerMessage = 40;
constexpr size_t kUpdateChunk = 64 * 1024;
const char kLocalUpdate[] = "@local";

EspPort port(Serial2);
AtModem at(port);
A7672 modem(at);
Identity unit;
Portal portal;
RecordStore saved("/littlefs/q");
Sampler sampler;
Recovery recovery;
FixFilter fixFilter;

bool modemReady = false;
bool gnssReady = false;
bool mqttUp = false;
bool isRegistered = false;
bool storageReady = false;
bool closePortalWhenReady = false;
std::string settingsMessage;  // arrived, not yet applied
std::vector<Reading> pending;  // waiting to fill a live message
Signal lastSignal;
uint32_t lastFixAt = 0;

void logLine(const char* format, ...) {
  char text[200];
  va_list args;
  va_start(args, format);
  vsnprintf(text, sizeof text, format, args);
  va_end(args);
  Serial.printf("[%7lu] %s\n", millis() / 1000, text);
}

bool every(uint32_t interval, uint32_t* last) {
  if (*last != 0 && millis() - *last < interval) return false;
  *last = millis() | 1;  // never 0, which means "not yet"
  return true;
}

void pauseFor(uint32_t ms) {
  const uint32_t start = millis();
  while (millis() - start < ms) port.idle();
}

int readPin(int pin) { return pin < 0 ? -1 : digitalRead(pin); }

std::string topic(const char* leaf) {
  return "buslink/v1/" + unit.deviceId + "/" + leaf;
}

// ---------------------------------------------------------------- readings

void saveReadings(const std::vector<Reading>& readings) {
  if (!storageReady) return;
  for (const Reading& r : readings) {
    if (!saved.append(r)) logLine("Could not save a reading");
  }
}

void savePending() {
  saveReadings(pending);
  pending.clear();
}

[[noreturn]] void restart(const char* why) {
  logLine("Restarting: %s", why);
  savePending();
  Serial.flush();
  ESP.restart();
  for (;;) {
  }
}

bool publish(const std::vector<Reading>& readings) {
  const int code = modem.mqttPublish(topic("report"), reportJson(readings));
  if (code == 0) return true;
  logLine("Report not sent: %s (%d)", mqttErrorText(code), code);
  mqttUp = false;
  recovery.failed(millis());
  return false;
}

void sendPending() {
  if (pending.empty()) return;
  if (!mqttUp || !publish(pending)) {
    savePending();
    return;
  }
  pending.clear();
}

void sendSaved() {
  if (!mqttUp || saved.empty()) return;
  const std::vector<Reading> batch = saved.peek(kSavedPerMessage);
  if (batch.empty() || publish(batch)) saved.acknowledge();
}

void readGps() {
  Fix fix;
  if (!modem.gnssRead(&fix) || !fixFilter.accept(fix)) return;
  lastFixAt = millis() | 1;
  if (!unit.registered()) return;
  const int ignition = readPin(PIN_IGNITION);
  const bool wasMoving = sampler.moving();
  if (!sampler.due(fix, ignition, unit.settings)) return;
  Reading r;
  r.time = fix.time;
  r.lat = fix.lat;
  r.lon = fix.lon;
  r.speedKmh = fix.speedKmh;
  r.heading = fix.heading;
  r.satellites = fix.satellites;
  r.csq = lastSignal.csq;
  r.ignition = ignition;
  r.onBattery = readPin(PIN_ON_BATTERY);
  pending.push_back(r);
  const bool changed = wasMoving != sampler.moving();
  const size_t full = sampler.moving() && !changed ? unit.settings.batch : 1;
  if (pending.size() >= full) sendPending();
}

// ------------------------------------------------------------------- modem

bool startModem() {
  if (!modem.ready(3000)) {
    if (port.hasPowerKey()) {
      logLine("Pressing the modem's power key");
      port.pressPowerKey(1000);
    }
    if (!modem.ready(25000)) return false;
  }
  std::string state;
  for (int i = 0; i < 10 && state != "READY"; ++i) {
    if (!at.query("+CPIN?", "+CPIN:", &state)) at.waitLine("+CPIN: READY", 1000);
  }
  if (state != "READY") logLine("SIM not ready");
  modem.setRadioMode(RadioMode::Auto);
  if (!modem.setApn(unit.apn.empty() ? std::string(apnForImsi(modem.imsi())) : unit.apn)) {
    logLine("The modem refused the APN");
  }
  at.sawRestart = false;
  gnssReady = modem.gnssOn(15000);
  logLine("Modem ready, GPS %s", gnssReady ? "on" : "NOT available");
  return true;
}

void resetModem() {
  logLine("Resetting the modem");
  mqttUp = modemReady = gnssReady = false;
  if (at.command("+CRESET") != At::Ok) {
    if (port.hasReset()) {
      port.pressReset(2500);
    } else if (port.hasPowerKey()) {
      port.pressPowerKey(3000);  // off; startModem() switches it on again
    }
  }
  at.waitLine("PB DONE", 15000);
  at.sawRestart = false;  // this one was asked for
  recovery.modemWasReset(millis());
}

bool connectMqtt() {
  MqttSettings s;
  s.host = unit.host;
  s.port = unit.port;
  s.clientId = unit.deviceId;
  s.username = unit.username;
  s.password = unit.password;
  s.willTopic = topic("status");
  s.willMessage = "{\"v\":1,\"on\":0}";
  int code = -1;
  // Remembers which root worked, so later connections go straight to it.
  static size_t first = 0;
  constexpr size_t kRoots = sizeof BROKER_ROOTS / sizeof BROKER_ROOTS[0];
  for (size_t i = 0; i < kRoots; ++i) {
    const size_t which = (first + i) % kRoots;
    const RootCertificate& root = BROKER_ROOTS[which];
    if (!modem.installCertificate(root.name, root.pem)) continue;
    s.caName = root.name;
    code = modem.mqttConnect(s);
    if (code == 0) first = which;
    if (code != 32) break;  // only a failed handshake is worth another root
  }
  if (code == 0) code = modem.mqttSubscribe(topic("config"));
  if (code == 0) {
    code = modem.mqttPublish(topic("status"),
                             "{\"v\":1,\"on\":1,\"fw\":\"" FW_VERSION "\"}", true);
  }
  if (code != 0) {
    logLine("Server connection failed: %s (%d)", mqttErrorText(code), code);
    recovery.failed(millis());
    return false;
  }
  logLine("Connected, %u readings waiting", (unsigned)saved.count());
  recovery.connected();
  mqttUp = true;
  return true;
}

// Tries each root until the server's certificate is accepted.
bool https(const std::string& url, const std::string& header,
           const std::string* json, HttpResult* result) {
  static size_t first = 0;
  constexpr size_t kRoots = sizeof WEB_ROOTS / sizeof WEB_ROOTS[0];
  for (size_t i = 0; i < kRoots; ++i) {
    const size_t which = (first + i) % kRoots;
    const RootCertificate& root = WEB_ROOTS[which];
    if (!modem.installCertificate(root.name, root.pem)) continue;
    const bool sent = modem.httpRequest(url, root.name, header, json, result);
    // 700 and above are the modem's own errors, not the server's answer.
    if (sent && result->status >= 100 && result->status < 700) {
      first = which;
      return true;
    }
    logLine("HTTPS failed with %s (%d)", root.name, result->status);
  }
  modem.httpEnd();
  return false;
}

// ------------------------------------------------------------------- setup

std::string labelName() {
  char name[16];
  const uint64_t mac = ESP.getEfuseMac();
  snprintf(name, sizeof name, "BusLink-%02X%02X", (unsigned)(mac >> 32 & 0xff),
           (unsigned)(mac >> 40 & 0xff));
  return name;
}

void openPortal() {
  WiFi.mode(WIFI_AP);  // the radio must run before the secrets are made
  unit.createSecrets();
  portal.deviceId = unit.deviceId;
  portal.server = unit.server;
  portal.apn = unit.apn;
  portal.progress = SetupProgress();
  portal.progress.message = unit.registered() ? "This unit is already set up."
                                              : "Enter the details from the manager page.";
  portal.open(labelName(), unit.apPassword);
  Serial.printf("\n--- Setup label ---\nWiFi: %s\nPassword: %s\nPage: http://192.168.4.1\n\n",
                labelName().c_str(), unit.apPassword.c_str());
}

std::string registerUnit(const SetupRequest& request) {
  unit.apn = request.apn;
  portal.progress.message = "Starting the modem...";
  if (!modemReady) modemReady = startModem();
  if (!modemReady) return "The modem doesn't answer. Check its power and wiring.";
  if (!request.apn.empty() && !modem.setApn(request.apn)) return "The modem refused the APN.";

  portal.progress.message = "Looking for mobile signal...";
  const uint32_t start = millis();
  while (!modem.registered()) {
    if (millis() - start > 2 * kMinute) return "No mobile signal. Check the SIM and antenna.";
    pauseFor(2000);
  }
  portal.progress.signal = true;

  portal.progress.message = "Registering with the server...";
  const std::string body = "{\"device_id\":\"" + request.deviceId + "\",\"code\":\"" +
                           request.code + "\",\"key\":\"" + unit.key +
                           "\",\"fw\":\"" FW_VERSION "\"}";
  mqttUp = false;
  modem.mqttStop();
  HttpResult result;
  if (!https(request.server + "/api/device/register", "", &body, &result)) {
    return "The server can't be reached. Check its address.";
  }
  std::string reply;
  size_t got = 0;
  if (result.length > 0 && result.length < 4096) {
    modem.httpBody(0, result.length,
                   [&reply](const uint8_t* d, size_t n) {
                     reply.append(reinterpret_cast<const char*>(d), n);
                     return true;
                   },
                   &got);
  }
  modem.httpEnd();
  if (result.status == 403) return "The setup code is wrong or has expired.";
  if (result.status != 200) {
    return "The server refused the setup (error " + std::to_string(result.status) + ").";
  }
  Registration r;
  if (!parseRegistration(reply, &r)) return "The server's answer was not understood.";
  unit.deviceId = request.deviceId;
  unit.server = request.server;
  unit.host = r.host;
  unit.port = r.port;
  unit.username = r.username;
  unit.password = r.password;
  if (r.hasSettings) unit.settings = r.settings;
  unit.saveRegistration();
  return "";
}

void runPortal() {
  if (!portal.isOpen()) return;
  portal.progress.signal = isRegistered;
  portal.progress.gps = lastFixAt != 0 && millis() - lastFixAt < kMinute;
  portal.progress.server = mqttUp;

  SetupRequest request;
  if (portal.takeRequest(&request)) {
    portal.progress.working = true;
    const std::string problem = registerUnit(request);
    portal.progress.working = false;
    portal.progress.message =
        problem.empty() ? "Registered. Waiting for the checks below." : problem;
    closePortalWhenReady = problem.empty();
    logLine("Setup: %s", problem.empty() ? "registered" : problem.c_str());
  }

  static uint32_t readySince = 0;
  const bool allReady = closePortalWhenReady && portal.progress.gps && mqttUp;
  if (!allReady) {
    readySince = 0;
  } else if (readySince == 0) {
    readySince = millis() | 1;
    portal.progress.message = "All checks passed. This WiFi closes in 30 seconds.";
  }
  const bool idle = unit.registered() && millis() - portal.lastUse() > kPortalIdleMs;
  if ((readySince != 0 && millis() - readySince > 30 * kSecond) || idle) {
    logLine("Closing the setup WiFi");
    portal.close();
    closePortalWhenReady = false;
    readySince = 0;
  }
  if (portal.restartNeeded()) {
    unit.tryingVersion = kLocalUpdate;
    unit.saveVersions();
    pauseFor(2000);  // let the reply reach the phone
    restart("update installed from the setup page");
  }
}

void checkButton() {
  static uint32_t pressedAt = 0;
  if (PIN_SETUP_BUTTON < 0 || digitalRead(PIN_SETUP_BUTTON) == HIGH) {
    pressedAt = 0;
    return;
  }
  if (pressedAt == 0) pressedAt = millis() | 1;
  if (millis() - pressedAt > 3000 && !portal.isOpen()) openPortal();
}

// ----------------------------------------------------------------- updates

void applySettings() {
  if (settingsMessage.empty()) return;
  std::string json;
  json.swap(settingsMessage);
  if (!parseSettings(json, &unit.settings)) {
    logLine("Settings message not understood");
    return;
  }
  unit.saveSettings(json);
  logLine("Settings %d: %d s moving, %d s parked", unit.settings.revision,
          unit.settings.moveSeconds, unit.settings.parkSeconds);
}

// Downloads in pieces, so a dropped connection costs one piece and not all.
bool download(const Update& u, OtaWriter* writer) {
  while (writer->written() < u.size) {
    const size_t from = writer->written();
    const size_t size = std::min(kUpdateChunk, u.size - from);
    const std::string range =
        "Range: bytes=" + std::to_string(from) + "-" + std::to_string(from + size - 1);
    HttpResult result;
    bool ok = false;
    for (int attempt = 0; attempt < 3 && !ok; ++attempt) {
      ok = https(u.url, range, nullptr, &result) && result.status == 206 &&
           result.length == size;
    }
    if (!ok) {
      logLine("Update piece failed, HTTP %d", result.status);
      return false;
    }
    // The modem keeps the piece, so a block damaged on the serial link is read
    // again. Only complete blocks reach the flash.
    std::string block;
    for (size_t at = 0, failures = 0; at < size;) {
      const size_t want = std::min<size_t>(2048, size - at);
      size_t got = 0;
      block.clear();
      const bool whole =
          modem.httpBody(at, want,
                         [&block](const uint8_t* d, size_t n) {
                           block.append(reinterpret_cast<const char*>(d), n);
                           return true;
                         },
                         &got) &&
          got == want;
      if (!whole) {
        if (++failures > 5) {
          logLine("Update download failed: serial link");
          return false;
        }
        pauseFor(200);
        continue;
      }
      if (!writer->write(reinterpret_cast<const uint8_t*>(block.data()), want)) {
        return false;
      }
      at += want;
    }
    modem.httpEnd();
    logLine("Update %u of %u bytes", (unsigned)writer->written(), (unsigned)u.size);
  }
  return writer->written() == u.size;
}

void checkForUpdate() {
  static uint32_t lastTry = 0;
  const Settings& s = unit.settings;
  if (!s.hasUpdate || s.update.version == FW_VERSION ||
      s.update.version == unit.failedVersion || sampler.moving() || !mqttUp ||
      !saved.empty() || ota::onTrial() || !ota::keyInstalled() ||
      !every(kUpdateRetryMs, &lastTry)) {
    return;
  }
  // Settings can change while messages arrive during the download.
  const Update u = s.update;
  uint8_t hash[32];
  const std::string signature = ota::fromBase64(u.signature);
  // Checked before spending data. The written bytes are checked again after.
  if (!ota::fromHex(u.sha256, hash, sizeof hash) || !ota::signatureValid(hash, signature)) {
    logLine("Update %s refused: signature not genuine", u.version.c_str());
    unit.failedVersion = u.version;
    unit.saveVersions();
    return;
  }
  logLine("Downloading update %s", u.version.c_str());
  sendPending();
  OtaWriter writer;
  if (!writer.begin() || !download(u, &writer) || !writer.finish(signature)) {
    modem.httpEnd();
    logLine("Update not installed. %s", writer.error());
    return;
  }
  unit.tryingVersion = u.version;
  unit.saveVersions();
  modem.mqttStop();
  restart("update installed");
}

// A new version must prove itself, or the old one comes back.
void checkTrial() {
  if (!ota::onTrial()) return;
  // An update from the setup page may be for a place with no signal, so there
  // the modem answering for a minute is enough.
  const bool local = unit.tryingVersion == kLocalUpdate;
  if (mqttUp || (local && modemReady && millis() > kMinute)) {
    logLine("Version %s accepted", FW_VERSION);
    ota::accept();
    unit.tryingVersion.clear();
    unit.saveVersions();
  } else if (millis() > kTrialMs) {
    logLine("Version %s can't reach the server, going back", FW_VERSION);
    savePending();
    ota::rollBack();
  }
}

void noteEarlierUpdate() {
  if (unit.tryingVersion.empty() || ota::onTrial()) return;
  if (unit.tryingVersion != FW_VERSION && unit.tryingVersion != kLocalUpdate) {
    unit.failedVersion = unit.tryingVersion;
    logLine("Update %s failed and was undone", unit.failedVersion.c_str());
  }
  unit.tryingVersion.clear();
  unit.saveVersions();
}

void connection() {
  static uint32_t lastLook = 0;
  if (every(mqttUp ? 30 * kSecond : 5 * kSecond, &lastLook)) {
    isRegistered = modem.registered();
    lastSignal = modem.signal();
  }
  if (mqttUp && at.sawMqttLost) {
    logLine("The connection dropped");
    mqttUp = false;
  }
  if (mqttUp || !unit.registered()) return;
  switch (recovery.next(millis(), isRegistered)) {
    case Recover::Wait: break;
    case Recover::Reconnect: connectMqtt(); break;
    case Recover::ResetModem: resetModem(); break;
    case Recover::Restart: restart("the connection can't be recovered");
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(200);
  logLine("BusLink tracker %s", FW_VERSION);

  const esp_task_wdt_config_t watchdog = {kWatchdogMs, 0, true};
  if (esp_task_wdt_reconfigure(&watchdog) != ESP_OK) esp_task_wdt_init(&watchdog);
  esp_task_wdt_add(nullptr);

  if (PIN_SETUP_BUTTON >= 0) pinMode(PIN_SETUP_BUTTON, INPUT_PULLUP);
  if (PIN_IGNITION >= 0) pinMode(PIN_IGNITION, INPUT);
  if (PIN_ON_BATTERY >= 0) pinMode(PIN_ON_BATTERY, INPUT);
  if (PIN_LED >= 0) pinMode(PIN_LED, OUTPUT);

  unit.load();
  noteEarlierUpdate();
  // Formats the storage on first use.
  storageReady = LittleFS.begin(true, "/littlefs", 5, "littlefs") && saved.begin();
  if (!storageReady) logLine("Storage failed: reports can't be saved");

  port.begin({PIN_MODEM_RX, PIN_MODEM_TX, PIN_MODEM_PWRKEY, MODEM_PWRKEY_ACTIVE,
              PIN_MODEM_RESET, MODEM_RESET_ACTIVE},
             MODEM_BAUD);
  // Runs whenever the modem code waits, so the setup page stays responsive.
  port.onIdle = [] {
    esp_task_wdt_reset();
    portal.poll();
  };
  at.onMessage = [](const std::string& where, const std::string& what) {
    if (where == topic("config")) settingsMessage = what;
  };

  if (!unit.registered()) openPortal();
}

void loop() {
  static uint32_t lastGps = 0, lastStart = 0;
  port.idle();
  at.poll();
  checkButton();
  runPortal();
  checkTrial();

  if (at.sawRestart) {
    logLine("The modem restarted by itself");
    at.sawRestart = false;
    modemReady = gnssReady = mqttUp = false;
  }
  if (!modemReady) {
    if (every(30 * kSecond, &lastStart)) {
      modemReady = startModem();
      if (!modemReady) {
        logLine("The modem doesn't answer");
        static int silent = 0;
        // A unit still being set up must not restart under the installer.
        if (++silent >= 10 && !portal.isOpen()) restart("the modem stays silent");
      }
    }
    return;
  }

  if (every(kSecond, &lastGps)) {
    if (gnssReady) readGps();
    else gnssReady = modem.gnssOn(1000);
  }
  connection();
  applySettings();
  sendSaved();
  checkForUpdate();
  if (PIN_LED >= 0) digitalWrite(PIN_LED, mqttUp);
}
