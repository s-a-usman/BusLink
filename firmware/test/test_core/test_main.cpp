#include <unity.h>

#include "a7672.h"
#include "fake_modem.h"
#include "motion.h"
#include "record_store.h"
#include "report.h"
#include "signed_file.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>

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

Reading reading(int64_t t) {
  Reading r;
  r.time = t;
  r.lat = 11.9808;
  r.lon = -8.48299;
  r.speedKmh = 32.5;
  r.heading = 359.7;
  r.satellites = 9;
  r.csq = 18;
  return r;
}

void test_report_json() {
  Reading a = reading(1766500000), b = reading(1766500010);
  b.ignition = 1;
  b.onBattery = 0;
  TEST_ASSERT_EQUAL_STRING(
      "{\"v\":1,\"r\":[{\"t\":1766500000,\"la\":11.98080,\"lo\":-8.48299,\"sp\":32.5,\"hd\":0,\"sat\":9,\"sig\":18},"
      "{\"t\":1766500010,\"la\":11.98080,\"lo\":-8.48299,\"sp\":32.5,\"hd\":0,\"sat\":9,\"sig\":18,\"ig\":1,\"bat\":0}]}",
      reportJson({a, b}).c_str());
}

void test_settings() {
  Settings s;
  TEST_ASSERT_TRUE(parseSettings("{\"v\":1,\"rev\":3,\"move_s\":1,\"park_s\":90,\"batch\":99,\"fw\":null}", &s));
  TEST_ASSERT_EQUAL(3, s.revision);
  TEST_ASSERT_EQUAL(5, s.moveSeconds);
  TEST_ASSERT_EQUAL(90, s.parkSeconds);
  TEST_ASSERT_EQUAL(10, s.batch);
  TEST_ASSERT_FALSE(s.hasUpdate);
  TEST_ASSERT_FALSE(parseSettings("nonsense", &s));
  TEST_ASSERT_FALSE(parseSettings("[1]", &s));
  TEST_ASSERT_EQUAL(3, s.revision);
  const std::string hash(64, 'a');
  auto fw = [&](const std::string& url) {
    return "{\"v\":1,\"fw\":{\"ver\":\"2.0.1\",\"url\":\"" + url + "\",\"size\":1200000,\"sha256\":\"" + hash + "\",\"sig\":\"AAAA\"}}";
  };
  TEST_ASSERT_TRUE(parseSettings(fw("https://x.test/f.bin"), &s));
  TEST_ASSERT_TRUE(s.hasUpdate);
  TEST_ASSERT_EQUAL(1200000, s.update.size);
  TEST_ASSERT_TRUE(parseSettings(fw("http://x.test/f.bin"), &s));
  TEST_ASSERT_FALSE(s.hasUpdate);
}

void test_registration() {
  Registration r;
  TEST_ASSERT_TRUE(parseRegistration(
      "{\"config\":{\"v\":1,\"rev\":1,\"move_s\":20},\"mqtt\":{\"host\":\"h.test\",\"port\":8883,\"username\":\"BL-001\",\"password\":\"p\"}}", &r));
  TEST_ASSERT_TRUE(r.hasSettings);
  TEST_ASSERT_EQUAL(20, r.settings.moveSeconds);
  TEST_ASSERT_FALSE(parseRegistration("{\"mqtt\":{\"host\":\"h\"}}", &r));
  TEST_ASSERT_TRUE(validDeviceId("BL-001"));
  TEST_ASSERT_FALSE(validDeviceId("bl 1"));
  TEST_ASSERT_FALSE(validSetupCode("a\"b\"c"));
}

void test_sampler() {
  Settings s;
  Sampler m;
  int parked = 0, driving = 0;
  int64_t t = 1000;
  for (int i = 0; i < 600; ++i) parked += m.due(at(11.98, 8.48, t++), -1, s);
  TEST_ASSERT_EQUAL(10, parked);
  double lat = 11.98;
  for (int i = 0; i < 600; ++i) {
    lat += 0.0001;  // 11 m/s
    Fix f = at(lat, 8.48, t++);
    f.speedKmh = 40;
    driving += m.due(f, -1, s);
  }
  TEST_ASSERT_INT_WITHIN(1, 60, driving);
  TEST_ASSERT_TRUE(m.moving());
  // A one-minute stop in traffic isn't parking.
  for (int i = 0; i < 60; ++i) m.due(at(lat, 8.48, t++), -1, s);
  TEST_ASSERT_TRUE(m.moving());
  for (int i = 0; i < 40; ++i) m.due(at(lat, 8.48, t++), -1, s);
  TEST_ASSERT_FALSE(m.moving());
}

void test_recovery_steps() {
  Recovery r;
  uint32_t now = 1000;
  int tries = 0, resets = 0;
  Recover last = Recover::Wait;
  // Registered, but the server never answers.
  for (; now < 3600000 && last != Recover::Restart; now += 1000) {
    last = r.next(now, true);
    if (last == Recover::Reconnect) { ++tries; r.failed(now); }
    if (last == Recover::ResetModem) { ++resets; r.modemWasReset(now); }
  }
  TEST_ASSERT_TRUE(last == Recover::Restart);
  TEST_ASSERT_EQUAL(3, resets);
  TEST_ASSERT_EQUAL(20, tries);
  // No coverage: the GPS is left alone for ten minutes first.
  Recovery quiet;
  for (now = 0; quiet.next(now, false) == Recover::Wait; now += 1000) {}
  TEST_ASSERT_INT_WITHIN(2000, 600000, now);
}

std::string freshDir() {
  const std::string d = (std::filesystem::temp_directory_path() / "blq_test").string();
  std::filesystem::remove_all(d);
  return d;
}

std::vector<int64_t> drain(RecordStore& s, size_t step) {
  std::vector<int64_t> out;
  while (!s.empty()) {
    for (const Reading& r : s.peek(step)) out.push_back(r.time);
    s.acknowledge();
  }
  return out;
}

void test_store_order_and_restart() {
  const std::string d = freshDir();
  {
    RecordStore s(d);
    TEST_ASSERT_TRUE(s.begin());
    TEST_ASSERT_TRUE(s.empty());
    for (int i = 0; i < 400; ++i) TEST_ASSERT_TRUE(s.append(reading(1000 + i)));
    TEST_ASSERT_EQUAL(400, s.count());
    // Sent but not confirmed: nothing is lost.
    TEST_ASSERT_EQUAL_INT64(1000, s.peek(40)[0].time);
    TEST_ASSERT_EQUAL_INT64(1000, s.peek(40)[0].time);
    s.acknowledge();
    s.append(reading(1400));
  }
  RecordStore s(d);  // power cycle
  s.begin();
  TEST_ASSERT_EQUAL(361, s.count());
  for (int i = 401; i < 500; ++i) s.append(reading(1000 + i));
  const Reading first = s.peek(1)[0];
  TEST_ASSERT_DOUBLE_WITHIN(1e-6, 11.9808, first.lat);
  TEST_ASSERT_DOUBLE_WITHIN(1e-6, -8.48299, first.lon);
  TEST_ASSERT_EQUAL(-1, first.ignition);
  const auto got = drain(s, 40);
  TEST_ASSERT_EQUAL(460, got.size());
  for (size_t i = 0; i < got.size(); ++i) TEST_ASSERT_EQUAL_INT64(1040 + i, got[i]);
  // Numbering continues, so an old cursor can't hide new readings.
  RecordStore again(d);
  again.begin();
  again.append(reading(1));
  TEST_ASSERT_EQUAL(1, drain(again, 5).size());
}

void test_store_survives_damage() {
  const std::string d = freshDir();
  RecordStore a(d);
  a.begin();
  for (int i = 0; i < 10; ++i) a.append(reading(i + 1));
  const std::string file = d + "/00000001.q";
  {
    std::fstream f(file, std::ios::in | std::ios::out | std::ios::binary);
    f.seekp(24 * 3 + 5);
    f.put(0x5a);
  }
  std::filesystem::resize_file(file, 24 * 9 + 7);  // power lost while writing
  RecordStore b(d);
  b.begin();
  b.append(reading(11));
  const auto got = drain(b, 4);
  TEST_ASSERT_EQUAL(9, got.size());
  TEST_ASSERT_EQUAL_INT64(11, got.back());
}

void test_store_drops_oldest_when_full() {
  RecordStore s(freshDir(), 3);
  s.begin();
  for (int i = 0; i < 170 * 5; ++i) s.append(reading(i + 1));
  const auto got = drain(s, 50);
  TEST_ASSERT_EQUAL(170 * 3, got.size());
  TEST_ASSERT_EQUAL_INT64(850, got.back());
}

void test_signed_file() {
  for (size_t size : {1u, 60u, 5000u}) {
    std::string image(size, 'i'), sig(71, 's');
    const std::string file = image + sig + char(71) + "BLS1";
    for (size_t step : {1u, 7u, 1436u}) {
      std::string got, found;
      SignedFile f([&](const uint8_t* d, size_t n) {
        got.append(reinterpret_cast<const char*>(d), n);
        return true;
      });
      for (size_t i = 0; i < file.size(); i += step) {
        const std::string part = file.substr(i, step);
        TEST_ASSERT_TRUE(f.write(reinterpret_cast<const uint8_t*>(part.data()), part.size()));
      }
      TEST_ASSERT_TRUE(f.finish(&found));
      TEST_ASSERT_TRUE(got == image && found == sig);
    }
  }
  std::string none;
  SignedFile plain([](const uint8_t*, size_t) { return true; });
  plain.write(reinterpret_cast<const uint8_t*>("unsigned firmware"), 17);
  TEST_ASSERT_FALSE(plain.finish(&none));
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
  RUN_TEST(test_report_json);
  RUN_TEST(test_settings);
  RUN_TEST(test_registration);
  RUN_TEST(test_sampler);
  RUN_TEST(test_recovery_steps);
  RUN_TEST(test_store_order_and_restart);
  RUN_TEST(test_store_survives_damage);
  RUN_TEST(test_store_drops_oldest_when_full);
  RUN_TEST(test_signed_file);
  return UNITY_END();
}
