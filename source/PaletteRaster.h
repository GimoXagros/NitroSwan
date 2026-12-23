#ifndef PALETTE_RASTER_HEADER
#define PALETTE_RASTER_HEADER

#include <nds/ndstypes.h>

#include "WSCart/WSHeader.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PALETTE_RASTER_CAPTURE_ONLY 1
#define PALETTE_RASTER_REPLAY_ONLY 2
#define PALETTE_RASTER_BG_ONLY 3

#ifndef PALETTE_RASTER_DIAGNOSTIC
#define PALETTE_RASTER_DIAGNOSTIC PALETTE_RASTER_BG_ONLY
#endif

void paletteRasterConfigure(const WsHeader *header);
void paletteRasterPrepareStateRestore(void);
void paletteRasterCompleteStateRestore(const WsHeader *header);
// Called after a guest palette RAM write. address is a guest byte address;
// the value is read back from palette RAM, including for a single-byte write.
void paletteRasterCapturePaletteWrite(unsigned int address);
void paletteRasterMonoWrite(unsigned int value, unsigned int port, unsigned int old);
void wsvVideoRegisterWriteCallback(unsigned int port);
void paletteRasterFrameComplete(void);
// Invoked inside videoTileBufferFrameCommit's critical section. Capture and
// host replay use separate slots so the guest can start the next frame.
void paletteRasterCommitFrame(void);
void paletteRasterBeginFrame(void);
void paletteRasterVBlank(void);
// VCOUNT replays sparse BG changes or arms HBlank for consecutive rows.
void paletteRasterVCountIrq(void);
void paletteRasterHBlankIrq(void);

extern bool wsvVideoWriteCallbackEnabled;
extern volatile u16 paletteRasterEventsFrame;
extern volatile u16 paletteRasterEventsMaximum;
extern volatile u16 paletteRasterDroppedFrame;
extern volatile u16 paletteRasterDroppedMaximum;
extern volatile u16 paletteRasterVCountIrqsFrame;
extern volatile u16 paletteRasterVCountIrqsMaximum;

#ifdef WSC_VIDEO_TRACE
typedef struct {
	s16 captureFrame;
	s16 pendingFrame;
	s16 readyFrame;
	s16 activeFrame;
	u16 lastVCountIrqs;
	u16 readyEvents;
	u16 readyDrops;
	u16 activeEvents;
	u16 activeDrops;
} PaletteRasterTraceState;

void paletteRasterGetTraceState(PaletteRasterTraceState *state);
#endif

#ifdef __cplusplus
}
#endif

#endif
