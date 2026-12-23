#pragma once
#include "esphome/core/defines.h"

// Платформа компилируется только если соответствующий компонент ESPHome подключён в yaml:
// иначе его заголовков нет в сборке.
#ifdef USE_TEXT_SENSOR

#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/core/component.h"

#include "nice_t4_hub.h"

namespace esphome {
namespace nice_t4 {

enum class TextType : uint8_t {
  STATUS = 0,
  LAST_EVENT = 1,
  MODEL_NAME = 2,
  FW_VERSION = 3,
  MANUFACTURER = 4,
  AUTOMATION_TYPE = 5,
  MENU_JSON = 6,
  DISCOVERY = 7,
};

class NiceT4TextSensor final : public text_sensor::TextSensor, public Component, public HubListener {
 public:
  NiceT4TextSensor(NiceT4Hub *hub, uint8_t type) : hub_(hub), type_(static_cast<TextType>(type)) {}
  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }
  void on_gate_state(GateState s) override;
  void on_event(const Frame &f) override;
  void on_discovery(bool ready, const DeviceInfo &info) override;

 protected:
  NiceT4Hub *hub_;
  TextType type_;
};

}  // namespace nice_t4
}  // namespace esphome

#endif  // USE_TEXT_SENSOR
