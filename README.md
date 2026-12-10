# HouseMe! firmware

ESP32 code for the sensor nodes in the HouseMe! scale model: a student housing building made from
shipping containers (Fontys ICT, semester 1, block 3, Challenge 3).

| | |
| --- | --- |
| **Written by** | Josip (common area and entrance nodes, the shared firmware, test sketches, USB relay) |
| **Team** | Adam, Andrei, Joensley, Josip, Kaloyan, Vivien |
| **Documents** | [houseme-docs](https://github.com/Yayky/houseme-docs): analysis, design, realization |
| **Project board** | [github.com/users/Yayky/projects/1](https://github.com/users/Yayky/projects/1) |

The full explanation (wiring, design choices, test results, what didn't work) is in my realization
document: [`REALIZATION-Josip.md`](https://github.com/Yayky/houseme-docs/blob/main/docs/3-realization/REALIZATION-Josip.md).

## What's in this repository

```
houseme_node/        the firmware the boards run (one sketch for every board)
  houseme_node.ino     sensors, lighting, door, camera, buffer, MQTT
  node_config.h        pick the board here, plus its pins
  secrets.example.h    copy to secrets.h and fill in (secrets.h is never committed)
  usb_relay.py         sends a board's readings to the server over USB, for when there is no Wi-Fi
tests/               small sketches that test one board or one part at a time
tools/serialcam/     camera test script and the pictures it took
docs/flowcharts/     flowcharts of the firmware (by Kaloyan)
archive/cam_bench/   the ESP32-CAM test, no longer used (the camera was replaced, see below)
```

## The boards

Three ESP32 boards, one per space. Each reads its sensors every 2 seconds and sends a reading every
10 seconds over MQTT.

| Board | Sensors | Outputs | Decides itself |
| --- | --- | --- | --- |
| Common area | BME280 climate, water leak probe | RGB ceiling light (KY-016) | the light |
| Entrance | RC522 card reader, outdoor BME280, solar panel, VC0706 camera | red/green door light, buzzer | who gets in |
| Room 1 | BME280 climate, DS18B20 floor temperature, water leak probe | RGB light (KY-016) | the light |

Room 1 is Kaloyan's node. It runs his own sketch, which is in the appendix of his realization
document. `houseme_node` has a Room 1 setting too.

Two rules the firmware is built around:

1. **The board decides its lights and the door, not the server.** The lights still work and a known
   card still opens the door when the Wi-Fi or the server is down.
2. **A reading keeps the time it was measured.** When the connection drops, the board keeps up to an
   hour of readings and sends them later with their original times.

A reading that is out of range is left out and reported as a fault. It is never replaced by a made-up
number.

## How to build and flash

1. Install the Arduino IDE with the **ESP32 board package** (board: "ESP32 Dev Module").
2. Install the libraries: Adafruit BME280, Adafruit Unified Sensor, OneWire, DallasTemperature,
   MFRC522, PubSubClient.
3. In `houseme_node/`, copy `secrets.example.h` to `secrets.h` and fill in the Wi-Fi and broker
   details.
4. In `node_config.h`, set the board on this line:
   ```c
   #define NODE NODE_COMMON          // NODE_ROOM1, NODE_COMMON or NODE_ENTRANCE
   ```
5. Open `houseme_node/houseme_node.ino` and upload. Open the serial monitor at 115200 baud: every
   sensor prints PASS or FAIL at start-up, and every message is printed as it is sent.

Without a `secrets.h` the code still compiles for anyone who clones it, it just can't log in.

### Without Wi-Fi: the USB relay

Build with `HOUSEME_USB_TELEMETRY` defined and the board prints its messages on the USB cable
instead. `usb_relay.py` reads them on the laptop and sends them to the broker, converted to the
format the server's database expects. We used this to reach the server over the school VPN.

```bash
python3 houseme_node/usb_relay.py --serial /dev/ttyUSB0 --node entrance --host <broker> --plain-mqtt
```

## Tests

Each test sketch checks parts one at a time and prints `PASS` or `FAIL`. A `FAIL` line says which
wire to check, so the tests also help someone who didn't write them.

| Sketch | What it tests |
| --- | --- |
| `tests/common_test` | every part of the common-area board: I2C scan, BME280, light sensor, DS18B20, CO₂ sensor, leak probe, RGB light colours |
| `tests/entrance_test` | every part of the entrance board: BME280, card reader, door light, buzzer, solar panel, camera. `cam_view.py` downloads a picture over USB |
| `tests/selftest` | a bare ESP32: chip info, RAM, flash, Wi-Fi scan, LED |
| `tests/pincheck` | which signal wires are connected, without any sensor library |
| `tests/ow_presence`, `tests/ow_diag` | the DS18B20 temperature probe, to find a bad wire or pull-up |

Test results: the common-area board was tested on 27 November and the entrance board on 30 November.
The results, and the parts that turned out to be broken, are in chapter 7 of the realization document.

`tools/serialcam/entrance_camera_photo.jpg` is a picture taken by the entrance camera and downloaded
over the USB cable.

## What changed along the way

- **The ESP32-CAM was dropped.** It wouldn't hold a Wi-Fi connection. A VC0706 serial camera on the
  entrance board replaced it. The old test is in `archive/cam_bench`.
- **Some parts were broken or couldn't be borrowed:** the CO₂ sensor (shorted), the light sensor
  (dead), and there was no motion sensor or power meter. The code for motion is still there behind
  `HAS_PIR`, so motion works as soon as a sensor is wired to G13.
- **This firmware used to live in `houseme-docs/firmware`.** It was moved here on 10 December 2026
  with its full commit history.
