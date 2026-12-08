#!/usr/bin/env python3
"""Forward USB telemetry to HouseMe MQTT using a disk queue."""

import argparse
import base64
import binascii
from datetime import datetime
import getpass
import hashlib
import json
import os
from pathlib import Path
from queue import SimpleQueue
import re
import sqlite3
import time

import serial

TOPIC = re.compile(r"houseme/blockA/(room1|common|entrance)/(climate|leak|solar|entry|motion|light)")

# The server's ingest takes one message per value, keyed by its sensor_id in Joensley's registry,
# on houseme/esp32/<device>, e.g. {"sensor_id":15,"value":4.2,"timestamp":1796654524} (same as Room 1).
DEVICE = {"common": "esp32_02", "entrance": "esp32_03"}
SENSOR_IDS = {
    ("common", "climate"): {"temp_c": 12, "rh_pct": 13, "pressure_hpa": 14},
    ("common", "leak"): {"leak_raw": 20},
    ("entrance", "climate"): {"temp_c": 15, "rh_pct": 16, "pressure_hpa": 17},
    ("entrance", "solar"): {"panel_v": 25},
}


def server_messages(node, kind, event, timestamp):
    """Registry-format copies of one reading: [(topic, payload[, delay_s]), ...]; empty if nothing maps.
    A delay means "publish this that many seconds from now" (the door closing after a scan)."""
    fields = dict(SENSOR_IDS.get((node, kind), {}))
    values = dict(event)
    if (node, kind) == ("common", "light"):          # Lighting_Level %: lamp brightness, 0 when off
        rgb = event.get("rgb")                       # "#rrggbb" from the firmware
        if isinstance(rgb, str) and re.fullmatch(r"#[0-9a-fA-F]{6}", rgb):
            rgb = [int(rgb[i:i + 2], 16) for i in (1, 3, 5)]
        if not (isinstance(rgb, list) and len(rgb) == 3 and all(isinstance(c, int) for c in rgb)):
            rgb = [0, 0, 0]
        values["level_pct"] = round(max(rgb) / 255 * 100) if event.get("on") else 0
        fields["level_pct"] = 21
    out = []
    if (node, kind) == ("entrance", "entry") and isinstance(event.get("granted"), bool):
        # Door light and buzzer as the firmware drives them (houseme_node.ino cardTick): idle red = closed;
        # a good card turns it green for 2 s and beeps, a refused card flashes red and beeps.
        # Each step is (seconds after the scan, Red_LED 22, Green_LED 23, Buzzer 24).
        t = int(timestamp.timestamp())
        steps = [(0, 0, 1, 1), (2, 1, 0, 0)] if event["granted"] else [(0, 1, 0, 1), (1, 1, 0, 0)]
        for delay, red, green, buzzer in steps:
            for sensor_id, value in ((22, red), (23, green), (24, buzzer)):
                out.append((f"houseme/esp32/{DEVICE[node]}", json.dumps(
                    {"sensor_id": sensor_id, "value": value, "timestamp": t + delay}, separators=(",", ":")), delay))
        return out
    for field, sensor_id in fields.items():
        value = values.get(field)
        if isinstance(value, (int, float)) and not isinstance(value, bool):
            out.append((f"houseme/esp32/{DEVICE[node]}", json.dumps(
                {"sensor_id": sensor_id, "value": round(float(value), 2), "timestamp": int(timestamp.timestamp())},
                separators=(",", ":"))))
    return out


SECRETS = Path(__file__).with_name("secrets.h")   # gitignored, same file the Wi-Fi build uses


def secrets_h():
    """The #define "..." values from secrets.h, or {} if there is none."""
    try:
        text = SECRETS.read_text()
    except FileNotFoundError:
        return {}
    return dict(re.findall(r'^\s*#define\s+(\w+)\s+"([^"]*)"', text, re.M))


def mqtt_login(username, node):
    """(username, password): MQTT_USER_<NODE>/MQTT_PASS_<NODE> from secrets.h, then MQTT_USER/MQTT_PASS,
    then ask. A --username given on the command line wins over the file's username."""
    found = secrets_h()
    for suffix in ([f"_{node.upper()}"] if node else []) + [""]:
        user, password = found.get("MQTT_USER" + suffix), found.get("MQTT_PASS" + suffix)
        if user and password and (username is None or username == user):
            print(f"Using the {user} login from {SECRETS.name}", flush=True)
            return user, password
    if username is None:
        return None, None
    return username, getpass.getpass(f"MQTT password for {username}: ")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--serial", required=True, help="ESP32 serial device")
    parser.add_argument("--host", help="MQTT broker hostname or IP")
    parser.add_argument("--port", type=int, help="Defaults to 8883 with TLS, 1883 with --plain-mqtt")
    parser.add_argument("--plain-mqtt", action="store_true", help="Connect without MQTT-layer TLS")
    parser.add_argument("--ca", help="PEM file for private broker CA")
    parser.add_argument("--username", help="MQTT username. Default and password come from secrets.h; asked if not there.")
    parser.add_argument("--node", choices=("room1", "common", "entrance"),
                        help="Relay only this node's messages and use its own outbound queue")
    parser.add_argument("--enroll", action="store_true", help="Add the next scanned card to the local firmware allowlist")
    args = parser.parse_args()
    if not args.host and (args.ca or args.username or args.plain_mqtt or args.port is not None):
        parser.error("--ca, --username, --plain-mqtt and --port require --host")
    if args.ca and args.plain_mqtt:
        parser.error("--ca requires TLS")
    if args.port is None:
        args.port = 1883 if args.plain_mqtt else 8883
    if args.enroll and args.host:
        parser.error("--enroll is for local use only")

    state = Path.home() / ".local" / "state" / "houseme"
    state.mkdir(mode=0o700, parents=True, exist_ok=True)
    denials = state / "denied"
    denials.mkdir(mode=0o700, exist_ok=True)
    client = None
    queue = None
    acknowledgments = SimpleQueue()
    if args.host:
        import paho.mqtt.client as mqtt

        destination = f"{args.host}:{args.port}"
        if args.node:
            destination += f"/{args.node}"
        target = hashlib.sha256(destination.encode()).hexdigest()[:16]
        queue = sqlite3.connect(state / f"telemetry-{target}.sqlite3")
        queue.execute(
            "CREATE TABLE IF NOT EXISTS pending (id INTEGER PRIMARY KEY, topic TEXT, payload TEXT)"
        )
        client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
        client.on_publish = lambda _client, _userdata, mid, _reason, _props: acknowledgments.put(mid)
        client.on_connect = lambda _client, _userdata, _flags, reason, _props: print(
            f"MQTT {args.host}:{args.port}: {reason}", flush=True
        )
        if not args.plain_mqtt:
            client.tls_set(ca_certs=args.ca)
        username, password = mqtt_login(args.username, args.node)
        if username:
            client.username_pw_set(username, password)
        client.connect_async(args.host, args.port)
        client.loop_start()
    else:
        print("Capture only. No data will be sent.", flush=True)

    device = None
    retry_at = clock_at = 0.0
    inflight = None
    later = []                      # (monotonic due time, topic, payload): door-closed values after a scan
    frame = None
    jpeg = bytearray()
    serial_buffer = b""
    try:
        while True:
            now = time.monotonic()
            if device is None and now >= retry_at:
                try:
                    device = serial.Serial(args.serial, 115200, timeout=0.1, write_timeout=1, exclusive=True)
                    print(f"Opened {args.serial}", flush=True)
                    if args.enroll:
                        print("Tap only the card you want to allow.", flush=True)
                    clock_at = 0.0
                except serial.SerialException as exc:
                    print(f"Waiting for ESP32: {exc}", flush=True)
                    retry_at = now + 2
            if device is not None:
                try:
                    if now >= clock_at:
                        device.write(f"TIME {time.time_ns() // 1_000_000}\n".encode())
                        clock_at = now + 1
                    if b"\n" not in serial_buffer:
                        serial_buffer += device.read(512)
                    if b"\n" in serial_buffer:
                        line, serial_buffer = serial_buffer.split(b"\n", 1)
                        line += b"\n"
                    else:
                        line = b""
                        if len(serial_buffer) > 1024:
                            serial_buffer = b""
                except serial.SerialException:
                    device.close()
                    device = None
                    frame = None
                    serial_buffer = b""
                    retry_at = now + 2
                    line = b""
            else:
                time.sleep(0.1)
                line = b""

            if line.startswith(b"HOUSEME_FRAME ") and line.endswith(b"\n"):
                frame = None
                jpeg.clear()
                try:
                    meta = json.loads(line[14:])
                    timestamp = datetime.fromisoformat(meta["ts"])
                    if (args.node in (None, "entrance") and timestamp.utcoffset() is not None
                            and type(meta["bytes"]) is int and 4 <= meta["bytes"] < 60000):
                        frame = meta
                except (ValueError, KeyError, TypeError):
                    pass
            elif frame and line.startswith(b"HOUSEME_JPEG ") and line.endswith(b"\n"):
                try:
                    jpeg.extend(base64.b64decode(line[13:].strip(), validate=True))
                except binascii.Error:
                    frame = None
                if frame and len(jpeg) >= frame["bytes"]:
                    if len(jpeg) == frame["bytes"] and jpeg.startswith(b"\xff\xd8") and jpeg.endswith(b"\xff\xd9"):
                        temporary = state / "latest.jpg.tmp"
                        temporary.write_bytes(jpeg)
                        temporary.replace(state / "latest.jpg")
                        temporary = state / "latest.json.tmp"
                        temporary.write_text(json.dumps(frame) + "\n")
                        temporary.replace(state / "latest.json")
                        print(f'{frame["ts"]} Saved snapshot to {state / "latest.jpg"}', flush=True)
                        event_id, shot = frame.get("event_id"), frame.get("shot")
                        denial_frame = type(event_id) is int and event_id > 0 and type(shot) is int and 1 <= shot <= 3
                        if denial_frame:
                            base = denials / f"{event_id}-{shot}"
                            base.with_suffix(".jpg").write_bytes(jpeg)
                            base.with_suffix(".json").write_text(json.dumps(frame) + "\n")
                            print(f'Denial {event_id}, photo {shot}/3 captured at {frame["ts"]}', flush=True)
                        if queue is not None and (denial_frame or client.is_connected()):
                            with queue:
                                queue.executemany("INSERT INTO pending(topic, payload) VALUES (?, ?)", [
                                    ("houseme/blockA/entrance/camera/meta", json.dumps(frame)),
                                    ("houseme/blockA/entrance/camera", bytes(jpeg)),
                                ])
                    frame = None
            elif line.startswith(b"HOUSEME ") and line.endswith(b"\n"):
                topic, _, payload = line[8:].decode(errors="replace").strip().partition(" ")
                match = TOPIC.fullmatch(topic)
                if payload and match and args.node in (None, match[1]):
                    try:
                        event = json.loads(payload)
                        timestamp = datetime.fromisoformat(event["ts"])
                        if timestamp.utcoffset() is None:
                            raise ValueError("Missing UTC offset")
                    except (ValueError, KeyError, TypeError):
                        print(f"Skipped invalid telemetry on {topic}", flush=True)
                    else:
                        print(f"{timestamp.isoformat()} {topic}", flush=True)
                        if args.enroll and topic == "houseme/blockA/entrance/entry":
                            uid = event.get("uid", "")
                            if isinstance(uid, str) and re.fullmatch(r"[0-9A-F]{2}(?::[0-9A-F]{2}){3,9}", uid):
                                allowlist = Path(__file__).with_name("allowed_cards.local.h")
                                entry = f'"{uid}",'
                                if not allowlist.exists() or entry not in allowlist.read_text().splitlines():
                                    fd = os.open(allowlist, os.O_APPEND | os.O_CREAT | os.O_WRONLY, 0o600)
                                    with os.fdopen(fd, "a") as output:
                                        output.write(f"\n{entry}\n")
                                print("Card saved. Rebuild and flash the entrance firmware to apply it.", flush=True)
                                return
                        event_id = event.get("event_id")
                        if topic.endswith("/entry") and type(event_id) is int and event_id > 0:
                            if event.get("granted") is False:
                                (denials / f"{event_id}.json").write_text(payload + "\n")
                                print(f"Access denied at {timestamp.isoformat()} (event {event_id})", flush=True)
                            elif event.get("granted") is True:
                                print(f"Access granted at {timestamp.isoformat()} (event {event_id})", flush=True)
                        if queue is not None:
                            with queue:
                                rows = [(topic, payload)]
                                for message in server_messages(match[1], match[2], event, timestamp):
                                    if len(message) == 3 and message[2] > 0:
                                        later.append((time.monotonic() + message[2], message[0], message[1]))
                                    else:
                                        rows.append(message[:2])
                                queue.executemany("INSERT INTO pending(topic, payload) VALUES (?, ?)", rows)

            if queue is not None and later and later[0][0] <= time.monotonic():
                due = [m for m in later if m[0] <= time.monotonic()]
                later = [m for m in later if m[0] > time.monotonic()]
                with queue:
                    queue.executemany("INSERT INTO pending(topic, payload) VALUES (?, ?)", [m[1:] for m in due])

            if client is None:
                continue
            while not acknowledgments.empty():
                mid = acknowledgments.get_nowait()
                if inflight and mid == inflight[1]:
                    with queue:
                        queue.execute("DELETE FROM pending WHERE id = ?", (inflight[0],))
                    inflight = None
            if inflight is None and client.is_connected():
                record = queue.execute("SELECT id, topic, payload FROM pending ORDER BY id LIMIT 1").fetchone()
                if record:
                    row_id, topic, payload = record
                    info = client.publish(topic, payload, qos=1, retain=topic.endswith("/light"))
                    if info.rc in (mqtt.MQTT_ERR_SUCCESS, mqtt.MQTT_ERR_NO_CONN):
                        inflight = row_id, info.mid
    except KeyboardInterrupt:
        pass
    finally:
        if device is not None:
            device.close()
        if client is not None:
            client.disconnect()
            client.loop_stop()
            queue.close()


if __name__ == "__main__":
    main()
