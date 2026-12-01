"""Get one picture from the camera on the entrance ESP32 (entrance_test sketch) and open it.

usage: python3 cam_view.py [port] [out.jpg]
Close the Arduino serial monitor first: only one program can use the port.
"""
import subprocess, sys, time
import serial

PORT = sys.argv[1] if len(sys.argv) > 1 else "/dev/ttyUSB0"
OUT = sys.argv[2] if len(sys.argv) > 2 else "cam.jpg"

s = serial.Serial(PORT, 115200, timeout=1)
time.sleep(2.5)                     # opening the port resets the ESP32; let it boot
s.reset_input_buffer()
s.write(b"p")

deadline = time.time() + 15         # the board answers between test rounds
n = None
while time.time() < deadline:
    line = s.readline()
    if line.startswith(b"JPEG "):
        n = int(line.split()[1])
        break
if n is None:
    raise SystemExit("no answer: is entrance_test on the board and the monitor closed?")
if n == 0:
    raise SystemExit("camera did not answer: " + s.readline().decode(errors="replace").strip())

print(f"picture is {n} bytes, receiving...")
s.timeout = 20
jpg = s.read(n)
end = s.read_until(b"END").decode(errors="replace") + s.readline().decode(errors="replace")
if len(jpg) != n:
    raise SystemExit(f"got only {len(jpg)} of {n} bytes")
if "stopped" in end:
    print("warning:", end.strip(), "(bottom of the picture will be grey)")
open(OUT, "wb").write(jpg)
ok = jpg[:2] == b"\xff\xd8"
print(f"saved {OUT}, looks like a JPEG: {ok}")
subprocess.Popen(["xdg-open", OUT], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
