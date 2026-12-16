"""Exercise the linked cheat ABI and file selection, without mounting an SD."""

import sys
from pathlib import Path

from unicorn import UC_HOOK_CODE
from unicorn.arm_const import (
    UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_SP,
)
from validate_renderer_runtime import ArmImage


def memory(path):
    arm = ArmImage(path)
    ram = arm.address("wsRAM")
    table = arm.address("V30OpTable")
    arm.write(table - 4, ram)
    arm.write(table - 8, arm.SCRATCH - 0x10000)
    arm.set("sramSize", 0x2000)
    arm.set("cheatCount", 1)
    calls = []

    def check_stack(uc, pc, size, data):
        assert uc.reg_read(UC_ARM_REG_SP) % 8 == 0
        calls.append(uc.reg_read(UC_ARM_REG_R0))

    callback = arm.address("paletteRasterCapturePaletteWrite") & ~1
    arm.uc.hook_add(UC_HOOK_CODE, check_stack, begin=callback, end=callback)
    arm.set("wsvVideoWriteCallbackEnabled", 1, 1)
    for addr, target, old, compare, enabled, want in [
        (0xC9FC, ram + 0xC9FC, 0x44, None, True, 0x11),
        (0xC9FC, ram + 0xC9FC, 0x44, 0x44, True, 0x11),
        (0xC9FC, ram + 0xC9FC, 0x44, 0x45, True, 0x44),
        (0xC9FC, ram + 0xC9FC, 0x44, None, False, 0x44),
        (0xFE02, ram + 0xFE02, 0x44, None, True, 0x11),
        (0x10007, arm.SCRATCH + 7, 0x44, 0x44, True, 0x11),
    ]:
        arm.set("cheats", addr)
        arm.uc.mem_write(arm.address("cheats") + 4,
                         bytes([0x11, compare or 0, compare is not None, enabled]))
        arm.uc.mem_write(target - 1, bytes([0xAB, old, 0xCD]))
        # ArmImage.call seeds and checks r4-r11 (including a non-V30 r11) and SP.
        arm.call("cheatsApply")
        assert bytes(arm.uc.mem_read(target - 1, 3)) == bytes([0xAB, want, 0xCD])
    assert calls == [0xFE02]
    arm.write(arm.address("sphinx0") + arm.address("wsvBank1Map"), 1, 1)
    arm.write(arm.SCRATCH + 7, 0x44, 1)
    arm.call("cheatsApply")
    assert arm.read(arm.SCRATCH + 7, 1) == 0x44
    arm.call("setMonoRamMode", 1)
    arm.set("cheats", 0xC9FC)
    arm.call("cheatsApply")
    assert arm.read(ram + 0xC9FC, 1) == 0x44
    print("PASS cheat ABI, adjacent bytes, compare, disable, SRAM and mono guard")


def paths(path):
    arm = ArmImage(path)
    attempts = []

    def fopen(uc, pc, size, data):
        def arg(reg):
            return bytes(uc.mem_read(uc.reg_read(reg), 128)).split(b"\0")[0].decode()
        attempts.append((arg(UC_ARM_REG_R0), arg(UC_ARM_REG_R1)))
        uc.reg_write(UC_ARM_REG_R0, 0)
        uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))

    pc = arm.address("fopen") & ~1
    arm.uc.hook_add(UC_HOOK_CODE, fopen, begin=pc, end=pc)
    for launch, folder, expected in [
        ("fat:/roms/게임.wsc", "/other", "fat:/roms/게임.cht"),
        ("ゲーム.ws", "/ws.rom", "/ws.rom/ゲーム.cht"),
        ("OnePiece-J.wsc", "/", "/OnePiece-J.cht"),
    ]:
        attempts.clear()
        name = launch.split("/")[-1]
        arm.uc.mem_write(arm.SCRATCH, launch.encode() + b"\0")
        arm.uc.mem_write(arm.address("currentDir"), folder.encode() + b"\0")
        arm.uc.mem_write(arm.address("currentFilename"), name.encode() + b"\0")
        arm.call("cheatsLoad", arm.SCRATCH)
        assert attempts[0] == (expected, "r"), attempts
        assert ("/nitroswan/" + expected.split("/")[-1], "r") in attempts
        assert arm.call("cheatsGetCount") == 0
    print("PASS launch and browser paths, UTF-8, legacy fallback")


if __name__ == "__main__":
    if not __debug__:
        sys.exit("Run without -O")
    paths(Path(sys.argv[1]))
    memory(Path(sys.argv[1]))
