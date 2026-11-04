# HouseMe! — firmware

**Owner:** Josip (lead), Kaloyan
**Project board:** https://github.com/users/Yayky/projects/1
**Documents:** https://github.com/Yayky/houseme-docs

Requirement IDs below refer to `docs/ANALYSIS.md` section 6 in the docs repo. How each one is meant to
work is in `docs/DESIGN.md`. When something here disagrees with the design, fix the design too — a
design document nobody updates stops being evidence.

**Requirements owned here:** M5, M7, M8, M9, M10, S11

## What lives here

ESP32 firmware for the three nodes in the printed model.

| Node | Covers | Design reference |
| --- | --- | --- |
| A | Common area: climate, motion, daylight, gas, leak, lighting | `DESIGN.md` 4.2 |
| B | Corridor and room 2: RFID, door switches, climate, lighting | `DESIGN.md` 4.2 |
| C | Room 1: climate, surface temperature, door, lighting | `DESIGN.md` 4.2 |

## The two rules that matter

1. **Lighting is decided on the node.** It must keep working with no Wi-Fi and no broker. Design
   decision D2. Never put the lighting loop behind a network call.
2. **`ts` is the moment the reading was taken**, never the moment it was sent. If a buffered hour
   replays with send-time stamps, the damp model sees a flat line and nobody notices.

## Secrets

`include/config.h` is gitignored and holds the Wi-Fi and broker credentials. Copy
`include/config.example.h` and fill it in locally. **Never commit the real one** — that is M17, and a
credential in git history cannot be removed, only rotated.

## Layout

```
include/config.example.h   copy to config.h, fill in, never commit
src/                       main.cpp, one module per concern
test/                      bench tests that do not need the model
```
