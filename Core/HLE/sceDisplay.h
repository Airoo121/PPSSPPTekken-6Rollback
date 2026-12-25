// Copyright (c) 2012- PPSSPP Project.

// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, version 2.0 or later versions.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License 2.0 for more details.

// A copy of the GPL 2.0 should have been included with the program.
// If not, see http://www.gnu.org/licenses/

// Official git repository and contact information can be found at
// https://github.com/hrydgard/ppsspp and http://www.ppsspp.org/.

#pragma once
#include <array>

#include "Core/MemMap.h"

enum GEBufferFormat : uint8_t;

void __DisplayInit();
void __DisplayDoState(PointerWrap &p);
void __DisplayShutdown();

void Register_sceDisplay();

// Get information about the current framebuffer.
bool __DisplayGetFramebuf(PSPPointer<u8> *topaddr, u32 *linesize, GEBufferFormat *pixelFormat, int mode);
void __DisplaySetFramebuf(u32 topaddr, int linesize, int pixelformat, int sync);

// Call this when resuming to avoid a small speedup burst
void __DisplaySetWasPaused();

// The frame rate throttling is actually aiming for right now, after fast-forward, the alternative
// speeds, and the netplay/achievement restrictions have all had their say. 0 means unlimited.
int __DisplayGetFrameTimingLimit();
u64 __DisplayRollbackSuppressedPresents();
// Rollback replay: drop draws of a replayed update that another replayed
// update follows (never presented). Cleared at any flip outside a replay.
void __DisplaySetRollbackReplayDrawDiscard(bool discard);
u64 __DisplayRollbackDiscardedFlushes();
// Adaptive drawing during live rollback (slow device): activations, frames not
// drawn or presented, current level + 10 x escalations to level 2, hold in ms.
std::array<u64, 4> __DisplayRollbackAdaptiveDrawStats();
// Time sync: live-rollback frame-time factor (0.98..1.5), applied only while
// rollback is active. CPU owner only.
void __DisplaySetRollbackSpeedFactor(double factor);
// Since launch: host time live fights lost by falling too far behind, and
// vblanks run inside rollback replays (kept out of host pacing).
double __DisplayRollbackDroppedMs();
u64 __DisplayRollbackReplayVblanks();
// D6: the next live rollback frame lasts one frame longer (frame-advantage wait).
void __DisplayRequestRollbackHoldFrame();
// The rollback session marks a frame that included a wait for the opponent's input.
void __DisplayNoteRollbackWait();
// This device's own achievable game FPS (frames without waits), reported to the opponent.
double __DisplayRollbackCapabilityFps();
u64 __DisplayRollbackSkippedWaitFrames();
// Lightweight ~0.5 s (30-frame) device performance probe (valid when samples >= 30).
bool __DisplayGetDevicePerf(int *tier, double *capFps, double *p90WorkMs, int *unstablePct, int *samples);
// Wall time (time_now_d) when this frame's emulation started: right after the
// previous flip's frame-timing sleep. Diagnosis only (input send offset).
double __DisplayRollbackFrameStart();

// Wall time (time_now_d) when this frame's emulation started. Diagnosis only (input send timing).
double __DisplayRollbackFrameStart();

void Register_sceDisplay_driver();
void __DisplayWaitForVblanks(const char* reason, int vblanks, bool callbacks = false);

// Kinda hacky, but what can you do... we can't pass it through the jit etc.
struct DisplayLayoutConfig;
void __DisplaySetDisplayLayoutConfig(const DisplayLayoutConfig &config);
