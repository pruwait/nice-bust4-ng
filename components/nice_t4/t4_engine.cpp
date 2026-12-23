#include "t4_engine.h"

namespace esphome {
namespace nice_t4 {

T4Engine::T4Engine(Transport &tr, Address self) : tr_(tr), self_(self) {
  this->last_activity_ms_ = static_cast<uint32_t>(tr.now_ms() - this->bus_idle_ms_);  // первый кадр можно слать сразу
}

bool T4Engine::submit(const Frame &f, const RequestOptions &o, ResponseCb cb, void *ctx) {
  if (this->count_ >= QUEUE_SIZE)
    return false;
  Slot &s = this->slots_[(this->head_ + this->count_) % QUEUE_SIZE];
  s.frame = f;
  s.opt = o;
  if (f.is_dep()) {
    s.opt.expect_response = false;
    s.opt.multi_response = false;
    s.opt.retries = 0;
  }
  s.cb = cb;
  s.ctx = ctx;
  this->count_++;
  return true;
}

void T4Engine::finish(Result r, const Frame *resp) {
  const ResponseCb cb = this->slots_[this->head_].cb;
  void *ctx = this->slots_[this->head_].ctx;
  this->head_ = static_cast<uint8_t>((this->head_ + 1) % QUEUE_SIZE);
  this->count_--;
  this->state_ = State::IDLE;
  this->attempt_ = 0;
  this->got_response_ = false;
  if (cb)
    cb(ctx, r, resp);  // колбэк может вызвать submit()
}

void T4Engine::start_tx(uint32_t now) {
  Slot &s = this->slots_[this->head_];
  uint8_t buf[MAX_FRAME];
  const size_t n = encode(s.frame, buf, sizeof(buf));
  if (n == 0) {
    this->finish(Result::DROPPED, nullptr);
    return;
  }
  this->tr_.send_break();
  this->tr_.write(buf, n);
  now = this->tr_.now_ms();
  this->tx_ms_ = now;
  this->last_activity_ms_ = now;
  this->stats_.tx_frames++;
  if (this->tap_cb_)
    this->tap_cb_(this->tap_ctx_, s.frame, true);
  if (!s.opt.expect_response) {
    this->finish(Result::SENT, nullptr);
    return;
  }
  this->state_ = State::WAITING;
}

void T4Engine::on_frame(const Frame &f) {
  if (f.from == this->self_) {  // эхо собственной передачи
    this->stats_.echoes++;
    return;
  }
  if (this->tap_cb_)
    this->tap_cb_(this->tap_ctx_, f, false);
  if (this->state_ == State::WAITING) {
    Slot &s = this->slots_[this->head_];
    if (response_matches(s.frame, f, s.opt.any_run)) {
      this->stats_.responses++;
      if (s.opt.multi_response) {
        this->got_response_ = true;
        if (s.cb)
          s.cb(s.ctx, Result::RESPONSE, &f);
      } else {
        this->finish(Result::RESPONSE, &f);
      }
      return;
    }
  }
  this->stats_.events++;
  if (this->ev_cb_)
    this->ev_cb_(this->ev_ctx_, f);
}

void T4Engine::loop() {
  uint32_t now = this->tr_.now_ms();
  int c;
  while ((c = this->tr_.read_byte()) >= 0) {
    this->last_activity_ms_ = now;
    if (this->rx_.feed(static_cast<uint8_t>(c), now)) {
      this->on_frame(this->rx_.frame());
      while (this->rx_.next())
        this->on_frame(this->rx_.frame());
    }
  }
  this->rx_.idle(now);  // в буфере UART пусто: недоставленный кадр без новых байтов отбрасывается
  if (this->state_ == State::WAITING && elapsed(now, this->tx_ms_) >= this->slots_[this->head_].opt.timeout_ms) {
    Slot &s = this->slots_[this->head_];
    if (s.opt.multi_response && this->got_response_) {
      this->finish(Result::WINDOW_END, nullptr);
    } else if (this->attempt_ < s.opt.retries) {
      this->attempt_++;
      this->stats_.tx_retries++;
      this->state_ = State::IDLE;  // повтор после паузы на шине
    } else {
      this->stats_.tx_timeouts++;
      this->finish(Result::TIMEOUT, nullptr);
    }
  }
  if (this->state_ == State::IDLE && this->count_ > 0 && elapsed(now, this->last_activity_ms_) >= this->bus_idle_ms_)
    this->start_tx(now);
}

}  // namespace nice_t4
}  // namespace esphome
