#include "motion.h"

namespace buslink {

namespace {
constexpr float kMovingKmh = 5.0f;
constexpr double kMovedMetres = 60.0;  // more than GPS drift while parked
constexpr int64_t kStopSeconds = 90;   // longer than most traffic stops
constexpr int kFailuresBeforeReset = 5;
constexpr int kResetsBeforeRestart = 3;
constexpr uint32_t kMinute = 60000;
}  // namespace

bool Sampler::due(const Fix& fix, int ignition, const Settings& settings) {
  if (!haveAnchor_) {
    haveAnchor_ = true;
    anchorLat_ = fix.lat;
    anchorLon_ = fix.lon;
    slowSince_ = fix.time;
  }
  const bool fast = fix.speedKmh >= kMovingKmh;
  const bool moved =
      distanceMetres(anchorLat_, anchorLon_, fix.lat, fix.lon) > kMovedMetres;
  if (fast || moved) {
    anchorLat_ = fix.lat;
    anchorLon_ = fix.lon;
    slowSince_ = fix.time;
  }
  const bool was = moving_;
  if (fast || moved) {
    moving_ = true;
  } else if (ignition == 0 || fix.time - slowSince_ >= kStopSeconds) {
    moving_ = false;
  }
  const int interval = moving_ ? settings.moveSeconds : settings.parkSeconds;
  const bool record = lastTime_ == 0 || moving_ != was ||
                      fix.time - lastTime_ >= interval || fix.time < lastTime_;
  if (record) lastTime_ = fix.time;
  return record;
}

void Recovery::connected() {
  failures_ = 0;
  modemResets_ = 0;
  tried_ = false;
}

void Recovery::failed(uint32_t now) {
  ++failures_;
  lastTry_ = now;
  tried_ = true;
}

void Recovery::modemWasReset(uint32_t now) {
  failures_ = 0;
  ++modemResets_;
  lastReset_ = now;
  tried_ = false;
}

Recover Recovery::next(uint32_t now, bool registered) {
  if (modemResets_ >= kResetsBeforeRestart &&
      (failures_ >= kFailuresBeforeReset || now - lastReset_ > 60 * kMinute)) {
    return Recover::Restart;
  }
  if (!registered) {
    // 10, 20, then 40 minutes between resets while out of coverage.
    return now - lastReset_ > (10 * kMinute << modemResets_) ? Recover::ResetModem
                                                            : Recover::Wait;
  }
  if (failures_ >= kFailuresBeforeReset) return Recover::ResetModem;
  // 5, 10, 20, 40 seconds between tries.
  if (tried_ && now - lastTry_ < (5000u << (failures_ > 0 ? failures_ - 1 : 0))) {
    return Recover::Wait;
  }
  return Recover::Reconnect;
}

}  // namespace buslink
