#pragma once
#include "esphome/core/defines.h"

// Платформа компилируется только если соответствующий компонент ESPHome подключён в yaml:
// иначе его заголовков нет в сборке.
#ifdef USE_BUTTON

#include "esphome/components/button/button.h"
#include "esphome/core/component.h"

#include "nice_t4_hub.h"

namespace esphome {
namespace nice_t4 {

class NiceT4Button final : public button::Button, public Component {
 public:
  // action: 0 команда DEP, 1 повторить опрос привода, 2 сводка в журнал
  NiceT4Button(NiceT4Hub *hub, uint8_t command, uint8_t action) : hub_(hub), command_(command), action_(action) {}
  void dump_config() override;

 protected:
  void press_action() override;
  NiceT4Hub *hub_;
  uint8_t command_;
  uint8_t action_;
};

}  // namespace nice_t4
}  // namespace esphome

#endif  // USE_BUTTON
