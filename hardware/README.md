# Building it

About £20–25 of parts and an hour with a soldering iron. You also need a multimeter.

![Wiring diagram](wiring.svg)

## Parts

| Part | Notes | About |
|---|---|---|
| Seeed Studio XIAO ESP32-C3 | Comes with an external Wi-Fi antenna, which you'll want: the car's body blocks Wi-Fi | £5 |
| SN65HVD230 CAN transceiver board | Any 3.3 V board. Most have a 120 Ω resistor between CANH and CANL; remove it (see below) | £3 |
| OBD-II male plug, 16 pin | A plug with flying leads, or a "DIY OBD-II plug" with a shell to build into | £5 |
| 5 V step-down converter | Rated for at least 36 V in, with a low idle current, e.g. Pololu D36V6F5. Avoid boards rated for only 23 V | £6 |
| 1 A fuse and inline holder | On the 12 V lead, as close to the plug as you can | £2 |
| SMBJ18A TVS diode | Soaks up voltage spikes on the car's 12 V | <£1 |
| 1N5817 Schottky diode | Between the converter and the XIAO's 5V pin, so USB and the car can't feed each other | <£1 |
| Resistors: 100 kΩ, 15 kΩ, 10 kΩ | Any ¼ W | pennies |
| 100 nF ceramic capacitor | Smooths the 12 V reading | pennies |
| Small perfboard, wire, heat shrink | Twisted pair for CAN high and low | £2 |

## Connections

| From | To | Why |
|---|---|---|
| OBD pin 16 (+12 V, always on) | fuse → TVS to ground → converter in | Power. Pin 16 stays live with the car off |
| OBD pins 4 and 5 | ground | |
| Converter 5 V out | 1N5817 → XIAO **5V** | |
| Fused 12 V | 100 kΩ → XIAO **D1** (GPIO3) → 15 kΩ → ground, 100 nF from D1 to ground | Measures the 12 V battery; 15 V in gives about 2 V on the pin |
| XIAO **3V3** | CAN board 3V3 | |
| XIAO **D3** (GPIO5) | CAN board CTX (TX / D) | Plus a **10 kΩ pull-up from D3 to 3V3**. Don't skip it: it keeps the transmitter quiet while the XIAO sleeps |
| XIAO **D2** (GPIO4) | CAN board CRX (RX / R) | Also wakes the XIAO when the car's network starts talking |
| CAN board CANH | OBD pin **13** | EV-CAN high |
| CAN board CANL | OBD pin **12** | EV-CAN low |

Pins 12 and 13 are the Leaf's EV-CAN network, where the battery and charger talk. Ordinary OBD
dongles only use pins 6 and 14, which is a different network, so they can't see this data.

## Steps

1. **Check Wi-Fi first.** Park where the car usually sits, put your phone in the driver's
   footwell by the OBD port (under the dashboard, driver's side) and see if it holds your
   home Wi-Fi. If it's weak, plan to run the antenna up behind the dashboard trim, or add a
   Wi-Fi access point nearer the car.
2. **Remove the CAN board's 120 Ω resistor.** The car's network already has its own. It's
   usually a small part marked `121` next to the CANH/CANL pins. Before: about 120 Ω between
   CANH and CANL. After: much more (kΩ).
3. **Solder it up** as above. Keep the CAN pair twisted and under 30 cm.
4. **Test on the bench with 12 V** (a bench supply or a 12 V adapter on pin 16 and ground).
   You should see 5 V out of the converter and about 1.57 V on D1.
5. **Flash it over USB** (see the main README). On USB alone it stays awake, so you can work
   on it.
6. **Plug it into the car.** Turn the car on and follow "First test" in the main README.
7. **Calibrate the 12 V reading:** measure the car's 12 V battery with a multimeter and change
   `v12_ratio` in `firmware/leaf.yaml` until "12V battery" matches.

## Power use

While the car sleeps, the XIAO sleeps too. It wakes when the car's network does, and every 30
minutes for a few seconds to report the 12 V battery over Wi-Fi. While it's asleep, the CAN board, the converter and the
voltage divider still draw a little: it should be a few mA, or roughly 0.1 Ah a day. Measure
yours with a multimeter in series with pin 16, and please share the number in an issue. If
you leave the car parked for more than a month, unplug it.
