# NitroSwan 0.7.7-custom.r15 — validation, 2026-12-28

The published DS and DSi builds use `RASTER_COMPAT=1 RASTER_STREAM_SYNC=1`.
See [build commands](../README.md#build) and [history](../History.txt).
Runtime source: `ff9e7765d0536a6002fe615511c4892f77501a8a`, including Sphinx
`c3bdd863ff3f5457295eee53b5e97a7647682ac2`. The tag includes the release
documentation and CI version updates. Only FileHandling.c and Gui.c differed
among the 131 build inputs compared with the HUD46 hardware candidate.

## Cartridge handoff

The user reported good graphics, speed and sound with HUD46 on hardware,
but intermittent stalls on the loading screen after playing, not right after
launch. The stall itself did **not** reproduce in the DS melonDS probe.
It does not emulate the physical DSpico storage path.

The linked ARM test did reproduce two unsafe states in HUD46: at the first
ROM read, DMA0/3 still had their enable bits set (0x96600002/0x96600003);
after a simulated short read the old cartridge was still runnable. Pausing
the guest does not stop VBlank. The replacement can overwrite live ROM
bytes even when the loader returns an error.

Selection cancellation still leaves the game alone. Once a file is chosen,
r15 stops palette replay and scroll/window DMA, mutes the old chip and
retires the old cartridge before cache teardown and storage I/O. Normal
VBlank input and stream service continue. No file access takes place in
the renderer's critical section. A failed read no longer permits resume,
automatic cartridge saving or reset of that image. Select a game again.

## Local checks

- BlocksDS / Wonderful GCC 16.2.0: built DS and DSi, both baseline and
  raster-sync. All 60 validation command runs passed across the two sets,
  including 79 host tests per set, localization, header checks and linked
  ARM checks for renderer ABI, DMA, palettes, tiles, motion, scanline
  timing, PCM, cheats, RTC and NVRAM. These are not hardware tests.
- `python3 tools/validate_quiesce_dma_runtime.py <linked.elf>` exercises
  cancellation, a partial write followed by read failure, reset and VBlank
  with synthetic MMIO. Both renderer DMA enable bits were clear at read
  entry, IME was enabled and the old cartridge stayed inactive. It does
  not simulate a blocked DLDI driver or measure storage timing.
- DS raster-sync, melonDS probe, independent test copies: three runs of
  the sequence below, switching after 400 host frames, after 4,500
  additional frames, and with gameplay input (both races, then Digimon's
  ranking screen). All nine handoffs reached the target with new frame
  publication and PCM requests. HUD46 also passed the two timed runs.
- Final Lap Special: 1,294 countdown samples matched the reference
  (full picture through guest generation 1910, road/lights in the added
  green-light interval). All 154 sampled driving captures matched HUD46
  at the same published generation. For Final Lap 2000, 93 of 111
  captures matched the same generation and 18 matched an adjacent one
  using a wider HUD46 reference window. Not a cycle-identity claim.

### First-event follow-up

- Replayed the reported first events on the DS raster-sync binary in
  separate sessions with fresh media copies. Opened File → Load Game
  from Final Lap 2000 (Arcade, England → Final Lap Special), Final Lap
  Special (Formula, Championship, Course 1 → Digimon Tamers Battle
  Spirit) and Digimon (single-player, Battle 1 → One Piece).
- Both race results were RETIRE, including a 2000 run reaching lap 3/4.
  The first Digimon match finished on the judgement screen. These are
  end-of-event tests, not evidence of a win or an unlocked next stage.
  Each target had resumed frame publication and PCM requests at 400
  host frames and was still advancing 1,000 frames later.
- Repeated the original timed sequence with 18,000 extra host frames
  per source game; all three transitions completed on the DS probe.
  That test measures elapsed play time, not stage completion.
- Replaying the three original result-screen inputs on HUD46 also
  reached all three target titles. The distinguishing observation was
  cartridge/renderer state during the read, **not** a reproduced freeze.
  On HUD46 the old cartridge was still marked inserted and the renderer
  was not quiescent. On r15 the cartridge was inactive and the renderer
  was quiescent in all three sampled loads.

## Hardware follow-up

Back up saves. On 3DS + DSpico, run the DSi raster-sync binary and use
L+R → File → Load Game after playing each title for several minutes:
Final Lap 2000 → Final Lap Special → Digimon Battle Spirit → One Piece.
Check for the new title, responsive input, sound and correct saves. Compare
with a cold launch. Record the exact transition, time played and last screen
if it stalls. The final binaries have not been re-tested on physical
DS/DSi/3DS hardware. Whether these changes address every cause of the
reported stall remains unconfirmed.
