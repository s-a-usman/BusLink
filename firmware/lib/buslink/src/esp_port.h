// The modem UART and power key on the ESP32.
#pragma once
#ifdef ARDUINO
#include <Arduino.h>

#include "at_modem.h"

namespace buslink {

struct ModemPins {
  int rx = -1, tx = -1, powerKey = -1, powerKeyActive = 1;
  int reset = -1, resetActive = 1;
};

class EspPort : public SerialPort {
 public:
  explicit EspPort(HardwareSerial& serial) : serial_(serial) {}

  void begin(const ModemPins& pins, uint32_t baud) {
    pins_ = pins;
    // Release both lines before driving them, so start-up isn't a key press.
    release(pins.powerKey, pins.powerKeyActive);
    release(pins.reset, pins.resetActive);
    serial_.end();
    serial_.setRxBufferSize(8192);
    serial_.begin(baud, SERIAL_8N1, pins.rx, pins.tx);
  }
  void setBaud(uint32_t baud) { serial_.updateBaudRate(baud); }

  bool hasPowerKey() const { return pins_.powerKey >= 0; }
  bool hasReset() const { return pins_.reset >= 0; }
  void pressPowerKey(uint32_t ms) { pulse(pins_.powerKey, pins_.powerKeyActive, ms); }
  void pressReset(uint32_t ms) { pulse(pins_.reset, pins_.resetActive, ms); }

  int read() override { return serial_.read(); }
  void write(const uint8_t* data, size_t len) override { serial_.write(data, len); }
  uint32_t millis() override { return ::millis(); }
  void idle() override {
    if (onIdle) onIdle();
    ::delay(1);
  }
  std::function<void()> onIdle;

 private:
  static void release(int pin, int active) {
    if (pin < 0) return;
    // Active-low lines are open drain: released means floating, so 3.3 V is
    // never pushed into a modem pin.
    pinMode(pin, active ? OUTPUT : OUTPUT_OPEN_DRAIN);
    digitalWrite(pin, active ? LOW : HIGH);
  }
  void pulse(int pin, int active, uint32_t ms) {
    if (pin < 0) return;
    digitalWrite(pin, active ? HIGH : LOW);
    const uint32_t start = ::millis();
    while (::millis() - start < ms) idle();
    digitalWrite(pin, active ? LOW : HIGH);
  }

  HardwareSerial& serial_;
  ModemPins pins_;
};

}  // namespace buslink
#endif
