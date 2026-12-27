"""Run linked V30MZ scanline timing vectors; these are profiles, not hardware measurements."""
from pathlib import Path
import argparse

from unicorn import UC_HOOK_CODE
from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R8, UC_ARM_REG_R9,
                               UC_ARM_REG_R10, UC_ARM_REG_R11, UC_ARM_REG_SP, UC_ARM_REG_LR,
                               UC_ARM_REG_PC)
from validate_renderer_runtime import ArmImage


def run(path, code, budget, words=0, direction=1):
    arm = ArmImage(path)
    uc = arm.uc
    table, ram = arm.address("V30OpTable"), arm.address("wsRAM")
    def reg(name):
        return (table + arm.address("v30" + name)) & 0xFFFFFFFF
    arm.write(table - 4, ram)
    arm.write(reg("DF"), direction, 1)
    arm.write(reg("RegCW"), words, 2)
    arm.write(reg("RegIX"), 0x02000000)
    arm.write(reg("RegIY"), 0x04000000)
    arm.write(reg("RegAW"), 0xAABB, 2)
    uc.mem_write(ram + 0x1F0, bytes(range(32)))
    uc.mem_write(arm.SCRATCH, code + b"\x90")
    calls = []
    def port(cpu, pc, size, data):
        calls.append((cpu.reg_read(UC_ARM_REG_R0), cpu.reg_read(UC_ARM_REG_R1)))
        cpu.reg_write(UC_ARM_REG_R0, 0x5678 if code[0] == 0xE5 else 0x78)
        cpu.reg_write(UC_ARM_REG_PC, cpu.reg_read(UC_ARM_REG_LR))
    for name in ("v30ReadPort", "v30ReadPort16", "v30WritePort", "v30WritePort16"):
        addr = arm.address(name)
        uc.hook_add(UC_HOOK_CODE, port, begin=addr, end=addr)
    sp = uc.reg_read(UC_ARM_REG_SP)
    for r,v in ((UC_ARM_REG_R0, budget), (UC_ARM_REG_R8, 9), (UC_ARM_REG_R9, arm.SCRATCH),
                (UC_ARM_REG_R10, 0), (UC_ARM_REG_R11, table), (UC_ARM_REG_LR, arm.RETURN)):
        uc.reg_write(r, v)
    uc.emu_start(arm.address("V30RunXCycles"), arm.RETURN, count=5000)
    assert uc.reg_read(UC_ARM_REG_PC) == arm.RETURN and uc.reg_read(UC_ARM_REG_SP) == sp
    assert uc.reg_read(UC_ARM_REG_R11) == table and uc.reg_read(UC_ARM_REG_R8) == 9
    pc = uc.reg_read(UC_ARM_REG_R9) - arm.SCRATCH
    cycles = uc.reg_read(UC_ARM_REG_R10)
    return (pc, cycles, arm.read(reg("RegAW"), 2), arm.read(reg("RegCW"), 2),
            arm.read(reg("RegIX")) >> 16, arm.read(reg("RegIY")) >> 16,
            bytes(uc.mem_read(ram + 0x3F8, 16)), calls)


def check_stream(path, sync):
    # Only the comparison build moves Maxmod refill off the visible scanlines.
    arm = ArmImage(path)
    calls = []
    for name in ('mmStreamUpdate', 'scanKeys'):
        addr = arm.address(name) & ~1
        arm.uc.hook_add(UC_HOOK_CODE, lambda uc, pc, size, data: calls.append(data),
                        name, begin=addr, end=addr)
        arm.stub(name)
    arm.call("myVblank")
    assert calls == (["mmStreamUpdate", "scanKeys"] if sync else ["scanKeys"]), calls


def check(path, compat, sync):
    mov, io = (5, 6) if compat else (7, 7)
    for direction in (1, -1):
        for count in (0, 1, 4):
            state = run(path, b"\xf3\xa5", 5 + count * mov, count, direction)
            expected = bytearray(16)
            for i in range(count):
                offset = i * direction * 2
                expected[8+offset:10+offset] = bytes((16+offset, 17+offset))
            assert state == (2, 0, 0xAABB, 0, 512+2*direction*count,
                             1024+2*direction*count, expected, []), state
        partial = run(path, b"\xf3\xa5", mov - 1, 4, direction)
        assert partial[:6] == (0, 0xFFFFFF00, 0xAABB, 3, 512+2*direction, 1024+2*direction), partial
    for op, ax in zip(range(0xE4, 0xE8), (0xAA78, 0x5678, 0xAABB, 0xAABB)):
        state = run(path, bytes((op, 0x10)), io)
        assert state[:3] == (2, 0, ax) and len(state[-1]) == 1, state
        if op < 0xE6:
            assert state[-1][0][0] == 0x10
        else:
            assert state[-1][0] == (0xBB if op == 0xE6 else 0xAABB, 0x10)
    check_stream(path, sync)
    arm = ArmImage(path)
    chip = arm.address("sphinx0")
    end = arm.address("__itcm_end")
    assert chip % 8 == 0 and arm.address("__itcm_start") <= chip
    assert chip + arm.address("sphinxSize") <= end <= arm.address("__itcm_start") + 0x8000
    # A state from another layout must resume at this ELF's handler slot.
    for name in ("clearDirtyTiles", "drawFrameGfx", "reBankSwitchAll", "setBootRomOverlay"):
        arm.stub(name)
    table = arm.address("lineStateTable")
    for index, line in enumerate((0, 143, 144, 145, 159, 157, 201)):
        arm.write(arm.SCRATCH + arm.address("nextLineChange"), line)
        arm.write(arm.SCRATCH + arm.address("lineState"), 0x02008668)
        arm.call("sphinxLoadState", chip, arm.SCRATCH)
        assert arm.read(chip + arm.address("lineState")) == table + min(index, 4) * 8 + 4
    print("PASS REP MOVSW, restart, IN/OUT, PC, flags, stack, stream service; compatibility:", compat)


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Assertions required")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf", type=Path)
    parser.add_argument("--compat", action="store_true")
    parser.add_argument("--sync", action="store_true")
    args = parser.parse_args()
    check(args.elf, args.compat, args.sync)
