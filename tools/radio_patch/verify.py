#!/usr/bin/env python3
"""Emulate the radio patch's ARM call sites with mocked stock callees; needs Unicorn."""

import argparse
from pathlib import Path
import struct

from unicorn import UC_ARCH_ARM, UC_HOOK_CODE, UC_MODE_ARM, Uc
from unicorn import arm_const as arm

ARGUMENTS = (arm.UC_ARM_REG_R0, arm.UC_ARM_REG_R1, arm.UC_ARM_REG_R2)
SAVED = tuple(getattr(arm, f"UC_ARM_REG_R{i}") for i in range(4, 12))
SENTINELS = tuple(range(0xC004, 0xC00C))
RADIO_NAMES = ("amradio", "fmradio", "dab", "satradio", "xmaudio")

RESTORE_SITE = 0x16828
FALLBACK_SITES = (0x3A398, 0x3A3BC, 0x3A3D8, 0x3B3DC, 0x3B3F8)
LAST_BROADCAST_SITE = 0x3DD18
MANUAL_SITE = 0x3BB38

STRCMP = 0x7418
GET_APP_NAME = 0x38204
IS_AVAILABLE = 0x38290
ACTIVATE = 0x3AE24
SET_LAST_MODE_STACK = 0x3C0A4


class Probe:
    def __init__(self, image, base):
        self.base = base
        self.calls = []
        self.uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        self.uc.mem_map(base, 0x100000)
        self.uc.mem_write(base, image)
        self.uc.hook_add(UC_HOOK_CODE, self.on_instruction)
        self.stack = base + 0xF0000
        self.app = base + 0xE0000
        self.name = base + 0xE0100

    def read_string(self, address):
        return bytes(self.uc.mem_read(address, 32)).split(b"\0", 1)[0]

    def on_instruction(self, _, address, _size, _data):
        target = address - self.base
        r0, r1, r2 = (self.uc.reg_read(reg) for reg in ARGUMENTS)
        if target == STRCMP:
            result = int(self.read_string(r0) != self.read_string(r1))
        elif target == GET_APP_NAME:
            assert r0 == self.app
            result, = struct.unpack("<I", self.uc.mem_read(r0, 4))
        elif target in (IS_AVAILABLE, ACTIVATE, SET_LAST_MODE_STACK):
            self.calls.append((target, r0, r1, r2))
            result = 1
        else:
            return
        assert self.uc.reg_read(arm.UC_ARM_REG_SP) % 8 == 0
        for reg in (*ARGUMENTS[1:], arm.UC_ARM_REG_R3, arm.UC_ARM_REG_R12):
            self.uc.reg_write(reg, 0xDEADBEEF)
        self.uc.reg_write(arm.UC_ARM_REG_R0, result)
        self.uc.reg_write(arm.UC_ARM_REG_PC, self.uc.reg_read(arm.UC_ARM_REG_LR))

    def run(self, site, name, restore=False):
        self.uc.mem_write(self.name, name.encode().ljust(32, b"\0"))
        self.uc.mem_write(self.app, struct.pack("<I", self.name))
        self.calls.clear()
        args = (self.name if restore else self.app, 0x8000, 0x9000)
        for reg, value in zip((*ARGUMENTS, *SAVED), (*args, *SENTINELS)):
            self.uc.reg_write(reg, value)
        self.uc.reg_write(arm.UC_ARM_REG_SP, self.stack)
        self.uc.emu_start(self.base + site, self.base + site + 4, count=250)
        assert self.uc.reg_read(arm.UC_ARM_REG_PC) == self.base + site + 4
        assert self.uc.reg_read(arm.UC_ARM_REG_SP) == self.stack
        assert tuple(self.uc.reg_read(reg) for reg in SAVED) == SENTINELS
        return self.uc.reg_read(arm.UC_ARM_REG_R0)


def verify(image, base):
    probe = Probe(image, base)
    for name in (*RADIO_NAMES, "btAudio", "usb", "carplay", "NONE", "fmradioUSB"):
        is_radio = name in RADIO_NAMES
        assert probe.run(RESTORE_SITE, name, restore=True) == 1
        active = base + 0x68618 if is_radio else probe.name
        assert probe.calls == [(SET_LAST_MODE_STACK, active, 0x8000, 0x9000)]
        for site in FALLBACK_SITES:
            assert probe.run(site, name) == int(not is_radio)
            assert [call[:2] for call in probe.calls] == ([] if is_radio else [(IS_AVAILABLE, probe.app)])
        assert probe.run(LAST_BROADCAST_SITE, name) == int(not is_radio)
        assert [call[:3] for call in probe.calls] == ([] if is_radio else [(ACTIVATE, probe.app, 0x8000)])
        assert probe.run(MANUAL_SITE, name) == 1
        assert probe.calls == [(ACTIVATE, probe.app, 0x8000, 0x9000)]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("patched", type=Path)
    args = parser.parse_args()
    image = args.patched.read_bytes()
    for base in (0x1000000, 0x71000000):
        verify(image, base)
    print("ARM call sites passed at both load addresses")


if __name__ == "__main__":
    main()
