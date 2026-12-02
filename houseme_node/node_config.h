// Which board is this? Set NODE to one of the three before flashing.
// Pins and parts per board: see the wiring guide (all boards use the same GPIO for the same job).
#pragma once
#include <stdint.h>

#define NODE_ROOM1    1
#define NODE_COMMON   2
#define NODE_ENTRANCE 3

#ifndef NODE
#define NODE NODE_COMMON          // <-- change this line per board
#endif

#if NODE == NODE_ROOM1
  #define ROOM_ID     "A-101"
  #define NODE_TOPIC  "room1"
  #define HAS_BME     1           // BME280 on I2C
  #define HAS_DS18B20 1           // floor probe on G4, 4.7k to 3V3
  #define HAS_LEAK    1           // water level sensor, + on G32, S on G34
  #define HAS_RGB     1           // KY-016 room light
#elif NODE == NODE_COMMON
  #define ROOM_ID     "A-common"
  #define NODE_TOPIC  "common"
  #define HAS_BME     1
  #define HAS_LEAK    1
  #define HAS_RGB     1
  #define HAS_PIR     0           // set to 1 once PIRs are on G35 / G13 (none available yet)
#elif NODE == NODE_ENTRANCE
  #define ROOM_ID     "A-entrance"
  #define NODE_TOPIC  "entrance"
  #define HAS_BME     1           // outdoor BME280
  #define HAS_RC522   1           // card reader, 3.3 V ONLY
  #define HAS_DOOR    1           // 4-leg RGB LED: red leg on G25, green leg on G26, 220 ohm each
  #define DOOR_COMMON_ANODE 0     // 0: longest leg to GND (common cathode, tested). 1: longest leg to 3V3 (common anode)
  #define DOOR_GREEN_LEVEL 40     // green PWM 0..255; full green drowns out the red chip
  #define HAS_BUZZER  1           // KY-012 on G33
  #define HAS_SOLAR   1           // panel voltage via divider on G34
  #define HAS_CAMERA  1           // VC0706 serial camera on UART2 (G16/G17)
#else
  #error "Set NODE to NODE_ROOM1, NODE_COMMON or NODE_ENTRANCE"
#endif

#ifndef HAS_BME
#define HAS_BME 0
#endif
#ifndef HAS_DS18B20
#define HAS_DS18B20 0
#endif
#ifndef HAS_LEAK
#define HAS_LEAK 0
#endif
#ifndef HAS_RGB
#define HAS_RGB 0
#endif
#ifndef HAS_PIR
#define HAS_PIR 0
#endif
#ifndef HAS_RC522
#define HAS_RC522 0
#endif
#ifndef HAS_DOOR
#define HAS_DOOR 0
#endif
#ifndef DOOR_COMMON_ANODE
#define DOOR_COMMON_ANODE 0
#endif
#ifndef DOOR_GREEN_LEVEL
#define DOOR_GREEN_LEVEL 255
#endif
#ifndef HAS_BUZZER
#define HAS_BUZZER 0
#endif
#ifndef HAS_SOLAR
#define HAS_SOLAR 0
#endif
#ifndef HAS_CAMERA
#define HAS_CAMERA 0
#endif

// ---- pins (same job, same GPIO on every board)
const int PIN_SDA = 21, PIN_SCL = 22;
const int PIN_1W = 4;
const int PIN_LEAK_PWR = 32, PIN_ANALOG = 34;       // G34: leak reading (rooms, common) or solar (entrance)
const int PIN_R = 25, PIN_G = 26, PIN_B = 27;       // entrance: G25 red leg, G26 green leg of the door LED
const int PIN_PIR1 = 35, PIN_PIR2 = 13;
const int PIN_UART_RX = 16, PIN_UART_TX = 17;       // device TX -> G16, device RX <- G17
const int PIN_SS = 5, PIN_SCK = 18, PIN_MOSI = 23, PIN_MISO = 19, PIN_RST = 14;
const int PIN_BUZZER = 33;

// ---- solar measurement: panel+ -> 220 ohm load to GND; divider 10k+10k (top) / 10k (bottom) -> G34
const float SOLAR_LOAD_OHM = 220.0;
const float SOLAR_DIVIDER = 3.0;                    // (20k + 10k) / 10k

// ---- cards that open the front door. Swipe a card: the serial monitor prints its UID, add it here.
const char *const ALLOWED_UIDS[] = {
  // "DE:AD:BE:EF",
};

// ---- timing (DESIGN.md 5.2)
const uint32_t READ_MS = 2000, SEND_MS = 10000, LIGHT_MS = 200, POLL_MS = 50;
const uint32_t PIR_HOLD_MS = 60000;                 // light stays on this long after the last motion
const int LEAK_WET = 1000;                          // ADC counts out of 4095
