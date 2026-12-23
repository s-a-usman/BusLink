// A simulated A7672E for the logic tests. Replies follow the examples in the
// AT manual; it proves the parsing and the order of commands, not the radio.
#pragma once
#include <deque>
#include <map>
#include <string>
#include <vector>

#include "at_modem.h"

class FakeModem : public buslink::SerialPort {
 public:
  uint32_t now = 0;
  std::vector<std::string> commands;           // everything received
  std::map<std::string, std::string> replies;  // exact command -> raw reply
  std::string httpBody;
  std::map<std::string, std::string> published;  // topic -> last payload
  std::map<std::string, std::string> files;
  int connectCode = 0;
  int publishCode = 0;
  bool silent = false;
  bool echo = true;
  bool loopback = true;  // send published messages back when subscribed

  int read() override {
    if (out_.empty()) return -1;
    const int c = static_cast<uint8_t>(out_.front());
    out_.pop_front();
    return c;
  }
  uint32_t millis() override { return now; }
  void idle() override { ++now; }

  void write(const uint8_t* data, size_t len) override {
    if (silent) return;
    for (size_t i = 0; i < len; ++i) {
      const char c = static_cast<char>(data[i]);
      if (want_ > 0) {
        data_ += c;
        if (--want_ == 0) finishData();
      } else if (c == '\r') {
        std::string line;
        line.swap(in_);
        if (echo) say(line + "\r");
        commands.push_back(line);
        handle(line);
      } else {
        in_ += c;
      }
    }
  }

  void say(const std::string& s) { out_.insert(out_.end(), s.begin(), s.end()); }
  void line(const std::string& s) { say("\r\n" + s + "\r\n"); }
  void push(const std::string& topic, const std::string& payload) {
    line("+CMQTTRXSTART: 0," + std::to_string(topic.size()) + "," +
         std::to_string(payload.size()));
    say("+CMQTTRXTOPIC: 0," + std::to_string(topic.size()) + "\r\n" + topic + "\r\n");
    // Long payloads arrive in several pieces.
    for (size_t at = 0; at < payload.size(); at += 100) {
      const std::string part = payload.substr(at, 100);
      say("+CMQTTRXPAYLOAD: 0," + std::to_string(part.size()) + "\r\n" + part + "\r\n");
    }
    say("+CMQTTRXEND: 0\r\n");
  }
  bool sawCommand(const std::string& prefix) const {
    for (const auto& c : commands) {
      if (c.compare(0, prefix.size(), prefix) == 0) return true;
    }
    return false;
  }

 private:
  static bool starts(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }
  void ask(const std::string& cmd, const char* prompt) {
    pending_ = cmd;
    data_.clear();
    const size_t comma = starts(cmd, "AT+HTTPDATA") ? cmd.find('=') : cmd.find(',');
    want_ = std::stoul(cmd.substr(comma + 1));
    say(prompt);
  }
  void finishData() {
    line("OK");
    if (starts(pending_, "AT+CMQTTTOPIC")) topic_ = data_;
    if (starts(pending_, "AT+CMQTTPAYLOAD")) payload_ = data_;
    if (starts(pending_, "AT+CMQTTWILLTOPIC")) published["will-topic"] = data_;
    if (starts(pending_, "AT+CMQTTWILLMSG")) published["will"] = data_;
    if (starts(pending_, "AT+CCERTDOWN")) {
      files[pending_.substr(14, pending_.rfind('"') - 14)] = data_;
    }
    if (starts(pending_, "AT+CMQTTSUB")) {
      subscribed_ = data_;
      line("+CMQTTSUB: 0,0");
    }
    if (starts(pending_, "AT+HTTPDATA")) published["http"] = data_;
  }
  void handle(const std::string& c) {
    if (replies.count(c)) return say(replies[c]);
    if (c == "ATE0") echo = false;
    if (c == "AT+CMQTTSTART") {
      if (started_) return line("ERROR");
      started_ = true;
      line("OK");
      return line("+CMQTTSTART: 0");
    }
    if (starts(c, "AT+CMQTTDISC") || starts(c, "AT+CMQTTREL")) {
      return line(started_ ? "OK" : "ERROR");
    }
    if (c == "AT+CMQTTSTOP") {
      if (!started_) return line("ERROR");
      started_ = false;
      line("OK");
      return line("+CMQTTSTOP: 0");
    }
    if (starts(c, "AT+CMQTTCONNECT=")) {
      // The manual allows the code before ERROR as well as after OK.
      if (connectCode) {
        line("+CMQTTCONNECT: 0," + std::to_string(connectCode));
        return line("ERROR");
      }
      line("OK");
      return line("+CMQTTCONNECT: 0,0");
    }
    if (starts(c, "AT+CMQTTPUB=")) {
      line("OK");
      if (!publishCode) {
        published[topic_] = payload_;
        history.push_back(payload_);
      }
      line("+CMQTTPUB: 0," + std::to_string(publishCode));
      if (!publishCode && loopback && topic_ == subscribed_) push(topic_, payload_);
      return;
    }
    if (c == "AT+CCERTLIST") {
      for (const auto& f : files) say("\r\n+CCERTLIST: \"" + f.first + "\"\r\n");
      return line("OK");
    }
    if (starts(c, "AT+HTTPDATA=")) return ask(c, "\r\nDOWNLOAD\r\n");
    if (starts(c, "AT+CMQTTTOPIC=") || starts(c, "AT+CMQTTPAYLOAD=") ||
        starts(c, "AT+CMQTTWILL") || starts(c, "AT+CMQTTSUB=") ||
        starts(c, "AT+CCERTDOWN=")) {
      return ask(c, "\r\n>");
    }
    if (starts(c, "AT+HTTPACTION=")) {
      line("OK");
      return line("+HTTPACTION: " + c.substr(14, 1) + "," + std::to_string(httpStatus) +
                  "," + std::to_string(httpBody.size()));
    }
    if (starts(c, "AT+HTTPREAD=")) {
      const size_t from = std::stoul(c.substr(12));
      const size_t size = std::stoul(c.substr(c.find(',') + 1));
      const std::string part = httpBody.substr(from, size);
      line("OK");
      say("+HTTPREAD: " + std::to_string(part.size()) + "\r\n" + part + "\r\n+HTTPREAD: 0\r\n");
      return;
    }
    line("OK");
  }

 public:
  std::vector<std::string> history;
  int httpStatus = 200;

 private:
  std::deque<char> out_;
  std::string in_, data_, pending_, topic_, payload_, subscribed_;
  size_t want_ = 0;
  bool started_ = false;
};
