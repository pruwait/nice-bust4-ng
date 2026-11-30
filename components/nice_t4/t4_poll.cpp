#include "t4_poll.h"

namespace esphome {
namespace nice_t4 {

bool PollPolicy::due(uint32_t now_ms, GateState s, uint32_t state_age_ms, uint32_t since_event_ms) const {
  if (interval_ms_ == 0) return false;
  if (hold_ && static_cast<int32_t>(now_ms - hold_until_) < 0) return false;
  if (static_cast<int32_t>(now_ms - next_due_) < 0) return false;
  const bool moving = s == GateState::OPENING || s == GateState::CLOSING;
  if (moving && state_age_ms < kMovingMaxMs) return false;
  return since_event_ms >= kQuietMs;
}

void PollPolicy::on_sent(uint32_t now_ms) {
  const uint32_t mult = failures_ >= 3 ? 4 : (failures_ >= 1 ? 2 : 1);
  next_due_ = now_ms + interval_ms_ * mult;
}

bool PollPolicy::on_failure() {
  if (failures_ < 255) failures_++;
  return failures_ == 3 || (failures_ > 3 && (failures_ - 3) % 10 == 0);
}

}  // namespace nice_t4
}  // namespace esphome
