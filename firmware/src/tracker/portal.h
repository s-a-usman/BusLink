// The setup page an installer opens by phone over the unit's own WiFi.
//
// It runs while the modem code is waiting, so it only collects what was typed
// and shows progress. The main loop does the work.
#pragma once
#include <DNSServer.h>
#include <WebServer.h>

#include <memory>
#include <string>

#include "ota.h"
#include "signed_file.h"

struct SetupRequest {
  std::string deviceId, code, server, apn;
};

struct SetupProgress {
  bool working = false;
  std::string message;  // what is happening, or what went wrong
  bool signal = false, gps = false, server = false;
};

class Portal {
 public:
  void open(const std::string& name, const std::string& password);
  void close();
  bool isOpen() const { return open_; }
  void poll();
  // True once for each form sent; the main loop then acts on it.
  bool takeRequest(SetupRequest* out);
  bool restartNeeded() const { return restart_; }
  uint32_t lastUse() const { return lastUse_; }

  SetupProgress progress;
  std::string deviceId, server, apn;  // shown in the form

 private:
  void page();
  void status();
  void submit();
  void uploadPart();
  void uploadDone();

  WebServer web_{80};
  DNSServer dns_;
  bool open_ = false, routes_ = false, restart_ = false, waiting_ = false;
  uint32_t lastUse_ = 0;
  SetupRequest request_;
  std::unique_ptr<OtaWriter> writer_;
  std::unique_ptr<buslink::SignedFile> file_;
  std::string uploadError_;
};
