#pragma once
// Возможности привода, полученные при включении. Пока список неизвестен (cmd_valid, reg_valid = false),
// supports_cmd() разрешает всё: привод, не отдавший список, не должен терять команды.
#include <stdint.h>
#include <string.h>

namespace esphome {
namespace nice_t4 {

struct Capabilities {
  uint8_t cmd_bits[16];  // коды DEP 00..7F
  uint8_t reg_bits[32];  // регистры 00..FF
  uint8_t ro_bits[32];   // из них доступные только для чтения
  bool cmd_valid;
  bool reg_valid;

  Capabilities() { this->clear(); }
  void clear() {
    memset(this->cmd_bits, 0, sizeof(this->cmd_bits));
    memset(this->reg_bits, 0, sizeof(this->reg_bits));
    memset(this->ro_bits, 0, sizeof(this->ro_bits));
    this->cmd_valid = false;
    this->reg_valid = false;
  }
  void set_cmd(uint8_t c) {
    if (c < 128)
      this->cmd_bits[c >> 3] = static_cast<uint8_t>(this->cmd_bits[c >> 3] | (1u << (c & 7)));
  }
  bool has_cmd(uint8_t c) const { return c < 128 && ((this->cmd_bits[c >> 3] >> (c & 7)) & 1); }
  bool supports_cmd(uint8_t c) const { return !this->cmd_valid || this->has_cmd(c); }
  void set_reg(uint8_t r, bool read_only) {
    this->reg_bits[r >> 3] = static_cast<uint8_t>(this->reg_bits[r >> 3] | (1u << (r & 7)));
    if (read_only)
      this->ro_bits[r >> 3] = static_cast<uint8_t>(this->ro_bits[r >> 3] | (1u << (r & 7)));
  }
  bool has_reg(uint8_t r) const { return (this->reg_bits[r >> 3] >> (r & 7)) & 1; }
  bool is_readonly(uint8_t r) const { return (this->ro_bits[r >> 3] >> (r & 7)) & 1; }
  unsigned cmd_count() const { return count(this->cmd_bits, sizeof(this->cmd_bits)); }
  unsigned reg_count() const { return count(this->reg_bits, sizeof(this->reg_bits)); }

 private:
  static unsigned count(const uint8_t *b, size_t n) {
    unsigned c = 0;
    for (size_t i = 0; i < n; i++)
      for (uint8_t v = b[i]; v; v = static_cast<uint8_t>(v >> 1))
        c += v & 1u;
    return c;
  }
};

}  // namespace nice_t4
}  // namespace esphome
