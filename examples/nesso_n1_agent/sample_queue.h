// The onboard queue, between the sampler task, which reads the IMU on time
// whatever the network does, and the publisher task, which can block for a
// second or more when WiFi loses packets (TCP then waits out its
// retransmission timeout). One producer, one consumer: samples are copied in
// and out under a spinlock, so neither task ever holds a pointer into it.
#pragma once

#include "telemetry.h"

struct QueuedSample {
  SensorSample s;
  uint32_t ms;  // millis() when read: the time the message carries
  uint32_t seq; // 400 Hz mode: the FIFO sample's index, lost ones counted
  bool batch;   // read in 400 Hz mode: goes out several per message
};

class SampleQueue {
public:
  struct Stats {
    uint32_t queued, peak, dropped; // now, most since resize, lost
  };

  /// Empties the queue and makes room for `cap` (>= 1) samples. False, with
  /// the queue unchanged, when that much memory is not free.
  bool resize(size_t cap) {
    auto *buf = static_cast<QueuedSample *>(malloc(cap * sizeof(QueuedSample)));
    if (!buf)
      return false;
    portENTER_CRITICAL(&_mux);
    QueuedSample *old = _buf;
    _buf = buf;
    _cap = cap;
    _removed += _count; // a peek() from before this now pops nothing
    _sending = _removed;
    _head = _count = _peak = _dropped = 0;
    portEXIT_CRITICAL(&_mux);
    free(old);
    return true;
  }

  /// Appends; when full, the oldest sample makes room. It counts as dropped
  /// unless it is the one being sent (peeked, not yet popped or unpeeked).
  void push(const QueuedSample &q) {
    portENTER_CRITICAL(&_mux);
    if (_cap) {
      if (_count == _cap) {
        if (int32_t(_removed - _sending) >= 0)
          ++_dropped;
        _head = (_head + 1) % _cap;
        --_count;
        ++_removed;
      }
      _buf[(_head + _count) % _cap] = q;
      if (++_count > _peak)
        _peak = _count;
    }
    portEXIT_CRITICAL(&_mux);
  }

  /// Copies up to `max` of the oldest samples, leaving them queued but
  /// marked as being sent; `first` names them for pop().
  size_t peek(QueuedSample *out, size_t max, uint32_t &first) {
    portENTER_CRITICAL(&_mux);
    const size_t n = _count < max ? _count : max;
    for (size_t i = 0; i < n; ++i)
      out[i] = _buf[(_head + i) % _cap];
    first = _removed;
    _sending = first + n;
    portEXIT_CRITICAL(&_mux);
    return n;
  }

  /// The send failed: what peek() returned counts as dropped again if pushed
  /// out, as it will not be delivered unless it is still here for a retry.
  void unpeek() {
    portENTER_CRITICAL(&_mux);
    _sending = _removed;
    portEXIT_CRITICAL(&_mux);
  }

  /// Removes `n` samples peeked as `first`, less any that push() dropped or
  /// resize() discarded since.
  void pop(uint32_t first, size_t n) {
    portENTER_CRITICAL(&_mux);
    const int32_t left = int32_t(first + n - _removed);
    if (left > 0) {
      const size_t k = size_t(left) < _count ? size_t(left) : _count;
      _head = (_head + k) % _cap;
      _count -= k;
      _removed += k;
    }
    portEXIT_CRITICAL(&_mux);
  }

  /// Samples lost before they reached the queue (the IMU's FIFO overflowed).
  void add_dropped(uint32_t n) {
    portENTER_CRITICAL(&_mux);
    _dropped += n;
    portEXIT_CRITICAL(&_mux);
  }

  Stats stats() const {
    portENTER_CRITICAL(&_mux);
    const Stats s = {uint32_t(_count), uint32_t(_peak), _dropped};
    portEXIT_CRITICAL(&_mux);
    return s;
  }

private:
  mutable portMUX_TYPE _mux = portMUX_INITIALIZER_UNLOCKED;
  QueuedSample *_buf = nullptr;
  size_t _cap = 0, _head = 0, _count = 0, _peak = 0;
  uint32_t _removed = 0; // samples ever taken off the head: names peeks
  uint32_t _sending = 0; // end of what the publisher is sending
  uint32_t _dropped = 0;
};
