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
	ldr r12,=sndWritePtr
	str r0,[r12]
	mov r0,#0
	str r0,pcmReadPtr
	str r0,pcmRequested
	str r0,pcmBudget
	str r0,pcmTrend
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

	;@ Snapshot the full reservation count: a complete lap is not an empty queue.
	ldr r7,=sndWritePtr
	ldr r7,[r7]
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
	;@ Keep the half-queue limit when low; otherwise take the higher
	;@ target. Signed comparison handles a negative catch-up term.
	cmp r3,r2
	subgt r3,r3,#SOUND_BUFFER_SIZE/8
	cmpgt r2,r3
	movgt r3,r2
	;@ Filter small budget changes only while stretching above the low
	;@ watermark. A stall re-primes; a full refill seeds a one-step exit.
	cmp r3,#160
	cmphi r0,r3
	bls pcmBudgetReady
	;@ Taper the boost after the two curves meet at 197 + 25.
	;@ The middle target now rises by 3 per 32 arrivals, not 4.
	;@ The max below still enforces the raw near-full catch-up.
	sub r5,r2,#172
	cmp r5,#25
	movgt r5,#74
	subgt r5,r5,r2,lsr#2
	add r6,r2,r5
	;@ Blend into catch-up at 1/4 queue slope before the raw 1/2
	;@ slope takes over. Keep stall checks on the unmodified budget.
	cmp r3,r2
	addhi r5,r3,#252
	cmphi r5,r6,lsl#1
	movhi r6,r5,lsr#1
	;@ Compare rates, not counts: project the previous Q21 step onto
	;@ this request. Even 640 frames at 1:1 fit in a 32-bit product.
	ldr r5,pcmBudget
	cmp r5,#1<<SHIFTVAL
	beq pcmLeaveFull
	mul r2,r5,r0
	add r2,r2,#1<<(SHIFTVAL-1)
	mov r2,r2,lsr#SHIFTVAL
	;@ A rising queue tolerates more smoothing than a falling one.
	;@ Allow a 96-frame dip only with ample reserve (raw >= 208).
	;@ Above 160 the half-queue cap exceeds the raw target by at least
	;@ 99 frames, so even the previous projected step fits.
	sub r5,r3,r2
	add r5,r5,#96
	cmp r3,#208
	cmplo r5,#16
	blo pcmBudgetReady
	cmp r5,#224
	bhi pcmBudgetReady
	cmp r3,r6
	movlo r3,r6
	;@ Keep the 44-frame lag bound before a 1:1 refill.
	sub r6,r3,#44
	;@ Follow 3/32 normally, 1/8 on large drops. Clear of the catch-up
	;@ knee, use 1/8 for sub-step errors too: avoid a rounding dead band
	;@ without amplifying larger bursts.
	sub r5,r3,r2
	cmn r5,#32
	movlt r5,r5,lsl#2
	blt pcmRoundStep
	cmp r2,#280
	cmphs r3,#280
	addhs r3,r5,#8
	rsbshs r3,r3,#15			;@ Carry iff both >= 280 and error in [-8,7].
	addlo r5,r5,r5,lsl#1
	movhs r5,r5,lsl#2
pcmRoundStep:
	;@ Gate damping on the smoothed Q21 rate, not the request length.
	;@ Preserve the low-rate response and large drops.
	add r3,r5,#96
	rsbs r3,r3,#192			;@ Carry iff the scaled error is in [-96,96].
	ldrcs r3,pcmTrend
	cmpcs r3,#11<<(SHIFTVAL-4)
	blo pcmRound
	mul r3,r0,r3
	add r3,r3,#1<<(SHIFTVAL-1)
	rsb r3,r2,r3,lsr#SHIFTVAL
	;@ Recover dips at 3/16 beyond one frame of rounding noise. Keep
	;@ the 1/16 brake on rises and the one-frame trend correction cap.
	cmp r3,#1
	addgt r3,r3,r3,lsl#1
	cmp r3,#16
	movgt r3,#16
	cmn r3,#16
	mvnlt r3,#15
	add r5,r5,r3,lsl#1
pcmRound:
	;@ Limit upward rounding to three frames, unless the lag bound wins.
	cmp r5,#96
	movgt r5,#96
	add r5,r5,#16
	add r3,r2,r5,asr#5
	cmp r3,r6
	movlo r3,r6
	b pcmBudgetReady
pcmLeaveFull:
	;@ Ease the first dip by 1/4, tapering back to the raw budget
	;@ at the 96-frame stall limit. Never delay a full-speed copy.
	sub r5,r0,r3
	rsbs r6,r5,#96
	blo pcmBudgetReady
	cmp r5,r6
	movhi r5,r6
	add r3,r3,r5,lsr#2
pcmBudgetReady:
	cmp r3,r0
	movlo r6,#0
	movhs r6,#1<<SHIFTVAL
	str r6,pcmBudget
	movhs r2,#0
	strhs r2,pcmTrend
	movhs r3,r0
	add r5,r4,r3
	str r5,pcmReadPtr
	bhs copyPcm
	cmp r3,#160
	movls r2,#0
	strls r2,pcmTrend
	cmp r3,#0
	beq emptyPcm
	;@ Q21 source step = floor(consumed / requested * 2^21).
	;@ Software division avoids touching the shared DS divider from IRQ.
	;@ A sentinel shifts out with the 21st quotient bit. Group three
	;@ bits per branch; the next compare starts a fresh carry chain.
	mov r6,#1<<(32-SHIFTVAL)
pcmStepBit:
	.rept 3
	lsl r3,r3,#1
	cmp r3,r0
	subhs r3,r3,r0
	adcs r6,r6,r6
	.endr
	bcc pcmStepBit
	;@ Keep adaptive history only above the low watermark.
	mul r3,r6,r0
	cmp r3,#160<<SHIFTVAL
	strhi r6,pcmBudget
	bls copyPcm
	;@ Track a Q21 rate, not frame counts: request lengths vary.
	ldr r2,pcmTrend
	cmp r2,#0
	subne r3,r6,r2
	addne r2,r2,r3,asr#5
	moveq r2,r6
	str r2,pcmTrend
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
pcmWritePtr:	.long 0
pcmReadPtr:		.long 0
pcmRequested:	.long 0			;@ Output frames, not source consumption.
pcmBudget:		.long 0			;@ Last Q21 step; zero to re-prime.
pcmTrend:		.long 0			;@ Smoothed Q21 rate while stretching.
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
;@ Keep the per-scanline reservation and its cursor beside the mixer.
soundUpdate:				;@ r0 = samples to render
;@----------------------------------------------------------------------------
	ldr r1,=WAVBUFFER
	ldr r2,sndWritePtr
	mov r0,r2,lsl#SHIFTVAL		;@ Mask only the ring address, not the counter.
	add r1,r1,r0,lsr#SHIFTVAL-2
	mov r0,#2					;@ 24kHz / (75Hz * 160 scanlines) = 2 samples
	add r2,r2,r0
	str r2,sndWritePtr
	b wsAudioMixer

;@----------------------------------------------------------------------------
sndWritePtr:	.long 0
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

;@----------------------------------------------------------------------------
soundCopyBuff:				;@ r0=length, r1=destination
;@----------------------------------------------------------------------------
	ldr r2,=WAVBUFFER			;@ Source
	ldrb r3,[spxptr,#wsvSoundOutput]
	mov r4,r4,lsl#SHIFTVAL
	add r4,r4,#1024			;@ Bound Q21 truncation for up to 640 frames.
	tst r3,#0x80				;@ Headphones?
	beq soundCopyBuffInt
	;@ Amortize the branch over eight independent ring reads. Leave
	;@ the last 1-7 words on the carry-guarded path (no over-read).
	subs r0,r0,#8
	blo sndCopyTail
sndCopyLoop:
	.rept 8
	mov r3,r4,lsr#SHIFTVAL
	ldr r3,[r2,r3,lsl#2]
	add r4,r4,r6
	str r3,[r1],#4
	.endr
	subs r0,r0,#8
	bhs sndCopyLoop
sndCopyTail:
	adds r0,r0,#8
	bxeq lr
sndCopyPair:
	subs r0,r0,#2
	mov r3,r4,lsr#SHIFTVAL
	ldr r3,[r2,r3,lsl#2]
	add r4,r4,r6
	str r3,[r1],#4
	movcs r3,r4,lsr#SHIFTVAL
	ldrcs r3,[r2,r3,lsl#2]
	addcs r4,r4,r6
	strcs r3,[r1],#4
	bhi sndCopyPair
	bx lr
;@----------------------------------------------------------------------------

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
