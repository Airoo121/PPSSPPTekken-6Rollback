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
#include <atomic>
#include <vector>
#include <thread>
#include <mutex>
#include <string>
#include <set>
#include <unordered_map>

#include "Common/Data/Text/I18n.h"
#include "Common/Thread/ThreadUtil.h"
#include "Common/Thread/ParallelLoop.h"
#include "Common/Data/Text/Parsers.h"
#include "Common/System/System.h"

#include "Common/File/FileUtil.h"
#include "Common/File/DirListing.h"
#include "Common/Serialize/Serializer.h"
#include "Common/Serialize/SerializeFuncs.h"
#include "Common/StringUtils.h"
#include "Common/TimeUtil.h"

#include "Core/SaveState.h"
#include "Core/Config.h"
#include "Core/Core.h"
#include "Core/Tekken6RollbackSession.h"
#include "Core/CoreParameter.h"
#include "Core/CoreTiming.h"
#include "Core/Screenshot.h"
#include "Core/System.h"
#include "Core/SaveStateRewind.h"
#include "Core/RollbackSnapshotStore.h"
#include "Core/RollbackMemoryCopyPolicy.h"
#include "Core/RollbackRestoreCopy.h"
#include "Core/RollbackWriteTracker.h"
#include "Common/MemoryUtil.h"
#include "Core/Tekken6RollbackGame.h"
#include "Core/FileSystems/MetaFileSystem.h"
#include "Core/ELF/ParamSFO.h"
#include "Core/HLE/HLE.h"
#include "Core/HLE/sceNet.h"
#include "Core/HLE/sceNetAdhoc.h"
#include "Core/HLE/sceAtrac.h"
#include "Core/HLE/sceCtrl.h"
#include "Core/HLE/ReplaceTables.h"
#include "Core/HLE/sceDisplay.h"
#include "Core/HLE/sceKernel.h"
#include "Core/HLE/sceKernelModule.h"
#include "Core/HLE/sceKernelThread.h"
#include "Core/HLE/sceUtility.h"
#include "Core/HLE/sceSas.h"
#include "Core/HLE/sceIo.h"
#include "Core/MemMap.h"
#include "Core/RollbackHeadDelta.h"
#include "Core/RollbackRestoreSkip.h"
#include "GPU/GPU.h"
#include "GPU/GPUCommon.h"
#include "GPU/Common/TextureCacheCommon.h"
#include "Core/MIPS/JitCommon/JitBlockCache.h"
#include "Core/MIPS/MIPSAnalyst.h"
#include "Core/RetroAchievements.h"
#include "HW/MemoryStick.h"

#ifndef MOBILE_DEVICE
#include "Core/AVIDump.h"
#include "Core/HLE/__sceAudio.h"
#endif

// Slot number is visual only, -2 will display special message
constexpr int LOAD_UNDO_SLOT = -2;
constexpr int SCREENSHOT_FAILURE_RETRIES = 6;

static const char * const STATE_EXTENSION = "ppst";
static const char * const UNDO_STATE_EXTENSION = "undo.ppst";
static const char * const UNDO_SCREENSHOT_EXTENSION = "undo.jpg";
// Namespaced the way UNDO_STATE_EXTENSION is, so a stray "<prefix>_<slot>.txt" someone happened to
// leave in the savestate folder isn't mistaken for a slot's name.
static const char * const NAME_EXTENSION = "name.txt";

static const char * const LOAD_UNDO_NAME = "load_undo.ppst";

namespace SaveState {

// Used for "confirm exit if you haven't saved in a while"
double g_lastSaveTime = -1.0;

static bool needsProcess = false;
static bool needsRestart = false;
static std::mutex mutex;
static bool hasLoadedState = false;
static const int STALE_STATE_USES = 2;
// 4 hours of total gameplay since the virtual PSP started the game.
static const u64 STALE_STATE_TIME = 4 * 3600 * 1000000ULL;
static int saveStateGeneration = 0;
static int saveDataGeneration = 0;
static int lastSaveDataGeneration = 0;
static std::string saveStateInitialGitVersion = "";
static StateRingbuffer rewindStates;

// Updated by Rescan. This is to avoid calling Exists a lot of times, which could be slow
// on some Android devices when we allow many save states.
static double g_lastRescan = 0.0;
static std::map<std::string, uint64_t, std::less<>> g_files;  // the value is the mod-time.

struct SaveStart {
	std::vector<RestoreStageTiming> *timings = nullptr;
	const AdhocPdpEffectWindow *pdpWindow = nullptr;
	const Memory::StateMemoryCopy *memoryCopy = nullptr;
	bool retainJitCode = false;
	// v1.0.6 (2026-11-13): the rollback recovery head defers its PSP RAM copy
	// (filled later from live RAM, emuhacks included, by the merged restore or
	// CompleteHeadRam), and RestoreRollbackSources resolves emuhacks in RAM. So
	// clearing and re-writing every JIT marker around its Memory::DoState only
	// cost time (~1.8 ms per rollback on the Samsung) and changed no byte kept.
	bool keepJitMarkers = false;
	void DoState(PointerWrap &p);
};

enum class OperationType {
	Save,
	Load,
	Verify,
	Rewind,
};

struct Operation {
	// The slot number is for visual purposes only. Set to -1 for operations where we don't display a message for example.
	Operation(OperationType t, const Path &f, int slot_, Callback cb)
		: type(t), path(f), callback(cb), slot(slot_) {}

	OperationType type;
	Path path;
	Callback callback;
	int slot;
};

static std::vector<Operation> g_pendingOperations;

int g_screenshotFailures;

	CChunkFileReader::Error SaveToRam(std::vector<u8> &data) {
		SaveStart state;
		return CChunkFileReader::MeasureAndSavePtr(state, &data);
	}

	CChunkFileReader::Error LoadFromRam(std::vector<u8> &data, std::string *errorString, std::vector<RestoreStageTiming> *timings) {
		SaveStart state;
		state.timings = timings;
		if (timings)
			timings->clear();
		return CChunkFileReader::LoadPtr(&data[0], data.size(), state, errorString);
	}

	class PdpRollbackSnapshot {
	public:
		std::vector<u8> bytes;
		AdhocPdpEffectWindowPtr window;
		AtracRollbackDecoders decoders;
		SasRollbackState sas;
		KernelRollbackThreadRuntime runtime;
		std::string discID;
	};

	bool IsRollbackGameSupported(std::string_view discID) {
		// These are the user's locally identified game versions. Additional releases
		// need their own executable/input verification before joining this allowlist.
		return discID == "ULUS10466" || discID == "UCES00356";
	}

	static bool PdpSnapshotBoundary(std::string *error) {
		int depth = -1;
		if (PSP_GetBootState() != BootState::Complete || (!PSP_CoreParameter().headLess && !Tekken6Rollback::OwnsExperimentalCut()) || (!Core_IsStepping() && !Core_IsExecutionBoundary()) ||
			!g_Config.bEnableWlan || Achievements::HardcoreModeActive() || !IsRollbackGameSupported(g_paramSFO.GetDiscID()) ||
			!HLEGetImmediateCallState(&depth) || depth != 0 || !__NetCanRetainPdpTransport()) {
			if (error) {
				*error = "Requires an isolated supported Tekken game at a stopped or internal CPU cut with only PDP networking and no deferred HLE work";
			}
			return false;
		}
		return true;
	}

	static std::atomic<bool> g_rollbackStateSave{false};
	static std::atomic<bool> g_rollbackStateLoad{false};
	bool IsRollbackStateSave() { return g_rollbackStateSave.load(std::memory_order_relaxed); }
	bool IsRollbackStateLoad() { return g_rollbackStateLoad.load(std::memory_order_relaxed); }
	bool RollbackCompactLayout() {
		return g_Config.bEnableTekken6Rollback && !g_Config.bTekken6RollbackVerifyCorrections && !g_Config.bTekken6RollbackTerminalProbe;
	}
	struct RollbackStateSaveScope {
		RollbackStateSaveScope() { g_rollbackStateSave.store(true, std::memory_order_relaxed); }
		~RollbackStateSaveScope() { g_rollbackStateSave.store(false, std::memory_order_relaxed); }
	};
	struct RollbackStateLoadScope {
		RollbackStateLoadScope() { g_rollbackStateLoad.store(true, std::memory_order_relaxed); }
		~RollbackStateLoadScope() { g_rollbackStateLoad.store(false, std::memory_order_relaxed); }
	};

	bool CapturePdpRollbackSnapshot(PdpRollbackSnapshotPtr *out, std::string *error) {
		RollbackStateSaveScope saveScope;
		AdhocControlLease controlLease;
		if (!controlLease.Held()) { if (error) *error = "Ad Hoc control worker is busy; checkpoint was not changed"; return false; }
		if (!out || !PdpSnapshotBoundary(error)) {
			return false;
		}
		auto snapshot = std::make_shared<PdpRollbackSnapshot>();
		if (!__NetAdhocStartPdpEffects(&snapshot->window, error)) {
			return false;
		}
		snapshot->discID = g_paramSFO.GetDiscID();
		SaveStart state;
		state.pdpWindow = snapshot->window.get();
		if (CChunkFileReader::MeasureAndSavePtr(state, &snapshot->bytes) != CChunkFileReader::ERROR_NONE ||
			!__AtracCaptureRollbackDecoders(&snapshot->decoders) || !__SasCaptureRollbackState(&snapshot->sas) ||
			!__KernelCaptureRollbackThreadRuntime(&snapshot->runtime)) {
			__NetAdhocStopPdpEffects(snapshot->window, nullptr);
			if (error) {
				*error = "PDP machine snapshot, native audio or thread runtime capture failed";
			}
			return false;
		}
		*out = std::move(snapshot);
		return true;
	}

	bool SealPdpRollbackSnapshot(const PdpRollbackSnapshotPtr &snapshot, std::string *error) {
		AdhocControlLease controlLease;
		if (!controlLease.Held()) { if (error) *error = "Ad Hoc control worker is busy; checkpoint was not changed"; return false; }
		return snapshot && PdpSnapshotBoundary(error) && __NetAdhocSealPdpEffects(snapshot->window, error);
	}

	bool RestorePdpRollbackSnapshot(const PdpRollbackSnapshotPtr &snapshot, std::string *error) {
		RollbackStateLoadScope loadScope;
		AdhocControlLease controlLease;
		if (!controlLease.Held()) { if (error) *error = "Ad Hoc control worker is busy; checkpoint was not changed"; return false; }
		if (!snapshot || snapshot->bytes.empty() || !PdpSnapshotBoundary(error) ||
			snapshot->discID != g_paramSFO.GetDiscID() || !__NetAdhocBeginPdpRestore(snapshot->window, error)) {
			return false;
		}
		// Everything below may mutate the machine. Any failure latches the window
		// closed and requires teardown; ordinary savestate recovery is not safe here.
		SaveStart state;
		state.pdpWindow = snapshot->window.get();
		std::string detail;
		if (CChunkFileReader::LoadPtr(const_cast<u8 *>(snapshot->bytes.data()), snapshot->bytes.size(), state, &detail) != CChunkFileReader::ERROR_NONE ||
			!__KernelRestoreRollbackThreadRuntime(snapshot->runtime) || !__AtracRestoreRollbackDecoders(snapshot->decoders) ||
			!__SasRestoreRollbackState(snapshot->sas) || !__NetAdhocReplayPdpEffects(snapshot->window, &detail)) {
			return __NetAdhocFailPdpRestore(snapshot->window, error);
		}
		return true;
	}

	bool FinishPdpRollbackSnapshot(const PdpRollbackSnapshotPtr &snapshot, std::string *error) {
		AdhocControlLease controlLease;
		if (!controlLease.Held()) { if (error) *error = "Ad Hoc control worker is busy; checkpoint was not changed"; return false; }
		return snapshot && PdpSnapshotBoundary(error) && __NetAdhocFinishPdpEffects(snapshot->window, error) &&
			__NetAdhocStopPdpEffects(snapshot->window, error);
	}

	bool CancelPdpRollbackSnapshot(const PdpRollbackSnapshotPtr &snapshot, std::string *error) {
		return snapshot && __NetAdhocStopPdpEffects(snapshot->window, error);
	}

	size_t PdpRollbackSnapshotBytes(const PdpRollbackSnapshotPtr &snapshot) {
		return snapshot ? snapshot->bytes.size() : 0;
	}

	class PdpRollbackTimeline {
	public:
		struct Frame { AdhocPdpEffectMarkPtr mark; CtrlRollbackMarkPtr controls; AtracRollbackDecoders decoders; SasRollbackState sas; KernelRollbackThreadRuntime runtime; size_t ramOffset = SIZE_MAX; uint32_t trackGeneration = 0, trackSession = 0, vramGeneration = 0, vramSession = 0; };
		PdpRollbackTimeline(size_t count, size_t budget, PdpRollbackStorage storage, size_t spareBuffers)
			: store(count, budget), flatStore(count, budget, spareBuffers), storage(storage), reuseRecoveryBuffer(spareBuffers > 1) {}
		// Page tracking belongs to one rollback history; never outlive it.
		~PdpRollbackTimeline() { RollbackWriteTracker::DetachAll(); }
		// v1.0.6 phase 2: a flat buffer still holding a tracked checkpoint (whose
		// RAM image starts at ramOffset) only needs the pages written since.
		struct BufferStamp { uint32_t session = 0, generation = 0; size_t ramOffset = SIZE_MAX, size = 0;
			uint32_t vramSession = 0, vramGeneration = 0; size_t vramOffset = SIZE_MAX; };
		std::unordered_map<const u8 *, BufferStamp> bufferStamps;
		// Page protection failed once: full copies for the rest of this match
		// (no protect/unprotect of all RAM at every checkpoint).
		bool trackingFailed = false;
		// Head recovery began rewriting the machine: abandoning in place is no
		// longer possible (the machine is part head, part replay).
		bool headRestoreStarted = false;
		void ForgetBuffer(const std::vector<u8> &buffer) { if (!buffer.empty()) bufferStamps.erase(buffer.data()); }
		bool FlatStorage() const { return storage == PdpRollbackStorage::OwnedFlat; }
		size_t Count() const { return FlatStorage() ? flatStore.Count() : store.Count(); }
		size_t MaxSnapshots() const { return FlatStorage() ? flatStore.MaxSnapshots() : store.MaxSnapshots(); }
		size_t StorageBytes() const { return FlatStorage() ? flatStore.PageBytes() : store.PageBytes(); }
		bool Restore(uint64_t id, std::vector<u8> *bytes) const { return FlatStorage() ? flatStore.Restore(id, bytes) : store.Restore(id, bytes); }
		bool Release(uint64_t id) { return FlatStorage() ? flatStore.ReleaseFrame(id) : store.ReleaseFrame(id); }
		void ClearStores() { store.Clear(); flatStore.Clear(); }
		RollbackSnapshotStore store;
		RollbackFlatSnapshotStore flatStore;
		PdpRollbackStorage storage;
		const bool reuseRecoveryBuffer;
		size_t roundRecycledBytes = 0;
		size_t prefaultedBuffers = 0;
		std::vector<u8> scratch;
		std::vector<u8> headBytes;
		std::vector<u8> spareHeadBytes;
		std::vector<u8> replayRootBytes;
		RollbackFlatSnapshotStore::ReadLease replayRootFlat;
		const std::vector<u8> &ReplayRoot() const { return replayRootFlat ? *replayRootFlat : replayRootBytes; }
		// Cheaper safety copy (Core/RollbackHeadDelta.h): the head's RAM range
		// is not copied up front. The root restore saves only the blocks that
		// differ; the head is "root, except headRamSaved blocks" until
		// CompleteHeadRam() fills it in (before a recovery or a root change).
		bool headRamDeferred = false;  // headBytes' RAM range is not filled yet.
		bool headRamMerged = false;    // The root restore marked headRamSaved.
		bool headSkipped = false;      // Normal live rollback skipped recovery_head_capture.
		size_t headRamOffset = 0, headRamBytes = 0;
		const u8 *headRamGuest = nullptr;
		const u8 *headRamRoot = nullptr;
		RollbackFlatSnapshotStore::ReadLease headRamRootLease;  // Keeps a flat root alive.
		std::vector<uint8_t> headRamSaved;
		void ResetHeadRam() {
			headRamDeferred = headRamMerged = headSkipped = false;
			headRamOffset = headRamBytes = 0;
			headRamGuest = headRamRoot = nullptr;
			headRamRootLease.reset();
		}
		bool CompleteHeadRam() {
			if (!headRamDeferred) return true;
			ForgetBuffer(headBytes);
			if (headRamOffset + headRamBytes > headBytes.size()) return false;
			u8 *head = headBytes.data() + headRamOffset;
			if (headRamMerged) {
				if (!headRamRoot || headRamSaved.size() < RollbackHeadDelta::BlockCount(headRamBytes)) return false;
				RollbackHeadDelta::Complete(head, headRamRoot, headRamSaved.data(), headRamBytes);
			} else {
				// The restore never reached RAM: guest RAM is still the head.
				if (!headRamGuest) return false;
				memcpy(head, headRamGuest, headRamBytes);
			}
			ResetHeadRam();
			return true;
		}
		bool SetReplayRoot(uint64_t id) {
			if (FlatStorage()) {
				auto root = flatStore.ReadFrame(id);
				if (!root || root->empty()) return false;
				replayRootFlat = std::move(root);
			} else {
				if (!store.Restore(id, &scratch)) return false;
				scratch.swap(replayRootBytes);
			}
			replayRootID = id;
			return true;
		}
		uint64_t replayRootID = 0;
		u64 controllerReplayHeadTicks = 0;
		AtracRollbackDecoders headDecoders;
		SasRollbackState headSas;
		KernelRollbackThreadRuntime headRuntime;
		std::map<uint64_t, Frame> frames;
		AdhocPdpEffectWindowPtr window;
		CtrlRollbackHistoryPtr controls;
		std::string discID;
		bool replaying = false;
		bool failed = false;
		std::string failureReason;
		void RecordFailure(const std::string &reason) {
			failed = true;
			if (failureReason.empty()) failureReason = reason;
		}
		bool ended = false;
		bool captured = false;
		uint64_t lastCapture = 0;
		std::vector<RestoreStageTiming> captureStages;
		std::vector<PdpRollbackCaptureTiming> captureTimings;
		void AddCaptureTiming(const char *name, PointerWrap::Mode mode, double us) {
			auto entry = std::find_if(captureTimings.begin(), captureTimings.end(),
				[&](const auto &timing) { return timing.name == name && timing.mode == mode; });
			if (entry == captureTimings.end()) {
				captureTimings.push_back({name, mode});
				entry = captureTimings.end() - 1;
			}
			entry->lastUs = std::max(0.0, us);
			++entry->count;
			entry->totalUs += entry->lastUs;
			entry->maximumUs = std::max(entry->maximumUs, entry->lastUs);
		}
	};

// v1.0.6 (2026-11-13): pooled 40 MiB rollback buffers - spare buffers across
// confirmation bursts, a cache across rounds, prefaulted at round start, and a
// reused recovery head. Was Android ARM64 only; the PC (one spare) freed buffers
// in bursts and re-allocated them mid-fight: ~35% of its checkpoints were full
// 32 MiB copies into fresh memory (checkpoint frames 10.4 ms vs 3.0 normal).
// R12 + R17: Enable bounded buffer pool on Android (ARM64 & 32-bit ARM) and Windows x64.
#if (defined(__ANDROID__) && (PPSSPP_ARCH(ARM64) || PPSSPP_ARCH(ARM))) || (defined(_WIN32) && PPSSPP_ARCH(AMD64))
#define PDP_ROLLBACK_BUFFER_POOL 1
#endif
#ifdef PDP_ROLLBACK_BUFFER_POOL
	static RollbackFlatSnapshotStore &PdpRoundBufferCache() {
		// R17: Cache up to 5 buffers (200 MiB) so round transitions never free/re-allocate 80 MiB.
		static thread_local RollbackFlatSnapshotStore cache(5, 200 * 1024 * 1024, 5);
		return cache;
	}
#endif
	void ClearPdpRollbackBufferCache() {
#ifdef PDP_ROLLBACK_BUFFER_POOL
		PdpRoundBufferCache().Clear();
#endif
	}
#ifdef PDP_ROLLBACK_BUFFER_POOL
	// R17: 40 MiB keeps ~38 MiB Tekken 6 snapshots from growing past the 200 MiB budget.
	constexpr size_t PDP_ROLLBACK_BUFFER_BYTES = 40 * 1024 * 1024;
	static bool UsesPdpBufferPool() {
		return Memory::g_MemorySize == 32 * 1024 * 1024 && g_Config.bEnableTekken6Rollback &&
			!g_Config.bTekken6RollbackVerifyCorrections && g_paramSFO.GetDiscID() == "ULUS10466";
	}
	// The first restore of a match also decoded every game function to rehash it
	// (~28ms on a Vivo, ~1ms once cached). Fill that cache from the RAM a restore
	// sees: captures save it without replacement hooks or JIT ops, so clear and
	// restore both exactly as they do.
	static void PrimePdpFunctionHashes() {
		if (MIPSAnalyst::FunctionHashSourcesPrimed()) return;
		auto savedReplacements = SaveAndClearReplacements();
		std::vector<u32> savedBlocks;
		if (MIPSComp::jit) savedBlocks = MIPSComp::jit->SaveAndClearEmuHackOps();
		MIPSAnalyst::PrimeFunctionHashSources();
		if (MIPSComp::jit) MIPSComp::jit->RestoreSavedEmuHackOps(savedBlocks);
		RestoreSavedReplacements(savedReplacements);
	}
#endif
	bool PreparePdpRollbackMemoryStep() {
#ifdef PDP_ROLLBACK_BUFFER_POOL
		if (!UsesPdpBufferPool()) return true;
		// A new match has no recycled buffers. Android maps new memory page by page on
		// first write, so touch them here; BeginPdpRollbackTimeline takes them over.
		auto &cache = PdpRoundBufferCache();
		if (cache.SpareCount() < cache.MaxSpareBuffers()) {
			std::vector<u8> buffer;
			buffer.resize(PDP_ROLLBACK_BUFFER_BYTES);
			if (cache.RecycleCaptureBuffer(buffer)) return false;
		}
		PrimePdpFunctionHashes();
#endif
		return true;
	}
	size_t GetPdpRollbackCachedBufferBytes() {
#ifdef PDP_ROLLBACK_BUFFER_POOL
		return PdpRoundBufferCache().SpareBytes();
#else
		return 0;
#endif
	}
	static void RecyclePdpRoundBuffers(const PdpRollbackTimelinePtr &timeline) {
#ifdef PDP_ROLLBACK_BUFFER_POOL
		if (!timeline->reuseRecoveryBuffer || !timeline->FlatStorage() || timeline->failed ||
			timeline->replaying || timeline->Count() || timeline->replayRootFlat) return;
		auto &cache = PdpRoundBufferCache();
		cache.RecycleCaptureBuffer(timeline->scratch);
		cache.RecycleCaptureBuffer(timeline->headBytes);
		cache.RecycleCaptureBuffer(timeline->spareHeadBytes);
		while (timeline->flatStore.SpareBytes()) {
			std::vector<u8> buffer;
			timeline->flatStore.PrepareCaptureBuffer(&buffer);
			cache.RecycleCaptureBuffer(buffer);
		}
#endif
	}

	static bool PdpTimelineError(std::string *error, const char *message) {
		if (error) *error = message;
		return false;
	}
	static bool PdpTimelineBoundary(const PdpRollbackTimelinePtr &timeline, std::string *error) {
		if (!timeline || timeline->ended || timeline->failed || __NetAdhocPdpEffectsFailed(timeline->window) ||
			timeline->discID != g_paramSFO.GetDiscID() || __CtrlGetRollbackStats(timeline->controls).failed) {
			return PdpTimelineError(error, "PDP history is absent, closed, failed or belongs to another game");
		}
		return PdpSnapshotBoundary(error);
	}
	static bool RetirePdpTimeline(const PdpRollbackTimelinePtr &timeline, std::string *error) {
		// A corrected branch has newer capture IDs but may refer to earlier
		// journal positions. Retire by position, never by capture ID or frame.
		if (timeline->replaying) return true;
		AdhocPdpEffectMarkPtr oldest;
		CtrlRollbackMarkPtr oldestControls;
		u64 minimum = UINT64_MAX, minimumControls = UINT64_MAX;
		for (const auto &entry : timeline->frames) {
			u64 position;
			if (!__NetAdhocPdpMarkPosition(timeline->window, entry.second.mark, &position)) {
				timeline->RecordFailure("A retained PDP history position became invalid");
				return PdpTimelineError(error, timeline->failureReason.c_str());
			}
			if (position < minimum) { oldest = entry.second.mark; minimum = position; }
			if (!__CtrlRollbackMarkPosition(timeline->controls, entry.second.controls, &position)) {
				timeline->RecordFailure("A retained controller history position became invalid");
				return PdpTimelineError(error, timeline->failureReason.c_str());
			}
			if (position < minimumControls) { oldestControls = entry.second.controls; minimumControls = position; }
		}
		std::string detail;
		if (!__NetAdhocRetirePdpEffects(timeline->window, oldest, &detail) ||
			!__CtrlRetireRollbackHistory(timeline->controls, oldestControls, &detail)) {
			timeline->RecordFailure(detail.empty() ? "PDP/controller history retirement failed" : detail);
			return PdpTimelineError(error, timeline->failureReason.c_str());
		}
		return true;
	}

	bool BeginPdpRollbackTimeline(PdpRollbackTimelinePtr *out, size_t maxSnapshots, size_t pageBudgetBytes, std::string *error, PdpRollbackStorage storage) {
		AdhocControlLease controlLease;
		if (!controlLease.Held()) { if (error) *error = "Ad Hoc control worker is busy; checkpoint was not changed"; return false; }
		if (!out || maxSnapshots < 2 || maxSnapshots > 16 || pageBudgetBytes < 32 * 1024 * 1024 ||
			pageBudgetBytes > 512 * 1024 * 1024 || !PdpSnapshotBoundary(error)) {
			return PdpTimelineError(error, "PDP history requires an eligible boundary, 2..16 snapshots and 32..512 MiB budget");
		}
		size_t spareBuffers = 1;
#ifdef PDP_ROLLBACK_BUFFER_POOL
		// Retain initialized buffers across confirmed-root retirement bursts.
		// The flat store charges cached and retained capacities to the same budget.
		if (storage == PdpRollbackStorage::OwnedFlat && UsesPdpBufferPool()) {
			spareBuffers = std::min<size_t>(5, maxSnapshots);
		}
#endif
		auto timeline = std::make_shared<PdpRollbackTimeline>(maxSnapshots, pageBudgetBytes, storage, spareBuffers);
		if (!__NetAdhocStartPdpEffects(&timeline->window, error)) return false;
		if (!__CtrlStartRollbackHistory(&timeline->controls, error)) {
			__NetAdhocStopPdpEffects(timeline->window, nullptr);
			return false;
		}
		timeline->discID = g_paramSFO.GetDiscID();
#ifdef PDP_ROLLBACK_BUFFER_POOL
		if (timeline->reuseRecoveryBuffer && timeline->FlatStorage()) {
			auto &cache = PdpRoundBufferCache();
			while (cache.SpareBytes()) {
				std::vector<u8> buffer;
				cache.PrepareCaptureBuffer(&buffer);
				timeline->flatStore.RecycleCaptureBuffer(buffer);
			}
			timeline->roundRecycledBytes = timeline->flatStore.SpareBytes();
			// Whatever PreparePdpRollbackMemoryStep did not do before the round start.
			while (timeline->flatStore.SpareCount() < timeline->flatStore.MaxSpareBuffers()) {
				std::vector<u8> buffer;
				buffer.resize(PDP_ROLLBACK_BUFFER_BYTES);
				if (!timeline->flatStore.RecycleCaptureBuffer(buffer)) break;
				++timeline->prefaultedBuffers;
			}
			PrimePdpFunctionHashes();
		} else ClearPdpRollbackBufferCache();
#endif
		*out = std::move(timeline);
		return true;
	}

	static CChunkFileReader::Error SavePdpTimelineState(const PdpRollbackTimelinePtr &timeline, SaveStart &state, std::vector<u8> *bytes) {
		RollbackStateSaveScope saveScope;
		const bool reserved = timeline->FlatStorage() && Memory::g_MemorySize == 32 * 1024 * 1024 &&
			g_Config.bEnableTekken6Rollback && !g_Config.bTekken6RollbackVerifyCorrections &&
			!g_Config.bTekken6RollbackTerminalProbe && g_paramSFO.GetDiscID() == "ULUS10466";
		if (!reserved) return CChunkFileReader::MeasureAndSavePtr(state, bytes);
		constexpr size_t limit = 40 * 1024 * 1024;
		if (bytes->capacity() < limit) bytes->reserve(limit);
		// Preserve the full machine image and recovery head. Skip the redundant
		// sizing pass only with checked writes into the reserved PSP32 capacity.
		return CChunkFileReader::SaveToReservedPtr(state, bytes, limit);
	}

	static bool CopyPdpTimelineMemory(void *, u8 *destination, const u8 *source, size_t bytes);
	static std::atomic<u64> g_deltaCompared{0}, g_deltaChangedPages{0}, g_deltaTotalPages{0}, g_deltaMaxChanged{0}, g_deltaIdGap{0}, g_deltaUs{0};
	static std::atomic<u64> g_trackAttachFailures{0}, g_trackVerified{0}, g_trackTrackedPages{0}, g_trackActualPages{0}, g_trackMissedPages{0};
	static std::atomic<u64> g_trackPartialCaptures{0}, g_trackFullCaptures{0}, g_trackCopiedPages{0}, g_trackCaptureRepairs{0},
		g_trackPartialRestores{0}, g_trackSkippedRestorePages{0};
	static std::atomic<u64> g_diagSamples{0}, g_diagCopiedBlocks{0}, g_diagDiff4K{0}, g_diagDiff16K{0}, g_diagDiff32K{0}, g_diagVramDiff4K{0};
	static u64 g_diagPartialCount = 0;  // CPU owner thread only
	// v1.0.7 VRAM tracking: partial captures/restores, 4 KiB pages they copied, self-check repairs.
	static std::atomic<u64> g_vramPartialCaptures{0}, g_vramCapturePages{0}, g_vramPartialRestores{0}, g_vramRestorePages{0}, g_vramRepairs{0};
	static uint32_t g_restoreVramSession = 0, g_restoreVramGeneration = 0;  // RestoreMaskScope
	// Restores of a tracked checkpoint: 4 KiB pages that may differ from it. Set
	// by the CPU owner for one restore; its helper threads read it during it.
	static const std::vector<uint8_t> *g_restoreMayDiffer = nullptr;
	static bool BuildRestoreMask(uint32_t session, uint32_t generation, size_t bytes, std::vector<uint8_t> *mask) {
		const auto &tracker = RollbackWriteTracker::Global();
		if (!g_Config.bRollbackWriteTracking || !generation || !tracker.Armed() || session != tracker.Session() ||
			tracker.Bytes() != bytes || tracker.PageSize() < 4096 || tracker.PageSize() % 4096) return false;
		const size_t pages = (bytes + 4095) / 4096, ratio = tracker.PageSize() / 4096;
		mask->assign(pages, 0);
		u64 skipped = 0;
		for (size_t page = 0; page < pages; ++page) {
			(*mask)[page] = tracker.Changed(page / ratio, generation) ? 1 : 0;
			if (!(*mask)[page]) ++skipped;
		}
		g_trackPartialRestores.fetch_add(1); g_trackSkippedRestorePages.fetch_add(skipped);
		return true;
	}
	static bool ProtectRamPages(void *address, size_t bytes, bool writable) {
		return Memory::ProtectRamRange(address, bytes, writable);
	}
	// The PSP RAM image and its three mirrors (uncached, kernel, uncached kernel).
	static bool AttachRamTracker() {
		auto &tracker = RollbackWriteTracker::Global();
		if (tracker.Attached()) return true;
#ifdef MASKED_PSP_MEMORY
		return false;
#else
		if (!Memory::base || !Memory::g_MemorySize) return false;
		const uint8_t *views[4] = {Memory::base + 0x08000000, Memory::base + 0x48000000, Memory::base + 0x88000000, Memory::base + 0xC8000000};
		// At least 64 KB: the default moved from 16 to 64 KB, but installs that saved the
		// old value kept 16 KB and took ~2x the write faults (phones, 2026-12 reports).
		// v1.0.7 (2026-12-21) retest of 16 KB: ~2x the faults and no smaller copy
		// (1,200 vs 1,063 4 KiB pages per checkpoint): the game rewrites whole
		// structures with mostly unchanged values, and tracking sees writes, not changes.
		const size_t pageSize = RollbackWriteTracker::TrackingBlockBytes((size_t)GetMemoryProtectPageSize(),
			std::max(64, g_Config.iRollbackWriteTrackingBlockKB));
		if (!tracker.Attach(views, 4, Memory::g_MemorySize, pageSize, ProtectRamPages)) {
			g_trackAttachFailures.fetch_add(1);
			return false;
		}
		return true;
#endif
	}
	static bool ProtectVramPages(void *address, size_t bytes, bool writable) {
		return ProtectMemoryPages(address, bytes, writable ? (MEM_PROT_READ | MEM_PROT_WRITE) : MEM_PROT_READ);
	}
	// v1.0.7: PSP VRAM and its seven mirrors (MemMap views: 0x04000000-0x04600000
	// and the uncached 0x44000000-0x44600000), tracked like RAM.
	static bool AttachVramTracker() {
		auto &tracker = RollbackWriteTracker::Vram();
		if (tracker.Attached()) return true;
#ifdef MASKED_PSP_MEMORY
		return false;
#else
		if (!Memory::base) return false;
		const uint8_t *views[8] = {
			Memory::base + 0x04000000, Memory::base + 0x04200000, Memory::base + 0x04400000, Memory::base + 0x04600000,
			Memory::base + 0x44000000, Memory::base + 0x44200000, Memory::base + 0x44400000, Memory::base + 0x44600000};
		const size_t pageSize = RollbackWriteTracker::TrackingBlockBytes((size_t)GetMemoryProtectPageSize(), 16);
		return tracker.Attach(views, 8, Memory::VRAM_SIZE, pageSize, ProtectVramPages);
#endif
	}
	PdpRollbackWriteTrackerStats GetPdpRollbackWriteTrackerStats() {
		const auto &tracker = RollbackWriteTracker::Global();
		PdpRollbackWriteTrackerStats stats;
		stats.attached = tracker.Attached();
		stats.attachFailures = g_trackAttachFailures.load(); stats.intervals = tracker.Intervals(); stats.faults = tracker.Faults();
		stats.prepares = tracker.Prepares(); stats.markerOpens = tracker.MarkerOpens();
		stats.verified = g_trackVerified.load(); stats.trackedPages = g_trackTrackedPages.load();
		stats.actualPages = g_trackActualPages.load(); stats.missedPages = g_trackMissedPages.load(); stats.pageSize = tracker.PageSize();
		stats.partialCaptures = g_trackPartialCaptures.load(); stats.fullCaptures = g_trackFullCaptures.load();
		stats.copiedPages = g_trackCopiedPages.load(); stats.captureRepairs = g_trackCaptureRepairs.load();
		stats.partialRestores = g_trackPartialRestores.load(); stats.skippedRestorePages = g_trackSkippedRestorePages.load();
		stats.diagSamples = g_diagSamples.load(); stats.diagCopiedBlocks = g_diagCopiedBlocks.load();
		stats.diagDiff4K = g_diagDiff4K.load(); stats.diagDiff16K = g_diagDiff16K.load(); stats.diagDiff32K = g_diagDiff32K.load();
		stats.diagVramDiff4K = g_diagVramDiff4K.load();
		stats.vramAttached = RollbackWriteTracker::Vram().Attached(); stats.vramFaults = RollbackWriteTracker::Vram().Faults();
		stats.vramPartialCaptures = g_vramPartialCaptures.load(); stats.vramCapturePages = g_vramCapturePages.load();
		stats.vramPartialRestores = g_vramPartialRestores.load(); stats.vramRestorePages = g_vramRestorePages.load();
		stats.vramRepairs = g_vramRepairs.load();
		stats.pins = RollbackWriteTracker::Global().Pins(); stats.pinnedBlocks = RollbackWriteTracker::Global().PinnedBlocks();
		return stats;
	}
	PdpRollbackCaptureDeltaStats GetPdpRollbackCaptureDeltaStats() {
		return {g_deltaCompared.load(), g_deltaChangedPages.load(), g_deltaTotalPages.load(), g_deltaMaxChanged.load(), g_deltaIdGap.load(), g_deltaUs.load()};
	}
	// Measurement only: RAM pages that differ from the previous checkpoint.
	static void MeasureCaptureDelta(PdpRollbackTimeline &timeline, uint64_t captureID, size_t ramOffset) {
		const auto previousFrame = timeline.frames.find(timeline.lastCapture);
		if (previousFrame == timeline.frames.end() || ramOffset == SIZE_MAX || previousFrame->second.ramOffset == SIZE_MAX) return;
		const auto previous = timeline.flatStore.ReadFrame(timeline.lastCapture);
		const auto current = timeline.flatStore.ReadFrame(captureID);
		const size_t bytes = Memory::g_MemorySize, previousOffset = previousFrame->second.ramOffset;
		if (!previous || !current || previousOffset + bytes > previous->size() || ramOffset + bytes > current->size()) return;
		const double started = time_now_d();
		constexpr size_t PAGE = 4096;
		u64 changed = 0, missed = 0;
		// v1.0.6 phase 1: every page that really changed must have been tracked.
		auto &tracker = RollbackWriteTracker::Global();
		const uint32_t since = previousFrame->second.trackGeneration;
		const bool verify = since && previousFrame->second.trackSession == tracker.Session() && tracker.Attached() && tracker.PageSize() >= PAGE;
		for (size_t offset = 0; offset < bytes; offset += PAGE) {
			if (memcmp(previous->data() + previousOffset + offset, current->data() + ramOffset + offset, std::min(PAGE, bytes - offset)) != 0) {
				++changed;
				if (verify && !tracker.Changed(offset / tracker.PageSize(), since)) ++missed;
			}
		}
		if (verify) {
			u64 tracked = 0;
			for (size_t page = 0; page < tracker.Pages(); ++page)
				if (tracker.Changed(page, since)) ++tracked;
			g_trackVerified.fetch_add(1); g_trackTrackedPages.fetch_add(tracked * (tracker.PageSize() / PAGE));
			g_trackActualPages.fetch_add(changed); g_trackMissedPages.fetch_add(missed);
		}
		g_deltaCompared.fetch_add(1); g_deltaChangedPages.fetch_add(changed); g_deltaTotalPages.fetch_add((bytes + PAGE - 1) / PAGE);
		u64 maxSeen = g_deltaMaxChanged.load();
		while (changed > maxSeen && !g_deltaMaxChanged.compare_exchange_weak(maxSeen, changed)) {}
		g_deltaIdGap.fetch_add(captureID - timeline.lastCapture);
		g_deltaUs.fetch_add((u64)((time_now_d() - started) * 1000000.0));
	}
	bool CapturePdpRollbackTimeline(const PdpRollbackTimelinePtr &timeline, uint64_t captureID, std::string *error) {
		AdhocControlLease controlLease;
		if (!controlLease.Held()) { if (error) *error = "Ad Hoc control worker is busy; checkpoint was not changed"; return false; }
		if (!PdpTimelineBoundary(timeline, error)) return false;
		if ((timeline->captured && captureID <= timeline->lastCapture) ||
			timeline->Count() == timeline->MaxSnapshots()) {
			return PdpTimelineError(error, "PDP history capture order or snapshot capacity exceeded");
		}
		if (timeline->FlatStorage()) {
			// R8: Prefer the spare buffer with the newest write-tracker generation so
			// incremental capture diffs against the most recent snapshot instead of a stale one.
			const uint32_t curSession = RollbackWriteTracker::Global().Session();
			timeline->flatStore.PrepareCaptureBufferRanked(&timeline->scratch, [&](const uint8_t *ptr) -> uint32_t {
				const auto it = timeline->bufferStamps.find(ptr);
				if (it != timeline->bufferStamps.end() && it->second.session == curSession)
					return it->second.generation;
				return 0;
			});
			// Avoid geometric capacity growth when a small kernel-state change
			// expands an otherwise reusable PSP32 snapshot buffer.
			if (timeline->scratch.capacity() < 40 * 1024 * 1024) {
				timeline->scratch.reserve(40 * 1024 * 1024);
			}
		}
		PdpRollbackTimeline::Frame frame;
		if (!__NetAdhocMarkPdpEffects(timeline->window, &frame.mark, error) ||
			!__CtrlMarkRollbackHistory(timeline->controls, &frame.controls, error)) return false;
		SaveStart state;
		state.pdpWindow = timeline->window.get();
		timeline->captureStages.clear();
		state.timings = &timeline->captureStages;
		struct MemoryCapture {
			PdpRollbackTimeline &timeline;
			RollbackSnapshotStore::CopyReuse reuse;
			bool used = false;
			static bool Copy(void *context, u8 *destination, const u8 *source, size_t bytes) {
				auto &capture = *static_cast<MemoryCapture *>(context);
				const uintptr_t begin = (uintptr_t)capture.timeline.scratch.data(), address = (uintptr_t)destination;
				if (address < begin || address - begin > capture.timeline.scratch.size()) return false;
				capture.used = true;
				const size_t offset = address - begin;
				auto &store = capture.timeline.store;
				auto &scratch = capture.timeline.scratch;
				if (bytes < 4 * 1024 * 1024 || !g_threadManager.IsInitialized() || g_threadManager.GetNumLooperThreads() < 2)
					return store.CopyForCapture(scratch, offset, source, bytes, &capture.reuse);
				// Initialize the proof on its owner thread. Workers touch disjoint
				// serialized pages while all guest-memory writers remain quiescent.
				if (!store.CopyForCapture(scratch, offset, source, 0, &capture.reuse)) return false;
				constexpr size_t page = RollbackSnapshotStore::SNAPSHOT_PAGE_BYTES;
				const size_t split = (offset + bytes / 2) / page * page - offset;
				std::atomic<unsigned> completed{0};
				auto *counter = RunParallel(&g_threadManager, [&](int index, int) {
					const size_t start = index ? split : 0, count = index ? bytes - split : split;
					if (store.CopyForCapture(scratch, offset + start, source + start, count, &capture.reuse))
						completed.fetch_or(1U << index, std::memory_order_relaxed);
				}, 2);
				if (counter) counter->WaitAndRelease();
				return completed.load(std::memory_order_relaxed) == 3;
			}
		} memory{*timeline};
		const Memory::StateMemoryCopy copy{&memory, MemoryCapture::Copy};
		// v1.0.6: the new tracking interval starts before RAM is copied, so any
		// write from here on (any thread) is re-copied by a later checkpoint.
		const u8 *const bufferData = timeline->scratch.data();
		const size_t bufferSize = timeline->scratch.size();
		uint32_t trackGeneration = 0, trackSession = 0, vramGeneration = 0, vramSession = 0;
		double trackProtectUs = -1.0;
		if (g_Config.bRollbackWriteTracking && timeline->FlatStorage() && !timeline->trackingFailed && AttachRamTracker()) {
			// Timed (report stage "track_protect"): re-protecting RAM costs one
			// protect call per run of non-marker blocks per mirror, plus waiting
			// for kernel reads in flight.
			const double protectStarted = time_now_d();
			trackGeneration = RollbackWriteTracker::Global().BeginInterval();
			trackProtectUs = (time_now_d() - protectStarted) * 1000000.0;
			trackSession = trackGeneration ? RollbackWriteTracker::Global().Session() : 0;
			if (!trackGeneration) {
				timeline->trackingFailed = true;
				g_trackAttachFailures.fetch_add(1);
			}
			// v1.0.7: VRAM's interval starts here too, before VRAM is copied. A failure
			// only means full VRAM copies (generation 0), as before.
			if (trackGeneration && AttachVramTracker()) {
				vramGeneration = RollbackWriteTracker::Vram().BeginInterval();
				vramSession = vramGeneration ? RollbackWriteTracker::Vram().Session() : 0;
			}
		} else if (g_Config.bRollbackWriteTracking && timeline->FlatStorage() && !timeline->trackingFailed &&
			!RollbackWriteTracker::Global().Attached()) {
			timeline->trackingFailed = true;  // could not attach (counted)
		}
		PdpRollbackTimeline::BufferStamp reuse;
		{
			const auto stamp = timeline->bufferStamps.find(bufferData);
			if (trackGeneration && stamp != timeline->bufferStamps.end() && stamp->second.session == trackSession &&
				stamp->second.generation && stamp->second.size == bufferSize)
				reuse = stamp->second;
			timeline->bufferStamps.erase(bufferData);  // About to be overwritten.
		}
		// Full copy, or only the pages written since the buffer's own checkpoint.
		struct FlatCapture {
			std::vector<u8> &scratch;
			PdpRollbackTimeline::BufferStamp reuse;
			bool snapshotSideStrip = false;
			bool vramSample = false;  // diagnostics: compare the VRAM copy that follows a sampled RAM copy
			bool vramTracked = false;  // this capture began a VRAM tracking interval
			size_t vramOffset = SIZE_MAX;
			size_t ramOffset = SIZE_MAX;
			// Report stages "capture_ram_copy" / "capture_strip": splits the RAM part of
			// memory(write) so the copy and the emuhack strip can be measured apart.
			double ramCopyUs = -1.0, stripUs = -1.0;
			static bool Copy(void *context, u8 *destination, const u8 *source, size_t bytes) {
				auto &flat = *static_cast<FlatCapture *>(context);
				const bool ram = bytes == Memory::g_MemorySize && destination >= flat.scratch.data() &&
					destination + bytes <= flat.scratch.data() + flat.scratch.size();
				if (!ram) {
					// Diagnostics: VRAM follows RAM at a fixed offset, so after a partial
					// RAM capture the reused buffer still holds that older checkpoint's VRAM.
					if (flat.vramSample && bytes == Memory::VRAM_SIZE && destination >= flat.scratch.data() &&
						destination + bytes <= flat.scratch.data() + flat.scratch.size()) {
						u64 differ = 0;
						for (size_t at = 0; at < bytes; at += 4096)
							if (memcmp(destination + at, source + at, 4096) != 0) ++differ;
						g_diagVramDiff4K.fetch_add(differ);
					}
					flat.vramSample = false;
					if (bytes != Memory::VRAM_SIZE || destination < flat.scratch.data() || destination + bytes > flat.scratch.data() + flat.scratch.size())
						return CopyPdpTimelineMemory(nullptr, destination, source, bytes);
					// v1.0.7: VRAM, like RAM: only the blocks written since this reused
					// buffer's checkpoint. VRAM is not stripped (no JIT code lives there).
					flat.vramOffset = destination - flat.scratch.data();
					const auto &vram = RollbackWriteTracker::Vram();
					if (!flat.vramTracked || !flat.reuse.vramGeneration || flat.reuse.vramOffset != flat.vramOffset ||
						flat.reuse.vramSession != vram.Session() || !vram.Attached() || vram.Bytes() != bytes)
						return CopyPdpTimelineMemory(nullptr, destination, source, bytes);
					const size_t vramPage = vram.PageSize();
					u64 vramCopied = 0;
					for (size_t index = 0; index < vram.Pages(); ++index) {
						if (!vram.Changed(index, flat.reuse.vramGeneration)) continue;
						memcpy(destination + index * vramPage, source + index * vramPage, vramPage);
						++vramCopied;
					}
					g_vramPartialCaptures.fetch_add(1); g_vramCapturePages.fetch_add(vramCopied * (vramPage / 4096));
					if (g_Config.bRollbackMeasureDirtyPages && memcmp(destination, source, bytes) != 0) {
						// Self-check (testing): a missed VRAM page is repaired, never kept.
						g_vramRepairs.fetch_add(1);
						return CopyPdpTimelineMemory(nullptr, destination, source, bytes);
					}
					return true;
				}
				flat.ramOffset = destination - flat.scratch.data();
				const auto &tracker = RollbackWriteTracker::Global();
				const double copyStarted = time_now_d();
				// copiedRuns: the RAM byte ranges this checkpoint copied (partial
				// capture), or null for a full copy. v1.0.7: JIT tags are stripped
				// only there; the rest of a reused buffer was stripped when it was
				// copied and RAM there has not been written since (tags included:
				// marker writes are tracked, RollbackWriteTracker).
				auto stripSnapshot = [&](const std::vector<std::pair<size_t, size_t>> *copiedRuns) {
					const double stripStarted = time_now_d();
					flat.ramCopyUs = (stripStarted - copyStarted) * 1000000.0;
					if (!flat.snapshotSideStrip) return;
					if (MIPSComp::jit && MIPSComp::jit->GetBlockCache()) {
						if (copiedRuns && copiedRuns->size() <= 512)
							MIPSComp::jit->GetBlockCache()->StripEmuHackOpsInBuffer(destination, bytes, *copiedRuns);
						else
							MIPSComp::jit->GetBlockCache()->StripEmuHackOpsInBuffer(destination, bytes);
					}
					StripReplacedInstructionsInBuffer(destination, bytes);
					flat.stripUs = (time_now_d() - stripStarted) * 1000000.0;
				};
				if (!flat.reuse.generation || flat.reuse.ramOffset != flat.ramOffset || tracker.Bytes() != bytes) {
					g_trackFullCaptures.fetch_add(1);
					const bool ok = CopyPdpTimelineMemory(nullptr, destination, source, bytes);
					if (ok) stripSnapshot(nullptr);
					return ok;
				}
				const size_t page = tracker.PageSize();
				u64 copied = 0;
				static thread_local std::vector<std::pair<size_t, size_t>> copiedRuns;
				copiedRuns.clear();
				// Diagnostics, every 8th partial capture: which pieces of each copied
				// block really differ from the reused (older) checkpoint.
				const bool sample = page >= 32768 && page % 32768 == 0 && (++g_diagPartialCount % 8) == 0;
				u64 diff4 = 0, diff16 = 0, diff32 = 0, sampledBlocks = 0;
				for (size_t index = 0; index < tracker.Pages(); ++index) {
					if (!tracker.Changed(index, flat.reuse.generation)) continue;
					if (sample) {
						++sampledBlocks;
						bool piece16 = false, piece32 = false;
						for (size_t sub = 0; sub < page; sub += 4096) {
							if (sub % 16384 == 0) { diff16 += piece16; piece16 = false; }
							if (sub % 32768 == 0) { diff32 += piece32; piece32 = false; }
							if (memcmp(destination + index * page + sub, source + index * page + sub, 4096) != 0) {
								++diff4; piece16 = piece32 = true;
							}
						}
						diff16 += piece16; diff32 += piece32;
					}
					memcpy(destination + index * page, source + index * page, page);
					++copied;
					if (!copiedRuns.empty() && copiedRuns.back().second == index * page) copiedRuns.back().second += page;
					else copiedRuns.emplace_back(index * page, (index + 1) * page);
				}
				g_trackPartialCaptures.fetch_add(1); g_trackCopiedPages.fetch_add(copied * (page / 4096));
				if (sample) {
					g_diagSamples.fetch_add(1); g_diagCopiedBlocks.fetch_add(sampledBlocks);
					g_diagDiff4K.fetch_add(diff4); g_diagDiff16K.fetch_add(diff16); g_diagDiff32K.fetch_add(diff32);
					flat.vramSample = true;
				}
				if (g_Config.bRollbackMeasureDirtyPages && memcmp(destination, source, bytes) != 0) {
					// Self-check (testing): a missed page is repaired, never kept.
					g_trackCaptureRepairs.fetch_add(1);
					const bool ok = CopyPdpTimelineMemory(nullptr, destination, source, bytes);
					if (ok) stripSnapshot(nullptr);
					return ok;
				}
				stripSnapshot(&copiedRuns);
				return true;
			}
		} flatCapture{timeline->scratch, reuse, timeline->FlatStorage() && !g_Config.bRollbackMeasureDirtyPages};
		flatCapture.vramTracked = vramGeneration != 0;
		const Memory::StateMemoryCopy flatCopy{&flatCapture, FlatCapture::Copy};
		state.memoryCopy = timeline->FlatStorage() ? &flatCopy : &copy;
		// R3: Strip BOTH JIT EMUHACKs and HLE replacements inside the snapshot buffer only,
		// avoiding live RAM mutation (2.77 ms) and permanent MarkerWrite32 on static .text pages.
		if (flatCapture.snapshotSideStrip) {
			state.keepJitMarkers = true;
		}
		// Both policies capture RAM while JIT patches are cleared. Flat snapshots
		// require complete bytes; only the paged policy may retain copy proofs.
		const auto saved = SavePdpTimelineState(timeline, state, &timeline->scratch);
		for (const auto &stage : timeline->captureStages)
			timeline->AddCaptureTiming(stage.name, stage.mode, stage.milliseconds * 1000.0);
		if (trackProtectUs >= 0.0)
			timeline->AddCaptureTiming("track_protect", PointerWrap::MODE_NOOP, trackProtectUs);
		if (flatCapture.ramCopyUs >= 0.0)
			timeline->AddCaptureTiming("capture_ram_copy", PointerWrap::MODE_NOOP, flatCapture.ramCopyUs);
		if (flatCapture.stripUs >= 0.0)
			timeline->AddCaptureTiming("capture_strip", PointerWrap::MODE_NOOP, flatCapture.stripUs);
		double started = time_now_d();
		const bool decoders = saved == CChunkFileReader::ERROR_NONE && __AtracCaptureRollbackDecoders(&frame.decoders);
		timeline->AddCaptureTiming("atrac_clone", PointerWrap::MODE_NOOP, (time_now_d() - started) * 1000000.0);
		started = time_now_d();
		const bool sas = decoders && __SasCaptureRollbackState(&frame.sas) && __KernelCaptureRollbackThreadRuntime(&frame.runtime);
		timeline->AddCaptureTiming("sas_clone", PointerWrap::MODE_NOOP, (time_now_d() - started) * 1000000.0);
		if (!sas) {
			return PdpTimelineError(error, "PDP history state, native audio or thread runtime capture failed");
		}
		started = time_now_d();
		const auto captured = timeline->FlatStorage() ? timeline->flatStore.CaptureOwned(captureID, timeline->scratch) :
			timeline->store.Capture(captureID, timeline->scratch, memory.used ? &memory.reuse : nullptr);
		timeline->AddCaptureTiming(timeline->FlatStorage() ? "flat_store" : "page_store", PointerWrap::MODE_NOOP,
			(time_now_d() - started) * 1000000.0);
		if (captured != RollbackSnapshotStore::Result::Stored) {
			return PdpTimelineError(error, "PDP history page budget or capture capacity exceeded");
		}
		frame.ramOffset = flatCapture.ramOffset;
		frame.trackGeneration = trackGeneration;
		frame.trackSession = trackSession;
		frame.vramGeneration = flatCapture.vramOffset != SIZE_MAX ? vramGeneration : 0;
		frame.vramSession = frame.vramGeneration ? vramSession : 0;
		if (trackGeneration && frame.ramOffset != SIZE_MAX && RollbackWriteTracker::Global().Session() == trackSession) {
			// The stored frame keeps this buffer; once released and reused, the
			// next checkpoint copies only what was written after this one.
			const auto lease = timeline->flatStore.ReadFrame(captureID);
			if (lease && lease->data() == bufferData)
				timeline->bufferStamps[bufferData] = {trackSession, trackGeneration, frame.ramOffset, lease->size(),
					frame.vramSession, frame.vramGeneration, frame.vramGeneration ? flatCapture.vramOffset : SIZE_MAX};
		}
		if (g_Config.bRollbackMeasureDirtyPages && timeline->FlatStorage() && timeline->captured)
			MeasureCaptureDelta(*timeline, captureID, frame.ramOffset);
		timeline->frames.emplace(captureID, std::move(frame));
		timeline->lastCapture = captureID;
		timeline->captured = true;
		return true;
	}

	static RollbackMemoryCopyPolicy &PdpTimelineCopyPolicy() {
		// R5: Enable measured owner-vs-helper copy policy on all platforms (Android big.LITTLE + Windows).
		static thread_local RollbackMemoryCopyPolicy policy;
		return policy;
	}
	PdpRollbackMemoryCopyStats GetPdpRollbackMemoryCopyStats() {
		const auto stats = PdpTimelineCopyPolicy().GetStats();
		return {stats.bytes, stats.parts, stats.revision, stats.ownerSamples, stats.helperSamples,
			stats.ownerMedianUs, stats.helperMedianUs, stats.preferred == RollbackMemoryCopyPolicy::Mode::Owner, stats.calibrating};
	}
	static bool CopyPdpTimelineMemory(void *context, u8 *destination, const u8 *source, size_t bytes) {
		if (context) static_cast<TextureCacheCommon *>(context)->InspectRollbackRestoreMemory(destination, source, bytes,
			g_restoreMayDiffer && bytes == Memory::g_MemorySize && g_restoreMayDiffer->size() * 4096 >= bytes ? g_restoreMayDiffer->data() : nullptr);
		// v1.0.7: restoring tracked VRAM rewrites only the blocks written since the
		// target checkpoint; every other block still holds that checkpoint's bytes.
		if (bytes == Memory::VRAM_SIZE && g_restoreVramGeneration && destination == Memory::GetPointerUnchecked(PSP_GetVidMemBase())) {
			auto &vram = RollbackWriteTracker::Vram();
			if (vram.Armed() && vram.Session() == g_restoreVramSession && vram.Bytes() == bytes) {
				const size_t page = vram.PageSize();
				u64 restored = 0;
				for (size_t index = 0; index < vram.Pages(); ++index) {
					if (!vram.Changed(index, g_restoreVramGeneration)) continue;
					vram.PrepareHostWrite(destination + index * page, page);  // open it without a fault; marks it written
					memcpy(destination + index * page, source + index * page, page);
					++restored;
				}
				g_vramPartialRestores.fetch_add(1); g_vramRestorePages.fetch_add(restored * (page / 4096));
				if (g_Config.bRollbackMeasureDirtyPages && memcmp(destination, source, bytes) != 0) {
					g_vramRepairs.fetch_add(1);  // self-check: never keep a missed page
					vram.PrepareHostWrite(destination, bytes);
					memcpy(destination, source, bytes);
				}
				return true;
			}
		}
		if (bytes < 4 * 1024 * 1024 || !g_threadManager.IsInitialized() || g_threadManager.GetNumLooperThreads() < 2) {
			memcpy(destination, source, bytes);
			return true;
		}
		int parts = std::min(4, g_threadManager.GetNumLooperThreads() + 1);
		RollbackMemoryCopyPolicy *policy = nullptr;
		auto mode = RollbackMemoryCopyPolicy::Mode::Helpers;
		if (bytes == 32 * 1024 * 1024 && Memory::g_MemorySize == bytes &&
			g_Config.bEnableTekken6Rollback && g_paramSFO.GetDiscID() == "ULUS10466") {
			policy = &PdpTimelineCopyPolicy();
			mode = policy->Choose(bytes, parts);
		}
		const double started = policy ? time_now_d() : 0;
		if (mode == RollbackMemoryCopyPolicy::Mode::Owner) {
			memcpy(destination, source, bytes);
			policy->Observe(mode, (time_now_d() - started) * 1000000.0);
			return true;
		}
		std::atomic<unsigned> completed{0};
		auto copy = [&](int index, int total) {
			const size_t slice = bytes / total, offset = slice * index;
			const size_t count = index == total - 1 ? bytes - offset : slice;
			memcpy(destination + offset, source + offset, count);
			completed.fetch_or(1U << index, std::memory_order_relaxed);
		};
		// R5: Always use RunParallelWithCaller so 2-3 core CPUs never overflow compute slices onto PoolW IO 0.
		auto *counter = RunParallelWithCaller(&g_threadManager, copy, parts);
		if (counter) counter->WaitAndRelease();
		const bool copied = completed.load(std::memory_order_relaxed) == (1U << parts) - 1;
		if (policy && copied) policy->Observe(mode, (time_now_d() - started) * 1000000.0);
		return copied;
	}
	static const Memory::StateMemoryCopy pdpTimelineMemoryCopy{nullptr, CopyPdpTimelineMemory};

	// Rollback restore of PSP RAM: only blocks that differ are written (see
	// RollbackRestoreCopy.h). Byte-for-byte the same result as a full copy.
	static std::atomic<u64> g_restoreCount{0}, g_restoreBytes{0}, g_restoreChangedBytes{0}, g_restoreTotalUs{0};
	static RollbackMemoryCopyPolicy &PdpRestoreCopyPolicy() {
		// Separate from the capture copy: compare-and-copy has its own timing.
		static thread_local RollbackMemoryCopyPolicy policy;
		return policy;
	}
	static bool CopyPdpTimelineRestoreMemory(void *context, u8 *destination, const u8 *source, size_t bytes) {
		const uint8_t *mayDiffer = g_restoreMayDiffer && bytes == Memory::g_MemorySize &&
			g_restoreMayDiffer->size() * 4096 >= bytes ? g_restoreMayDiffer->data() : nullptr;
		if (context) static_cast<TextureCacheCommon *>(context)->InspectRollbackRestoreMemory(destination, source, bytes, mayDiffer);
		const double started = time_now_d();
		const size_t blocks = RollbackRestoreCopy::BlockCount(bytes);
		std::atomic<u64> changed{0};
		int parts = 1;
		auto mode = RollbackMemoryCopyPolicy::Mode::Owner;
		RollbackMemoryCopyPolicy *policy = nullptr;
		if (bytes >= 4 * 1024 * 1024 && g_threadManager.IsInitialized() && g_threadManager.GetNumLooperThreads() >= 2) {
			parts = std::min(4, g_threadManager.GetNumLooperThreads() + 1);
			policy = &PdpRestoreCopyPolicy();
			mode = policy->Choose(bytes, parts);
		}
		auto run = [&](int index, int total) {
			const size_t first = blocks * index / total, end = blocks * (index + 1) / total;
			changed.fetch_add(RollbackRestoreCopy::CopyChangedBlocks(destination, source, bytes, first, end,
				RollbackRestoreCopy::BLOCK_BYTES == 4096 ? mayDiffer : nullptr), std::memory_order_relaxed);
		};
		if (mode == RollbackMemoryCopyPolicy::Mode::Owner || parts < 2) {
			run(0, 1);
		} else {
			std::atomic<unsigned> completed{0};
			auto job = [&](int index, int total) {
				run(index, total);
				completed.fetch_or(1U << index, std::memory_order_relaxed);
			};
			auto *counter = RunParallelWithCaller(&g_threadManager, job, parts);
			if (counter) counter->WaitAndRelease();
			// Any slice that did not run (no worker) is done here; finished slices
			// are never repeated.
			for (int index = 0; index < parts; ++index) {
				if (!(completed.load(std::memory_order_relaxed) & (1U << index))) run(index, parts);
			}
		}
		const double us = (time_now_d() - started) * 1000000.0;
		if (policy) policy->Observe(mode, us);
		g_restoreCount.fetch_add(1, std::memory_order_relaxed);
		g_restoreBytes.fetch_add(bytes, std::memory_order_relaxed);
		g_restoreChangedBytes.fetch_add(changed.load(std::memory_order_relaxed), std::memory_order_relaxed);
		g_restoreTotalUs.fetch_add((u64)us, std::memory_order_relaxed);
		return true;
	}

	PdpRollbackRestoreCopyStats GetPdpRollbackRestoreCopyStats() {
		return {g_restoreCount.load(), g_restoreBytes.load(), g_restoreChangedBytes.load(), g_restoreTotalUs.load()};
	}

	// Restores the replay root while saving into the deferred recovery head
	// only the RAM blocks that differ (one pass instead of two full copies).
	struct MergedHeadRestore {
		PdpRollbackTimeline &timeline;
		TextureCacheCommon *textures;
		static bool Copy(void *context, u8 *destination, const u8 *source, size_t bytes) {
			auto &merge = *static_cast<MergedHeadRestore *>(context);
			auto &t = merge.timeline;
			const bool ram = !t.headRamMerged && (
				(t.headRamDeferred && destination == t.headRamGuest && bytes == t.headRamBytes && t.headRamOffset + bytes <= t.headBytes.size()) ||
				(t.headSkipped && bytes >= 4 * 1024 * 1024 && bytes == Memory::g_MemorySize && destination == Memory::GetPointerUnchecked(PSP_GetKernelMemoryBase())));
			if (!ram) {
				// Never overwrite RAM the deferred head still needs.
				if (t.headRamDeferred && !t.headRamMerged && bytes == t.headRamBytes && !t.CompleteHeadRam()) return false;
				return CopyPdpTimelineMemory(merge.textures, destination, source, bytes);
			}
			const double started = time_now_d();
			const uint8_t *mayDiffer = g_restoreMayDiffer && g_restoreMayDiffer->size() * 4096 >= bytes ? g_restoreMayDiffer->data() : nullptr;
			if (merge.textures) merge.textures->InspectRollbackRestoreMemory(destination, source, bytes, mayDiffer);
			// R5: Pre-open dirty destination pages via PrepareHostWrite BEFORE parallel memcpy so
			// MergedHeadRestore never triggers a multi-threaded SIGSEGV/VirtualProtect fault storm
			// while still safely bumping generations_[page] for incremental capture correctness.
			if (RollbackWriteTracker::Global().Armed()) {
				if (mayDiffer) {
					const size_t numPages = bytes / 4096;
					size_t runStart = SIZE_MAX;
					for (size_t p = 0; p <= numPages; ++p) {
						const bool dirty = p < numPages && mayDiffer[p] != 0;
						if (dirty && runStart == SIZE_MAX) runStart = p;
						else if (!dirty && runStart != SIZE_MAX) {
							RollbackWriteTracker::PrepareHostWrite(destination + runStart * 4096, (p - runStart) * 4096);
							runStart = SIZE_MAX;
						}
					}
				} else {
					RollbackWriteTracker::PrepareHostWrite(destination, bytes);
				}
			}
			const size_t blocks = RollbackHeadDelta::BlockCount(bytes);
			t.headRamSaved.assign(blocks, 0);
			u8 *head = t.headSkipped ? nullptr : (t.headBytes.data() + t.headRamOffset);
			int parts = 1;
			RollbackMemoryCopyPolicy *policy = nullptr;
			auto mode = RollbackMemoryCopyPolicy::Mode::Owner;
			if (bytes >= 4 * 1024 * 1024 && g_threadManager.IsInitialized() && g_threadManager.GetNumLooperThreads() >= 2) {
				parts = std::min(4, g_threadManager.GetNumLooperThreads() + 1);
				policy = &PdpRestoreCopyPolicy();
				mode = policy->Choose(bytes, parts);
				if (mode == RollbackMemoryCopyPolicy::Mode::Owner) parts = 1;
			}
			std::atomic<unsigned> completed{0};
			std::atomic<size_t> rewritten{0}, emuhackDiffs{0};
			// v1.0.6 kept-code restore (Core/RollbackRestoreSkip.h): code blocks
			// that differ only by JIT tags stay as they are, if verified below.
			JitBlockCache *jitBlocks = MIPSComp::jit ? MIPSComp::jit->GetBlockCache() : nullptr;
			const bool keepCode = g_Config.bRollbackKeepUnchangedCode && jitBlocks;
			auto run = [&](int index, int total) {
				const size_t first = blocks * index / total, end = blocks * (index + 1) / total;
				size_t partEmuhacks = 0;
				rewritten.fetch_add(RollbackHeadDelta::RestoreBlocks(destination, source, head, t.headRamSaved.data(), bytes, first, end,
					mayDiffer, keepCode, &partEmuhacks), std::memory_order_relaxed);
				emuhackDiffs.fetch_add(partEmuhacks, std::memory_order_relaxed);
				completed.fetch_or(1U << index, std::memory_order_relaxed);
			};
			if (parts > 1) {
				auto *counter = RunParallelWithCaller(&g_threadManager, run, parts);
				if (counter) counter->WaitAndRelease();
			}
			// A range that never ran (or no workers) is done here; ranges that ran
			// are never repeated (that would clear their marks).
			for (int index = 0; index < parts; ++index) {
				if (!(completed.load(std::memory_order_relaxed) & (1U << index))) run(index, parts);
			}
			if (policy) policy->Observe(mode, (time_now_d() - started) * 1000000.0);
			if (keepCode) {
				size_t keptBlocks = 0;
				for (uint8_t mark : t.headRamSaved) keptBlocks += mark == RollbackHeadDelta::KEPT_EMUHACK_ONLY ? 1 : 0;
				const bool verified = !keptBlocks ||
					jitBlocks->VerifyKeptRollbackTags(source, destination, t.headRamSaved.data(), bytes, emuhackDiffs.load());
				if (verified) {
					RollbackRestoreSkip::Counters().keptBlocks.fetch_add(keptBlocks, std::memory_order_relaxed);
					auto &skip = RollbackRestoreSkip::Current();
					skip.marks = t.headRamSaved.data();
					skip.root = source;
					skip.bytes = bytes;
					skip.active = true;
				} else {
					// Some kept difference is not a valid JIT tag over the root's own
					// instruction: restore those blocks exactly, as before v1.0.6.
					for (size_t block = 0; block < blocks; ++block) {
						if (t.headRamSaved[block] != RollbackHeadDelta::KEPT_EMUHACK_ONLY) continue;
						const size_t offset = block * RollbackHeadDelta::BLOCK_BYTES;
						const size_t count = std::min(RollbackHeadDelta::BLOCK_BYTES, bytes - offset);
						memcpy(destination + offset, source + offset, count);
						t.headRamSaved[block] = 0;  // now equal to the root (head = root there)
					}
					RollbackRestoreSkip::Counters().fallbacks.fetch_add(1, std::memory_order_relaxed);
				}
			}
			t.headRamRoot = source;
			t.headRamRootLease = t.replayRootFlat;
			t.headRamMerged = true;
			const double elapsedUs = (time_now_d() - started) * 1000000.0;
			t.AddCaptureTiming("recovery_head_merged_restore", PointerWrap::MODE_NOOP, elapsedUs);
			// v1.0.6: how much RAM a correction really changes (16 KiB blocks).
			g_restoreCount.fetch_add(1, std::memory_order_relaxed);
			g_restoreBytes.fetch_add(bytes, std::memory_order_relaxed);
			g_restoreChangedBytes.fetch_add(rewritten.load() * RollbackHeadDelta::BLOCK_BYTES, std::memory_order_relaxed);
			g_restoreTotalUs.fetch_add((u64)elapsedUs, std::memory_order_relaxed);
			return true;
		}
	};

	// Sets the "may differ" page mask for the restore loops while in scope.
	struct RestoreMaskScope {
		std::vector<uint8_t> mask;
		RestoreMaskScope(uint32_t session, uint32_t generation, uint32_t vramSession = 0, uint32_t vramGeneration = 0) {
			if (BuildRestoreMask(session, generation, Memory::g_MemorySize, &mask)) g_restoreMayDiffer = &mask;
			g_restoreVramSession = vramSession; g_restoreVramGeneration = vramGeneration;
		}
		~RestoreMaskScope() { g_restoreMayDiffer = nullptr; g_restoreVramSession = g_restoreVramGeneration = 0; }
	};
	static bool LoadPdpTimelineState(const PdpRollbackTimelinePtr &timeline, const std::vector<u8> &bytes, std::string *error, bool retainJitCode = false, bool mergeHead = false) {
		RollbackStateLoadScope loadScope;
		SaveStart state;
		state.pdpWindow = timeline->window.get();
		state.retainJitCode = retainJitCode && g_Config.bEnableTekken6Rollback;
		// Only owned Tekken replay loads use this host cache optimization. The
		// normal savestate path and its serialized GPU/RAM state are unchanged.
		auto *textures = state.retainJitCode && IsRollbackGameSupported(g_paramSFO.GetDiscID()) && gpu ?
			gpu->GetTextureCacheCommon() : nullptr;
		struct TextureRestoreScope {
			TextureCacheCommon *cache;
			explicit TextureRestoreScope(TextureCacheCommon *c) : cache(c) { if (cache) cache->BeginRollbackRestore(); }
			~TextureRestoreScope() { if (cache) cache->CancelRollbackRestore(); }
		} textureScope(textures);
		const Memory::StateMemoryCopy restoreCopy{textures, CopyPdpTimelineRestoreMemory};
		MergedHeadRestore merged{*timeline, textures};
		const Memory::StateMemoryCopy mergedCopy{&merged, MergedHeadRestore::Copy};
		state.memoryCopy = mergeHead && (timeline->headRamDeferred || timeline->headSkipped) ? &mergedCopy : &restoreCopy;
		std::vector<RestoreStageTiming> stages;
		state.timings = &stages;
		// MODE_READ does not modify the serialized image, including borrowed roots.
		const auto result = CChunkFileReader::LoadPtr(const_cast<u8 *>(bytes.data()), bytes.size(), state, error);
		// The kept-code hand-off is for this load's JIT re-proof only (it clears
		// it itself; not reached if the JIT cache was reset instead).
		RollbackRestoreSkip::Current() = RollbackRestoreSkip::Info{};
		for (const auto &stage : stages)
			timeline->AddCaptureTiming(stage.name, stage.mode, stage.milliseconds * 1000.0);
		return result == CChunkFileReader::ERROR_NONE;
	}

	bool RestorePdpRollbackTimeline(const PdpRollbackTimelinePtr &timeline, uint64_t captureID, std::string *error, bool boundedFutureControllerSample) {
		AdhocControlLease controlLease;
		if (!controlLease.Held()) { if (error) *error = "Ad Hoc control worker is busy; checkpoint was not changed"; return false; }
		if (!PdpTimelineBoundary(timeline, error) || timeline->replaying) return false;
		auto frame = timeline->frames.find(captureID);
		const double rootStarted = time_now_d();
		if (frame == timeline->frames.end() || !timeline->SetReplayRoot(captureID)) {
			return PdpTimelineError(error, "PDP history capture ID is not retained");
		}
		timeline->AddCaptureTiming(timeline->FlatStorage() ? "root_borrow" : "root_materialize", PointerWrap::MODE_NOOP,
			(time_now_d() - rootStarted) * 1000000.0);
		const bool skipRecoveryHead = g_Config.bEnableTekken6Rollback && g_Config.bRollbackEndMatchOnFailure &&
			!g_Config.bTekken6RollbackVerifyCorrections && !g_Config.bTekken6RollbackTerminalProbe;
		timeline->controllerReplayHeadTicks = boundedFutureControllerSample ? CoreTiming::GetTicks(currentMIPS) : 0;
		const u64 effectHead = __NetAdhocPdpEffectPosition(timeline->window);
		timeline->ResetHeadRam();
		if (skipRecoveryHead) {
			// Normal live rollback ends the match on a rollback fault instead of
			// restoring a pre-correction recovery head, so skip the ~2-3.5 ms head
			// capture and its RAM copy while keeping MergedHeadRestore + kept-code JIT skip.
			timeline->headBytes.clear();
			timeline->headDecoders.clear();
			timeline->headSas = {};
			timeline->headSkipped = true;
		} else {
			const double headStarted = time_now_d();
			// Keep initialized bytes when reusing the previous recovery head.
			if (timeline->headBytes.empty()) {
				timeline->headBytes.swap(timeline->spareHeadBytes);
				// Keep a prepared spare head; replacing it freed 40MiB mid-correction.
				if (timeline->reuseRecoveryBuffer && timeline->headBytes.capacity() < 40 * 1024 * 1024)
					timeline->flatStore.PrepareCaptureBuffer(&timeline->headBytes);
			}
			if (timeline->reuseRecoveryBuffer && timeline->headBytes.capacity() < 40 * 1024 * 1024) {
				// PSP32 state can grow slightly as kernel objects change. Reserve room
				// before resize instead of copying a full head into a doubled allocation.
				timeline->headBytes.reserve(40 * 1024 * 1024);
			}
			timeline->AddCaptureTiming("recovery_head_buffer_prepare", PointerWrap::MODE_NOOP, (time_now_d() - headStarted) * 1000000.0);
			SaveStart head;
			head.pdpWindow = timeline->window.get();
			// The main RAM range is filled in by the merged restore (and completed
			// only if a recovery needs it); everything else is copied as before.
			struct HeadCapture {
				PdpRollbackTimeline &timeline;
				static bool Copy(void *context, u8 *destination, const u8 *source, size_t bytes) {
					auto &t = static_cast<HeadCapture *>(context)->timeline;
					const uintptr_t begin = (uintptr_t)t.headBytes.data(), address = (uintptr_t)destination;
					const bool ram = !t.headRamDeferred && bytes >= 4 * 1024 * 1024 && bytes == Memory::g_MemorySize &&
						source == Memory::GetPointerUnchecked(PSP_GetKernelMemoryBase()) &&
						address >= begin && address - begin + bytes <= t.headBytes.capacity();
					if (!ram) return CopyPdpTimelineMemory(nullptr, destination, source, bytes);
					t.headRamDeferred = true;
					t.headRamOffset = address - begin;
					t.headRamBytes = bytes;
					t.headRamGuest = source;
					return true;
				}
			} headCapture{*timeline};
			const Memory::StateMemoryCopy headCopy{&headCapture, HeadCapture::Copy};
			head.memoryCopy = g_Config.bEnableTekken6Rollback ? &headCopy : &pdpTimelineMemoryCopy;
			// Deferred head RAM: no JIT marker clear/restore (see SaveStart). Verification
			// modes keep the old path, so their images stay comparable.
			head.keepJitMarkers = g_Config.bEnableTekken6Rollback && !g_Config.bTekken6RollbackVerifyCorrections &&
				!g_Config.bTekken6RollbackTerminalProbe;
			timeline->ForgetBuffer(timeline->headBytes);  // Head contents are not a checkpoint.
			const auto headSaved = SavePdpTimelineState(timeline, head, &timeline->headBytes);
			// The deferred range must lie inside the saved image, or there is no head.
			const bool headRangeValid = !timeline->headRamDeferred ||
				timeline->headRamOffset + timeline->headRamBytes <= timeline->headBytes.size();
			if (headSaved != CChunkFileReader::ERROR_NONE || !headRangeValid ||
				!__AtracCaptureRollbackDecoders(&timeline->headDecoders) || !__SasCaptureRollbackState(&timeline->headSas) ||
				!__KernelCaptureRollbackThreadRuntime(&timeline->headRuntime)) {
				timeline->headBytes.clear();
				timeline->headDecoders.clear();
				timeline->headSas = {};
				timeline->ResetHeadRam();
				return PdpTimelineError(error, "PDP recovery head capture failed; guest state was not restored");
			}
			timeline->AddCaptureTiming("recovery_head_capture", PointerWrap::MODE_NOOP, (time_now_d() - headStarted) * 1000000.0);
		}
		std::function<bool()> headReady;
		if (boundedFutureControllerSample) headReady = [window = timeline->window, effectHead] {
			return __NetAdhocPdpEffectPosition(window) == effectHead;
		};
		if (!__NetAdhocSealPdpEffects(timeline->window, error) ||
			!__CtrlReplayRollbackHistory(timeline->controls, frame->second.controls, false, error, timeline->controllerReplayHeadTicks, std::move(headReady)) ||
			!__NetAdhocBeginPdpRestoreAt(timeline->window, frame->second.mark, error)) {
			timeline->RecordFailure("PDP/controller replay setup failed");
			return false;
		}
		std::string detail;
		auto stage = [&](bool restored, const char *name) { if (!restored && detail.empty()) detail = name; return restored; };
		// v1.0.6: only RAM written since the root checkpoint can differ from it.
		RestoreMaskScope restoreMask(frame->second.trackSession, frame->second.trackGeneration, frame->second.vramSession, frame->second.vramGeneration);
		if (!stage(LoadPdpTimelineState(timeline, timeline->ReplayRoot(), &detail, true, true), "serialized machine state") ||
			!stage(__KernelRestoreRollbackThreadRuntime(frame->second.runtime), "kernel thread runtime") ||
			!stage(__AtracRestoreRollbackDecoders(frame->second.decoders), "ATRAC decoder state") ||
			!stage(__SasRestoreRollbackState(frame->second.sas), "SAS audio state") ||
			!stage(__NetAdhocReplayPdpEffects(timeline->window, &detail), "PDP replay baseline")) {
			timeline->RecordFailure("Machine or native runtime restore failed");
			__NetAdhocFailPdpRestore(timeline->window, error);
			if (error && !detail.empty()) *error += ": " + detail;
			return false;
		}
		timeline->replaying = true;
		return true;
	}

	bool RestartPdpRollbackTimelineReplay(const PdpRollbackTimelinePtr &timeline, uint64_t captureID, std::string *error) {
		AdhocControlLease controlLease;
		if (!controlLease.Held()) return PdpTimelineError(error, "Ad Hoc control worker is busy; replay was not restarted");
		if (!PdpTimelineBoundary(timeline, error) || !timeline->replaying || (!timeline->headSkipped && timeline->headBytes.empty())) return false;
		const auto frame = timeline->frames.find(captureID);
		if (frame == timeline->frames.end())
			return PdpTimelineError(error, "PDP replay restart capture is not retained");
		if (timeline->replayRootID != captureID || timeline->ReplayRoot().empty()) {
			if (!timeline->CompleteHeadRam())
				return PdpTimelineError(error, "PDP recovery head could not be completed before a root change");
			if (!timeline->SetReplayRoot(captureID))
				return PdpTimelineError(error, "PDP replay restart capture is not retained");
		}
		if (!__CtrlCanFinishRollbackHistory(timeline->controls, error) ||
			!__NetAdhocBeginPdpReplayRestart(timeline->window, frame->second.mark, error)) return false;
		if (!__CtrlReplayRollbackHistory(timeline->controls, frame->second.controls, true, error, timeline->controllerReplayHeadTicks)) {
			timeline->RecordFailure("Controller replay restart failed");
			return __NetAdhocFailPdpRestore(timeline->window, error);
		}
		std::string detail;
		// The independent literal input path still replays every update. Its
		// compiled instructions pass the same exact source/policy checks.
		auto stage = [&](bool restored, const char *name) { if (!restored && detail.empty()) detail = name; return restored; };
		RestoreMaskScope restoreMask(frame->second.trackSession, frame->second.trackGeneration, frame->second.vramSession, frame->second.vramGeneration);
		if (!stage(LoadPdpTimelineState(timeline, timeline->ReplayRoot(), &detail, true), "serialized machine state") ||
			!stage(__KernelRestoreRollbackThreadRuntime(frame->second.runtime), "kernel thread runtime") ||
			!stage(__AtracRestoreRollbackDecoders(frame->second.decoders), "ATRAC decoder state") ||
			!stage(__SasRestoreRollbackState(frame->second.sas), "SAS audio state") ||
			!stage(__NetAdhocReplayPdpEffects(timeline->window, &detail), "PDP replay baseline")) {
			timeline->RecordFailure("Machine or native runtime replay restart failed");
			__NetAdhocFailPdpRestore(timeline->window, error);
			if (error && !detail.empty()) *error += ": " + detail;
			return false;
		}
		return true;
	}

	bool FinishPdpRollbackTimelineReplay(const PdpRollbackTimelinePtr &timeline, std::string *error) {
		if (!PdpTimelineBoundary(timeline, error) || !timeline->replaying) return false;
		if (!__CtrlCanFinishRollbackHistory(timeline->controls, error) ||
			!__NetAdhocResumePdpEffects(timeline->window, error) || !__CtrlFinishRollbackHistory(timeline->controls, error)) {
			timeline->RecordFailure("PDP/controller replay completion failed");
			return false;
		}
		timeline->replaying = false;
		timeline->replayRootFlat.reset();
		timeline->replayRootID = 0;
		timeline->headBytes.swap(timeline->spareHeadBytes);
		timeline->headBytes.clear();
		timeline->headDecoders.clear();
		timeline->headSas = {};
		timeline->ResetHeadRam();
		return RetirePdpTimeline(timeline, error);
	}

	static bool PdpRollbackLogicalInputCut(const PdpRollbackTimelinePtr &timeline, uint32_t sequence, uint32_t localSlot, std::string *error) {
		if (!PdpTimelineBoundary(timeline, error) || !timeline->replaying || !Core_IsExecutionBoundary()) return false;
		struct Reader {
			bool CanRead(u32 address, u32 bytes) const { return Memory::IsValidRange(address, bytes); }
			u32 Word(u32 address) const { return Memory::ReadUnchecked_U32(address); }
			u8 Byte(u32 address) const { return Memory::ReadUnchecked_U8(address); }
			u32 Instruction(u32 address) const { return Memory::Read_Instruction(address, true).encoding; }
		};
		Tekken6Rollback::ReadinessCut cut;
		if (!Tekken6Rollback::InspectReadinessWithRemoteLag(timeline->discID, Memory::g_MemorySize,
			{currentMIPS->pc, currentMIPS->r[MIPS_REG_A0], currentMIPS->r[MIPS_REG_V0]}, Reader{}, Tekken6Rollback::MAX_REMOTE_LAG, &cut) ||
			cut.localSlot != localSlot || cut.slots[0].sequence != sequence || cut.slots[1].sequence != sequence) {
			return PdpTimelineError(error, "Logical PDP head is not the verified native input cut and expected pair sequence");
		}
		return true;
	}
	bool ArmPdpRollbackControllerTailAtInputCut(const PdpRollbackTimelinePtr &timeline, uint32_t sequence, uint32_t localSlot, std::string *error) {
		return PdpRollbackLogicalInputCut(timeline, sequence, localSlot, error) && __CtrlArmRollbackFutureSample(timeline->controls, error);
	}
	bool FinishPdpRollbackTimelineAtInputCut(const PdpRollbackTimelinePtr &timeline, uint32_t sequence, uint32_t localSlot, std::string *error, bool requireReference) {
		if (!PdpRollbackLogicalInputCut(timeline, sequence, localSlot, error)) return false;
		if (!__CtrlArmRollbackFutureSample(timeline->controls, error)) return false;
		if (!__CtrlCanFinishRollbackHistory(timeline->controls, error) ||
			!__NetAdhocResumePdpEffectsAtQuiescentCut(timeline->window, error)) return false;
		if (!__CtrlFinishRollbackHistory(timeline->controls, error, requireReference)) {
			timeline->RecordFailure("Controller input-cut replay completion failed");
			return false;
		}
		timeline->replaying = false;
		timeline->replayRootFlat.reset();
		timeline->replayRootID = 0;
		timeline->headBytes.swap(timeline->spareHeadBytes);
		timeline->headBytes.clear();
		timeline->headDecoders.clear();
		timeline->headSas = {};
		timeline->ResetHeadRam();
		return RetirePdpTimeline(timeline, error);
	}

	bool ReleasePdpRollbackTimeline(const PdpRollbackTimelinePtr &timeline, uint64_t captureID, std::string *error) {
		if (!PdpTimelineBoundary(timeline, error)) return false;
		auto entry = timeline->frames.find(captureID);
		if (entry == timeline->frames.end() || !timeline->Release(captureID)) {
			return PdpTimelineError(error, "PDP history release ID is not retained");
		}
		timeline->frames.erase(entry);
		return RetirePdpTimeline(timeline, error);
	}

	bool RetireUnreferencedPdpRollbackTimeline(const PdpRollbackTimelinePtr &timeline, std::string *error) {
		if (!PdpTimelineBoundary(timeline, error) || timeline->replaying || timeline->Count() || !timeline->frames.empty())
			return PdpTimelineError(error, "Only an unreferenced live timeline may retire its confirmed effects");
		return RetirePdpTimeline(timeline, error);
	}

	bool EndPdpRollbackTimeline(const PdpRollbackTimelinePtr &timeline, std::string *error) {
		if (!timeline || timeline->ended || __CtrlGetRollbackStats(timeline->controls).replaying ||
			!__NetAdhocStopPdpEffects(timeline->window, error) || !__CtrlEndRollbackHistory(timeline->controls, error)) return false;
		timeline->frames.clear();
		std::vector<u8>().swap(timeline->replayRootBytes);
		timeline->replayRootFlat.reset();
		timeline->replayRootID = 0;
		RecyclePdpRoundBuffers(timeline);
		timeline->ClearStores();
		std::vector<u8>().swap(timeline->scratch);
		std::vector<u8>().swap(timeline->headBytes);
		std::vector<u8>().swap(timeline->spareHeadBytes);
		timeline->headDecoders.clear();
		timeline->headSas = {};
		timeline->ResetHeadRam();
		timeline->ended = true;
		RollbackWriteTracker::DetachAll();
		return true;
	}

	bool AbandonPdpRollbackTimeline(const PdpRollbackTimelinePtr &timeline, std::string *error) {
		if (!timeline || timeline->ended) return PdpTimelineError(error, "No open PDP history to abandon");
		if (timeline->headRestoreStarted) return PdpTimelineError(error, "Head recovery already rewrote part of the machine");
		if (!Core_IsStepping() && !Core_IsExecutionBoundary()) return PdpTimelineError(error, "PDP history abandon needs a stopped CPU");
		if (!__NetAdhocAbandonPdpEffects(timeline->window, error) || !__CtrlRecoverRollbackHistory(timeline->controls, error))
			return false;
		timeline->frames.clear();
		timeline->ClearStores();
		RecyclePdpRoundBuffers(timeline);
		std::vector<u8>().swap(timeline->scratch);
		std::vector<u8>().swap(timeline->replayRootBytes);
		timeline->replayRootFlat.reset();
		timeline->replayRootID = 0;
		std::vector<u8>().swap(timeline->headBytes);
		std::vector<u8>().swap(timeline->spareHeadBytes);
		timeline->headDecoders.clear();
		timeline->headSas = {};
		timeline->ResetHeadRam();
		timeline->bufferStamps.clear();
		timeline->replaying = false;
		timeline->failed = false;
		timeline->ended = true;
		RollbackWriteTracker::DetachAll();
		return true;
	}

	bool RecoverPdpRollbackTimeline(const PdpRollbackTimelinePtr &timeline, std::string *error) {
		AdhocControlLease controlLease;
		if (!controlLease.Held()) { if (error) *error = "Ad Hoc control worker is busy; checkpoint was not changed"; return false; }
		{
			// Which check failed (reports): the 2026-11-12 PC stop only said
			// "no recoverable head or its transport/boundary changed".
			const char *why = !timeline ? "no history" : timeline->ended ? "history already ended" :
				timeline->headBytes.empty() ? "no head image" : !timeline->CompleteHeadRam() ? "head RAM incomplete" :
				timeline->discID != g_paramSFO.GetDiscID() ? "disc changed" : nullptr;
			std::string inner;
			if (!why && !PdpSnapshotBoundary(&inner)) why = "not at a snapshot boundary";
			if (!why && !__NetAdhocBeginPdpHeadRecovery(timeline->window, &inner)) why = "network head check failed";
			if (why) {
				if (error) *error = std::string("PDP history has no recoverable head: ") + why + (inner.empty() ? "" : " (" + inner + ")");
				return false;
			}
		}
		timeline->headRestoreStarted = true;
		std::string detail;
		if (!LoadPdpTimelineState(timeline, timeline->headBytes, &detail) ||
			!__KernelRestoreRollbackThreadRuntime(timeline->headRuntime) ||
			!__AtracRestoreRollbackDecoders(timeline->headDecoders) || !__SasRestoreRollbackState(timeline->headSas) ||
			!__NetAdhocFinishPdpHeadRecovery(timeline->window, &detail) || !__CtrlRecoverRollbackHistory(timeline->controls, &detail)) {
			timeline->RecordFailure("Pre-correction machine or native runtime recovery failed");
			return __NetAdhocFailPdpRestore(timeline->window, error);
		}
		timeline->frames.clear();
		timeline->ClearStores();
		std::vector<u8>().swap(timeline->scratch);
		std::vector<u8>().swap(timeline->replayRootBytes);
		timeline->replayRootFlat.reset();
		timeline->replayRootID = 0;
		std::vector<u8>().swap(timeline->headBytes);
		std::vector<u8>().swap(timeline->spareHeadBytes);
		timeline->headDecoders.clear();
		timeline->headSas = {};
		timeline->ResetHeadRam();
		timeline->replaying = false;
		timeline->failed = false;
		timeline->ended = true;
		RollbackWriteTracker::DetachAll();
		return true;
	}

	bool IsPdpRollbackTimelineReplaying(const PdpRollbackTimelinePtr &timeline) {
		return timeline && timeline->replaying;
	}

	PdpRollbackTimelineStats GetPdpRollbackTimelineStats(const PdpRollbackTimelinePtr &timeline) {
		if (!timeline) return {};
		const auto controls = __CtrlGetRollbackStats(timeline->controls);
		return {timeline->Count(), timeline->StorageBytes(), timeline->replaying,
			timeline->failed || __NetAdhocPdpEffectsFailed(timeline->window) || (!timeline->ended && controls.failed),
			__NetAdhocPdpEffectPosition(timeline->window), controls.position, controls.end, controls.replayed,
			__NetAdhocPdpEffectsFailureReason(timeline->window), controls.lastReplayedSamplePosition,
			controls.lastReplayedSampleTicks, controls.lastReplayedSampleValid, timeline->FlatStorage(),
			timeline->FlatStorage() ? timeline->flatStore.RetainedCapacityBytes() : timeline->store.PageBytes(),
			timeline->FlatStorage() ? timeline->flatStore.SpareBytes() : 0, timeline->scratch.size(), controls.tailMatched,
			controls.failureReason, timeline->reuseRecoveryBuffer,
			timeline->headBytes.capacity(), timeline->spareHeadBytes.capacity(), timeline->failureReason, timeline->roundRecycledBytes,
			timeline->prefaultedBuffers, controls.nextReplaySampleTicks, controls.nextReplaySampleValid};
	}

	std::vector<PdpRollbackCaptureTiming> GetPdpRollbackCaptureTimings(const PdpRollbackTimelinePtr &timeline) {
		return timeline ? timeline->captureTimings : std::vector<PdpRollbackCaptureTiming>{};
	}

	// TODO: Should this be configurable?
	// Should only fail if the game hasn't created a framebuffer yet. Some games play video without a framebuffer,
	// we should probably just read back memory then instead (GTA for example). But this is a really unimportant edge case,
	// when in-game it's just not an issue.

	void SaveStart::DoState(PointerWrap &p) {
		const auto mode = p.mode;
		double stageStart = timings ? time_now_d() : 0.0;
		auto mark = [&](const char *name) {
			if (timings) {
				const double now = time_now_d();
				timings->push_back({name, (now - stageStart) * 1000.0, mode});
				stageStart = now;
			}
		};
		// Nothing may still be writing PSP memory while it's saved, or be left to write into what's loaded.
		__UtilityWaitForIO();
		mark("utility_io");
		__SasWaitForMix();
		mark("sound_mix");
		__IoWaitForAsync();
		mark("async_io");
		if (gpu)
			gpu->FlushPendingDrawing();
		mark("gpu_flush");

		auto s = p.Section("SaveStart", 1, 3);
		if (!s)
			return;

		if (s >= 2) {
			// This only increments on save, of course (once, not also in the measuring pass.)
			if (p.mode == p.MODE_WRITE) {
				++saveStateGeneration;
			}
			Do(p, saveStateGeneration);
			// This saves the first git version to create this save state (or generation of save states.)
			if (saveStateInitialGitVersion.empty())
				saveStateInitialGitVersion = PPSSPP_GIT_VERSION;
			Do(p, saveStateInitialGitVersion);
		} else {
			saveStateGeneration = 1;
		}
		if (s >= 3) {
			// Keep track of savedata (not save states) too.
			Do(p, saveDataGeneration);
		} else {
			saveDataGeneration = 0;
		}

		// Gotta do CoreTiming before HLE, but from v3 we've moved it after the memory stuff.
		if (s <= 2) {
			CoreTiming::DoState(p);
		}

		// Memory is a bit tricky when jit is enabled, since there's emuhacks in it.
		// These must be saved before copying out memory and restored after.
		// Rollback already owns a quiescent boundary. Its capture callback controls
		// bounded worker copies; other internal copies stay on this thread. The
		// ordinary savestate copy policy and serialized layout remain unchanged.
		const bool skipLiveMarkerClear = (p.mode == p.MODE_WRITE || p.mode == p.MODE_VERIFY) && keepJitMarkers;
		auto savedReplacements = skipLiveMarkerClear ? std::map<u32, u32>{} : SaveAndClearReplacements();
		struct ModuleRestoreScope {
			bool on;
			ModuleRestoreScope(bool enable, const std::map<u32, u32> *saved) : on(enable) { if (on) __KernelModuleSetRollbackRestore(saved); }
			~ModuleRestoreScope() { if (on) __KernelModuleSetRollbackRestore(nullptr); }
		} moduleRestore(p.mode == p.MODE_READ && retainJitCode, &savedReplacements);
		mark("metadata_replacements");
		if (MIPSComp::jit && (p.mode == p.MODE_WRITE || p.mode == p.MODE_VERIFY) && !keepJitMarkers) {
			if (MIPSComp::jit) {
				// Nested diagnostic rows: "memory" below remains the complete total.
				double started = timings ? time_now_d() : 0.0;
				auto detail = [&](const char *name) {
					if (timings) {
						const double now = time_now_d();
						timings->push_back({name, (now - started) * 1000.0, mode});
						started = now;
					}
				};
				const auto savedBlocks = MIPSComp::jit->SaveAndClearEmuHackOps();
				detail("memory_jit_clear");
				Memory::DoState(p, pdpWindow == nullptr, memoryCopy);
				detail("memory_compare_copy");
				MIPSComp::jit->RestoreSavedEmuHackOps(savedBlocks);
				detail("memory_jit_restore");
			} else {
				Memory::DoState(p, pdpWindow == nullptr, memoryCopy);
			}
		} else {
			Memory::DoState(p, pdpWindow == nullptr, memoryCopy);
		}

		mark("memory");
		if (s >= 3) {
			CoreTiming::DoState(p);
		}

		// Don't bother restoring if reading, we'll deal with that in KernelModuleDoState.
		// In theory, different functions might have been runtime loaded in the state.
		if (p.mode != p.MODE_READ && !skipLiveMarkerClear) {
			RestoreSavedReplacements(savedReplacements);
		}

		MemoryStick_DoState(p);
		mark("timing_and_memstick");
		currentMIPS->DoState(p, pdpWindow != nullptr, retainJitCode);
		mark("cpu");
		HLEDoState(p);
		mark("hle");
		// Break down restore cost without affecting the save stream or normal loads.
		std::function<void(const char *)> kernelMarker;
		if (timings && mode == PointerWrap::MODE_READ) {
			double nestedStart = time_now_d();
			kernelMarker = [&, nestedStart](const char *name) mutable {
				const double now = time_now_d();
				timings->push_back({name, (now - nestedStart) * 1000.0, mode});
				nestedStart = now;
			};
		}
		__KernelDoState(p, pdpWindow, kernelMarker ? &kernelMarker : nullptr);
		mark("kernel");
		Achievements::DoState(p);
		mark("achievements");
		// Kernel object destructors might close open files, so do the filesystem last.
		pspFileSystem.DoState(p);
		mark("filesystem");
		if (p.mode == p.MODE_READ && MIPSComp::jit) MIPSComp::jit->FinishStateLoad();
		mark("jit_source_restore");
	}

	void Enqueue(const SaveState::Operation &op) {
		// These two both refuse the operation, and both say so - dropping it silently just
		// looks like the hotkey didn't work. Callers that ask the same questions themselves
		// return before getting here, so nothing shows a message twice.
		if (NetworkWarnUserIfOnlineAndCantSavestate()) {
			return;
		}
		// Hardcore mode bans loading savestates outright, and saving too unless the user opted
		// back into that.
		if (Achievements::WarnUserIfHardcoreModeActive(op.type == OperationType::Save)) {
			return;
		}

		std::lock_guard<std::mutex> guard(mutex);
		g_pendingOperations.push_back(op);

		// Don't actually run it until next frame.
		// It's possible there might be a duplicate but it won't hurt us.
		needsProcess = true;
	}

	void Load(const Path &filename, int slot, Callback callback) {
		if (NetworkWarnUserIfOnlineAndCantSavestate()) {
			return;
		}

		rewindStates.NotifyState();
		if (coreState == CoreState::CORE_RUNTIME_ERROR)
			Core_Break(BreakReason::SavestateLoad, 0);
		Enqueue(Operation(OperationType::Load, filename, slot, callback));
	}

	void Save(const Path &filename, int slot, Callback callback) {
		if (NetworkWarnUserIfOnlineAndCantSavestate()) {
			return;
		}

		rewindStates.NotifyState();
		if (coreState == CoreState::CORE_RUNTIME_ERROR)
			Core_Break(BreakReason::SavestateSave, 0);
		Enqueue(Operation(OperationType::Save, filename, slot, callback));
	}

	void Verify(Callback callback) {
		Enqueue(Operation(OperationType::Verify, Path(), -1, callback));
	}

	void Rewind(Callback callback) {
		if (coreState == CoreState::CORE_RUNTIME_ERROR)
			Core_Break(BreakReason::SavestateRewind, 0);
		Enqueue(Operation(OperationType::Rewind, Path(), -1, callback));
	}

	bool CanRewind() {
		return !rewindStates.Empty();
	}

	// Slot utilities

	std::string AppendSlotTitle(const std::string &filename, const std::string &title) {
		char slotChar = 0;
		auto detectSlot = [&slotChar, filename](const std::string &ext) {
			if (!endsWith(filename, std::string(".") + ext)) {
				return false;
			}

			// Usually these are slots, let's check the slot # after the last '_'.
			size_t slotNumPos = filename.find_last_of('_');
			if (slotNumPos == filename.npos) {
				return false;
			}

			const size_t extLength = ext.length() + 1;
			// If we take out the extension, '_', etc. we should be left with only a single digit.
			if (slotNumPos + 1 + extLength != filename.length() - 1) {
				return false;
			}

			slotChar = filename[slotNumPos + 1];
			if (slotChar < '0' || slotChar > '8') {
				return false;
			}

			// Change from zero indexed to human friendly.
			slotChar++;
			return true;
		};

		if (detectSlot(STATE_EXTENSION)) {
			return StringFromFormat("%s (%c)", title.c_str(), slotChar);
		}
		if (detectSlot(UNDO_STATE_EXTENSION)) {
			auto sy = GetI18NCategory(I18NCat::SYSTEM);
			// Allow the number to be positioned where it makes sense.
			std::string undo(sy->T("undo %c"));
			return title + " (" + StringFromFormat(undo.c_str(), slotChar) + ")";
		}

		// Couldn't detect, use the filename.
		return title + " (" + filename + ")";
	}

	std::string GetTitle(const Path &filename) {
		std::string title;
		if (CChunkFileReader::GetFileTitle(filename, &title) == CChunkFileReader::ERROR_NONE) {
			if (title.empty()) {
				return filename.GetFilename();
			}

			return AppendSlotTitle(filename.GetFilename(), title);
		}

		// The file can't be loaded - let's note that.
		auto sy = GetI18NCategory(I18NCat::SYSTEM);
		return filename.GetFilename() + " " + std::string(sy->T("(broken)"));
	}

	// TODO: gameFilename is ignored!
	// This means that this must always be called in-game, otherwise it will not work!
	//
	// This particular ID string generation is specific for save states.
	static std::string GenerateFullDiscId(const ParamSFOData &paramSFO) {
		std::string discId = paramSFO.GetValueString("DISC_ID");
		std::string discVer = paramSFO.GetValueString("DISC_VERSION");
		if (discId.empty()) {
			// Should never happen.
			discId = g_paramSFO.GenerateFakeID(Path());
			discVer = "1.00";
		}
		return StringFromFormat("%s_%s", discId.c_str(), discVer.c_str());
	}

	std::string GetGamePrefix(const ParamSFOData &paramSFO) {
		return GenerateFullDiscId(paramSFO);
	}

	// The prefix is always based on GenerateFullDiscId. So we can find these by scanning, too.
	std::string GenerateSaveSlotFilename(std::string_view gamePrefix, int slot, const char *extension) {
		return StringFromFormat("%.*s_%d.%s", STR_VIEW(gamePrefix), slot, extension);
	}

	Path GenerateSaveSlotPath(std::string_view gamePrefix, int slot, const char *extension) {
		std::string filename = GenerateSaveSlotFilename(gamePrefix, slot, extension);
		return GetSysDirectory(DIRECTORY_SAVESTATE) / filename;
	}

	int GetCurrentSlot() {
		return g_Config.iCurrentStateSlot;
	}

	void PrevSlot() {
		g_Config.iCurrentStateSlot = (g_Config.iCurrentStateSlot - 1 + g_Config.iSaveStateSlotCount) % g_Config.iSaveStateSlotCount;
	}

	void NextSlot() {
		g_Config.iCurrentStateSlot = (g_Config.iCurrentStateSlot + 1) % g_Config.iSaveStateSlotCount;
	}

	static void DeleteIfExists(const Path &fn) {
		// Just avoiding error messages.
		File::Delete(fn, true);
	}

	static void RenameIfExists(const Path &from, const Path &to) {
		if (File::Exists(from)) {
			File::Rename(from, to);
		}
	}

	static void SwapIfExists(const Path &from, const Path &to) {
		Path temp = from.WithExtraExtension(".tmp");
		if (File::Exists(from)) {
			File::Rename(from, temp);
			File::Rename(to, from);
			File::Rename(temp, to);
		}
	}

	static void ScheduleSaveScreenshot(const Path &path) {
		std::lock_guard<std::mutex> guard(mutex);
		g_screenshotFailures = 0;

		// Savestate thumbnails don't need to be bigger.
		constexpr int maxResMultiplier = 2;
		ScheduleScreenshot(path, ScreenshotFormat::JPG, ScreenshotType::Display, maxResMultiplier, [path](ScreenshotResult result) {
			switch (result) {
			case ScreenshotResult::ScreenshotNotPossible:
				// Try again soon, for a short while.
				WARN_LOG(Log::SaveState, "Failed to take a screenshot for the savestate! (%s) The savestate will lack an icon.", path.c_str());
				if (coreState != CORE_STEPPING_CPU && g_screenshotFailures++ < SCREENSHOT_FAILURE_RETRIES) {
					// Requeue for next frame (if we were stepping, no point, will just spam errors quickly).
					ScheduleSaveScreenshot(path);
				}
				break;
			case ScreenshotResult::FailedToWriteFile:
			case ScreenshotResult::Success:
				g_screenshotFailures = 0;
				break;
			}
		});
	}

	void LoadSlot(std::string_view gamePrefix, int slot, Callback callback) {
		if (NetworkWarnUserIfOnlineAndCantSavestate()) {
			return;
		}

		Path fn = GenerateSaveSlotPath(gamePrefix, slot, STATE_EXTENSION);
		if (!fn.empty()) {
			// This add only 1 extra state, should we just always enable it?
			if (g_Config.bEnableStateUndo) {
				Path backup = GetSysDirectory(DIRECTORY_SAVESTATE) / LOAD_UNDO_NAME;
				
				std::string prefix(gamePrefix);
				auto saveCallback = [prefix, fn, backup, slot, callback](Status status, std::string_view message, std::string_view metadata) {
					if (status != Status::FAILURE) {
						DeleteIfExists(backup);
						File::Rename(backup.WithExtraExtension(".tmp"), backup);
						g_Config.sStateLoadUndoGame = prefix;
						g_Config.Save("Saving config for savestate last load undo");
					} else {
						ERROR_LOG(Log::SaveState, "Saving load undo state failed: %.*s", (int)message.size(), message.data());
					}
					Load(fn, slot, callback);
				};

				if (!backup.empty()) {
					Save(backup.WithExtraExtension(".tmp"), LOAD_UNDO_SLOT, saveCallback);
				} else {
					ERROR_LOG(Log::SaveState, "Saving load undo state failed. Error in the file system.");
					Load(fn, slot, callback);
				}
			} else {
				Load(fn, slot, callback);
			}
		} else {
			if (callback) {
				auto sy = GetI18NCategory(I18NCat::SYSTEM);
				callback(Status::FAILURE, sy->T("Failed to load state. Error in the file system."), "");
			}
		}
	}

	bool UndoLoad(std::string_view gamePrefix, Callback callback) {
		if (NetworkWarnUserIfOnlineAndCantSavestate()) {
			return false;
		}

		if (g_Config.sStateLoadUndoGame != gamePrefix) {
			if (callback) {
				auto sy = GetI18NCategory(I18NCat::SYSTEM);
				callback(Status::FAILURE, sy->T("Error: load undo state is from a different game"), "");
			}
			return false;
		}

		Path fn = GetSysDirectory(DIRECTORY_SAVESTATE) / LOAD_UNDO_NAME;
		if (!fn.empty()) {
			Load(fn, LOAD_UNDO_SLOT, callback);
			return true;
		} else {
			if (callback) {
				auto sy = GetI18NCategory(I18NCat::SYSTEM);
				callback(Status::FAILURE, sy->T("Failed to load state for load undo. Error in the file system."), "");
			}
			return false;
		}
	}

	void SaveSlot(std::string_view gamePrefix, int slot, Callback callback) {
		if (NetworkWarnUserIfOnlineAndCantSavestate()) {
			return;
		}
		Path fn = GenerateSaveSlotPath(gamePrefix, slot, STATE_EXTENSION);
		Path fnUndo = GenerateSaveSlotPath(gamePrefix, slot, UNDO_STATE_EXTENSION);
		if (!fn.empty()) {
			Path shot = GenerateSaveSlotPath(gamePrefix, slot, SCREENSHOT_EXTENSION);
			std::string prefix(gamePrefix);
			auto renameCallback = [fn, fnUndo, prefix, slot, callback](Status status, std::string_view message, std::string_view metadata) {
				if (status != Status::FAILURE) {
					if (g_Config.bEnableStateUndo) {
						DeleteIfExists(fnUndo);
						RenameIfExists(fn, fnUndo);
						g_Config.sStateUndoLastSaveGame = prefix;
						g_Config.iStateUndoLastSaveSlot = slot;
						g_Config.Save("Saving config for savestate last save undo");
					} else {
						DeleteIfExists(fn);
					}
					File::Rename(fn.WithExtraExtension(".tmp"), fn);
				}
				if (callback) {
					callback(status, message, "");
				}
			};
			// Let's also create a screenshot.
			if (g_Config.bEnableStateUndo) {
				Path shotUndo = GenerateSaveSlotPath(gamePrefix, slot, UNDO_SCREENSHOT_EXTENSION);
				DeleteIfExists(shotUndo);
				RenameIfExists(shot, shotUndo);
			}
			ScheduleSaveScreenshot(shot);
			Save(fn.WithExtraExtension(".tmp"), slot, renameCallback);
		} else {
			if (callback) {
				auto sy = GetI18NCategory(I18NCat::SYSTEM);
				callback(Status::FAILURE, sy->T("Failed to save state. Error in the file system."), "");
			}
		}
		Rescan(gamePrefix);
	}

	bool UndoSaveSlot(std::string_view gamePrefix, int slot) {
		if (NetworkWarnUserIfOnlineAndCantSavestate()) {
			return false;
		}

		Path fnUndo = GenerateSaveSlotPath(gamePrefix, slot, UNDO_STATE_EXTENSION);

		// Do nothing if there's no undo.
		if (File::Exists(fnUndo)) {
			Path fn = GenerateSaveSlotPath(gamePrefix, slot, STATE_EXTENSION);
			Path shot = GenerateSaveSlotPath(gamePrefix, slot, SCREENSHOT_EXTENSION);
			Path shotUndo = GenerateSaveSlotPath(gamePrefix, slot, UNDO_SCREENSHOT_EXTENSION);
			// Swap them so they can undo again to redo.  Mistakes happen.
			SwapIfExists(shotUndo, shot);
			SwapIfExists(fnUndo, fn);
			return true;
		}

		Rescan(gamePrefix);
		return false;
	}

	void DeleteSlot(std::string_view gamePrefix, int slot) {
		Path fn = GenerateSaveSlotPath(gamePrefix, slot, STATE_EXTENSION);
		Path shot = GenerateSaveSlotPath(gamePrefix, slot, SCREENSHOT_EXTENSION);
		Path fnName = GenerateSaveSlotPath(gamePrefix, slot, NAME_EXTENSION);

		if (File::Exists(fn)) {
			DeleteIfExists(fn);
			DeleteIfExists(shot);
			DeleteIfExists(fnName);
		}
		Rescan(gamePrefix);
	}

	bool UndoLastSave(std::string_view gamePrefix) {
		if (NetworkWarnUserIfOnlineAndCantSavestate()) {
			return false;
		}

		if (g_Config.sStateUndoLastSaveGame != gamePrefix)
			return false;

		bool retval = UndoSaveSlot(gamePrefix, g_Config.iStateUndoLastSaveSlot);
		Rescan(gamePrefix);
		return retval;
	}

	void Rescan(std::string_view gamePrefix) {
		// Currently nothing to do here.
		// On Android this would be important to rescan the save state directory.
		std::vector<File::FileInfo> file;

		std::string prefix(gamePrefix);
		prefix += "_";

		if (!File::GetFilesInDir(GetSysDirectory(DIRECTORY_SAVESTATE), &file, nullptr, 0, prefix)) {
			ERROR_LOG(Log::System, "Failed to list savestate directory!");
			return;
		}

		g_files.clear();
		for (const auto &f : file) {
			g_files[f.name] = f.mtime;
		}

		g_lastRescan = time_now_d();
	}

	static bool SaveStateFileExists(std::string_view gamePrefix, int slot, const char *extension) {
		return g_files.find(GenerateSaveSlotFilename(gamePrefix, slot, extension)) != g_files.end();
	}

	bool HasSaveInSlot(std::string_view gamePrefix, int slot) {
		return SaveStateFileExists(gamePrefix, slot, STATE_EXTENSION);
	}

	bool HasUndoSaveInSlot(std::string_view gamePrefix, int slot) {
		return SaveStateFileExists(gamePrefix, slot, UNDO_STATE_EXTENSION);
	}

	bool HasUndoLastSave(std::string_view gamePrefix) {
		if (g_Config.sStateUndoLastSaveGame != gamePrefix)
			return false;

		return HasUndoSaveInSlot(gamePrefix, g_Config.iStateUndoLastSaveSlot);
	}

	bool HasScreenshotInSlot(std::string_view gamePrefix, int slot) {
		return SaveStateFileExists(gamePrefix, slot, SCREENSHOT_EXTENSION);
	}

	bool HasUndoLoad(std::string_view gamePrefix) {
		Path fn = GetSysDirectory(DIRECTORY_SAVESTATE) / LOAD_UNDO_NAME;
		return File::Exists(fn) && g_Config.sStateLoadUndoGame == gamePrefix;
	}

	bool operator < (const tm &t1, const tm &t2) {
		if (t1.tm_year < t2.tm_year) return true;
		if (t1.tm_year > t2.tm_year) return false;
		if (t1.tm_mon < t2.tm_mon) return true;
		if (t1.tm_mon > t2.tm_mon) return false;
		if (t1.tm_mday < t2.tm_mday) return true;
		if (t1.tm_mday > t2.tm_mday) return false;
		if (t1.tm_hour < t2.tm_hour) return true;
		if (t1.tm_hour > t2.tm_hour) return false;
		if (t1.tm_min < t2.tm_min) return true;
		if (t1.tm_min > t2.tm_min) return false;
		if (t1.tm_sec < t2.tm_sec) return true;
		if (t1.tm_sec > t2.tm_sec) return false;
		return false;
	}

	bool operator > (const tm &t1, const tm &t2) {
		if (t1.tm_year > t2.tm_year) return true;
		if (t1.tm_year < t2.tm_year) return false;
		if (t1.tm_mon > t2.tm_mon) return true;
		if (t1.tm_mon < t2.tm_mon) return false;
		if (t1.tm_mday > t2.tm_mday) return true;
		if (t1.tm_mday < t2.tm_mday) return false;
		if (t1.tm_hour > t2.tm_hour) return true;
		if (t1.tm_hour < t2.tm_hour) return false;
		if (t1.tm_min > t2.tm_min) return true;
		if (t1.tm_min < t2.tm_min) return false;
		if (t1.tm_sec > t2.tm_sec) return true;
		if (t1.tm_sec < t2.tm_sec) return false;
		return false;
	}

	bool operator ! (const tm &t1) {
		if (t1.tm_year || t1.tm_mon || t1.tm_mday || t1.tm_hour || t1.tm_min || t1.tm_sec) return false;
		return true;
	}

	int GetNewestSlot(std::string_view gamePrefix) {
		int newestSlot = -1;
		int64_t newestTime = 0;
		for (int i = 0; i < g_Config.iSaveStateSlotCount; i++) {
			auto iter = g_files.find(GenerateSaveSlotFilename(gamePrefix, i, STATE_EXTENSION));
			if (iter != g_files.end()) {
				int64_t mod = iter->second;
				if (mod > newestTime) {
					newestTime = mod;
					newestSlot = i;
				}
			}
		}
		return newestSlot;
	}

	int GetOldestSlot(std::string_view gamePrefix) {
		int oldestSlot = -1;
		int64_t oldestTime = INT64_MAX;
		for (int i = 0; i < g_Config.iSaveStateSlotCount; i++) {
			auto iter = g_files.find(GenerateSaveSlotFilename(gamePrefix, i, STATE_EXTENSION));
			if (iter != g_files.end()) {
				int64_t mod = iter->second;
				if (mod < oldestTime) {
					oldestTime = mod;
					oldestSlot = i;
				}
			}
		}
		return oldestSlot;
	}

	static std::string GetSaveFileDateAsString(const std::string &fn) {
		auto iter = g_files.find(fn);
		if (iter == g_files.end()) {
			return "";
		}
		time_t t = iter->second;
		tm time;
		localtime_r((time_t*)&t, &time);
		char buf[256];
		// TODO: Use local time format instead of the configured PSP format?
		// Americans and some others might not like ISO standard :)
		switch (g_Config.iDateFormat) {
		case PSP_SYSTEMPARAM_DATE_FORMAT_YYYYMMDD:
			strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &time);
			break;
		case PSP_SYSTEMPARAM_DATE_FORMAT_MMDDYYYY:
			strftime(buf, sizeof(buf), "%m-%d-%Y %H:%M:%S", &time);
			break;
		case PSP_SYSTEMPARAM_DATE_FORMAT_DDMMYYYY:
			strftime(buf, sizeof(buf), "%d-%m-%Y %H:%M:%S", &time);
			break;
		default: // Should never happen
			return "";
		}
		return buf;
	}

	std::string GetSlotDateAsString(std::string_view gamePrefix, int slot) {
		std::string fn = GenerateSaveSlotFilename(gamePrefix, slot, STATE_EXTENSION);
		return GetSaveFileDateAsString(fn);
	}

	std::string GetSlotCustomName(std::string_view gamePrefix, int slot) {
		// Most slots don't have a name file, and this gets called for every slot each time the
		// pause screen builds its views - so consult the listing before touching the disk.
		if (!SaveStateFileExists(gamePrefix, slot, NAME_EXTENSION)) {
			return std::string();
		}
		Path path = GenerateSaveSlotPath(gamePrefix, slot, NAME_EXTENSION);
		std::string result;
		File::ReadBinaryFileToString(path, &result);
		return result;
	}

	void SetSlotCustomName(std::string_view gamePrefix, int slot, std::string_view new_name){
		const Path path = GenerateSaveSlotPath(gamePrefix, slot, NAME_EXTENSION);
		if (new_name.empty()) {
			// Clearing the name. Leaving an empty file behind would work, but it'd stay in the
			// savestate folder for good - a slot with no name shouldn't have a name file.
			DeleteIfExists(path);
		} else {
			File::WriteStringToFile(true, new_name, path);
		}
		// What we just wrote (or removed) isn't reflected in the listing GetSlotCustomName reads,
		// so without this the change wouldn't show up until something else happened to rescan.
		Rescan(gamePrefix);
	}

	std::vector<Path> GetCompanionFilePaths(const Path &statePath) {
		const std::string stateExtension = std::string(".") + STATE_EXTENSION;
		// A path that isn't a savestate yields nothing, which WithReplacedExtension now tells us
		// rather than handing back the path itself. An undo state does work, and correctly:
		// "x.undo.ppst" maps onto "x.undo.jpg".
		std::vector<Path> paths;
		for (const char *extension : { SCREENSHOT_EXTENSION, NAME_EXTENSION }) {
			Path companion;
			if (statePath.WithReplacedExtension(stateExtension, std::string(".") + extension, &companion)) {
				paths.push_back(companion);
			}
		}
		return paths;
	}

	std::vector<Operation> Flush() {
		std::lock_guard<std::mutex> guard(mutex);
		std::vector<Operation> copy = g_pendingOperations;
		g_pendingOperations.clear();

		return copy;
	}

	static bool HandleLoadFailure(bool wasRewinding, std::string *metadata) {
		if (wasRewinding) {
			WARN_LOG(Log::SaveState, "HandleLoadFailure - trying a rewind state.");
			// Okay, first, let's give the next rewind state a shot - maybe we can at least not reset entirely.
			// Actually, this seems like a bad thing - some systems can end up in bad states, like sceFont :(
			CChunkFileReader::Error result;
			do {
				std::string errorString;
				result = rewindStates.Restore(&errorString, metadata);
			} while (result == CChunkFileReader::ERROR_BROKEN_STATE);

			if (result == CChunkFileReader::ERROR_NONE) {
				return true;
			}
		}

		// We tried, our only remaining option is to reset the game.
		needsRestart = true;
		// Make sure we don't proceed to run anything yet.
		coreState = CORE_NEXTFRAME;
		return false;
	}

	bool HasLoadedState() {
		return hasLoadedState;
	}

	bool IsStale() {
		if (saveStateGeneration >= STALE_STATE_USES) {
			return CoreTiming::GetGlobalTimeUs() > STALE_STATE_TIME;
		}
		return false;
	}

	bool IsOldVersion() {
		if (saveStateInitialGitVersion.empty())
			return false;

		Version state(saveStateInitialGitVersion);
		Version gitVer(PPSSPP_GIT_VERSION);
		if (!state.IsValid() || !gitVer.IsValid())
			return false;

		return state < gitVer;
	}

	static Status TriggerLoadWarnings(std::string &callbackMessage) {
		auto sc = GetI18NCategory(I18NCat::SCREEN);

		if (g_Config.bHideStateWarnings)
			return Status::SUCCESS;

		if (IsStale()) {
			// For anyone wondering why (too long to put on the screen in an osm):
			// Using save states instead of saves simulates many hour play sessions.
			// Sometimes this exposes game bugs that were rarely seen on real devices,
			// because few people played on a real PSP for 10 hours straight.
			callbackMessage = sc->T("Loaded. Save in game, restart, and load for less bugs.");
			return Status::SUCCESS;
		}
		if (IsOldVersion()) {
			// Save states also preserve bugs from old PPSSPP versions, so warn.
			callbackMessage = sc->T("Loaded. Save in game, restart, and load for less bugs.");
			return Status::SUCCESS;
		}
		// If the loaded state (saveDataGeneration) is older, the game may prevent saving again.
		// This can happen with newer too, but ignore to/from 0 as a common likely safe case.
		if (saveDataGeneration != lastSaveDataGeneration && saveDataGeneration != 0 && lastSaveDataGeneration != 0) {
			if (saveDataGeneration < lastSaveDataGeneration)
				callbackMessage = sc->T("Loaded. Game may refuse to save over newer savedata.");
			else
				callbackMessage = sc->T("Loaded. Game may refuse to save over different savedata.");
			return Status::WARNING;
		}
		return Status::SUCCESS;
	}

	// NOTE: This can cause ending of the current renderpass, due to the readback needed for the screenshot.
	// TODO: This should run the actual operations on a thread. While this returns true (for example), emulation
	// *must* not run further, in order not to disturb the current state operation.
	void Process() {
		rewindStates.Process();

		if (!needsProcess)
			return;
		if (coreState == CORE_STEPPING_GE || coreState == CORE_RUNNING_GE) {
			// A display list stopped in the GE debugger still belongs to the sceGe call that started
			// it, which finishes when the list does. Wait for that.
			return;
		}
		needsProcess = false;

		if (!__KernelIsRunning()) {
			ERROR_LOG(Log::SaveState, "Savestate failure: Unable to load without kernel, this should never happen.");
			return;
		}

		std::vector<Operation> operations = Flush();
		SaveStart state;

		for (const auto &op : operations) {
			// Re-check here, and not just in Enqueue: during boot, RetroAchievements is still
			// identifying the game asynchronously, and until it's done hardcore mode doesn't
			// read as active yet. An operation queued in that window (a hotkey press, --state,
			// auto-load) passed the check in Enqueue and would otherwise be applied here, after
			// identification has finished and hardcore mode has come up.
			if (Achievements::WarnUserIfHardcoreModeActive(op.type == OperationType::Save)) {
				WARN_LOG(Log::SaveState, "Dropping queued savestate operation - hardcore mode is active");
				continue;
			}

			CChunkFileReader::Error result;
			Status callbackResult;
			std::string callbackMessage;
			std::string callbackMetadata;
			std::string title;

			auto sc = GetI18NCategory(I18NCat::SCREEN);
			const char *i18nLoadFailure = sc->T_cstr("Failed to load state");
			const char *i18nSaveFailure = sc->T_cstr("Failed to save state");

			std::string slot_prefix = op.slot >= 0 ? StringFromFormat("(%d) ", op.slot + 1) : "";
			std::string errorString;

			switch (op.type) {
			case OperationType::Load:
				INFO_LOG(Log::SaveState, "Loading state from '%s'", op.path.c_str());
				// Use the state's latest version as a guess for saveStateInitialGitVersion.
				result = CChunkFileReader::Load(op.path, &saveStateInitialGitVersion, state, &errorString);
				if (result == CChunkFileReader::ERROR_NONE) {
					callbackMessage = op.slot != LOAD_UNDO_SLOT ? sc->T("Loaded State") : sc->T("State load undone");
					callbackResult = TriggerLoadWarnings(callbackMessage);
					callbackMetadata = SaveState::GetSaveFileDateAsString(op.path.GetFilename());

					hasLoadedState = true;
					Core_ResetException();

					if (!slot_prefix.empty())
						callbackMessage = slot_prefix + callbackMessage;

#ifndef MOBILE_DEVICE
					if (g_Config.bSaveLoadResetsAVdumping) {
						if (g_Config.bDumpFrames) {
							AVIDump::Stop();
							AVIDump::Start(PSP_CoreParameter().renderWidth, PSP_CoreParameter().renderHeight);
						}
						if (g_Config.bDumpAudio) {
							WAVDump::Reset();
						}
					}
#endif
					g_lastSaveTime = time_now_d();
				} else if (result == CChunkFileReader::ERROR_BROKEN_STATE) {
					HandleLoadFailure(false, &callbackMetadata);
					callbackMessage = std::string(i18nLoadFailure) + ": " + errorString;
					ERROR_LOG(Log::SaveState, "Load state failure: %s", errorString.c_str());
					callbackResult = Status::FAILURE;
				} else {
					callbackMessage = sc->T(errorString, i18nLoadFailure);
					callbackResult = Status::FAILURE;
				}
				break;

			case OperationType::Save:
				INFO_LOG(Log::SaveState, "Saving state to '%s'", op.path.c_str());
				title = g_paramSFO.GetValueString("TITLE");
				if (title.empty()) {
					// Homebrew title
					title = PSP_CoreParameter().fileToStart.ToVisualString();
					std::size_t lslash = title.find_last_of('/');
					title = title.substr(lslash + 1);
				}
				result = CChunkFileReader::Save(op.path, title, PPSSPP_GIT_VERSION, state);
				if (result == CChunkFileReader::ERROR_NONE) {
					callbackMessage = slot_prefix + std::string(sc->T("Saved State"));
					callbackResult = Status::SUCCESS;
#ifndef MOBILE_DEVICE
					if (g_Config.bSaveLoadResetsAVdumping) {
						if (g_Config.bDumpFrames) {
							AVIDump::Stop();
							AVIDump::Start(PSP_CoreParameter().renderWidth, PSP_CoreParameter().renderHeight);
						}
						if (g_Config.bDumpAudio) {
							WAVDump::Reset();
						}
					}
#endif
					g_lastSaveTime = time_now_d();
				} else if (result == CChunkFileReader::ERROR_BROKEN_STATE) {
					// TODO: What else might we want to do here? This should be very unusual.
					callbackMessage = i18nSaveFailure;
					ERROR_LOG(Log::SaveState, "Save state failure");
					callbackResult = Status::FAILURE;
				} else {
					callbackMessage = i18nSaveFailure;
					callbackResult = Status::FAILURE;
				}
				break;

			case OperationType::Verify:
			{
				// Its write pass counts as a save, which it isn't.
				const int generation = saveStateGeneration;
				int tempResult = CChunkFileReader::Verify(state) == CChunkFileReader::ERROR_NONE;
				saveStateGeneration = generation;
				callbackResult = tempResult ? Status::SUCCESS : Status::FAILURE;
				if (tempResult) {
					INFO_LOG(Log::SaveState, "Verified save state system");
				} else {
					ERROR_LOG(Log::SaveState, "Save state system verification failed");
				}
				break;
			}

			case OperationType::Rewind:
				INFO_LOG(Log::SaveState, "Rewinding to recent savestate snapshot");
				result = rewindStates.Restore(&errorString, &callbackMetadata);
				if (result == CChunkFileReader::ERROR_NONE) {
					callbackMessage = sc->T("Loaded State");
					callbackResult = Status::SUCCESS;
					hasLoadedState = true;
					Core_ResetException();
				} else if (result == CChunkFileReader::ERROR_BROKEN_STATE) {
					// Cripes.  Good news is, we might have more.  Let's try those too, better than a reset.
					if (HandleLoadFailure(true, &callbackMetadata)) {
						// Well, we did rewind, even if too much...
						callbackMessage = sc->T("Loaded State");
						callbackResult = Status::SUCCESS;
						hasLoadedState = true;
						Core_ResetException();
					} else {
						callbackMessage = std::string(i18nLoadFailure) + ": " + errorString;
						callbackResult = Status::FAILURE;
					}
				} else {
					callbackMessage = std::string(i18nLoadFailure) + ": " + errorString;
					callbackResult = Status::FAILURE;
				}
				break;

			default:
				ERROR_LOG(Log::SaveState, "Savestate failure: unknown operation type %d", (int)op.type);
				callbackResult = Status::FAILURE;
				break;
			}

			if (op.callback) {
				op.callback(callbackResult, callbackMessage, callbackMetadata);
			}
		}
		if (operations.size()) {
			// Avoid triggering frame skipping due to slowdown
			__DisplaySetWasPaused();
		}
	}

	void NotifySaveData() {
		saveDataGeneration++;
		lastSaveDataGeneration = saveDataGeneration;
	}

	bool PollRestartNeeded() {
		if (needsRestart) {
			needsRestart = false;
			return true;
		}
		return false;
	}

	void Init() {
		// Make sure there's a directory for save slots
		File::CreateFullPath(GetSysDirectory(DIRECTORY_SAVESTATE));

		std::lock_guard<std::mutex> guard(mutex);
		rewindStates.Clear();

		hasLoadedState = false;
		saveStateGeneration = 0;
		saveDataGeneration = 0;
		lastSaveDataGeneration = 0;
		saveStateInitialGitVersion.clear();

		g_lastSaveTime = time_now_d();
	}

	void Shutdown() {
		std::lock_guard<std::mutex> guard(mutex);
		rewindStates.Clear();
	}

	double SecondsSinceLastSavestate() {
		if (g_lastSaveTime < 0) {
			return -1.0;
		} else {
			return time_now_d() - g_lastSaveTime;
		}
	}

}  // namespace SaveState
