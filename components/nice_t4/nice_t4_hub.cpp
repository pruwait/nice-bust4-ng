#include "nice_t4_hub.h"

#include "esphome/core/log.h"

namespace esphome {
namespace nice_t4 {

static const char *const TAG = "nice_t4";
static const uint32_t kDiscoveryDelayMs = 1500;  // даём шине и приводу устояться после включения

void NiceT4Hub::setup() {
  const uint32_t now = millis();
  transport_.set_parent(this->parent_);
  transport_.set_break_mode(break_mode_);
  engine_.set_self(self_);
  engine_.set_event_callback(&NiceT4Hub::on_event_cb, this);
  discovery_.set_self(self_);
  discovery_.set_listener(this);
  policy_.configure(status_poll_ms_);
  policy_.reset(now);
  start_discovery_at_ = now + kDiscoveryDelayMs;
  last_event_ms_ = now - PollPolicy::kQuietMs;
  state_changed_ms_ = now;
}

void NiceT4Hub::loop() {
  const uint32_t now = millis();
  engine_.loop();
  discovery_.loop(now);
  if (discover_ && !discovery_started_ && static_cast<int32_t>(now - start_discovery_at_) >= 0) {
    discovery_started_ = true;
    ESP_LOGD(TAG, "Опрос привода при включении (адрес %02X %02X)", target_.adr, target_.ept);
    discovery_.start(target_, now);
  }
  if (!discovery_.in_progress() && !poll_pending_ && engine_.queued() == 0 &&
      policy_.due(now, gate_state_, static_cast<uint32_t>(now - state_changed_ms_),
                  static_cast<uint32_t>(now - last_event_ms_))) {
    poll_status(now);
  }
}

void NiceT4Hub::dump_config() {
  ESP_LOGCONFIG(TAG, "Nice T4:");
  ESP_LOGCONFIG(TAG, "  Адрес модуля: ADR %02X, EPT %02X", self_.adr, self_.ept);
  ESP_LOGCONFIG(TAG, "  Адрес привода: ADR %02X, EPT %02X", target_.adr, target_.ept);
  ESP_LOGCONFIG(TAG, "  Идентичность (DEVICE): %02X", identity_);
  ESP_LOGCONFIG(TAG, "  Модель: %s", model_.c_str());
  ESP_LOGCONFIG(TAG, "  Break: %s", break_mode_ == BreakMode::BAUD ? "baud (00 на 9200)" : "byte (00 на рабочей скорости)");
  ESP_LOGCONFIG(TAG, "  Команды разрешены: %s, запись параметров разрешена: %s", YESNO(allow_commands_),
                YESNO(allow_write_));
  ESP_LOGCONFIG(TAG, "  Опрос при включении: %s, только поддерживаемые команды: %s", YESNO(discover_), YESNO(strict_commands_));
  ESP_LOGCONFIG(TAG, "  Опрос состояния: %u мс", static_cast<unsigned>(status_poll_ms_));
  const T4Rx::Stats &rx = engine_.rx_stats();
  ESP_LOGCONFIG(TAG, "  Принято кадров: %u, ошибок CRC: %u, потерь синхронизации: %u", static_cast<unsigned>(rx.frames),
                static_cast<unsigned>(rx.bad_crc), static_cast<unsigned>(rx.resyncs));
  if (discovery_.ready()) {
    const DeviceInfo &i = discovery_.info();
    ESP_LOGCONFIG(TAG, "  Привод: %s %s, тип %s, прошивка %s", i.manufacturer, i.product, automation_type_name(i.type), i.firmware);
  }
}

bool NiceT4Hub::add_listener(HubListener *l) {
  if (l == nullptr || listener_count_ >= kMaxListeners) return false;
  listeners_[listener_count_++] = l;
  return true;
}

bool NiceT4Hub::send_dep_cmd(uint8_t code) {
  if (!allow_commands_) {
    ESP_LOGW(TAG, "Команда %02X не отправлена: allow_commands выключен", code);
    return false;
  }
  if (strict_commands_ && !discovery_.info().caps.supports_cmd(code)) {
    ESP_LOGW(TAG, "Команда %02X не отправлена: привод её не поддерживает (strict_commands: false отключает проверку)", code);
    return false;
  }
  const Address to = effective_target();
  const Frame f = make_cmd(to, self_, code, identity_, cmd::DEFAULT_OFFSET);
  RequestOptions o;
  o.expect_response = false;  // ответ RSP придёт событием; движок и сам не повторяет DEP
  o.retries = 0;
  if (!engine_.submit(f, o, nullptr, nullptr)) {
    ESP_LOGW(TAG, "Очередь запросов заполнена, команда %02X отброшена", code);
    return false;
  }
  return true;
}

bool NiceT4Hub::write_register(uint8_t device, uint8_t reg, const uint8_t *data, uint8_t len) {
  if (!allow_write_) {
    ESP_LOGW(TAG, "Запись регистра %02X/%02X запрещена: allow_write выключен", device, reg);
    return false;
  }
  const Frame f = make_dmp(effective_target(), self_, device, reg, op::SET, data, len);
  if (f.msg_len == 0 || !engine_.submit(f, RequestOptions(), nullptr, nullptr)) {
    ESP_LOGW(TAG, "Запись регистра %02X/%02X не поставлена в очередь", device, reg);
    return false;
  }
  return true;
}

void NiceT4Hub::poll_status(uint32_t now) {
  const Frame f = make_dmp(effective_target(), self_, static_cast<uint8_t>(Device::CONTROLLER), 0x01, op::GET);
  RequestOptions o;
  o.timeout_ms = 300;
  o.retries = 1;
  poll_pending_ = engine_.submit(f, o, &NiceT4Hub::on_status_cb, this);
  policy_.on_sent(now);
}

void NiceT4Hub::on_event_cb(void *ctx, const Frame &f) { static_cast<NiceT4Hub *>(ctx)->handle_event(f); }
void NiceT4Hub::on_status_cb(void *ctx, Result r, const Frame *f) { static_cast<NiceT4Hub *>(ctx)->handle_status(r, f); }

void NiceT4Hub::handle_event(const Frame &f) {
  last_event_ms_ = millis();
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
  uint8_t buf[kMaxFrame];
  const size_t n = encode(f, buf, sizeof(buf));
  char hex[kMaxFrame * 3 + 1];
  format_hex(buf, n, hex, sizeof(hex));
  ESP_LOGV(TAG, "RX %s", hex);
#endif
  for (uint8_t i = 0; i < listener_count_; i++) listeners_[i]->on_event(f);
  GateState s;
  if (gate_state_from_event(f, s)) set_state(s);
}

void NiceT4Hub::handle_status(Result r, const Frame *f) {
  poll_pending_ = false;
  if (r == Result::RESPONSE && f != nullptr) {
    policy_.on_success();
    GateState s;
    if (gate_state_from_status(*f, s)) set_state(s);
  } else if (r == Result::TIMEOUT) {
    if (policy_.on_failure()) {
      ESP_LOGW(TAG, "Привод не отвечает на запрос состояния (адрес %02X %02X, неудач подряд: %u)", effective_target().adr,
               effective_target().ept, static_cast<unsigned>(policy_.failures()));
    } else {
      ESP_LOGD(TAG, "Нет ответа на запрос состояния (неудач подряд: %u)", static_cast<unsigned>(policy_.failures()));
    }
  }
}

void NiceT4Hub::set_state(GateState s) {
  if (s == GateState::UNKNOWN || s == gate_state_) return;
  gate_state_ = s;
  state_changed_ms_ = millis();
  ESP_LOGD(TAG, "Состояние ворот: %s", gate_state_name(s));
  for (uint8_t i = 0; i < listener_count_; i++) listeners_[i]->on_gate_state(s);
}

void NiceT4Hub::on_discovery(bool ready, const DeviceInfo &info) {
  if (ready) {
    ESP_LOGI(TAG, "Привод найден: %02X %02X, тип %s, %s %s, прошивка %s", info.controller.adr, info.controller.ept,
             automation_type_name(info.type), info.manufacturer, info.product, info.firmware);
    if (info.has_receiver) ESP_LOGI(TAG, "Приёмник найден: %02X %02X", info.receiver.adr, info.receiver.ept);
    log_capabilities(info);
    policy_.reset(millis());
    if (info.state != GateState::UNKNOWN) set_state(info.state);
  } else {
    ESP_LOGW(TAG, "Привод не найден (попытка %u), повтор позже", static_cast<unsigned>(discovery_.attempts()));
  }
  for (uint8_t i = 0; i < listener_count_; i++) listeners_[i]->on_discovery(ready, info);
}

void NiceT4Hub::log_capabilities(const DeviceInfo &info) {
  char line[72];
  unsigned next = 0;
  if (info.caps.cmd_valid) {
    ESP_LOGI(TAG, "Поддерживаемые команды (%u):", info.caps.cmd_count());
    while (format_caps_line(info.caps, false, next, line, sizeof(line)) > 0) ESP_LOGI(TAG, "  %s", line);
  } else {
    ESP_LOGI(TAG, "Список команд привод не сообщил: проверка команд отключена");
  }
  if (!info.caps.reg_valid) {
    ESP_LOGI(TAG, "Список регистров привод не сообщил");
    return;
  }
  ESP_LOGI(TAG, "Поддерживаемые регистры (%u), R: только чтение:", info.caps.reg_count());
  next = 0;
  while (format_caps_line(info.caps, true, next, line, sizeof(line)) > 0) ESP_LOGI(TAG, "  %s", line);
}

}  // namespace nice_t4
}  // namespace esphome
