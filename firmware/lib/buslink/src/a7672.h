// What BusLink needs from the A7672E: network, GPS, MQTT and HTTPS.
#pragma once
#include <functional>
#include <string>

#include "at_modem.h"
#include "gnss.h"

namespace buslink {

enum class RadioMode { Auto = 2, Only2G = 13, Only4G = 38 };

struct Signal {
  std::string network;  // "4G", "2G" or empty
  int csq = 99;         // 0-31, 99 = unknown
  std::string detail;   // raw +CPSI line, for diagnosis (names the cell)
};

struct MqttSettings {
  std::string host;
  int port = 8883;
  std::string clientId, username, password;
  std::string willTopic, willMessage;
  std::string caName;       // certificate file already on the modem
  bool checkCertificate = true;  // off only while diagnosing on the bench
};

struct HttpResult {
  int status = 0;    // HTTP status, or the modem's own code (700+)
  size_t length = 0;
};

class A7672 {
 public:
  explicit A7672(AtModem& at) : at_(at) {}
  AtModem& at() { return at_; }

  // True once the modem answers. Turns command echo off.
  bool ready(uint32_t timeoutMs);

  std::string imsi();  // empty when there is no SIM
  bool setRadioMode(RadioMode mode);
  bool setApn(const std::string& apn);
  // 1 or 5 = registered. Looks at LTE and GSM registration.
  bool registered(int* state = nullptr);
  Signal signal();

  bool gnssOn(uint32_t timeoutMs);
  bool gnssRead(Fix* fix, std::string* raw = nullptr);

  // Copies a root certificate to the modem unless it is already there.
  bool installCertificate(const std::string& name, const std::string& pem);

  // Zero on success, otherwise the manual's MQTT code, or -1 for no reply.
  int mqttConnect(const MqttSettings& settings);
  int mqttSubscribe(const std::string& topic);
  int mqttPublish(const std::string& topic, const std::string& payload,
                  bool retain = false);
  void mqttStop();

  // One HTTPS request. Read the body with httpBody() and finish with
  // httpEnd().
  bool httpRequest(const std::string& url, const std::string& caName,
                   const std::string& header, const std::string* json,
                   HttpResult* result, bool checkCertificate = true);
  bool httpBody(size_t offset, size_t size,
                const std::function<bool(const uint8_t*, size_t)>& sink,
                size_t* received);
  void httpEnd();

 private:
  bool configureTls(int context, const std::string& caName, bool check);
  int resultCode(const std::string& prefix, uint32_t timeoutMs);
  AtModem& at_;
};

const char* mqttErrorText(int code);
// Settings for the common Nigerian networks from the SIM's IMSI; empty when
// the network isn't known.
const char* apnForImsi(const std::string& imsi);
// Only characters that are safe inside a quoted AT parameter.
bool safeForAt(const std::string& text);

}  // namespace buslink
