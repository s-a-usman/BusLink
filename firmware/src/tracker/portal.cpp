#include "portal.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <WiFi.h>
#include <esp_task_wdt.h>

#include "a7672.h"
#include "report.h"
#include "server.h"

namespace {

const char kPage[] PROGMEM = R"HTML(<!doctype html><html lang="en"><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>BusLink setup</title>
<style>body{font:17px/1.5 system-ui,sans-serif;max-width:26rem;margin:0 auto;padding:1.5rem;color:#1c2430;background:#fff}
h1{font-size:1.5rem;margin:0 0 1rem}label{display:block;margin:1rem 0 .3rem;font-weight:600}
input{width:100%;box-sizing:border-box;font:inherit;padding:.7rem;border:1px solid #8a94a3;border-radius:8px}
button{width:100%;margin-top:1.3rem;padding:.8rem;font:inherit;font-weight:600;border:0;border-radius:8px;background:#14532d;color:#fff}
button:disabled{opacity:.5}#m{margin:1.2rem 0;min-height:1.5rem;font-weight:600}li{margin:.3rem 0}
details{margin-top:2rem;border-top:1px solid #d5dae1;padding-top:1rem}</style>
<h1>BusLink setup</h1>
<form id="f"><label for="id">Device ID</label><input id="id" name="id" maxlength="20" autocapitalize="characters" autocomplete="off" required>
<label for="code">One-time setup code</label><input id="code" name="code" maxlength="32" autocapitalize="off" autocomplete="off" required>
<details><summary>Server and network</summary><label for="server">Server address</label><input id="server" name="server" type="url" placeholder="https://">
<label for="apn">APN (blank chooses from the SIM)</label><input id="apn" name="apn" autocapitalize="off" autocomplete="off"></details>
<button id="b">Set up this unit</button></form>
<div id="m" role="status"></div><ul><li>Mobile signal: <b id="s1">checking</b><li>GPS position: <b id="s2">checking</b><li>Server connection: <b id="s3">checking</b></ul>
<details><summary>Install an update file</summary><form id="u"><label for="file">Signed update (.blupdate)</label><input id="file" type="file" required><button>Install update</button></form></details>
<script>
const $=i=>document.getElementById(i);let filled=false;
async function look(){try{const s=await(await fetch('/status')).json();
if(!filled){$('id').value=s.id;$('server').value=s.url;$('apn').value=s.apn;filled=true;if(!s.url)document.querySelector('details').open=true}
$('m').textContent=s.message;$('b').disabled=s.working;
$('s1').textContent=s.signal?'ready':'not yet';$('s2').textContent=s.gps?'ready':'not yet';$('s3').textContent=s.server?'ready':'not yet'}catch(e){}
setTimeout(look,2000)}
$('f').onsubmit=async e=>{e.preventDefault();$('b').disabled=true;
const r=await fetch('/setup',{method:'POST',body:new URLSearchParams(new FormData($('f')))});$('m').textContent=await r.text()};
$('u').onsubmit=async e=>{e.preventDefault();$('m').textContent='Sending the update. Keep this page open.';
const d=new FormData();d.append('file',$('file').files[0]);
try{const r=await fetch('/update',{method:'POST',body:d});$('m').textContent=await r.text()}catch(x){$('m').textContent='The connection dropped. Join the WiFi again and retry.'}};
look()</script></html>)HTML";

std::string clean(String s) {
  s.trim();
  return s.c_str();
}

}  // namespace

void Portal::open(const std::string& name, const std::string& password) {
  if (open_) return;
  WiFi.mode(WIFI_AP);
  WiFi.softAP(name.c_str(), password.c_str());
  // Send every name to this page, so phones offer to open it.
  dns_.start(53, "*", WiFi.softAPIP());
  if (!routes_) {
    routes_ = true;
    web_.on("/", HTTP_GET, [this] { page(); });
    web_.on("/status", HTTP_GET, [this] { status(); });
    web_.on("/setup", HTTP_POST, [this] { submit(); });
    web_.on("/update", HTTP_POST, [this] { uploadDone(); }, [this] { uploadPart(); });
    web_.onNotFound([this] {
      web_.sendHeader("Location", "http://" + WiFi.softAPIP().toString() + "/");
      web_.send(302, "text/plain", "");
    });
  }
  web_.begin();
  open_ = true;
  lastUse_ = millis();
}

void Portal::close() {
  if (!open_) return;
  web_.stop();
  dns_.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);
  open_ = false;
}

void Portal::poll() {
  if (!open_) return;
  dns_.processNextRequest();
  web_.handleClient();
}

void Portal::page() {
  lastUse_ = millis();
  web_.send_P(200, "text/html; charset=utf-8", kPage);
}

void Portal::status() {
  lastUse_ = millis();
  JsonDocument doc;
  doc["id"] = deviceId;
  doc["url"] = server.empty() ? std::string(BUSLINK_SERVER) : server;
  doc["apn"] = apn;
  doc["working"] = progress.working || waiting_;
  doc["message"] = progress.message;
  doc["signal"] = progress.signal;
  doc["gps"] = progress.gps;
  doc["server"] = progress.server;
  String out;
  serializeJson(doc, out);
  web_.sendHeader("Cache-Control", "no-store");
  web_.send(200, "application/json", out);
}

void Portal::submit() {
  lastUse_ = millis();
  SetupRequest r;
  String id = web_.arg("id");
  id.toUpperCase();
  r.deviceId = clean(id);
  r.code = clean(web_.arg("code"));
  r.server = clean(web_.arg("server"));
  r.apn = clean(web_.arg("apn"));
  while (!r.server.empty() && r.server.back() == '/') r.server.pop_back();

  const char* wrong = nullptr;
  if (progress.working || waiting_) wrong = "Setup is already running.";
  else if (!buslink::validDeviceId(r.deviceId)) wrong = "The device ID needs 3 to 20 letters, digits or hyphens.";
  else if (!buslink::validSetupCode(r.code)) wrong = "Check the setup code.";
  else if (r.server.rfind("https://", 0) != 0 || r.server.size() > 120 || !buslink::safeForAt(r.server)) wrong = "The server address must start with https://";
  else if (r.apn.size() > 60 || !buslink::safeForAt(r.apn)) wrong = "Check the APN.";
  if (wrong) {
    web_.send(400, "text/plain", wrong);
    return;
  }
  request_ = r;
  waiting_ = true;
  progress.message = "Starting...";
  web_.send(200, "text/plain", "Starting...");
}

bool Portal::takeRequest(SetupRequest* out) {
  if (!waiting_) return false;
  *out = request_;
  waiting_ = false;
  return true;
}

void Portal::uploadPart() {
  esp_task_wdt_reset();  // a whole upload arrives inside one call
  lastUse_ = millis();
  HTTPUpload& part = web_.upload();
  if (part.status == UPLOAD_FILE_START) {
    uploadError_.clear();
    writer_ = std::make_unique<OtaWriter>();
    file_ = std::make_unique<buslink::SignedFile>(
        [this](const uint8_t* d, size_t n) { return writer_->write(d, n); });
    if (!writer_->begin()) uploadError_ = writer_->error();
  } else if (part.status == UPLOAD_FILE_WRITE) {
    if (uploadError_.empty() && !file_->write(part.buf, part.currentSize)) {
      uploadError_ = writer_->error();
    }
  } else if (part.status == UPLOAD_FILE_END) {
    std::string signature;
    if (!uploadError_.empty()) return;
    if (!file_->finish(&signature)) {
      uploadError_ = "this isn't a signed BusLink update";
    } else if (!writer_->finish(signature)) {
      uploadError_ = writer_->error();
    } else {
      restart_ = true;
    }
  } else {
    uploadError_ = "the upload was interrupted";
  }
}

void Portal::uploadDone() {
  if (!file_ && uploadError_.empty()) uploadError_ = "no file was sent";
  file_.reset();
  writer_.reset();
  if (uploadError_.empty() && restart_) {
    web_.send(200, "text/plain", "Installed. The unit is restarting.");
  } else {
    web_.send(400, "text/plain", ("Not installed: " + uploadError_ + ".").c_str());
  }
}
