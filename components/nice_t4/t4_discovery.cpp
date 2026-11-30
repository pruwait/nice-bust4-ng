#include "t4_discovery.h"

#include <stdarg.h>
#include <stdio.h>

namespace esphome {
namespace nice_t4 {

DeviceInfo::DeviceInfo()
    : has_controller(false), has_receiver(false), type(AutomationType::UNKNOWN), state(GateState::UNKNOWN) {
  manufacturer[0] = product[0] = hardware[0] = firmware[0] = description[0] = '\0';
  memset(step_result, 0, sizeof(step_result));
  memset(step_status, 0, sizeof(step_status));
}

bool parse_cmd_list(const uint8_t *d, size_t n, Capabilities &caps) {
  if (n < 5 || d[3] != 0x61) return false;
  const size_t count = d[4];
  if (n < 5 + count) return false;
  for (size_t i = 0; i < count; i++) caps.set_cmd(d[5 + i]);
  caps.cmd_valid = true;
  return true;
}

bool parse_reg_list(const uint8_t *d, size_t n, Capabilities &caps) {
  unsigned found = 0;
  for (size_t i = 0; i + 1 < n; i += 2) {
    const uint8_t t = d[i], c = d[i + 1];
    if (t == 0x32 || t == 0x33) { caps.set_reg(c, false); found++; }
    else if (t == 0x12 || t == 0x13) { caps.set_reg(c, true); found++; }
  }
  caps.reg_valid = found > 0;
  return found > 0;
}

void copy_info(const uint8_t *d, size_t n, char *out, size_t cap) {
  if (cap == 0) return;
  out[0] = '\0';
  while (n > 0 && d[n - 1] == 0x00) n--;
  if (n == 0) return;
  bool all_ff = true, printable = true;
  for (size_t i = 0; i < n; i++) {
    if (d[i] != 0xFF) all_ff = false;
    if (d[i] < 0x20 || d[i] > 0x7E) printable = false;
  }
  if (all_ff) return;
  if (!printable) {
    format_hex(d, n, out, cap);
    return;
  }
  size_t j = 0;
  for (size_t i = 0; i < n && j + 1 < cap; i++) {
    char c = static_cast<char>(d[i]);
    if (c == '"') c = '\'';  // строка должна оставаться безопасной для JSON
    else if (c == '\\') c = '/';
    out[j++] = c;
  }
  while (j > 0 && out[j - 1] == ' ') j--;
  out[j] = '\0';
}

static void put(char *out, size_t cap, size_t &pos, const char *fmt, ...) {
  if (pos >= cap) return;
  va_list ap;
  va_start(ap, fmt);
  const int n = vsnprintf(out + pos, cap - pos, fmt, ap);
  va_end(ap);
  if (n < 0) return;
  pos = (static_cast<size_t>(n) >= cap - pos) ? cap - 1 : pos + static_cast<size_t>(n);
}

size_t format_menu_json(const DeviceInfo &i, char *out, size_t cap) {
  if (cap == 0) return 0;
  size_t pos = 0;
  out[0] = '\0';
  put(out, cap, pos, "{\"type\":\"%s\",\"manufacturer\":\"%s\",\"product\":\"%s\",\"firmware\":\"%s\"", automation_type_name(i.type),
      i.manufacturer, i.product, i.firmware);
  put(out, cap, pos, ",\"controller\":\"%02X%02X\",\"registers\":%u,\"commands\":[", i.controller.adr, i.controller.ept,
      i.caps.reg_count());
  bool first = true;
  for (unsigned c = 0; c < 128; c++) {
    if (!i.caps.has_cmd(static_cast<uint8_t>(c))) continue;
    if (pos + 8 >= cap) break;  // оставляем место для закрывающих скобок
    put(out, cap, pos, first ? "%u" : ",%u", c);
    first = false;
  }
  put(out, cap, pos, "]}");
  return pos;
}

size_t format_caps_line(const Capabilities &caps, bool registers, unsigned &next, char *out, size_t cap) {
  if (cap == 0) return 0;
  out[0] = '\0';
  const unsigned limit = registers ? 256 : 128;
  size_t pos = 0;
  while (next < limit) {
    const uint8_t v = static_cast<uint8_t>(next);
    if (!(registers ? caps.has_reg(v) : caps.has_cmd(v))) { next++; continue; }
    if (pos + 5 > cap) break;  // запись «XXR » и завершающий ноль
    const bool ro = registers && caps.is_readonly(v);
    pos += static_cast<size_t>(snprintf(out + pos, cap - pos, ro ? "%02XR " : "%02X ", next));
    next++;
  }
  while (pos > 0 && out[pos - 1] == ' ') pos--;
  out[pos] = '\0';
  return pos;
}

// ---- конечный автомат ----

static const uint8_t kInfoRegs[5] = {0x08, 0x09, 0x0A, 0x0B, 0x0C};  // MAN PRD HWR FRM DSC

void Discovery::start(Address hint, uint32_t now_ms) {
  now_ms_ = now_ms;
  hint_ = hint;
  info_ = DeviceInfo();
  if (attempt_ < 255) attempt_++;
  if (!hint.broadcast()) {
    info_.has_controller = true;
    info_.controller = hint;
    enter(Phase::TYPE);
  } else {
    enter(Phase::WHO);
  }
}

void Discovery::enter(Phase p) {
  phase_ = p;
  chunk_started_ = false;
  need_submit_ = true;
  try_submit();
}

bool Discovery::try_submit() {
  Frame f;
  RequestOptions o;
  switch (phase_) {
    case Phase::WHO:
      f = make_dmp(hint_, self_, static_cast<uint8_t>(Device::STANDARD), 0x04, op::GET);
      o.multi_response = true;
      o.timeout_ms = 500;
      o.retries = 1;
      break;
    case Phase::TYPE:
      f = make_dmp(target(), self_, static_cast<uint8_t>(Device::CONTROLLER), 0x00, op::GET);
      break;
    case Phase::MAN: case Phase::PRD: case Phase::HWR: case Phase::FRM: case Phase::DSC:
      f = make_dmp(target(), self_, static_cast<uint8_t>(Device::STANDARD),
                   kInfoRegs[static_cast<uint8_t>(phase_) - static_cast<uint8_t>(Phase::MAN)], op::GET);
      o.retries = 1;
      break;
    case Phase::CMD_LIST:
    case Phase::REG_LIST: {
      if (!chunk_started_) {
        const uint8_t menu = static_cast<uint8_t>(Device::CONTROLLER);  // данные запроса INF-списка: тип устройства
        const bool ok = phase_ == Phase::CMD_LIST
                            ? chunk_.begin(target(), self_, static_cast<uint8_t>(Device::CONTROLLER), 0x08, nullptr, 0, op::GET_SUPP)
                            : chunk_.begin(target(), self_, static_cast<uint8_t>(Device::STANDARD), 0x10, &menu, 1, op::GET);
        if (!ok) { need_submit_ = false; return false; }
        chunk_started_ = true;
      }
      f = chunk_.next_request();
      o.retries = 1;
      break;
    }
    case Phase::STATUS:
      f = make_dmp(target(), self_, static_cast<uint8_t>(Device::CONTROLLER), 0x01, op::GET);
      o.retries = 1;
      break;
    default:
      need_submit_ = false;
      return false;
  }
  if (!engine_.submit(f, o, &Discovery::on_result_cb, this)) return false;  // очередь занята: повтор из loop()
  need_submit_ = false;
  return true;
}

void Discovery::loop(uint32_t now_ms) {
  now_ms_ = now_ms;
  if (need_submit_) try_submit();
  if (phase_ == Phase::FAILED) {
    uint32_t delay = 5000u << (attempt_ > 4 ? 3 : (attempt_ > 0 ? attempt_ - 1 : 0));  // 5, 10, 20, 40 с, далее 40 с
    if (delay > 60000u) delay = 60000u;
    if (static_cast<uint32_t>(now_ms - failed_at_ms_) >= delay) start(hint_, now_ms);
  }
}

const char *phase_name(Discovery::Phase p) {
  static const char *const kNames[] = {"IDLE", "WHO", "TYPE", "MAN", "PRD", "HWR", "FRM", "DSC",
                                       "CMD_LIST", "REG_LIST", "STATUS", "READY", "FAILED"};
  const unsigned i = static_cast<unsigned>(p);
  return i < sizeof(kNames) / sizeof(kNames[0]) ? kNames[i] : "?";
}

void Discovery::fail() {
  failed_phase_ = phase_;
  phase_ = Phase::FAILED;
  failed_at_ms_ = now_ms_;
  if (listener_) listener_->on_discovery(false, info_);
}

void Discovery::finish() {
  phase_ = Phase::READY;
  attempt_ = 0;
  if (listener_) listener_->on_discovery(true, info_);
}

void Discovery::on_result(Result r, const Frame *f) {
  DmpResponse rs;
  const bool parsed = r == Result::RESPONSE && f != nullptr && parse_dmp_response(*f, rs);
  const bool ok = parsed && rs.ok();
  const bool silent = r == Result::TIMEOUT || r == Result::DROPPED;
  // итог шага при неудаче: нет ответа, статус привода (например FD) или пусто
  const uint8_t fail_result = silent ? step::TIMEOUT : (parsed && !rs.ok() ? step::STATUS : step::EMPTY);
  const uint8_t fail_status = parsed ? rs.status : 0;
  switch (phase_) {
    case Phase::WHO:
      if (r == Result::RESPONSE && ok && rs.data_len >= 1) {
        if (rs.data[0] == 0x04 && !info_.has_controller) { info_.has_controller = true; info_.controller = f->from; }
        else if (rs.data[0] == 0x0A && !info_.has_receiver) { info_.has_receiver = true; info_.receiver = f->from; }
      } else if (r == Result::WINDOW_END) {
        mark(info_.has_controller ? step::OK : step::EMPTY);
        if (info_.has_controller) enter(Phase::TYPE); else fail();
      } else if (silent) {
        mark(step::TIMEOUT);
        fail();
      }
      break;
    case Phase::TYPE:
      if (!ok || rs.data_len < 1) { mark(ok ? step::EMPTY : fail_result, fail_status); fail(); break; }  // обязательный шаг
      mark(step::OK);
      info_.type = (rs.data[0] >= 1 && rs.data[0] <= 5) ? static_cast<AutomationType>(rs.data[0]) : AutomationType::UNKNOWN;
      enter(Phase::MAN);
      break;
    case Phase::MAN: case Phase::PRD: case Phase::HWR: case Phase::FRM: case Phase::DSC: {
      char *dst = phase_ == Phase::MAN ? info_.manufacturer : phase_ == Phase::PRD ? info_.product
                : phase_ == Phase::HWR ? info_.hardware : phase_ == Phase::FRM ? info_.firmware : info_.description;
      const size_t cap = phase_ == Phase::MAN ? sizeof(info_.manufacturer) : phase_ == Phase::PRD ? sizeof(info_.product)
                       : phase_ == Phase::HWR ? sizeof(info_.hardware) : phase_ == Phase::FRM ? sizeof(info_.firmware)
                       : sizeof(info_.description);
      if (ok) {
        copy_info(rs.data, rs.data_len, dst, cap);  // необязательный шаг: при ошибке остаётся пустая строка
        mark(dst[0] ? step::OK : step::EMPTY);
      } else {
        mark(fail_result, fail_status);
      }
      enter(static_cast<Phase>(static_cast<uint8_t>(phase_) + 1));
      break;
    }
    case Phase::CMD_LIST:
    case Phase::REG_LIST: {
      const bool cmd = phase_ == Phase::CMD_LIST;
      ChunkReader::State st = ChunkReader::State::ERROR;
      if (r == Result::RESPONSE && f != nullptr) st = chunk_.feed(*f);
      if (st == ChunkReader::State::CONTINUE) {
        need_submit_ = true;  // следующая страница с новым смещением
        try_submit();
        break;
      }
      if (st == ChunkReader::State::DONE) {
        const bool good = cmd ? parse_cmd_list(chunk_.data(), chunk_.size(), info_.caps)
                              : parse_reg_list(chunk_.data(), chunk_.size(), info_.caps);
        mark(good ? step::OK : step::EMPTY);
      } else if (silent) {
        mark(step::TIMEOUT);
      } else if (r == Result::RESPONSE && chunk_.error() == ChunkReader::Error::DEVICE_STATUS) {
        mark(step::STATUS, chunk_.device_status());
      } else {
        mark(step::EMPTY);
      }
      enter(cmd ? Phase::REG_LIST : Phase::STATUS);  // необязательный шаг: при ошибке список считается неизвестным
      break;
    }
    case Phase::STATUS: {
      GateState s;
      if (ok && gate_state_from_status(*f, s)) {
        info_.state = s;
        mark(step::OK);
      } else {
        mark(ok ? step::EMPTY : fail_result, fail_status);
      }
      finish();
      break;
    }
    default:
      break;
  }
}

size_t format_steps(const DeviceInfo &i, char *out, size_t cap) {
  if (cap == 0) return 0;
  size_t pos = 0;
  out[0] = '\0';
  for (uint8_t p = static_cast<uint8_t>(Discovery::Phase::WHO); p <= static_cast<uint8_t>(Discovery::Phase::STATUS); p++) {
    const char *name = phase_name(static_cast<Discovery::Phase>(p));
    const uint8_t res = i.step_result[p];
    if (p != static_cast<uint8_t>(Discovery::Phase::WHO)) put(out, cap, pos, ", ");
    switch (res) {
      case step::OK: put(out, cap, pos, "%s ok", name); break;
      case step::EMPTY: put(out, cap, pos, "%s empty", name); break;
      case step::TIMEOUT: put(out, cap, pos, "%s timeout", name); break;
      case step::STATUS: put(out, cap, pos, "%s %02X", name, i.step_status[p]); break;
      default: put(out, cap, pos, "%s -", name); break;
    }
  }
  return pos;
}

}  // namespace nice_t4
}  // namespace esphome
