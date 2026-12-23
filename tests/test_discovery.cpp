#include "test_util.h"
#include "t4_discovery.h"

#include <deque>
#include "t4_engine.h"

// Шина для тестов: виртуальное время, запись отправленных кадров, ввод принятых байтов.
struct BusStub : Transport {
  struct Tx {
    uint32_t t;
    bool brk;
    std::vector<uint8_t> data;
  };
  uint32_t t = 1000;
  std::deque<uint8_t> rx;
  std::vector<Tx> log;
  uint32_t now_ms() override { return t; }
  void send_break() override { log.push_back({t, true, {}}); }
  void write(const uint8_t *d, size_t n) override { log.push_back({t, false, std::vector<uint8_t>(d, d + n)}); }
  int read_byte() override {
    if (rx.empty())
      return -1;
    int b = rx.front();
    rx.pop_front();
    return b;
  }
  void inject(const std::vector<uint8_t> &v) {
    rx.push_back(0);
    for (uint8_t b : v)
      rx.push_back(b);
  }
  std::vector<Tx> frames() const {
    std::vector<Tx> r;
    for (auto &x : log)
      if (!x.brk)
        r.push_back(x);
    return r;
  }
};

static const Address SELF(0, 0x66), CTL(0, 0x03), RADIO(0, 0x0A), ALL(0, 0xFF);

// Привод и приёмник на шине: отвечает на запросы, используя настоящие кадры из набора векторов.
struct Drive {
  BusStub &tr;
  size_t seen = 0;
  bool controller_up = true, radio_up = true, unsupported_optional = false, no_type = false, silent_info = false;
  int who_requests = 0;
  std::vector<Frame> requests;
  explicit Drive(BusStub &t) : tr(t) {}

  void send(Frame r, Address from, const Frame &req) {
    r.to = req.from;
    r.from = from;
    tr.inject(enc(r));
  }
  void reply(const Frame &req, Address from, uint8_t run, uint8_t next, uint8_t status,
             const std::vector<uint8_t> &data) {
    Frame r;
    r.proto = static_cast<uint8_t>(Proto::DMP);
    r.msg_len = (uint8_t) (5 + data.size());
    r.msg[0] = req.msg[0];
    r.msg[1] = req.msg[1];
    r.msg[2] = run;
    r.msg[3] = next;
    r.msg[4] = status;
    for (size_t i = 0; i < data.size(); i++)
      r.msg[5 + i] = data[i];
    send(r, from, req);
  }
  void reply_str(const Frame &req, const char *s) {
    std::vector<uint8_t> d(s, s + strlen(s));
    d.push_back(0);
    reply(req, CTL, 0x19, (uint8_t) d.size(), 0, d);
  }
  void handle(const Frame &req) {
    DmpRequest q;
    if (!parse_dmp_request(req, q))
      return;
    requests.push_back(req);
    const uint8_t expect = (uint8_t) (q.op & ~run::REQ);
    if (q.device == 0x00 && q.reg == 0x04) {  // WHO
      who_requests++;
      if (!req.to.broadcast())
        return;
      if (controller_up)
        reply(req, CTL, 0x19, 1, 0, {0x04});
      if (radio_up)
        reply(req, RADIO, 0x19, 1, 0, {0x0A});
      return;
    }
    if (!controller_up || (req.to != CTL && !req.to.broadcast()))
      return;
    if (q.device == 0x04 && q.reg == 0x00 && no_type)
      return;  // привод откликнулся на WHO, но молчит дальше
    if (q.device == 0x04 && q.reg == 0x00) {
      reply(req, CTL, 0x19, 1, 0, {0x01});
      return;
    }  // откатные
    if (q.device == 0x00 && q.reg >= 0x08 && q.reg <= 0x0C) {
      if (silent_info)
        return;
      if (unsupported_optional) {
        reply(req, CTL, expect, 0, 0xFD, {});
        return;
      }
      static const char *const s[5] = {"Nice", "RB500HS", "HW 1.2", "1.2.3", "NewRobus"};
      reply_str(req, s[q.reg - 0x08]);
      return;
    }
    if (q.device == 0x04 && q.reg == 0x08 && q.op == op::GET_SUPP) {
      if (unsupported_optional) {
        reply(req, CTL, expect, 0, 0xFD, {});
        return;
      }
      send(F(V("Ответ: 25 команд (RB500HS)")), CTL, req);
      return;
    }
    if (q.device == 0x00 && q.reg == 0x10) {
      if (unsupported_optional) {
        reply(req, CTL, expect, 0, 0xFD, {});
        return;
      }
      const char *labels[] = {"блок 1", "блок 2", "блок 3", "блок 4", "блок 5", "последний блок"};
      send(F(V(labels[q.offset / 0x20])), CTL, req);
      return;
    }
    if (q.device == 0x04 && q.reg == 0x01) {
      send(F(V("Ответ: закрыто (05)")), CTL, req);
      return;
    }
  }
  void pump() {
    auto fr = tr.frames();
    for (; seen < fr.size(); seen++)
      handle(F(fr[seen].data));
  }
};

struct Listener : DiscoveryListener {
  int ready = 0, failed = 0;
  void on_discovery(bool ok, const DeviceInfo &) override {
    if (ok)
      ready++;
    else
      failed++;
  }
};

static void spin(Discovery &d, T4Engine &e, BusStub &tr, Drive &dr, uint32_t ms) {
  for (uint32_t i = 0; i < ms; i += 10) {
    tr.t += 10;
    e.loop();
    d.loop(tr.t);
    dr.pump();
  }
}

struct Rig {
  BusStub tr;
  T4Engine e;
  Discovery d;
  Drive dr;
  Listener l;
  Rig() : e(tr, SELF), d(e), dr(tr) {
    d.set_self(SELF);
    d.set_listener(&l);
  }
};

TEST(discovery_reads_full_rb500hs_profile) {
  Rig r;
  r.d.start(ALL, r.tr.t);
  spin(r.d, r.e, r.tr, r.dr, 8000);
  CHECK(r.d.ready());
  CHECK_EQ(r.l.ready, 1);
  CHECK_EQ(r.l.failed, 0);
  const DeviceInfo &i = r.d.info();
  CHECK(i.has_controller && i.controller == CTL);
  CHECK(i.has_receiver && i.receiver == RADIO);
  CHECK(i.type == AutomationType::SLIDING);
  CHECK(strcmp(i.manufacturer, "Nice") == 0);
  CHECK(strcmp(i.product, "RB500HS") == 0);
  CHECK(strcmp(i.hardware, "HW 1.2") == 0);
  CHECK(strcmp(i.firmware, "1.2.3") == 0);
  CHECK(strcmp(i.description, "NewRobus") == 0);
  CHECK(i.state == GateState::CLOSED);
  CHECK(i.caps.cmd_valid);
  CHECK_EQ(i.caps.cmd_count(), 25u);
  CHECK(i.caps.supports_cmd(cmd::SBS) && i.caps.supports_cmd(0x1C));
  CHECK(!i.caps.supports_cmd(0x08));  // частичного закрытия в списке нет
  CHECK(i.caps.reg_valid);
  CHECK(i.caps.has_reg(0x80) && i.caps.has_reg(0x81) && i.caps.has_reg(0xD1));
  CHECK(!i.caps.has_reg(0xF1));  // узел меню, не регистр
  CHECK(i.caps.is_readonly(0x03) && i.caps.is_readonly(0x12) && !i.caps.is_readonly(0x80));
  // число регистров сверяется с независимым подсчётом по сырым данным вектора
  unsigned expect = 0;
  const char *labels[] = {"блок 1", "блок 2", "блок 3", "блок 4", "блок 5", "последний блок"};
  std::vector<uint8_t> all;
  for (const char *l : labels) {
    Frame f = F(V(l));
    DmpResponse rs;
    parse_dmp_response(f, rs);
    all.insert(all.end(), rs.data, rs.data + rs.data_len);
  }
  for (size_t k = 0; k + 1 < all.size(); k += 2)
    if (all[k] == 0x32 || all[k] == 0x33 || all[k] == 0x12 || all[k] == 0x13)
      expect++;
  CHECK_EQ(i.caps.reg_count(), expect);
}

TEST(discovery_retries_with_backoff_until_drive_appears) {
  Rig r;
  r.dr.controller_up = false;
  r.dr.radio_up = false;
  r.d.start(ALL, r.tr.t);
  spin(r.d, r.e, r.tr, r.dr, 4000);
  CHECK(r.d.phase() == Discovery::Phase::FAILED);
  CHECK(r.d.failed_phase() == Discovery::Phase::WHO);
  CHECK(strcmp(phase_name(r.d.failed_phase()), "WHO") == 0);
  CHECK_EQ(r.l.failed, 1);
  int before = r.dr.who_requests;
  spin(r.d, r.e, r.tr, r.dr, 7000);  // повтор через 5 с
  CHECK(r.dr.who_requests > before);
  CHECK(r.l.failed >= 2);
  r.dr.controller_up = true;
  r.dr.radio_up = true;
  spin(r.d, r.e, r.tr, r.dr, 30000);
  CHECK(r.d.ready());
  CHECK_EQ(r.d.attempts(), 0);
}

TEST(discovery_without_controller_fails_even_if_receiver_answers) {
  Rig r;
  r.dr.controller_up = false;
  r.d.start(ALL, r.tr.t);
  spin(r.d, r.e, r.tr, r.dr, 3000);
  CHECK(r.d.phase() == Discovery::Phase::FAILED);
  CHECK(r.d.info().has_receiver && r.d.info().receiver == RADIO);  // приёмник найден, но привода нет
}

TEST(discovery_optional_steps_may_be_unsupported) {
  Rig r;
  r.dr.unsupported_optional = true;
  r.d.start(ALL, r.tr.t);
  spin(r.d, r.e, r.tr, r.dr, 12000);
  CHECK(r.d.ready());
  const DeviceInfo &i = r.d.info();
  CHECK(i.type == AutomationType::SLIDING);
  CHECK(i.product[0] == '\0' && i.firmware[0] == '\0');
  CHECK(!i.caps.cmd_valid && !i.caps.reg_valid);
  CHECK(i.caps.supports_cmd(0x0D));  // список неизвестен: команды не блокируются
  CHECK(i.state == GateState::CLOSED);
}

TEST(discovery_with_explicit_target_skips_who) {
  Rig r;
  r.d.start(CTL, r.tr.t);
  spin(r.d, r.e, r.tr, r.dr, 8000);
  CHECK(r.d.ready());
  CHECK_EQ(r.dr.who_requests, 0);
  CHECK(!r.d.info().has_receiver);
  CHECK(r.dr.requests[0].msg[0] == 0x04 && r.dr.requests[0].msg[1] == 0x00 && r.dr.requests[0].to == CTL);
}

TEST(discovery_waits_when_queue_is_full) {
  Rig r;
  Frame f = F(V("GET автозакрывание (80)"));
  for (int i = 0; i < T4Engine::QUEUE_SIZE; i++)
    r.e.submit(f, RequestOptions(), nullptr, nullptr);
  r.d.start(ALL, r.tr.t);  // очередь занята: отправка откладывается
  CHECK(r.d.phase() == Discovery::Phase::WHO);
  spin(r.d, r.e, r.tr, r.dr, 20000);
  CHECK(r.d.ready());
}

TEST(copy_info_variants) {
  char out[24];
  const uint8_t text[] = {'S', 'O', 'A', '2', 'R', '1', '0', 0, 0};
  copy_info(text, sizeof(text), out, sizeof(out));
  CHECK(strcmp(out, "SOA2R10") == 0);
  const uint8_t ff[] = {0xFF, 0xFF};
  copy_info(ff, 2, out, sizeof(out));
  CHECK(out[0] == '\0');
  copy_info(nullptr, 0, out, sizeof(out));
  CHECK(out[0] == '\0');
  const uint8_t bin[] = {0x01, 0x02, 0x0A};
  copy_info(bin, 3, out, sizeof(out));
  CHECK(strcmp(out, "01 02 0A") == 0);
  const uint8_t quote[] = {'a', '"', 'b', '\\', ' '};
  copy_info(quote, 5, out, sizeof(out));
  CHECK(strcmp(out, "a'b/") == 0);  // безопасно для JSON, хвостовой пробел убран
  char tiny[4];
  const uint8_t longtext[] = {'A', 'B', 'C', 'D', 'E', 'F'};
  copy_info(longtext, 6, tiny, sizeof(tiny));
  CHECK(strcmp(tiny, "ABC") == 0);
}

TEST(parse_lists_reject_bad_input) {
  Capabilities c;
  const uint8_t good[] = {0x01, 0x00, 0xF2, 0x61, 0x03, 0x01, 0x02, 0x1C};
  CHECK(parse_cmd_list(good, sizeof(good), c));
  CHECK(c.cmd_valid);
  CHECK_EQ(c.cmd_count(), 3u);
  CHECK(c.has_cmd(0x1C));
  Capabilities c2;
  const uint8_t wrong_type[] = {0x01, 0x00, 0x01, 0x41, 0x02, 0x00, 0x01};  // дескриптор регистра 80, не список команд
  CHECK(!parse_cmd_list(wrong_type, sizeof(wrong_type), c2));
  CHECK(!c2.cmd_valid);
  const uint8_t truncated[] = {0x01, 0x00, 0xF2, 0x61, 0x05, 0x01};
  CHECK(!parse_cmd_list(truncated, sizeof(truncated), c2));
  CHECK(!parse_cmd_list(nullptr, 0, c2));
  Capabilities c3;
  const uint8_t regs[] = {0x00, 0x00, 0x39, 0xF0, 0x32, 0x0A, 0x12, 0x03, 0x3A, 0xF3, 0x33, 0x24, 0x13, 0x12};
  CHECK(parse_reg_list(regs, sizeof(regs), c3));
  CHECK_EQ(c3.reg_count(), 4u);
  CHECK(c3.has_reg(0x0A) && !c3.is_readonly(0x0A) && c3.is_readonly(0x03) && c3.has_reg(0x24) && c3.is_readonly(0x12));
  CHECK(!c3.has_reg(0xF0) && !c3.has_reg(0xF3));
  Capabilities c4;
  const uint8_t empty[] = {0x00, 0x00};
  CHECK(!parse_reg_list(empty, sizeof(empty), c4));
  CHECK(!c4.reg_valid);
}

TEST(menu_json_is_short_and_well_formed) {
  Rig r;
  r.d.start(ALL, r.tr.t);
  spin(r.d, r.e, r.tr, r.dr, 8000);
  char js[256];
  size_t n = format_menu_json(r.d.info(), js, sizeof(js));
  CHECK_EQ(n, strlen(js));
  CHECK(n > 40 && n <= 255);
  CHECK(js[0] == '{' && js[n - 1] == '}');
  CHECK(strstr(js, "\"type\":\"sliding\"") != nullptr);
  CHECK(strstr(js, "\"product\":\"RB500HS\"") != nullptr);
  CHECK(strstr(js, "\"commands\":[1,2,3,4,5,6,7,") != nullptr);
  int depth = 0;
  for (size_t k = 0; k < n; k++) {
    if (js[k] == '{' || js[k] == '[')
      depth++;
    if (js[k] == '}' || js[k] == ']')
      depth--;
    CHECK(depth >= 0);
  }
  CHECK_EQ(depth, 0);
  char small[40];  // обрезка не ломает буфер
  size_t m = format_menu_json(r.d.info(), small, sizeof(small));
  CHECK(m < sizeof(small));
}

TEST(caps_lines_cover_everything_without_overflow) {
  Rig r;
  r.d.start(ALL, r.tr.t);
  spin(r.d, r.e, r.tr, r.dr, 8000);
  const Capabilities &c = r.d.info().caps;
  const size_t caps[] = {72, 16, 6};
  for (size_t cap : caps) {
    for (int regs = 0; regs < 2; regs++) {
      char line[72];
      unsigned next = 0, tokens = 0, ro = 0, guard = 0;
      size_t n;
      while ((n = format_caps_line(c, regs != 0, next, line, cap)) > 0 && guard++ < 1000) {
        CHECK(n < cap);
        CHECK_EQ(strlen(line), n);
        tokens++;  // записи разделены одним пробелом
        for (size_t k = 0; k < n; k++) {
          if (line[k] == ' ')
            tokens++;
          if (line[k] == 'R')
            ro++;
        }
      }
      CHECK(guard < 1000);
      CHECK_EQ(tokens, regs ? c.reg_count() : c.cmd_count());  // ни одна запись не потеряна и не повторена
      unsigned want_ro = 0;
      for (unsigned k = 0; k < 256; k++)
        if (c.has_reg((uint8_t) k) && c.is_readonly((uint8_t) k))
          want_ro++;
      CHECK_EQ(ro, regs ? want_ro : 0u);
    }
  }
}

TEST(caps_line_with_tiny_buffer_terminates) {
  Capabilities c;
  c.set_cmd(1);
  c.set_cmd(2);
  char b[3];
  unsigned next = 0;
  CHECK_EQ(format_caps_line(c, false, next, b, sizeof(b)),
           0u);  // запись не помещается: пустая строка, без записи за границу
  CHECK_EQ(format_caps_line(c, false, next, b, 0), 0u);
}

TEST(discovery_reports_the_phase_where_it_stopped) {
  Rig r;
  r.dr.no_type = true;  // WHO прошёл, тип привода не приходит
  r.d.start(ALL, r.tr.t);
  spin(r.d, r.e, r.tr, r.dr, 4000);
  CHECK(r.d.phase() == Discovery::Phase::FAILED);
  CHECK(r.d.failed_phase() == Discovery::Phase::TYPE);
  CHECK(strcmp(phase_name(Discovery::Phase::TYPE), "TYPE") == 0);
  CHECK(strcmp(phase_name(Discovery::Phase::STATUS), "STATUS") == 0);
  CHECK(r.d.info().has_controller);  // адрес привода известен и для команд
}

static unsigned P(Discovery::Phase p) { return static_cast<unsigned>(p); }

TEST(discovery_records_step_outcomes) {
  Rig r;
  r.d.start(ALL, r.tr.t);
  spin(r.d, r.e, r.tr, r.dr, 8000);
  CHECK(r.d.ready());
  const DeviceInfo &i = r.d.info();
  for (unsigned p = P(Discovery::Phase::WHO); p <= P(Discovery::Phase::STATUS); p++)
    CHECK_EQ(i.step_result[p], step::OK);
  char s[200];
  size_t n = format_steps(i, s, sizeof(s));
  CHECK_EQ(n, strlen(s));
  CHECK(strncmp(s, "WHO ok, TYPE ok, MAN ok", 23) == 0);
  CHECK(strstr(s, "CMD_LIST ok, REG_LIST ok, STATUS ok") != nullptr);
}

TEST(discovery_step_outcomes_for_unsupported_and_silent_steps) {
  Rig r;
  r.dr.unsupported_optional = true;
  r.d.start(ALL, r.tr.t);
  spin(r.d, r.e, r.tr, r.dr, 12000);
  CHECK(r.d.ready());
  const DeviceInfo &u = r.d.info();
  CHECK_EQ(u.step_result[P(Discovery::Phase::MAN)], step::STATUS);
  CHECK_EQ(u.step_status[P(Discovery::Phase::MAN)], 0xFD);
  CHECK_EQ(u.step_result[P(Discovery::Phase::CMD_LIST)], step::STATUS);
  CHECK_EQ(u.step_status[P(Discovery::Phase::REG_LIST)], 0xFD);
  CHECK_EQ(u.step_result[P(Discovery::Phase::TYPE)], step::OK);
  char s[200];
  format_steps(u, s, sizeof(s));
  CHECK(strstr(s, "MAN FD, PRD FD, HWR FD, FRM FD, DSC FD, CMD_LIST FD, REG_LIST FD, STATUS ok") != nullptr);

  Rig q;
  q.dr.silent_info = true;  // привод молчит на строки идентификации
  q.d.start(ALL, q.tr.t);
  spin(q.d, q.e, q.tr, q.dr, 20000);
  CHECK(q.d.ready());
  CHECK_EQ(q.d.info().step_result[P(Discovery::Phase::MAN)], step::TIMEOUT);
  CHECK_EQ(q.d.info().step_result[P(Discovery::Phase::DSC)], step::TIMEOUT);
  CHECK_EQ(q.d.info().step_result[P(Discovery::Phase::CMD_LIST)], step::OK);  // списки при этом пришли
  format_steps(q.d.info(), s, sizeof(s));
  CHECK(strstr(s, "MAN timeout") != nullptr);
}

TEST(discovery_marks_empty_strings_and_failed_type) {
  Rig r;
  r.dr.no_type = true;
  r.d.start(ALL, r.tr.t);
  spin(r.d, r.e, r.tr, r.dr, 4000);
  CHECK(r.d.phase() == Discovery::Phase::FAILED);
  CHECK_EQ(r.d.info().step_result[P(Discovery::Phase::WHO)], step::OK);
  CHECK_EQ(r.d.info().step_result[P(Discovery::Phase::TYPE)], step::TIMEOUT);
  char s[200];
  format_steps(r.d.info(), s, sizeof(s));
  CHECK(strstr(s, "TYPE timeout, MAN -") != nullptr);  // дальше этапы не запускались
  char tiny[12];
  CHECK(format_steps(r.d.info(), tiny, sizeof(tiny)) < sizeof(tiny));
}
