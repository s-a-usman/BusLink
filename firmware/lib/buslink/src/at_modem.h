// AT command engine for SIMCom A76xx modems (A7672E-FASE).
//
// Written against "A76XX Series AT Command Manual V1.12". It talks to the UART
// through SerialPort, so the same code runs on the ESP32 and, in the unit
// tests, against a simulated modem on a PC.
#pragma once
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>

namespace buslink {

class SerialPort {
 public:
  virtual ~SerialPort() = default;
  virtual int read() = 0;  // next byte, or -1 when nothing is waiting
  virtual void write(const uint8_t* data, size_t len) = 0;
  virtual uint32_t millis() = 0;
  virtual void idle() = 0;  // called while waiting: sleep ~1 ms, feed watchdog
};

enum class At { Ok, Error, Timeout };

class AtModem {
 public:
  explicit AtModem(SerialPort& port) : port_(port) {}

  // Sends "AT<command>" and waits for OK or ERROR. Other lines are kept for
  // waitLine().
  At command(const std::string& command, uint32_t timeoutMs = 9000);

  // Sends "AT<command>", waits for the prompt, sends `data`, waits for OK.
  At commandWithData(const std::string& command, const std::string& data,
                     const char* prompt = ">", uint32_t timeoutMs = 15000);

  // Takes the first line starting with `prefix`, waiting for it if needed.
  bool waitLine(const std::string& prefix, uint32_t timeoutMs,
                std::string* line = nullptr);

  // command() + the first reply line starting with `prefix`, prefix removed.
  bool query(const std::string& command, const std::string& prefix,
             std::string* value, uint32_t timeoutMs = 9000);

  // Reads what has arrived without waiting. Call often from the main loop.
  void poll();

  // Reads exactly the bytes announced by "+HTTPREAD: <n>" into `sink`.
  bool httpRead(size_t offset, size_t size,
                const std::function<bool(const uint8_t*, size_t)>& sink,
                size_t* received, uint32_t timeoutMs = 60000);

  // Lines received since the last command started (diagnostics, tests).
  const std::deque<std::string>& lines() const { return lines_; }

  // MQTT message pushed by the modem: topic, payload.
  std::function<void(const std::string&, const std::string&)> onMessage;
  // Every line sent (true) or received (false), with secrets removed.
  std::function<void(bool, const std::string&)> onTrace;

  // Set when the modem reports it has started again by itself, which usually
  // means its supply dipped. The caller clears it.
  bool sawRestart = false;
  int restartCount = 0;
  // Set after switching echo off. Echo coming back also means a restart, for
  // modems whose start-up message is missed or disabled.
  bool echoOff = false;
  // Set when the modem reports that MQTT or the network dropped.
  bool sawMqttLost = false;

 private:
  void send(const std::string& text);
  void feed(uint8_t c);
  void handleLine(const std::string& line);
  void noteRestart();
  void trace(bool sent, const std::string& text);

  enum class Raw { None, Topic, Payload, Http };

  SerialPort& port_;
  std::string buffer_;
  std::deque<std::string> lines_;
  bool wantPrompt_ = false;
  Raw armed_ = Raw::None;  // header seen, raw bytes start after its LF
  Raw raw_ = Raw::None;
  size_t rawLeft_ = 0;
  std::string rxTopic_, rxPayload_;
  bool rxTooBig_ = false;
  std::function<bool(const uint8_t*, size_t)> httpSink_;
  bool httpFailed_ = false;
  size_t httpGot_ = 0;
};

// Splits on commas; quotes are removed and protect commas inside them.
std::string field(const std::string& csv, size_t index);
size_t fieldCount(const std::string& csv);
// Strict integer parse; returns `fallback` for anything else.
long toInt(const std::string& text, long fallback);

}  // namespace buslink
