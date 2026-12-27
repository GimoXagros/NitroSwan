"""Synthetic linked ARM tests for dense color and monochrome BG raster writes."""

import sys
from pathlib import Path

from elftools.elf.elffile import ELFFile
from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE
from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R8, UC_ARM_REG_R9,
                               UC_ARM_REG_R10, UC_ARM_REG_R11, UC_ARM_REG_R12,
                               UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_SP)
from validate_palette_mode_runtime import setup, complete


def dense(path):
    arm = setup(path, 1, 0xE0)
    line = arm.address('sphinx0') + arm.address('scanline')
    for y in range(80, 96):
        arm.write(line, y)
        for i in range(65, 121):
            arm.write(arm.SCRATCH + 0x3000 + 2 * i, 0x200 + y + i, 2)
            arm.call('paletteRasterCapturePaletteWrite', 0xFE00 + 2 * i)
        # A second write on the same line supersedes the original.
        arm.write(arm.SCRATCH + 0x3000 + 130, 0x400 + y, 2)
        arm.call('paletteRasterCapturePaletteWrite', 0xFE82)
    complete(arm)
    count = arm.read(arm.address('paletteRasterEventsFrame'), 2)
    dropped = arm.read(arm.address('paletteRasterDroppedFrame'), 2)
    assert (count, dropped) == (896, 0), (count, dropped)
    lut = arm.address('MAPPED_RGB')
    reads = []
    hook = arm.uc.hook_add(UC_HOOK_MEM_READ, lambda uc, op, addr, size, val, data:
                           reads.append(addr), begin=lut, end=lut + 8191)
    arm.call('paletteRasterVBlank')
    assert len(reads) == 128 + 896, len(reads)
    assert arm.read(0x04000004, 2) >> 8 == 24 + 79
    # Consecutive VCOUNT matches do not produce another rising edge.
    arm.write(0x04000006, 24 + 79, 2)
    arm.call('paletteRasterVCountIrq')
    assert arm.read(0x04000004, 2) & 0x30 == 0x10
    assert arm.read(0x05000082, 2) == 0x1041
    # A pending HBlank IRQ can arrive after VCOUNT has advanced into
    # visible drawing. Do not apply the following row's colors early.
    arm.write(0x04000006, 24 + 80, 2)
    samples = []
    sample_hook = arm.uc.hook_add(UC_HOOK_MEM_READ, lambda uc, op, addr, size, val, data:
                                 samples.append((addr, size)), begin=0x04000004, end=0x04000007)
    arm.call('paletteRasterHBlankIrq')
    arm.uc.hook_del(sample_hook)
    # Two separate reads can straddle the HBlank -> drawing boundary.
    assert samples == [(0x04000004, 4)], samples
    assert arm.read(0x05000082, 2) == 0x1041
    # Still outside HBlank: recover a missed row, but not the one after it.
    arm.write(0x04000006, 24 + 81, 2)
    arm.call('paletteRasterHBlankIrq')
    assert arm.read(0x05000082, 2) == 0x1450
    assert arm.read(0x050000F0, 2) == 0x12C8
    # Restart to exercise all 896 writes on time, with no main-RAM LUT reads.
    arm.call('paletteRasterVBlank')
    arm.write(0x04000006, 24 + 79, 2)
    arm.call('paletteRasterVCountIrq')
    arm.write(0x04000004, arm.read(0x04000004, 2) | 2, 2)  # in HBlank
    # Dense replay must not fetch colors through the main-RAM LUT during HBlank.
    reads.clear()
    for y in range(80, 96):
        arm.write(0x04000006, 24 + y, 2)
        arm.call('paletteRasterHBlankIrq')
        assert arm.read(0x05000082, 2) == 0x1400 + y
        assert arm.read(0x050000F0, 2) == 0x1200 + y + 120
        if y == 84:
            # Next visible line, still conserving the same palette.
            arm.write(0x04000004, arm.read(0x04000004, 2) & ~2, 2)
            arm.write(0x04000006, 24 + y + 1, 2)
            arm.call('paletteRasterHBlankIrq')
            assert arm.read(0x05000082, 2) == 0x1400 + y
            arm.write(0x04000004, arm.read(0x04000004, 2) | 2, 2)
    assert not reads, len(reads)
    assert arm.read(0x04000004, 2) & 0x30 == 0
    # Repeated scanout reloads the base, not the 896 already mapped deltas.
    arm.call('paletteRasterVBlank')
    arm.uc.hook_del(hook)
    assert len(reads) == 128, len(reads)
    # A repeated host refresh must restart, not resume the previous cursor.
    arm.uc.reg_write(UC_ARM_REG_R2, 0)
    arm.call('paletteInit', 1, 3)
    remap = arm.read(lut + 2 * (0x400 + 84), 2)
    assert remap != 0x1454
    arm.call('paletteRasterVBlank')
    arm.call('paletteRasterVCountIrq')
    arm.write(0x04000006, 24 + 84, 2)
    arm.call('paletteRasterHBlankIrq')
    assert arm.read(0x05000082, 2) == remap
    arm.uc.reg_write(UC_ARM_REG_R2, 0)
    arm.call('paletteInit', 2, 4)
    arm.write(lut + 2 * (0x400 + 84), 0x4567, 2)
    arm.call('paletteRasterVBlank')
    arm.call('paletteRasterVCountIrq')
    arm.write(0x04000006, 24 + 84, 2)
    arm.call('paletteRasterHBlankIrq')
    assert arm.read(0x05000082, 2) == 0x4567
    arm.call('paletteRasterPrepareStateRestore')
    assert arm.read(0x04000004, 2) & 0x30 == 0
    arm.write(0x04000006, 24 + 85, 2)
    arm.call('paletteRasterHBlankIrq')
    assert arm.read(0x05000082, 2) == 0x4567


def dense_capacity(path):
    # Exercise the last legal color and the end guard on the last visible line.
    arm = setup(path, 1, 0xE0)
    line = arm.address('sphinx0') + arm.address('scanline')
    for y in range(127, 143):
        arm.write(line, y)
        for i in range(64, 128):
            arm.write(arm.SCRATCH + 0x3000 + 2 * i, 0x400 + y + i, 2)
            arm.call('paletteRasterCapturePaletteWrite', 0xFE00 + 2 * i)
    complete(arm)
    assert arm.read(arm.address('paletteRasterEventsFrame'), 2) == 1024
    arm.call('paletteRasterVBlank')
    arm.write(0x04000006, 24 + 126, 2)
    arm.call('paletteRasterVCountIrq')
    arm.write(0x04000004, arm.read(0x04000004, 2) | 2, 2)
    writes = []
    arm.uc.hook_add(UC_HOOK_MEM_WRITE, lambda uc, op, addr, size, val, data:
                    writes.append((addr, size, val)), begin=0x05000000, end=0x050003FF)
    for y in range(127, 143):
        arm.write(0x04000006, 24 + y, 2)
        arm.call('paletteRasterHBlankIrq')
    assert writes == [(0x05000000 + 2 * i, 2, 0x1400 + y + i)
                      for y in range(127, 143) for i in range(64, 128)]
    assert arm.read(0x04000004, 2) & 0x30 == 0


def dense_replacement(path):
    # Same shape and counts, including slot reuse; only the colors differ.
    arm = setup(path, 1, 0xE0)
    for tag in range(1, 6):
        arm.call('paletteRasterBeginFrame')
        for y in (3, 4):
            arm.write(arm.address('sphinx0') + arm.address('scanline'), y)
            arm.write(arm.SCRATCH + 0x3002, 16 * tag + y, 2)
            arm.call('paletteRasterCapturePaletteWrite', 0xFE02)
        complete(arm)
        for _ in range(2):
            arm.call('paletteRasterVBlank')
            arm.write(0x04000006, 26, 2)
            arm.call('paletteRasterVCountIrq')
            arm.write(0x04000004, arm.read(0x04000004, 2) | 2, 2)
            for y in (3, 4):
                arm.write(0x04000006, 24 + y, 2)
                arm.call('paletteRasterHBlankIrq')
                assert arm.read(0x05000002, 2) == 0x1000 + 16 * tag + y


def full_list(path):
    # A dropped adjacent row must not change a sparse frame's IRQ schedule.
    arm = setup(path, 1, 0xE0)
    line = arm.address('sphinx0') + arm.address('scanline')
    for y in range(0, 32, 2):
        arm.write(line, y)
        for index in range(1, 65):
            arm.write(arm.SCRATCH + 0x3000 + 2 * index, 0x300 + y, 2)
            arm.call('paletteRasterCapturePaletteWrite', 0xFE00 + 2 * index)
    # A duplicate in the last accepted row still updates at capacity.
    arm.write(arm.SCRATCH + 0x3002, 0x567, 2)
    arm.call('paletteRasterCapturePaletteWrite', 0xFE02)
    arm.write(line, 31)
    arm.write(arm.SCRATCH + 0x3002, 0x678, 2)
    arm.call('paletteRasterCapturePaletteWrite', 0xFE02)
    complete(arm)
    assert arm.read(arm.address('paletteRasterEventsFrame'), 2) == 1024
    assert arm.read(arm.address('paletteRasterDroppedFrame'), 2) == 1
    arm.call('paletteRasterVBlank')
    for target in range(25, 57, 2):
        assert arm.read(0x04000004, 2) >> 8 == target
        arm.call('paletteRasterVCountIrq')
    assert arm.read(0x05000002, 2) == 0x1567


def capture_reads(path):
    # A repeated index on a new line must not scan previous entries.
    arm = setup(path, 1, 0xE0)
    line = arm.address('sphinx0') + arm.address('scanline')
    reads = []
    with path.open('rb') as stream:
        sym = ELFFile(stream).get_section_by_name('.symtab').get_symbol_by_name('paletteStorage')[0]
        start, size = sym['st_value'], sym['st_size']
    arm.uc.hook_add(UC_HOOK_MEM_READ, lambda uc, kind, addr, size, val, data:
                    reads.append(addr), begin=start, end=start + size - 1)
    for y in (10, 11, 12):
        reads.clear()
        arm.write(line, y)
        arm.write(arm.SCRATCH + 0x3002, 0x700 + y, 2)
        arm.call('paletteRasterCapturePaletteWrite', 0xFE02)
    assert not reads, reads
    complete(arm)
    assert arm.read(arm.address('paletteRasterEventsFrame'), 2) == 3


def sparse_rollover(path):
    # While displaying A, finish B and C before VBlank, then start D.
    # A's second row must survive; the next refresh must start C, not B/D.
    arm = setup(path, 1, 0xE0)
    line = arm.address('sphinx0') + arm.address('scanline')

    def produce(tag):
        arm.call('paletteRasterBeginFrame')
        for y, idx, value in ((2, 1, 0xF010), (2, 1, 0xF020), (142, 127, 0xF030)):
            arm.write(line, y)
            arm.write(arm.SCRATCH + 0x3000 + 2 * idx, value + tag, 2)
            arm.call('paletteRasterCapturePaletteWrite', 0xFE00 + 2 * idx)

    produce(1)
    complete(arm)
    arm.call('paletteRasterVBlank')
    assert arm.read(0x04000004, 2) >> 8 == 27
    arm.call('paletteRasterVCountIrq')
    assert arm.read(0x05000002, 2) == 0x1021
    assert arm.read(0x04000004, 2) >> 8 == 167
    for tag in (2, 3):
        produce(tag)
        complete(arm)
    produce(4)
    arm.call('paletteRasterVCountIrq')
    assert arm.read(0x050000FE, 2) == 0x1031
    for _ in range(2):
        arm.call('paletteRasterVBlank')
        assert arm.read(0x05000002, 2) == 0x1022
        arm.call('paletteRasterVCountIrq')
        assert arm.read(0x05000002, 2) == 0x1023
        arm.call('paletteRasterVCountIrq')
        assert arm.read(0x050000FE, 2) == 0x1033
        assert arm.read(0x04000004, 2) & 0x30 == 0


def mono(path):
    arm = setup(path, 0, 0)
    arm.call('initIOMap', 0)
    arm.stub('intEepromReset')
    arm.call('ioReset')
    spx = arm.address('sphinx0')
    arm.write(spx + arm.address('scanline'), 79)
    arm.uc.reg_write(UC_ARM_REG_R12, spx)
    arm.call('wsvWrite16', 0x5674, 0x20)
    assert arm.read(spx + arm.address('wsvPalette0'), 2) == 0x5674
    assert arm.uc.reg_read(UC_ARM_REG_R12) == spx
    complete(arm)
    assert arm.read(arm.address('paletteRasterEventsFrame'), 2) == 2
    for _ in range(2):
        arm.write(0x05000000, 0x1234, 2)
        arm.write(0x05000200, 0x4321, 2)
        arm.call('paletteRasterVBlank')
        assert arm.read(0x04000004, 2) >> 8 == 104
        assert arm.read(0x05000008, 2) == 0x600
        assert arm.read(0x05000002, 2) == 0x601
        arm.write(0x04000006, 104, 2)
        arm.call('paletteRasterVCountIrq')
        assert arm.read(0x05000008, 2) == 0x604
        assert arm.read(0x05000002, 2) == 0x607
        assert arm.read(0x05000006, 2) == 0x605
        assert arm.read(0x05000000, 2) == 0x1234
        assert arm.read(0x05000200, 2) == 0x4321


def port_masks(path):
    arm = setup(path, 0, 0)
    arm.call('initIOMap', 0)
    arm.stub('intEepromReset')
    arm.call('ioReset')
    spx = arm.address('sphinx0')
    arm.write(spx + arm.address('scanline'), 42)
    arm.uc.reg_write(UC_ARM_REG_R12, spx)
    for port in range(0x20, 0x40):
        arm.call('wsvWrite', 0xFF, port)
        assert arm.uc.reg_read(UC_ARM_REG_R0) == 0xFF
        assert arm.uc.reg_read(UC_ARM_REG_R1) == port
        assert arm.uc.reg_read(UC_ARM_REG_R12) == spx
        addr = spx + arm.address('wsvPalette0') + port - 0x20
        assert arm.read(addr, 1) == (0x70 if port in (
            0x28, 0x2A, 0x2C, 0x2E, 0x38, 0x3A, 0x3C, 0x3E) else 0x77)
    complete(arm)
    assert arm.read(arm.address('paletteRasterEventsFrame'), 2) == 32


def itcm_range(path):
    with path.open('rb') as stream:
        itcm = ELFFile(stream).get_section_by_name('.itcm')
        return itcm['sh_addr'], itcm['sh_addr'] + itcm['sh_size']


def capture_bridge(path):
    arm = setup(path, 1, 0xE0)
    arm.write(arm.address('sphinx0') + arm.address('scanline'), 80)
    arm.write(arm.SCRATCH + 0x3002, 0x4321, 2)
    pcs = []
    hook = arm.uc.hook_add(UC_HOOK_CODE, lambda uc, pc, size, data: pcs.append(pc))
    arm.call('paletteRamWriteNotify', 0x0FE02000, 0x4321)
    arm.uc.hook_del(hook)
    assert arm.uc.reg_read(UC_ARM_REG_R0) == 0x0FE02000
    assert arm.uc.reg_read(UC_ARM_REG_R1) == 0x4321
    complete(arm)
    assert arm.read(arm.address('paletteRasterEventsFrame'), 2) == 1
    start, end = itcm_range(path)
    assert all(start <= pc < end for pc in pcs), [hex(pc) for pc in pcs if not start <= pc < end][:3]


def palette_words(path):
    arm = setup(path, 1, 0xE0)
    ram, table = arm.address('wsRAM'), arm.address('V30OpTable')
    spx = arm.address('sphinx0')
    pal = ram + 0xFE00
    arm.write(table - 4, ram)
    arm.write(spx + arm.address('paletteRAM'), pal)
    arm.write(spx + arm.address('scanline'), 12)
    arm.call('paletteRasterBeginFrame')
    reads = []
    arm.uc.hook_add(UC_HOOK_MEM_READ, lambda uc, op, addr, size, val, data:
                    reads.append(addr), begin=pal, end=pal + 511)

    def store(symbol, addr, value):
        regs = {UC_ARM_REG_R0: addr << 12, UC_ARM_REG_R1: value, UC_ARM_REG_R11: table,
                UC_ARM_REG_R8: 8, UC_ARM_REG_R9: 9, UC_ARM_REG_R10: 10,
                UC_ARM_REG_SP: arm.uc.reg_read(UC_ARM_REG_SP)}
        for reg, val in regs.items():
            arm.uc.reg_write(reg, val)
        arm.uc.reg_write(UC_ARM_REG_LR, arm.RETURN)
        arm.uc.emu_start(arm.address(symbol), arm.RETURN, count=1000)
        assert arm.uc.reg_read(UC_ARM_REG_PC) == arm.RETURN
        assert all(arm.uc.reg_read(reg) == val for reg, val in regs.items())

    active = arm.address('captureFrame')
    frame_reads = []
    arm.uc.hook_add(UC_HOOK_MEM_READ, lambda uc, op, addr, size, val, data:
                    frame_reads.append(addr), begin=active, end=active + 3)
    store('dmaWriteMem20W', 0xFE82, 0x4321)
    assert frame_reads
    frame_reads.clear()
    # A duplicate RGB12 upload only needs the four-word assembly bridge.
    sp = arm.uc.reg_read(UC_ARM_REG_SP)
    spills = []
    hook = arm.uc.hook_add(UC_HOOK_MEM_WRITE, lambda uc, op, addr, size, val, data:
                           spills.append(sp - addr), begin=sp - 1024, end=sp - 17)
    store('dmaWriteMem20W', 0xFE82, 0x4321)
    arm.uc.hook_del(hook)
    assert not spills, spills
    assert not frame_reads, frame_reads
    store('cpuWriteMem20W', 0xFE82, 0xABCD4321)
    assert arm.read(pal + 130, 2) == 0x4321
    assert not reads, reads  # Aligned words already provide both bytes.
    store('cpuWriteMem20', 0xFE83, 0x05)
    assert arm.read(pal + 130, 2) == 0x0521
    # The high nibble is readable RAM but does not change the displayed RGB12.
    arm.write(spx + arm.address('scanline'), 13)
    store('dmaWriteMem20W', 0xFE82, 0xF521)
    assert arm.read(pal + 130, 2) == 0xF521
    arm.write(spx + arm.address('scanline'), 14)
    store('cpuWriteMem20', 0xFE83, 0xA5)
    assert arm.read(pal + 130, 2) == 0xA521
    complete(arm)
    assert arm.read(arm.address('paletteRasterEventsFrame'), 2) == 1
    arm.call('paletteRasterVBlank')
    arm.call('paletteRasterVCountIrq')
    assert arm.read(0x05000082, 2) == 0x1521
    # A palette upload must store the whole word, but cannot dirty a map
    # or tile. Keep invalidation for the last real tile and adjacent RAM.
    dirty = arm.address('DIRTYTILES')
    for symbol in ('cpuWriteMem20W', 'dmaWriteMem20W'):
        for address in (0x0000, 0x7FFE, 0xBFFE, 0xFDFE, 0xFE00, 0xFEFE, 0xFFFE):
            marker = dirty + (address >> 5)
            arm.write(marker, 0xA5, 1)
            store(symbol, address, 0xFB56)
            assert arm.read(ram + address, 2) == 0xFB56
            assert arm.read(marker, 1) == (0 if address < 0xFE00 else 0xA5), (symbol, hex(address))
    # An identical write in a different video mode must still invalidate replay.
    arm.call('paletteRasterBeginFrame')
    store('dmaWriteMem20W', 0xFE82, 0x352)
    arm.write(spx + arm.address('wsvVideoMode'), 0x80, 1)
    store('dmaWriteMem20W', 0xFE82, 0x352)
    arm.write(spx + arm.address('wsvVideoMode'), 0xE0, 1)
    complete(arm)
    assert arm.read(arm.address('paletteRasterEventsFrame'), 2) == 0


def dense_irq(path):
    # A section attribute on an inlined helper does not keep the IRQ in ITCM.
    start, end = itcm_range(path)
    for ime in (0, 1):
        arm = setup(path, 0, 0)
        arm.call('initIOMap', 0)
        arm.stub('intEepromReset')
        arm.call('ioReset')
        spx = arm.address('sphinx0')
        for y, value in enumerate((0x5674, 0x3201), 79):
            arm.write(spx + arm.address('scanline'), y)
            arm.uc.reg_write(UC_ARM_REG_R12, spx)
            arm.call('wsvWrite16', value, 0x20)
        complete(arm)
        arm.write(0x04000208, ime)
        arm.write(0x04000210, 0x10009)
        arm.write(0x04000004, 8, 2)
        writes = []
        arm.uc.hook_add(UC_HOOK_MEM_WRITE, lambda uc, kind, addr, size, val, data:
                        writes.append(addr), begin=0x040000B0, end=0x040000DF)
        for shade in (0x604, 0x765):
            arm.write(arm.address('MAPPED_BNW') + 8, shade, 2)
            arm.call('paletteRasterVBlank')
            arm.write(0x04000006, 102, 2)
            arm.call('paletteRasterVCountIrq')
            arm.write(0x04000004, arm.read(0x04000004, 2) | 2, 2)  # in HBlank
            # The first HBlank precedes the first change. Nothing in the
            # triple-buffered event storage is needed on this empty row.
            reads = []
            empty = arm.uc.hook_add(UC_HOOK_MEM_READ, lambda uc, kind, addr, size, val, data:
                                    reads.append(addr), begin=0x02000000, end=0x023FFFFF)
            arm.call('paletteRasterHBlankIrq')
            arm.uc.hook_del(empty)
            assert not reads, reads
            assert arm.read(0x05000008, 2) == 0x600
            arm.write(0x04000006, 103, 2)
            pcs = []
            shade_reads = []
            event_reads = []
            # Two due events and one lookahead: do not fetch the frame
            # descriptor or decode individual fields from main RAM.
            event_hook = arm.uc.hook_add(UC_HOOK_MEM_READ,
                lambda uc, kind, addr, size, val, data: event_reads.append((addr, size)),
                begin=0x02000000, end=0x023FFFFF)
            table = arm.address('MAPPED_BNW')
            # Resolve the eight guest shades at VBlank, not inside HBlank.
            read_hook = arm.uc.hook_add(UC_HOOK_MEM_READ, lambda uc, kind, addr, size, val, data:
                                        shade_reads.append(addr), begin=table, end=table + 31)
            hook = arm.uc.hook_add(UC_HOOK_CODE, lambda uc, pc, size, data: pcs.append(pc))
            arm.call('paletteRasterHBlankIrq')
            arm.uc.hook_del(hook)
            arm.uc.hook_del(read_hook)
            arm.uc.hook_del(event_hook)
            assert len(event_reads) <= 3, event_reads
            assert not shade_reads, shade_reads
            assert arm.read(0x05000008, 2) == shade
            assert arm.read(0x05000002, 2) == 0x607
            assert pcs and all(start <= pc < end for pc in pcs), hex(pcs[0])
            arm.write(0x04000006, 104, 2)
            arm.call('paletteRasterHBlankIrq')
            assert arm.read(0x05000008, 2) == 0x601
            assert arm.read(0x04000208) == ime
            assert arm.read(0x04000210) == 0x10009
            assert arm.read(0x04000004, 2) & 0x38 == 8
            assert not writes, writes


if __name__ == '__main__':
    if not __debug__:
        sys.exit('Assertions required')
    for case in (mono, dense, port_masks, dense_irq, capture_bridge, sparse_rollover,
                 capture_reads, full_list, dense_capacity, dense_replacement, palette_words):
        if len(sys.argv) == 2 or case.__name__ == sys.argv[2]:
            case(Path(sys.argv[1]))
            print('PASS', case.__name__)
