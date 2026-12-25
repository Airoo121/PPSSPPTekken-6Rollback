#pragma once

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#include "Common/GPU/thin3d.h"

// See big comment in the CPP file.

namespace Draw {
class DrawContext;
}

// Ultra Low-Latency Mode measurements, one window of presented game frames.
struct LatencySummary {
	uint32_t frames = 0;
	bool ultraLowLatency = false;
	// Host time from the frame's first live controller sample to its Present call.
	double sampleToPresentAvgMs = 0.0, sampleToPresentP95Ms = 0.0, sampleToPresentMaxMs = 0.0;
	// Time between consecutive game-frame Present calls (pacing).
	double presentIntervalAvgMs = 0.0, presentIntervalP95Ms = 0.0, presentIntervalMaxMs = 0.0;
	// Frame-limiter sleep per frame (before or after Present).
	double waitAvgMs = 0.0;
	// Steady-present hold before Present (v1.0.6), average per frame.
	double cushionAvgMs = 0.0;
};
// Average, 95th percentile and maximum of `values` (sorted in place). Zeros when empty.
void SummarizeMs(std::vector<float> &values, double *avg, double *p95, double *max);

// v1.0.6 Ultra Low-Latency steady present. Presenting as soon as a frame is
// rendered shows a frame that did extra work (a rollback checkpoint, ~11% of
// fight frames on the PC) a few ms later than its neighbours, and the next one
// early: uneven frames on screen. Holding every Present until frame start + the
// 90th percentile of the last 120 frames' work keeps the spacing even; it adds
// the gap between a frame's work and that percentile (replayed real fights:
// ~2-3.5 ms; frames shown >25 ms apart PC 50->10, Samsung 83->15). Frame starts
// (the input sample) do not move, so it can never bunch frames: a frame that
// works longer than the cushion is presented at once, as before.
class PresentCushion {
public:
	static constexpr size_t WINDOW = 120, MIN_SAMPLES = 30;
	static constexpr double MAX_MS = 12.0, MARGIN_MS = 0.5;
	void Add(double workMs) {
		if (!(workMs >= 0.0) || workMs > 1000.0) return;
		samples_[next_] = (float)workMs;
		next_ = (next_ + 1) % WINDOW;
		if (count_ < WINDOW) ++count_;
	}
	// 0 until enough frames were seen. percentile: 0.9 normally, 0.98 in live fights (U3).
	double Ms(double percentile = 0.9) const {
		if (count_ < MIN_SAMPLES) return 0.0;
		float sorted[WINDOW];
		std::copy(samples_, samples_ + count_, sorted);
		const size_t index = std::min(count_ - 1, (size_t)((double)count_ * percentile));
		std::nth_element(sorted, sorted + index, sorted + count_);
		return std::min(MAX_MS, (double)sorted[index] + MARGIN_MS);
	}
	size_t Count() const { return count_; }
	void Reset() { count_ = 0; next_ = 0; }
private:
	float samples_[WINDOW] = {};
	size_t count_ = 0, next_ = 0;
};

// Spacing of pictures while a live rollback fight catches up. A rollback takes
// one long frame (25-75 ms on a slow phone) and the ones after it came as fast as
// the device could draw them: "stop, then fast forward". Each frame now takes back
// 60% of the delay, 1.5 to 5 ms, and a fight close to the two-frame limit, where
// time is lost for good, is not held at all. Tuned on five recorded fights: the
// gentler first version (18%, 2026-12-23) removed the bursts too but cost a Vivo
// about three times more game time, so its opponent saw it jump.
class RollbackCatchUp {
public:
	static constexpr double Frame = 1.001 / 60.0, NoHoldSeconds = 0.028;
	static double Interval(double lateSeconds) {
		return Frame - std::min(0.005, std::max(0.0015, lateSeconds * 0.6));
	}
	// Every presented frame, also one without an input sample: rollback frames
	// have none, and forgetting them left the next frame unheld.
	void OnPresent(double now, bool live) { last_ = live ? now : 0.0; }
	// Earliest time for a frame that ended `lateSeconds` after its deadline.
	double LateTarget(double lateSeconds) const {
		return last_ > 0.0 && lateSeconds > 0.0 && lateSeconds <= NoHoldSeconds ? last_ + Interval(lateSeconds) : 0.0;
	}
	// A frame that is on time but would follow the last picture too closely moves
	// later: up to its deadline first, and past it only while the last picture
	// itself was late (that delay is then taken back like any other).
	double OnTimeTarget(double preferred, double deadline) const {
		if (last_ <= 0.0) return preferred;
		const double lag = last_ + Frame - preferred, late = last_ + Frame - deadline;
		if (lag > 0.0) preferred = std::max(preferred, std::min(deadline, last_ + Interval(lag)));
		if (late > 0.0) preferred = std::max(preferred, last_ + Interval(late));
		return preferred;
	}
private:
	double last_ = 0.0;
};

class FrameTiming {
public:
	// DoFrameTiming: this frame ended after its deadline by this much.
	void NoteLateFrame(double lateSeconds) { lateSeconds_ = lateSeconds; }
	~FrameTiming();
	void DeferWaitUntil(double until, double *curTimePtr);
	// Waits for the deferred frame deadline before Present (standard PPSSPP),
	// or, with deferToAfterPresent (Ultra Low-Latency Mode), leaves it for
	// PostPresent so the next frame samples input right after the wait.
	void PostSubmit(bool deferToAfterPresent = false);
	// After Present: does any deferred wait, records the frame's latency and
	// adds it to the per-frame trace.
	void PostPresent();
	size_t TraceSize() const { return trace_.size(); }
	static constexpr size_t TRACE_FRAMES = 600;
	// Rollback fight frames only (latency-trace-rollback.json): kept after the
	// match ends, so a fight can be studied from the menus afterwards.
	size_t RollbackTraceSize() const { return rollbackTrace_.size(); }
	int LastTraceFlags() const { return trace_.empty() ? 0 : trace_.back().flags; }
	static constexpr size_t ROLLBACK_TRACE_FRAMES = 1800;
	// What the rollback session did during the current host frame (trace flags).
	enum FrameEvent : int {
		FRAME_CORRECTION = 32,  // a rollback correction (restore + replay) ran
		FRAME_CAPTURE = 64,     // a live checkpoint was captured
		FRAME_WAIT = 128,       // the frame waited for the opponent's input
		FRAME_PACED = 256,      // soft pacing / time sync lengthened the frame
		FRAME_THINNED = 512,    // frame presentation was skipped (adaptive thinning / replay)
	};
	void NoteFrameEvent(int events) { frameEvents_.fetch_or(events, std::memory_order_relaxed); }
	// Called when an emulated frame finishes without calling Core_NextFrame/PostPresent
	// (adaptive draw thinning or rollback replay). Resets frameStart_ so the next
	// presented frame's workMs measures only that single frame.
	void NoteSkippedFrame();
	// The emulated PSP took a live (not rollback-replayed) controller sample.
	void NoteInputSample(double now);
	void ComputePresentMode(Draw::DrawContext *draw, bool fastForward);

	bool FastForwardNeedsSkipFlip() const {
		return fastForwardSkipFlip_;
	}
	Draw::PresentMode PresentMode() const {
		return presentMode_;
	}

	// Last completed measurement window (frames == 0 until one completes).
	LatencySummary LastLatencySummary() const;
	// Current (unfinished) window's running sample-to-present average, for the overlay.
	double CurrentSampleToPresentMs() const { return lastSampleToPresentMs_.load(); }
	// Steady-present cushion used by the last frame (0 = none).
	double CurrentCushionMs() const { return lastCushionMs_.load(); }
private:
	double lateSeconds_ = 0.0;
	RollbackCatchUp catchUp_;
public:
	// Unit tests only: treat every frame as part of a live rollback fight.
	static bool testLiveRollback;
	// Actual non-wait CPU/GPU frame work time of the last clean presented frame in ms (0 = unknown).
	double CurrentWorkMs() const { return lastWorkMs_.load(std::memory_order_relaxed); }
	// True if the current (in-flight) or last presented frame included rollback capture/correction/wait/thinned overhead.
	bool LastWorkWasPolluted() const {
		return lastWorkPolluted_.load(std::memory_order_relaxed) ||
			((frameEvents_.load(std::memory_order_relaxed) & (FRAME_CORRECTION | FRAME_CAPTURE | FRAME_WAIT | FRAME_THINNED)) != 0);
	}

	static constexpr uint32_t LATENCY_WINDOW_FRAMES = 600;

private:
	void RecordPresent(double now, double waitedMs, double cushionMs);
	void FinishWindow();

	// For use on the next Present. These two are set by ComputePresentMode.
	Draw::PresentMode presentMode_ = Draw::PresentMode::FIFO;
	bool fastForwardSkipFlip_ = true;

	double waitUntil_ = 0.0;
	double *curTimePtr_ = nullptr;
	double waitedBeforePresentMs_ = 0.0;

	bool waitDeferredPastPresent_ = false;

	// Per host frame trace (latency-trace.json).
	struct FrameTraceEntry {
		double present = 0.0;
		float workMs = 0.0f, waitBeforeMs = 0.0f, waitAfterMs = 0.0f;
		float deadlineStepMs = 0.0f, presentMinusDeadlineMs = 0.0f, sampleToPresentMs = 0.0f;
		int flags = 0;
		float cushionMs = 0.0f;
	};
	std::deque<FrameTraceEntry> trace_;
	std::deque<FrameTraceEntry> rollbackTrace_;
	bool rollbackTraceDirty_ = false;
	std::atomic<int> frameEvents_{0};
	double frameStart_ = 0.0, submitTime_ = 0.0, frameDeadline_ = 0.0, lastTraceDeadline_ = 0.0;
	PresentCushion cushion_;
	double cushionMs_ = 0.0;
	std::atomic<double> lastCushionMs_{0.0};
	std::atomic<double> lastWorkMs_{0.0};
	std::atomic<bool> lastWorkPolluted_{false};

	std::atomic<double> firstSampleTime_{0.0};
	std::atomic<double> lastSampleToPresentMs_{0.0};
	double lastGamePresent_ = 0.0;
	bool windowMode_ = false;
	std::vector<float> sampleToPresent_, presentInterval_, waits_, cushions_;
	mutable std::mutex summaryMutex_;
	LatencySummary lastSummary_;
	std::deque<LatencySummary> history_;
	static void WriteLatencyFiles(const std::deque<LatencySummary> &history, const std::deque<FrameTraceEntry> &trace,
		const std::deque<FrameTraceEntry> &rollbackTrace, bool writeRollback);
	struct LatencyWriteJob {
		std::deque<LatencySummary> history;
		std::deque<FrameTraceEntry> trace;
		std::deque<FrameTraceEntry> rollbackTrace;
		bool writeRollback = false;
	};
	std::thread latencyWriter_;
	std::mutex latencyWriterMutex_;
	std::condition_variable latencyWriterCv_;
	LatencyWriteJob latencyPendingJob_;
	bool latencyJobPending_ = false;
	bool latencyWriterStop_ = false;
	std::atomic<bool> latencyWriterBusy_{false};
};

extern FrameTiming g_frameTiming;


void WaitUntil(double now, double timestamp, const char *reason);
