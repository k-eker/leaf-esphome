# Leaf ESPHome

Your older Nissan Leaf's real battery level and charging status in Home Assistant, from about
£20 of parts you solder together yourself.

Nissan switched off the NissanConnect EV app for Leafs built before 2019 on 30 March 2026, and
with it the old Home Assistant integration. This gets the same data straight from the car
instead: a small ESP32 plugs into the OBD-II port, listens to the car's battery and charger
messages and sends them to Home Assistant over your Wi-Fi. There's no cloud and no account.

> **Status: not yet tested on a car.** The message decoding follows two independent public
> references (see Credits) and has unit tests, and the firmware compiles. The first car is a
> 2015 24 kWh Leaf. Until it has been checked there, treat the numbers with care, and please
> open an issue with your results.

## What you get

| Entity | What it is |
|---|---|
| **Battery** | The % on your dashboard |
| **Energy left** | kWh left in the pack, from the battery's own count (GIDs × 80 Wh) |
| **Range estimate** | Energy left × your miles per kWh (a setting) |
| **Charging** | Not charging, Waiting for timer, Charging, Rapid charging, Finished, Interrupted |
| **Plugged in** | On while a charger is connected |
| **Charge power** | kW going into the car |
| **Time to full** | The car's own estimate of minutes to 100% |
| **Battery health** | State of health %, like LeafSpy shows |
| **Capacity bars** | The bars beside the dashboard's battery gauge (0–12) |
| **Battery power** | kW in or out of the pack (negative while charging) |
| **Battery temperature**, **Outside temperature** | °C |
| **12V battery** | The small 12 V battery, which is what usually leaves old Leafs stranded |
| Battery (BMS), GIDs, Pack voltage, Pack current, Power limited, Car awake | Diagnostics |
| Stay awake | Keeps it from sleeping for 30 minutes, so you can update it over Wi-Fi |

## How it works

- The Leaf has two CAN networks on its OBD-II port. The battery and charger talk on **EV-CAN**
  (pins 12 and 13, 500 kbit/s), which ordinary OBD dongles don't connect to.
- The firmware is ESPHome with its CAN set to **listen-only**: it never sends anything to the
  car.
- When the car is off and asleep, the ESP32 sleeps too. It wakes when the car's network starts
  talking (you get in, or charging starts). Every 30 minutes it also wakes for a few seconds to
  send Home Assistant the 12 V battery's voltage.
- Home Assistant keeps the last values while it sleeps, so you still see the battery level of a
  parked car. While you're driving away from home Wi-Fi, the entities show as unavailable; they
  come back when you're home.

## Supported cars

| Car | Status |
|---|---|
| Leaf 2013–2017 (AZE0), 24 and 30 kWh | The main target |
| Leaf 2011–2012 (ZE0) | Should work, but these cars don't send the dashboard %, so use **Battery (BMS)** |
| Leaf 2018 on (ZE1) | No: a gateway blocks the battery messages at the OBD port |

## Build it

Parts, wiring and step-by-step: **[hardware/](hardware/README.md)**.

![Wiring diagram](hardware/wiring.svg)

## Flash it

You need ESPHome 2026.6 or later (`pip install esphome`, or the ESPHome Device Builder add-on
in Home Assistant).

```sh
cd firmware
cp secrets.example.yaml secrets.yaml   # put your Wi-Fi name and password in it
esphome run leaf.yaml                  # first time: the XIAO on USB
```

Home Assistant finds it on its own (Settings → Devices & services → ESPHome). Later updates
go over Wi-Fi, but only while it's awake: turn the car on, or plug it in to charge, then
switch on **Stay awake** and run `esphome run leaf.yaml` again.

## Settings

At the top of `firmware/leaf.yaml`:

| Setting | Default | |
|---|---|---|
| `v12_ratio` | 7.667 | Adjust until "12V battery" matches a multimeter |
| `awake_volts` | 13.0 | Above this the car is charging its 12 V battery, so it's awake |
| `quiet_seconds` | 60 | How long the car's network has to be quiet before it sleeps |
| `check_every` | 30min | How often it wakes to report the 12 V battery while the car sleeps |
| `wh_per_gid` | 80 | Energy per GID |
| `miles_per_kwh` | 4.0 | For the range estimate |
| `full_charge_slot` | 8 | Which "time to full" to show: 8 = 100% at 3.3 kW, 5 = 100% at 6.6 kW |

## First test

1. Turn the car on (Ready). Watch the logs with `esphome logs leaf.yaml`. Every 10 seconds you
   get one line of values and the last raw bytes of each message it reads.
2. Check that **Battery** matches the dashboard and **Outside temperature** is close to the
   dashboard's. **Pack voltage** should be roughly 330–400 V.
3. Plug in to charge. **Charging** should say Charging, and **Charge power** should match what
   your charger shows.
4. Turn the car off and unplug. About a minute later it should log "going to sleep", and the
   values should stay in Home Assistant.
5. Unlock or turn on the car. It should wake within seconds.

If a value looks wrong, open an issue with your car's year and battery size, what the
dashboard says, and the raw lines from the log (they look like `5BC: 28 00 C0 ...`).

## Home Assistant examples

[homeassistant/](homeassistant/) has a dashboard card and two automations: tell me when the car
reaches a charge level, and warn me when the 12 V battery is getting low.

## Safety

- Listen-only CAN, plus a pull-up that keeps the transmitter quiet while the ESP32 sleeps.
- Fuse the 12 V lead and fit the TVS diode. Pin 16 is live even with the car off.
- Remove the CAN board's 120 Ω termination resistor.
- This connects to your car's wiring. You build and use it at your own risk (see the licence).

## Plans

- Remote heating and cooling. On 2013–2016 cars this means sending the messages the Nissan
  box used to send, so it needs that box unplugged. It will be opt-in, and only once reading
  has been proven on real cars.
- Lower sleep current (put the CAN board in standby).
- A 3D-printed case.
- An optional second CAN board for the car's other network (odometer, the dashboard's range).

## Credits

- [Open Vehicle Monitoring System](https://github.com/openvehicles/Open-Vehicle-Monitoring-System-3)
  (MIT): its Nissan Leaf code, the reference for every message decoded here.
- [Dala's leaf_can_bus_messages](https://github.com/dalathegreat/leaf_can_bus_messages): DBC
  files and notes used to cross-check the byte layouts.
- [leaf-obd](https://leaf-obd.readthedocs.io/): the Leaf's diagnostic connector pinout.
- [ESPHome](https://esphome.io/).

Not affiliated with or endorsed by Nissan. Nissan and Leaf are trademarks of Nissan.

## Licence

MIT, see [LICENSE](LICENSE).
