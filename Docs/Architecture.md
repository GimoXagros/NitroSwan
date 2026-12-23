# How a WonderSwan frame reaches the DS screen

A WonderSwan guest frame ends on the emulated machine's clock. DS VBlank runs on the host display clock. Between host refreshes the emulator may finish zero, one or several guest frames. The display uses the latest completed frame while the guest may already have newer sprite data under construction.

## Modules

[Main.c](../source/Main.c) coordinates host interrupts and input. [Gfx.s](../source/Gfx.s) invokes Sphinx video conversion and programs DS video DMA. [ObjTileBuffer.c](../source/ObjTileBuffer.c) owns completed-frame slots and selects tile banks. [PaletteRaster.c](../source/PaletteRaster.c) captures and replays background palette writes; [Memory.s](../source/Memory.s) calls the capture hook after the guest write.

ARMV30MZ executes the guest CPU. WSCart handles cartridge devices including WSRTC, WSEEPROM implements EEPROM, and Shared provides DS host services. The parent repositories pin their dependencies through gitlinks, including nested ones.

## Publication and storage

| Boundary | What changes hands |
| --- | --- |
| Guest frame completion | `videoTileBufferFrameComplete` copies OAM into the capture slot, records the tile generation and bank offsets, and copies the OBJ palette when snapshots are enabled. Palette capture finishes independently. |
| Guest commit | `videoTileBufferFrameCommit` publishes ready indices for the descriptor and palette inside the same short interrupt critical section. Large copies happen before it. |
| Host VBlank | The host promotes the ready slot, retaining the active slot on a repeated refresh. It copies a changed OBJ tile generation to sprite VRAM, selects the BG bank and passes the completed OAM source to DMA. |
| Host scanline | VCOUNT handles sparse BG palette changes. For consecutive rows it arms HBlank replay for the following lines. A repeated refresh restarts replay; an empty event list needs no scanline IRQ. |

Each of three descriptor slots has its own OAM and conditional OBJ palette copy. Tile offsets point into separate banks. Publishing an offset does not extend the lifetime of the bytes there. When the alternate BG bank is on screen and the decoder bank still holds a ready frame, `prepareBgBank` saves the ready image in a display-only snapshot before reusing the decoder bank. It rechecks the ready slot after copying. If VBlank consumed that frame during the copy, the decoder can use the former display bank instead.

The [r14 renderer notes](FinalLapRaster.md) describe how the two destination masks accumulate changes in 1 KiB blocks. The [TODO](../NitroSwan_todo.txt) tracks hardware verification with multiple guest frames per refresh.

Color-capable hardware can be displaying mono or color 2bpp output. Direct RGB replay requires an eligible completed color 4bpp frame. Monochrome replay uses palette register writes and a shade pool sampled once per frame. Color 2bpp uses legacy palette conversion. EMUPALBUFF holds 1 KiB for host palette transfer; raster deltas use separate bounded storage.

## IRQs, reset and state restoration

During host VBlank, DMA0 is configured for HBlank scroll updates. DMA3 first transfers OAM and the host palette, then supplies HBlank window registers. VCOUNT can switch replay to the HBlank interrupt without changing DMA ownership. ROM replacement, reset and restore must quiesce publication and stop armed renderer DMA before reusing its source buffers. [WonderSwan.c](../source/WonderSwan.c) restores guest state and rebuilds derived host rendering data. Cartridge EEPROM/SRAM persistence follows the separate [file handling path](../source/FileHandling.c).

C calls can clobber r0–r3, r12 and condition flags. Assembly wrappers must preserve live values across these calls and keep the stack 8-byte aligned at C entry. The guest write path needs its data/address pair intact; Sphinx assembly uses r12 as a live context pointer. Keep shared symbols, structure offsets and section placement consistent with assembly consumers. The [development guide](DevelopmentGuide.md) describes object-level and linked checks. Debug Step Frame has a separately tracked stack-alignment limitation.
