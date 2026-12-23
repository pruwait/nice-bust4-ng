#pragma once
#include <string>

#include "esphome/components/uart/uart.h"
#include "esphome/core/component.h"

#include "t4_discovery.h"
#include "t4_engine.h"
#include "t4_poll.h"
#include "t4_state.h"
#include "uart_transport.h"

namespace esphome {
namespace nice_t4 {

// Подписчик хаба (cover, text_sensor и др.). Без std::function: работает одинаково на всех версиях ESPHome.
class HubListener {
 public:
  virtual ~HubListener() {}
  virtual void on_gate_state(GateState) {}
  virtual void on_event(const Frame &) {}
  virtual void on_discovery(bool /*ready*/, const DeviceInfo &) {}  // ready=false: попытка опроса не удалась
};

class NiceT4Hub : public Component, public uart::UARTDevice, public DiscoveryListener {
 public:
  static const uint8_t MAX_LISTENERS = 6;

  NiceT4Hub() : transport_(this), engine_(transport_, Address(0x00, 0x66)), discovery_(engine_) {}

  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  // Настройки из yaml. Адреса 16-битные: старший байт ADR, младший EPT.
  void set_address(uint16_t a) { this->self_ = Address(static_cast<uint8_t>(a >> 8), static_cast<uint8_t>(a & 0xFF)); }
  void set_target(uint16_t a) { this->target_ = Address(static_cast<uint8_t>(a >> 8), static_cast<uint8_t>(a & 0xFF)); }
  void set_identity(uint8_t v) { this->identity_ = v; }
  void set_model(const std::string &m) { this->model_ = m; }
  void set_allow_write(bool v) { this->allow_write_ = v; }          // запись параметров (SET)
  void set_allow_commands(bool v) { this->allow_commands_ = v; }    // команды управления (CMD)
  void set_discover(bool v) { this->discover_ = v; }                // опрос привода при включении
  void set_strict_commands(bool v) { this->strict_commands_ = v; }  // не слать команды, которых нет в списке привода
  void set_break_mode(uint8_t m) { this->break_mode_ = static_cast<BreakMode>(m); }
  void set_status_poll_interval(uint32_t ms) { this->status_poll_ms_ = ms; }
  void set_diagnostics_interval(uint32_t ms) { this->diag_ms_ = ms; }  // сводка в журнал; 0 отключает
  void set_log_frames(bool v) { this->log_frames_ = v; }               // каждый кадр шины в журнал (INFO)

  // Команда DEP (код из DepCmd или cmd::). Отправляется один раз, подтверждение приходит событием.
  bool send_dep_cmd(uint8_t code);
  // Запись регистра (SET). Нужен allow_write.
  bool write_register(uint8_t device, uint8_t reg, const uint8_t *data, uint8_t len);

  bool add_listener(HubListener *l);
  GateState gate_state() const { return this->gate_state_; }
  void rediscover();                                        // повторить опрос привода (кнопка action: rediscover)
  void dump_diagnostics() { this->log_diagnostics(true); }  // сводка и списки в журнал (кнопка action: dump)
  bool discovery_enabled() const { return this->discover_; }
  bool discovery_ready() const { return this->discovery_.ready(); }
  const DeviceInfo &device_info() const { return this->discovery_.info(); }
  T4Engine &engine() { return this->engine_; }

  // DiscoveryListener
  void on_discovery(bool ready, const DeviceInfo &info) override;

 protected:
  static void on_event_cb(void *ctx, const Frame &f);
  static void on_status_cb(void *ctx, Result r, const Frame *f);
  static void on_tap_cb(void *ctx, const Frame &f, bool tx);
  void handle_event(const Frame &f);
  void handle_status(Result r, const Frame *f);
  void set_state(GateState s);
  void poll_status(uint32_t now);
  void log_capabilities(const DeviceInfo &info);
  void log_diagnostics(bool full = false);
  void log_unknown_event(const Frame &f);
  // Куда слать запросы: найденный при опросе привод, иначе адрес из yaml.
  Address effective_target() const {
    return this->discovery_.info().has_controller ? this->discovery_.info().controller : this->target_;
  }

  HighFrequencyLoopRequester high_freq_;  // пока есть запросы в очереди, loop() вызывается без паузы 16 мс
  bool high_freq_on_ = false;
  uint32_t last_tap_ms_ = 0;
  UartTransport transport_;
  T4Engine engine_;
  Discovery discovery_;
  PollPolicy policy_;
  Address self_ = Address(0x00, 0x66);
  Address target_ = Address(0x00, 0xFF);
  uint8_t identity_ = static_cast<uint8_t>(Device::OVIEW);
  std::string model_ = "auto";
  bool allow_write_ = false;
  bool allow_commands_ = true;
  bool discover_ = true;
  bool strict_commands_ = true;
  bool discovery_started_ = false;
  BreakMode break_mode_ = BreakMode::BYTE;
  uint32_t status_poll_ms_ = 15000;
  uint32_t diag_ms_ = 60000;
  uint32_t next_diag_ms_ = 0;
  uint8_t diag_ticks_ = 0;
  bool log_frames_ = false;
  uint16_t seen_unknown_[8] = {0};
  uint8_t seen_unknown_count_ = 0;
  uint32_t start_discovery_at_ = 0;
  uint32_t last_event_ms_ = 0;
  uint32_t state_changed_ms_ = 0;
  bool poll_pending_ = false;
  GateState gate_state_ = GateState::UNKNOWN;
  HubListener *listeners_[MAX_LISTENERS] = {nullptr};
  uint8_t listener_count_ = 0;
};

}  // namespace nice_t4
}  // namespace esphome
