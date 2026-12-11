// Runs the decoder on hand-built frames whose values are worked out from the byte layouts.
//   tests/run.sh
#include "../firmware/leaf_can.h"

#include <cstdio>

static int failures = 0;

#define CHECK(cond)                                                     \
  do {                                                                  \
    if (!(cond)) {                                                      \
      std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);       \
      failures++;                                                       \
    }                                                                   \
  } while (0)

static bool near(float a, float b, float tol = 0.01f) { return std::fabs(a - b) <= tol; }

static void feed(leaf::State &s, uint32_t id, std::vector<uint8_t> d, uint32_t ms = 1000) {
  leaf::handle(s, id, d.data(), d.size(), ms);
}

static void pack_current_voltage_and_dash_soc() {
  leaf::State s;
  // 380.0 V -> raw 760 = 0x2F8: byte 2 = 0xBE, byte 3 top bits = 00.
  // Charging at 10 A -> the car's raw value is +20 = 0x014: byte 0 = 0x02, byte 1 top bits = 100.
  // Dashboard 57% in byte 4's low 7 bits (top bit set to check it's masked off).
  feed(s, 0x1DB, {0x02, 0x80, 0xBE, 0x00, 0x80 | 57, 0x00, 0x00, 0x00});
  CHECK(near(s.pack_voltage, 380.0f));
  CHECK(near(s.pack_current, -10.0f));  // negative = going into the battery
  CHECK(near(s.soc_dash, 57.0f));

  // Driving, 45.5 A out: raw -91 in 11 bits = 0x7A5: byte 0 = 0xF4, byte 1 top bits = 101.
  feed(s, 0x1DB, {0xF4, 0xA0, 0xBE, 0x00, 56, 0x00, 0x00, 0x00});
  CHECK(near(s.pack_current, 45.5f));
  CHECK(near(s.soc_dash, 56.0f));
}

static void filler_values_are_ignored() {
  leaf::State s;
  feed(s, 0x1DB, {0x02, 0x80, 0xBE, 0x00, 57, 0, 0, 0});
  // Voltage all ones (just woke up) and dashboard 0x7F: keep the old values.
  feed(s, 0x1DB, {0x00, 0x00, 0xFF, 0xC0, 0x7F, 0, 0, 0});
  CHECK(near(s.pack_voltage, 380.0f));
  CHECK(near(s.pack_current, -10.0f));
  CHECK(near(s.soc_dash, 57.0f));

  feed(s, 0x55B, {0xFF, 0xC0, 0, 0, 0, 0, 0, 0});  // 0x3FF
  CHECK(std::isnan(s.soc_bms));

  feed(s, 0x5BC, {0xFF, 0xC0, 0, 0, 0, 0, 0xFF, 0xFF});  // GIDs 1023
  CHECK(s.gids == -1);
}

static void bms_soc() {
  leaf::State s;
  // 58.6% -> raw 586 = 0x24A: byte 0 = 0x92, byte 1 top bits = 10.
  feed(s, 0x55B, {0x92, 0x80, 0xAA, 0, 0, 0, 0, 0});
  CHECK(near(s.soc_bms, 58.6f));
}

static void gids_health_bars_and_time_to_full() {
  leaf::State s;
  // Learn it's a 2013-2017 car from the charger message first.
  feed(s, 0x390, {0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00});

  // GIDs 160 = 0x0A0: byte 0 = 0x28, byte 1 top bits = 00.
  // Byte 2 top nibble 12 -> 10 bars. Byte 4 = health 82 << 1 | 1 (capacity bars).
  // Byte 5: limit reason 0, not "max GIDs", slot 8 = 0b01000: bits 1-0 of byte 5 = 01,
  // top 3 bits of byte 6 = 000. Byte 6 low 5 bits + byte 7 = 245 minutes.
  feed(s, 0x5BC, {0x28, 0x00, 0xC0, 0x00, (82 << 1) | 1, 0x01, 0x00, 0xF5});
  CHECK(s.gids == 160);
  CHECK(near(s.soh, 82.0f));
  CHECK(s.capacity_bars == 10);
  CHECK(s.charge_bars == -1);
  CHECK(s.limit_reason == 0);
  CHECK(near(s.full_in_min, 245.0f));
  CHECK(near(leaf::energy_kwh(s, 80.0f), 12.8f));

  // Same message with the charge-bars flag: byte 2 top nibble 7 -> 6 bars.
  // Slot 5 (6.6 kW) = 0b00101: byte 5 bits 1-0 = 00, byte 6 top bits = 101; not our slot.
  feed(s, 0x5BC, {0x28, 0x00, 0x70, 0x00, (82 << 1), 0x00, 0xA0, 0x10});
  CHECK(s.charge_bars == 6);
  CHECK(s.capacity_bars == 10);
  CHECK(near(s.full_in_min, 245.0f));  // unchanged

  // Battery hot (reason 3 in the top 3 bits of byte 5).
  feed(s, 0x5BC, {0x28, 0x00, 0x70, 0x00, (82 << 1), 0x60, 0xFF, 0xFF});
  CHECK(s.limit_reason == 3);
  CHECK(std::string(leaf::limit_name(s.limit_reason)) == "Battery hot");
}

static void max_gids_frames_are_not_remaining_energy() {
  leaf::State s;
  // Bigger packs send total capacity with byte 5 bit 4 set; that's not what's left.
  feed(s, 0x5BC, {0x60, 0x00, 0, 0, 0, 0x10, 0xFF, 0xFF});
  CHECK(s.gids == -1);
}

static void bars_wait_until_the_generation_is_known() {
  leaf::State s;
  feed(s, 0x5BC, {0x28, 0x00, 0xC0, 0x00, (82 << 1) | 1, 0x00, 0xFF, 0xFF});
  CHECK(s.capacity_bars == -1);
  // A 2011-2012 car uses the low nibble directly.
  feed(s, 0x5BF, {0, 0, 0, 0, 0x28, 0, 0, 0});
  feed(s, 0x5BC, {0x28, 0x00, 0x0B, 0x00, (82 << 1) | 1, 0x00, 0xFF, 0xFF});
  CHECK(s.ze0);
  CHECK(s.capacity_bars == 11);
}

static void battery_and_outside_temperature() {
  leaf::State s;
  feed(s, 0x5C0, {0x40, 0x00, (12 + 40) * 2, 0, 0, 0, 0, 0});
  CHECK(near(s.battery_temp, 12.0f));
  // Other multiplexed values (top bits 10, 11) don't touch it.
  feed(s, 0x5C0, {0x80, 0x00, 0x10, 0, 0, 0, 0, 0});
  CHECK(near(s.battery_temp, 12.0f));

  feed(s, 0x54C, {0, 0, 0, 0, 0, 0, (8 + 40) * 2 + 1, 0});  // 8.5 C
  CHECK(near(s.outside_temp, 8.5f));
  feed(s, 0x54C, {0, 0, 0, 0, 0, 0, 0xFF, 0});
  CHECK(near(s.outside_temp, 8.5f));
}

static void charger_states_2013_on() {
  leaf::State s;
  // 3.3 kW (raw 33), AC relay on (byte 3 bit 5), status 0x04 charging in byte 5 bits 6-1.
  feed(s, 0x390, {0x00, 33, 0x00, 0x30, 0x00, 0x04 << 1, 0x21, 0x00});
  CHECK(s.aze0);
  CHECK(s.charge == leaf::Charge::CHARGING);
  CHECK(near(s.charge_power, 3.3f));
  CHECK(leaf::plugged_in(s));

  // Waiting for the car's timer: relay off, status 0x0C.
  feed(s, 0x390, {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C << 1, 0x00, 0x00});
  CHECK(s.charge == leaf::Charge::TIMER_WAIT);
  CHECK(near(s.charge_power, 0.0f));
  CHECK(leaf::plugged_in(s));

  // Finished.
  feed(s, 0x390, {0x00, 0x00, 0x00, 0x00, 0x00, 0x02 << 1, 0x00, 0x00});
  CHECK(s.charge == leaf::Charge::FINISHED);

  // Unplugged and idle.
  feed(s, 0x390, {0x00, 0x00, 0x00, 0x00, 0x00, 0x08 << 1, 0x00, 0x00});
  CHECK(s.charge == leaf::Charge::IDLE);
  CHECK(!leaf::plugged_in(s));

  // Rapid charger: QC relay (byte 4 bit 6), status 0x01.
  feed(s, 0x390, {0x00, 0x00, 0x00, 0x00, 0x40, 0x01 << 1, 0x00, 0x00});
  CHECK(s.charge == leaf::Charge::QUICK_CHARGING);
  CHECK(leaf::plugged_in(s));

  // Status 0x04 with no AC relay = charging was interrupted.
  feed(s, 0x390, {0x00, 0x00, 0x00, 0x00, 0x00, 0x04 << 1, 0x00, 0x00});
  CHECK(s.charge == leaf::Charge::INTERRUPTED);
}

static void old_charger_ignored_once_new_one_seen() {
  leaf::State s;
  feed(s, 0x390, {0x00, 0x00, 0x00, 0x00, 0x00, 0x08 << 1, 0x00, 0x00});
  feed(s, 0x5BF, {0, 0, 0, 0, 0x60, 0, 0, 0});
  CHECK(!s.ze0);
  CHECK(s.charge == leaf::Charge::IDLE);
}

static void short_frames_do_nothing() {
  leaf::State s;
  feed(s, 0x1DB, {0x02});
  feed(s, 0x5BC, {0x28, 0x00, 0xC0});
  CHECK(std::isnan(s.pack_voltage));
  CHECK(s.gids == -1);
  CHECK(s.frames == 2);
}

static void wake_decisions() {
  using leaf::Wake;
  CHECK(leaf::wake_reason(12.4f, 13.0f, 500) == Wake::CAR_AWAKE);  // network busy
  CHECK(leaf::wake_reason(13.8f, 13.0f, 0) == Wake::CAR_AWAKE);    // DC-DC on, network quiet
  CHECK(leaf::wake_reason(12.4f, 13.0f, 3) == Wake::ASLEEP);       // a few stray frames
  CHECK(leaf::wake_reason(0.1f, 13.0f, 0) == Wake::BENCH);         // USB on a desk
  CHECK(leaf::wake_reason(NAN, 13.0f, 0) == Wake::ASLEEP);

  leaf::State s;
  s.frames = 100;
  s.last_frame_ms = 10000;
  CHECK(!leaf::time_to_sleep(s, 12.4f, 13.0f, 30000, 60000));  // quiet for 20 s
  CHECK(leaf::time_to_sleep(s, 12.4f, 13.0f, 80000, 60000));   // quiet for 70 s
  CHECK(!leaf::time_to_sleep(s, 13.9f, 13.0f, 80000, 60000));  // still charging the 12 V
  CHECK(!leaf::time_to_sleep(s, 0.2f, 13.0f, 80000, 60000));   // on the bench
  CHECK(leaf::car_awake(s, 12000));
  CHECK(!leaf::car_awake(s, 16000));

  leaf::State quiet;
  CHECK(!leaf::time_to_sleep(quiet, 12.4f, 13.0f, 5000, 60000));  // just booted
  CHECK(leaf::time_to_sleep(quiet, 12.4f, 13.0f, 61000, 60000));
}

static void summary_lists_raw_frames() {
  leaf::State s;
  feed(s, 0x55B, {0x92, 0x80, 0xAA, 0, 0, 0, 0, 0});
  std::string text = leaf::summary(s);
  CHECK(text.find("bms 58.6%") != std::string::npos);
  CHECK(text.find("55B: 92 80 AA 00 00 00 00 00") != std::string::npos);
}

int main() {
  pack_current_voltage_and_dash_soc();
  filler_values_are_ignored();
  bms_soc();
  gids_health_bars_and_time_to_full();
  max_gids_frames_are_not_remaining_energy();
  bars_wait_until_the_generation_is_known();
  battery_and_outside_temperature();
  charger_states_2013_on();
  old_charger_ignored_once_new_one_seen();
  short_frames_do_nothing();
  wake_decisions();
  summary_lists_raw_frames();
  if (failures) {
    std::printf("%d check(s) failed\n", failures);
    return 1;
  }
  std::printf("all decoder tests passed\n");
  return 0;
}
