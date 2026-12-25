// Text built without the heap, the locale or a lock, for code that runs while the process is crashing.
#pragma once

#include <cstddef>
#include <cstdint>

namespace ssf2t {

class CrashWriter {
 public:
  CrashWriter(char* buffer, size_t size) : buffer_(buffer), size_(size) {}

  void Char(char value) {
    if (used_ + 1 < size_) {
      buffer_[used_] = value;
      ++used_;
    }
  }

  void Text(const char* text) {
    while (*text != '\0') {
      Char(*text++);
    }
  }

  void Hex(uint64_t value, int digits) {
    Char('0');
    Char('x');
    for (int digit = digits - 1; digit >= 0; --digit) {
      Char("0123456789ABCDEF"[(value >> (digit * 4)) & 0xF]);
    }
  }

  void Dec(uint64_t value) {
    char digits[20];
    int count = 0;
    do {
      digits[count++] = char('0' + value % 10);
      value /= 10;
    } while (value != 0);
    while (count > 0) {
      Char(digits[--count]);
    }
  }

  void DecPadded(uint64_t value, int width) {
    char digits[20];
    int count = 0;
    do {
      digits[count++] = char('0' + value % 10);
      value /= 10;
    } while (value != 0);
    for (int pad = count; pad < width; ++pad) {
      Char('0');
    }
    while (count > 0) {
      Char(digits[--count]);
    }
  }

  void Duration(uint64_t milliseconds) {
    const uint64_t seconds = milliseconds / 1000;
    DecPadded(seconds / 3600, 2);
    Char(':');
    DecPadded((seconds / 60) % 60, 2);
    Char(':');
    DecPadded(seconds % 60, 2);
  }

  size_t Finish() {
    if (size_ > 0) {
      buffer_[used_] = '\0';
    }
    return used_;
  }

 private:
  char* buffer_;
  size_t size_;
  size_t used_ = 0;
};

}  // namespace ssf2t
