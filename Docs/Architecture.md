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
| Host scanline | VCOUNT applies bounded BG palette deltas from the active completed frame. A repeated refresh restarts replay; an empty event list needs no scanline IRQ. |

Each of three descriptor slots has its own OAM and conditional OBJ palette copy. Tile offsets point into separate banks. Publishing an offset does not extend the lifetime of the bytes there. The [TODO](../NitroSwan_todo.txt) tracks reuse of an active BG bank after several guest completions before the next host refresh. Its impact on specific game scenes still needs verification.

Color-capable hardware can be displaying mono or color 2bpp output. Direct RGB replay requires an eligible completed color 4bpp frame. Other modes use legacy palette conversion. EMUPALBUFF holds 1 KiB for host palette transfer; raster deltas use separate bounded storage.

## IRQs, reset and state restoration

During host VBlank, DMA0 is configured for HBlank scroll updates. DMA3 first transfers OAM and the host palette, then supplies HBlank window registers. Raster replay uses VCOUNT. ROM replacement, reset and restore must quiesce publication and stop armed renderer DMA before reusing its source buffers. [WonderSwan.c](../source/WonderSwan.c) restores guest state and rebuilds derived host rendering data. Cartridge EEPROM/SRAM persistence follows the separate [file handling path](../source/FileHandling.c).

C calls can clobber r0–r3, r12 and condition flags. Assembly wrappers must preserve live values across these calls and keep the stack 8-byte aligned at C entry. The guest write path needs its data/address pair intact; Sphinx assembly uses r12 as a live context pointer. Keep shared symbols, structure offsets and section placement consistent with assembly consumers. The [development guide](DevelopmentGuide.md) describes object-level and linked checks. Debug Step Frame has a separately tracked stack-alignment limitation.
