#include "gnss.h"

#include <cmath>
#include <cstdlib>

#include "at_modem.h"

namespace buslink {

namespace {

// The manual describes decimal degrees but its own example, and some modem
// firmware, uses ddmm.mmmmmm. Degrees can't exceed 90 or 180, so a larger
// number must be the second form. The two can only be confused within one
// degree of the equator or the Greenwich meridian; Kano is at 12 N, 8.5 E.
double degrees(double raw, double limit) {
  if (raw <= limit) return raw;
  const double whole = std::floor(raw / 100.0);
  return whole + (raw - whole * 100.0) / 60.0;
}

bool digits(const std::string& s, size_t at, int* out) {
  if (s.size() < at + 2 || s[at] < '0' || s[at] > '9' || s[at + 1] < '0' ||
      s[at + 1] > '9') {
    return false;
  }
  *out = (s[at] - '0') * 10 + (s[at + 1] - '0');
  return true;
}

double number(const std::string& s) { return std::strtod(s.c_str(), nullptr); }

}  // namespace

int64_t unixTime(int year, int month, int day, int hour, int minute, int sec) {
  const int y = month <= 2 ? year - 1 : year;
  const int era = y / 400;
  const int yoe = y - era * 400;
  const int doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  const int64_t days = static_cast<int64_t>(era) * 146097 + doe - 719468;
  return days * 86400 + hour * 3600 + minute * 60 + sec;
}

double distanceMetres(double lat1, double lon1, double lat2, double lon2) {
  const double rad = 3.14159265358979323846 / 180.0;
  const double a = std::sin((lat2 - lat1) * rad / 2);
  const double b = std::sin((lon2 - lon1) * rad / 2);
  const double h =
      a * a + std::cos(lat1 * rad) * std::cos(lat2 * rad) * b * b;
  return 2 * 6371000.0 * std::asin(std::sqrt(h < 1 ? h : 1));
}

bool parseGnssInfo(const std::string& text, Fix* fix) {
  *fix = Fix();
  // The number of satellite columns differs between modem versions, so count
  // from the N/S letter instead of from the start.
  size_t ns = 0;
  for (size_t i = 2; i <= 8; ++i) {
    const std::string f = field(text, i);
    if (f == "N" || f == "S") {
      ns = i;
      break;
    }
  }
  if (ns < 3) return false;

  const std::string ew = field(text, ns + 2);
  const std::string date = field(text, ns + 3);  // ddmmyy
  const std::string time = field(text, ns + 4);  // hhmmss.ss
  if (ew != "E" && ew != "W") return false;

  int d, mo, y, h, mi, s;
  if (!digits(date, 0, &d) || !digits(date, 2, &mo) || !digits(date, 4, &y) ||
      !digits(time, 0, &h) || !digits(time, 2, &mi) || !digits(time, 4, &s) ||
      d < 1 || d > 31 || mo < 1 || mo > 12 || h > 23 || mi > 59 || s > 60) {
    return false;
  }

  fix->mode = static_cast<int>(toInt(field(text, 0), 0));
  for (size_t i = 1; i + 1 < ns; ++i) {
    fix->satellites += static_cast<int>(toInt(field(text, i), 0));
  }
  fix->lat = degrees(number(field(text, ns - 1)), 90.0);
  fix->lon = degrees(number(field(text, ns + 1)), 180.0);
  if (field(text, ns) == "S") fix->lat = -fix->lat;
  if (ew == "W") fix->lon = -fix->lon;
  fix->time = unixTime(2000 + y, mo, d, h, mi, s);
  fix->speedKmh = static_cast<float>(number(field(text, ns + 6)) * 1.852);
  fix->heading = static_cast<float>(number(field(text, ns + 7)));
  const std::string hdop = field(text, ns + 9);
  if (!hdop.empty()) fix->hdop = static_cast<float>(number(hdop));
  fix->valid = fix->mode >= 2 && std::fabs(fix->lat) <= 90 &&
               std::fabs(fix->lon) <= 180 && !(fix->lat == 0 && fix->lon == 0);
  return fix->valid;
}

bool FixFilter::accept(const Fix& fix) {
  if (!fix.valid || fix.hdop > limits_.maxHdop ||
      fix.satellites < limits_.minSatellites ||
      fix.speedKmh > limits_.maxSpeedKmh) {
    return false;
  }
  if (last_.valid) {
    // Same second again means the receiver has stopped updating.
    if (fix.time == last_.time) return false;
    const double metres = distanceMetres(last_.lat, last_.lon, fix.lat, fix.lon);
    const double seconds = static_cast<double>(fix.time - last_.time);
    const bool backwards = seconds < 0;
    const bool impossible =
        metres > 100 && metres / seconds * 3.6 > limits_.maxSpeedKmh;
    if ((backwards || impossible) && ++jumps_ < limits_.maxRejectedJumps) {
      return false;
    }
  }
  jumps_ = 0;
  last_ = fix;
  return true;
}

}  // namespace buslink
