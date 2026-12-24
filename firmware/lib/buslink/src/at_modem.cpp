#include "at_modem.h"

#include <cstdlib>
#include <cstring>

namespace buslink {

namespace {
constexpr size_t kMaxLine = 512;
constexpr size_t kMaxLines = 48;
constexpr size_t kMaxMessage = 4096;

bool startsWith(const std::string& s, const char* prefix) {
  return s.compare(0, std::strlen(prefix), prefix) == 0;
}
}  // namespace

std::string field(const std::string& csv, size_t index) {
  std::string out;
  size_t at = 0;
  bool quoted = false;
  for (char c : csv) {
    if (c == '"') {
      quoted = !quoted;
    } else if (c == ',' && !quoted) {
      if (at == index) return out;
      ++at;
    } else if (at == index) {
      out += c;
    }
  }
  return at == index ? out : std::string();
}

size_t fieldCount(const std::string& csv) {
  if (csv.empty()) return 0;
  size_t n = 1;
  bool quoted = false;
  for (char c : csv) {
    if (c == '"') quoted = !quoted;
    if (c == ',' && !quoted) ++n;
  }
  return n;
}

long toInt(const std::string& text, long fallback) {
  const char* s = text.c_str();
  while (*s == ' ') ++s;
  char* end = nullptr;
  long v = std::strtol(s, &end, 10);
  if (end == s) return fallback;
  while (*end == ' ') ++end;
  return *end == '\0' ? v : fallback;
}

void AtModem::trace(bool sent, const std::string& text) {
  if (!onTrace) return;
  // These carry the broker password or the unit's key.
  for (const char* secret : {"AT+CMQTTCONNECT=", "+CMQTTCONNECT: 0,\"",
                             "AT+HTTPPARA=\"USERDATA\""}) {
    if (startsWith(text, secret)) {
      onTrace(sent, std::string(secret) + "...");
      return;
    }
  }
  onTrace(sent, text);
}

void AtModem::send(const std::string& text) {
  trace(true, text);
  const std::string out = text + "\r";
  port_.write(reinterpret_cast<const uint8_t*>(out.data()), out.size());
}

void AtModem::poll() {
  // Bounded so that a modem that never stops talking can't hold the caller.
  for (int i = 0; i < 4096; ++i) {
    const int c = port_.read();
    if (c < 0) return;
    feed(static_cast<uint8_t>(c));
  }
}

void AtModem::feed(uint8_t c) {
  if (raw_ != Raw::None) {
    if (raw_ == Raw::Http) {
      ++httpGot_;
      if (httpSink_ && !httpFailed_ && !httpSink_(&c, 1)) httpFailed_ = true;
    } else {
      std::string& target = raw_ == Raw::Topic ? rxTopic_ : rxPayload_;
      if (target.size() < kMaxMessage) {
        target += static_cast<char>(c);
      } else {
        rxTooBig_ = true;
      }
    }
    if (--rawLeft_ == 0) raw_ = Raw::None;
    return;
  }

  if (c == '\n' || c == '\r') {
    if (!buffer_.empty()) {
      std::string line;
      line.swap(buffer_);
      handleLine(line);
    }
    // Raw bytes start after the full CR LF that ends their header line.
    if (c == '\n' && armed_ != Raw::None) {
      raw_ = armed_;
      armed_ = Raw::None;
    }
    return;
  }
  if (c == 0) return;
  if (buffer_.size() < kMaxLine) buffer_ += static_cast<char>(c);
  if (wantPrompt_ && buffer_ == ">") {
    buffer_.clear();
    wantPrompt_ = false;
    lines_.push_back(">");
  }
}

void AtModem::noteRestart() {
  sawRestart = true;
  sawMqttLost = true;
  echoOff = false;
  ++restartCount;
}

void AtModem::handleLine(const std::string& line) {
  auto arm = [this](Raw kind, long length) {
    if (length > 0) {
      armed_ = kind;
      rawLeft_ = static_cast<size_t>(length);
    }
  };

  if (startsWith(line, "+CMQTTRXSTART:")) {
    rxTopic_.clear();
    rxPayload_.clear();
    rxTooBig_ = false;
    return;
  }
  if (startsWith(line, "+CMQTTRXTOPIC:")) {
    arm(Raw::Topic, toInt(field(line, 1), 0));
    return;
  }
  if (startsWith(line, "+CMQTTRXPAYLOAD:")) {
    arm(Raw::Payload, toInt(field(line, 1), 0));
    return;
  }
  if (startsWith(line, "+CMQTTRXEND:")) {
    trace(false, "[message on " + rxTopic_ + ", " +
                     std::to_string(rxPayload_.size()) + " bytes]");
    if (!rxTooBig_ && onMessage) onMessage(rxTopic_, rxPayload_);
    return;
  }
  if (httpSink_ && startsWith(line, "+HTTPREAD: ")) {
    const long n = toInt(line.substr(11), -1);
    if (n > 0) {
      arm(Raw::Http, n);
      return;
    }
  }

  trace(false, line);
  if (startsWith(line, "+CMQTTCONNLOST:") || startsWith(line, "+CMQTTNONET")) {
    sawMqttLost = true;
    return;
  }
  if (line == "*ATREADY: 1" || line == "RDY") {
    noteRestart();
    return;
  }
  if (startsWith(line, "AT")) {  // echo of our own command
    if (echoOff) noteRestart();
    return;
  }
  lines_.push_back(line);
  if (lines_.size() > kMaxLines) lines_.pop_front();
}

At AtModem::command(const std::string& text, uint32_t timeoutMs) {
  poll();
  lines_.clear();
  send("AT" + text);
  const uint32_t start = port_.millis();
  for (;;) {
    poll();
    for (auto it = lines_.begin(); it != lines_.end(); ++it) {
      const bool ok = *it == "OK";
      if (ok || *it == "ERROR" || startsWith(*it, "+CME ERROR") ||
          startsWith(*it, "+CMS ERROR")) {
        lines_.erase(it);
        return ok ? At::Ok : At::Error;
      }
    }
    if (port_.millis() - start >= timeoutMs) return At::Timeout;
    port_.idle();
  }
}

At AtModem::commandWithData(const std::string& text, const std::string& data,
                            const char* prompt, uint32_t timeoutMs) {
  poll();
  lines_.clear();
  wantPrompt_ = std::strcmp(prompt, ">") == 0;
  send("AT" + text);
  const uint32_t start = port_.millis();
  bool sent = false;
  for (;;) {
    poll();
    for (auto it = lines_.begin(); it != lines_.end();) {
      if (!sent && *it == prompt) {
        // The manual limits each packet to 3072 bytes; small blocks also keep
        // the modem's receive buffer from overflowing without flow control.
        for (size_t at = 0; at < data.size(); at += 256) {
          const size_t n = data.size() - at < 256 ? data.size() - at : 256;
          port_.write(reinterpret_cast<const uint8_t*>(data.data()) + at, n);
          port_.idle();
        }
        sent = true;
        it = lines_.erase(it);
        continue;
      }
      if (*it == "ERROR" || startsWith(*it, "+CME ERROR")) {
        wantPrompt_ = false;
        return At::Error;
      }
      if (sent && *it == "OK") {
        lines_.erase(it);
        return At::Ok;
      }
      ++it;
    }
    if (port_.millis() - start >= timeoutMs) {
      wantPrompt_ = false;
      return At::Timeout;
    }
    port_.idle();
  }
}

bool AtModem::waitLine(const std::string& prefix, uint32_t timeoutMs,
                       std::string* line) {
  const uint32_t start = port_.millis();
  for (;;) {
    poll();
    for (auto it = lines_.begin(); it != lines_.end(); ++it) {
      if (startsWith(*it, prefix.c_str())) {
        if (line) *line = *it;
        lines_.erase(it);
        return true;
      }
    }
    if (port_.millis() - start >= timeoutMs) return false;
    port_.idle();
  }
}

bool AtModem::query(const std::string& text, const std::string& prefix,
                    std::string* value, uint32_t timeoutMs) {
  if (command(text, timeoutMs) != At::Ok) return false;
  std::string line;
  if (!waitLine(prefix, 0, &line)) return false;
  size_t from = prefix.size();
  while (from < line.size() && line[from] == ' ') ++from;
  *value = line.substr(from);
  return true;
}

bool AtModem::httpRead(size_t offset, size_t size,
                       const std::function<bool(const uint8_t*, size_t)>& sink,
                       size_t* received, uint32_t timeoutMs) {
  httpSink_ = sink;
  httpFailed_ = false;
  httpGot_ = 0;
  bool done = command("+HTTPREAD=" + std::to_string(offset) + "," +
                          std::to_string(size),
                      timeoutMs) == At::Ok;
  // "+HTTPREAD: 0" closes the data.
  done = done && waitLine("+HTTPREAD: 0", timeoutMs);
  httpSink_ = nullptr;
  if (!done) {  // bytes went missing: stop waiting for them
    armed_ = raw_ = Raw::None;
    rawLeft_ = 0;
    buffer_.clear();
  }
  *received = httpGot_;
  return done && !httpFailed_;
}

}  // namespace buslink
