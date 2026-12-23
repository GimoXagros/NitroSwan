"""Run actual linked ARM9 routines on a synthetic in-memory file system. No SD access."""

import sys
from pathlib import Path

from unicorn import UC_HOOK_CODE
from unicorn.arm_const import (
    UC_ARM_REG_LR,
    UC_ARM_REG_PC,
    UC_ARM_REG_R0,
    UC_ARM_REG_R1,
    UC_ARM_REG_R2,
    UC_ARM_REG_R3,
)
from validate_renderer_runtime import ArmImage


def run(path):
    arm = ArmImage(path)
    regs = [UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3]

    def hook(name, fn):
        addr = arm.address(name) & ~1

        def intercept(uc, pc, size, opaque):
            ret = fn(*(uc.reg_read(r) for r in regs))
            uc.reg_write(UC_ARM_REG_R0, ret & 0xFFFFFFFF)
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))

        arm.uc.hook_add(UC_HOOK_CODE, intercept, begin=addr, end=addr)

    def string(addr):
        return bytes(arm.uc.mem_read(addr, 256)).split(b"\0")[0].decode("ascii")

    def put(addr, name):
        arm.uc.mem_write(addr, name.encode() + b"\0")

    files, calls = {}, []

    def fopen(name, mode, *_):
        name, mode = string(name), string(mode)
        calls.append((name, mode))
        if "w" in mode:
            files[name] = b""
        if name not in files:
            return 0
        fp[0:] = [name, 0]
        return arm.SCRATCH + 0x5000

    fp = []

    def seek(handle, offset, whence, *_):
        fp[1] = [0, fp[1], len(files[fp[0]])][whence] + offset
        return 0

    def read(dest, size, count, handle):
        data = files[fp[0]][fp[1] : fp[1] + size * count]
        arm.uc.mem_write(dest, data)
        fp[1] += len(data)
        return len(data) // size

    def write(src, size, count, handle):
        files[fp[0]] += bytes(arm.uc.mem_read(src, size * count))
        return count

    for name, fn in [
        ("fopen", fopen),
        ("fread", read),
        ("fwrite", write),
        ("fseek", seek),
        ("ftell", lambda *_: fp[1]),
    ]:
        hook(name, fn)
    for name in (
        "fclose",
        "findFolder",
        "chdir",
        "cls",
        "infoOutput",
        "drawText",
        "cartRamLock",
        "setupEmuBackground",
        "setScreenRefresh",
        "updateSlowIO",
        "closeMenu",
        "cheatsLoad",
    ):
        hook(name, lambda *_: 0)
    arm.set("allocatedRomMemSize", 0x10000)
    arm.set("allocatedRomMem", arm.SCRATCH + 0x10000)
    arm.set("emuSettings", 24)
    arm.call("gfxInit")

    def launch(name, kind):
        rom = bytearray(0x10000)
        rom[-5] = kind
        files[name] = bytes(rom)
        put(arm.SCRATCH, name)
        return arm.call("loadGame", arm.SCRATCH)

    checks = []

    def check(name, outcome, detail):
        print("PASS" if outcome else "FAIL", name, detail)
        checks.append(outcome)

    for kind, ext, n in [(4, ".ram", 262144), (0x20, ".eeprom", 2048)]:
        name = "Max" + str(kind)
        payload = bytes(range(256)) * (n // 256)
        files[name + ".sav"] = payload
        assert launch(name + ".ws", kind) == 0
        arm.call("saveNVRAM")
        check(
            "largest supported .sav import and native round-trip " + ext,
            files.get(name + ext) == payload and files[name + ".sav"] == payload,
            n,
        )
    for kind, ext, n in [(2, ".ram", 32768), (0x10, ".eeprom", 128)]:
        files["Alpha" + ext] = b"\x5a" * n
        assert launch("Alpha.ws", kind) == 0
        addr = arm.address("cartSRAM" if kind == 2 else "cartEepromMem")
        assert arm.read(addr, 1) == 0x5A
        assert launch("Beta.ws", kind) == 0
        arm.call("saveNVRAM")
        data = files["Beta" + ext]
        check(
            "cart isolation " + ext,
            len(data) == n and not data.count(0x5A),
            f"{data.count(0x5A)}/{n} previous bytes",
        )
        assert launch("Alpha.ws", kind) == 0
        arm.write(addr, 0x78, 1)
        arm.call("loadCart")
        check(
            "soft reset preserves " + ext,
            arm.read(addr, 1) == 0x78,
            hex(arm.read(addr, 1)),
        )
    assert launch("Active.ws", 2) == 0
    # The internal profile starts at byte 0x60. Change only its name.
    arm.call("updateSettingsFromWS")
    arm.set("settingsChanged", 0, 1)
    profile = arm.read(arm.address("intEeprom")) + 0x60
    arm.write(profile, 12, 1)
    check(
        "name-only change requests a settings save",
        arm.call("updateSettingsFromWS") == 1
        and arm.read(arm.address("settingsChanged"), 1) == 1
        and arm.call("updateSettingsFromWS") == 0,
        "internal EEPROM",
    )
    files["Color.wsc"] = b"\x33" * 8192
    # ConfigData: 39 bytes before paths; current and mono precede color.
    put(arm.address("cfg") + 39 + 512, "/bios/Color.wsc")
    assert arm.call("loadColorBIOS") == 1
    arm.call("saveNVRAM")
    check(
        "BIOS preserves game basename",
        "Active.ram" in files and "Color.ram" not in files,
        calls[-1],
    )
    files["Short.ram"] = b"\x5a" * 16
    assert launch("Short.ws", 2) == 0
    arm.call("saveNVRAM")
    check(
        "truncated native save preserved",
        files["Short.ram"] == b"\x5a" * 16
        and arm.read(arm.address("cartSRAM"), 1) == 0,
        len(files["Short.ram"]),
    )
    assert launch("Next.ws", 2) == 0
    arm.call("saveNVRAM")
    check(
        "new cart can save after a read error",
        len(files.get("Next.ram", b"")) == 32768,
        "Next.ram",
    )
    result = launch("Large.ws", 5)
    arm.call("saveNVRAM")
    check(
        "unsupported 512KiB SRAM rejected",
        result != 0 and "Large.ram" not in files,
        f"loadGame={result}, bytes={len(files.get('Large.ram', b''))}, backing=262144",
    )
    files["Tiny.ws"] = bytes(8)
    put(arm.SCRATCH, "Tiny.ws")
    check(
        "short cartridge rejected before header access",
        arm.call("loadGame", arm.SCRATCH) != 0
        and not arm.read(arm.address("gameInserted"), 1)
        and not arm.read(arm.address("powerIsOn"), 1),
        "8 bytes",
    )
    return all(checks)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: validate_nvram_runtime.py <linked ARM9 ELF>")
    sys.exit(0 if run(Path(sys.argv[1])) else 1)
