// BusLink bench test for one ESP32 and A7672E-FASE set.
//
// Checks GPS, 4G, 2G and an encrypted MQTT round trip, then prints a summary.
// Nothing is compiled in: pins, APN and broker are typed in the serial monitor
// and kept in the ESP32's flash. By default it uses EMQX's public test broker
// and sends only a random number, never a location or an identity.
#include <Arduino.h>
#include <Preferences.h>

#include "a7672.h"
#include "board.h"
#include "esp_port.h"
#include "roots.h"
#include "server.h"

using namespace buslink;

namespace {

constexpr uint32_t kGpsTimeoutMs = 5 * 60 * 1000;
constexpr uint32_t kNetworkTimeoutMs = 3 * 60 * 1000;
constexpr int kGpsSamples = 30;
constexpr int kRoundTrips = 5;

EspPort port(Serial2);
AtModem at(port);
A7672 modem(at);
Preferences saved;

struct Config {
  ModemPins pins;
  uint32_t baud = MODEM_BAUD;
  String apn;  // empty = choose from the SIM
  String host = "broker.emqx.io";
  int brokerPort = 8883;
  String user, password;
} config;

enum class Outcome { NotRun, Pass, Fail };
struct Result {
  const char* name;
  Outcome outcome = Outcome::NotRun;
  String note = String();
};
enum { kModem, kSim, kGps, kLte, kLteMqtt, kWeb, kGsm, kGsmMqtt, kStable, kCount };
Result results[kCount] = {{"Modem"},   {"SIM card"},        {"GPS"},
                          {"4G"},      {"4G secure MQTT"},
                          {"BusLink server"},  {"2G"},
                          {"2G secure MQTT"}, {"Steady power"}};
bool stopRequested = false;
bool traceOn = false;

void set(int which, bool pass, const String& note) {
  results[which].outcome = pass ? Outcome::Pass : Outcome::Fail;
  results[which].note = note;
  Serial.printf("  %s: %s. %s\n", results[which].name, pass ? "PASS" : "FAIL",
                note.c_str());
}

// ---------------------------------------------------------------- settings

void loadConfig() {
  saved.begin("bench", false);
  config.pins.rx = saved.getInt("rx", PIN_MODEM_RX);
  config.pins.tx = saved.getInt("tx", PIN_MODEM_TX);
  config.pins.powerKey = saved.getInt("key", PIN_MODEM_PWRKEY);
  config.pins.powerKeyActive = saved.getInt("keylvl", MODEM_PWRKEY_ACTIVE);
  config.pins.reset = PIN_MODEM_RESET;
  config.pins.resetActive = MODEM_RESET_ACTIVE;
  config.apn = saved.getString("apn", "");
  config.host = saved.getString("host", config.host);
  config.brokerPort = saved.getInt("port", config.brokerPort);
  config.user = saved.getString("user", "");
  config.password = saved.getString("pass", "");
}

bool pinsSet() { return config.pins.rx >= 0 && config.pins.tx >= 0; }

bool usablePin(int pin, bool output) {
  if (pin < 0 || pin > 39) return false;
  if (pin == 1 || pin == 3) return false;               // USB serial
  if (pin >= 6 && pin <= 11) return false;              // ESP32's own flash
  if (pin == 20 || pin == 24 || (pin >= 28 && pin <= 31)) return false;
  return !(output && pin >= 34);                        // input-only pins
}

void showConfig() {
  Serial.println("\nSettings");
  if (pinsSet()) {
    Serial.printf("  ESP32 pin %d receives (goes to modem TX)\n", config.pins.rx);
    Serial.printf("  ESP32 pin %d sends    (goes to modem RX)\n", config.pins.tx);
  } else {
    Serial.println("  Modem pins are NOT SET. Use: pins <receive> <send>");
  }
  if (config.pins.powerKey >= 0) {
    Serial.printf("  Power key on pin %d, pressed = %s\n", config.pins.powerKey,
                  config.pins.powerKeyActive ? "high" : "low");
  } else {
    Serial.println("  Power key not connected");
  }
  Serial.printf("  APN: %s\n", config.apn.length() ? config.apn.c_str()
                                                   : "chosen from the SIM");
  Serial.printf("  Broker: %s:%d, %s\n", config.host.c_str(), config.brokerPort,
                config.user.length() ? "with login" : "no login");
}

void showHelp() {
  Serial.println(
      "\nCommands (type one, then Enter)\n"
      "  pins 16 17         receive and send pins, as an example\n"
      "  key 4 high         power key pin, and the level that presses it\n"
      "  key none           no power key wire\n"
      "  run                every test, about 5 to 15 minutes\n"
      "  net                modem, SIM, 4G and 2G only (after a SIM change)\n"
      "  gps                modem and GPS only\n"
      "  summary            show the results again\n"
      "  apn <name>         set the APN; 'apn auto' chooses from the SIM\n"
      "  broker <host> <port> [user] [password]\n"
      "  broker default     go back to the public test broker\n"
      "  at+csq             any AT command is passed to the modem\n"
      "  trace on|off       show all modem traffic\n"
      "  settings, help");
}

// ------------------------------------------------------------------- tests

// Shows progress while waiting and lets the user stop with 'x'.
bool pauseFor(uint32_t ms) {
  const uint32_t start = millis();
  while (millis() - start < ms) {
    at.poll();
    if (Serial.available() && (Serial.peek() == 'x' || Serial.peek() == 'X')) {
      stopRequested = true;
      while (Serial.available()) Serial.read();
    }
    if (stopRequested) return false;
    delay(5);
  }
  return true;
}

bool findBaud() {
  // Settings the modem may have been left on, most likely first.
  for (uint32_t baud : {config.baud, (uint32_t)115200, (uint32_t)9600,
                        (uint32_t)57600, (uint32_t)38400, (uint32_t)19200,
                        (uint32_t)230400, (uint32_t)460800}) {
    port.setBaud(baud);
    delay(20);
    if (modem.ready(1000)) {
      config.baud = baud;
      return true;
    }
  }
  return false;
}

bool testModem() {
  Serial.println("\n[1] Modem");
  if (!pinsSet()) {
    set(kModem, false, "Pins are not set. Type: pins <receive> <send>");
    return false;
  }
  port.begin(config.pins, config.baud);
  delay(100);
  bool found = findBaud();
  if (!found && port.hasPowerKey()) {
    Serial.println("  No answer. Pressing the power key, then waiting 20 s...");
    port.pressPowerKey(1000);
    port.setBaud(config.baud);
    found = modem.ready(20000) || findBaud();
    if (found) pauseFor(3000);  // let the start-up messages pass
  }
  if (!found) {
    set(kModem, false,
        "No answer. Check power, shared GND, UTX to pin " + String(config.pins.rx) + " and URX to pin " + config.pins.tx + ". Then try: key 4 high");
    return false;
  }

  String model = "unknown model";
  bool fase = false, a7672 = false;
  for (const char* ask : {"+CGMM", "+SIMCOMATI", "I"}) {
    at.command(ask, 3000);
    for (const std::string& line : at.lines()) {
      if (line.find("A7672") == std::string::npos) continue;
      a7672 = true;
      if (!fase) model = line.c_str();
      if (line.find("FASE") != std::string::npos) fase = true;
    }
  }
  std::string firmware, volts;
  at.query("+CGMR", "+CGMR:", &firmware);
  at.query("+CBC", "+CBC:", &volts);
  Serial.printf("  Baud %lu. %s. Firmware %s. Supply %s\n",
                (unsigned long)config.baud, model.c_str(), firmware.c_str(),
                volts.c_str());
  String note = model + ", supply " + volts.c_str();
  if (model.indexOf("A7672S") >= 0) {
    // SIMCom lists 4G bands 1, 3, 5, 8 for the S and also 7, 20 for the E.
    note += ", WARNING: the S version lacks 4G bands 7 and 20, which MTN uses";
  }
  if (!fase) note += ", FASE not named by the modem, check the metal lid";
  // The missing name alone isn't a failure: the GPS test settles it.
  set(kModem, a7672, note);
  return true;
}

bool testSim() {
  Serial.println("\n[2] SIM card");
  std::string state;
  for (int i = 0; i < 10; ++i) {
    if (at.query("+CPIN?", "+CPIN:", &state)) break;
    if (!pauseFor(1000)) return false;
  }
  if (state != "READY") {
    set(kSim, false, state.empty() ? "No SIM found" : "SIM says " + String(state.c_str()));
    return false;
  }
  const std::string imsi = modem.imsi();
  String apn = config.apn.length() ? config.apn : String(apnForImsi(imsi));
  if (!modem.setApn(apn.c_str())) {
    set(kSim, false, "The modem refused the APN");
    return false;
  }
  // Only the network part of the IMSI: the rest identifies the subscriber.
  set(kSim, true, "Network " + String(imsi.substr(0, 5).c_str()) + ", APN " +
                      (apn.length() ? apn : String("(from the network)")));
  return true;
}

String messageArrived;

int connectBroker(const MqttSettings& base, String* how) {
  MqttSettings s = base;
  int code = -1;
  for (const RootCertificate& root : BROKER_ROOTS) {
    if (!modem.installCertificate(root.name, root.pem)) {
      *how = "could not copy the certificate to the modem";
      return -1;
    }
    s.caName = root.name;
    code = modem.mqttConnect(s);
    if (code == 0) {
      *how = String("certificate checked with ") + root.name;
      return 0;
    }
    Serial.printf("  With %s: %s (code %d)\n", root.name, mqttErrorText(code), code);
    if (code != 32 && code != 15 && code != 3) return code;
  }
  // Only to tell "no TLS at all" from "certificate not accepted". The login is
  // left out because the server's identity isn't checked here.
  s.checkCertificate = false;
  s.username = s.password = "";
  const int open = modem.mqttConnect(s);
  if (open == 0 || (open >= 27 && open <= 31)) {
    *how = "encryption works but the certificate was not accepted";
  }
  modem.mqttStop();
  return code;
}

void testMqtt(int which) {
  char id[32], topic[64];
  snprintf(id, sizeof id, "bltest-%08lx", (unsigned long)esp_random());
  snprintf(topic, sizeof topic, "buslink-bench/%08lx%08lx",
           (unsigned long)esp_random(), (unsigned long)esp_random());
  MqttSettings s;
  s.host = config.host.c_str();
  s.port = config.brokerPort;
  s.clientId = id;
  s.username = config.user.c_str();
  s.password = config.password.c_str();

  String how;
  uint32_t start = millis();
  int code = connectBroker(s, &how);
  if (code != 0) {
    set(which, false, String(mqttErrorText(code)) + " (code " + code + ") " + how);
    return;
  }
  const uint32_t connectMs = millis() - start;
  Serial.printf("  Connected in %.1f s, %s\n", connectMs / 1000.0, how.c_str());

  code = modem.mqttSubscribe(topic);
  if (code != 0) {
    set(which, false, String("Connected, but subscribing failed: ") + mqttErrorText(code));
    modem.mqttStop();
    return;
  }
  int back = 0;
  uint32_t total = 0;
  for (int i = 0; i < kRoundTrips && !stopRequested; ++i) {
    char text[24];
    snprintf(text, sizeof text, "%08lx", (unsigned long)esp_random());
    messageArrived = "";
    start = millis();
    code = modem.mqttPublish(topic, text);
    while (code == 0 && messageArrived != text && millis() - start < 20000) {
      if (!pauseFor(10)) break;
    }
    if (messageArrived == text) {
      ++back;
      total += millis() - start;
    } else {
      Serial.printf("  Message %d did not come back (%s)\n", i + 1, mqttErrorText(code));
    }
  }
  modem.mqttStop();
  String note = String(back) + "/" + kRoundTrips + " messages came back";
  if (back) note += ", " + String(total / back) + " ms each";
  note += ", connected in " + String(connectMs / 1000.0, 1) + " s";
  set(which, back == kRoundTrips, note);
}

// Opens the BusLink server's front page over HTTPS, sending nothing about this
// set. The modem can't show the server's certificate chain, so this finds the
// root that it accepts.
void testServer() {
  Serial.println("\n[Server] " BUSLINK_SERVER);
  const std::string url = BUSLINK_SERVER "/";
  HttpResult r;
  bool answered = false;
  for (const RootCertificate& root : WEB_ROOTS) {
    if (stopRequested) return;
    const uint32_t start = millis();
    if (!modem.installCertificate(root.name, root.pem)) {
      set(kWeb, false, "Could not copy the certificate to the modem");
      return;
    }
    answered = modem.httpRequest(url, root.name, "", nullptr, &r) &&
               r.status >= 100 && r.status < 700;
    modem.httpEnd();
    if (answered) {
      set(kWeb, r.status < 500, "HTTP " + String(r.status) + " in " +
                                    String((millis() - start) / 1000.0, 1) +
                                    " s, certificate checked with " + root.name);
      return;
    }
    Serial.printf("  With %s: failed (code %d)\n", root.name, r.status);
  }
  const int code = r.status;
  answered = modem.httpRequest(url, "", "", nullptr, &r, false) &&
             r.status >= 100 && r.status < 700;
  modem.httpEnd();
  set(kWeb, false, answered ? String("Reached, but no known root matches its certificate")
                            : "Can't be reached (code " + String(code) + ")");
}

void testNetwork(RadioMode mode, int netResult, int mqttResult) {
  const bool lte = mode == RadioMode::Only4G;
  const char* want = lte ? "4G" : "2G";
  Serial.printf("\n[%s] Joining %s only, up to 3 minutes. Type x to stop.\n", want, want);
  if (!modem.setRadioMode(mode)) {
    set(netResult, false, String("The modem refused ") + want + " only mode");
    return;
  }
  const uint32_t start = millis();
  Signal s;
  int state = 0;
  bool joined = false;
  while (millis() - start < kNetworkTimeoutMs) {
    if (!pauseFor(2000)) break;
    joined = modem.registered(&state);
    s = modem.signal();
    Serial.printf("  %3lu s  signal %d/31  %s\n", (millis() - start) / 1000, s.csq,
                  s.detail.c_str());
    // The old network can still be shown just after the switch.
    if (joined && s.network == want) break;
    joined = false;
  }
  if (!joined) {
    set(netResult, false, stopRequested ? "Stopped"
                          : state == 3  ? "The network refused this SIM"
                                        : String("No ") + want + " service found");
    return;
  }
  set(netResult, true, "Joined in " + String((millis() - start) / 1000) +
                           " s, signal " + s.csq + "/31");
  testMqtt(mqttResult);
}

void testGps() {
  Serial.println("\n[GPS] Antenna must see the sky. Up to 5 minutes. Type x to stop.");
  if (!modem.gnssOn(15000)) {
    set(kGps, false, "The modem has no working GPS. This may not be the FASE version");
    return;
  }
  const uint32_t start = millis();
  Fix fix;
  std::string raw;
  while (millis() - start < kGpsTimeoutMs) {
    if (modem.gnssRead(&fix, &raw) && fix.valid) break;
    if ((millis() - start) / 1000 % 15 == 0) {
      Serial.printf("  %3lu s  no position yet  [%s]\n", (millis() - start) / 1000,
                    raw.c_str());
    }
    if (!pauseFor(1000)) break;
  }
  if (!fix.valid) {
    set(kGps, false, stopRequested ? "Stopped"
                                   : "No position in 5 minutes. Check the GPS antenna, then try again outside");
    return;
  }
  const float ttff = (millis() - start) / 1000.0;
  Serial.printf("  First position after %.0f s. Taking %d readings, keep still...\n",
                ttff, kGpsSamples);

  double lat[kGpsSamples], lon[kGpsSamples], sumLat = 0, sumLon = 0;
  int n = 0, sats = 0;
  float hdop = 0;
  FixFilter filter;
  for (int i = 0; i < kGpsSamples * 2 && n < kGpsSamples; ++i) {
    if (!pauseFor(1000)) break;
    if (!modem.gnssRead(&fix) || !filter.accept(fix)) continue;
    lat[n] = fix.lat;
    lon[n] = fix.lon;
    sumLat += fix.lat;
    sumLon += fix.lon;
    sats = fix.satellites;
    hdop += fix.hdop;
    ++n;
  }
  if (n < kGpsSamples / 2) {
    set(kGps, false, String("Found a position, but only ") + n + " good readings after it");
    return;
  }
  double worst = 0;
  for (int i = 0; i < n; ++i) {
    worst = max(worst, distanceMetres(sumLat / n, sumLon / n, lat[i], lon[i]));
  }
  // The position is shown here only. The summary leaves it out so that it can
  // be shared.
  Serial.printf("  Position: https://maps.google.com/?q=%.6f,%.6f\n", sumLat / n, sumLon / n);
  set(kGps, true, "First position in " + String(ttff, 0) + " s, " + sats +
                      " satellites, HDOP " + String(hdop / n, 1) + ", spread " +
                      String(worst, 1) + " m");
}

void summary() {
  Serial.println("\n================ BUSLINK BENCH TEST ================");
  bool all = true;
  for (const Result& r : results) {
    all &= r.outcome == Outcome::Pass;
    Serial.printf("%-16s %-8s %s\n", r.name,
                  r.outcome == Outcome::Pass   ? "PASS"
                  : r.outcome == Outcome::Fail ? "FAIL"
                                               : "not run",
                  r.note.c_str());
  }
  Serial.printf("Broker: %s\n", config.host.c_str());
  Serial.println(all ? "RESULT: every test passed."
                     : "RESULT: not everything has passed yet.");
  Serial.println("Copy from the first ==== line and send it to Claude.");
  Serial.println("====================================================");
}

void run(bool gps, bool network) {
  stopRequested = false;
  at.restartCount = 0;
  for (int i = 0; i < kCount; ++i) {
    const bool redo = i == kModem || i == kStable || (i == kGps ? gps : network);
    if (redo) results[i].outcome = Outcome::NotRun, results[i].note = "";
  }
  if (testModem()) {
    at.restartCount = 0;
    if (gps) testGps();
    if (network && !stopRequested && testSim()) {
      testNetwork(RadioMode::Only4G, kLte, kLteMqtt);
      if (results[kLte].outcome == Outcome::Pass && !stopRequested) testServer();
      if (!stopRequested) testNetwork(RadioMode::Only2G, kGsm, kGsmMqtt);
    }
    modem.setRadioMode(RadioMode::Auto);
    const int restarts = at.restartCount;
    const bool answers = modem.ready(3000);
    set(kStable, restarts == 0 && answers,
        restarts ? "The modem restarted " + String(restarts) +
                       " times. Its supply can't hold up during bursts"
        : answers ? "No restarts during the tests"
                  : "The modem stopped answering");
  }
  summary();
}

// ---------------------------------------------------------------- commands

void handle(String line) {
  line.trim();
  if (!line.length()) return;
  String word[5];
  int n = 0;
  for (int from = 0; from < (int)line.length() && n < 5;) {
    int to = line.indexOf(' ', from);
    if (to < 0) to = line.length();
    if (to > from) word[n++] = line.substring(from, to);
    from = to + 1;
  }
  word[0].toLowerCase();
  const String& cmd = word[0];

  if (cmd == "run") {
    run(true, true);
  } else if (cmd == "net") {
    run(false, true);
  } else if (cmd == "gps") {
    run(true, false);
  } else if (cmd == "summary") {
    summary();
  } else if (cmd == "settings") {
    showConfig();
  } else if (cmd == "help") {
    showHelp();
  } else if (cmd == "pins" && n == 3) {
    const int rx = word[1].toInt(), tx = word[2].toInt();
    if (!usablePin(rx, false) || !usablePin(tx, true) || rx == tx) {
      Serial.println("Those pins can't be used on an ESP32. Nothing changed.");
      return;
    }
    config.pins.rx = rx;
    config.pins.tx = tx;
    saved.putInt("rx", rx);
    saved.putInt("tx", tx);
    showConfig();
  } else if (cmd == "key" && n >= 2) {
    if (word[1] == "none") {
      config.pins.powerKey = -1;
    } else {
      const int pin = word[1].toInt();
      if (!usablePin(pin, true) || n < 3 || (word[2] != "high" && word[2] != "low")) {
        Serial.println("Example: key 4 high");
        return;
      }
      config.pins.powerKey = pin;
      config.pins.powerKeyActive = word[2] == "high";
    }
    saved.putInt("key", config.pins.powerKey);
    saved.putInt("keylvl", config.pins.powerKeyActive);
    showConfig();
  } else if (cmd == "apn" && n == 2) {
    config.apn = word[1] == "auto" ? String() : word[1];
    saved.putString("apn", config.apn);
    showConfig();
  } else if (cmd == "broker" && n >= 2) {
    if (word[1] == "default") {
      config.host = "broker.emqx.io";
      config.brokerPort = 8883;
      config.user = config.password = "";
    } else if (n >= 3 && word[2].toInt() > 0) {
      config.host = word[1];
      config.brokerPort = word[2].toInt();
      config.user = word[3];
      config.password = word[4];
    } else {
      Serial.println("Example: broker abc.emqxsl.com 8883 user password");
      return;
    }
    saved.putString("host", config.host);
    saved.putInt("port", config.brokerPort);
    saved.putString("user", config.user);
    saved.putString("pass", config.password);
    showConfig();
  } else if (cmd == "trace" && n == 2) {
    traceOn = word[1] == "on";
  } else if (cmd.startsWith("at")) {
    if (!pinsSet()) {
      showConfig();
      return;
    }
    const bool before = traceOn;
    traceOn = true;
    const At r = at.command(line.substring(2).c_str(), 15000);
    if (r == At::Timeout) Serial.println("(no reply)");
    if (r == At::Ok) Serial.println("OK");
    pauseFor(1000);  // late lines
    traceOn = before;
  } else {
    Serial.println("Not understood. Type help.");
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(1500);
  loadConfig();
  at.onTrace = [](bool sent, const std::string& text) {
    if (traceOn) Serial.printf("    %s %s\n", sent ? ">" : "<", text.c_str());
  };
  at.onMessage = [](const std::string&, const std::string& payload) {
    messageArrived = payload.c_str();
  };
  if (pinsSet()) port.begin(config.pins, config.baud);
  Serial.println("\nBusLink bench test");
  showConfig();
  showHelp();
}

void loop() {
  static String line;
  at.poll();
  while (Serial.available()) {
    const char c = Serial.read();
    if (c == '\n' || c == '\r') {
      const String done = line;
      line = "";
      handle(done);
    } else if (c == 8 || c == 127) {
      if (line.length()) line.remove(line.length() - 1);
    } else if (line.length() < 200) {
      line += c;
    }
  }
  delay(5);
}
