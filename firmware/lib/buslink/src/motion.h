// Decides when a position should be recorded, and what to do when the
// connection keeps failing. No hardware here, so both are tested on a PC.
#pragma once
#include <cstdint>

#include "gnss.h"
#include "report.h"

namespace buslink {

class Sampler {
 public:
  // True when this fix should be recorded. Starting or stopping records one
  // at once, so the server sees the change without delay.
  bool due(const Fix& fix, int ignition, const Settings& settings);
  bool moving() const { return moving_; }

 private:
  bool moving_ = false;
  int64_t lastTime_ = 0;
  int64_t slowSince_ = 0;
  bool haveAnchor_ = false;
  double anchorLat_ = 0, anchorLon_ = 0;
};

enum class Recover { Wait, Reconnect, ResetModem, Restart };

// Retry, reconnect, reset the modem, then restart the ESP32. With no network
// at all it is patient, because a modem reset also interrupts the GPS.
class Recovery {
 public:
  void connected();
  void failed(uint32_t now);
  void modemWasReset(uint32_t now);
  Recover next(uint32_t now, bool registered);

 private:
  int failures_ = 0;     // since the last success or modem reset
  int modemResets_ = 0;  // since the last success
  uint32_t lastTry_ = 0;
  uint32_t lastReset_ = 0;
  bool tried_ = false;
};

}  // namespace buslink
