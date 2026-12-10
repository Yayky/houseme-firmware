"""Take one JPEG from a VC0706/VC0703 serial camera (Adafruit/LinkSprite type).

usage: python3 snap.py [port] [out.jpg] [size]   size: 640 | 320 | 160
Without a size it keeps the current one (320x240 after power-up). 640x480 takes ~13 s at 38400 baud.
"""
import sys, time, serial

PORT = sys.argv[1] if len(sys.argv) > 1 else "/dev/ttyUSB0"
OUT  = sys.argv[2] if len(sys.argv) > 2 else "snap.jpg"
SIZE = {"640": 0x00, "320": 0x11, "160": 0x22}[sys.argv[3] if len(sys.argv) > 3 else "640"]

s = serial.Serial(PORT, 38400, timeout=3)

def cmd(body, expect):
    s.reset_input_buffer()
    s.write(bytes([0x56, 0x00]) + bytes(body))
    r = s.read(expect)
    if r[:2] != b"\x76\x00" or r[3] != 0:
        raise SystemExit(f"camera refused {bytes(body).hex(' ')}: {r.hex(' ')}")
    return r

if len(sys.argv) > 3:                                  # size only applies after a camera reset
    cmd([0x31, 0x05, 0x04, 0x01, 0x00, 0x19, SIZE], 5)
    cmd([0x26, 0x00], 5)
    time.sleep(3); s.read(500)                         # skip the boot text ("VC0703 1.00 ... Init end")
cmd([0x36, 0x01, 0x00], 5)                             # freeze frame = take picture
n = int.from_bytes(cmd([0x34, 0x01, 0x00], 9)[5:9], "big")
print(f"frame: {n} bytes")

jpg, addr, chunk = bytearray(), 0, 4096
t0 = time.time()
while addr < n:
    k = min(chunk, n - addr)
    s.reset_input_buffer()
    s.write(bytes([0x56, 0x00, 0x32, 0x0C, 0x00, 0x0A]) + addr.to_bytes(4, "big")
            + k.to_bytes(4, "big") + bytes([0x00, 0x0A]))
    r = s.read(5 + k + 5)
    if len(r) != 10 + k:
        raise SystemExit(f"short read at {addr}: got {len(r)} of {10 + k}")
    jpg += r[5:5 + k]
    addr += k
cmd([0x36, 0x01, 0x03], 5)                             # resume live video
open(OUT, "wb").write(jpg)
ok = jpg[:2] == b"\xff\xd8" and jpg.rstrip(b"\0")[-2:] == b"\xff\xd9"
print(f"saved {OUT} in {time.time() - t0:.1f}s, valid JPEG: {ok}")
