// GPS readings: parsing the modem's reply and rejecting bad fixes.
#pragma once
#include <cstdint>
#include <string>

namespace buslink {

struct Fix {
  bool valid = false;
  int mode = 0;            // 2 = 2D, 3 = 3D
  int satellites = 0;      // visible, all systems together
  double lat = 0, lon = 0;  // degrees, south and west negative
  int64_t time = 0;        // Unix seconds, UTC
  float speedKmh = 0;
  float heading = 0;
  float hdop = 99;
};

// Parses the text after "+CGNSSINFO:". Returns false when it isn't a fix.
bool parseGnssInfo(const std::string& text, Fix* fix);

// Days-from-civil conversion; avoids timegm(), which the ESP32 lacks.
int64_t unixTime(int year, int month, int day, int hour, int minute, int sec);

double distanceMetres(double lat1, double lon1, double lat2, double lon2);

struct FixLimits {
  float maxHdop = 5.0f;
  int minSatellites = 4;
  float maxSpeedKmh = 160.0f;
  int maxRejectedJumps = 5;  // then believe the new place
};

// Rejects repeated, imprecise and impossible fixes.
class FixFilter {
 public:
  explicit FixFilter(FixLimits limits = {}) : limits_(limits) {}
  bool accept(const Fix& fix);

 private:
  FixLimits limits_;
  Fix last_;
  int jumps_ = 0;
};

}  // namespace buslink
