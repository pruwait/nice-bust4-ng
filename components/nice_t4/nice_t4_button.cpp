#include "esphome/core/defines.h"

#ifdef USE_BUTTON

#include "nice_t4_button.h"

#include "esphome/core/log.h"

namespace esphome {
namespace nice_t4 {

static const char *const TAG = "nice_t4.button";

void NiceT4Button::dump_config() {
  LOG_BUTTON("", "Nice T4 Button", this);
  if (action_ == 1) ESP_LOGCONFIG(TAG, "  Действие: повторить опрос привода");
  else if (action_ == 2) ESP_LOGCONFIG(TAG, "  Действие: сводка в журнал");
  else ESP_LOGCONFIG(TAG, "  Команда DEP: 0x%02X", command_);
}

void NiceT4Button::press_action() {
  if (action_ == 1) {
    hub_->rediscover();
  } else if (action_ == 2) {
    hub_->dump_diagnostics();
  } else if (!hub_->send_dep_cmd(command_)) {
    ESP_LOGW(TAG, "Команда 0x%02X не отправлена", command_);
  }
}

}  // namespace nice_t4
}  // namespace esphome

#endif  // USE_BUTTON
