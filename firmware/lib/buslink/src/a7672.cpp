#include "a7672.h"

namespace buslink {

namespace {
constexpr int kMqttTls = 0;  // the modem's TLS settings slots
constexpr int kHttpTls = 1;
std::string num(long v) { return std::to_string(v); }
}  // namespace

bool safeForAt(const std::string& text) {
  for (char c : text) {
    if (c < 0x20 || c > 0x7e || c == '"' || c == '\\') return false;
  }
  return true;
}

const char* mqttErrorText(int code) {
  switch (code) {
    case -1: return "no reply from the modem";
    case 0: return "ok";
    case 3: return "could not open a connection";
    case 7: return "could not open mobile data";
    case 11: return "not connected";
    case 15: return "server did not accept the connection";
    case 17: return "timed out";
    case 25: return "could not look up the server name";
    case 26: return "server closed the connection";
    case 27: return "server refused the MQTT version";
    case 28: return "server refused the client ID";
    case 29: return "server unavailable";
    case 30: return "wrong username or password";
    case 31: return "not authorised";
    case 32: return "TLS handshake failed";
    case 33: return "certificate not set";
    default: return "see MQTT codes in the AT manual, chapter 18.3";
  }
}

const char* apnForImsi(const std::string& imsi) {
  const std::string network = imsi.substr(0, 5);
  if (network == "62130") return "web.gprs.mtnnigeria.net";  // MTN
  if (network == "62120") return "internet.ng.airtel.com";   // Airtel
  if (network == "62150") return "gloflat";                  // Glo
  if (network == "62160") return "etisalat";                 // 9mobile / T2
  return "";
}

bool A7672::ready(uint32_t timeoutMs) {
  // Each try waits 500 ms, so the count bounds the total time.
  for (uint32_t waited = 0; waited <= timeoutMs; waited += 500) {
    if (at_.command("", 500) == At::Ok) {
      at_.echoOff = false;
      if (at_.command("E0", 1000) == At::Ok) at_.echoOff = true;
      at_.command("+CMEE=2", 1000);
      return true;
    }
  }
  return false;
}

std::string A7672::imsi() {
  if (at_.command("+CIMI") != At::Ok) return std::string();
  for (const std::string& line : at_.lines()) {
    if (line.size() >= 14 &&
        line.find_first_not_of("0123456789") == std::string::npos) {
      return line;
    }
  }
  return std::string();
}

bool A7672::setRadioMode(RadioMode mode) {
  return at_.command("+CNMP=" + num(static_cast<int>(mode)), 15000) == At::Ok;
}

bool A7672::setApn(const std::string& apn) {
  if (!safeForAt(apn)) return false;
  std::string value;
  if (at_.query("+CGDCONT?", "+CGDCONT: 1,", &value) && field(value, 1) == apn) {
    return true;
  }
  if (at_.command("+CGDCONT=1,\"IP\",\"" + apn + "\"") != At::Ok) return false;
  // 4G picks up the setting only when it joins the network again.
  at_.command("+CFUN=0", 15000);
  return at_.command("+CFUN=1", 15000) == At::Ok;
}

bool A7672::registered(int* state) {
  int best = 0;
  for (const char* which : {"CEREG", "CGREG", "CREG"}) {
    std::string value;
    if (!at_.query(std::string("+") + which + "?", std::string("+") + which + ":",
                   &value)) {
      continue;
    }
    const int s = static_cast<int>(toInt(field(value, 1), 0));
    if (s == 1 || s == 5) {
      if (state) *state = s;
      return true;
    }
    if (s != 0) best = s;
  }
  if (state) *state = best;
  return false;
}

Signal A7672::signal() {
  Signal out;
  std::string value;
  if (at_.query("+CSQ", "+CSQ:", &value)) {
    out.csq = static_cast<int>(toInt(field(value, 0), 99));
  }
  if (at_.query("+CPSI?", "+CPSI:", &value)) {
    out.detail = value;
    const std::string mode = field(value, 0);
    if (mode == "LTE") out.network = "4G";
    if (mode == "GSM") out.network = "2G";
  }
  return out;
}

bool A7672::gnssOn(uint32_t timeoutMs) {
  std::string value;
  if (at_.query("+CGNSSPWR?", "+CGNSSPWR:", &value) && field(value, 0) == "1") {
    return true;
  }
  if (at_.command("+CGNSSPWR=1") != At::Ok) return false;
  // Older modem firmware never sends READY, so check the state as well.
  if (at_.waitLine("+CGNSSPWR: READY!", timeoutMs)) return true;
  return at_.query("+CGNSSPWR?", "+CGNSSPWR:", &value) && field(value, 0) == "1";
}

bool A7672::gnssRead(Fix* fix, std::string* raw) {
  std::string value;
  *fix = Fix();
  if (!at_.query("+CGNSSINFO", "+CGNSSINFO:", &value)) return false;
  if (raw) *raw = value;
  parseGnssInfo(value, fix);
  return true;
}

bool A7672::installCertificate(const std::string& name, const std::string& pem) {
  if (at_.command("+CCERTLIST", 20000) != At::Ok) return false;
  std::string line;
  while (at_.waitLine("+CCERTLIST:", 0, &line)) {
    if (line.find("\"" + name + "\"") != std::string::npos) return true;
  }
  return at_.commandWithData(
             "+CCERTDOWN=\"" + name + "\"," + num(static_cast<long>(pem.size())),
             pem, ">", 30000) == At::Ok;
}

bool A7672::configureTls(int context, const std::string& caName, bool check) {
  const std::string c = "," + num(context) + ",";
  // enableSNI: the hosted broker rejects connections without a server name.
  return at_.command("+CSSLCFG=\"sslversion\"" + c + "4") == At::Ok &&
         at_.command("+CSSLCFG=\"authmode\"" + c + (check ? "1" : "0")) == At::Ok &&
         (!check ||
          at_.command("+CSSLCFG=\"cacert\"" + c + "\"" + caName + "\"") == At::Ok) &&
         at_.command("+CSSLCFG=\"enableSNI\"" + c + "1") == At::Ok;
}

int A7672::resultCode(const std::string& prefix, uint32_t timeoutMs) {
  std::string line;
  if (!at_.waitLine(prefix, timeoutMs, &line)) return -1;
  // "+CMQTTSTART: 0" or "+CMQTTCONNECT: 0,0": the code is always last.
  const std::string value = line.substr(prefix.size());
  return static_cast<int>(toInt(field(value, fieldCount(value) - 1), -1));
}

int A7672::mqttConnect(const MqttSettings& s) {
  for (const std::string* text : {&s.host, &s.clientId, &s.username, &s.password}) {
    if (!safeForAt(*text)) return 12;  // invalid parameter
  }
  mqttStop();

  at_.command("+CMQTTSTART", 15000);
  const int started = resultCode("+CMQTTSTART:", 15000);
  if (started != 0) return started;

  if (at_.command("+CMQTTACCQ=0,\"" + s.clientId + "\",1") != At::Ok) return 1;
  // 4 = MQTT 3.1.1. Some modem firmware lacks this and stays on 3.1.
  at_.command("+CMQTTCFG=\"version\",0,4");
  if (!configureTls(kMqttTls, s.caName, s.checkCertificate)) return 33;
  if (at_.command("+CMQTTSSLCFG=0," + num(kMqttTls)) != At::Ok) return 33;

  if (!s.willTopic.empty()) {
    if (at_.commandWithData("+CMQTTWILLTOPIC=0," + num(s.willTopic.size()),
                            s.willTopic) != At::Ok ||
        at_.commandWithData("+CMQTTWILLMSG=0," + num(s.willMessage.size()) + ",1",
                            s.willMessage) != At::Ok) {
      return 1;
    }
  }

  std::string connect = "+CMQTTCONNECT=0,\"tcp://" + s.host + ":" + num(s.port) +
                        "\",120,1";
  if (!s.username.empty()) {
    connect += ",\"" + s.username + "\",\"" + s.password + "\"";
  }
  const At sent = at_.command(connect, 60000);
  // After ERROR the code has already arrived, so don't wait long for it.
  const int code = resultCode("+CMQTTCONNECT:", sent == At::Ok ? 60000 : 500);
  if (code == 0) at_.sawMqttLost = false;
  return code;
}

int A7672::mqttSubscribe(const std::string& topic) {
  const At sent = at_.commandWithData(
      "+CMQTTSUB=0," + num(topic.size()) + ",1", topic);
  return resultCode("+CMQTTSUB:", sent == At::Ok ? 30000 : 500);
}

int A7672::mqttPublish(const std::string& topic, const std::string& payload,
                       bool retain) {
  if (at_.commandWithData("+CMQTTTOPIC=0," + num(topic.size()), topic) != At::Ok ||
      at_.commandWithData("+CMQTTPAYLOAD=0," + num(payload.size()), payload) !=
          At::Ok) {
    const int code = resultCode("+CMQTT", 0);
    return code == 0 ? -1 : code;
  }
  const At sent =
      at_.command(std::string("+CMQTTPUB=0,1,30,") + (retain ? "1" : "0"), 35000);
  return resultCode("+CMQTTPUB:", sent == At::Ok ? 35000 : 500);
}

void A7672::mqttStop() {
  // Each step fails harmlessly when there is nothing to undo.
  if (at_.command("+CMQTTDISC=0,10", 15000) == At::Ok) {
    at_.waitLine("+CMQTTDISC:", 12000);
  }
  at_.command("+CMQTTREL=0");
  if (at_.command("+CMQTTSTOP", 15000) == At::Ok) {
    at_.waitLine("+CMQTTSTOP:", 12000);
  }
}

bool A7672::httpRequest(const std::string& url, const std::string& caName,
                        const std::string& header, const std::string* json,
                        HttpResult* result, bool checkCertificate) {
  *result = HttpResult();
  if (!safeForAt(url) || !safeForAt(header)) return false;
  httpEnd();
  if (at_.command("+HTTPINIT", 30000) != At::Ok) return false;
  if (!configureTls(kHttpTls, caName, checkCertificate)) return false;
  if (at_.command("+HTTPPARA=\"SSLCFG\"," + num(kHttpTls)) != At::Ok ||
      at_.command("+HTTPPARA=\"URL\",\"" + url + "\"") != At::Ok) {
    return false;
  }
  if (!header.empty() &&
      at_.command("+HTTPPARA=\"USERDATA\",\"" + header + "\"") != At::Ok) {
    return false;
  }
  if (json) {
    if (at_.command("+HTTPPARA=\"CONTENT\",\"application/json\"") != At::Ok ||
        at_.commandWithData("+HTTPDATA=" + num(json->size()) + ",30", *json,
                            "DOWNLOAD", 35000) != At::Ok) {
      return false;
    }
  }
  if (at_.command(std::string("+HTTPACTION=") + (json ? "1" : "0"), 10000) !=
      At::Ok) {
    return false;
  }
  std::string line;
  if (!at_.waitLine("+HTTPACTION:", 125000, &line)) return false;
  result->status = static_cast<int>(toInt(field(line, 1), 0));
  result->length = static_cast<size_t>(toInt(field(line, 2), 0));
  return true;
}

bool A7672::httpBody(size_t offset, size_t size,
                     const std::function<bool(const uint8_t*, size_t)>& sink,
                     size_t* received) {
  return at_.httpRead(offset, size, sink, received);
}

void A7672::httpEnd() { at_.command("+HTTPTERM", 5000); }

}  // namespace buslink
