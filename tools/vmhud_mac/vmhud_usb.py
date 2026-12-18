#!/usr/bin/env python3
"""H50 HUD BLE peripheral via USB Bluetooth dongle (bumble).

Sets the exact random BLE address and exposes only service 0xFFFF —
no Device Information, no Apple services — matching what the car's
btle_shim does.

Usage:
    python3 vmhud_usb.py
    python3 vmhud_usb.py --name VIETMAP_HUD_H50 --addr D6:59:B8:27:4E:31 --usb 0x2357:0x0604
"""

import argparse
import asyncio
import struct
import sys
from datetime import datetime

from bumble.core import UUID
from bumble.device import Device, DeviceConfiguration
from bumble.gatt import (
    Characteristic,
    CharacteristicValue,
    Descriptor,
    Service,
)
from bumble.hci import Address, OwnAddressType
from bumble.host import Host
from bumble.transport import open_transport
from bumble import att as bumble_att
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

import logging
logging.basicConfig(level=logging.WARNING)
logging.getLogger('bumble.gatt_server').setLevel(logging.DEBUG)
logging.getLogger('bumble.att').setLevel(logging.DEBUG)

H50_KEY = b"Walkiz52832iLock"
H50_IV = b"1234567890ABCDEF"

LOG_PATH = None
h50_done = 0
notify_char = None
device_ref = None


def log(msg):
    ts = datetime.now().strftime("%Y-%m-%d %H:%M:%S.%f")[:-3]
    line = f"[{ts}] {msg}"
    print(line, flush=True)
    if LOG_PATH:
        try:
            with open(LOG_PATH, "a") as f:
                f.write(line + "\n")
        except OSError:
            pass


def aes_encrypt(data):
    c = Cipher(algorithms.AES(H50_KEY), modes.CBC(H50_IV))
    return c.encryptor().update(data) + c.encryptor().finalize()


def aes_decrypt(data):
    c = Cipher(algorithms.AES(H50_KEY), modes.CBC(H50_IV))
    return c.decryptor().update(data) + c.decryptor().finalize()


async def h50_respond(connection, req, cmd, text):
    global notify_char, device_ref
    if notify_char is None or device_ref is None:
        return
    slen = len(text)
    padded = (9 + slen + 2 + 15) & ~15
    frame = bytearray(padded)
    frame[0:6] = req[0:6]
    frame[6] = 0
    frame[7] = slen + 9
    frame[8] = cmd
    if slen:
        frame[9 : 9 + slen] = text.encode("utf-8")
    frame[9 + slen] = 0x0D
    frame[9 + slen + 1] = 0x0A
    c = Cipher(algorithms.AES(H50_KEY), modes.CBC(H50_IV))
    enc = c.encryptor().update(bytes(frame))
    await device_ref.notify_subscriber(connection, notify_char, enc)


async def on_write(connection, value):
    global h50_done
    data = bytes(value)
    log(f"h50: write data ({len(data)} bytes): {data[:32].hex()}")
    n = len(data)
    if n == 0 or n % 16 != 0 or n > 512:
        return

    c = Cipher(algorithms.AES(H50_KEY), modes.CBC(H50_IV))
    dec = c.decryptor().update(data)

    if dec[0] != 0xA6 or dec[1] != 0x6A:
        log(f"h50: bad header {dec[0]:02X} {dec[1]:02X}")
        return

    flen = (dec[6] << 8) | dec[7]
    if flen != n:
        log(f"h50: flen mismatch {flen} != {n}")
        return

    end = n
    while end > 9 and dec[end - 1] == 0:
        end -= 1
    if end < 11 or dec[end - 2] != 0x0D or dec[end - 1] != 0x0A:
        log(f"h50: no CRLF terminator (end={end})")
        return

    cmd = dec[8]

    if cmd in (0xFB, 0xFC, 0x24):
        if cmd == 0xFC:
            resp = "0.0.0;0.0.0;H50;H50Protocol;"
        elif cmd == 0x24:
            resp = "0.0.0;NONE"
        else:
            resp = "MACPROBE"
        h50_done += 1
        log(f"h50: handshake step {h50_done} cmd=0x{cmd:02X} -> '{resp}'")
        await h50_respond(connection, dec, cmd, resp)
        return

    if h50_done < 3:
        log(f"h50: data cmd 0x{cmd:02X} before handshake (done={h50_done})")
        return

    payload = dec[9 : end - 2]

    if cmd == 0x02:
        if len(payload) >= 1:
            limit = payload[0]
            road = ""
            if len(payload) > 4:
                road_len = payload[4]
                if 5 + road_len == len(payload):
                    road = payload[5 : 5 + road_len].decode("utf-8", "replace")
            log(f'h50: CMD02 speed limit={limit} road="{road}"')
        else:
            log("h50: CMD02 empty payload")
    elif cmd == 0x03 and len(payload) == 10:
        for offset in (0, 5):
            code = payload[offset]
            distance = int.from_bytes(payload[offset + 1 : offset + 4], "big")
            limit = payload[offset + 4]
            log(f"h50: CMD03 alert={code} dist={distance}m limit={limit}")
    elif cmd == 0x04 and len(payload) == 6:
        distance = int.from_bytes(payload[:3], "big")
        log(f"h50: CMD04 remaining={distance}m {payload[3]}h{payload[4]:02d}m progress={payload[5]}%")
    elif cmd == 0x05 and len(payload) == 11 and payload[1] <= 9:
        count = payload[1] if payload[0] else 0
        start = 2 + (9 - count) // 2
        log(f"h50: CMD05 lanes={count} codes={payload[start:start + count].hex(' ')}")
    elif cmd == 0x06:
        if len(payload) >= 6:
            direction = payload[0]
            distance = (payload[1] << 16) | (payload[2] << 8) | payload[3]
            road_len = payload[5]
            if len(payload) != 6 + road_len:
                log(f"h50: CMD06 bad text length ({len(payload)} != {6 + road_len})")
                return
            road = payload[6 : 6 + road_len].decode("utf-8", "replace") if road_len else ""
            names = {0: "none/clear", 6: "right_junction", 0x1F: "left", 0x20: "right"}
            dirname = names.get(direction, f"code0x{direction:02X}")
            if direction == 0:
                log("h50: CMD06 ROUTE_CLEAR")
            else:
                log(f'h50: CMD06 route dir={dirname}(0x{direction:02X}) dist={distance}m text="{road}"')
        else:
            log(f"h50: CMD06 short frame ({len(payload)})")
    else:
        log(f"h50: unhandled cmd 0x{cmd:02X} payload={payload.hex()}")


def build_adv_data(name):
    parts = bytearray()
    parts += bytes([2, 0x01, 0x06])
    parts += bytes([5, 0x03, 0xF0, 0xFF, 0xFF, 0xFF])
    name_bytes = name.encode("utf-8")
    parts += bytes([len(name_bytes) + 1, 0x09]) + name_bytes
    return bytes(parts)


def build_scan_response():
    return bytes()


async def run(args):
    global LOG_PATH, notify_char, device_ref, h50_done

    LOG_PATH = args.log
    if LOG_PATH:
        with open(LOG_PATH, "w") as f:
            f.write("")

    log(f"vmhud_usb khoi dong; USB={args.usb} addr={args.addr} name={args.name}")

    vid, pid = args.usb.split(":")
    transport_str = f"usb:{vid}:{pid}"
    log(f"Opening USB transport: {transport_str}")
    transport = await open_transport(transport_str)

    addr = Address(args.addr, Address.RANDOM_DEVICE_ADDRESS)

    # Suppress bumble's auto GAP (0x1800) and GATT (0x1801) services so our
    # GATT table matches the real vietmap-h50 device exactly (handles 1-9).
    config = DeviceConfiguration()
    config.gap_service_enabled = False
    config.gatt_service_enabled = False
    device = Device(name=args.name, address=addr, config=config, host=Host(transport.source, transport.sink))
    device_ref = device
    # Match real vietmap-h50 binary: clamp negotiated ATT MTU to 247 (0xF7)
    device.gatt_server.max_mtu = 247

    # Short 16-bit UUIDs, matching the real device's GATT (not 128-bit).
    svc_uuid = UUID("FFFF")
    char_1234_uuid = UUID("1234")
    char_9abc_uuid = UUID("9ABC")

    # bumble auto-adds a managed CCCD (0x2902) for NOTIFY characteristics and
    # wires it to its subscription tracker. Do NOT add our own: a manual CCCD
    # suppresses the managed one, the CCCD write never registers a subscriber,
    # and notifications silently go nowhere.
    notify_char = Characteristic(
        uuid=char_1234_uuid,
        properties=Characteristic.Properties.NOTIFY,
        permissions=Characteristic.READABLE,
        value=b"",
    )

    write_char = Characteristic(
        uuid=char_9abc_uuid,
        properties=(Characteristic.Properties.WRITE | Characteristic.Properties.WRITE_WITHOUT_RESPONSE),
        permissions=Characteristic.WRITEABLE,
        value=CharacteristicValue(write=on_write),
    )

    service = Service(svc_uuid, [notify_char, write_char])

    # Minimal GAP service (0x1800) with Device Name (0x2A00): handles 1-3,
    # then the 0xFFFF service at handles 4-9, matching the real device.
    gap_svc_uuid = UUID("1800")
    devname_char = Characteristic(
        uuid=UUID("2A00"),
        properties=Characteristic.Properties.READ,
        permissions=Characteristic.READABLE,
        value=args.name.encode("utf-8"),
    )
    gap_service = Service(gap_svc_uuid, [devname_char])
    device.add_service(gap_service)
    device.add_service(service)

    log("Powering on...")
    await device.power_on()
    log(f"LE Random Address set: {device.random_address}")

    adv_data = build_adv_data(args.name)
    log(f"Advertising data ({len(adv_data)} bytes): {adv_data.hex()}")

    await device.start_advertising(
        own_address_type=OwnAddressType.RANDOM,
        auto_restart=True,
        advertising_data=adv_data,
    )
    log(f'Dang quang ba (name="{args.name}", service=FFFF, addr={args.addr})')

    @device.on("connection")
    def on_connection(connection):
        global h50_done
        h50_done = 0
        log(f"Connected: {connection.peer_address}")

        @connection.on("disconnection")
        def on_disconnection(reason):
            global h50_done
            h50_done = 0
            log(f"Disconnected: reason=0x{reason:02X}")

        @notify_char.on('subscription')
        def on_subscription(bearer, notify_enabled, indicate_enabled):
            log(f"Subscription: notify={notify_enabled}, indicate={indicate_enabled}")

    log("H50 BLE peripheral running. Ctrl+C to stop.")
    try:
        await asyncio.Event().wait()
    except asyncio.CancelledError:
        pass


def main():
    parser = argparse.ArgumentParser(description="H50 HUD BLE peripheral (USB dongle)")
    parser.add_argument("--name", default="VIETMAP_HUD_H50", help="BLE device name")
    parser.add_argument("--addr", default="D6:59:B8:27:4E:31", help="BLE random address")
    parser.add_argument("--usb", default="0x2357:0x0604", help="USB VID:PID")
    parser.add_argument(
        "--log",
        default="/Users/elliotvu/Downloads/hud_osm/tools/vmhud_mac/vmhud_log.txt",
        help="Log file path",
    )
    args = parser.parse_args()
    try:
        asyncio.run(run(args))
    except KeyboardInterrupt:
        log("Stopped.")


if __name__ == "__main__":
    main()
