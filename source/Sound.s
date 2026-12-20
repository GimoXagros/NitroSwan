//
//  Sound.s
//  NitroSwan
//
//  Created by Fredrik Ahlström on 2006-07-23.
//  Copyright © 2006-2026 Fredrik Ahlström. All rights reserved.
//
#ifdef __arm__

#include "Sphinx/Sphinx.i"

	.extern pauseEmulation

	.global soundInit
	.global soundReset
	.global soundRender
	.global soundSetMuteGUI
	.global soundSetMuteChip
	.global soundUpdate
	.global mix8Vol

#define SHIFTVAL (21)
#define SOUND_BUFFER_SIZE (1<<(32-SHIFTVAL))

	.syntax unified
	.arm

	.section .text
	.align 2
;@----------------------------------------------------------------------------
soundInit:
	.type soundInit STT_FUNC
;@----------------------------------------------------------------------------
//	stmfd sp!,{lr}

//	ldmfd sp!,{lr}
//	bx lr

;@----------------------------------------------------------------------------
soundReset:
;@----------------------------------------------------------------------------
	stmfd sp!,{r12,lr}
	mov r0,#1
	strb r0,muteSoundChip
	mov r0,#SOUND_BUFFER_SIZE/2
	str r0,pcmWritePtr
	mov r0,r0,lsl#SHIFTVAL		;@ Only keep 11 bits
	str r0,sndWritePtr
	mov r0,#0
	str r0,pcmReadPtr
	str r0,pcmRequested
	str r0,neededExtra
	ldr spxptr,=sphinx0
	str r0,[spxptr,#missingSamplesCnt]
	bl wsAudioReset				;@ sound
	mov r0,#SOUND_BUFFER_SIZE
	ldr r1,=WAVBUFFER
	bl silenceMix
	mov r0,#0
	strb r0,muteSoundChip
	ldmfd sp!,{r12,lr}
	bx lr

;@----------------------------------------------------------------------------
soundSetMuteGUI:
	.type soundSetMuteGUI STT_FUNC
;@----------------------------------------------------------------------------
	ldr r1,=pauseEmulation		;@ Output silence when emulation paused.
	ldrb r0,[r1]
	strb r0,muteSoundGUI
	bx lr
;@----------------------------------------------------------------------------
soundSetMuteChip:
	.type soundSetMuteChip STT_FUNC
;@----------------------------------------------------------------------------
	mov r0,#1
	strb r0,muteSoundChip
	bx lr
;@----------------------------------------------------------------------------
soundRender:				;@ r0=length, r1=destination
;@----------------------------------------------------------------------------
	ldr r2,muteSound
	cmp r2,#0
	bne silenceMix

	cmp r0,#0
	bxeq lr
	stmfd sp!,{r0,r4-r7,lr}
	ldr spxptr,=sphinx0
	ldr r3,pcmRequested
	add r3,r3,r0
	str r3,pcmRequested

	;@ Extend the producer's circular cursor before deciding how much to read.
	ldr r2,sndWritePtr
	ldr r7,pcmWritePtr
	sub r2,r2,r7,lsl#SHIFTVAL
	add r7,r7,r2,lsr#SHIFTVAL
	str r7,pcmWritePtr
	ldr r4,pcmReadPtr
	sub r3,r7,r4
	cmp r3,#SOUND_BUFFER_SIZE
	subhi r4,r7,#SOUND_BUFFER_SIZE
	movhi r3,#SOUND_BUFFER_SIZE

	;@ soundUpdate reserves two words before the mixer commits them. Keep
	;@ at least half of the usable queue for the next callback.
	subs r3,r3,#2
	movlo r3,#0
	mov r3,r3,lsr#1
	;@ Damp bursty arrivals: take 1/16 of the queue plus 1/16 of the
	;@ ring. Relax that limit near full so normal playback remains 1:1.
	mov r2,r3,lsr#3
	add r2,r2,#SOUND_BUFFER_SIZE/16
	;@ Between the low and high watermarks, use a gentler 1/8 slope
	;@ before the 1/2 catch-up. Both curves meet at 512 usable frames.
	cmp r3,#SOUND_BUFFER_SIZE/8
	movhi r2,r3,lsr#2
	addhi r2,r2,#96
	cmp r3,r2
	bls pcmRateReady
	sub r3,r3,#SOUND_BUFFER_SIZE/8
	cmp r3,r2
	movlt r3,r2
pcmRateReady:
	mov r6,#1<<SHIFTVAL
	cmp r3,r0
	movhs r3,r0
	add r5,r4,r3
	str r5,pcmReadPtr
	bhs copyPcm
	cmp r3,#0
	beq emptyPcm
	;@ Q21 source step = floor(consumed / requested * 2^21).
	;@ Software division avoids touching the shared DS divider from IRQ.
	mov r6,#0
	mov r2,#SHIFTVAL
pcmStepBit:
	lsl r3,r3,#1
	cmp r3,r0
	subhs r3,r3,r0
	adc r6,r6,r6
	subs r2,r2,#1
	bne pcmStepBit
copyPcm:
	bl soundCopyBuff
	b pcmFeedback
emptyPcm:
	mov r2,#0
emptyPcmLoop:
	str r2,[r1],#4
	subs r0,r0,#1
	bne emptyPcmLoop
pcmFeedback:
	sub r0,r5,r7
	add r0,r0,#SOUND_BUFFER_SIZE/2
	ldr r2,neededExtra
	rsb r2,r2,r2,lsl#3			;@ mul 7
	add r0,r2,r0
	mov r0,r0,asr#3
	str r0,neededExtra
	bic r0,r0,#1
	str r0,[spxptr,#missingSamplesCnt]
	ldmfd sp!,{r0,r4-r7,lr}
	bx lr
;@----------------------------------------------------------------------------
soundCopyBuff:				;@ r0=length, r1=destination
;@----------------------------------------------------------------------------
	ldr r2,=WAVBUFFER			;@ Source
	ldrb r3,[spxptr,#wsvSoundOutput]
	mov r4,r4,lsl#SHIFTVAL
	add r4,r4,#1024			;@ Bound Q21 truncation for up to 640 frames.
	tst r3,#0x80				;@ Headphones?
	beq soundCopyBuffInt
sndCopyLoop:
	subs r0,r0,#1
	movpl r3,r4,lsr#SHIFTVAL
	ldrpl r3,[r2,r3,lsl#2]
	addpl r4,r4,r6
	strpl r3,[r1],#4
	bhi sndCopyLoop
	bx lr
;@----------------------------------------------------------------------------
silenceMix:
;@----------------------------------------------------------------------------
	mov r3,r0
	ldr r2,=0x80008000
silenceLoop:
	subs r3,r3,#1
	strpl r2,[r1],#4
	bhi silenceLoop

	bx lr

;@----------------------------------------------------------------------------
soundUpdate:				;@ r0 = samples to render
;@----------------------------------------------------------------------------
	ldr r1,=WAVBUFFER
	ldr r2,sndWritePtr
	mov r0,#2					;@ 24kHz / (75Hz * 160 scanlines) = 2 samples
	add r1,r1,r2,lsr#SHIFTVAL-2
	add r2,r2,r0,lsl#SHIFTVAL	;@ Only use top 11 bits
	str r2,sndWritePtr
	b wsAudioMixer

;@----------------------------------------------------------------------------
sndWritePtr:	.long 0
pcmWritePtr:	.long 0
pcmReadPtr:		.long 0
pcmRequested:	.long 0			;@ Output frames, not source consumption.
neededExtra:	.long 0

muteSound:
muteSoundGUI:
	.byte 0
muteSoundChip:
	.byte 1
	.space 2

#ifdef NDS
	.section .itcm, "ax", %progbits		;@ For the NDS ARM9
	.align 2
#endif
;@----------------------------------------------------------------------------
soundCopyBuffInt:			;@ Internal speaker, 8bit mono. r2=source
;@----------------------------------------------------------------------------
	stmfd sp!,{r5,lr}
	ldr lr,=0x80008000
	ldr r5,=0xFF00FF00
sndCpyIntLoop:
	subs r0,r0,#1
	movpl r3,r4,lsr#SHIFTVAL
	ldrpl r3,[r2,r3,lsl#2]
	addpl r4,r4,r6
	add r3,r3,r3,ror#16
	and r3,r3,r5
mix8Vol:
	eor r3,lr,r3,lsr#0			;@ Volume button shift, updated by wsaSetTotalVolume
	strpl r3,[r1],#4
	bhi sndCpyIntLoop
	ldmfd sp!,{r5,pc}

#ifdef GBA
	.section .sbss				;@ This is EWRAM on GBA with devkitARM
#else
	.section .bss
#endif
	.align 2
WAVBUFFER:
	.space SOUND_BUFFER_SIZE*4
;@----------------------------------------------------------------------------
	.end
#endif // __arm__
