// Saved reports in flash, oldest first, for when there is no signal.
//
// Each file holds up to one flash block of fixed-size records with a checksum.
// A read position is kept in its own file. Losing power can at worst resend
// readings, and the server drops repeats.
#pragma once
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "report.h"

namespace buslink {

class RecordStore {
 public:
  RecordStore(std::string dir, size_t maxFiles = 150)
      : dir_(std::move(dir)), maxFiles_(maxFiles) {}

  bool begin();  // creates the folder and finds what was saved before
  bool append(const Reading& reading);
  // Reads up to `max` of the oldest readings without removing them.
  std::vector<Reading> peek(size_t max);
  // Removes what the last peek() returned, once the server has it.
  void acknowledge();
  bool empty() const { return files_.empty(); }
  size_t count() const;  // approximate: damaged records are included

  static constexpr size_t kRecordSize = 24;
  static constexpr size_t kPerFile = 170;

 private:
  std::string path(uint32_t file) const;
  void dropOldest();
  void saveCursor();

  std::string dir_;
  size_t maxFiles_;
  struct File {
    uint32_t number;
    size_t records;
  };
  std::deque<File> files_;
  bool writable_ = false;  // the newest file was started since power-up
  uint32_t next_ = 1;
  size_t readAt_ = 0;     // records already sent from the oldest file
  uint32_t peekFile_ = 0;  // where the last peek() ended
  size_t peekAt_ = 0;
};

}  // namespace buslink
