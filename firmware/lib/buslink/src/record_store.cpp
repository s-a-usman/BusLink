#include "record_store.h"

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace buslink {

namespace {

uint16_t crc16(const uint8_t* data, size_t len) {
  uint16_t crc = 0xffff;
  for (size_t i = 0; i < len; ++i) {
    crc ^= static_cast<uint16_t>(data[i]) << 8;
    for (int b = 0; b < 8; ++b) {
      crc = crc & 0x8000 ? static_cast<uint16_t>(crc << 1 ^ 0x1021)
                         : static_cast<uint16_t>(crc << 1);
    }
  }
  return crc;
}

template <typename T>
void put(uint8_t* at, T value) { std::memcpy(at, &value, sizeof value); }
template <typename T>
T get(const uint8_t* at) { T v; std::memcpy(&v, at, sizeof v); return v; }

void pack(const Reading& r, uint8_t* b) {
  std::memset(b, 0, RecordStore::kRecordSize);
  put<uint32_t>(b, static_cast<uint32_t>(r.time));
  put<int32_t>(b + 4, static_cast<int32_t>(std::lround(r.lat * 1e6)));
  put<int32_t>(b + 8, static_cast<int32_t>(std::lround(r.lon * 1e6)));
  put<uint16_t>(b + 12, static_cast<uint16_t>(std::lround(r.speedKmh * 10)));
  put<uint16_t>(b + 14, static_cast<uint16_t>(std::lround(r.heading * 10)));
  b[16] = static_cast<uint8_t>(std::min(r.satellites, 255));
  b[17] = static_cast<uint8_t>(r.csq);
  put<int8_t>(b + 18, static_cast<int8_t>(r.ignition));
  put<int8_t>(b + 19, static_cast<int8_t>(r.onBattery));
  b[20] = 1;  // record version
  put<uint16_t>(b + 22, crc16(b, 22));
}

bool unpack(const uint8_t* b, Reading* r) {
  if (get<uint16_t>(b + 22) != crc16(b, 22) || b[20] != 1) return false;
  r->time = get<uint32_t>(b);
  r->lat = get<int32_t>(b + 4) / 1e6;
  r->lon = get<int32_t>(b + 8) / 1e6;
  r->speedKmh = get<uint16_t>(b + 12) / 10.0f;
  r->heading = get<uint16_t>(b + 14) / 10.0f;
  r->satellites = b[16];
  r->csq = b[17];
  r->ignition = get<int8_t>(b + 18);
  r->onBattery = get<int8_t>(b + 19);
  return true;
}

}  // namespace

std::string RecordStore::path(uint32_t file) const {
  char name[16];
  snprintf(name, sizeof name, "/%08lx.q", static_cast<unsigned long>(file));
  return dir_ + name;
}

bool RecordStore::begin() {
  files_.clear();
  writable_ = false;
  readAt_ = 0;
  mkdir(dir_.c_str(), 0777);
  DIR* d = opendir(dir_.c_str());
  if (!d) return false;
  while (dirent* e = readdir(d)) {
    unsigned long number = 0;
    char tail = 0;
    if (std::strlen(e->d_name) == 10 &&
        sscanf(e->d_name, "%8lx.%c", &number, &tail) == 2 && tail == 'q') {
      struct stat st;
      const uint32_t n = static_cast<uint32_t>(number);
      const size_t size = stat(path(n).c_str(), &st) == 0 ? st.st_size : 0;
      files_.push_back({n, size / kRecordSize});
    }
  }
  closedir(d);
  std::sort(files_.begin(), files_.end(),
            [](const File& a, const File& b) { return a.number < b.number; });
  if (!files_.empty()) next_ = files_.back().number + 1;

  if (FILE* f = fopen((dir_ + "/cursor").c_str(), "rb")) {
    uint32_t cursor[2];
    if (fread(cursor, sizeof cursor, 1, f) == 1) {
      next_ = std::max(next_, cursor[0] + 1);
      if (!files_.empty() && files_.front().number == cursor[0]) readAt_ = cursor[1];
    }
    fclose(f);
  }
  while (!files_.empty() && readAt_ >= files_.front().records) dropOldest();
  return true;
}

void RecordStore::dropOldest() {
  unlink(path(files_.front().number).c_str());
  files_.pop_front();
  readAt_ = 0;
  if (files_.empty()) writable_ = false;
}

void RecordStore::saveCursor() {
  if (files_.empty()) return;
  if (FILE* f = fopen((dir_ + "/cursor").c_str(), "wb")) {
    const uint32_t cursor[2] = {files_.front().number, static_cast<uint32_t>(readAt_)};
    fwrite(cursor, sizeof cursor, 1, f);
    fclose(f);
  }
}

bool RecordStore::append(const Reading& reading) {
  // A new file after every start: a file cut short by a power loss would put
  // later records out of step.
  if (!writable_ || files_.back().records >= kPerFile) {
    while (files_.size() >= maxFiles_) dropOldest();
    files_.push_back({next_++, 0});
    writable_ = true;
  }
  uint8_t record[kRecordSize];
  pack(reading, record);
  FILE* f = fopen(path(files_.back().number).c_str(), "ab");
  bool ok = f && fwrite(record, sizeof record, 1, f) == 1;
  if (f && fclose(f) != 0) ok = false;
  if (ok) {
    ++files_.back().records;
  } else {
    if (files_.back().records == 0) files_.pop_back();
    writable_ = false;
  }
  return ok;
}

std::vector<Reading> RecordStore::peek(size_t max) {
  std::vector<Reading> out;
  peekFile_ = 0;
  size_t from = readAt_;
  for (const File& file : files_) {
    FILE* f = fopen(path(file.number).c_str(), "rb");
    size_t at = from;
    if (f && fseek(f, static_cast<long>(from * kRecordSize), SEEK_SET) == 0) {
      uint8_t record[kRecordSize];
      while (at < file.records && out.size() < max &&
             fread(record, sizeof record, 1, f) == 1) {
        Reading r;
        if (unpack(record, &r)) out.push_back(r);
        ++at;
      }
    }
    if (f) fclose(f);
    // An unreadable file is passed over so that it can't block the rest.
    if (out.size() < max) at = file.records;
    peekFile_ = file.number;
    peekAt_ = at;
    if (out.size() >= max) break;
    from = 0;
  }
  return out;
}

void RecordStore::acknowledge() {
  if (peekFile_ == 0) return;
  while (!files_.empty() && files_.front().number < peekFile_) dropOldest();
  if (!files_.empty() && files_.front().number == peekFile_) {
    readAt_ = peekAt_;
    if (readAt_ >= files_.front().records) {
      dropOldest();
    } else {
      saveCursor();
    }
  }
  peekFile_ = 0;
}

size_t RecordStore::count() const {
  size_t n = 0;
  for (const File& f : files_) n += f.records;
  return n - readAt_;
}

}  // namespace buslink
