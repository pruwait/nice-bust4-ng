#include "nice_t4_hub.h"

#include "esphome/core/application.h"
#include "esphome/core/log.h"

namespace esphome {
namespace nice_t4 {

static const char *const TAG = "nice_t4";
static const uint32_t DISCOVERY_DELAY_MS = 1500;  // даём шине и приводу устояться после включения

// Время начала текущей итерации главного цикла: чтение аппаратных часов медленное (правила ESPHome).
static uint32_t loop_time() { return App.get_loop_component_start_time(); }

void NiceT4Hub::setup() {
  const uint32_t now = millis();
  this->transport_.set_parent(this->parent_);
  this->transport_.set_break_mode(this->break_mode_);
  this->engine_.set_self(this->self_);
  this->engine_.set_event_callback(&NiceT4Hub::on_event_cb, this);
  this->engine_.set_tap(&NiceT4Hub::on_tap_cb, this);
  this->discovery_.set_self(this->self_);
  this->discovery_.set_listener(this);
  this->policy_.configure(this->status_poll_ms_);
  this->policy_.reset(now);
  this->start_discovery_at_ = now + DISCOVERY_DELAY_MS;
  this->last_event_ms_ = now - PollPolicy::QUIET_MS;
  this->state_changed_ms_ = now;
  this->next_diag_ms_ = now + this->diag_ms_;
}

void NiceT4Hub::loop() {
  const uint32_t now = loop_time();
  const bool busy = this->engine_.queued() > 0 || this->discovery_.in_progress();
  if (busy && !this->high_freq_on_) {
    this->high_freq_.start();
    this->high_freq_on_ = true;
  } else if (!busy && this->high_freq_on_) {
    this->high_freq_.stop();
    this->high_freq_on_ = false;
  }
  this->engine_.loop();
  this->discovery_.loop(now);
  if (this->discover_ && !this->discovery_started_ && static_cast<int32_t>(now - this->start_discovery_at_) >= 0) {
    this->discovery_started_ = true;
    ESP_LOGD(TAG, "Опрос привода при включении (адрес %02X %02X)", this->target_.adr, this->target_.ept);
    this->discovery_.start(this->target_, now);
  }
  if (!this->discovery_.in_progress() && !this->poll_pending_ && this->engine_.queued() == 0 &&
      this->policy_.due(now, this->gate_state_, static_cast<uint32_t>(now - this->state_changed_ms_),
                        static_cast<uint32_t>(now - this->last_event_ms_))) {
    this->poll_status(now);
  }
  if (this->diag_ms_ > 0 && static_cast<int32_t>(now - this->next_diag_ms_) >= 0) {
    this->next_diag_ms_ = now + this->diag_ms_;
    this->log_diagnostics();
  }
}

void NiceT4Hub::dump_config() {
  ESP_LOGCONFIG(TAG, "Nice T4:");
  ESP_LOGCONFIG(TAG, "  Адрес модуля: ADR %02X, EPT %02X", this->self_.adr, this->self_.ept);
  ESP_LOGCONFIG(TAG, "  Адрес привода: ADR %02X, EPT %02X", this->target_.adr, this->target_.ept);
  ESP_LOGCONFIG(TAG, "  Идентичность (DEVICE): %02X", this->identity_);
  ESP_LOGCONFIG(TAG, "  Модель: %s", this->model_.c_str());
  ESP_LOGCONFIG(TAG, "  Break: %s",
                this->break_mode_ == BreakMode::BAUD ? "baud (00 на 9200)" : "byte (00 на рабочей скорости)");
  ESP_LOGCONFIG(TAG, "  Команды разрешены: %s, запись параметров разрешена: %s", YESNO(this->allow_commands_),
                YESNO(this->allow_write_));
  ESP_LOGCONFIG(TAG, "  Опрос при включении: %s, только поддерживаемые команды: %s", YESNO(this->discover_),
                YESNO(this->strict_commands_));
  ESP_LOGCONFIG(TAG, "  Опрос состояния: %u мс", static_cast<unsigned>(this->status_poll_ms_));
  ESP_LOGCONFIG(TAG, "  Сводка в журнал: каждые %u мс, кадры шины в журнал: %s", static_cast<unsigned>(this->diag_ms_),
                YESNO(this->log_frames_));
}

bool NiceT4Hub::add_listener(HubListener *l) {
  if (l == nullptr || this->listener_count_ >= MAX_LISTENERS)
    return false;
  this->listeners_[this->listener_count_++] = l;
  return true;
}

bool NiceT4Hub::send_dep_cmd(uint8_t code) {
  if (!this->allow_commands_) {
    ESP_LOGW(TAG, "Команда %02X не отправлена: allow_commands выключен", code);
    return false;
  }
  if (this->strict_commands_ && !this->discovery_.info().caps.supports_cmd(code)) {
    ESP_LOGW(TAG, "Команда %02X не отправлена: привод её не поддерживает (strict_commands: false отключает проверку)",
             code);
    return false;
  }
  const Address to = this->effective_target();
  const Frame f = make_cmd(to, this->self_, code, this->identity_, cmd::DEFAULT_OFFSET);
  RequestOptions o;
  o.expect_response = false;  // ответ RSP придёт событием; движок и сам не повторяет DEP
  o.retries = 0;
  if (!this->engine_.submit(f, o, nullptr, nullptr)) {
    ESP_LOGW(TAG, "Очередь запросов заполнена, команда %02X отброшена", code);
    return false;
  }
  this->policy_.on_command(loop_time());  // привод начнёт движение не сразу и пока не отвечает на опрос
  return true;
}

bool NiceT4Hub::write_register(uint8_t device, uint8_t reg, const uint8_t *data, uint8_t len) {
  if (!this->allow_write_) {
    ESP_LOGW(TAG, "Запись регистра %02X/%02X запрещена: allow_write выключен", device, reg);
    return false;
  }
  const Frame f = make_dmp(this->effective_target(), this->self_, device, reg, op::SET, data, len);
  if (f.msg_len == 0 || !this->engine_.submit(f, RequestOptions(), nullptr, nullptr)) {
    ESP_LOGW(TAG, "Запись регистра %02X/%02X не поставлена в очередь", device, reg);
    return false;
  }
  return true;
}

void NiceT4Hub::poll_status(uint32_t now) {
  const Frame f =
      make_dmp(this->effective_target(), this->self_, static_cast<uint8_t>(Device::CONTROLLER), 0x01, op::GET);
  RequestOptions o;
  o.timeout_ms = 300;
  o.retries = 1;
  this->poll_pending_ = this->engine_.submit(f, o, &NiceT4Hub::on_status_cb, this);
  this->policy_.on_sent(now);
}

void NiceT4Hub::on_event_cb(void *ctx, const Frame &f) { static_cast<NiceT4Hub *>(ctx)->handle_event(f); }
void NiceT4Hub::on_status_cb(void *ctx, Result r, const Frame *f) {
  static_cast<NiceT4Hub *>(ctx)->handle_status(r, f);
}

void NiceT4Hub::on_tap_cb(void *ctx, const Frame &f, bool tx) {
  NiceT4Hub *h = static_cast<NiceT4Hub *>(ctx);
  if (!h->log_frames_)
    return;
  uint8_t buf[MAX_FRAME];
  const size_t n = encode(f, buf, sizeof(buf));
  char hex[MAX_FRAME * 3 + 1];
  format_hex(buf, n, hex, sizeof(hex));
  const uint32_t t = millis();  // здесь нужны точные интервалы, поэтому не кэш цикла
  ESP_LOGI(TAG, "%s %s (+%u мс)", tx ? "TX" : "RX", hex, static_cast<unsigned>(t - h->last_tap_ms_));
  h->last_tap_ms_ = t;
}

void NiceT4Hub::handle_event(const Frame &f) {
  this->last_event_ms_ = loop_time();
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
  uint8_t buf[MAX_FRAME];
  const size_t n = encode(f, buf, sizeof(buf));
  char hex[MAX_FRAME * 3 + 1];
  format_hex(buf, n, hex, sizeof(hex));
  ESP_LOGV(TAG, "RX %s", hex);
#endif
  for (uint8_t i = 0; i < this->listener_count_; i++)
    this->listeners_[i]->on_event(f);
  GateState s;
  if (gate_state_from_event(f, s))
    this->set_state(s);
  else
    this->log_unknown_event(f);
}

void NiceT4Hub::handle_status(Result r, const Frame *f) {
  this->poll_pending_ = false;
  if (r == Result::RESPONSE && f != nullptr) {
    this->policy_.on_success();
    GateState s;
    if (gate_state_from_status(*f, s))
      this->set_state(s);
  } else if (r == Result::TIMEOUT) {
    if (this->policy_.on_failure()) {
      ESP_LOGW(TAG, "Привод не отвечает на запрос состояния (адрес %02X %02X, неудач подряд: %u)",
               this->effective_target().adr, this->effective_target().ept,
               static_cast<unsigned>(this->policy_.failures()));
    } else {
      ESP_LOGD(TAG, "Нет ответа на запрос состояния (неудач подряд: %u)",
               static_cast<unsigned>(this->policy_.failures()));
    }
  }
}

void NiceT4Hub::set_state(GateState s) {
  if (s == GateState::UNKNOWN || s == this->gate_state_)
    return;
  this->gate_state_ = s;
  this->state_changed_ms_ = loop_time();
  ESP_LOGD(TAG, "Состояние ворот: %s", gate_state_name(s));
  for (uint8_t i = 0; i < this->listener_count_; i++)
    this->listeners_[i]->on_gate_state(s);
}

void NiceT4Hub::on_discovery(bool ready, const DeviceInfo &info) {
  if (ready) {
    ESP_LOGI(TAG, "Привод найден: %02X %02X, тип %s, %s %s, прошивка %s", info.controller.adr, info.controller.ept,
             automation_type_name(info.type), info.manufacturer, info.product, info.firmware);
    if (info.has_receiver)
      ESP_LOGI(TAG, "Приёмник найден: %02X %02X", info.receiver.adr, info.receiver.ept);
    this->log_capabilities(info);
    this->policy_.reset(loop_time());
    if (info.state != GateState::UNKNOWN)
      this->set_state(info.state);
  } else {
    ESP_LOGW(TAG, "Привод не найден (попытка %u), повтор позже", static_cast<unsigned>(this->discovery_.attempts()));
  }
  for (uint8_t i = 0; i < this->listener_count_; i++)
    this->listeners_[i]->on_discovery(ready, info);
}

void NiceT4Hub::log_diagnostics(bool full) {
  const T4Rx::Stats &rx = this->engine_.rx_stats();
  const T4Engine::Stats &st = this->engine_.stats();
  ESP_LOGI(TAG,
           "Диагностика: ворота %s; принято кадров %u (ошибок CRC %u, потерь синхронизации %u, обрывов по паузе %u); "
           "отправлено %u, повторов %u, без ответа %u; событий %u; неудач опроса подряд %u",
           gate_state_name(this->gate_state_), static_cast<unsigned>(rx.frames), static_cast<unsigned>(rx.bad_crc),
           static_cast<unsigned>(rx.resyncs), static_cast<unsigned>(rx.timeouts), static_cast<unsigned>(st.tx_frames),
           static_cast<unsigned>(st.tx_retries), static_cast<unsigned>(st.tx_timeouts),
           static_cast<unsigned>(st.events), static_cast<unsigned>(this->policy_.failures()));
  const DeviceInfo &i = this->discovery_.info();
  if (!this->discover_) {
    ESP_LOGI(TAG, "Опрос при включении отключён, адрес привода %02X %02X", this->target_.adr, this->target_.ept);
  } else if (this->discovery_.ready()) {
    ESP_LOGI(TAG, "Привод %02X %02X: тип %s, %s %s, прошивка %s, железо %s, описание %s", i.controller.adr,
             i.controller.ept, automation_type_name(i.type), i.manufacturer, i.product, i.firmware, i.hardware,
             i.description);
    if (i.has_receiver)
      ESP_LOGI(TAG, "Приёмник %02X %02X", i.receiver.adr, i.receiver.ept);
  } else if (this->discovery_.in_progress()) {
    ESP_LOGI(TAG, "Опрос привода идёт: этап %s, попытка %u", phase_name(this->discovery_.phase()),
             static_cast<unsigned>(this->discovery_.attempts()));
  } else {
    ESP_LOGI(TAG, "Привод не найден: остановились на этапе %s, попыток %u", phase_name(this->discovery_.failed_phase()),
             static_cast<unsigned>(this->discovery_.attempts()));
  }
  if (this->discover_) {
    char steps[160];
    format_steps(i, steps, sizeof(steps));
    ESP_LOGI(TAG, "Этапы опроса: %s", steps);
  }
  if (this->discovery_.ready() && (full || this->diag_ticks_ % 5 == 0))
    this->log_capabilities(i);  // полные списки: по кнопке и раз в 5 минут
  this->diag_ticks_++;
}

void NiceT4Hub::rediscover() {
  if (!this->discover_) {
    ESP_LOGW(TAG, "Опрос при включении отключён (discover: false)");
    return;
  }
  if (this->discovery_.in_progress()) {
    ESP_LOGW(TAG, "Опрос привода уже идёт (этап %s)", phase_name(this->discovery_.phase()));
    return;
  }
  ESP_LOGI(TAG, "Повторный опрос привода по запросу");
  this->discovery_started_ = true;
  this->discovery_.start(this->target_, loop_time());
}

void NiceT4Hub::log_unknown_event(const Frame &f) {
  DepStatusView v;
  if (classify_dep(f) != DepKind::EVT || !parse_dep_status(f, v) || v.status != 0)
    return;
  if (v.command != 0x02 && v.command != 0x40)
    return;
  const uint16_t key = static_cast<uint16_t>((v.command << 8) | v.run);
  for (uint8_t i = 0; i < this->seen_unknown_count_; i++)
    if (this->seen_unknown_[i] == key)
      return;
  if (this->seen_unknown_count_ < 8)
    this->seen_unknown_[this->seen_unknown_count_++] = key;
  ESP_LOGI(TAG, "Событие %02X с неизвестным кодом %02X, данные %02X %02X (показывается один раз)", v.command, v.run,
           v.d1, v.d2);
}

void NiceT4Hub::log_capabilities(const DeviceInfo &info) {
  char line[72];
  unsigned next = 0;
  if (info.caps.cmd_valid) {
    ESP_LOGI(TAG, "Поддерживаемые команды (%u):", info.caps.cmd_count());
    while (format_caps_line(info.caps, false, next, line, sizeof(line)) > 0)
      ESP_LOGI(TAG, "  %s", line);
  } else {
    ESP_LOGI(TAG, "Список команд привод не сообщил: проверка команд отключена");
  }
  if (!info.caps.reg_valid) {
    ESP_LOGI(TAG, "Список регистров привод не сообщил");
    return;
  }
  ESP_LOGI(TAG, "Поддерживаемые регистры (%u), R: только чтение:", info.caps.reg_count());
  next = 0;
  while (format_caps_line(info.caps, true, next, line, sizeof(line)) > 0)
    ESP_LOGI(TAG, "  %s", line);
}

}  // namespace nice_t4
}  // namespace esphome
