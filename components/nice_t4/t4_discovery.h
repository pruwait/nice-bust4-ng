#pragma once
// Опрос привода при включении: WHO, тип, строки идентификации, список поддерживаемых команд и регистров,
// начальное состояние. Конечный автомат поверх T4Engine, без зависимостей от ESPHome.
#include "t4_capabilities.h"
#include "t4_chunk.h"
#include "t4_engine.h"
#include "t4_state.h"

namespace esphome {
namespace nice_t4 {

// Итог этапа опроса (для сводки в журнале).
namespace step {
static const uint8_t NOT_RUN = 0;
static const uint8_t OK = 1;
static const uint8_t EMPTY = 2;    // ответ пришёл, но данных нет или они не разобраны
static const uint8_t TIMEOUT = 3;  // ответа нет
static const uint8_t STATUS = 4;   // привод ответил статусом ошибки (например FD: не поддерживается)
}  // namespace step

struct DeviceInfo {
  bool has_controller;
  Address controller;
  bool has_receiver;
  Address receiver;
  AutomationType type;
  char manufacturer[24];
  char product[24];
  char hardware[16];
  char firmware[16];
  char description[24];
  GateState state;
  Capabilities caps;
  uint8_t step_result[13];  // индекс: значение Discovery::Phase
  uint8_t step_status[13];  // код статуса привода при step::STATUS
  DeviceInfo();
};

class DiscoveryListener {
 public:
  virtual ~DiscoveryListener() {}
  virtual void on_discovery(bool ready, const DeviceInfo &info) = 0;  // ready=false: попытка не удалась
};

class Discovery {
 public:
  enum class Phase : uint8_t { IDLE, WHO, TYPE, MAN, PRD, HWR, FRM, DSC, CMD_LIST, REG_LIST, STATUS, READY, FAILED };

  explicit Discovery(T4Engine &engine) : engine_(engine), chunk_(buf_, sizeof(buf_)) {}

  void set_self(Address a) { this->self_ = a; }
  void set_listener(DiscoveryListener *l) { this->listener_ = l; }
  // hint: широковещательный адрес (00 FF) запускает WHO; конкретный адрес привода WHO пропускает.
  void start(Address hint, uint32_t now_ms);
  void loop(uint32_t now_ms);  // повтор отправки и повторная попытка после неудачи

  Phase phase() const { return this->phase_; }
  Phase failed_phase() const { return this->failed_phase_; }  // на каком этапе остановилась последняя неудачная попытка
  bool ready() const { return this->phase_ == Phase::READY; }
  bool in_progress() const {
    return this->phase_ != Phase::IDLE && this->phase_ != Phase::READY && this->phase_ != Phase::FAILED;
  }
  const DeviceInfo &info() const { return this->info_; }
  uint8_t attempts() const { return this->attempt_; }

 private:
  static void on_result_cb(void *ctx, Result r, const Frame *f) { static_cast<Discovery *>(ctx)->on_result(r, f); }
  void on_result(Result r, const Frame *f);
  void enter(Phase p);
  bool try_submit();
  void fail();
  void mark(uint8_t result, uint8_t status = 0) {
    this->info_.step_result[static_cast<uint8_t>(this->phase_)] = result;
    this->info_.step_status[static_cast<uint8_t>(this->phase_)] = status;
  }
  void finish();
  Address target() const { return this->info_.controller; }

  T4Engine &engine_;
  uint8_t buf_[384];  // список регистров (RB500HS: 164 байта); общий для CMD_LIST и REG_LIST
  ChunkReader chunk_;
  Address self_;
  Address hint_;
  DeviceInfo info_;
  DiscoveryListener *listener_ = nullptr;
  Phase phase_ = Phase::IDLE;
  Phase failed_phase_ = Phase::IDLE;
  bool need_submit_ = false;
  bool chunk_started_ = false;
  uint8_t attempt_ = 0;
  uint32_t now_ms_ = 0;
  uint32_t failed_at_ms_ = 0;
};

// Имя этапа для журнала: WHO, TYPE, MAN, PRD, HWR, FRM, DSC, CMD_LIST, REG_LIST, STATUS, READY, FAILED, IDLE.
const char *phase_name(Discovery::Phase p);

// Итоги этапов одной строкой: «WHO ok, TYPE ok, MAN FD, PRD timeout, ...».
size_t format_steps(const DeviceInfo &info, char *out, size_t cap);

// Разбор (чистые функции, проверяются тестами отдельно).
// Список CMD: данные ответа на GET_SUPP регистра 08: 01 00 F2 61 N и N кодов.
bool parse_cmd_list(const uint8_t *d, size_t n, Capabilities &caps);
// Список INF-команд (регистр 10 общего устройства): пары «тип, код»; 32 и 33 это регистры, 12 и 13 только чтение,
// 39 и 3A узлы меню (не регистры).
bool parse_reg_list(const uint8_t *d, size_t n, Capabilities &caps);
// Строка идентификации: текст без хвостовых нулей и пробелов; FF и пусто дают пустую строку; бинарные данные hex.
void copy_info(const uint8_t *d, size_t n, char *out, size_t cap);
// Следующая строка журнала со списком команд (registers=false) или регистров (true), не длиннее cap-1 символов.
// next хранит позицию между вызовами; 0 в результате означает конец списка. Регистры только для чтения помечены R.
size_t format_caps_line(const Capabilities &caps, bool registers, unsigned &next, char *out, size_t cap);
// Компактный JSON меню для text_sensor (не длиннее 255 символов: предел состояния в Home Assistant).
size_t format_menu_json(const DeviceInfo &info, char *out, size_t cap);

}  // namespace nice_t4
}  // namespace esphome
