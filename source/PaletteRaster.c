#include <nds.h>

#include "PaletteRaster.h"
#include "Cart.h"
#include "Gfx.h"
#include "ObjTileBuffer.h"

#define WS_VISIBLE_LINES 144
#define DS_GAME_TOP ((SCREEN_HEIGHT - WS_VISIBLE_LINES) / 2)
// WSC palette entries 0-127 feed the DS background palette. Entries 128-255
// are converted into OBJ_PALETTE by paletteTxAll and must not be replayed into
// the upper half of BG_PALETTE.
#define WS_BG_COLORS 128
// Dense road gradients exceeded 800 distinct changes in one visible frame.
#define MAX_BG_PALETTE_DELTAS 1024
#define PALETTE_FRAME_COUNT 3
#define RASTER_HOT ITCM_CODE __attribute__((target("arm")))

// One aligned RAM access per change. Keep the raw guest color for paused
// remaps. Bits 0..7: line, 8..15: index, 16..27: RGB12 or mono byte.
typedef u32 PaletteDelta;

static inline unsigned int deltaLine(PaletteDelta event) {
	return event & 0xFF;
}

typedef struct {
	u16 base[WS_BG_COLORS];
	PaletteDelta delta[MAX_BG_PALETTE_DELTAS];
} PaletteStorage;

typedef struct {
	u16 *base;
	PaletteDelta *delta;
	u16 count;
	u16 dropped;
	bool replayable;
	bool mono;
	u8 monoPool[4];
	u32 monoTouched;
	bool adjacent;
	u8 lastLine;
	u16 rowBegin;
} PaletteDeltaFrame;

// Keep the three lists in main RAM; only their headers are hot on every IRQ.
static PaletteStorage paletteStorage[PALETTE_FRAME_COUNT];
static DTCM_DATA PaletteDeltaFrame frames[PALETTE_FRAME_COUNT];
static DTCM_DATA volatile int captureFrame;
static volatile int pendingFrame = -1;
static volatile int readyFrame = -1;
static DTCM_DATA volatile int activeFrame = -1;
static DTCM_DATA volatile u16 replayCursor;
static DTCM_DATA bool rasterEnabled;
static DTCM_DATA PaletteDelta nextEvent;
// Display-only scratch. The three capture lists retain raw colors for remaps.
// High byte: line. Next byte: BG byte offset. Low half: mapped color.
static u32 denseEvents[MAX_BG_PALETTE_DELTAS + 1] __attribute__((aligned(32)));
// Gfx.s clears this when paletteInit finishes rebuilding MAPPED_RGB.
DTCM_DATA volatile u8 densePaletteValid;
DTCM_DATA bool wsvVideoWriteCallbackEnabled;
volatile u16 paletteRasterEventsFrame;
volatile u16 paletteRasterEventsMaximum;
volatile u16 paletteRasterDroppedFrame;
volatile u16 paletteRasterDroppedMaximum;
volatile u16 paletteRasterVCountIrqsFrame;
volatile u16 paletteRasterVCountIrqsMaximum;
static ITCM_DATA u16 previousPalette[WS_BG_COLORS];
static ITCM_DATA u16 previousBackdrop;
static ITCM_DATA u16 lastDelta[WS_BG_COLORS];
static DTCM_DATA u16 activeMonoShades[8];
#ifdef WSC_VIDEO_TRACE
static u16 traceLastVCountIrqs;
#endif

static void snapshotBase(PaletteDeltaFrame *frame);
static void resetCaptureFrame(PaletteDeltaFrame *frame);

static inline u16 mapColor(u16 rawColor) {
	return MAPPED_RGB[rawColor & 0x0FFF];
}

static bool directColorPalette(void) {
	// Color-capable hardware can still run mono or color 2bpp software.
	// Those modes use paletteTxAll's grayscale/opaque-entry expansion.
	return (sphinx0.videoMode & 0xC0) == 0xC0;
}

static bool canCapturePalette(PaletteDeltaFrame *frame) {
	if (!directColorPalette()) {
		frame->replayable = false;
	}
	// Once invalidated, a mixed capture falls back until the next BeginFrame.
	return frame->replayable;
}

static inline u16 backdropRawColor(const u16 *palette) {
	if ((sphinx0.lcdControl & 1) == 0) {
		return sphinx0.defaultBgCol & 0x0FFF;
	}
	return palette[sphinx0.bgColor] & 0x0FFF;
}

static void stopReplayIrq(void) {
	irqDisable(IRQ_VCOUNT | IRQ_HBLANK);
	REG_DISPSTAT &= ~(DISP_YTRIGGER_IRQ | DISP_HBLANK_IRQ);
}

static void quiesceRaster(void) {
	const int oldIme = enterCriticalSection();
	wsvVideoWriteCallbackEnabled = false;
	rasterEnabled = false;
	readyFrame = -1;
	pendingFrame = -1;
	activeFrame = -1;
	densePaletteValid = 0;
	replayCursor = 0;
	leaveCriticalSection(oldIme);
	stopReplayIrq();
}

static void resumeRaster(const WsHeader *header, bool resetMetrics) {
	const bool colorHardware = header != NULL && gSOC != SOC_ASWAN;
	readyFrame = -1;
	pendingFrame = -1;
	activeFrame = -1;
	captureFrame = 0;
	replayCursor = 0;
	if (resetMetrics) {
		paletteRasterEventsFrame = 0;
		paletteRasterEventsMaximum = 0;
		paletteRasterDroppedFrame = 0;
		paletteRasterDroppedMaximum = 0;
		paletteRasterVCountIrqsFrame = 0;
		paletteRasterVCountIrqsMaximum = 0;
	}
	if (header != NULL) {
		resetCaptureFrame(&frames[0]);
		if (frames[0].replayable && !frames[0].mono) snapshotBase(&frames[0]);
	}
	const int oldIme = enterCriticalSection();
	rasterEnabled = header != NULL;
	wsvVideoWriteCallbackEnabled = colorHardware;
	leaveCriticalSection(oldIme);
}

static void snapshotBase(PaletteDeltaFrame *frame) {
	const u16 *palette = (const u16 *)sphinx0.paletteRAM;
	previousBackdrop = backdropRawColor(palette);
	frame->base[0] = previousBackdrop & 0x0FFF;
	for (unsigned int index = 1; index < WS_BG_COLORS; index++) {
		const u16 rawColor = palette[index] & 0x0FFF;
		previousPalette[index] = rawColor;
		frame->base[index] = rawColor;
	}
}

static void resetCaptureFrame(PaletteDeltaFrame *frame) {
	PaletteStorage *slot = &paletteStorage[frame - frames];
	frame->base = slot->base;
	frame->delta = slot->delta;
	frame->count = 0;
	frame->dropped = 0;
	frame->mono = !(sphinx0.videoMode & 0x80);
	frame->monoTouched = 0;
	frame->adjacent = false;
	frame->lastLine = 0;
	frame->rowBegin = 0;
	frame->replayable = frame->mono || directColorPalette();
}

static void setBaseColor(PaletteDeltaFrame *frame, unsigned int index, u16 rawColor) {
	if (index < WS_BG_COLORS) {
		frame->base[index] = rawColor & 0x0FFF;
	}
}

static RASTER_HOT void appendDelta(PaletteDeltaFrame *frame, unsigned int line,
		unsigned int index, u16 rawColor) {
	const unsigned int key = line | (index << 8);
	const PaletteDelta event = key | ((rawColor & 0x0FFFu) << 16);
	// Only a change on this same row can supersede a previous value.
	if (line == frame->lastLine) {
		// Slots survive frame swaps. Validate the key before replacing one.
		const unsigned int slot = lastDelta[index];
		if (slot >= frame->rowBegin && slot < frame->count &&
				(frame->delta[slot] & 0xFFFF) == key) {
			frame->delta[slot] = event;
			return;
		}
	}
	if (frame->count < MAX_BG_PALETTE_DELTAS) {
		if (line != frame->lastLine) {
			if (frame->count && frame->lastLine + 1u == line) frame->adjacent = true;
			frame->lastLine = line;
			frame->rowBegin = frame->count;
		}
		lastDelta[index] = frame->count;
		frame->delta[frame->count++] = event;
	}
	else {
		frame->dropped++;
	}
}

RASTER_HOT void paletteRasterMonoWrite(unsigned int value, unsigned int port, unsigned int old) {
	PaletteDeltaFrame *frame = &frames[captureFrame];
	const u32 line = sphinx0.scanline;
	if (!rasterEnabled || !frame->mono || !frame->replayable ||
			(sphinx0.videoMode & 0x80) || line >= WS_VISIBLE_LINES - 1) return;
	const unsigned int index = port - 0x20;
	if (index >= 32) return;
	// Remember only the bytes we must undo after the legacy palette upload.
	if (!(frame->monoTouched & (1u << index))) {
		frame->base[index] = old;
		frame->monoTouched |= 1u << index;
	}
	appendDelta(frame, line + 1, index, value);
}

static inline void applyMonoByte(unsigned int index, u8 value) {
	// Match Gfx.s bnwTx: slots 4..7 are opaque, 1..3 transparent; slot 0
	// belongs to the backdrop. Never write the sprite palette here.
	const unsigned int pos = (index >> 1) * 16 + (index & 1) * 2;
	for (unsigned int i = 0; i < 2; i++, value >>= 4) {
		const u16 mapped = activeMonoShades[value & 7];
		BG_PALETTE[pos + i + 4] = mapped;
		if ((pos + i) & 15) BG_PALETTE[pos + i] = mapped;
	}
}

static void captureBackdropWrite(void) {
	if (frames[captureFrame].mono || !canCapturePalette(&frames[captureFrame])) {
		return;
	}
	const u16 *palette = (const u16 *)sphinx0.paletteRAM;
	const u16 backdrop = backdropRawColor(palette);
	if (backdrop == previousBackdrop) {
		return;
	}
	previousBackdrop = backdrop;
	const u32 line = sphinx0.scanline;
	if (line < WS_VISIBLE_LINES - 1) {
		appendDelta(&frames[captureFrame], line + 1, 0, backdrop);
	}
	else if (line >= WS_VISIBLE_LINES) {
		setBaseColor(&frames[captureFrame], 0, backdrop);
	}
}

static int nextFreeFrame(int active, int ready) {
	for (int index = 0; index < PALETTE_FRAME_COUNT; index++) {
		if (index != active && index != ready) {
			return index;
		}
	}
	return 0;
}

void paletteRasterConfigure(const WsHeader *header) {
	quiesceRaster();
	objTileBufferReset();
	resumeRaster(header, true);
}

void paletteRasterPrepareStateRestore(void) {
	quiesceRaster();
	objTileBufferReset();
}

void paletteRasterCompleteStateRestore(const WsHeader *header) {
	resumeRaster(header, false);
}

RASTER_HOT void paletteRasterCapturePaletteWrite(unsigned int address) {
	if (!wsvVideoWriteCallbackEnabled || address < 0xFE00 || address > 0xFFFF) {
		return;
	}
	const u16 *palette = (const u16 *)sphinx0.paletteRAM;
	paletteRasterCapturePaletteWord(address, palette[(address - 0xFE00) >> 1]);
}

// Keep the common redundant upload out of the delta writer's stack frame.
static RASTER_HOT __attribute__((noinline)) void capturePaletteChange(
		unsigned int index, u16 rawColor, bool changed) {
	PaletteDeltaFrame *frame = &frames[captureFrame];
	if (frame->mono || !canCapturePalette(frame)) return;
	if (changed) {
		const u32 line = sphinx0.scanline;
		previousPalette[index] = rawColor;
		if (line < WS_VISIBLE_LINES - 1) {
			appendDelta(frame, line + 1, index, rawColor);
		}
		else if (line >= WS_VISIBLE_LINES) {
			setBaseColor(frame, index, rawColor);
		}
	}
	if (index == sphinx0.bgColor) {
		captureBackdropWrite();
	}
}

// Memory.s has checked the palette window and callback enable bit. A byte
// write needs the other byte from RAM; an aligned word already has both.
RASTER_HOT void paletteRasterCapturePaletteWord(unsigned int address, unsigned int value) {
	const unsigned int index = (address - 0xFE00) >> 1;
	// Preserve all 16 bits in guest RAM, but spend delta slots only on RGB12.
	const u16 rawColor = value & 0x0FFF;
	const bool changed = index > 0 && index < WS_BG_COLORS && rawColor != previousPalette[index];
	// Repeated scanline uploads often change only a few colors. A mode
	// transition or a backdrop write still needs its normal side effects.
	if (!changed && index != sphinx0.bgColor && directColorPalette()) return;
	capturePaletteChange(index, rawColor, changed);
}

void wsvVideoRegisterWriteCallback(unsigned int port) {
	if (wsvVideoWriteCallbackEnabled && port == 0x01) {
		captureBackdropWrite();
	}
}

void paletteRasterFrameComplete(void) {
	if (!rasterEnabled) {
		return;
	}

	const int finishedFrame = captureFrame;
	PaletteDeltaFrame *finished = &frames[finishedFrame];
	if (finished->mono) {
		finished->replayable = finished->monoTouched && !(sphinx0.videoMode & 0x80);
		__builtin_memcpy(finished->monoPool, &sphinx0.color01, 4);
	} else {
		canCapturePalette(finished);
	}
	if (!finished->replayable) {
		finished->count = 0;
		finished->dropped = 0;
	}
	// Publish even unsupported modes, so they retire any older color replay.
	paletteRasterEventsFrame = finished->count;
	paletteRasterDroppedFrame = finished->dropped;
	if (finished->count > paletteRasterEventsMaximum) {
		paletteRasterEventsMaximum = finished->count;
	}
	if (finished->dropped > paletteRasterDroppedMaximum) {
		paletteRasterDroppedMaximum = finished->dropped;
	}
	pendingFrame = finishedFrame;
}

void paletteRasterCommitFrame(void) {
	if (pendingFrame >= 0) {
		readyFrame = pendingFrame;
		pendingFrame = -1;
		captureFrame = nextFreeFrame(activeFrame, readyFrame);
	}
}

void paletteRasterBeginFrame(void) {
	if (!rasterEnabled) {
		return;
	}
	resetCaptureFrame(&frames[captureFrame]);
	if (frames[captureFrame].replayable && !frames[captureFrame].mono)
		snapshotBase(&frames[captureFrame]);
}

void paletteRasterVBlank(void) {
#ifdef WSC_VIDEO_TRACE
	traceLastVCountIrqs = paletteRasterVCountIrqsFrame;
#endif
	if (paletteRasterVCountIrqsFrame > paletteRasterVCountIrqsMaximum) {
		paletteRasterVCountIrqsMaximum = paletteRasterVCountIrqsFrame;
	}
	paletteRasterVCountIrqsFrame = 0;
	if (!rasterEnabled || (readyFrame < 0 && activeFrame < 0)) {
		stopReplayIrq();
		return;
	}

#if PALETTE_RASTER_DIAGNOSTIC == PALETTE_RASTER_CAPTURE_ONLY
	stopReplayIrq();
	return;
#else
	// A host refresh without a new WS completion still displays the active
	// frame. Its base and deltas must be replayed after the host palette DMA.
	if (readyFrame >= 0) {
		activeFrame = readyFrame;
		readyFrame = -1;
		densePaletteValid = 0;
	}
	PaletteDeltaFrame *active = &frames[activeFrame];
	// Use the completed frame's mode, not a subsequent unfinished guest frame.
	if (!active->replayable) {
		replayCursor = 0;
		stopReplayIrq();
		return;
	}
	// Only the published frame owns this table. Rebuild even on a repeated
	// refresh so paused palette changes do not require a new guest frame.
	if (active->mono) {
		for (unsigned int i = 0; i < 4; i++) {
			const u8 pair = active->monoPool[i];
			activeMonoShades[2 * i] = MAPPED_BNW[pair & 15];
			activeMonoShades[2 * i + 1] = MAPPED_BNW[pair >> 4];
		}
	}
#if PALETTE_RASTER_DIAGNOSTIC == PALETTE_RASTER_BG_ONLY
	if (active->mono) {
		for (unsigned int i = 0; i < 32; i++) {
			if (active->monoTouched & (1u << i)) applyMonoByte(i, active->base[i]);
		}
	} else {
		for (unsigned int index = 0; index < WS_BG_COLORS; index++) {
			BG_PALETTE[index] = mapColor(active->base[index]);
		}
	}
#endif
	replayCursor = 0;
	if (active->count == 0) {
		stopReplayIrq();
		return;
	}
	// A VCOUNT match is edge-triggered: adjacent matches can leave the
	// status bit high. Start HBlank service ahead of the first dense row.
	stopReplayIrq();
	nextEvent = active->delta[0];
	if (active->adjacent && !active->mono && !densePaletteValid) {
		// Only the mapped list survives a repeat. Base, cursor and IRQ
		// scheduling still restart every time the host displays the frame.
		for (unsigned int i = 0; i < active->count; i++) {
			const u32 event = active->delta[i];
			denseEvents[i] = (event << 24) | ((event & 0x7F00) << 9) | mapColor(event >> 16);
		}
		// No line limit can exceed this guard, even for a completely full list.
		denseEvents[active->count] = 0xFFFFFFFFu;
		densePaletteValid = 1;
	}
	SetYtrigger(DS_GAME_TOP + deltaLine(nextEvent) - (active->adjacent ? 2 : 0));
	REG_DISPSTAT |= DISP_YTRIGGER_IRQ;
	irqEnable(IRQ_VCOUNT);
#endif
}

static inline __attribute__((always_inline)) void replayLine(bool hblank) {
#if PALETTE_RASTER_DIAGNOSTIC == PALETTE_RASTER_CAPTURE_ONLY
	stopReplayIrq();
#else
	const int frameIndex = activeFrame;
	if (!rasterEnabled || frameIndex < 0) {
		stopReplayIrq();
		return;
	}

	// Keep the IRQ schedule unchanged. Empty HBlanks only need the next
	// due row, without fetching the active descriptor and event from RAM.
	// A delayed IRQ may already be in the visible part of the next row.
	// Only advance VCOUNT when the display is actually in HBlank.
	int line = (int)deltaLine(nextEvent);
	if (hblank) {
		// Sample DISPSTAT and VCOUNT together, never across a line boundary.
		const u32 display = *(vu32 *)0x04000004;
		line = (int)(display >> 16) - DS_GAME_TOP;
		if (display & DISP_IN_HBLANK) line++;
	}
	if (hblank && line < (int)deltaLine(nextEvent)) return;
	PaletteDeltaFrame *active = &frames[frameIndex];
	if (!active->replayable) {
		stopReplayIrq();
		return;
	}
	if (!hblank) paletteRasterVCountIrqsFrame++;
	unsigned int cursor = replayCursor;
	const unsigned int count = active->count;
	if (cursor >= count) {
		stopReplayIrq();
		return;
	}
	if (hblank != active->adjacent) {
		if (!hblank) {
			irqDisable(IRQ_VCOUNT);
			REG_DISPSTAT = (REG_DISPSTAT & ~DISP_YTRIGGER_IRQ) | DISP_HBLANK_IRQ;
			irqEnable(IRQ_HBLANK);
		}
		return;
	}
	// Catch up any late batches, but leave future rows in the list.
	const bool mono = active->mono;
	// Consume the lookahead once and keep the first future event for its IRQ.
	PaletteDelta event = nextEvent;
	if (hblank && !mono) {
		const u32 *p = denseEvents + cursor;
		const u32 limit = ((u32)line + 1) << 24;
		u32 packed = *p;
		while (packed < limit) {
			BG_PALETTE[(packed >> 17) & 0x7F] = (u16)packed;
			packed = *++p;
		}
		event = packed >> 24; // The early-out only needs the next line.
		cursor = p - denseEvents;
	} else {
		while ((int)deltaLine(event) <= line) {
			const u8 index = event >> 8;
			const u16 color = event >> 16;
			if (mono) applyMonoByte(index, color);
			else BG_PALETTE[index] = mapColor(color);
			if (++cursor == count) break;
			event = active->delta[cursor];
		}
	}
	replayCursor = cursor;
	if (cursor == count) stopReplayIrq();
	else {
		nextEvent = event;
		if (!hblank) SetYtrigger(DS_GAME_TOP + deltaLine(event));
	}
#endif
}

// The compiler inlines replayLine; place the actual IRQ entries in fast RAM.
RASTER_HOT void paletteRasterVCountIrq(void) {
	replayLine(false);
}

RASTER_HOT void paletteRasterHBlankIrq(void) {
	replayLine(true);
}

#ifdef WSC_VIDEO_TRACE
void paletteRasterGetTraceState(PaletteRasterTraceState *state) {
	*state = (PaletteRasterTraceState){
		.captureFrame = captureFrame,
		.pendingFrame = pendingFrame,
		.readyFrame = readyFrame,
		.activeFrame = activeFrame,
		.lastVCountIrqs = traceLastVCountIrqs,
		.readyEvents = readyFrame >= 0 ? frames[readyFrame].count : 0,
		.readyDrops = readyFrame >= 0 ? frames[readyFrame].dropped : 0,
		.activeEvents = activeFrame >= 0 ? frames[activeFrame].count : 0,
		.activeDrops = activeFrame >= 0 ? frames[activeFrame].dropped : 0,
	};
}
#endif
