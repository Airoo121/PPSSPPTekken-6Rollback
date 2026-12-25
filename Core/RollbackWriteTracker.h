#pragma once

// v1.0.6: which PSP RAM pages were written since a rollback checkpoint.
//
// A rollback checkpoint copies all 32 MiB of PSP RAM and a restore compares all
// of it, although a few frames change only part of it. After each checkpoint,
// every RAM page is made read-only in each address mirror; the first write to a
// page (JIT code, interpreter, HLE C++ or another thread) faults, the fault
// handler records the checkpoint interval it happened in and makes the page
// writable again, and the write is retried. Kernel writes (file reads) do not
// fault - they fail - so those callers unprotect their range first
// (PrepareHostWrite).
//
// Generation semantics: BeginInterval() at checkpoint k returns k and from then
// on every first write to a page stores k. A checkpoint taken at boundary j
// matches current RAM on every page whose generation is < j.
//
// Marker writes (JIT and replacement tags over PSP code). v1.0.6 made every
// page that ever got a marker permanently writable and "always changed",
// because each checkpoint then cleared and restored ~35,000 markers in live
// RAM. Checkpoints now strip markers inside the snapshot buffer instead (R3,
// SaveState keepJitMarkers), so markers change only when a block is compiled
// or destroyed. v1.0.7 (2026-12-19): a marker write is tracked like a kernel
// write (page opened once per interval, marked changed). The old rule kept
// 45-55 code blocks (2.9-3.5 MB, about half of every partial capture and of
// every restore compare) in each copy although they almost never change.
//
// The core keeps no platform state of its own (the protect call is injected), so
// it is unit-tested with ordinary allocated pages.

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <utility>
#include <vector>

namespace RollbackWriteTracker {

// (address, bytes, writable) -> success. Must be safe inside a fault handler.
using ProtectFn = bool (*)(void *address, size_t bytes, bool writable);

class Tracker {
public:
	static constexpr size_t MAX_VIEWS = 8;  // dirtyViewMask_ is 8 bits (VRAM: 8 mirrors)

	// views: host addresses that alias the same `bytes` of state (mirrors).
	bool Attach(const uint8_t *const *views, size_t viewCount, size_t bytes, size_t pageSize, ProtectFn protect) {
		Detach();
		if (!protect || !viewCount || viewCount > MAX_VIEWS || !bytes || !pageSize || (pageSize & (pageSize - 1)) || bytes % pageSize)
			return false;
		for (size_t i = 0; i < viewCount; ++i) {
			if (!views[i] || ((uintptr_t)views[i] & (pageSize - 1))) return false;
			views_[i] = const_cast<uint8_t *>(views[i]);
		}
		viewCount_ = viewCount; bytes_ = bytes; pageSize_ = pageSize; protect_ = protect;
		pages_ = bytes / pageSize;
		generations_.reset(new std::atomic<uint32_t>[pages_]);
		for (size_t i = 0; i < pages_; ++i) generations_[i].store(0, std::memory_order_relaxed);
		dirtyViewMask_.reset(new std::atomic<uint8_t>[pages_]);
		for (size_t i = 0; i < pages_; ++i) dirtyViewMask_[i].store(0, std::memory_order_relaxed);
		pinned_.reset(new std::atomic<uint8_t>[pages_]);
		for (size_t i = 0; i < pages_; ++i) pinned_[i].store(0, std::memory_order_relaxed);
		streak_.reset(new uint8_t[pages_]());
		pinnedCount_ = 0; intervalsSinceUnpin_ = 0;
		fullProtectPending_ = true;
		markerOpens_.store(0);
		generation_.store(0); arming_.store(0);
		++session_;
		attached_.store(true, std::memory_order_release);
		return true;
	}
	// Makes every page writable again and forgets the views.
	void Detach() {
		if (!Attached()) return;
		// Unprotect while still armed: a racing write is still recognized.
		for (size_t i = 0; i < viewCount_; ++i) protect_(views_[i], bytes_, true);
		armed_.store(false, std::memory_order_release);
		attached_.store(false, std::memory_order_release);
		viewCount_ = 0;
	}
	bool Attached() const { return attached_.load(std::memory_order_acquire); }
	bool Armed() const { return armed_.load(std::memory_order_acquire); }

	// Checkpoint boundary on the owner thread: protects every page and returns
	// the new interval's generation (>= 1), or 0 when not attached / failed.
	uint32_t BeginInterval() {
		if (!Attached()) return 0;
		// Waits for kernel writes in flight on other threads (HostWriteScope).
		std::unique_lock<std::shared_mutex> hostWrites(hostWrites_);
		const uint32_t next = generation_.load() + 1;
		// Writes racing with the protection belong to the new interval.
		arming_.store(next, std::memory_order_release);
		armed_.store(true, std::memory_order_release);
		bool ok = true;
		// R8 + R23: After initial full protection, only re-protect coalesced ranges of pages
		// whose view was actually unprotected since the previous interval.
		if (fullProtectPending_) {
			for (size_t i = 0; i < viewCount_; ++i)
				ok = protect_(views_[i], bytes_, false) && ok;
			for (size_t p = 0; p < pages_; ++p) {
				dirtyViewMask_[p].store(0, std::memory_order_relaxed);
				pinned_[p].store(0, std::memory_order_relaxed);
				streak_[p] = 0;
			}
			pinnedCount_ = 0; intervalsSinceUnpin_ = 0;
			fullProtectPending_ = false;
		} else {
			ok = UpdatePins(next) && ok;
			for (size_t v = 0; v < viewCount_; ++v) {
				const uint8_t bit = (uint8_t)(1U << v);
				size_t runStart = SIZE_MAX;
				for (size_t p = 0; p <= pages_; ++p) {
					bool need = false;
					if (p < pages_) {
						uint8_t mask = dirtyViewMask_[p].load(std::memory_order_acquire);
						// A pinned block stays writable in every view.
						if ((mask & bit) && pinned_[p].load(std::memory_order_relaxed)) {
							dirtyViewMask_[p].fetch_and((uint8_t)~bit, std::memory_order_acq_rel);
							mask &= (uint8_t)~bit;
						}
						if (mask & bit) {
							dirtyViewMask_[p].fetch_and((uint8_t)~bit, std::memory_order_acq_rel);
							need = true;
						}
					}
					if (need && runStart == SIZE_MAX) {
						runStart = p;
					} else if (!need && runStart != SIZE_MAX) {
						ok = protect_(views_[v] + runStart * pageSize_, (p - runStart) * pageSize_, false) && ok;
						runStart = SIZE_MAX;
					}
				}
			}
		}
		generation_.store(next, std::memory_order_release);
		arming_.store(0, std::memory_order_release);
		if (!ok) { Detach(); return 0; }
		++intervals_;
		return next;
	}

	// Fault handler hook: true if the address was a tracked page (now writable).
	bool OnFault(uintptr_t address) {
		if (!Armed()) return false;
		size_t offset, viewIdx = 0;
		if (!Locate(address, &offset, &viewIdx)) return false;
		MarkAndUnprotect(offset / pageSize_, viewIdx);
		faults_.fetch_add(1, std::memory_order_relaxed);
		return true;
	}
	// Before a kernel (syscall) write into [address, address + bytes): these
	// fail instead of faulting on a read-only page.
	void PrepareHostWrite(const void *address, size_t bytes) {
		if (!Armed() || !bytes) return;
		const uintptr_t begin = (uintptr_t)address, end = begin + bytes;
		for (uintptr_t at = begin & ~(uintptr_t)(pageSize_ - 1); at < end; at += pageSize_)
			if (OpenForWrite(at)) prepares_.fetch_add(1, std::memory_order_relaxed);
	}

	// JIT and replacement marker writes (owner thread): tracked like a kernel
	// write, so the page is opened without a fault and copied by the next
	// checkpoint. Later markers into the same page this interval cost nothing.
	void MarkerWrite32(uint32_t *host, uint32_t value) {
		if (Armed() && OpenForWrite((uintptr_t)host)) markerOpens_.fetch_add(1, std::memory_order_relaxed);
		*host = value;
	}
	// Marker writes that had to open a page (diagnostics).
	uint64_t MarkerOpens() const { return markerOpens_.load(); }
	uint32_t Session() const { return session_; }

	uint32_t Generation() const { return generation_.load(std::memory_order_acquire); }
	// A pinned block (written every interval, left writable) may always differ.
	uint32_t PageGeneration(size_t page) const {
		if (page >= pages_ || pinned_[page].load(std::memory_order_acquire)) return UINT32_MAX;
		return generations_[page].load(std::memory_order_acquire);
	}
	size_t PinnedBlocks() const { return pinnedCount_; }
	uint64_t Pins() const { return pins_; }
	// True if the page may differ from a checkpoint taken at boundary `since`.
	bool Changed(size_t page, uint32_t since) const { return PageGeneration(page) >= since; }
	size_t Pages() const { return pages_; }
	size_t PageSize() const { return pageSize_; }
	size_t Bytes() const { return bytes_; }
	uint64_t Faults() const { return faults_.load(); }
	uint64_t Prepares() const { return prepares_.load(); }
	uint64_t Intervals() const { return intervals_; }
	std::shared_mutex &HostWriteLock() { return hostWrites_; }

private:
	bool Locate(uintptr_t address, size_t *offset, size_t *viewIdx = nullptr) const {
		for (size_t i = 0; i < viewCount_; ++i) {
			const uintptr_t begin = (uintptr_t)views_[i];
			if (address >= begin && address - begin < bytes_) {
				*offset = address - begin;
				if (viewIdx) *viewIdx = i;
				return true;
			}
		}
		return false;
	}
	// Marks the page holding `at` changed in this interval and opens it in that
	// view, unless it is already open for this view in this interval. True if
	// it had to open it.
	bool OpenForWrite(uintptr_t at) {
		size_t offset, viewIdx = 0;
		if (!Locate(at, &offset, &viewIdx)) return false;
		const size_t page = offset / pageSize_;
		if (pinned_[page].load(std::memory_order_acquire)) return false;  // writable everywhere, always "changed"
		const uint8_t bit = (uint8_t)(1U << viewIdx);
		if (!arming_.load(std::memory_order_acquire) &&
			(dirtyViewMask_[page].load(std::memory_order_acquire) & bit) &&
			generations_[page].load(std::memory_order_acquire) >= generation_.load(std::memory_order_acquire)) return false;
		MarkAndUnprotect(page, viewIdx);
		return true;
	}
	// v1.0.7 (2026-12-21) hot-block pinning. A block written in PIN_STREAK
	// intervals in a row is left writable in every view and counts as changed in
	// every interval: it was copied every checkpoint anyway, so only its write
	// fault (expensive on Windows: ~11% of PC replay time, 12-18 profile) and
	// its re-protect are saved. Every UNPIN_INTERVALS all pins are dropped: each
	// such block is marked written in the new interval (it may have changed at
	// any time) and protected again, so blocks that went quiet are tracked again.
	static constexpr uint8_t PIN_STREAK = 4;
	static constexpr uint32_t UNPIN_INTERVALS = 256;
	bool UpdatePins(uint32_t next) {
		bool ok = true;
		const uint32_t ending = generation_.load(std::memory_order_acquire);
		if (++intervalsSinceUnpin_ >= UNPIN_INTERVALS) {
			intervalsSinceUnpin_ = 0;
			for (size_t p = 0; p < pages_; ++p) {
				streak_[p] = 0;
				if (!pinned_[p].load(std::memory_order_relaxed)) continue;
				// Mark before protecting: a racing write either lands before (copied
				// by this checkpoint) or faults afterwards (marked again).
				uint32_t previous = generations_[p].load(std::memory_order_relaxed);
				while (previous < next && !generations_[p].compare_exchange_weak(previous, next)) {}
				pinned_[p].store(0, std::memory_order_release);
				dirtyViewMask_[p].store(0, std::memory_order_relaxed);
				for (size_t v = 0; v < viewCount_; ++v) ok = protect_(views_[v] + p * pageSize_, pageSize_, false) && ok;
			}
			pinnedCount_ = 0;
			return ok;
		}
		for (size_t p = 0; p < pages_; ++p) {
			if (pinned_[p].load(std::memory_order_relaxed)) continue;
			const bool written = ending && generations_[p].load(std::memory_order_acquire) >= ending;
			streak_[p] = written ? (uint8_t)std::min<int>(streak_[p] + 1, 255) : 0;
			if (streak_[p] < PIN_STREAK) continue;
			// Open every view first, then publish the pin (PageGeneration).
			for (size_t v = 0; v < viewCount_; ++v) ok = protect_(views_[v] + p * pageSize_, pageSize_, true) && ok;
			pinned_[p].store(1, std::memory_order_release);
			dirtyViewMask_[p].store(0, std::memory_order_relaxed);
			++pinnedCount_; ++pins_;
		}
		return ok;
	}
	void MarkAndUnprotect(size_t page, size_t viewIdx) {
		uint32_t generation = arming_.load(std::memory_order_acquire);
		if (!generation) generation = generation_.load(std::memory_order_acquire);
		// Never lower a page's generation (a racing later interval keeps its mark).
		uint32_t previous = generations_[page].load(std::memory_order_relaxed);
		while (previous < generation && !generations_[page].compare_exchange_weak(previous, generation)) {}
		// R23: Unprotect only the faulted/written view (1 syscall vs 4 per fault).
		dirtyViewMask_[page].fetch_or((uint8_t)(1U << viewIdx), std::memory_order_acq_rel);
		protect_(views_[viewIdx] + page * pageSize_, pageSize_, true);
	}

	std::atomic<bool> attached_{false}, armed_{false};
	uint8_t *views_[MAX_VIEWS] = {};
	size_t viewCount_ = 0, bytes_ = 0, pageSize_ = 0, pages_ = 0;
	ProtectFn protect_ = nullptr;
	std::unique_ptr<std::atomic<uint32_t>[]> generations_;
	std::unique_ptr<std::atomic<uint8_t>[]> dirtyViewMask_;
	std::unique_ptr<std::atomic<uint8_t>[]> pinned_;
	std::unique_ptr<uint8_t[]> streak_;  // owner thread (BeginInterval) only
	size_t pinnedCount_ = 0;
	uint32_t intervalsSinceUnpin_ = 0;
	uint64_t pins_ = 0;
	bool fullProtectPending_ = true;
	std::atomic<uint64_t> markerOpens_{0};
	std::atomic<uint32_t> generation_{0}, arming_{0};
	std::atomic<uint64_t> faults_{0}, prepares_{0};
	uint64_t intervals_ = 0;
	uint32_t session_ = 0;
	// Held shared for a whole kernel write into RAM (HostWriteScope), and
	// exclusively while BeginInterval re-protects RAM.
	std::shared_mutex hostWrites_;
};

// Tracking block size (v1.0.6, 2026-11-13). With 4 KiB pages the Samsung took
// ~300 write faults per checkpoint interval (each a signal + one mprotect per
// RAM mirror), which ate most of what partial copies saved. Game writes are
// clustered, so a larger block takes one fault where 4 KiB took several; the
// price is copying/comparing a whole block when any byte in it changed, far
// cheaper than a fault. The request (KiB) is rounded up to a power of two,
// at least the OS protection page and at most 256 KiB.
inline size_t TrackingBlockBytes(size_t osPageBytes, int requestedKB) {
	size_t block = osPageBytes ? osPageBytes : 4096;
	const size_t wanted = requestedKB > 0 ? (size_t)std::min(requestedKB, 256) * 1024 : 0;
	while (block < wanted) block *= 2;
	return block;
}

// The process tracker for PSP RAM (Core/RollbackWriteTracker.cpp-free: inline).
inline Tracker &Global() {
	static Tracker tracker;
	return tracker;
}
// v1.0.7 (2026-12-21): PSP VRAM, tracked the same way. Sampled snapshot
// diagnostics (PC vs PC, ~2,000 checkpoints) found VRAM never changed during a
// fight, yet every checkpoint copied all 2 MiB (~0.85 ms on the Vivo).
inline Tracker &Vram() {
	static Tracker tracker;
	return tracker;
}
inline bool HandleFault(uintptr_t address) { return Global().OnFault(address) || Vram().OnFault(address); }
inline void PrepareHostWrite(const void *address, size_t bytes) {
	Global().PrepareHostWrite(address, bytes);
	Vram().PrepareHostWrite(address, bytes);
}
// Makes RAM and VRAM writable again and forgets both trackers.
inline void DetachAll() {
	Global().Detach();
	Vram().Detach();
}

// v1.0.6 fix (2026-11-13 PC vs Samsung desync, round 1). Wrap every kernel
// write into PSP RAM (file pread/ReadFile, socket recv) in one of these for the
// whole call. Without it, a checkpoint on the emulation thread could re-protect
// RAM while another thread (the async I/O thread streaming from the disc) was
// still inside the syscall: the kernel then fails with EFAULT, the read returns
// 0 with no log, RAM keeps stale bytes on that device only, and the two games
// drift apart. The self-check cannot see it (nothing was written). A
// checkpoint now waits for such writes to finish, as the save state already
// did for async I/O a moment later (__IoWaitForAsync).
class HostWriteScope {
public:
	// Both locks are shared; each tracker's BeginInterval takes only its own lock
	// exclusively, one after the other, so they cannot deadlock.
	HostWriteScope(const void *address, size_t bytes) : lock_(Global().HostWriteLock()), vramLock_(Vram().HostWriteLock()) {
		PrepareHostWrite(address, bytes);
	}
	HostWriteScope(const HostWriteScope &) = delete;
	HostWriteScope &operator=(const HostWriteScope &) = delete;
private:
	std::shared_lock<std::shared_mutex> lock_, vramLock_;
};

}  // namespace RollbackWriteTracker
