# Shared background renderer in v0.7.7-custom.r14

The r13 release does **not** contain this change. No ROM checks,
game-specific palette values, guest CPU timing changes or new DMA transfers
are involved.

## Release verification (2026-12-20)

- **Hardware report:** the user confirmed graphics, speed and sound in
  Final Lap 2000 and Final Lap Special with BGSync-Test at `d31d2f4`.
  The four subsequent performance experiments were not adopted.
- **Versioned r14 files:** the DS and DSi/DSpico rebuilds matched their
  respective test images apart from the About version/date, header digests
  and padding after compressed graphics. Neither rebuild was separately
  tested on hardware.
- **DS-mode melonDS:** the release DS binary matched the test build's seven
  screen captures per game, including the grid and curves. The same 600
  guest frames took 1,543 and 2,235 host frames respectively. No capture
  overflow was recorded. These are workload counts, not hardware FPS.
- **Local validation:** 79 Python tests, the host C DSpico cache test,
  localization, both headers and banners, and both profiles' linked ARM
  checks passed. The latter include renderer ABI, BG lifetime, DMA stop
  and resume, palette replay, sprite motion, cheats, RTC and cartridge saves.
  For toolchain details, source revision and checksums, see BUILD_INFO.txt
  and SHA256SUMS.txt in the release.

The sections below record individual development builds, not additional
hardware tests. The last BG snapshot update supersedes earlier copy rules.

## Reproduction and diagnosis

Use a fresh boot, default single-player course and wait at the starting grid.
In Final Lap 2000 check the monochrome kerbs, grid and transverse line. In
Final Lap Special check the red/white kerbs, staggered white grid markings
and grass bands. Accelerate and watch the pattern travel towards the car.

- The monochrome game changes palette ports 0x20–0x3F during scanout. A
  single end-of-frame palette cannot represent those changes. The port hook
  preserves Sphinx's register masks. Each changed byte remembers its initial
  value; replay writes the BG transparent/opaque slots, not the OBJ palette.
- The color game exceeded the 384-entry frame budget. Each of three frames
  now holds up to 1,024 deltas. A validated per-index hint coalesces writes
  to the same entry on the same line. Overflow is still counted.
- Capturing every write alone did not fix either scene. In melonDS, consecutive
  VCOUNT matches keep the status bit high and do not raise another edge.
  Frames with adjacent updates arm HBlank IRQs ahead of the first change.
  Each HBlank applies writes due for the following row; sparse frames retain
  VCOUNT replay. HBlank **DMA** for scrolling and windows is unchanged.

## Local evidence (2026-12-17)

- DS mode, instrumented melonDS, separate disposable media: compared r13
  and candidate at published frame generations 2700/2750/2800 (2000) and
  1700/1750/1800 (Special). The above road features returned. Generation
  numbers are not proof of identical game state or pixel accuracy.
- Separate driving runs through 8,717 host frames: peak 175/814 captured
  events respectively, no counted capture overflow. This does not measure
  actual HBlank deadlines. One Piece cheat toggle changed HP 68 to 17
  and gameplay continued in the DS-mode runner.
- Locally built DS and DSi profiles: run the existing regression suite and
  `python tools/validate_road_raster_runtime.py <arm9.elf>` on each.
  Synthetic MMIO checks exercise port masks, preserved registers, dense
  capture, repeated refresh, delayed service and restore. They do not emulate
  interrupt timing.

## Pre-hardware optimization (2026-12-18)

In the linked DS image at 89690ce the compiler inlined the ITCM helper
into Thumb IRQ functions in ordinary memory. The hot IRQ entry points and
palette write path now run as ARM code in ITCM. The published monochrome
shade pool is mapped once per host refresh, including paused remaps. No
DMA channel, guest timing parameter or assembly register contract changed.

Instrumented melonDS in DS mode, host frames per 600 published guest
frames (lower is better). Accelerate from generation 2800 to 3400 in 2000
and 1800 to 2400 in Special after the same scripted menu inputs. Boot and
grid wait are excluded. Input sampling and car positions may still differ.

| Build / cumulative change | 2000 | Special |
| --- | ---: | ---: |
| r13 (missing road effects) | 1507 | 2938 |
| 89690ce (road fix) | 1691 | 3247 |
| IRQ placement | 1649 | 3230 |
| + ARM/ITCM capture path | 1628 | 2683 |
| + eight-shade table per refresh | 1619 | 2676 |

Two runs of the final candidate gave the same frame counts and road-area
hashes at seven checkpoints per game. Grid markings and kerbs remained
visible with no counted drops. On linked DS and DSi images, replay of identical
writes matched 89690ce in all 528 full BG/OBJ palette samples, including
a refresh with changed host colors. The linked road test also checks the
hot instruction addresses, the write bridge's r0/r1, IME, unrelated IE
and DISPSTAT bits, and absence of writes to DMA0–3 registers. These are
not measurements of physical HBlank deadlines, audio quality or FPS.

## Shared renderer follow-up (2026-12-18)

This path is selected by tile format and changed blocks, never a cartridge
identifier. It applies to both 2bpp modes and both 4bpp layouts.

After two decoder banks are synchronized, the next swap needs the blocks
modified by the **previous** decode. A 32-bit mask records those differences.
Each bit covers 1 KiB: two paired 512-byte ranges for 2bpp, one contiguous
range for 4bpp. Clean frames retain the mask. Reset, restore, format changes
and in-place decoding invalidate it. Display-only snapshots still copy a
full bank. The IRQ schedule is unchanged; small replay fields live in DTCM
so empty HBlanks can return before fetching the delta list.

| DS-mode host frames for 600 guest frames | 2000 | Special |
| --- | ---: | ---: |
| 08df636 | 1619 | 2676 |
| Shared BG block copies | 1593 | 2658 |
| Plus empty-row fast path and DTCM | 1575 | 2641 |

Two runs of the last build matched each other at all seven road checkpoints
per title, with no counted capture drops. 2000 still costs 4.5% more than
r13, which did not reproduce the road markings. Do not infer physical FPS.
Separate DS-mode controls: Rockman & Forte cave traversal and One Piece
combat with a cheat toggle (HP 68 to 17). These are scene checks only.

The linked BG lifetime test measures actual writes as well as the byte
counter, checks both BG halves against independent expected pixels, and
exercises IME 0 and 1. An additional local comparison with 08df636 across
64 synthetic steps per target matched displayed and working BG bytes, OBJ
bytes and control writes on both targets. No change to the guest CPU,
DMA allocation, HBlank trigger policy or save format.

## Shared palette replay follow-up (2026-12-18)

The full lists and raw base palettes stay in main RAM. Each of the three
capture slots has a small DTCM header pointing at its own storage. Each
event is one aligned 32-bit word; the IRQ keeps one future event in DTCM
instead of looking up its line, index and color separately. ITCM holds
the capture lookup tables. A new row never needs to read an earlier row
to detect duplicates. A full list still permits updates to an existing
key, but a rejected row cannot select a different interrupt schedule.

| DS-mode host frames for 600 guest frames | 2000 | Special |
| --- | ---: | ---: |
| cede94e | 1575 | 2641 |
| Fast headers and lookahead | 1560 | 2370 |
| Plus single-word events | 1555 | 2313 |
| Plus fast lookup tables and current-row coalescing | 1551 | 2238 |

For 2000 the difference from the visually incomplete r13 baseline is now
44 host frames (2.9%). A capture-only diagnostic needed 1521, but omitted
the restored road effects. Neither disabling replay nor changing DMA or
the IRQ schedule is part of the optimization. The 0x1400-byte DTCM data
budget is unchanged; both local builds used 0x1354 bytes.

On identical synthetic input in monochrome and color, two refreshes per
mode per target matched cede94e across 528 full 1 KiB palette samples and
264 control writes, with no DMA-register writes from raster processing.
The linked road test also exercises sparse frame replacement, repeated
refresh, capture capacity and the main-memory read budget of a two-event
HBlank. Compare displayed road features, not pixel equality across
different real-game runs; input sampling differs with execution cost.

## Shared BG snapshot follow-up (2026-12-18)

The full-copy rule for display-only snapshots above describes the earlier
candidate. Each 32 KiB destination now has a separate mask of the 1 KiB
blocks that may differ from the current decoder bank. The masks accumulate
across skipped swaps. A copy uses the mask from **before** the next decode;
after synchronization the destination only lacks the upcoming changes.
Initial state, reset, restore and format changes invalidate both histories.
The copy loop runs in ARM9 ITCM. Snapshot ownership, the post-copy VBlank
check, the 16-bit decoder offset and all DMA channels remain unchanged.

The linked BG test checks full and partial copies interrupted by VBlank,
untouched bytes, first and last blocks, and two successive in-place updates
for all four video formats. The partial-copy interruption probe uses packed
4bpp; the general sequence also covers IME disabled and enabled. These are
simulated interleavings, not proof of physical LCD timing.

Using the same 600-guest-frame protocol as above, the probe and final
DS-mode builds both took 1543 host frames in 2000 and 2235 in Special.
The prior ba15235 build took 1551 and 2238. The 2000 gap versus r13 is
36 frames (2.4%). Special is effectively flat: a second comparison with
menu inputs aligned by published generation gave 2248 vs 2246. Do not
interpret the small differences as measured hardware FPS improvements.
The probe and final build matched each other at the seven road checkpoints
per title. No palette capture overflow was observed.

In a separate comparison against ba15235, 192 synthetic updates per
profile matched the displayed, working and ready BG banks, OBJ data and
control writes. Recorded BG copies went from 3,691,520 to 2,570,240 bytes
per profile in that workload, not a 30% improvement in game speed.

## Limits of the early comparison

The runner reached generation 2750 in 6,208 vs 6,435 host frames (2000)
and generation 1750 in 4,920 vs 5,347 (Special), r13 vs candidate. These
include boot and menu inputs, not a hardware FPS benchmark. The hardware
report does not measure interrupt deadlines or cover every loader, ROM
switch or save-state transition. The monochrome
shade pool is sampled once per frame; independent mid-frame shade-pool,
OBJ raster and mixed-mode effects are outside this fix.
