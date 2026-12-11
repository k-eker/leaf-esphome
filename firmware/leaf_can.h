// Decodes the Nissan Leaf's EV-CAN broadcasts (2011-2017 cars, 500 kbit/s).
//
// Plain C++ with no ESPHome dependency, so tests/test_leaf_can.cpp can run it on a computer.
// Byte layouts were checked against two independent sources: the Open Vehicle Monitoring
// System's Leaf code and Dala's EV-CAN DBC files (see the README's credits).
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace leaf {

enum class Charge : uint8_t {
  UNKNOWN,
  IDLE,
  TIMER_WAIT,  // plugged in, waiting for the car's charge timer
  CHARGING,
  QUICK_CHARGING,
  FINISHED,
  INTERRUPTED,
};

inline const char *charge_name(Charge c) {
  switch (c) {
    case Charge::IDLE: return "Not charging";
    case Charge::TIMER_WAIT: return "Waiting for timer";
    case Charge::CHARGING: return "Charging";
    case Charge::QUICK_CHARGING: return "Rapid charging";
    case Charge::FINISHED: return "Finished";
    case Charge::INTERRUPTED: return "Interrupted";
    default: return "Unknown";
  }
}

// Why the battery controller is limiting power (0x5BC byte 5, top 3 bits).
inline const char *limit_name(uint8_t reason) {
  switch (reason) {
    case 0: return "None";
    case 1: return "Capacity drop";
    case 2: return "Battery fault";
    case 3: return "Battery hot";
    case 4: return "Battery cold";
    default: return "Unknown";
  }
}

// The IDs we keep the last raw frame of, for checking the decoding against the dashboard.
constexpr uint32_t WATCHED[] = {0x1DB, 0x55B, 0x5BC, 0x5C0, 0x390, 0x5BF, 0x54C};
constexpr size_t WATCHED_COUNT = sizeof(WATCHED) / sizeof(WATCHED[0]);

struct State {
  float soc_dash = NAN;        // % shown on the dashboard (0x1DB), AZE0 2013+ only
  float soc_bms = NAN;         // battery controller's own %, 0.1 steps (0x55B)
  int gids = -1;               // energy units left, ~80 Wh each (0x5BC)
  float soh = NAN;             // battery health % (0x5BC)
  int capacity_bars = -1;      // 0-12, the bars beside the dashboard gauge
  int charge_bars = -1;        // 0-12
  float pack_voltage = NAN;    // V
  float pack_current = NAN;    // A, positive = leaving the battery
  float battery_temp = NAN;    // C
  float outside_temp = NAN;    // C
  float charge_power = NAN;    // kW from the on-board charger (0x390, AZE0)
  float full_in_min = NAN;     // minutes to 100% for the chosen charge rate (0x5BC)
  bool pilot = false;          // the charger is offering power or a rapid charger is connected
  bool pilot_known = false;
  Charge charge = Charge::UNKNOWN;
  uint8_t limit_reason = 0xFF;
  bool aze0 = false;           // saw the 2013-2017 charger (0x390)
  bool ze0 = false;            // saw the 2011-2012 charger (0x5BF)

  uint32_t frames = 0;         // frames seen since boot
  uint32_t last_frame_ms = 0;  // millis() of the last frame

  uint8_t raw[WATCHED_COUNT][8] = {};
  uint8_t raw_len[WATCHED_COUNT] = {};
};

inline State &state() {
  static State s;
  return s;
}

// Settings the ESPHome config passes in (substitutions).
struct Config {
  uint8_t full_charge_slot = 8;  // 0x5BC time-to-full slot: 8 = 100% at 3.3 kW, 5 = 100% at 6.6 kW
};

inline Config &config() {
  static Config c;
  return c;
}

namespace detail {

inline void keep_raw(State &s, uint32_t id, const uint8_t *d, size_t n) {
  for (size_t i = 0; i < WATCHED_COUNT; i++) {
    if (WATCHED[i] == id) {
      size_t len = n > 8 ? 8 : n;
      for (size_t b = 0; b < len; b++) s.raw[i][b] = d[b];
      s.raw_len[i] = static_cast<uint8_t>(len);
      return;
    }
  }
}

// AZE0 capacity and charge bars are 0-15 in the top nibble, shown as 0-12 on the dashboard.
inline int bars_from_nibble(uint8_t nibble) {
  static const uint8_t map[16] = {0, 1, 2, 3, 4, 4, 5, 6, 7, 8, 8, 9, 10, 11, 12, 12};
  return map[nibble & 0x0F];
}

}  // namespace detail

// 0x1DB, battery controller, every 10 ms: pack current and voltage, dashboard %.
inline void on_1db(State &s, const uint8_t *d, size_t n) {
  if (n < 5) return;
  int16_t raw_current = static_cast<int16_t>((d[0] << 3) | ((d[1] & 0xE0) >> 5));
  if (raw_current & 0x0400) raw_current |= static_cast<int16_t>(0xF800);  // 11-bit sign
  uint16_t raw_voltage = static_cast<uint16_t>((d[2] << 2) | ((d[3] & 0xC0) >> 6));
  if (raw_voltage != 0x3FF) {  // all ones for ~0.6 s after the battery controller wakes
    s.pack_voltage = raw_voltage / 2.0f;
    s.pack_current = -raw_current / 2.0f;  // the car counts charging as positive; we flip it
  }
  uint8_t soc = d[4] & 0x7F;
  if (soc != 0x7F && soc <= 100) s.soc_dash = soc;
}

// 0x55B, battery controller, every 100 ms: its own state of charge in 0.1% steps.
inline void on_55b(State &s, const uint8_t *d, size_t n) {
  if (n < 2) return;
  uint16_t raw = static_cast<uint16_t>((d[0] << 2) | (d[1] >> 6));
  if (raw != 0x3FF && raw <= 1000) s.soc_bms = raw / 10.0f;
}

// 0x5BC, battery controller, every 100 ms: GIDs, health, bars, limit reason, time to full.
inline void on_5bc(State &s, const uint8_t *d, size_t n) {
  if (n < 8) return;
  uint16_t gids = static_cast<uint16_t>((d[0] << 2) | ((d[1] & 0xC0) >> 6));
  bool gids_is_capacity = (d[5] & 0x10) != 0;  // only 30 kWh+ packs send this
  if (gids != 1023 && !gids_is_capacity) s.gids = gids;

  uint8_t soh = d[4] >> 1;
  if (soh > 0 && soh <= 100) s.soh = soh;

  bool is_capacity = (d[4] & 0x01) != 0;
  int bars = -1;
  if (s.aze0) bars = detail::bars_from_nibble(d[2] >> 4);
  else if (s.ze0) bars = d[2] & 0x0F;
  if (bars >= 0 && bars <= 12) {
    if (is_capacity) s.capacity_bars = bars;
    else s.charge_bars = bars;
  }

  s.limit_reason = d[5] >> 5;

  uint8_t slot = static_cast<uint8_t>(((d[5] << 3) | (d[6] >> 5)) & 0x1F);
  uint16_t minutes = static_cast<uint16_t>(((d[6] << 8) | d[7]) & 0x1FFF);
  if (minutes != 0x1FFF && slot == config().full_charge_slot) s.full_in_min = minutes;
}

// 0x5C0, battery controller: battery temperature (when the top two bits of byte 0 are 01).
inline void on_5c0(State &s, const uint8_t *d, size_t n) {
  if (n < 3) return;
  if ((d[0] >> 6) == 1) s.battery_temp = (d[2] >> 1) - 40.0f;
}

// 0x390, on-board charger on 2013-2017 cars: charge power and state.
inline void on_390(State &s, const uint8_t *d, size_t n) {
  if (n < 7) return;
  s.aze0 = true;
  float power_w = static_cast<float>(((d[0] & 0x01) << 8) | d[1]) * 100.0f;
  bool ac = (d[3] & 0x20) != 0;
  bool rapid = (d[4] & 0x40) != 0;
  bool exporting = (d[0] >> 4) == 0x09;  // vehicle-to-grid; not charging
  s.pilot = (ac || rapid) && !exporting;
  s.pilot_known = true;
  s.charge_power = (ac || rapid) && !exporting ? power_w / 1000.0f : 0.0f;

  switch ((d[5] >> 1) & 0x3F) {
    case 0x01: s.charge = (rapid && !exporting) ? Charge::QUICK_CHARGING : Charge::IDLE; break;
    case 0x02: s.charge = Charge::FINISHED; break;
    case 0x04: s.charge = ac ? Charge::CHARGING : Charge::INTERRUPTED; break;
    case 0x08:
    case 0x09: s.charge = Charge::IDLE; break;
    case 0x0C: s.charge = Charge::TIMER_WAIT; break;
    default: break;
  }
}

// 0x5BF, on-board charger on 2011-2012 cars: charge state.
inline void on_5bf(State &s, const uint8_t *d, size_t n) {
  if (n < 5) return;
  if (s.aze0) return;  // AZE0 has 0x390 instead
  s.ze0 = true;
  switch (d[4]) {
    case 0x70:
    case 0x18: s.pilot = true; s.pilot_known = true; break;
    case 0x28: s.charge = Charge::IDLE; break;
    case 0x30: s.charge = Charge::TIMER_WAIT; break;
    case 0xB0: s.charge = Charge::QUICK_CHARGING; s.pilot = true; s.pilot_known = true; break;
    case 0x60: s.charge = Charge::CHARGING; s.pilot = true; s.pilot_known = true; break;
    case 0x40: s.charge = Charge::FINISHED; break;
    default: break;
  }
}

// 0x54C, climate control: outside temperature in half degrees.
inline void on_54c(State &s, const uint8_t *d, size_t n) {
  if (n < 7) return;
  if (d[6] != 0xFF) s.outside_temp = d[6] / 2.0f - 40.0f;
}

// Feed every frame from the bus in here.
inline void handle(State &s, uint32_t id, const uint8_t *d, size_t n, uint32_t now_ms) {
  s.frames++;
  s.last_frame_ms = now_ms;
  detail::keep_raw(s, id, d, n);
  switch (id) {
    case 0x1DB: on_1db(s, d, n); break;
    case 0x55B: on_55b(s, d, n); break;
    case 0x5BC: on_5bc(s, d, n); break;
    case 0x5C0: on_5c0(s, d, n); break;
    case 0x390: on_390(s, d, n); break;
    case 0x5BF: on_5bf(s, d, n); break;
    case 0x54C: on_54c(s, d, n); break;
    default: break;
  }
}

inline void handle(uint32_t id, const std::vector<uint8_t> &x, uint32_t now_ms) {
  handle(state(), id, x.data(), x.size(), now_ms);
}

// Plugged in: the charger is live, or the car says it is charging, waiting or finished.
inline bool plugged_in(const State &s) {
  return s.pilot || s.charge == Charge::CHARGING || s.charge == Charge::QUICK_CHARGING ||
         s.charge == Charge::TIMER_WAIT || s.charge == Charge::FINISHED;
}

inline float energy_kwh(const State &s, float wh_per_gid) {
  return s.gids < 0 ? NAN : s.gids * wh_per_gid / 1000.0f;
}

// ---- When to sleep ------------------------------------------------------------------------

enum class Wake : uint8_t { ASLEEP, CAR_AWAKE, BENCH };

// Below this the board is on USB power on a desk, not on the car.
constexpr float BENCH_VOLTS = 6.0f;
// Frames in the listening window that count as "the car is awake". Its network sends
// hundreds a second, so a handful of stray frames doesn't count.
constexpr uint32_t AWAKE_FRAMES = 20;

// Decided once, a few seconds after waking up.
inline Wake wake_reason(float v12, float awake_volts, uint32_t frames) {
  if (frames >= AWAKE_FRAMES) return Wake::CAR_AWAKE;
  if (!std::isnan(v12) && v12 >= awake_volts) return Wake::CAR_AWAKE;  // DC-DC is running
  if (!std::isnan(v12) && v12 < BENCH_VOLTS) return Wake::BENCH;
  return Wake::ASLEEP;
}

// Checked every few seconds while awake.
inline bool time_to_sleep(const State &s, float v12, float awake_volts, uint32_t now_ms,
                          uint32_t quiet_ms) {
  if (!std::isnan(v12) && v12 < BENCH_VOLTS) return false;
  if (!std::isnan(v12) && v12 >= awake_volts) return false;
  if (s.frames > 0 && now_ms - s.last_frame_ms < quiet_ms) return false;
  if (s.frames == 0 && now_ms < quiet_ms) return false;
  return true;
}

inline bool car_awake(const State &s, uint32_t now_ms) {
  return s.frames > 0 && now_ms - s.last_frame_ms < 5000;
}

#ifdef ESP_PLATFORM
}  // namespace leaf
#include <esp_sleep.h>
namespace leaf {
// True when CAN activity on the RX pin woke the chip (rather than the timer or power-on).
inline bool woke_from_can() { return esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_GPIO; }
#endif

// ---- Logging --------------------------------------------------------------------------------

// One line with every decoded value, then the last raw frame of each watched ID.
inline std::string summary(const State &s) {
  char line[256];
  std::snprintf(line, sizeof(line),
                "dash %.0f%% bms %.1f%% gids %d soh %.0f%% bars %d/%d %.1fV %.1fA batt %.0fC "
                "out %.1fC charge '%s' %.1fkW plug %d full_in %.0fmin gen %s frames %u",
                s.soc_dash, s.soc_bms, s.gids, s.soh, s.charge_bars, s.capacity_bars,
                s.pack_voltage, s.pack_current, s.battery_temp, s.outside_temp,
                charge_name(s.charge), s.charge_power, plugged_in(s) ? 1 : 0, s.full_in_min,
                s.aze0 ? "AZE0" : (s.ze0 ? "ZE0" : "?"), static_cast<unsigned>(s.frames));
  std::string out = line;
  for (size_t i = 0; i < WATCHED_COUNT; i++) {
    if (!s.raw_len[i]) continue;
    char part[40];
    int pos = std::snprintf(part, sizeof(part), "\n  %03X:", static_cast<unsigned>(WATCHED[i]));
    for (size_t b = 0; b < s.raw_len[i] && pos < static_cast<int>(sizeof(part)) - 4; b++)
      pos += std::snprintf(part + pos, sizeof(part) - pos, " %02X", s.raw[i][b]);
    out += part;
  }
  return out;
}

}  // namespace leaf
