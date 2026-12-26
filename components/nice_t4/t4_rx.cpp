#include "t4_rx.h"

namespace esphome {
namespace nice_t4 {

bool T4Rx::feed(uint8_t b, uint32_t now_ms) {
  this->last_ms_ = now_ms;
  if (this->n_ == 0) {
    if (b != SYNC)
      return false;  // break (00) и шум
  }
  if (this->n_ >= sizeof(this->buf_))
    this->drop_to_next_sync();
  this->buf_[this->n_++] = b;
  return this->process();
}

void T4Rx::idle(uint32_t now_ms) {
  if (this->n_ > 0 && static_cast<uint32_t>(now_ms - this->last_ms_) > this->byte_timeout_ms_) {
    this->stats_.timeouts++;
    this->n_ = 0;
  }
}

bool T4Rx::next() { return this->process(); }

bool T4Rx::process() {
  for (;;) {
    if (this->n_ < 2)
      return false;
    const uint8_t size = this->buf_[1];
    if (size < MIN_BODY || size > MAX_BODY) {
      this->stats_.bad_frame++;
      this->drop_to_next_sync();
      continue;
    }
    const size_t total = static_cast<size_t>(size) + 3;
    if (this->n_ < total)
      return false;
    const ParseError e = decode(this->buf_, total, this->frame_);
    if (e == ParseError::OK) {
      this->stats_.frames++;
      memmove(this->buf_, this->buf_ + total, this->n_ - total);
      this->n_ -= total;
      return true;
    }
    if (e == ParseError::BAD_CRC1 || e == ParseError::BAD_CRC2)
      this->stats_.bad_crc++;
    else
      this->stats_.bad_frame++;
    this->drop_to_next_sync();
  }
}

void T4Rx::drop_to_next_sync() {
  size_t i = 1;
  while (i < this->n_ && this->buf_[i] != SYNC)
    i++;
  memmove(this->buf_, this->buf_ + i, this->n_ - i);
  this->n_ -= i;
  this->stats_.resyncs++;
}

}  // namespace nice_t4
}  // namespace esphome
