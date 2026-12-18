#pragma once

#include <stddef.h>
#include <stdint.h>

namespace psxpsu {

// Single-threaded byte FIFO. A push into a full ring drops the byte and counts it.
template <size_t N>
class Ring {
  static_assert(N && (N & (N - 1)) == 0, "N must be a power of two");

 public:
  size_t size() const { return head_ - tail_; }
  size_t free() const { return N - size(); }
  bool empty() const { return head_ == tail_; }
  uint32_t dropped() const { return dropped_; }

  size_t push(const uint8_t* p, size_t n) {
    size_t i = 0;
    for (; i < n && size() < N; i++) buf_[head_++ & (N - 1)] = p[i];
    dropped_ += n - i;
    return i;
  }
  // Contiguous readable span starting at the tail.
  size_t peek(const uint8_t** p) const {
    size_t t = tail_ & (N - 1);
    size_t n = size();
    if (n > N - t) n = N - t;
    *p = buf_ + t;
    return n;
  }
  void consume(size_t n) { tail_ += n < size() ? n : size(); }
  void clear() { tail_ = head_; }

 private:
  uint8_t buf_[N];
  size_t head_ = 0;
  size_t tail_ = 0;
  uint32_t dropped_ = 0;
};

}  // namespace psxpsu
