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
    # Exercise all stereo tail lengths across a ring wrap. The copy must
    # preserve both cursors for the subsequent queue feedback calculation.
    for length in (1, 2, 3, 316, 317, 318, 319, 639, 640):
        arm.set("neededExtra", 0)
        values = render(2046, 514, length)
        taken = min(length, 160)
        expected = [(2046 + i * taken // length) % 2048 for i in range(length)]
        assert reads == expected
        assert values == [0x01000100 + i * 0x10001 for i in expected]
        feedback = (1024 - (514 - taken)) // 8
        assert arm.read(arm.address("neededExtra")) == feedback
        assert arm.read(base + arm.address("missingSamplesCnt")) == (feedback & ~1)
    for length in (316, 320, 332, 400, 640):
        render(0xFFFFFFFE, 514, length)
        assert len(reads) == length and all(((i + 2) & 2047) < 160 for i in reads)
        assert arm.read(arm.address("pcmReadPtr")) == 158
        assert arm.read(arm.address("pcmWritePtr")) == 512
    render(12, 0, 320)
    assert not reads
    # Equal long-term supply can arrive in bursts on either side of the
    # catch-up knee. Don't turn that cadence into large playback-rate swings.
    for reserve, pattern, mean in ((600, (168, 168, 256), 197),
                                   (700, (144, 144, 288, 288), 216),
                                   (768, (208, 292), 250)):
        arm.call("soundReset")
        writer, reader = reserve, 0
        rates = []
        for supply in pattern * 32:
            writer += supply
            render(reader, writer - reader, 320)
            end = arm.read(arm.address("pcmReadPtr"))
            assert 0 < end - reader <= (writer - reader - 2) // 2
            rates.append(end - reader)
            reader = end
        steady = rates[len(rates) // 2:]
        assert max(steady) - min(steady) <= 5, steady
        assert abs(sum(steady) / len(steady) - mean) < 1
        assert abs(writer - reader - reserve) < 80
    # The same supply ratio with alternating output lengths must not
    # modulate the step just because the previous callback was shorter.
    arm.call("soundReset")
    writer, reader = 636, 0
    ratios = []
    for supply, length in ((216, 320), (213, 316)) * 32:
        writer += supply
        render(reader, writer - reader, length)
        end = arm.read(arm.address("pcmReadPtr"))
        assert 0 < end - reader <= (writer - reader - 2) // 2
        ratios.append((end - reader) / length)
        reader = end
    steady = ratios[len(ratios) // 2:]
    assert max(steady) - min(steady) <= 0.005, steady
    assert abs(writer - reader - 636) < 80
    # Multi-callback supply bursts can cross the catch-up knee without
    # reaching a 1:1 refill. Avoid switching abruptly to the raw budget.
    for mean, span in ((232, 4), (236, 6)):
        arm.call("soundReset")
        writer, reader = 720, 0
        rates = []
        for supply in ((mean - 44,) * span + (mean + 44,) * span) * 16:
            writer += supply
            render(reader, writer - reader, 320)
            end = arm.read(arm.address("pcmReadPtr"))
            rates.append(end - reader)
            reader = end
            assert 320 <= writer - reader < 1024
        steady = rates[len(rates) // 2:]
        # For shorter bursts stay within 1% of a 320-frame callback.
        limit = 3 if span == 4 else 16
        assert max(steady) - min(steady) <= limit, (mean, min(steady), max(steady))
        assert abs(sum(steady) / len(steady) - mean) < 1
    # A sustained +/-8 supply ripple should be attenuated, not passed
    # straight through. Keep the mean, and ignore the cold-start transient.
    arm.call("soundReset")
    writer, reader = 756, 0
    rates = []
    for supply in ((260,) * 10 + (276,) * 10) * 16:
        writer += supply
        render(reader, writer - reader, 320)
        end = arm.read(arm.address("pcmReadPtr"))
        rates.append(end - reader)
        reader = end
    steady = rates[len(rates) // 2:]
    # Remove at least a quarter of the 16-frame peak-to-peak ripple.
    assert max(steady) - min(steady) <= 12, (min(steady), max(steady))
    assert abs(sum(steady) / len(steady) - 268) < 1
    # Prime representative rates, then replay isolated queue excursions.
    # Compare ratios: a shorter request alone can account for several frames.
    for seed, length, queued, request, limit in ((992, 320, 1044, 316, 0.010),
                                                  (1052, 316, 1107, 312, 0.012),
                                                  (968, 320, 784, 320, 0.004)):
        arm.call("soundReset")
        render(0, seed, length)
        first = arm.read(arm.address("pcmReadPtr"))
        render(first, queued, request)
        taken = arm.read(arm.address("pcmReadPtr")) - first
        change = abs(taken / request - first / length)
        assert change <= limit, (queued, first, taken, change)
    # With room to spare, a brief surge must not increase the step by
    # more than 1% of the request before the lag bound is reached.
    arm.call("soundReset")
    render(0, 988, 320)
    first = arm.read(arm.address("pcmReadPtr"))
    render(first, 1070, 320)
    taken = arm.read(arm.address("pcmReadPtr")) - first
    assert 0 < taken - first <= 3, (first, taken)
    # Below the catch-up knee, alternating callback lengths must not turn
    # a small periodic supply error into more than half a point of ripple.
    arm.call("soundReset")
    writer, reader = 608, 0
    ratios = []
    for supply, length in (((222, 320), (220, 316)) * 6 +
                           ((230, 320), (228, 316)) * 6) * 16:
        writer += supply
        render(reader, writer - reader, length)
        end = arm.read(arm.address("pcmReadPtr"))
        ratios.append((end - reader) / length)
        reader = end
    steady = ratios[len(ratios) // 2:]
    assert max(steady) - min(steady) <= 0.005, (min(steady), max(steady))
    assert abs(sum(steady) / len(steady) - 450 / 636) < 0.002
    assert 480 <= writer - reader <= 768
    # A single full-speed refill followed by a short arrival should not
    # drop the rate by over 1/8 with more than three requests in reserve.
    arm.call("soundReset")
    render(0, 1146, 316)
    assert reads == list(range(316))
    render(316, 1070, 320)
    taken = arm.read(arm.address("pcmReadPtr")) - 316
    assert 280 <= taken < 320, taken
    # Keep a brief excursion across the catch-up knee to one frame;
    # don't amplify small errors before the near-1:1 range.
    for seed, queued, limit in ((986, 1006, 1), (1062, 1070, 0)):
        arm.call("soundReset")
        render(0, seed, 320)
        reader = arm.read(arm.address("pcmReadPtr"))
        render(reader, queued, 320)
        taken = arm.read(arm.address("pcmReadPtr")) - reader
        assert 0 <= taken - reader <= limit, (seed, reader, taken)
    # Near 1:1, track a four-frame error without doubling the step
    # on an isolated twelve-frame surplus. Start both at 288/320.
    for queued in (1098, 1114):
        arm.call("soundReset")
        render(0, 1090, 320)
        reader = arm.read(arm.address("pcmReadPtr"))
        render(reader, queued, 320)
        taken = arm.read(arm.address("pcmReadPtr")) - reader
        assert reader == 288 and taken == 289, (queued, reader, taken)
    # Even after a short supply burst, 940 queued
    # frames are enough to keep stretching without a large pitch step.
    arm.call("soundReset")
    render(0, 1110, 320)
    reader = arm.read(arm.address("pcmReadPtr"))
    render(reader, 940, 316)
    taken = arm.read(arm.address("pcmReadPtr")) - reader
    assert 0 < reader / 320 - taken / 316 <= 0.04, taken
    # Two consecutive short refills must not push a healthy queue over
    # the stall threshold just as the request length changes.
    arm.call("soundReset")
    render(0, 1110, 320)
    reader = arm.read(arm.address("pcmReadPtr"))
    render(reader, 1017, 316)
    end = arm.read(arm.address("pcmReadPtr"))
    render(end, 1017 - (end - reader) + 212, 320)
    assert arm.read(arm.address("pcmReadPtr")) - end >= 256
    # A brief dip with ample reserve must not discard the previous rate.
    # A deeper drop still has to re-prime immediately.
    arm.call("soundReset")
    render(0, 1092, 320)
    render(0, 940, 316)
    assert 0.8 * 316 <= arm.read(arm.address("pcmReadPtr")) <= 289
    arm.call("soundReset")
    render(0, 1092, 320)
    render(0, 850, 316)
    assert arm.read(arm.address("pcmReadPtr")) == 202
    # A refill just below recovery must not leave a quarter-request
    # pitch step for the next callback when 1:1 playback resumes.
    arm.call("soundReset")
    render(0, 939, 316)
    render(0, 1046, 320)
    render(0, 1092, 320)
    assert arm.read(arm.address("pcmReadPtr")) >= 240
    render(0, 1180, 316)
    assert reads == list(range(316))
    # A low reserve and a full-speed refill must respond immediately.
    render(0, 514, 320)
    assert arm.read(arm.address("pcmReadPtr")) == 160
    render(0, 1058, 320)
    render(0, 1154, 320)
    assert reads == list(range(320))
    # A previous ROM's rate must not affect the first adaptive refill.
    render(0, 810, 320)
    arm.call("soundReset")
    render(0, 930, 320)
    assert arm.read(arm.address("pcmReadPtr")) == 212
    arm.set("neededExtra", 0x1234)
    arm.write(base + arm.address("missingSamplesCnt"), 0x5678)
    arm.call("soundReset")
    assert arm.read(arm.address("neededExtra")) == 0
    assert arm.read(base + arm.address("missingSamplesCnt")) == 0
    assert arm.read(arm.address("pcmRequested")) == 0
    assert arm.read(arm.address("pcmTrend")) == 0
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
