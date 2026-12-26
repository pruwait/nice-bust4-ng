#pragma once
// Адаптер Transport поверх ESPHome uart. Отделён от хаба: нет множественного наследования и коллизий имён.
#include "esphome/components/uart/uart.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include "t4_engine.h"

namespace esphome {
namespace nice_t4 {

enum class BreakMode : uint8_t {
  BYTE = 0,  // простой байт 00 на рабочей скорости (проверено на RB500HS)
  BAUD = 1,  // байт 00 на 9200 бод, около 0,98 мс низкого уровня (как в других реализациях)
};

class UartTransport : public Transport {
 public:
  explicit UartTransport(uart::UARTDevice *dev) : dev_(dev) {}
  void set_parent(uart::UARTComponent *p) { this->parent_ = p; }
  void set_break_mode(BreakMode m) { this->mode_ = m; }
  void set_baud_rate(uint32_t b) { this->baud_ = b; }

  uint32_t now_ms() override { return millis(); }

  int read_byte() override {
    uint8_t b;
    if (this->dev_->available() > 0 && this->dev_->read_byte(&b))
      return b;
    return -1;
  }

  void write(const uint8_t *d, size_t n) override {
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
    char hex[MAX_FRAME * 3 + 1];
    format_hex(d, n, hex, sizeof(hex));
    ESP_LOGV("nice_t4.uart", "TX %s", hex);
#endif
    this->dev_->write_array(d, n);  // без flush(): кадр до 66 байт передаётся около 35 мс, loop() не должен ждать
  }

  void send_break() override {
    this->dev_->flush();
#if defined(USE_ESP8266) || defined(USE_ESP32)  // load_settings() есть только у этих платформ
    if (this->mode_ == BreakMode::BAUD && this->parent_ != nullptr) {
      this->parent_->set_baud_rate(BREAK_BAUD);
      this->parent_->load_settings(false);
      this->dev_->write_byte(0x00);
      this->dev_->flush();
      this->parent_->set_baud_rate(this->baud_);
      this->parent_->load_settings(false);
    } else
#endif
    {
      this->dev_->write_byte(0x00);
      this->dev_->flush();
    }
    delayMicroseconds(GAP_US);  // короткая пауза между break и кадром
  }

 private:
  static constexpr uint32_t BREAK_BAUD = 9200;
  static constexpr uint32_t GAP_US = 100;
  uart::UARTDevice *dev_;
  uart::UARTComponent *parent_ = nullptr;
  BreakMode mode_ = BreakMode::BYTE;
  uint32_t baud_ = 19200;
};

}  // namespace nice_t4
}  // namespace esphome
