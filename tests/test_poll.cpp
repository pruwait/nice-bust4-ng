#include "test_util.h"
#include "t4_poll.h"

TEST(poll_waits_first_delay_then_interval) {
  PollPolicy p;
  p.configure(15000);
  p.reset(1000);
  CHECK(!p.due(2000, GateState::CLOSED, 100000, 100000));  // до первой задержки
  CHECK(p.due(3000, GateState::CLOSED, 100000, 100000));
  p.on_sent(3000);
  CHECK(!p.due(17999, GateState::CLOSED, 100000, 100000));
  CHECK(p.due(18000, GateState::CLOSED, 100000, 100000));
}

TEST(poll_skips_moving_and_recent_events) {
  PollPolicy p;
  p.configure(15000);
  p.reset(0);
  CHECK(!p.due(50000, GateState::OPENING, 5000, 100000));  // ворота движутся
  CHECK(!p.due(50000, GateState::CLOSING, 5000, 100000));
  CHECK(p.due(50000, GateState::CLOSING, PollPolicy::MOVING_MAX_MS, 100000));  // событие конца потеряно
  CHECK(!p.due(50000, GateState::CLOSED, 100000, 1000));                       // событие было только что
  CHECK(p.due(50000, GateState::CLOSED, 100000, PollPolicy::QUIET_MS));
}

TEST(poll_disabled_with_zero_interval) {
  PollPolicy p;
  p.configure(0);
  p.reset(0);
  CHECK(!p.due(1000000, GateState::CLOSED, 100000, 100000));
}

TEST(poll_failures_back_off_and_warn_rarely) {
  PollPolicy p;
  p.configure(10000);
  p.reset(0);
  CHECK(!p.on_failure());  // 1
  p.on_sent(0);
  CHECK(!p.due(19999, GateState::CLOSED, 99999, 99999));
  CHECK(p.due(20000, GateState::CLOSED, 99999, 99999));  // x2
  CHECK(!p.on_failure());                                // 2
  CHECK(p.on_failure());                                 // 3: первое предупреждение
  p.on_sent(0);
  CHECK(!p.due(39999, GateState::CLOSED, 99999, 99999));
  CHECK(p.due(40000, GateState::CLOSED, 99999, 99999));  // x4
  int warns = 0;
  for (int i = 0; i < 20; i++)
    if (p.on_failure())
      warns++;
  CHECK_EQ(warns, 2);  // на 13-й и 23-й неудаче
  p.on_success();
  CHECK_EQ(p.failures(), 0);
  p.on_sent(0);
  CHECK(p.due(10000, GateState::CLOSED, 99999, 99999));
}

TEST(poll_holds_off_after_command) {
  PollPolicy p;
  p.configure(15000);
  p.reset(0);
  p.on_command(100000);
  CHECK(!p.due(100000, GateState::CLOSED, 99999, 99999));
  CHECK(!p.due(100000 + PollPolicy::AFTER_COMMAND_MS - 1, GateState::CLOSED, 99999,
               99999));  // привод ещё готовится к движению
  CHECK(p.due(100000 + PollPolicy::AFTER_COMMAND_MS, GateState::CLOSED, 99999, 99999));
}
