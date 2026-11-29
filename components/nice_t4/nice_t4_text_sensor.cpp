#include "esphome/core/defines.h"

#ifdef USE_TEXT_SENSOR

#include "nice_t4_text_sensor.h"

#include "esphome/core/log.h"

namespace esphome {
namespace nice_t4 {

static const char *const TAG = "nice_t4.text_sensor";

static const char *or_unknown(const char *s) { return s[0] ? s : "unknown"; }

void NiceT4TextSensor::setup() {
  hub_->add_listener(this);
  if (type_ == TextType::STATUS) this->publish_state(gate_state_name(hub_->gate_state()));
  if (type_ == TextType::DISCOVERY) this->publish_state(hub_->discovery_enabled() ? "searching" : "disabled");
  if (hub_->discovery_ready()) this->on_discovery(true, hub_->device_info());
}

void NiceT4TextSensor::dump_config() {
  LOG_TEXT_SENSOR("", "Nice T4 Text Sensor", this);
  ESP_LOGCONFIG(TAG, "  Тип: %u", static_cast<unsigned>(type_));
}

void NiceT4TextSensor::on_gate_state(GateState s) {
  if (type_ == TextType::STATUS) this->publish_state(gate_state_name(s));
}

void NiceT4TextSensor::on_event(const Frame &f) {
  if (type_ != TextType::LAST_EVENT) return;
  uint8_t buf[kMaxFrame];
  const size_t n = encode(f, buf, sizeof(buf));
  char hex[kMaxFrame * 3 + 1];
  format_hex(buf, n, hex, sizeof(hex));
  this->publish_state(hex);
}

void NiceT4TextSensor::on_discovery(bool ready, const DeviceInfo &info) {
  if (type_ == TextType::DISCOVERY) {
    this->publish_state(ready ? "ready" : "failed");
    return;
  }
  if (!ready) return;
  switch (type_) {
    case TextType::MODEL_NAME: this->publish_state(or_unknown(info.product[0] ? info.product : info.description)); break;
    case TextType::FW_VERSION: this->publish_state(or_unknown(info.firmware)); break;
    case TextType::MANUFACTURER: this->publish_state(or_unknown(info.manufacturer)); break;
    case TextType::AUTOMATION_TYPE: this->publish_state(automation_type_name(info.type)); break;
    case TextType::MENU_JSON: {
      char js[256];  // предел состояния в Home Assistant: 255 символов
      format_menu_json(info, js, sizeof(js));
      this->publish_state(js);
      break;
    }
    default: break;
  }
}

}  // namespace nice_t4
}  // namespace esphome

#endif  // USE_TEXT_SENSOR
