"""Linked DS BG bank ownership and simulated VBlank interleaving; no LCD timing."""

import sys
from pathlib import Path

from elftools.elf.elffile import ELFFile
from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_WRITE
from unicorn.arm_const import (
    UC_ARM_REG_CPSR,
    UC_ARM_REG_LR,
    UC_ARM_REG_PC,
    UC_ARM_REG_R0,
    UC_ARM_REG_SP,
)
from validate_character_motion_runtime import complete, invoke, packed_tile
from validate_2bpp_runtime import pixels
from validate_renderer_runtime import ArmImage

BG = 0x06008000
BANK = 0x8000
SPILL = BG + 2 * BANK
CNT = 0x04000008
IME = 0x04000208
MASK = 15 << 2
CONTROL = (0x8002, 0x8201)


def setup(path):
    a = ArmImage(path)
    invoke(a, "wsVideoInit", a.address("wsRAM"))
    for i, ctrl in enumerate(CONTROL):
        a.set(f"GFX_BG{i}CNT", ctrl | 8, 2)
        a.write(CNT + 2 * i, ctrl | 8, 2)
    a.write(IME, 1)
    a.call("objTileBufferReset")
    return a


def display(a):
    regs = [a.read(CNT + 2 * i, 2) for i in range(2)]
    assert tuple(r & ~MASK for r in regs) == CONTROL, regs
    base = regs[0] & MASK
    assert base in (8, 16, 24) and regs[1] & MASK == base, regs
    return 0x06000000 + (base << 12)


def bank(a, address):
    return bytes(a.uc.mem_read(address, BANK))


def validate_sequence(path, mode, ime):
    a = setup(path)
    a.write(IME, ime)
    a.write(a.address("sphinx0") + a.address("wsvVideoMode"), mode, 1)
    a.stub("wsvUpdateIcons")
    writes = []
    a.uc.hook_add(
        UC_HOOK_MEM_WRITE,
        lambda uc, op, addr, size, value, data: writes.append((addr, size)),
        begin=0x04000000,
        end=0x04000FFF,
    )
    # No VBlank after the second and third completions: newest ready wins.
    spill_traffic = []
    a.uc.hook_add(UC_HOOK_MEM_WRITE,
                  lambda uc, op, addr, size, value, data: spill_traffic.append(size),
                  begin=SPILL, end=SPILL + BANK - 1)
    last = None
    for index in range(7):
        active = display(a)
        protected = bank(a, active)
        color = mode >= 0xC0
        mask = {0: 0x44, 0x80: 0x44, 0xC0: 0x20, 0xE0: 0x10}[mode]
        dirty = a.address("DIRTYTILES") + (0x200 if color else 0x100)
        count = 1024 if color else 256
        a.uc.mem_write(dirty, bytes([mask]) * count)
        # Sparse writes at both ends; retain the untouched tiles, even on spill.
        group = count - 1 if index % 2 else 0
        raw = a.address("wsRAM") + (0x4000 if color else 0x2000)
        if index != 5:
            a.write(dirty + group, 0, 1)
            a.uc.mem_write(raw + 32 * group, bytes([index * 31 + 1]) * 32)
        writes.clear()
        spill_traffic.clear()
        invoke(a, "newFrame")
        assert display(a) == active and bank(a, active) == protected, (mode, index)
        assert all(addr == IME for addr, size in writes), writes[:5]
        assert a.read(IME) == ime
        here = BG + a.read(a.address("wsvBgTileOffset"), 2)
        current = bank(a, here)
        assert a.read(a.address("bgBytesCopiedFrame")) <= BANK
        if index == 2:
            assert sum(spill_traffic) == BANK  # First snapshot is uninitialized.
        if index == 3:
            # Only the first group changed since the first snapshot.
            assert sum(spill_traffic) == 1024, (mode, sum(spill_traffic))
        if index == 4:
            # Neither in-place decode synchronized the other decoder bank.
            assert a.read(a.address("bgBytesCopiedFrame")) == 2048
        if last is not None:
            if index == 5:
                assert current == last and a.read(a.address("bgBytesCopiedFrame")) == 0
            else:
                assert current != last
                stride = 32 if color else 64
                # Both halves of a 2bpp bank must preserve all untouched tiles.
                for base in ((0,) if color else (0, BANK // 2)):
                    pos = base + group * stride
                    end = base + count * stride
                    assert current[base:pos] == last[base:pos]
                    assert current[pos+stride:end] == last[pos+stride:end]
                assert (
                    current[:32] == last[:32] if group else current[-32:] == last[-32:]
                )
        if index == 3:
            # Frame three is being built: the previous completed image must
            # remain presentable twice, including its final tile.
            for _ in range(2):
                a.call("videoTileBufferVBlank")
                assert display(a) == SPILL and bank(a, SPILL) == last
        complete(a)
        if index not in (1, 2):
            a.call("videoTileBufferVBlank")
            assert bank(a, display(a)) == current
        assert all(
            addr == IME or (addr in (CNT, CNT + 2) and size == 2)
            for addr, size in writes
        ), writes[:5]
        assert a.read(IME) == ime
        last = current
    # Restore may decode before the next line-zero callback.
    active = display(a)
    a.call("objTileBufferReset")
    assert BG + a.read(a.address("wsvBgTileOffset"), 2) != active
    assert a.read(IME) == ime


def sparse_swaps(path, mode, ime):
    a = setup(path)
    a.stub("wsvUpdateIcons")
    a.write(IME, ime)
    a.write(a.address("sphinx0") + a.address("wsvVideoMode"), mode, 1)
    four = mode >= 0xC0
    count = 1024 if four else 256
    mask = {0: 0x44, 0x80: 0x44, 0xC0: 0x20, 0xE0: 0x10}[mode]
    dirty = a.address("DIRTYTILES") + (0x200 if four else 0x100)
    raw = a.address("wsRAM") + (0x4000 if four else 0x2000)
    expected = bytearray(b"\xa5" * BANK)
    a.uc.mem_write(BG + BANK, bytes(expected))
    writes = []
    a.uc.hook_add(UC_HOOK_MEM_WRITE,
                  lambda uc, op, addr, size, value, data: writes.append(addr),
                  begin=0x04000000, end=0x04000FFF)
    traffic = []
    a.uc.hook_add(UC_HOOK_MEM_WRITE,
                  lambda uc, op, addr, size, value, data: traffic.append(size),
                  begin=BG, end=SPILL - 1)
    # Different groups on consecutive frames: the *previous* changes must
    # follow the swap, including across a clean frame and at both ends.
    edge = 32 if four else 8
    for n, groups in enumerate(((0,), (count-1,), (), (count//2-1,),
                                (edge-1, edge, count-edge), (1,), (0,))):
        active = display(a)
        protected = bank(a, active)
        a.uc.mem_write(dirty, bytes([mask]) * count)
        for group in groups:
            if mode == 0xC0:
                data = bytes(255 if (n+1) & (1 << bit) else 0 for bit in range(4)) * 8
            elif mode == 0xE0:
                data = bytes([17 * (n+1)]) * 32
            else:
                data = bytes([1 + n * 13, 0x8F]) * 16
            a.uc.mem_write(raw + 32 * group, data)
            a.write(dirty + group, 0, 1)
            if four:
                expected[group * 32:group * 32 + 32] = bytes([17 * (n+1)]) * 32
                continue
            for base, opaque in ((0, True), (BANK // 2, False)):
                off = base + group * 64
                expected[off:off + 64] = pixels(data, opaque)
        traffic.clear()
        invoke(a, "newFrame")
        assert bank(a, active) == protected
        complete(a)
        a.call("videoTileBufferVBlank")
        assert bank(a, display(a)) == expected, n
        assert a.read(IME) == ime
        assert all(reg in (IME, CNT, CNT + 2) for reg in writes)
        copied = a.read(a.address("bgBytesCopiedFrame"))
        assert sum(traffic) == copied + (32 if four else 128) * len(groups)
        if n == 1:  # First swap after in-place decode must seed both banks.
            assert copied == BANK
        if n in (3, 4, 6):
            assert copied <= 1024, (mode, n, copied)


def interrupt_copy(path, partial):
    a = setup(path)
    with path.open("rb") as stream:
        section = ELFFile(stream).get_section_by_name(".itcm")
        start = section["sh_addr"]
        assert start <= a.address("seedBgBank") < start + section["sh_size"]
    packed_tile(a, 0x11)
    complete(a)
    a.call("videoTileBufferVBlank")
    packed_tile(a, 0x22)
    complete(a)
    if partial:
        # Establish the snapshot, then interrupt the next sparse refresh.
        packed_tile(a, 0x44)
        complete(a)
        assert a.read(SPILL) == 0x22222222
    ready_word = 0x44444444 if partial else 0x22222222
    a.write(a.address("DIRTYTILES") + 0x200, 0, 1)
    a.uc.mem_write(a.address("wsRAM") + 0x4000, b"\x33" * 32)
    # Stop at an instruction boundary, not partway through a multiple store.
    seen = []

    def mark(*args):
        seen.append(True)

    def stop(uc, pc, size, data):
        if seen:
            uc.emu_stop()

    midpoint = SPILL + (512 if partial else BANK // 2)
    mem = a.uc.hook_add(UC_HOOK_MEM_WRITE, mark, begin=midpoint, end=midpoint + 31)
    code = a.uc.hook_add(UC_HOOK_CODE, stop)
    sp = a.uc.reg_read(UC_ARM_REG_SP)
    a.uc.reg_write(UC_ARM_REG_R0, 0xE0)
    a.uc.reg_write(UC_ARM_REG_LR, a.RETURN)
    a.uc.emu_start(a.address("objTileBufferBeginFrame"), a.RETURN, count=2000000)
    a.uc.hook_del(mem)
    a.uc.hook_del(code)
    assert seen and a.read(IME) == 1 and a.read(display(a)) == 0x11111111
    saved = a.uc.context_save()
    pc = a.uc.reg_read(UC_ARM_REG_PC)
    thumb = (a.uc.reg_read(UC_ARM_REG_CPSR) >> 5) & 1
    a.uc.reg_write(UC_ARM_REG_SP, sp - 0x4000)
    a.call("videoTileBufferVBlank")
    newly_active = display(a)
    assert newly_active != SPILL and a.read(newly_active) == ready_word
    a.uc.context_restore(saved)
    a.uc.emu_start(pc | thumb, a.RETURN, count=2000000)
    assert (
        a.uc.reg_read(UC_ARM_REG_PC) == a.RETURN and a.uc.reg_read(UC_ARM_REG_SP) == sp
    )
    a.call("transferVRAM16Packed")
    assert a.read(newly_active) == ready_word and a.read(IME) == 1
    if partial:
        assert a.read(a.address("bgBytesCopiedFrame")) == 2048
    complete(a)
    a.call("videoTileBufferVBlank")
    assert a.read(display(a)) == 0x33333333


if __name__ == "__main__":
    if not __debug__:
        sys.exit("Run without -O to enable assertions")
    target = Path(sys.argv[1])
    for video_mode in (0, 0x80, 0xC0, 0xE0):
        for initial_ime in (0, 1):
            validate_sequence(target, video_mode, initial_ime)
        print(f"PASS BG ownership mode {video_mode:#04x}")
    for video_mode in (0, 0x80, 0xC0, 0xE0):
        for initial_ime in (0, 1):
            sparse_swaps(target, video_mode, initial_ime)
        print(f"PASS sparse BG traffic and retained pixels {video_mode:#04x}")
    for partial in (False, True):
        interrupt_copy(target, partial)
    print("PASS VBlank during full and sparse snapshot copies")
