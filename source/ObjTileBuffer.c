#include <nds.h>
#include <string.h>

#include "Cart.h"
#include "Gfx.h"
#include "ObjTileBuffer.h"
#include "PaletteRaster.h"
#ifdef WSC_VIDEO_TRACE
#include "RendererTrace.h"
#endif

#define OBJ_TILE_COUNT 512
#define OBJ_TILE_BYTES 32
#define OBJ_BANK_BYTES (OBJ_TILE_COUNT * OBJ_TILE_BYTES)
#define BG_BANK_BYTES 0x8000
#define BG_BASE_OFFSET 0x8000
#define BG_ALT_OFFSET 0x8000
// VRAM A: decoder banks at 0x06008000 and 0x06010000; the final 32 KiB
// (tile base 6) is display-only. Sphinx reads the decoder offset with LDRH.
#define BG_SNAPSHOT_OFFSET 0x10000
#define COLOR_TILE_MARKERS 1024
#define MONO_TILE_MARKERS 256
// Each bit covers 32 packed/planar 4bpp tiles, or eight 2bpp markers
// expanded into matching 512-byte blocks in the two BG halves.
#define BG_BLOCK_BYTES (BG_BANK_BYTES / 32)
#define OBJ_PALETTE_BYTES 0x200
#define OAM_SNAPSHOT_BYTES 0x400

typedef struct {
	u32 frameGeneration;
	u32 tileGeneration;
	u32 bgTileOffset;
	u16 objTileOffset;
	u16 dirtyObjTiles;
	u16 seedBytes;
	u8 objSnapshotEnabled;
} CompletedFrameDescriptor;

typedef struct {
	CompletedFrameDescriptor descriptor;
	u8 oam[OAM_SNAPSHOT_BYTES];
	// Retain raw guest colors in the existing 512-byte slot. Only guest entries
	// 128..255 are OBJ colors; mapping at publication also handles paused gamma.
	u16 objPalette[OBJ_PALETTE_BYTES / sizeof(u16)];
} CompletedFrameSlot;

volatile u16 wsvObjTileOffset;
volatile u16 wsvObjReadyTileOffset;
volatile u16 wsvBgTileOffset;
volatile u32 wsvBgReadyTileOffset;
u8 wsvObjTileSnapshots[OBJ_BANK_BYTES * 2] __attribute__((aligned(4)));
volatile u16 objTilesConvertedWSFrame;
volatile u16 objTilesConvertedMaximum;
volatile u32 objSeedBytesFrame;
volatile u32 objPublishBytesHostFrame;
volatile u64 objTotalBytes;
volatile u32 objSeedBytesMaximum;
volatile u32 objBufferSwapCount;
volatile u32 objPublicationCount;
volatile u32 skippedCleanGenerationCount;
volatile u16 bgDirtyMarkersFrame;
volatile u16 bgDirtyMarkersMaximum;
volatile u32 bgBytesCopiedFrame;
volatile u32 bgBytesCopiedMaximum;
volatile u32 bgBufferSwapCount;

static bool modeInitialized;
static u8 previousFormat;
static u32 bgBankDifferences;
static u32 bgSnapshotDifferences;
static volatile bool objSnapshotEnabled;
static volatile bool rendererQuiesced = true;
static u32 objBuildGeneration;
static u32 completedFrameGeneration;
static u32 publishedFrameGeneration;
static u32 publishedTileGeneration;
static const void *publishedOamSource;
static CompletedFrameSlot completedSlots[3] __attribute__((aligned(4)));
static volatile int captureFrameSlot;
static volatile int pendingFrameSlot = -1;
static volatile int readyFrameSlot;
static volatile int activeFrameSlot;

// Sphinx skips clean rows and uses the low 11 destination bits as row counters.
static u16 tileMaps[2][4 * 32 * 32] __attribute__((aligned(2048)));
static unsigned int mapBank;
static const u16 *volatile readyMaps;
static volatile u32 readyMapBlocks;
static u32 objBlocks;
// RAM banks alternate on decode, not on VBlank. Clean frames keep this mask.
static u32 objBankDifferences;
static volatile u32 readyObjBlocks;

static void addObjTransferBytes(u32 bytes) {
	const int oldIme = enterCriticalSection();
	objTotalBytes += bytes;
	leaveCriticalSection(oldIme);
}

static int nextCompletedSlot(int active, int ready) {
	for (int slot = 0; slot < 3; slot++) {
		if (slot != active && slot != ready) {
			return slot;
		}
	}
	return 0;
}

static u32 nextGeneration(u32 generation) {
	generation++;
	return generation != 0 ? generation : 1;
}

static unsigned int captureDirtyMarkers(const u8 *dirty,
	unsigned int markerCount, unsigned int cleanMask, u32 *bgChanges) {
	unsigned int count = 0;
	const u32 cleanWord = cleanMask * 0x01010101U;
	// Cart.s aligns DIRTYTILES to 16 bytes; both scan offsets and the stride
	// preserve word alignment. Keep the byte array alias-safe on ARM9.
	dirty = __builtin_assume_aligned(dirty, sizeof(u32));
	for (unsigned int group = 0; group < markerCount / 4; group++) {
		u32 markers;
		__builtin_memcpy(&markers, &dirty[group * 4], sizeof(markers));
		if (markers == cleanWord) {
			continue;
		}
		if (bgChanges) {
			unsigned int block = markerCount == COLOR_TILE_MARKERS ? group / 8 : group / 2;
			*bgChanges |= 1u << block;
		}
		for (unsigned int part = 0; part < 4; part++) {
			if (((markers >> (part * 8)) & cleanMask) == 0) {
				count++;
			}
		}
	}
	return count;
}

static ITCM_CODE __attribute__((target("arm"))) void seedBgBank(unsigned int sourceOffset,
		unsigned int destinationOffset, u32 blocks) {
	const u8 *source = (const u8 *)BG_GFX + BG_BASE_OFFSET + sourceOffset;
	u8 *destination = (u8 *)BG_GFX + BG_BASE_OFFSET + destinationOffset;

	// Keep the displayed character base immutable until VBlank. This is decoded
	// tile storage, not a framebuffer, and uses otherwise unused main BG VRAM.
	if (blocks == UINT32_MAX) {
		memcpy(destination, source, BG_BANK_BYTES);
		bgBytesCopiedFrame += BG_BANK_BYTES;
		return;
	}
	// The inactive bank lacks the previous decode, not the upcoming one.
	while (blocks) {
		const unsigned int block = __builtin_ctz(blocks);
		if ((previousFormat & 0xC0) == 0xC0) {
			const unsigned int offset = block * BG_BLOCK_BYTES;
			memcpy(destination + offset, source + offset, BG_BLOCK_BYTES);
		}
		else {
			unsigned int offset = block * (BG_BLOCK_BYTES / 2);
			memcpy(destination + offset, source + offset, BG_BLOCK_BYTES / 2);
			offset += BG_BANK_BYTES / 2;
			memcpy(destination + offset, source + offset, BG_BLOCK_BYTES / 2);
		}
		bgBytesCopiedFrame += BG_BLOCK_BYTES;
		blocks &= blocks - 1;
	}
}

static bool bgDisplayed(unsigned int offset) {
	// Both layers select the same character base in videoTileBufferVBlank.
	return (REG_BG0CNT & BG_TILE_BASE(15)) == BG_TILE_BASE((BG_BASE_OFFSET + offset) >> 14);
}

static void prepareBgBank(u32 changes) {
	const unsigned int source = wsvBgTileOffset;
	const unsigned int next = source ^ BG_ALT_OFFSET;
	// Each destination may be several guest frames behind. Accumulate the
	// upcoming decode for both, but only copy changes already in the source.
	const u32 previous = bgBankDifferences;
	const u32 snapshot = bgSnapshotDifferences;
	bgBankDifferences |= changes;
	bgSnapshotDifferences |= changes;
	// Only the main thread can publish a new ready slot. An IRQ can consume
	// it, so sample the slot before reading which bank is on screen.
	const int ready = readyFrameSlot;
	if (bgDisplayed(next)) {
		if (ready < 0 || wsvBgReadyTileOffset != source) {
			// No completed frame owns the off-screen bank (e.g. after reset).
			return;
		}
		// Preserve the completed image, then decode in place. Neither the
		// displayed bank nor the ready slot refers to the snapshot during copy.
		seedBgBank(source, BG_SNAPSHOT_OFFSET, snapshot);
		bgSnapshotDifferences = changes;
		const int oldIme = enterCriticalSection();
		if (readyFrameSlot == ready) {
			completedSlots[ready].descriptor.bgTileOffset = BG_SNAPSHOT_OFFSET;
			wsvBgReadyTileOffset = BG_SNAPSHOT_OFFSET;
			leaveCriticalSection(oldIme);
			return;
		}
		leaveCriticalSection(oldIme);
		// VBlank consumed source during the copy. The old display bank is
		// now free, and the snapshot must not replace the new active frame.
	}
	seedBgBank(source, next, previous);
	bgBankDifferences = changes;
	wsvBgTileOffset = next;
	bgBufferSwapCount++;
}

static u32 copyObjBlocks(u8 *destination, const u8 *source, u32 blocks) {
	u32 bytes = 0;
	while (blocks) {
		unsigned offset = __builtin_ctz(blocks) * BG_BLOCK_BYTES;
		memcpy(destination + offset, source + offset, BG_BLOCK_BYTES);
		bytes += BG_BLOCK_BYTES;
		blocks &= blocks - 1;
	}
	return bytes;
}

void objTileBufferQuiesce(void) {
	const int oldIme = enterCriticalSection();
	rendererQuiesced = true;
	// Gating future VBlanks does not stop the repeat HBlank transfers already
	// armed by vblIrqHandler. Stop scroll/window DMA before resetting buffers;
	// otherwise their incrementing sources outlive the last published frame.
	// The SDK helper performs the ARM9 stop sequence from ITCM. Only channels
	// owned by this renderer are touched, with no file I/O in the critical span.
	dmaStopSafe(0);
	dmaStopSafe(3);
	objSnapshotEnabled = false;
	readyFrameSlot = -1;
	pendingFrameSlot = -1;
	activeFrameSlot = -1;
	publishedFrameGeneration = 0;
	publishedOamSource = NULL;
	readyMaps = NULL;
	readyMapBlocks = 0;
	objBlocks = 0;
	readyObjBlocks = 0;
	leaveCriticalSection(oldIme);
}

void objTileBufferReset(void) {
	objTileBufferQuiesce();
#ifdef WSC_VIDEO_TRACE
	rendererTraceReset();
#endif
	wsvObjTileOffset = 0;
	wsvObjReadyTileOffset = 0;
	// State restore can decode immediately, without a line-zero BeginFrame.
	wsvBgTileOffset = bgDisplayed(0) ? BG_ALT_OFFSET : 0;
	wsvBgReadyTileOffset = wsvBgTileOffset;
	memset(wsvObjTileSnapshots, 0, sizeof(wsvObjTileSnapshots));
	memset(completedSlots, 0, sizeof(completedSlots));
	objTilesConvertedWSFrame = 0;
	objTilesConvertedMaximum = 0;
	objSeedBytesFrame = 0;
	objPublishBytesHostFrame = 0;
	objTotalBytes = 0;
	objSeedBytesMaximum = 0;
	objBufferSwapCount = 0;
	objPublicationCount = 0;
	skippedCleanGenerationCount = 0;
	bgDirtyMarkersFrame = 0;
	bgDirtyMarkersMaximum = 0;
	bgBytesCopiedFrame = 0;
	bgBytesCopiedMaximum = 0;
	bgBufferSwapCount = 0;
	modeInitialized = false;
	bgBankDifferences = UINT32_MAX;
	bgSnapshotDifferences = UINT32_MAX;
	previousFormat = 0;
	objBuildGeneration = 1;
	completedFrameGeneration = 1;
	publishedTileGeneration = 0;
	captureFrameSlot = 0;
}

static void beginObjGeneration(void);

void objTileBufferBeginFrame(unsigned int videoMode) {
	// The previous sprite latch is visible now. Preserve its OAM before the
	// end-of-visible-frame latch replaces the table for the following frame.
	gfxPrepareSprites();
	objTilesConvertedWSFrame = 0;
	objSeedBytesFrame = 0;
	bgDirtyMarkersFrame = 0;
	bgBytesCopiedFrame = 0;

	const u8 format = videoMode & 0xE0;
	if (!modeInitialized || format != previousFormat) {
		objBankDifferences = 0xFFFF;
		bgBankDifferences = UINT32_MAX;
		bgSnapshotDifferences = UINT32_MAX;
		if (modeInitialized) {
			if ((format & 0xC0) == 0xC0) {
				memset(DIRTYTILES + 0x200, 0, 0x400);
			}
			else {
				memset(DIRTYTILES + 0x100, 0, 0x100);
			}
		}
		previousFormat = format;
		modeInitialized = true;
	}

	const bool color4bpp = (format & 0xC0) == 0xC0;
	const unsigned int cleanMask = color4bpp
		? ((videoMode & 0x20) != 0 ? 0x10 : 0x20)
		: 0x44;
	const u8 *dirty = DIRTYTILES + (color4bpp ? 0x200 : 0x100);
	const unsigned int markerCount = color4bpp
		? COLOR_TILE_MARKERS : MONO_TILE_MARKERS;
	u32 changes = 0;
	const unsigned int bgDirty = captureDirtyMarkers(dirty, markerCount, cleanMask, &changes);
	bgDirtyMarkersFrame = bgDirty;
	if (bgDirty > bgDirtyMarkersMaximum) {
		bgDirtyMarkersMaximum = bgDirty;
	}
	if (bgDirty != 0) {
		prepareBgBank(changes);
		if (bgBytesCopiedFrame > bgBytesCopiedMaximum) {
			bgBytesCopiedMaximum = bgBytesCopiedFrame;
		}
	}

	if (!color4bpp) {
		objBlocks = changes;
		objSnapshotEnabled = false;
		wsvObjTileOffset = 0;
		return;
	}
	objSnapshotEnabled = true;
	objBlocks = changes & 0xFFFF;

	// The first half of the 4bpp BG scan covers exactly the OBJ markers.
	unsigned int converted = 0;
	if (changes & 0xFFFF) {
		converted = (changes >> 16) ? captureDirtyMarkers(dirty, OBJ_TILE_COUNT, cleanMask, NULL) : bgDirty;
	}
	objTilesConvertedWSFrame = converted;
	if (converted > objTilesConvertedMaximum) {
		objTilesConvertedMaximum = converted;
	}
	if (converted != 0) {
		beginObjGeneration();
	}
}

static void beginObjGeneration(void) {
	const unsigned int sourceOffset = wsvObjTileOffset;
	const unsigned int destinationOffset = sourceOffset ^ 0x200;
	const u8 *source = wsvObjTileSnapshots + sourceOffset * OBJ_TILE_BYTES;
	u8 *destination = wsvObjTileSnapshots + destinationOffset * OBJ_TILE_BYTES;
	// Seed only what the previous decode changed. Clean frames do not copy.
	if (objBankDifferences == 0xFFFF) {
		memcpy(destination, source, OBJ_BANK_BYTES);
		objSeedBytesFrame = OBJ_BANK_BYTES;
	} else {
		objSeedBytesFrame = copyObjBlocks(destination, source, objBankDifferences);
	}
	objBankDifferences = objBlocks & 0xFFFF; // Restore also marks the upper BG half.
	addObjTransferBytes(objSeedBytesFrame);
	if (objSeedBytesFrame > objSeedBytesMaximum) {
		objSeedBytesMaximum = objSeedBytesFrame;
	}

	wsvObjTileOffset = destinationOffset;
	objBuildGeneration = nextGeneration(objBuildGeneration);
	objBufferSwapCount++;
}

// Packed graphics uploads may continue past line zero. Only patch the private
// build bank, and never reinterpret a tile already used earlier this frame.
void objTileBufferRefreshPending(unsigned int line) {
	if (previousFormat != 0xE0 || (sphinx0.videoMode & 0xE0) != 0xE0
			|| !objSnapshotEnabled || !sphinx0.latchedSprCnt) {
		return;
	}
	const unsigned int count = sphinx0.latchedSprCnt > 128 ? 128 : sphinx0.latchedSprCnt;
	u32 seen[OBJ_TILE_COUNT / 32] = {0};
	for (unsigned int i = 0; i < count; i++) {
		const u8 *sprite = &sphinx0.spriteRAM[i * 4];
		const unsigned int y = sprite[2];
		if (y < line || y > 248) {
			const unsigned int tile = sprite[0] | ((sprite[1] & 1) << 8);
			seen[tile / 32] |= 1u << (tile % 32);
		}
	}
	unsigned int bank = wsvObjTileOffset;
	bool needsBank = objTilesConvertedWSFrame == 0;
	unsigned int lateTiles = 0;
	for (unsigned int i = 0; i < count; i++) {
		const u8 *sprite = &sphinx0.spriteRAM[i * 4];
		const unsigned int tile = sprite[0] | ((sprite[1] & 1) << 8);
		const u32 bit = 1u << (tile % 32);
		if (sprite[2] >= 144 || (seen[tile / 32] & bit) || (DIRTYTILES[0x200 + tile] & 0x10)) {
			continue;
		}
		seen[tile / 32] |= bit;
		// A clean line zero still shares its bank with the last ready frame.
		if (needsBank) {
			beginObjGeneration();
			bank = wsvObjTileOffset;
			needsBank = false;
		}
		lateTiles++;
		objBlocks |= 1u << (tile / 32);
		objBankDifferences |= 1u << (tile / 32);
		// Keep the dirty marker for the independent BG and next line-zero decode.
		const u8 *src = wsRAM + 0x4000 + tile * OBJ_TILE_BYTES;
		u8 *dst = wsvObjTileSnapshots + (bank + tile) * OBJ_TILE_BYTES;
		for (unsigned int j = 0; j < OBJ_TILE_BYTES; j += 4) {
			u32 word;
			memcpy(&word, src + j, sizeof(word));
			word = ((word & 0x0F0F0F0F) << 4) | ((word & 0xF0F0F0F0) >> 4);
			memcpy(dst + j, &word, sizeof(word));
		}
	}
	if (lateTiles && !objTilesConvertedWSFrame) {
		objTilesConvertedWSFrame = lateTiles;
		if (lateTiles > objTilesConvertedMaximum) objTilesConvertedMaximum = lateTiles;
	}
}

void objTileBufferCompleteStateRestore(unsigned int videoMode) {
	objBankDifferences = 0xFFFF;
	bgBankDifferences = UINT32_MAX;
	bgSnapshotDifferences = UINT32_MAX;
	previousFormat = videoMode & 0xE0;
	modeInitialized = true;
	objSnapshotEnabled = (previousFormat & 0xC0) == 0xC0;
	objBlocks = UINT32_MAX;
}

void *videoTileBufferFrameComplete(const void *completedOam) {
	CompletedFrameSlot *slot = &completedSlots[captureFrameSlot];
	memcpy(slot->oam, completedOam, OAM_SNAPSHOT_BYTES);
	completedFrameGeneration = nextGeneration(completedFrameGeneration);
	slot->descriptor = (CompletedFrameDescriptor){
		.frameGeneration = completedFrameGeneration,
		.tileGeneration = objBuildGeneration,
		.objTileOffset = wsvObjTileOffset,
		.bgTileOffset = wsvBgTileOffset,
		.dirtyObjTiles = objTilesConvertedWSFrame,
		.seedBytes = objSeedBytesFrame,
		.objSnapshotEnabled = objSnapshotEnabled,
	};
	if (objSnapshotEnabled) {
		memcpy(slot->objPalette, sphinx0.paletteRAM,
			OBJ_PALETTE_BYTES);
		if (objTilesConvertedWSFrame == 0) {
			skippedCleanGenerationCount++;
		}
	}
	addObjTransferBytes(OAM_SNAPSHOT_BYTES +
		(objSnapshotEnabled ? OBJ_PALETTE_BYTES : 0));

	pendingFrameSlot = captureFrameSlot;
	// Only copy if VBlank could still consume this bank during conversion.
	if (readyMaps) {
		memcpy(tileMaps[mapBank ^ 1], tileMaps[mapBank], sizeof(tileMaps[0]));
		mapBank ^= 1;
	}
	return tileMaps[mapBank];
}

void videoTileBufferFrameCommit(u32 changedMapBlocks) {
	if (pendingFrameSlot < 0) {
		return;
	}
	// OBJ/OAM/BG and palette ready indices become visible together. All large
	// copies completed before this short metadata-only critical section.
	const int oldIme = enterCriticalSection();
	readyFrameSlot = pendingFrameSlot;
	// The latest complete bank includes changes from any skipped generation.
	readyObjBlocks |= objBlocks;
	readyMapBlocks |= changedMapBlocks;
	readyMaps = readyMapBlocks ? tileMaps[mapBank] : NULL;
	CompletedFrameSlot *slot = &completedSlots[readyFrameSlot];
	wsvObjReadyTileOffset = slot->descriptor.objTileOffset;
	wsvBgReadyTileOffset = slot->descriptor.bgTileOffset;
	captureFrameSlot = nextCompletedSlot(activeFrameSlot, readyFrameSlot);
	pendingFrameSlot = -1;
	// A VBlank between this commit and the next capture must use matching scroll/window sources.
	gfxRotateBuffers();
	paletteRasterCommitFrame();
	rendererQuiesced = false;
#ifdef WSC_VIDEO_TRACE
	// Observe ready metadata before an IRQ can consume it (not after BeginFrame).
	rendererTraceWSFrame();
#endif
	leaveCriticalSection(oldIme);
}

bool videoTileBufferIsQuiesced(void) {
	return rendererQuiesced;
}

void videoTileBufferPublishMaps(void) {
	const u16 *source = readyMaps;
	u32 blocks = readyMapBlocks;
	while (blocks) {
		const unsigned offset = __builtin_ctz(blocks) * 128;
		memcpy((u16 *)BG_GFX + offset, source + offset, 256);
		blocks &= blocks - 1;
	}
	readyMapBlocks = 0;
	readyMaps = NULL;
}

// The completed 2bpp BG bank already contains both opaque and transparent OBJ
// pixels. Don't update live sprite tiles at guest line zero during DS scanout.
static void publishMonoTiles(unsigned int bgOffset, u32 blocks) {
	const u8 *source = (const u8 *)BG_GFX + BG_BASE_OFFSET + bgOffset;
	u8 *destination = (u8 *)SPRITE_GFX;
	if (blocks == UINT32_MAX) {
		memcpy(destination, source, BG_BANK_BYTES);
		objPublishBytesHostFrame = BG_BANK_BYTES;
	}
	else {
		while (blocks) {
			unsigned offset = __builtin_ctz(blocks) * (BG_BLOCK_BYTES / 2);
			memcpy(destination + offset, source + offset, BG_BLOCK_BYTES / 2);
			offset += BG_BANK_BYTES / 2;
			memcpy(destination + offset, source + offset, BG_BLOCK_BYTES / 2);
			objPublishBytesHostFrame += BG_BLOCK_BYTES;
			blocks &= blocks - 1;
		}
	}
	if (objPublishBytesHostFrame) addObjTransferBytes(objPublishBytesHostFrame);
}

const void *videoTileBufferVBlank(void) {
	objPublishBytesHostFrame = 0;
	if (readyFrameSlot >= 0) {
		activeFrameSlot = readyFrameSlot;
		readyFrameSlot = -1;
	}
	const CompletedFrameSlot *slot = activeFrameSlot >= 0
		? &completedSlots[activeFrameSlot] : NULL;
	const CompletedFrameDescriptor completed = slot != NULL
		? slot->descriptor : (CompletedFrameDescriptor){0};
	if (completed.frameGeneration != 0 &&
		completed.frameGeneration != publishedFrameGeneration) {
		u32 blocks = readyObjBlocks;
		readyObjBlocks = 0;
		if (completed.objSnapshotEnabled) {
			if (completed.tileGeneration != publishedTileGeneration) {
				const u8 *source = wsvObjTileSnapshots
					+ completed.objTileOffset * OBJ_TILE_BYTES;
				blocks &= 0xFFFF;
				if (!publishedTileGeneration || blocks == 0xFFFF) {
					memcpy((void *)SPRITE_GFX, source, OBJ_BANK_BYTES);
					objPublishBytesHostFrame = OBJ_BANK_BYTES;
				} else {
					objPublishBytesHostFrame = copyObjBlocks((u8 *)SPRITE_GFX, source, blocks);
				}
				addObjTransferBytes(objPublishBytesHostFrame);
				publishedTileGeneration = completed.tileGeneration;
			}
		}
		else {
			publishMonoTiles(completed.bgTileOffset, blocks);
		}
		publishedOamSource = slot->oam;
		publishedFrameGeneration = completed.frameGeneration;
		objPublicationCount++;
	}

	const unsigned int bgOffset = completed.frameGeneration != 0
		? completed.bgTileOffset : wsvBgReadyTileOffset;
	const unsigned int tileBase = 2 + (bgOffset >> 14);
	const u16 tileMask = BG_TILE_BASE(15);
	REG_BG0CNT = (GFX_BG0CNT & ~tileMask) | BG_TILE_BASE(tileBase);
	REG_BG1CNT = (GFX_BG1CNT & ~tileMask) | BG_TILE_BASE(tileBase);
	return publishedOamSource;
}

void videoTileBufferPublishPalette(void) {
	// Called in VBlank AFTER the legacy palette DMA. Never write back into
	// EMUPALBUFF: the interrupted WS frame may be converting its palette there.
	if (activeFrameSlot >= 0) {
		const CompletedFrameSlot *slot = &completedSlots[activeFrameSlot];
		if (slot->descriptor.objSnapshotEnabled) {
			// WSC OBJ palette field is three bits (8 x 16 colors). Preserve the
			// unused upper DS OBJ palette half, just as paletteTxAll does in 4bpp.
			for (unsigned int index = 0; index < 128; index++) {
				SPRITE_PALETTE[index] = MAPPED_RGB[slot->objPalette[128 + index] & 0x0FFF];
			}
		}
	}
}

#ifdef WSC_VIDEO_TRACE
void objTileBufferGetTraceState(ObjTileTraceState *state) {
	u32 observedOamFrame = 0xFFFFFFFF;
	for (unsigned int i = 0; i < 3; i++) {
		if (rendererTraceOamSource == completedSlots[i].oam) {
			observedOamFrame = completedSlots[i].descriptor.frameGeneration;
		}
	}
	const CompletedFrameDescriptor *ready = readyFrameSlot >= 0
		? &completedSlots[readyFrameSlot].descriptor : NULL;
	const CompletedFrameDescriptor *active = activeFrameSlot >= 0
		? &completedSlots[activeFrameSlot].descriptor : NULL;
	*state = (ObjTileTraceState){
		.completedFrameGeneration = completedFrameGeneration,
		.observedOamFrame = observedOamFrame,
		.objBuildGeneration = objBuildGeneration,
		.readyFrameGeneration = ready ? ready->frameGeneration : 0,
		.readyTileGeneration = ready ? ready->tileGeneration : 0,
		.readyDirtyObjTiles = ready ? ready->dirtyObjTiles : 0,
		.readySeedBytes = ready ? ready->seedBytes : 0,
		.publishedFrameGeneration = publishedFrameGeneration,
		.publishedTileGeneration = publishedTileGeneration,
		.publishedDirtyObjTiles = active ? active->dirtyObjTiles : 0,
		.publishedSeedBytes = active ? active->seedBytes : 0,
		.objBuildOffset = wsvObjTileOffset,
		.objReadyOffset = ready ? ready->objTileOffset : 0,
		.objPublishedOffset = active ? active->objTileOffset : 0,
		.bgBuildOffset = wsvBgTileOffset,
		.bgReadyOffset = ready ? ready->bgTileOffset : 0,
		.bgPublishedOffset = active ? active->bgTileOffset : 0,
		.readySlot = readyFrameSlot,
		.activeSlot = activeFrameSlot,
	};
}
#endif
