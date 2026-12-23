#include <unity.h>

#include "a7672.h"
#include "fake_modem.h"

using namespace buslink;

void setUp() {}
void tearDown() {}

namespace {

struct Rig {
  FakeModem fake;
  AtModem at{fake};
  A7672 modem{at};
};

void test_fields() {
  TEST_ASSERT_EQUAL_STRING("a,b", field("1,\"a,b\",3", 1).c_str());
  TEST_ASSERT_EQUAL_STRING("", field("1,2", 5).c_str());
  TEST_ASSERT_EQUAL(3, fieldCount("1,\"a,b\",3"));
  TEST_ASSERT_EQUAL(-7, toInt("x1", -7));
  TEST_ASSERT_EQUAL(12, toInt(" 12", 0));
}

void test_time() {
  TEST_ASSERT_EQUAL_INT64(0, unixTime(1970, 1, 1, 0, 0, 0));
  TEST_ASSERT_EQUAL_INT64(1798032843, unixTime(2026, 12, 23, 13, 34, 3));
  TEST_ASSERT_EQUAL_INT64(1709210096, unixTime(2024, 2, 29, 12, 34, 56));
}

void test_gnss_manual_example() {
  Fix f;
  TEST_ASSERT_TRUE(parseGnssInfo(
      "2,09,05,00,3113.330650,N,12121.262554,E,131117,091918.00,32.9,0.0,255.0,1.1,0.8,0.7", &f));
  TEST_ASSERT_DOUBLE_WITHIN(1e-6, 31.0 + 13.330650 / 60, f.lat);
  TEST_ASSERT_DOUBLE_WITHIN(1e-6, 121.0 + 21.262554 / 60, f.lon);
  TEST_ASSERT_EQUAL(14, f.satellites);
  TEST_ASSERT_FLOAT_WITHIN(0.01, 0.8, f.hdop);
  TEST_ASSERT_FLOAT_WITHIN(0.01, 255, f.heading);
}

void test_gnss_decimal_kano() {
  Fix f;
  TEST_ASSERT_TRUE(parseGnssInfo(
      "3,08,03,02,01,11.980800,N,8.482990,E,231226,133403.00,480.1,20.0,270.5,1.9,1.1,1.5,12", &f));
  TEST_ASSERT_DOUBLE_WITHIN(1e-6, 11.9808, f.lat);
  TEST_ASSERT_DOUBLE_WITHIN(1e-6, 8.48299, f.lon);
  TEST_ASSERT_EQUAL_INT64(1798032843, f.time);
  TEST_ASSERT_FLOAT_WITHIN(0.01, 37.04, f.speedKmh);
  TEST_ASSERT_EQUAL(14, f.satellites);
  TEST_ASSERT_FLOAT_WITHIN(0.01, 1.1, f.hdop);
}

void test_gnss_kano_in_minutes_form() {
  Fix f;
  TEST_ASSERT_TRUE(parseGnssInfo(
      "3,08,03,02,01,1158.848000,N,00828.979400,E,231226,133403.00,480.1,0,0,1.9,1.1,1.5", &f));
  TEST_ASSERT_DOUBLE_WITHIN(1e-6, 11.9808, f.lat);
  TEST_ASSERT_DOUBLE_WITHIN(1e-6, 8.48299, f.lon);
}

void test_gnss_rejects_garbage() {
  Fix f;
  TEST_ASSERT_FALSE(parseGnssInfo(",,,,,,,,,,,,,,,", &f));
  TEST_ASSERT_FALSE(parseGnssInfo("", &f));
  TEST_ASSERT_FALSE(parseGnssInfo("3,8,0,0,0,11.9,N,8.4,E,,133403.00,1,1,1,1,1,1", &f));
}

Fix at(double lat, double lon, int64_t t) {
  Fix f;
  f.valid = true;
  f.mode = 3;
  f.satellites = 9;
  f.hdop = 1;
  f.lat = lat;
  f.lon = lon;
  f.time = t;
  return f;
}

void test_filter() {
  FixFilter filter;
  TEST_ASSERT_TRUE(filter.accept(at(11.98, 8.48, 1000)));
  TEST_ASSERT_FALSE(filter.accept(at(11.98, 8.48, 1000)));     // stale
  TEST_ASSERT_TRUE(filter.accept(at(11.9805, 8.48, 1010)));    // 55 m in 10 s
  TEST_ASSERT_FALSE(filter.accept(at(12.98, 8.48, 1020)));     // 111 km jump
  Fix poor = at(11.9805, 8.48, 1030);
  poor.hdop = 9;
  TEST_ASSERT_FALSE(filter.accept(poor));
  // It gives in when the new place persists.
  int tries = 0;
  while (!filter.accept(at(12.98, 8.48, 1040 + tries)) && tries < 20) ++tries;
  TEST_ASSERT_LESS_THAN(6, tries);
}

void test_ready_and_echo() {
  Rig r;
  TEST_ASSERT_TRUE(r.modem.ready(3000));
  TEST_ASSERT_FALSE(r.fake.echo);
  TEST_ASSERT_EQUAL(0, r.at.restartCount);
  r.modem.signal();
  TEST_ASSERT_FALSE(r.at.sawRestart);
  r.fake.echo = true;  // came back after a silent restart
  r.modem.signal();
  TEST_ASSERT_TRUE(r.at.sawRestart);
  TEST_ASSERT_EQUAL(1, r.at.restartCount);
}

void test_silent_modem_times_out() {
  Rig r;
  r.fake.silent = true;
  TEST_ASSERT_FALSE(r.modem.ready(3000));
  TEST_ASSERT_LESS_THAN(5000, r.fake.now);
}

void test_signal() {
  Rig r;
  r.fake.echo = false;
  r.fake.replies["AT+CSQ"] = "\r\n+CSQ: 21,99\r\n\r\nOK\r\n";
  r.fake.replies["AT+CPSI?"] =
      "\r\n+CPSI: LTE,Online,621-30,0x230A,175499523,318,EUTRAN-BAND3,1650,5,0,21,67,255,19\r\n\r\nOK\r\n";
  r.fake.replies["AT+CEREG?"] = "\r\n+CEREG: 0,1\r\n\r\nOK\r\n";
  TEST_ASSERT_TRUE(r.modem.registered());
  const Signal s = r.modem.signal();
  TEST_ASSERT_EQUAL(21, s.csq);
  TEST_ASSERT_EQUAL_STRING("4G", s.network.c_str());
  r.fake.replies["AT+CPSI?"] =
      "\r\n+CPSI: GSM,Online,621-30,0x182d,12401,27 EGSM 900,-64,2110,42-42\r\n\r\nOK\r\n";
  TEST_ASSERT_EQUAL_STRING("2G", r.modem.signal().network.c_str());
}

MqttSettings settings() {
  MqttSettings s;
  s.host = "example.emqxsl.com";
  s.clientId = s.username = "BL-001";
  s.password = "secret-word";
  s.willTopic = "buslink/v1/BL-001/status";
  s.willMessage = "{\"v\":1,\"on\":0}";
  s.caName = "root.pem";
  return s;
}

void test_mqtt_round_trip() {
  Rig r;
  std::string topic, payload, log;
  r.at.onMessage = [&](const std::string& t, const std::string& p) { topic = t; payload = p; };
  r.at.onTrace = [&](bool, const std::string& t) { log += t + "\n"; };
  TEST_ASSERT_TRUE(r.modem.ready(1000));
  TEST_ASSERT_EQUAL(0, r.modem.mqttConnect(settings()));
  TEST_ASSERT_EQUAL_STRING("{\"v\":1,\"on\":0}", r.fake.published["will"].c_str());
  TEST_ASSERT_TRUE(r.fake.sawCommand("AT+CSSLCFG=\"enableSNI\",0,1"));
  TEST_ASSERT_TRUE(r.fake.sawCommand("AT+CSSLCFG=\"authmode\",0,1"));
  TEST_ASSERT_TRUE(log.find("secret-word") == std::string::npos);
  TEST_ASSERT_EQUAL(0, r.modem.mqttSubscribe("a/b"));
  // Longer than one piece, with line breaks and a fake header inside.
  std::string text(230, 'x');
  text += "\r\nOK\r\n+CMQTTRXEND: 0\r\n>";
  TEST_ASSERT_EQUAL(0, r.modem.mqttPublish("a/b", text));
  r.at.poll();
  TEST_ASSERT_EQUAL_STRING("a/b", topic.c_str());
  TEST_ASSERT_EQUAL_STRING(text.c_str(), payload.c_str());
  // Connecting again while connected cleans up first.
  TEST_ASSERT_EQUAL(0, r.modem.mqttConnect(settings()));
}

void test_mqtt_failures() {
  Rig r;
  r.fake.connectCode = 32;
  TEST_ASSERT_EQUAL(32, r.modem.mqttConnect(settings()));
  r.fake.connectCode = 0;
  TEST_ASSERT_EQUAL(0, r.modem.mqttConnect(settings()));
  r.fake.publishCode = 11;
  TEST_ASSERT_EQUAL(11, r.modem.mqttPublish("a", "b"));
  MqttSettings bad = settings();
  bad.password = "a\"b";
  TEST_ASSERT_EQUAL(12, r.modem.mqttConnect(bad));
  r.fake.line("+CMQTTCONNLOST: 0,1");
  r.at.poll();
  TEST_ASSERT_TRUE(r.at.sawMqttLost);
}

void test_certificate_copied_once() {
  Rig r;
  const std::string pem(1300, 'k');
  TEST_ASSERT_TRUE(r.modem.installCertificate("root.pem", pem));
  TEST_ASSERT_EQUAL(1300, r.fake.files["root.pem"].size());
  r.fake.commands.clear();
  TEST_ASSERT_TRUE(r.modem.installCertificate("root.pem", pem));
  TEST_ASSERT_FALSE(r.fake.sawCommand("AT+CCERTDOWN"));
}

void test_http_binary() {
  Rig r;
  for (int i = 0; i < 3000; ++i) r.fake.httpBody += static_cast<char>(i * 7);
  const std::string json = "{\"a\":1}";
  HttpResult result;
  TEST_ASSERT_TRUE(r.modem.httpRequest("https://x.test/a", "root.pem", "", &json, &result));
  TEST_ASSERT_EQUAL(200, result.status);
  TEST_ASSERT_EQUAL(3000, result.length);
  TEST_ASSERT_EQUAL_STRING(json.c_str(), r.fake.published["http"].c_str());
  std::string got;
  auto sink = [&](const uint8_t* d, size_t n) {
    got.append(reinterpret_cast<const char*>(d), n);
    return true;
  };
  for (size_t at = 0; at < 3000;) {
    size_t n = 0;
    TEST_ASSERT_TRUE(r.modem.httpBody(at, 1024, sink, &n));
    at += n;
  }
  TEST_ASSERT_TRUE(got == r.fake.httpBody);
}

void test_apn() {
  TEST_ASSERT_EQUAL_STRING("web.gprs.mtnnigeria.net", apnForImsi("621301234567890"));
  TEST_ASSERT_EQUAL_STRING("internet.ng.airtel.com", apnForImsi("621201234567890"));
  TEST_ASSERT_EQUAL_STRING("", apnForImsi(""));
}

}  // namespace

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_fields);
  RUN_TEST(test_time);
  RUN_TEST(test_gnss_manual_example);
  RUN_TEST(test_gnss_decimal_kano);
  RUN_TEST(test_gnss_kano_in_minutes_form);
  RUN_TEST(test_gnss_rejects_garbage);
  RUN_TEST(test_filter);
  RUN_TEST(test_ready_and_echo);
  RUN_TEST(test_silent_modem_times_out);
  RUN_TEST(test_signal);
  RUN_TEST(test_mqtt_round_trip);
  RUN_TEST(test_mqtt_failures);
  RUN_TEST(test_certificate_copied_once);
  RUN_TEST(test_http_binary);
  RUN_TEST(test_apn);
  return UNITY_END();
}
