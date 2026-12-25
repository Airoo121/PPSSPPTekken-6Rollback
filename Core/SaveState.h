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

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "Common/File/Path.h"
#include "Common/Serialize/Serializer.h"

class ParamSFOData;
#undef Process

namespace SaveState {
	enum class Status {
		FAILURE,
		WARNING,
		SUCCESS,
	};
	typedef std::function<void(Status status, std::string_view message, std::string_view metadata)> Callback;

	static const char * const SCREENSHOT_EXTENSION = "jpg";

	void Init();
	void Shutdown();

	// Cycle through the 5 savestate slots
	void PrevSlot();
	void NextSlot();

	std::string GetGamePrefix(const ParamSFOData &paramSFO);

	// Run the various actions directly.
	void SaveSlot(std::string_view gamePrefix, int slot, Callback callback);
	void LoadSlot(std::string_view gamePrefix, int slot, Callback callback);
	bool UndoSaveSlot(std::string_view gamePrefix, int slot);
	bool UndoLastSave(std::string_view gamePrefix);
	bool UndoLoad(std::string_view gamePrefix, Callback callback);
	void DeleteSlot(std::string_view gamePrefix, int slot);

	// This will rescan the save state directory for files associated with the specified game.
	// Note that when we have many save states, this is really important on Android.
	void Rescan(std::string_view gamePrefix);

	// Checks whether there's an existing save in the specified slot.
	bool HasSaveInSlot(std::string_view gamePrefix, int slot);
	bool HasUndoSaveInSlot(std::string_view gamePrefix, int slot);
	bool HasUndoLastSave(std::string_view gamePrefix);
	bool HasUndoLoad(std::string_view gamePrefix);
	bool HasScreenshotInSlot(std::string_view gamePrefix, int slot);

	// Just returns the current slot from config.
	int GetCurrentSlot();

	// Returns -1 if there's no oldest/newest slot.
	int GetNewestSlot(std::string_view gamePrefix);
	int GetOldestSlot(std::string_view gamePrefix);
	
	std::string GetSlotDateAsString(std::string_view gamePrefix, int slot);

	std::string GetSlotCustomName(std::string_view gamePrefix, int slot);
	Path GenerateSaveSlotPath(std::string_view gamePrefix, int slot, const char *extension);
	void SetSlotCustomName(std::string_view gamePrefix, int slot, std::string_view newName);

	// The files that sit beside a savestate and mean nothing without it: its screenshot, and the
	// slot's custom name if it was given one. Anything deleting a .ppst from outside DeleteSlot -
	// the savestate browser does exactly that - has to take these along, or they stay in the
	// savestate folder for good. Returns nothing for a path that isn't a savestate.
	std::vector<Path> GetCompanionFilePaths(const Path &statePath);

	std::string GetTitle(const Path &filename);

	// Load the specified file into the current state (async.)
	// Warning: callback will be called on a different thread.
	void Load(const Path &filename, int slot, Callback callback = Callback());

	// Save the current state to the specified file (async.)
	// Warning: callback will be called on a different thread.
	void Save(const Path &filename, int slot, Callback callback = Callback());

	CChunkFileReader::Error SaveToRam(std::vector<u8> &state);
	struct RestoreStageTiming {
		const char *name;
		double milliseconds;
		PointerWrap::Mode mode = PointerWrap::MODE_NOOP;
	};
	CChunkFileReader::Error LoadFromRam(std::vector<u8> &state, std::string *errorString, std::vector<RestoreStageTiming> *timings = nullptr);

	// CPU-thread-only, stopped headless experiments. Opaque in-process snapshots
	// retain PDP transports; they must never be loaded through ordinary savestates.
	// Game eligibility does not imply a verified online rollback/input profile.
	bool IsRollbackGameSupported(std::string_view discID);
	class PdpRollbackSnapshot;
	using PdpRollbackSnapshotPtr = std::shared_ptr<const PdpRollbackSnapshot>;
	bool CapturePdpRollbackSnapshot(PdpRollbackSnapshotPtr *out, std::string *error);
	bool SealPdpRollbackSnapshot(const PdpRollbackSnapshotPtr &snapshot, std::string *error);
	bool RestorePdpRollbackSnapshot(const PdpRollbackSnapshotPtr &snapshot, std::string *error);
	bool FinishPdpRollbackSnapshot(const PdpRollbackSnapshotPtr &snapshot, std::string *error);
	bool CancelPdpRollbackSnapshot(const PdpRollbackSnapshotPtr &snapshot, std::string *error);
	size_t PdpRollbackSnapshotBytes(const PdpRollbackSnapshotPtr &snapshot);

	// Rolling checkpoints sharing a retained PDP transport and effect journal.
	// CPU-thread-only, stopped headless experiments. A connected controller must
	// be quiesced; matching lifetimes remain unsupported. Destroy the GGPO session before End(). Capture
	// IDs must increase, including captures on a corrected simulation branch.
	class PdpRollbackTimeline;
	using PdpRollbackTimelinePtr = std::shared_ptr<PdpRollbackTimeline>;
	struct PdpRollbackTimelineStats {
		size_t count = 0;
		size_t pageBytes = 0;
		bool replaying = false;
		bool failed = false;
		u64 effectPosition = 0;
		u64 controllerPosition = 0;
		u64 controllerEnd = 0;
		u64 controllerReplayed = 0;
		std::string effectFailureReason;
		u64 lastReplayedSamplePosition = 0;
		u64 lastReplayedSampleTicks = 0;
		bool lastReplayedSampleValid = false;
		bool ownedFlatStorage = false;
		size_t retainedCapacityBytes = 0, spareBytes = 0, scratchBytes = 0;
		bool controllerTailMatched = true;
		std::string controllerFailureReason;
		bool reuseRecoveryBuffer = false;
		size_t recoveryCapacityBytes = 0, spareRecoveryCapacityBytes = 0;
		std::string timelineFailureReason;
		size_t roundRecycledBytes = 0;
		size_t prefaultedBuffers = 0;
		// The next recorded controller sample a replay will deliver.
		u64 nextReplayedSampleTicks = 0;
		bool nextReplayedSampleValid = false;
	};
	struct PdpRollbackMemoryCopyStats {
		size_t bytes = 0;
		int parts = 0;
		u64 revision = 0, ownerSamples = 0, helperSamples = 0;
		double ownerMedianUs = 0, helperMedianUs = 0;
		bool preferOwner = true, calibrating = false;
	};
	// Owner-thread host scheduling telemetry; never part of a serialized state.
	PdpRollbackMemoryCopyStats GetPdpRollbackMemoryCopyStats();
	// Rollback RAM restores that write only changed blocks (process totals).
	struct PdpRollbackRestoreCopyStats {
		u64 count = 0, bytes = 0, changedBytes = 0, totalUs = 0;
	};
	PdpRollbackRestoreCopyStats GetPdpRollbackRestoreCopyStats();
	// v1.0.6 measurement (RollbackMeasureDirtyPages): RAM pages (4 KiB) that
	// differ between consecutive rollback checkpoints, and checkpoint gaps.
	struct PdpRollbackCaptureDeltaStats {
		u64 compared = 0, changedPages = 0, totalPages = 0, maxChangedPages = 0, captureIdGap = 0, compareUs = 0;
	};
	PdpRollbackCaptureDeltaStats GetPdpRollbackCaptureDeltaStats();
	// v1.0.6 phase 1 (RollbackWriteTracking): the page write tracker's totals and
	// its check against the measured page changes (misses must stay 0).
	struct PdpRollbackWriteTrackerStats {
		bool attached = false;
		u64 attachFailures = 0, intervals = 0, faults = 0, prepares = 0, markerOpens = 0;
		u64 verified = 0, trackedPages = 0, actualPages = 0, missedPages = 0, pageSize = 0;
		// Phase 2: checkpoints that copied only written pages, pages they copied,
		// self-check repairs (must stay 0), restores limited to written blocks.
		u64 partialCaptures = 0, fullCaptures = 0, copiedPages = 0, captureRepairs = 0, partialRestores = 0, skippedRestorePages = 0;
		// v1.0.7 diagnostics (every 8th partial capture): of the tracking blocks it
		// copied, how many 4/16/32 KiB pieces really differed from the reused
		// buffer, and how many 4 KiB VRAM pages differed (of 512). Report only.
		u64 diagSamples = 0, diagCopiedBlocks = 0, diagDiff4K = 0, diagDiff16K = 0, diagDiff32K = 0, diagVramDiff4K = 0;
		// v1.0.7 VRAM write tracking: captures/restores limited to written blocks,
		// 4 KiB pages they copied, write faults, self-check repairs (must stay 0).
		u64 pins = 0, pinnedBlocks = 0;  // v1.0.7 hot RAM blocks left writable (always copied)
		bool vramAttached = false;
		u64 vramFaults = 0, vramPartialCaptures = 0, vramCapturePages = 0, vramPartialRestores = 0, vramRestorePages = 0, vramRepairs = 0;
	};
	PdpRollbackWriteTrackerStats GetPdpRollbackWriteTrackerStats();
	// CPU-owner storage only; clear on game shutdown/rollback experiment reset.
	void ClearPdpRollbackBufferCache();
	// One step (up to ~40 ms on a phone) of the memory work of a match's first
	// rollback checkpoint. Call it until it returns true, before both sides agree on
	// a start: done after that, the slower device began up to 8 frames late.
	bool PreparePdpRollbackMemoryStep();
	size_t GetPdpRollbackCachedBufferBytes();
	struct PdpRollbackCaptureTiming {
		const char *name = nullptr;
		PointerWrap::Mode mode = PointerWrap::MODE_NOOP;
		u64 count = 0;
		double totalUs = 0, maximumUs = 0, lastUs = 0;
	};
	enum class PdpRollbackStorage { Paged, OwnedFlat };
	bool BeginPdpRollbackTimeline(PdpRollbackTimelinePtr *out, size_t maxSnapshots, size_t pageBudgetBytes, std::string *error,
		PdpRollbackStorage storage = PdpRollbackStorage::Paged);
	bool CapturePdpRollbackTimeline(const PdpRollbackTimelinePtr &timeline, uint64_t captureID, std::string *error);
	bool RestorePdpRollbackTimeline(const PdpRollbackTimelinePtr &timeline, uint64_t captureID, std::string *error, bool boundedFutureControllerSample = false);
	bool ArmPdpRollbackControllerTailAtInputCut(const PdpRollbackTimelinePtr &timeline, uint32_t sequence, uint32_t localSlot, std::string *error);
	// Discard a speculative branch after all recorded effects, restoring a retained
	// capture without resuming live I/O or replacing the confirmed recovery head.
	bool RestartPdpRollbackTimelineReplay(const PdpRollbackTimelinePtr &timeline, uint64_t captureID, std::string *error);
	bool FinishPdpRollbackTimelineReplay(const PdpRollbackTimelinePtr &timeline, std::string *error);
	// Headless-only logical-cut alternative. Verifies the Tekken 6 profile and
	// both consumed sequences; the caller must first validate corrected state.
	bool FinishPdpRollbackTimelineAtInputCut(const PdpRollbackTimelinePtr &timeline, uint32_t sequence, uint32_t localSlot, std::string *error, bool requireReference = true);
	bool ReleasePdpRollbackTimeline(const PdpRollbackTimelinePtr &timeline, uint64_t captureID, std::string *error);
	// The caller has confirmed every completed input; no checkpoint may remain.
	bool RetireUnreferencedPdpRollbackTimeline(const PdpRollbackTimelinePtr &timeline, std::string *error);
	bool EndPdpRollbackTimeline(const PdpRollbackTimelinePtr &timeline, std::string *error);
	// Abandon a correction and restore the complete pre-correction head. Closes
	// the timeline; destroy GGPO before calling. Remains isolated/headless only.
	bool RecoverPdpRollbackTimeline(const PdpRollbackTimelinePtr &timeline, std::string *error);
	// v1.0.6: close history mid-replay WITHOUT restoring anything (the head
	// could not be recovered). The machine continues from where the replay
	// stopped; only for ending the match (the opponent is muted).
	bool AbandonPdpRollbackTimeline(const PdpRollbackTimelinePtr &timeline, std::string *error);
	// CPU-owner hot-path query, without assembling diagnostics or copying errors.
	bool IsPdpRollbackTimelineReplaying(const PdpRollbackTimelinePtr &timeline);
	bool IsRollbackStateSave();
	bool IsRollbackStateLoad();
	bool RollbackCompactLayout();
	PdpRollbackTimelineStats GetPdpRollbackTimelineStats(const PdpRollbackTimelinePtr &timeline);
	// Host-only diagnostics, copied only when exporting a research report.
	std::vector<PdpRollbackCaptureTiming> GetPdpRollbackCaptureTimings(const PdpRollbackTimelinePtr &timeline);

	// For testing / automated tests.  Runs a save state verification pass (async.)
	// Warning: callback will be called on a different thread.
	void Verify(Callback callback = Callback());

	// To go back to a previous snapshot (only if enabled.)
	// Warning: callback will be called on a different thread.
	void Rewind(Callback callback = Callback());

	// Returns true if there are rewind snapshots available.
	bool CanRewind();

	// Returns true if a savestate has been used during this session.
	bool HasLoadedState();

	// Returns true if the state has been reused instead of real saves many times.
	bool IsStale();

	// Returns true if state is from an older PPSSPP version.
	bool IsOldVersion();

	// Check if there's any save stating needing to be done.  Normally called once per frame.
	void Process();

	// Notify save state code that new save data has been written.
	void NotifySaveData();

	// Checks whether a bad load required the caller to trigger a restart (and if returns true, resets the flag internally).
	bool PollRestartNeeded();

	// Returns the time since last save. -1 if N/A.
	double SecondsSinceLastSavestate();
}  // namespace SaveState
