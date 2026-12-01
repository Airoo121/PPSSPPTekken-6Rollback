#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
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
	// 0 until enough frames were seen.
	double Ms() const {
		if (count_ < MIN_SAMPLES) return 0.0;
		float sorted[WINDOW];
		std::copy(samples_, samples_ + count_, sorted);
		const size_t index = std::min(count_ - 1, (size_t)((double)count_ * 0.9));
		std::nth_element(sorted, sorted + index, sorted + count_);
		return std::min(MAX_MS, (double)sorted[index] + MARGIN_MS);
	}
	size_t Count() const { return count_; }
	void Reset() { count_ = 0; next_ = 0; }
private:
	float samples_[WINDOW] = {};
	size_t count_ = 0, next_ = 0;
};

class FrameTiming {
public:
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
	};
	void NoteFrameEvent(int events) { frameEvents_.fetch_or(events, std::memory_order_relaxed); }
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

	std::atomic<double> firstSampleTime_{0.0};
	std::atomic<double> lastSampleToPresentMs_{0.0};
	double lastGamePresent_ = 0.0;
	bool windowMode_ = false;
	std::vector<float> sampleToPresent_, presentInterval_, waits_, cushions_;
	mutable std::mutex summaryMutex_;
	LatencySummary lastSummary_;
	std::deque<LatencySummary> history_;
};

extern FrameTiming g_frameTiming;


void WaitUntil(double now, double timestamp, const char *reason);
