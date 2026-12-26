"""Exercise real ARM9 stream callbacks on synthetic, non-audio ring markers."""
import sys
from pathlib import Path

from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE
from unicorn.arm_const import UC_ARM_REG_R1
from validate_renderer_runtime import ArmImage


def check(path):
    arm = ArmImage(path)
    ring = arm.address("WAVBUFFER")
    base = arm.address("sphinx0")
    dst = arm.SCRATCH + 0x100
    reads, io = [], []
    arm.uc.hook_add(UC_HOOK_MEM_READ, lambda uc, op, addr, size, val, data:
                    reads.append((addr - ring) // 4), begin=ring, end=ring + 8191)
    arm.uc.hook_add(UC_HOOK_MEM_WRITE, lambda uc, op, addr, size, val, data:
                    io.append(addr), begin=0x04000000, end=0x0400FFFF)
    for i in range(2048):
        arm.write(ring + 4 * i, 0x01000100 + i * 0x10001)

    def render(start, produced, length, speaker=False, muted=False):
        reads.clear()
        arm.set("muteSound", int(muted))
        arm.write(base + arm.address("wsvSoundOutput"), 0 if speaker else 0x80, 1)
        arm.set("pcmReadPtr", start)
        arm.set("pcmWritePtr", start)
        arm.set("sndWritePtr", (start + produced) & 0xFFFFFFFF)
        arm.write(dst - 4, 0xBADF00D)
        arm.write(dst + 4 * length, 0xBADF00D)
        assert arm.call("soundRender", length, dst) == length
        assert arm.read(dst - 4) == arm.read(dst + 4 * length) == 0xBADF00D
        assert not io
        return [arm.read(dst + 4 * i) for i in range(length)]

    # A writer can be interrupted with its newest two samples still in flight.
    # Neither those two nor old words after the write position are playable.
    for speaker in (False, True):
        render(2046, 6, 8, speaker)
        assert set(reads) <= {2046, 2047, 0, 1}, reads
        assert reads == [2046]*4 + [2047]*4, reads
        assert arm.read(arm.address("pcmReadPtr")) == 2048
        render(2046, 10, 8, speaker)
        assert reads == [2046, 2046, 2047, 2047, 0, 0, 1, 1], reads
        assert arm.read(arm.address("pcmReadPtr")) == 2050
        assert render(50, 2, 320, speaker) == [0]*320
        assert not reads and arm.read(arm.address("pcmReadPtr")) == 50
        render(50, 700, 320, speaker, True)
        assert not reads and arm.read(arm.address("pcmReadPtr")) == 50
    # Alternating 128/192 arrivals at half speed must not toggle the rate
    # by tens of frames at each callback when a reserve is available.
    writer, reader = 352, 0
    rates = []
    for produced in (128, 192)*16:
        writer += produced
        render(reader, writer - reader, 320)
        rates.append(arm.read(arm.address("pcmReadPtr")) - reader)
        reader += rates[-1]
    assert max(rates) - min(rates) <= 5, rates
    assert 320 <= writer - reader <= 400
    # Bursts above half speed should not cross directly into the aggressive
    # near-full correction. Allow < 5% variation of the 320-frame request.
    writer, reader = 704, 0
    rates = []
    for supply in (144, 240)*32:
        writer += supply
        render(reader, writer - reader, 320)
        reader = arm.read(arm.address("pcmReadPtr"))
        rates.append(len(set(reads)))
    assert max(rates[32:]) - min(rates[32:]) < 16, rates[-4:]
    assert 450 < writer - reader < 750
    render(0, 1344, 320)
    assert reads == list(range(320))
    # Unwrap an overrun and discard only the oldest overwritten words.
    arm.set("pcmReadPtr", 0)
    arm.set("pcmWritePtr", 2040)
    arm.set("sndWritePtr", 2056)
    reads.clear()
    assert arm.call("soundRender", 320, dst) == 320
    assert reads == list(range(8, 328))
    assert render(2046, 20, 4) == [0x08FE08FE, 0x08FF08FF, 0x01000100, 0x01010101]
    assert render(2046, 10, 8) == [0x08FE08FE]*2 + [0x08FF08FF]*2 + [0x01000100]*2 + [0x01010101]*2
    assert render(9, 0, 0) == [] and not reads
    for length in (316, 320, 332, 400, 640):
        render(0xFFFFFFFE, 514, length)
        assert len(reads) == length and all(((i + 2) & 2047) < 160 for i in reads)
        assert arm.read(arm.address("pcmReadPtr")) == 158
        assert arm.read(arm.address("pcmWritePtr")) == 512
    render(12, 0, 320)
    assert not reads
    arm.set("neededExtra", 0x1234)
    arm.write(base + arm.address("missingSamplesCnt"), 0x5678)
    arm.call("soundReset")
    assert arm.read(arm.address("neededExtra")) == 0
    assert arm.read(base + arm.address("missingSamplesCnt")) == 0
    assert arm.read(arm.address("pcmRequested")) == 0
    # Recovery after a stall: request accounting must not silently shrink,
    # and stable production must switch back to one source word per output.
    writer = 1024
    for i, supply in enumerate([160]*24 + [480]*6 + [320]*16):
        writer += supply
        arm.set("sndWritePtr", writer)
        reads.clear()
        assert arm.call("soundRender", 320, dst) == 320
        assert arm.read(arm.address("pcmRequested")) == (i+1)*320
        assert arm.read(arm.address("pcmWritePtr")) == writer
        assert 2 <= writer - arm.read(arm.address("pcmReadPtr")) <= 2048
        assert len(reads) == 320
        if i >= 30:
            assert len(set(reads)) == 320
    assert not io
    # A full lap while callbacks are delayed must not look like zero arrivals.
    # Stop at the mixer entry: the last pair is reserved, not yet committed.
    mixer = arm.address("wsAudioMixer")
    targets = []
    arm.uc.hook_add(UC_HOOK_CODE, lambda uc, pc, size, data:
                    targets.append(uc.reg_read(UC_ARM_REG_R1)), begin=mixer, end=mixer)
    arm.stub("wsAudioMixer")
    for produced in (2048, 2050, 4098):
        arm.call("soundReset")
        arm.set("pcmReadPtr", 1024)
        targets.clear()
        for _ in range(produced // 2):
            arm.call("soundUpdate")
        assert targets == [ring + 4 * ((1024 + i) % 2048) for i in range(0, produced, 2)]
        reads.clear()
        assert arm.call("soundRender", 400, dst) == 400
        first = (1024 + produced) % 2048
        assert reads == list(range(first, first + 400)), (produced, len(reads))
        assert arm.read(arm.address("pcmWritePtr")) == 1024 + produced
    assert not io
    print("PASS PCM consumption, stereo, speaker, in-flight guard, wrap, mute, reset, ABI, MMIO")


if __name__ == "__main__":
    if not __debug__:
        sys.exit("Assertions required")
    check(Path(sys.argv[1]))
