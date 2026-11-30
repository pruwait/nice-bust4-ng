#pragma once
// Политика опроса состояния: не опрашивать во время движения и сразу после событий, не засыпать журнал
// предупреждениями при неответе. Без зависимостей от ESPHome.
#include "t4_types.h"

namespace esphome {
namespace nice_t4 {

class PollPolicy {
 public:
  static const uint32_t kFirstDelayMs = 2000;
  static const uint32_t kQuietMs = 3000;        // после события привод опрашивать не нужно
  static const uint32_t kAfterCommandMs = 10000;  // после команды привод ещё не двигается и на запросы не отвечает
  static const uint32_t kMovingMaxMs = 90000;   // движение дольше: считаем, что событие конца потеряно

  void configure(uint32_t interval_ms) { interval_ms_ = interval_ms; }
  void reset(uint32_t now_ms) {
    next_due_ = now_ms + kFirstDelayMs;
    failures_ = 0;
  }
  // state_age_ms: сколько времени состояние не менялось; since_event_ms: сколько прошло с последнего события.
  bool due(uint32_t now_ms, GateState s, uint32_t state_age_ms, uint32_t since_event_ms) const;
  void on_sent(uint32_t now_ms);  // планирует следующий опрос (после неудач интервал растёт до x4)
  void on_command(uint32_t now_ms) {
    hold_until_ = now_ms + kAfterCommandMs;
    hold_ = true;
  }
  void on_success() { failures_ = 0; }
  bool on_failure();              // true: пора вывести предупреждение (на 3-й неудаче, затем каждая 10-я)
  uint8_t failures() const { return failures_; }

 private:
  uint32_t interval_ms_ = 15000;
  uint32_t next_due_ = 0;
  uint32_t hold_until_ = 0;
  bool hold_ = false;
  uint8_t failures_ = 0;
};

}  // namespace nice_t4
}  // namespace esphome
