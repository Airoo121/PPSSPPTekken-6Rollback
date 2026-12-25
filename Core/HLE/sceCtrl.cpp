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

#include <algorithm>
#include <cmath>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include "Common/Serialize/Serializer.h"
#include "Common/Serialize/SerializeFuncs.h"
#include "Common/Math/math_util.h"
#include "Core/CoreTiming.h"
#include "Core/Core.h"
#include "Core/FrameTiming.h"
#include "Common/TimeUtil.h"
#include "Core/RollbackEffectJournal.h"
#include "Core/HLE/HLE.h"
#include "Core/HLE/ErrorCodes.h"
#include "Core/HLE/FunctionWrappers.h"
#include "Core/HLE/sceCtrl.h"
#include "Core/HLE/sceKernel.h"
#include "Core/HLE/sceKernelThread.h"
#include "Core/HLE/sceKernelInterrupt.h"
#include "Core/HW/Display.h"
#include "Core/System.h"
#include "Core/MemMapHelpers.h"
#include "Core/MIPS/MIPS.h"
#include "Core/Replay.h"
#include "Core/Util/AudioFormat.h"  // for clamp_u8

/* Index for the two analog directions */
#define CTRL_ANALOG_X   0
#define CTRL_ANALOG_Y   1
#define CTRL_ANALOG_CENTER 128

#define CTRL_MODE_DIGITAL   0
#define CTRL_MODE_ANALOG    1

const u32 NUM_CTRL_BUFFERS = 64;

enum {
	CTRL_WAIT_POSITIVE = 1,
	CTRL_WAIT_NEGATIVE = 2,
};

struct CtrlData {
	u32_le frame;
	u32_le buttons;
	// The PSP has only one stick, but has space for more info.
	// The second stick is populated for HD remasters and possibly in the PSP emulator on PS3/Vita.
	u8 analog[2][2];
	u8 unused[4];
};

struct CtrlLatch {
	u32_le btnMake;
	u32_le btnBreak;
	u32_le btnPress;
	u32_le btnRelease;
};


//////////////////////////////////////////////////////////////////////////
// STATE BEGIN
static bool analogEnabled = false;
static int ctrlLatchBufs = 0;
static u32 ctrlOldButtons = 0;

static CtrlData ctrlBufs[NUM_CTRL_BUFFERS];
static CtrlData ctrlCurrent;
// v1.0.6.2: buttons pressed since the last live sample, even if already released.
// A tap made while the emulator is stalled (rollback wait, slow frame) would
// otherwise fall between two samples and never reach the game. Host input only:
// the sample that includes it is what gets recorded and replayed, so rollback
// stays deterministic. Guarded by ctrlMutex; not saved.
static u32 ctrlTappedButtons = 0;
static u32 ctrlBuf = 0;
static u32 ctrlBufRead = 0;
static CtrlLatch latch;
static u32 dialogBtnMake = 0;

static int ctrlIdleReset = -1;
static int ctrlIdleBack = -1;

static int ctrlCycle = 0;

static std::vector<SceUID> waitingThreads;
static std::mutex ctrlMutex;

static int ctrlTimer = -1;

static u16 leftVibration = 0;
static u16 rightVibration = 0;
// The higher the dropout, the longer Vibration will run
static u8 vibrationLeftDropout = 160;
static u8 vibrationRightDropout = 160;

// STATE END
//////////////////////////////////////////////////////////////////////////

// Not savestated, this is emu state.
// Not related to sceCtrl*RapidFire(), although it may do the same thing.
static bool emuRapidFire = false;
static u32 emuRapidFireFrames = 0;
static bool emuRapidFireToggle = true;
static u32 emuRapidFireInterval = 5;

// These buttons are not affected by rapid fire (neither is analog.)
const u32 CTRL_EMU_RAPIDFIRE_MASK = CTRL_UP | CTRL_DOWN | CTRL_LEFT | CTRL_RIGHT;

struct CtrlRollbackRequest {
	u64 ticks;
	int clockHz;
	int cycle;
	bool analog;
	bool operator==(const CtrlRollbackRequest &other) const {
		return ticks == other.ticks && clockHz == other.clockHz && cycle == other.cycle && analog == other.analog;
	}
};
class CtrlRollbackHistory {
public:
	// Controls keep sampling while native networking waits without advancing a
	// fight frame. Retained snapshots can therefore span many sampling events.
	// Bound this separately from prediction depth (about 4.5 minutes at 60 Hz).
	using Journal = RollbackEffectJournal<CtrlRollbackRequest, CtrlData, 16384>;
	Journal journal;
	std::thread::id owner = std::this_thread::get_id();
	u64 end = 0;
	u64 lastRecordedSampleTicks = 0;
	CtrlRollbackRequest replayHead{};
	std::function<bool()> headReady;
	std::optional<CtrlRollbackRequest> deferredSample, referenceSample;
	bool futureSampleArmed = false, checkingReferenceSample = false;
	u64 replayed = 0;
	u64 lastReplayedSamplePosition = 0, lastReplayedSampleTicks = 0;
	bool lastReplayedSampleValid = false;
	bool failed = false;
	bool closed = false;
	std::string failureReason;
};
class CtrlRollbackMark {
public:
	std::weak_ptr<CtrlRollbackHistory> owner;
	CtrlRollbackHistory::Journal::Position position{};
};
// Protected by ctrlMutex, including sampling and host input updates.
static CtrlRollbackHistoryPtr ctrlRollback;
static bool ctrlInitialized = false;

static bool CtrlRollbackError(std::string *error, const char *message) {
	if (error) *error = message;
	return false;
}
static bool CtrlRollbackValid(const CtrlRollbackHistoryPtr &history, std::string *error) {
	if (!history || history != ctrlRollback || history->closed || history->failed ||
		!Core_IsCPUOwnerThread(history->owner))
		return CtrlRollbackError(error, "Controller history is absent, closed, failed or belongs to another CPU owner");
	if (ReplayIsExecuting() || ReplayIsSaving()) {
		history->failed = true;
		history->failureReason = "Controller rollback cannot share a user Replay stream";
		return CtrlRollbackError(error, "Controller rollback cannot share a user Replay stream");
	}
	return true;
}
static bool CtrlRollbackMarkValid(const CtrlRollbackHistoryPtr &history, const CtrlRollbackMarkPtr &mark) {
	return mark && mark->owner.lock() == history && history->journal.IsRetained(mark->position);
}
bool __CtrlStartRollbackHistory(CtrlRollbackHistoryPtr *out, std::string *error) {
	std::lock_guard<std::mutex> guard(ctrlMutex);
	if (!out || !ctrlInitialized || ctrlRollback || ReplayIsExecuting() || ReplayIsSaving())
		return CtrlRollbackError(error, "Controller history requires initialized controls with no history or user Replay stream");
	ctrlRollback = std::make_shared<CtrlRollbackHistory>();
	*out = ctrlRollback;
	return true;
}
bool __CtrlMarkRollbackHistory(const CtrlRollbackHistoryPtr &history, CtrlRollbackMarkPtr *out, std::string *error) {
	std::lock_guard<std::mutex> guard(ctrlMutex);
	if (!CtrlRollbackValid(history, error) || !out) return false;
	auto mark = std::make_shared<CtrlRollbackMark>();
	mark->owner = history;
	mark->position = history->journal.Mark();
	*out = std::move(mark);
	return true;
}
bool __CtrlRollbackMarkPosition(const CtrlRollbackHistoryPtr &history, const CtrlRollbackMarkPtr &mark, u64 *out) {
	std::lock_guard<std::mutex> guard(ctrlMutex);
	if (!CtrlRollbackValid(history, nullptr) || !out || !CtrlRollbackMarkValid(history, mark)) return false;
	*out = mark->position.index;
	return true;
}
static bool CtrlRollbackTailMatches(const CtrlRollbackHistory &history) {
	return !history.checkingReferenceSample ||
		(history.deferredSample.has_value() == history.referenceSample.has_value() &&
			(!history.deferredSample || *history.deferredSample == *history.referenceSample));
}
bool __CtrlReplayRollbackHistory(const CtrlRollbackHistoryPtr &history, const CtrlRollbackMarkPtr &mark, bool restart, std::string *error,
	u64 headTicks, std::function<bool()> headReady) {
	std::lock_guard<std::mutex> guard(ctrlMutex);
	if (!CtrlRollbackValid(history, error) || !CtrlRollbackMarkValid(history, mark)) return false;
	if ((restart && (headTicks != history->replayHead.ticks || !CtrlRollbackTailMatches(*history))) ||
		(!restart && headTicks && (!headReady || headTicks != CoreTiming::GetTicks(currentMIPS))))
		return CtrlRollbackError(error, "Controller replay head or reference tail does not match");
	const bool ok = restart ? history->journal.RestartReplay(mark->position) : history->journal.BeginReplay(mark->position);
	if (ok) {
		if (restart) {
			history->referenceSample = history->deferredSample;
			history->checkingReferenceSample = true;
		} else {
			history->replayHead = {headTicks, CoreTiming::GetClockFrequencyHz(), ctrlCycle, analogEnabled};
			history->headReady = std::move(headReady);
			history->referenceSample.reset(); history->checkingReferenceSample = false;
		}
		history->deferredSample.reset(); history->futureSampleArmed = false;
		history->lastReplayedSampleValid = false;
	}
	return ok || CtrlRollbackError(error, "Controller replay cannot start at this retained position");
}
bool __CtrlArmRollbackFutureSample(const CtrlRollbackHistoryPtr &history, std::string *error) {
	std::lock_guard<std::mutex> guard(ctrlMutex);
	if (!CtrlRollbackValid(history, error) || !history->journal.IsReplaying() || !history->replayHead.ticks || !history->headReady)
		return CtrlRollbackError(error, "Controller future sample requires its verified replay head");
	history->futureSampleArmed = true;
	return true;
}
static bool CtrlRollbackCanFinish(const CtrlRollbackHistoryPtr &history, std::string *error) {
	if (!CtrlRollbackValid(history, error)) return false;
	if (!history->journal.IsReplaying() || history->journal.Mark().index != history->end || !CtrlRollbackTailMatches(*history))
		return CtrlRollbackError(error, "Controller replay has not consumed its complete sample history and reference tail");
	if (history->deferredSample) {
		const auto &sample = *history->deferredSample;
		const u64 ticks = CoreTiming::GetTicks(currentMIPS);
		if (!history->futureSampleArmed)
			return CtrlRollbackError(error, "Controller future sample was deferred but the replay never armed its head");
		if (ctrlCycle != 0 || !waitingThreads.empty() || CoreTiming::GetClockFrequencyHz() != sample.clockHz ||
			analogEnabled != sample.analog || ticks < sample.ticks || ticks - history->replayHead.ticks > (u64)usToCycles(CTRL_ROLLBACK_FUTURE_SAMPLE_US))
			return CtrlRollbackError(error, "Controller future sample lost its bounded live handoff");
	}
	return true;
}
bool __CtrlCanFinishRollbackHistory(const CtrlRollbackHistoryPtr &history, std::string *error) {
	std::lock_guard<std::mutex> guard(ctrlMutex);
	return CtrlRollbackCanFinish(history, error);
}
bool __CtrlFinishRollbackHistory(const CtrlRollbackHistoryPtr &history, std::string *error, bool requireReference) {
	std::optional<CtrlRollbackRequest> deferred;
	{
		std::lock_guard<std::mutex> guard(ctrlMutex);
		if (!CtrlRollbackCanFinish(history, error)) return false;
		if (history->deferredSample && requireReference && !history->checkingReferenceSample)
			return CtrlRollbackError(error, "Controller future sample requires its independent reference tail");
		if (!history->journal.FinishReplay()) return false;
		deferred = history->deferredSample;
		history->deferredSample.reset(); history->referenceSample.reset();
		history->headReady = {}; history->futureSampleArmed = history->checkingReferenceSample = false;
	}
	// Recorded samples are already verified. Observe this new physical input only
	// on the live timeline, with its original deadline and actual callback lateness.
	// No controller waiters can cause a guest context switch at this input cut.
	if (deferred) __CtrlVblank((int)(CoreTiming::GetTicks(currentMIPS) - deferred->ticks));
	return !__CtrlGetRollbackStats(history).failed;
}
bool __CtrlRetireRollbackHistory(const CtrlRollbackHistoryPtr &history, const CtrlRollbackMarkPtr &oldest, std::string *error) {
	std::lock_guard<std::mutex> guard(ctrlMutex);
	if (!CtrlRollbackValid(history, error)) return false;
	if (oldest && !CtrlRollbackMarkValid(history, oldest))
		return CtrlRollbackError(error, "Controller history retirement save point is no longer retained");
	return history->journal.DiscardBefore(oldest ? oldest->position : history->journal.Mark()) ||
		CtrlRollbackError(error, "Cannot retire controller history during replay");
}
bool __CtrlEndRollbackHistory(const CtrlRollbackHistoryPtr &history, std::string *error) {
	std::lock_guard<std::mutex> guard(ctrlMutex);
	// A failed recording can be closed without restoration; a replay cannot.
	if (!history || history != ctrlRollback || history->closed)
		return CtrlRollbackError(error, "Controller history to close is absent or already closed");
	if (!Core_IsCPUOwnerThread(history->owner))
		return CtrlRollbackError(error, "Controller history belongs to another CPU thread");
	if (history->journal.IsReplaying())
		return CtrlRollbackError(error, "Cannot close controller history before recovering a replayed head");
	history->closed = true;
	ctrlRollback.reset();
	return true;
}
bool __CtrlRecoverRollbackHistory(const CtrlRollbackHistoryPtr &history, std::string *error) {
	std::lock_guard<std::mutex> guard(ctrlMutex);
	if (!history || history != ctrlRollback || history->closed || !Core_IsCPUOwnerThread(history->owner))
		return CtrlRollbackError(error, "Controller recovery history is no longer owned");
	history->journal.AbortReplay();
	history->closed = true;
	ctrlRollback.reset();
	return true;
}
CtrlRollbackStats __CtrlGetRollbackStats(const CtrlRollbackHistoryPtr &history) {
	std::lock_guard<std::mutex> guard(ctrlMutex);
	// Keep the failed owner's positions and reason available for the failure
	// report. Valid() rejects failed journals and used to erase this evidence.
	if (!history || history != ctrlRollback || history->closed || !Core_IsCPUOwnerThread(history->owner)) return {};
	if (!history->failed) CtrlRollbackValid(history, nullptr);
	const auto position = history->journal.Mark().index;
	const bool replaying = history->journal.IsReplaying();
	const auto *next = history->failed ? nullptr : history->journal.NextReplayRequest();
	return {position, history->end, history->replayed, replaying, history->failed,
		history->lastReplayedSamplePosition, history->lastReplayedSampleTicks,
		replaying && history->lastReplayedSampleValid && position == history->lastReplayedSamplePosition,
		CtrlRollbackTailMatches(*history), history->failureReason, next ? next->ticks : 0, next != nullptr};
}
static void CtrlCloseRollbackHistory() {
	if (ctrlRollback) ctrlRollback->closed = true;
	ctrlRollback.reset();
}

static bool __CtrlUpdateLatch(int cyclesLate)
{
	std::lock_guard<std::mutex> guard(ctrlMutex);
	u64 t = CoreTiming::GetGlobalTimeUs();

	u32 buttons = ctrlCurrent.buttons | ctrlTappedButtons;
	if (emuRapidFire && emuRapidFireToggle)
		buttons &= CTRL_EMU_RAPIDFIRE_MASK;

	CtrlData sample = ctrlCurrent;
	if (ctrlRollback) {
		// Never apply replay to ctrlCurrent: new physical input belongs to the live head.
		sample.buttons = buttons;
		sample.frame = (u32)t;
		// Match the scheduled sampling event, not CPU instruction overshoot.
		// The recorded guest timestamp is part of the selected sample.
		const CtrlRollbackRequest request{CoreTiming::GetTicks(currentMIPS) - cyclesLate, CoreTiming::GetClockFrequencyHz(), ctrlCycle, analogEnabled};
		if (!CtrlRollbackValid(ctrlRollback, nullptr)) { Core_Stop(); return false; }
		const auto status = ctrlRollback->journal.Call(request, &sample, [&]() noexcept { return sample; });
		if (status == CtrlRollbackHistory::Journal::Status::Live) {
			ctrlTappedButtons = 0;  // Delivered in this recorded sample.
			ctrlRollback->end = ctrlRollback->journal.Mark().index;
			ctrlRollback->lastRecordedSampleTicks = request.ticks;
		} else if (status == CtrlRollbackHistory::Journal::Status::Replayed) {
			++ctrlRollback->replayed;
			ctrlRollback->lastReplayedSamplePosition = ctrlRollback->journal.Mark().index;
			ctrlRollback->lastReplayedSampleTicks = request.ticks;
			ctrlRollback->lastReplayedSampleValid = true;
		} else {
			// An event strictly beyond the captured head is outside recorded input.
			// Retain its deadline, not a guessed sample, until verified live handoff.
			const auto &head = ctrlRollback->replayHead;
			const bool atHead = ctrlRollback->futureSampleArmed && ctrlRollback->headReady && ctrlRollback->headReady();
			const bool beforeHead = !ctrlRollback->futureSampleArmed && ctrlRollback->headReady && !ctrlRollback->checkingReferenceSample;
			if (status == CtrlRollbackHistory::Journal::Status::Exhausted && (atHead || beforeHead) &&
				!ctrlRollback->deferredSample && head.ticks && request.ticks > head.ticks &&
				request.ticks - head.ticks <= (u64)usToCycles(CTRL_ROLLBACK_FUTURE_SAMPLE_US) && ctrlCycle == 0 && waitingThreads.empty() &&
				request.clockHz == head.clockHz && request.cycle == head.cycle && request.analog == head.analog &&
				(!ctrlRollback->checkingReferenceSample || (ctrlRollback->referenceSample && *ctrlRollback->referenceSample == request))) {
				ctrlRollback->deferredSample = request;
				INFO_LOG(Log::sceCtrl, "Deferred future controller event ticks=%llu head=%llu reference=%d", request.ticks, head.ticks, ctrlRollback->checkingReferenceSample);
				return false;
			}
			ctrlRollback->failed = true;
			ctrlRollback->failureReason = status == CtrlRollbackHistory::Journal::Status::Full ?
				"Controller sample history is full while retaining a rollback checkpoint" :
				status == CtrlRollbackHistory::Journal::Status::Exhausted ?
				"Controller replay exhausted its recorded samples before a verified handoff" :
				"Controller replay sample differs from its recorded request";
			const auto *expected = ctrlRollback->journal.NextReplayRequest();
			ERROR_LOG(Log::sceCtrl, "Rollback controller sample status=%d position=%llu end=%llu scheduledTicks=%llu/%llu clock=%d/%d cycle=%d/%d analog=%d/%d",
				(int)status, ctrlRollback->journal.Mark().index, ctrlRollback->end, request.ticks, expected ? expected->ticks : 0,
				request.clockHz, expected ? expected->clockHz : 0, request.cycle, expected ? expected->cycle : -1, request.analog, expected ? expected->analog : -1);
			ERROR_LOG(Log::sceCtrl, "Rollback sample boundary pc=%08x ra=%08x downcount=%d ticks=%llu lastRecordedScheduledTicks=%llu",
				currentMIPS->pc, currentMIPS->r[MIPS_REG_RA], currentMIPS->downcount,
				CoreTiming::GetTicks(currentMIPS), ctrlRollback->lastRecordedSampleTicks);
			ERROR_LOG(Log::sceCtrl, "Rollback future head=%llu armed=%d deferred=%d reference=%d waiters=%u",
				head.ticks, ctrlRollback->futureSampleArmed, ctrlRollback->deferredSample.has_value(),
				ctrlRollback->checkingReferenceSample, (u32)waitingThreads.size());
			Core_Stop();
			return false;
		}
		buttons = sample.buttons;
	} else {
		ctrlTappedButtons = 0;
		ReplayApplyCtrl(buttons, ctrlCurrent.analog, t);
		sample = ctrlCurrent;
	}

	// Copy in the selected physical or retained data to the guest buffer.
	ctrlBufs[ctrlBuf] = sample;

	if (PSP_CoreParameter().compat.flags().DaxterRotatedAnalogStick) {
		// For some reason, Daxter rotates the analog input. See #17015
		float angle = (15.0f / 360.0f) * (2.0f * M_PI);
		float cosAngle = cosf(angle);
		float sinAngle = sinf(angle);
		float x = ctrlBufs[ctrlBuf].analog[0][0] - 128;
		float y = ctrlBufs[ctrlBuf].analog[0][1] - 128;
		float rX = x * cosAngle - y * sinAngle;
		float rY = x * sinAngle + y * cosAngle;
		ctrlBufs[ctrlBuf].analog[0][0] = (u8)Clamp(rX + 128, 0.0f, 255.0f);
		ctrlBufs[ctrlBuf].analog[0][1] = (u8)Clamp(rY + 128, 0.0f, 255.0f);
	}

	ctrlBufs[ctrlBuf].buttons = buttons;

	u32 changed = buttons ^ ctrlOldButtons;
	latch.btnMake |= buttons & changed;
	latch.btnBreak |= ctrlOldButtons & changed;
	latch.btnPress |= buttons;
	latch.btnRelease |= ~buttons;
	dialogBtnMake |= buttons & changed;
	ctrlLatchBufs++;

	ctrlOldButtons = buttons;

	ctrlBufs[ctrlBuf].frame = ctrlRollback ? sample.frame : (u32)t;
	if (!analogEnabled)
		memset(ctrlBufs[ctrlBuf].analog, CTRL_ANALOG_CENTER, sizeof(ctrlBufs[ctrlBuf].analog));

	ctrlBuf = (ctrlBuf + 1) % NUM_CTRL_BUFFERS;

	// If we wrapped around, push the read head forward.
	// TODO: Is this right?
	if (ctrlBufRead == ctrlBuf)
		ctrlBufRead = (ctrlBufRead + 1) % NUM_CTRL_BUFFERS;
	return true;
}

static int __CtrlResetLatch()
{
	int oldBufs = ctrlLatchBufs;
	memset(&latch, 0, sizeof(CtrlLatch));
	ctrlLatchBufs = 0;
	return oldBufs;
}

u32 __CtrlPeekButtons()
{
	std::lock_guard<std::mutex> guard(ctrlMutex);

	return ctrlCurrent.buttons;
}

u32 __CtrlPeekButtonsVisual()
{
	std::lock_guard<std::mutex> guard(ctrlMutex);
	u32 buttons = ctrlCurrent.buttons;

	if (emuRapidFire && emuRapidFireToggle)
		buttons &= CTRL_EMU_RAPIDFIRE_MASK;
	return buttons;
}

void __CtrlPeekAnalog(int stick, float *x, float *y)
{
	std::lock_guard<std::mutex> guard(ctrlMutex);

	*x = (ctrlCurrent.analog[stick][CTRL_ANALOG_X] - 127.5f) / 127.5f;
	*y = -(ctrlCurrent.analog[stick][CTRL_ANALOG_Y] - 127.5f) / 127.5f;
}


u32 __CtrlReadLatch()
{
	u32 ret = dialogBtnMake;
	dialogBtnMake = 0;
	return ret;
}

// Presses held for a number of vblank samples (the debugger's input.buttons.press). Counted down on
// the emulator thread at each vblank, so how long a press lasts doesn't depend on how fast the
// emulator runs. Guarded by ctrlMutex; not saved.
struct TimedPress {
	int id;
	u32 buttons;
	int samplesLeft;
};
static std::vector<TimedPress> timedPresses;
static int nextTimedPressId = 1;

int __CtrlPressFor(u32 buttons, int vblanks) {
	std::lock_guard<std::mutex> guard(ctrlMutex);
	buttons &= CTRL_MASK_USER;
	ctrlCurrent.buttons |= buttons;
	const int id = nextTimedPressId++;
	timedPresses.push_back(TimedPress{ id, buttons, std::max(vblanks, 1) });
	return id;
}

bool __CtrlPressActive(int id) {
	std::lock_guard<std::mutex> guard(ctrlMutex);
	for (const TimedPress &press : timedPresses) {
		if (press.id == id) {
			return true;
		}
	}
	return false;
}

// After the vblank's sample, so a press of N vblanks is seen by N samples.
static void __CtrlUpdateTimedPresses() {
	std::lock_guard<std::mutex> guard(ctrlMutex);
	if ((ctrlRollback && ctrlRollback->journal.IsReplaying()) || timedPresses.empty()) {
		return;
	}
	u32 released = 0;
	for (TimedPress &press : timedPresses) {
		if (--press.samplesLeft <= 0) {
			released |= press.buttons;
		}
	}
	timedPresses.erase(std::remove_if(timedPresses.begin(), timedPresses.end(), [](const TimedPress &press) {
		return press.samplesLeft <= 0;
	}), timedPresses.end());
	// Unless another press still holds them.
	for (const TimedPress &press : timedPresses) {
		released &= ~press.buttons;
	}
	ctrlCurrent.buttons &= ~released;
}

void __CtrlUpdateButtons(u32 bitsToSet, u32 bitsToClear)
{
	bitsToClear &= CTRL_MASK_USER;
	bitsToSet &= CTRL_MASK_USER;

	std::lock_guard<std::mutex> guard(ctrlMutex);
	// There's no atomic operation for this, so mutex it is.
	ctrlCurrent.buttons = (ctrlCurrent.buttons & ~bitsToClear) | bitsToSet;
	ctrlTappedButtons |= bitsToSet;
}

void __CtrlSetAnalogXY(int stick, float x, float y)
{
	u8 scaledX = clamp_u8((int)ceilf(x * 127.5f + 127.5f));
	// TODO: We might have too many negations of Y...
	u8 scaledY = clamp_u8((int)ceilf(-y * 127.5f + 127.5f));

	std::lock_guard<std::mutex> guard(ctrlMutex);
	ctrlCurrent.analog[stick][CTRL_ANALOG_X] = scaledX;
	ctrlCurrent.analog[stick][CTRL_ANALOG_Y] = scaledY;
}

// not making XY to use these due to mutex guard usage
void __CtrlSetAnalogX(int stick, float x) {
	u8 scaledX = clamp_u8((int)ceilf(x * 127.5f + 127.5f));
	std::lock_guard<std::mutex> guard(ctrlMutex);
	ctrlCurrent.analog[stick][CTRL_ANALOG_X] = scaledX;
}

void __CtrlSetAnalogY(int stick, float y) {
	u8 scaledY = clamp_u8((int)ceilf(-y * 127.5f + 127.5f));
	std::lock_guard<std::mutex> guard(ctrlMutex);
	ctrlCurrent.analog[stick][CTRL_ANALOG_Y] = scaledY;
}

void __CtrlSetRapidFire(bool state, int interval) {
	std::lock_guard<std::mutex> guard(ctrlMutex);
	emuRapidFire = state;
	emuRapidFireToggle = true;
	emuRapidFireInterval = interval;
}

bool __CtrlGetRapidFire()
{
	std::lock_guard<std::mutex> guard(ctrlMutex);
	return emuRapidFire;
}

static int __CtrlReadSingleBuffer(PSPPointer<CtrlData> data, bool negative)
{
	if (data.IsValid())
	{
		*data = ctrlBufs[ctrlBufRead];
		ctrlBufRead = (ctrlBufRead + 1) % NUM_CTRL_BUFFERS;

		// Mask out buttons games aren't allowed to see.
		data->buttons &= CTRL_MASK_USER;
		if (negative)
			data->buttons = ~data->buttons;

		return 1;
	}

	return 0;
}

static int __CtrlReadBuffer(u32 ctrlDataPtr, u32 nBufs, bool negative, bool peek)
{
	if (nBufs > NUM_CTRL_BUFFERS)
		return SCE_KERNEL_ERROR_INVALID_SIZE;

	if (!peek && !__KernelIsDispatchEnabled())
		return SCE_KERNEL_ERROR_CAN_NOT_WAIT;
	if (!peek && __IsInInterrupt())
		return SCE_KERNEL_ERROR_ILLEGAL_CONTEXT;

	u32 resetRead = ctrlBufRead;

	u32 availBufs;
	// Peeks always work, they just go go from now X buffers.
	if (peek)
		availBufs = nBufs;
	else
	{
		availBufs = (ctrlBuf - ctrlBufRead + NUM_CTRL_BUFFERS) % NUM_CTRL_BUFFERS;
		if (availBufs > nBufs)
			availBufs = nBufs;
	}
	ctrlBufRead = (ctrlBuf - availBufs + NUM_CTRL_BUFFERS) % NUM_CTRL_BUFFERS;

	int done = 0;
	auto data = PSPPointer<CtrlData>::Create(ctrlDataPtr);
	for (u32 i = 0; i < availBufs; ++i)
		done += __CtrlReadSingleBuffer(data++, negative);

	if (peek)
		ctrlBufRead = resetRead;

	return done;
}

static void __CtrlDoSample(int cyclesLate)
{
	// This samples the ctrl data into the buffers and updates the latch.
	if (!__CtrlUpdateLatch(cyclesLate)) return;

	// Wake up a single thread that was waiting for the buffer.
retry:
	if (!waitingThreads.empty() && ctrlBuf != ctrlBufRead)
	{
		SceUID threadID = waitingThreads[0];
		waitingThreads.erase(waitingThreads.begin());

		u32 error;
		SceUID wVal = __KernelGetWaitID(threadID, WAITTYPE_CTRL, error);
		// Make sure it didn't get woken or something.
		if (wVal == 0)
			goto retry;

		PSPPointer<CtrlData> ctrlDataPtr;
		ctrlDataPtr = __KernelGetWaitValue(threadID, error);
		int retVal = __CtrlReadSingleBuffer(ctrlDataPtr, wVal == CTRL_WAIT_NEGATIVE);
		__KernelResumeThreadFromWait(threadID, retVal);
		__KernelReSchedule("ctrl buffers updated");
	}
}

void __CtrlVblank(int cyclesLate) {
	{
		std::lock_guard<std::mutex> guard(ctrlMutex);
		if (!ctrlRollback || !ctrlRollback->journal.IsReplaying()) {
			emuRapidFireFrames++;
			if (emuRapidFireFrames >= emuRapidFireInterval) {
				emuRapidFireFrames = 0;
				emuRapidFireToggle = !emuRapidFireToggle;
			}

			// Host effects advance only on the live timeline.
			leftVibration *= (float)vibrationLeftDropout / 256.0f;
			rightVibration *= (float)vibrationRightDropout / 256.0f;
			// Latency measurement: when this frame took its live input.
			g_frameTiming.NoteInputSample(time_now_d());
		}
	}

	// This always runs, so make sure we're in vblank mode.
	if (ctrlCycle == 0)
		__CtrlDoSample(cyclesLate);
	__CtrlUpdateTimedPresses();
}

static void __CtrlTimerUpdate(u64 userdata, int cyclesLate)
{
	// This only runs in timer mode (ctrlCycle > 0.)
	_dbg_assert_msg_(ctrlCycle > 0, "Ctrl: sampling cycle should be > 0");

	CoreTiming::ScheduleEvent(usToCycles(ctrlCycle) - cyclesLate, ctrlTimer, 0);

	__CtrlDoSample(cyclesLate);
}

void __CtrlInit() {
	ctrlTimer = CoreTiming::RegisterEvent("CtrlSampleTimer", __CtrlTimerUpdate);

	ctrlIdleReset = -1;
	ctrlIdleBack = -1;
	ctrlCycle = 0;

	std::lock_guard<std::mutex> guard(ctrlMutex);

	CtrlCloseRollbackHistory();
	ctrlInitialized = true;
	ctrlBuf = 1;
	ctrlBufRead = 0;
	ctrlOldButtons = 0;
	ctrlLatchBufs = 0;
	dialogBtnMake = 0;
	ctrlTappedButtons = 0;

	memset(&latch, 0, sizeof(latch));
	// Start with everything released.
	latch.btnRelease = 0xffffffff;

	memset(&ctrlCurrent, 0, sizeof(ctrlCurrent));
	memset(ctrlCurrent.analog, CTRL_ANALOG_CENTER, sizeof(ctrlCurrent.analog));
	analogEnabled = false;

	for (u32 i = 0; i < NUM_CTRL_BUFFERS; i++)
		memcpy(&ctrlBufs[i], &ctrlCurrent, sizeof(CtrlData));
}

void __CtrlDoState(PointerWrap &p)
{
	std::lock_guard<std::mutex> guard(ctrlMutex);

	auto s = p.Section("sceCtrl", 1, 3);
	if (!s)
		return;

	Do(p, analogEnabled);
	Do(p, ctrlLatchBufs);
	Do(p, ctrlOldButtons);

	p.DoVoid(ctrlBufs, sizeof(ctrlBufs));
	if (s <= 2) {
		CtrlData dummy = {0};
		Do(p, dummy);
	}
	Do(p, ctrlBuf);
	Do(p, ctrlBufRead);
	Do(p, latch);
	if (s == 1) {
		dialogBtnMake = 0;
	} else {
		Do(p, dialogBtnMake);
	}

	Do(p, ctrlIdleReset);
	Do(p, ctrlIdleBack);

	Do(p, ctrlCycle);

	SceUID dv = 0;
	Do(p, waitingThreads, dv);

	Do(p, ctrlTimer);
	CoreTiming::RestoreRegisterEvent(ctrlTimer, "CtrlSampleTimer", __CtrlTimerUpdate);
}

void __CtrlShutdown()
{
	waitingThreads.clear();
	std::lock_guard<std::mutex> guard(ctrlMutex);
	timedPresses.clear();
	CtrlCloseRollbackHistory();
	ctrlInitialized = false;
}

static u32 sceCtrlSetSamplingCycle(u32 cycle)
{
	if ((cycle > 0 && cycle < 5555) || cycle > 20000) {
		return hleLogWarning(Log::sceCtrl, SCE_KERNEL_ERROR_INVALID_VALUE);
	}

	u32 prev = ctrlCycle;
	ctrlCycle = cycle;

	if (prev > 0)
		CoreTiming::UnscheduleEvent(ctrlTimer, 0);
	if (cycle > 0)
		CoreTiming::ScheduleEvent(usToCycles(ctrlCycle), ctrlTimer, 0);

	return hleLogDebug(Log::sceCtrl, prev);
}

static int sceCtrlGetSamplingCycle(u32 cyclePtr)
{
	if (Memory::IsValidAddress(cyclePtr))
		Memory::WriteUnchecked_U32(ctrlCycle, cyclePtr);
	return hleLogDebug(Log::sceCtrl, 0);
}

static u32 sceCtrlSetSamplingMode(u32 mode)
{
	u32 retVal = 0;
	if (mode > 1)
		return hleLogError(Log::sceCtrl, SCE_KERNEL_ERROR_INVALID_MODE);

	retVal = analogEnabled == true ? CTRL_MODE_ANALOG : CTRL_MODE_DIGITAL;
	analogEnabled = mode == CTRL_MODE_ANALOG ? true : false;
	return hleLogDebug(Log::sceCtrl, retVal);
}

static int sceCtrlGetSamplingMode(u32 modePtr)
{
	u32 retVal = analogEnabled == true ? CTRL_MODE_ANALOG : CTRL_MODE_DIGITAL;

	if (Memory::IsValidAddress(modePtr))
		Memory::WriteUnchecked_U32(retVal, modePtr);

	return hleLogDebug(Log::sceCtrl, 0);
}

static int sceCtrlSetIdleCancelThreshold(int idleReset, int idleBack)
{
	if (idleReset < -1 || idleBack < -1 || idleReset > 128 || idleBack > 128)
		return hleLogError(Log::sceCtrl, SCE_KERNEL_ERROR_INVALID_VALUE);

	ctrlIdleReset = idleReset;
	ctrlIdleBack = idleBack;
	return hleLogDebug(Log::sceCtrl, 0);
}

static int sceCtrlGetIdleCancelThreshold(u32 idleResetPtr, u32 idleBackPtr)
{
	if (idleResetPtr && !Memory::IsValid4AlignedAddress(idleResetPtr))
		return hleLogError(Log::sceCtrl, SCE_KERNEL_ERROR_PRIV_REQUIRED);
	if (idleBackPtr && !Memory::IsValid4AlignedAddress(idleBackPtr))
		return hleLogError(Log::sceCtrl, SCE_KERNEL_ERROR_PRIV_REQUIRED);

	if (idleResetPtr)
		Memory::WriteUnchecked_U32(ctrlIdleReset, idleResetPtr);
	if (idleBackPtr)
		Memory::WriteUnchecked_U32(ctrlIdleBack, idleBackPtr);

	return hleLogDebug(Log::sceCtrl, 0);
}

int sceCtrlReadBufferPositive(u32 ctrlDataPtr, u32 nBufs)
{
	int done = __CtrlReadBuffer(ctrlDataPtr, nBufs, false, false);
	hleEatCycles(330);
	if (done != 0) {
		return hleLogDebug(Log::sceCtrl, done);
	} else {
		waitingThreads.push_back(__KernelGetCurThread());
		__KernelWaitCurThread(WAITTYPE_CTRL, CTRL_WAIT_POSITIVE, ctrlDataPtr, 0, false, "ctrl buffer waited");
		return hleLogDebug(Log::sceCtrl, done, "waiting");
	}
}

static int sceCtrlReadBufferNegative(u32 ctrlDataPtr, u32 nBufs)
{
	int done = __CtrlReadBuffer(ctrlDataPtr, nBufs, true, false);
	hleEatCycles(330);
	if (done != 0) {
		return hleLogDebug(Log::sceCtrl, done);
	}
	else
	{
		waitingThreads.push_back(__KernelGetCurThread());
		__KernelWaitCurThread(WAITTYPE_CTRL, CTRL_WAIT_NEGATIVE, ctrlDataPtr, 0, false, "ctrl buffer waited");
		return hleLogDebug(Log::sceCtrl, done, "waiting");
	}
}

static int sceCtrlPeekBufferPositive(u32 ctrlDataPtr, u32 nBufs)
{
	int done = __CtrlReadBuffer(ctrlDataPtr, nBufs, false, true);
	// Some homebrew call this in a tight loop - so VERBOSE it is.
	hleEatCycles(330);
	return hleLogVerbose(Log::sceCtrl, done);
}

static int sceCtrlPeekBufferNegative(u32 ctrlDataPtr, u32 nBufs)
{
	int done = __CtrlReadBuffer(ctrlDataPtr, nBufs, true, true);
	// Some homebrew call this in a tight loop - so VERBOSE it is.
	hleEatCycles(330);
	return hleLogVerbose(Log::sceCtrl, done);
}

static void __CtrlWriteUserLatch(CtrlLatch *userLatch, int bufs) {
	*userLatch = latch;
	userLatch->btnBreak &= CTRL_MASK_USER;
	userLatch->btnMake &= CTRL_MASK_USER;
	userLatch->btnPress &= CTRL_MASK_USER;
	if (bufs > 0) {
		userLatch->btnRelease |= ~CTRL_MASK_USER;
	}
}

static u32 sceCtrlPeekLatch(u32 latchDataPtr) {
	auto userLatch = PSPPointer<CtrlLatch>::Create(latchDataPtr);
	if (userLatch.IsValid()) {
		__CtrlWriteUserLatch(userLatch, ctrlLatchBufs);
	}
	return hleLogDebug(Log::sceCtrl, ctrlLatchBufs);
}

static u32 sceCtrlReadLatch(u32 latchDataPtr) {
	auto userLatch = PSPPointer<CtrlLatch>::Create(latchDataPtr);
	if (userLatch.IsValid()) {
		__CtrlWriteUserLatch(userLatch, ctrlLatchBufs);
	}
	return hleLogDebug(Log::sceCtrl, __CtrlResetLatch());
}

static const HLEFunction sceCtrl[] =
{
	{0X3E65A0EA, nullptr,                                  "sceCtrlInit",                      '?', ""  }, //(int unknown), init with 0
	{0X1F4011E6, &WrapU_U<sceCtrlSetSamplingMode>,         "sceCtrlSetSamplingMode",           'x', "x" },
	{0X6A2774F3, &WrapU_U<sceCtrlSetSamplingCycle>,        "sceCtrlSetSamplingCycle",          'x', "x" },
	{0X02BAAD91, &WrapI_U<sceCtrlGetSamplingCycle>,        "sceCtrlGetSamplingCycle",          'i', "x" },
	{0XDA6B76A1, &WrapI_U<sceCtrlGetSamplingMode>,         "sceCtrlGetSamplingMode",           'i', "x" },
	{0X1F803938, &WrapI_UU<sceCtrlReadBufferPositive>,     "sceCtrlReadBufferPositive",        'i', "xx"},
	{0X3A622550, &WrapI_UU<sceCtrlPeekBufferPositive>,     "sceCtrlPeekBufferPositive",        'i', "xx"},
	{0XC152080A, &WrapI_UU<sceCtrlPeekBufferNegative>,     "sceCtrlPeekBufferNegative",        'i', "xx"},
	{0X60B81F86, &WrapI_UU<sceCtrlReadBufferNegative>,     "sceCtrlReadBufferNegative",        'i', "xx"},
	{0XB1D0E5CD, &WrapU_U<sceCtrlPeekLatch>,               "sceCtrlPeekLatch",                 'i', "x" },
	{0X0B588501, &WrapU_U<sceCtrlReadLatch>,               "sceCtrlReadLatch",                 'i', "x" },
	{0X348D99D4, nullptr,                                  "sceCtrlSetSuspendingExtraSamples", '?', ""  },
	{0XAF5960F3, nullptr,                                  "sceCtrlGetSuspendingExtraSamples", '?', ""  },
	{0XA68FD260, nullptr,                                  "sceCtrlClearRapidFire",            '?', ""  },
	{0X6841BE1A, nullptr,                                  "sceCtrlSetRapidFire",              '?', ""  },
	{0XA7144800, &WrapI_II<sceCtrlSetIdleCancelThreshold>, "sceCtrlSetIdleCancelThreshold",    'i', "ii"},
	{0X687660FA, &WrapI_UU<sceCtrlGetIdleCancelThreshold>, "sceCtrlGetIdleCancelThreshold",    'i', "xx"},
	// The "2" variants take a port first: (int port, data, int count).
	{0X5A36B1C2, nullptr,                                  "sceCtrlPeekBufferPositive2",       '?', ""  },
	{0X239A6BA7, nullptr,                                  "sceCtrlPeekBufferNegative2",       '?', ""  },
	{0X1098030B, nullptr,                                  "sceCtrlReadBufferPositive2",       '?', ""  },
	{0X7C3675AB, nullptr,                                  "sceCtrlReadBufferNegative2",       '?', ""  },
	// sceCtrl_driver's NID for sceCtrlPeekBufferPositive in 3.71. Imported by NJEMU's SystemButtons.prx
	// kernel plugin, which picks it when sceKernelDevkitVersion() is 3.71 or newer (#8925).
	{0XC4AAD55F, &WrapI_UU<sceCtrlPeekBufferPositive>,     "sceCtrlPeekBufferPositive",        'i', "xx"},
};

void Register_sceCtrl()
{
	RegisterHLEModule("sceCtrl", ARRAY_SIZE(sceCtrl), sceCtrl);
}

void Register_sceCtrl_driver()
{
	RegisterHLEModule("sceCtrl_driver", ARRAY_SIZE(sceCtrl), sceCtrl);
}

u16 sceCtrlGetRightVibration() {
	std::lock_guard<std::mutex> guard(ctrlMutex);
	return hleNoLog(rightVibration);
}

u16 sceCtrlGetLeftVibration() {
	std::lock_guard<std::mutex> guard(ctrlMutex);
	return hleNoLog(leftVibration);
}

namespace SceCtrl {
	void SetRightVibration(u16 rVibration) {
		std::lock_guard<std::mutex> guard(ctrlMutex);
		if (!ctrlRollback || !ctrlRollback->journal.IsReplaying()) rightVibration = rVibration;
	}
	void SetLeftVibration(u16 lVibration) {
		std::lock_guard<std::mutex> guard(ctrlMutex);
		if (!ctrlRollback || !ctrlRollback->journal.IsReplaying()) leftVibration = lVibration;
	}
	void SetVibrationRightDropout(u8 vibrationRDropout) {
		std::lock_guard<std::mutex> guard(ctrlMutex);
		if (!ctrlRollback || !ctrlRollback->journal.IsReplaying()) vibrationRightDropout = vibrationRDropout;
	}
	void SetVibrationLeftDropout(u8 vibrationLDropout) {
		std::lock_guard<std::mutex> guard(ctrlMutex);
		if (!ctrlRollback || !ctrlRollback->journal.IsReplaying()) vibrationLeftDropout = vibrationLDropout;
	}
}
