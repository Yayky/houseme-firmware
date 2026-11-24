# Faulty borrowed boards: test output (24 Nov 2026)

Tested on a Linux laptop with esptool v5.2.0/v5.3.1, plugged straight into the laptop's USB ports (no hub).
Both boards answer over serial, but neither can read its own flash chip.

---

## 1. ESP32-CAM (AI-Thinker), MAC b8:d6:1a:5a:e6:bc

Wiring: FTDI TTL232R-3V3 cable. GND→GND, TxD→U0R, RxD→U0T, VCC→5V. Also tested with 5V from an ESP32 DevKit's VIN instead; same result.

### Normal boot (IO0 not connected, RST pressed): restarts in a loop

```
ets Jul 29 2019 12:21:46

rst:0x10 (RTCWDT_RTC_RESET),boot:0x13 (SPI_FAST_FLASH_BOOT)
invalid header: 0x00000000
invalid header: 0x00000000
invalid header: 0x00000000
invalid header: 0x00000000
invalid header: 0x00000000
invalid header: 0x00000000
invalid header: 0x00000000
ets Jul 29 2019 12:21:46

rst:0x10 (RTCWDT_RTC_RESET),boot:0x13 (SPI_FAST_FLASH_BOOT)
invalid header: 0x00000000
...
```

The factory firmware never starts. Everything read from flash comes back as zeros.

### Download mode (IO0 to GND, RST pressed): chip responds normally

```
ets Jul 29 2019 12:21:46

rst:0x1 (POWERON_RESET),boot:0x3 (DOWNLOAD_BOOT(UART0/UART1/SDIO_REI_REO_V2))
waiting for download
```

`esptool --port /dev/ttyUSB0 --baud 115200 --before no-reset --after no-reset chip-id`
```
Detecting chip type... ESP32
Connected to ESP32 on /dev/ttyUSB0:
Chip type:          ESP32-D0WD-V3 (revision v3.0)
Features:           Wi-Fi, BT, Dual Core + LP Core, 240MHz, Vref calibration in eFuse, Coding Scheme None
Crystal frequency:  40MHz
MAC:                b8:d6:1a:5a:e6:bc

Uploading stub flasher...
Running stub flasher...
Stub flasher running.
```

### Flash chip does not answer (same result 3 times in a row)

`esptool --port /dev/ttyUSB0 --baud 115200 --before no-reset --after no-reset --chip esp32 flash-id`
```
Warning: Failed to communicate with the flash chip, read/write operations will fail. Try checking the chip connections or removing any other hardware connected to IOs.
Flash Memory Information:
=========================
Manufacturer: 00
Device: 0000
Detected flash size: Unknown
Flash voltage set by a strapping pin: 3.3V
```

### Flash voltage eFuses not burned (GPIO12 selects 3.3 V)

`espefuse --port /dev/ttyUSB0 summary`
```
XPD_SDIO_REG (BLOCK0)    read for XPD_SDIO_REG                           = False R/W (0b0)
XPD_SDIO_TIEH (BLOCK0)   If XPD_SDIO_FORCE & XPD_SDIO_REG                = 1.8V R/W (0b0)
XPD_SDIO_FORCE (BLOCK0)  Ignore MTDI pin (GPIO12) for VDD_SDIO on reset  = False R/W (0b0)
Flash voltage (VDD_SDIO) determined by GPIO12 on reset (High for 1.8V, Low/NC for 3.3V)
```

Boot strapping register `0x3ff44038 = 0x00000003`: GPIO12, GPIO0, GPIO2 and GPIO4 low; GPIO15 and GPIO5 high. These are the correct levels for download mode.

### Raw SPI flash commands after a full 5-second power cut

| Command | Reply |
|---|---|
| JEDEC ID (0x9F) | `00 00 00` |
| Release from deep power-down (0xAB) | `00` |
| JEDEC ID again | `00 00 00` |
| Status register (0x05) | `00` |

No SD card in the slot. Nothing connected to the camera pins. The board stays cool.

---

## 2. ESP32 DevKit (ESP-WROOM-32 module, CP2102 USB chip)

Tested bare: no wires, not in a breadboard, USB cable only.

### Normal boot: restarts in a loop

```
ets Jun  8 2016 00:22:57

rst:0x1 (POWERON_RESET),boot:0x13 (SPI_FAST_FLASH_BOOT)
flash read err, 1000
ets_main.c 371 
ets Jun  8 2016 00:22:57

rst:0x10 (RTCWDT_RTC_RESET),boot:0x13 (SPI_FAST_FLASH_BOOT)
flash read err, 1000
ets_main.c 371 
...
```

### Flash chip does not answer

`esptool --port /dev/ttyUSB0 --chip esp32 flash-id` (same result with `--no-stub` and with esptool v5.3.1)
```
Chip type:          ESP32-D0WDQ6 (revision v1.0)
Warning: Failed to communicate with the flash chip, read/write operations will fail. Try checking the chip connections or removing any other hardware connected to IOs.
Manufacturer: ff
Device: ffff
Detected flash size: Unknown
Flash voltage set by a strapping pin: 3.3V
```

`esptool read-flash 0x1000 0x20`
```
A fatal error occurred: Serial data stream stopped: Possible serial noise or corruption.
```

### Raw SPI flash commands

| Command | Reply |
|---|---|
| JEDEC ID (0x9F) | `ff ff ff` |
| Release from deep power-down (0xAB) | `ff` |
| JEDEC ID again | `ff ff ff` |
| Status register (0x05) | `ff` |

Boot strapping register `0x3ff44038 = 0x00000003` (normal).

---

## What a working board looks like

On a working board, `flash-id` shows a real manufacturer code (for example `c8`, `20` or `ef`) and `Detected flash size: 4MB`. On a normal boot it shows `load:0x3fff...` lines and starts the firmware.
