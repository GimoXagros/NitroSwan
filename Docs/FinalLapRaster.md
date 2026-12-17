# Road raster candidate (after r13)

The public r13 release does **not** contain this change. No ROM checks,
game-specific palette values, guest CPU timing changes or new DMA transfers
are involved.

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

## Not yet established

The runner reached generation 2750 in 6,208 vs 6,435 host frames (2000)
and generation 1750 in 4,920 vs 5,347 (Special), r13 vs candidate. These
include boot and menu inputs, not a hardware FPS benchmark. Check cost,
audio, ROM switching and rendering on physical devices. The monochrome
shade pool is sampled once per frame; independent mid-frame shade-pool,
OBJ raster and mixed-mode effects are outside this fix.
