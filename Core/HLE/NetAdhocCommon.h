// Copyright (c) 2025- PPSSPP Project.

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

#include "CommonTypes.h"
#include "Swap.h"

#include <atomic>
#include <mutex>

// Host-only identity for peer queries and nonblocking PDP calls. Corrected
// gameplay can change instruction cost before the call; retain its ordered
// output within the logical head's existing 1 ms budget without adjusting guest
// clocks or syscall delays.
struct AdhocGuestCallReplayPoint {
	u32 thread = 0;
	u32 pc = 0;
	u32 caller = 0;
	int clockHz = 0;
	u64 ticks = 0;
	bool Matches(const AdhocGuestCallReplayPoint &other) const {
		if (!thread || !pc || !caller || clockHz < 1000 || thread != other.thread ||
			pc != other.pc || caller != other.caller || clockHz != other.clockHz) {
			return false;
		}
		const u64 difference = ticks > other.ticks ? ticks - other.ticks : other.ticks - ticks;
		return difference <= (u64)clockHz / 1000;
	}
};

extern u32 dummyThreadHackAddr;
extern u32_le dummyThreadCode[3];

void netAdhocValidateLoopMemory();

extern int netAdhocEnterGameModeTimeout;

// Old comments regarding the value of adhocDefaultTimeout:
// 3000000 usec
//2000000 usec // For some unknown reason, sometimes it tooks more than 2 seconds for Adhocctl Init to connect to AdhocServer on localhost (normally only 10 ms), and sometimes it tooks more than 1 seconds for built-in AdhocServer to be ready (normally only 1 ms)
constexpr int adhocDefaultTimeout = 5000000;

constexpr int adhocDefaultDelay = 10000; //10000
constexpr int adhocExtraDelay = 20000; //20000
constexpr int adhocEventPollDelay = 100000; //100000; // Seems to be the same with PSP_ADHOCCTL_RECV_TIMEOUT

// Old comments regarding the value of adhocEventDelay:
//1000000
constexpr int adhocEventDelay = 2000000; //2000000 on real PSP ?

extern std::recursive_mutex adhocEvtMtx;

// TODO: this one is broken, perhaps delete it entirely?
extern int IsAdhocctlInCB;


extern u32 matchingThreadHackAddr;
extern u32_le matchingThreadCode[3];

extern bool g_adhocServerConnected;
// Set by the friend finder when its attempt to connect and log in for the latest login request
// failed, so a caller waiting on that login can stop waiting.
extern std::atomic<bool> g_adhocServerLoginFailed;

constexpr u32 defaultLastRecvDelta = 10000; //10000 usec worked well for games published by Falcom (ie. Ys vs Sora Kiseki, Vantage Master Portable)
