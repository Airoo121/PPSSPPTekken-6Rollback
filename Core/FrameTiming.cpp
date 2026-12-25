// Frame timing
//
// A frame on the main thread should look a bit like this:
//
// 1. -- Wait for the right time to start the frame  (alternatively, see this is step 8).
// 2. Sample inputs (on some platforms, this is done continouously during step 3)
// 3. Run CPU
// 4. Submit GPU commands (there's no reason to ever wait before this).
// 5. -- Wait for the right time to present
// 6. Send Present command
// 7. Do other end-of-frame stuff
//
// To minimize latency, we should *maximize* 1 and *minimize* 5 (while still keeping some margin to soak up hitches).
// Additionally, if too many completed frames have been buffered up, we need a feedback mechanism, so we can temporarily
// artificially increase 1 in order to "catch the CPU up".
//
// There are some other things that can influence the frame timing:
// * Unthrottling. If vsync is off or the backend can change present mode dynamically, we can simply disable all waits during unthrottle.
// * Frame skipping. This gets complicated.
// * The game not actually asking for flips, like in static loading screens

#include <algorithm>
#include "ppsspp_config.h"
#include "Common/Profiler/Profiler.h"
#include "Common/Log.h"
#include "Common/System/Display.h"
#include "Common/TimeUtil.h"

#include "Core/RetroAchievements.h"
#include "Core/CoreParameter.h"
#include "Core/Core.h"
#include "Core/System.h"
#include "Core/Config.h"
#include "Core/HW/Display.h"
#include "Core/HLE/sceDisplay.h"
#include "Core/HLE/sceNet.h"
#include "Core/FrameTiming.h"
#include "Core/RollbackFastCores.h"
#include "Core/RollbackBuildInfo.h"
#include "Core/Tekken6RollbackSession.h"
#include "Common/Data/Format/JSONWriter.h"
#include "Common/File/FileUtil.h"
#include "Common/Thread/ThreadUtil.h"

FrameTiming g_frameTiming;
bool FrameTiming::testLiveRollback = false;

static bool IsLiveRollback() {
	return FrameTiming::testLiveRollback || (Tekken6Rollback::GetNetcodeStatus() == Tekken6Rollback::NetcodeStatus::RollbackActive &&
		!Tekken6Rollback::CoreExperimentReplaying());
}

constexpr double g_MaxSleepTime = 0.5;  // 500ms.

// Note: To avoid hang bugs, this has a maximum of 0.5 second wait time.
static inline void YieldCore() {
#if defined(__aarch64__) || defined(__arm__)
	__asm__ volatile("yield");
#endif
}

void WaitUntil(double now, double timestamp, const char *reason) {
#if 1
	// Use precise timing.
	const double seconds = std::min(timestamp - now, g_MaxSleepTime);
	if (seconds > 0.0 && RollbackFastCores::Awake()) {
		// A rollback match on a phone: stay awake for the end of the wait, so the
		// system keeps this core at full speed (see RollbackFastCores.h).
		const double until = now + seconds;
		sleep_precise(seconds - RollbackFastCores::AWAKE_SECONDS, reason);
		const double from = time_now_d();
		double at = from;
		while (at < until) { YieldCore(); at = time_now_d(); }
		RollbackFastCores::NoteAwake(at - from);
		return;
	}
	sleep_precise(seconds, reason);
#else

#if PPSSPP_PLATFORM(WINDOWS)
	// Old method. TODO: Should we make an option?
	while (time_now_d() < timestamp) {
		sleep_ms(1, reason); // Sleep for 1ms on this thread
	}
#else
	const double left = timestamp - now;
	if (left > 0.0 && left < g_MaxSleepTime) {
		usleep((long)(left * 1000000));
	}
#endif

#endif
}

void FrameTiming::DeferWaitUntil(double until, double *curTimePtr) {
	_dbg_assert_(until > 0.0);
	waitUntil_ = until;
	curTimePtr_ = curTimePtr;
}

// Ultra Low-Latency Mode (RollbackPSPTekken v1.0.5)
//
// The controller is sampled at the end of the emulated vblank, i.e. right at
// the start of a frame's emulation (step 2 above). Standard PPSSPP then sleeps
// in step 5, between submitting the finished frame and presenting it, so every
// frame carries the whole frame-limiter sleep between its input sample and its
// Present. This mode moves that same sleep to step 8 (after Present = before
// the next frame's step 1/2): frames keep the same deadlines and rate, the game
// sees the same per-frame inputs, but they are sampled later in real time and
// presented as soon as they are rendered. Touch input, which NativeFrame only
// handles at the start of a frame, also gets in right after the wait.
// Rollback is unaffected: replays take their inputs from the controller journal.
//
// A second version (2026-11-11) kept presenting at the deadline and started
// frames late by a learned work budget. It was smooth with steady demo work but
// bunched presents in a real rollback match (present interval p95 ~50 ms vs
// ~22 ms with this version), so it was reverted. Every host frame is traced
// (latency-trace.json) to study pacing in real matches.
void FrameTiming::PostSubmit(bool deferToAfterPresent) {
	submitTime_ = time_now_d();
	waitDeferredPastPresent_ = false;
	waitedBeforePresentMs_ = 0.0;
	cushionMs_ = 0.0;
	frameDeadline_ = waitUntil_;
	const bool liveRollback = IsLiveRollback();
	if (waitUntil_ == 0.0) {
		// Smooth catch-up after a rollback, on every device (RollbackCatchUp).
		const double target = liveRollback ? catchUp_.LateTarget(lateSeconds_) : 0.0;
		lateSeconds_ = 0.0;
		if (target > submitTime_) {
			WaitUntil(submitTime_, target, "rollback-catch-up");
			waitedBeforePresentMs_ = (time_now_d() - submitTime_) * 1000.0;
		}
		return;
	}
	if (deferToAfterPresent) {
		waitDeferredPastPresent_ = true;
		// v1.0.6 steady present (PresentCushion): a fast frame waits until its
		// start + the recent 90th percentile of work, never past its deadline.
		if (g_Config.bUltraLowLatencySteadyPresent && frameStart_ > 0.0) {
			// U3: in a live fight the hold also covers rollback-checkpoint frames
			// (98th percentile instead of 90th; still capped at 12 ms).
			cushionMs_ = liveRollback ? cushion_.Ms(0.98) : cushion_.Ms();
			double target = std::min(frameStart_ + cushionMs_ / 1000.0, waitUntil_ - 0.001);
			if (liveRollback) target = catchUp_.OnTimeTarget(target, waitUntil_);
			if (target > submitTime_) {
				WaitUntil(submitTime_, target, "ull-steady-present");
				waitedBeforePresentMs_ = (time_now_d() - submitTime_) * 1000.0;
			}
		}
		return;
	}
	WaitUntil(submitTime_, liveRollback ? catchUp_.OnTimeTarget(waitUntil_, waitUntil_) : waitUntil_, "post-submit");
	waitedBeforePresentMs_ = (time_now_d() - submitTime_) * 1000.0;
	if (curTimePtr_) {
		*curTimePtr_ = waitUntil_;
		curTimePtr_ = nullptr;
	}
	waitUntil_ = 0.0;
}

void FrameTiming::PostPresent() {
	const double presented = time_now_d();
	catchUp_.OnPresent(presented, IsLiveRollback());
	const bool lowLatency = waitDeferredPastPresent_;
	double waitedAfterMs = 0.0;
	if (waitDeferredPastPresent_ && waitUntil_ != 0.0) {
		WaitUntil(presented, waitUntil_, "post-present");
		waitedAfterMs = (time_now_d() - presented) * 1000.0;
		if (curTimePtr_) {
			*curTimePtr_ = waitUntil_;
			curTimePtr_ = nullptr;
		}
		waitUntil_ = 0.0;
	}
	const double sampled = firstSampleTime_.load();
	FrameTraceEntry e;
	e.present = presented;
	e.workMs = frameStart_ > 0.0 && submitTime_ >= frameStart_ ? (float)((submitTime_ - frameStart_) * 1000.0) : -1.0f;
	e.waitBeforeMs = (float)waitedBeforePresentMs_;
	e.waitAfterMs = (float)waitedAfterMs;
	e.deadlineStepMs = frameDeadline_ > 0.0 && lastTraceDeadline_ > 0.0 ? (float)((frameDeadline_ - lastTraceDeadline_) * 1000.0) : 0.0f;
	e.presentMinusDeadlineMs = frameDeadline_ > 0.0 ? (float)((presented - frameDeadline_) * 1000.0) : 0.0f;
	e.sampleToPresentMs = sampled > 0.0 ? (float)((presented - sampled) * 1000.0) : -1.0f;
	e.cushionMs = lowLatency ? (float)waitedBeforePresentMs_ : 0.0f;
	const int events = frameEvents_.exchange(0, std::memory_order_relaxed);
	const bool replaying = Tekken6Rollback::CoreExperimentReplaying();
	const bool polluted = replaying || ((events & (FRAME_CORRECTION | FRAME_CAPTURE | FRAME_WAIT | FRAME_THINNED)) != 0);
	lastWorkPolluted_.store(polluted, std::memory_order_relaxed);
	// Learn from paced frames only (fast-forward and catch-up frames have no deadline).
	// Correction, wait, and thinned frames are left out: they never fit a normal frame
	// and would push the steady-present hold to its cap for every frame.
	if (frameDeadline_ > 0.0 && e.workMs >= 0.0f && !(events & (FRAME_CORRECTION | FRAME_WAIT | FRAME_THINNED)))
		cushion_.Add(e.workMs);
	lastCushionMs_.store(lowLatency ? cushionMs_ : 0.0);
	// R11: Only record clean non-rollback-overhead work time for DevicePerfMonitor
	// so fast peers absorbing rollbacks from slow opponents are never demoted.
	if (!polluted && e.workMs > 0.0f && e.workMs < 100.0f)
		lastWorkMs_.store((double)e.workMs, std::memory_order_relaxed);
	e.flags = (frameDeadline_ > 0.0 ? 1 : 0) | (lowLatency ? 2 : 0) | (sampled > 0.0 ? 4 : 0) |
		(Tekken6Rollback::GetNetcodeStatus() == Tekken6Rollback::NetcodeStatus::RollbackActive ? 8 : 0) |
		(replaying ? 16 : 0) |
		events;
	if (frameDeadline_ > 0.0)
		lastTraceDeadline_ = frameDeadline_;
	trace_.push_back(e);
	while (trace_.size() > TRACE_FRAMES)
		trace_.pop_front();
	if (e.flags & (8 | FRAME_CORRECTION | FRAME_CAPTURE | FRAME_WAIT | FRAME_PACED)) {
		rollbackTrace_.push_back(e);
		while (rollbackTrace_.size() > ROLLBACK_TRACE_FRAMES)
			rollbackTrace_.pop_front();
		rollbackTraceDirty_ = true;
	}
	frameDeadline_ = 0.0;
	waitDeferredPastPresent_ = false;
	waitedBeforePresentMs_ = 0.0;
	frameStart_ = time_now_d();
	RecordPresent(presented, e.waitBeforeMs + waitedAfterMs, lowLatency ? e.cushionMs : 0.0);
}

void FrameTiming::NoteSkippedFrame() {
	// A non-presented frame (adaptive draw thinning or rollback replay) does not reach
	// PostPresent(). Reset frameStart_ right after DoFrameTiming() so the next presented
	// frame's workMs measures only that single frame instead of spanning 2-3 frames.
	frameEvents_.store(0, std::memory_order_relaxed);
	lastWorkPolluted_.store(true, std::memory_order_relaxed);
	firstSampleTime_.store(0.0);
	frameStart_ = time_now_d();
}

void FrameTiming::NoteInputSample(double now) {
	double expected = 0.0;
	// Keep the frame's first sample (games may sample more than once per frame).
	firstSampleTime_.compare_exchange_strong(expected, now);
}

void SummarizeMs(std::vector<float> &values, double *avg, double *p95, double *max) {
	*avg = *p95 = *max = 0.0;
	if (values.empty())
		return;
	std::sort(values.begin(), values.end());
	double sum = 0.0;
	for (float v : values)
		sum += v;
	*avg = sum / (double)values.size();
	size_t index = (size_t)((double)(values.size() - 1) * 0.95 + 0.5);
	*p95 = values[std::min(index, values.size() - 1)];
	*max = values.back();
}

void FrameTiming::RecordPresent(double now, double waitedMs, double cushionMs) {
	const double sampled = firstSampleTime_.exchange(0.0);
	if (sampled <= 0.0) {
		// A menu or UI frame: not a game frame, and it breaks the interval chain.
		lastGamePresent_ = 0.0;
		return;
	}
	const bool mode = g_Config.bUltraLowLatency;
	if (mode != windowMode_) {
		// The setting changed: start a fresh window so on/off never mix.
		sampleToPresent_.clear(); presentInterval_.clear(); waits_.clear(); cushions_.clear();
		windowMode_ = mode;
	}
	const double latencyMs = (now - sampled) * 1000.0;
	if (latencyMs >= 0.0 && latencyMs < 1000.0) {
		sampleToPresent_.push_back((float)latencyMs);
		lastSampleToPresentMs_.store(latencyMs);
	}
	if (lastGamePresent_ > 0.0) {
		const double intervalMs = (now - lastGamePresent_) * 1000.0;
		if (intervalMs > 0.0 && intervalMs < 1000.0)
			presentInterval_.push_back((float)intervalMs);
	}
	lastGamePresent_ = now;
	waits_.push_back((float)std::max(0.0, waitedMs));
	cushions_.push_back((float)std::max(0.0, cushionMs));
	if (sampleToPresent_.size() >= LATENCY_WINDOW_FRAMES)
		FinishWindow();
}

void FrameTiming::FinishWindow() {
	LatencySummary summary;
	summary.frames = (uint32_t)sampleToPresent_.size();
	summary.ultraLowLatency = windowMode_;
	SummarizeMs(sampleToPresent_, &summary.sampleToPresentAvgMs, &summary.sampleToPresentP95Ms, &summary.sampleToPresentMaxMs);
	SummarizeMs(presentInterval_, &summary.presentIntervalAvgMs, &summary.presentIntervalP95Ms, &summary.presentIntervalMaxMs);
	double waitP95 = 0.0, waitMax = 0.0;
	SummarizeMs(waits_, &summary.waitAvgMs, &waitP95, &waitMax);
	SummarizeMs(cushions_, &summary.cushionAvgMs, &waitP95, &waitMax);
	sampleToPresent_.clear(); presentInterval_.clear(); waits_.clear(); cushions_.clear();

	std::deque<LatencySummary> history;
	{
		std::lock_guard<std::mutex> guard(summaryMutex_);
		lastSummary_ = summary;
		history_.push_back(summary);
		while (history_.size() > 60)
			history_.pop_front();
		history = history_;
	}
	NOTICE_LOG(Log::System, "Latency (%s, %u frames): input sample->present avg %.2f ms p95 %.2f ms max %.2f ms; "
		"frame interval avg %.2f ms p95 %.2f ms max %.2f ms; limiter wait avg %.2f ms; steady-present hold avg %.2f ms",
		summary.ultraLowLatency ? "Ultra Low-Latency" : "standard", summary.frames,
		summary.sampleToPresentAvgMs, summary.sampleToPresentP95Ms, summary.sampleToPresentMaxMs,
		summary.presentIntervalAvgMs, summary.presentIntervalP95Ms, summary.presentIntervalMaxMs, summary.waitAvgMs, summary.cushionAvgMs);

	// Defer file writes while an active rollback fight is running, and use a single
	// persistent LatencyWriter thread so pre-round DevicePerfMonitor is never polluted
	// by thread join/spawn stalls.
	if (Tekken6Rollback::GetNetcodeStatus() == Tekken6Rollback::NetcodeStatus::RollbackActive) return;
	if (latencyWriterBusy_.load(std::memory_order_relaxed)) return;
	std::deque<FrameTraceEntry> trace = trace_;
	std::deque<FrameTraceEntry> rollbackTrace;
	const bool writeRollback = rollbackTraceDirty_;
	if (writeRollback) {
		rollbackTraceDirty_ = false;
		rollbackTrace = rollbackTrace_;
	}
	{
		std::lock_guard<std::mutex> lock(latencyWriterMutex_);
		if (!latencyWriter_.joinable() && !latencyWriterStop_) {
			try {
				latencyWriter_ = std::thread([this]() {
					SetCurrentThreadName("LatencyWriter");
					try {
						AndroidJNIThreadContext jni;
						for (;;) {
							LatencyWriteJob job;
							{
								std::unique_lock<std::mutex> wlock(latencyWriterMutex_);
								latencyWriterCv_.wait(wlock, [this]() { return latencyWriterStop_ || latencyJobPending_; });
								if (latencyWriterStop_ && !latencyJobPending_) break;
								job = std::move(latencyPendingJob_);
								latencyJobPending_ = false;
							}
							latencyWriterBusy_.store(true, std::memory_order_relaxed);
							try {
								WriteLatencyFiles(job.history, job.trace, job.rollbackTrace, job.writeRollback);
							} catch (...) {}
							latencyWriterBusy_.store(false, std::memory_order_relaxed);
						}
					} catch (...) {
						latencyWriterBusy_.store(false, std::memory_order_relaxed);
					}
				});
			} catch (...) {
				return;
			}
		}
		latencyPendingJob_ = {std::move(history), std::move(trace), std::move(rollbackTrace), writeRollback};
		latencyJobPending_ = true;
	}
	latencyWriterCv_.notify_one();
}

FrameTiming::~FrameTiming() {
	{
		std::lock_guard<std::mutex> lock(latencyWriterMutex_);
		latencyWriterStop_ = true;
	}
	latencyWriterCv_.notify_one();
	if (latencyWriter_.joinable()) latencyWriter_.join();
}

void FrameTiming::WriteLatencyFiles(const std::deque<LatencySummary> &history, const std::deque<FrameTraceEntry> &trace,
	const std::deque<FrameTraceEntry> &rollbackTrace, bool writeRollback) {
	// Kept on the memory stick so on/off sessions can be compared later.
	json::JsonWriter j;
	j.begin();
	j.writeString("app", ROLLBACK_APP_NAME " " ROLLBACK_APP_VERSION);
	j.writeString("note", "Host time from the first live PSP controller sample of a frame to its Present call, "
		"and the interval between game-frame Presents. Each window is " "600 presented game frames.");
	j.pushArray("windows");
	for (const auto &w : history) {
		j.pushDict();
		j.writeBool("ultraLowLatency", w.ultraLowLatency);
		j.writeUint("frames", w.frames);
		j.writeFloat("sampleToPresentAvgMs", w.sampleToPresentAvgMs);
		j.writeFloat("sampleToPresentP95Ms", w.sampleToPresentP95Ms);
		j.writeFloat("sampleToPresentMaxMs", w.sampleToPresentMaxMs);
		j.writeFloat("presentIntervalAvgMs", w.presentIntervalAvgMs);
		j.writeFloat("presentIntervalP95Ms", w.presentIntervalP95Ms);
		j.writeFloat("presentIntervalMaxMs", w.presentIntervalMaxMs);
		j.writeFloat("limiterWaitAvgMs", w.waitAvgMs);
		j.writeFloat("steadyPresentHoldAvgMs", w.cushionAvgMs);
		j.pop();
	}
	j.pop();
	j.end();
	File::WriteStringToFile(true, j.str(), GetSysDirectory(DIRECTORY_SYSTEM) / "latency-stats.json");

	// Per host frame, the last TRACE_FRAMES frames: where the time went.
	json::JsonWriter t;
	t.begin();
	t.writeString("app", ROLLBACK_APP_NAME " " ROLLBACK_APP_VERSION);
	static const char *const columns = "presentMs (since first entry), workMs (frame start->submit), waitBeforePresentMs, waitAfterPresentMs, "
		"deadlineStepMs, presentMinusDeadlineMs, sampleToPresentMs (-1 = no input sample), flags (1 deadline, 2 ultra low latency, "
		"4 game frame with input sample, 8 rollback active, 16 rollback replaying at present, 32 rollback correction ran, "
		"64 checkpoint captured, 128 waited for opponent input, 256 soft-paced/time-synced), "
		"steadyPresentHoldMs (v1.0.6: Ultra Low-Latency hold before Present for even frame spacing)";
	auto writeFrames = [](json::JsonWriter &w, const std::deque<FrameTraceEntry> &frames) {
		w.pushArray("frames");
		const double base = frames.empty() ? 0.0 : frames.front().present;
		for (const auto &e : frames) {
			w.pushArray();
			w.writeFloat((e.present - base) * 1000.0);
			w.writeFloat(e.workMs);
			w.writeFloat(e.waitBeforeMs);
			w.writeFloat(e.waitAfterMs);
			w.writeFloat(e.deadlineStepMs);
			w.writeFloat(e.presentMinusDeadlineMs);
			w.writeFloat(e.sampleToPresentMs);
			w.writeInt(e.flags);
			w.writeFloat(e.cushionMs);
			w.pop();
		}
		w.pop();
	};
	t.writeString("columns", columns);
	writeFrames(t, trace);
	t.end();
	File::WriteStringToFile(true, t.str(), GetSysDirectory(DIRECTORY_SYSTEM) / "latency-trace.json");

	// The last fight, kept until the next one (only rewritten when it grows).
	if (writeRollback) {
		json::JsonWriter r;
		r.begin();
		r.writeString("app", ROLLBACK_APP_NAME " " ROLLBACK_APP_VERSION);
		r.writeString("note", "Only host frames during a rollback match (the last 1800). Flags 32/64/128/256 are noted by the "
			"emulation thread and can land on the next presented frame.");
		r.writeString("columns", columns);
		writeFrames(r, rollbackTrace);
		r.end();
		File::WriteStringToFile(true, r.str(), GetSysDirectory(DIRECTORY_SYSTEM) / "latency-trace-rollback.json");
	}
}

LatencySummary FrameTiming::LastLatencySummary() const {
	std::lock_guard<std::mutex> guard(summaryMutex_);
	return lastSummary_;
}

void FrameTiming::ComputePresentMode(Draw::DrawContext *draw, bool fastForward) {
	if (!draw) {
		// This happens in headless mode.
		fastForwardSkipFlip_ = true;
		presentMode_ = Draw::PresentMode::FIFO;
		return;
	}

	_dbg_assert_(draw->GetDeviceCaps().presentModesSupported != (Draw::PresentMode)0);

	if (draw->GetDeviceCaps().presentModesSupported == Draw::PresentMode::FIFO) {
		// Only FIFO mode is supported (like on iOS and some GLES backends).
		fastForwardSkipFlip_ = true;
		presentMode_ = Draw::PresentMode::FIFO;
		return;
	}

	// More than one present mode is supported. Use careful logic.

	// The user has requested vsync off.
	if (!g_Config.bVSync) {
		if (draw->GetDeviceCaps().presentModesSupported & Draw::PresentMode::IMMEDIATE) {
			// Use immediate mode, whether fast-forwarding or not.
			presentMode_ = Draw::PresentMode::IMMEDIATE;
			fastForwardSkipFlip_ = false;
			return;
		}
		// Inconsistent state - vsync is off but immediate mode is not supported.
		// We will simply force on VSync.
		g_Config.bVSync = true;
	}

	// At this point, vsync is always on. What decides now is whether MAILBOX or IMMEDIATE is available,
	// and also if we need an unsynced mode.

	// OK, vsync is requested (or immediate is not available). If mailbox is supported, it works the same as IMMEDIATE above.

	if (g_Config.bLowLatencyPresent) {
		// Use mailbox if available. It works fine for both fast-forward and normal.
		if (draw->GetDeviceCaps().presentModesSupported & Draw::PresentMode::MAILBOX) {
			presentMode_ = Draw::PresentMode::MAILBOX;
			fastForwardSkipFlip_ = false;
			return;
		}
		// We could force off lowLatencyPresent here, but it's no good when changing between backends.
		// So let's leave it on in the background, maybe the user just went from Vulkan to OpenGL.
	}

	// At this point, low-latency mode is not available, and vsync is on. We see if we can use INSTANT
	// mode for fast-forwarding, or if we need to resort to frameskipping.
	if (draw->GetDeviceCaps().presentInstantModeChange) {
		if (fastForward) {
			presentMode_ = Draw::PresentMode::IMMEDIATE;
			fastForwardSkipFlip_ = false;
			return;
		}
	}

	// Finally, fallback to FIFO mode, with skip-flip in fast-forward.
	presentMode_ = Draw::PresentMode::FIFO;
	fastForwardSkipFlip_ = true;
}
