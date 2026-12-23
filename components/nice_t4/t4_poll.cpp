#include "t4_poll.h"

namespace esphome {
namespace nice_t4 {

bool PollPolicy::due(uint32_t now_ms, GateState s, uint32_t state_age_ms, uint32_t since_event_ms) const {
  if (this->interval_ms_ == 0)
    return false;
  if (this->hold_ && static_cast<int32_t>(now_ms - this->hold_until_) < 0)
    return false;
  if (static_cast<int32_t>(now_ms - this->next_due_) < 0)
    return false;
  const bool moving = s == GateState::OPENING || s == GateState::CLOSING;
  if (moving && state_age_ms < MOVING_MAX_MS)
    return false;
  return since_event_ms >= QUIET_MS;
}

void PollPolicy::on_sent(uint32_t now_ms) {
  const uint32_t mult = this->failures_ >= 3 ? 4 : (this->failures_ >= 1 ? 2 : 1);
  this->next_due_ = now_ms + this->interval_ms_ * mult;
}

bool PollPolicy::on_failure() {
  if (this->failures_ < 255)
    this->failures_++;
  return this->failures_ == 3 || (this->failures_ > 3 && (this->failures_ - 3) % 10 == 0);
}

}  // namespace nice_t4
}  // namespace esphome
