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
// Marker pages (v1.0.6 fix, 2026-11-12 PC test at 34 fps): every checkpoint
// clears and restores ~35,000 JIT/replacement markers. Opening and re-closing
// a page around each of those writes cost ~100 ms per pass on Windows. A page
// that ever receives a marker now stays writable for good and always counts
// as changed (copied and compared every time); markers live in code pages, a
// small part of RAM.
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
	static constexpr size_t MAX_VIEWS = 4;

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
		marker_.reset(new std::atomic<uint8_t>[pages_]);
		for (size_t i = 0; i < pages_; ++i) marker_[i].store(0, std::memory_order_relaxed);
		markerPages_.store(0);
		runs_.assign(1, {0, pages_});
		runsDirty_ = false;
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
		if (runsDirty_) RebuildRuns();
		for (size_t i = 0; i < viewCount_; ++i)
			for (const auto &run : runs_)
				ok = protect_(views_[i] + run.first * pageSize_, run.second * pageSize_, false) && ok;
		generation_.store(next, std::memory_order_release);
		arming_.store(0, std::memory_order_release);
		if (!ok) { Detach(); return 0; }
		++intervals_;
		return next;
	}

	// Fault handler hook: true if the address was a tracked page (now writable).
	bool OnFault(uintptr_t address) {
		if (!Armed()) return false;
		size_t offset;
		if (!Locate(address, &offset)) return false;
		MarkAndUnprotect(offset / pageSize_);
		faults_.fetch_add(1, std::memory_order_relaxed);
		return true;
	}
	// Before a kernel (syscall) write into [address, address + bytes): these
	// fail instead of faulting on a read-only page.
	void PrepareHostWrite(const void *address, size_t bytes) {
		if (!Armed() || !bytes) return;
		const uintptr_t begin = (uintptr_t)address, end = begin + bytes;
		for (uintptr_t at = begin & ~(uintptr_t)(pageSize_ - 1); at < end; at += pageSize_) {
			size_t offset;
			if (!Locate(at, &offset)) continue;
			const size_t page = offset / pageSize_;
			// Already open in this interval (or a marker page): nothing to do.
			if (!arming_.load(std::memory_order_acquire) && (marker_[page].load(std::memory_order_acquire) ||
				generations_[page].load(std::memory_order_acquire) >= generation_.load(std::memory_order_acquire))) continue;
			MarkAndUnprotect(page);
			prepares_.fetch_add(1, std::memory_order_relaxed);
		}
	}

	// JIT and replacement marker writes (owner thread). The page becomes a
	// permanent marker page: writable, never protected again, always changed.
	void MarkerWrite32(uint32_t *host, uint32_t value) {
		size_t offset;
		if (Attached() && Locate((uintptr_t)host, &offset)) {
			const size_t page = offset / pageSize_;
			if (!marker_[page].exchange(1, std::memory_order_acq_rel)) {
				markerPages_.fetch_add(1, std::memory_order_relaxed);
				runsDirty_ = true;
				if (Armed())
					for (size_t i = 0; i < viewCount_; ++i) protect_(views_[i] + page * pageSize_, pageSize_, true);
			}
		}
		*host = value;
	}
	uint64_t MarkerPages() const { return markerPages_.load(); }
	bool MarkerPage(size_t page) const { return page < pages_ && marker_[page].load(std::memory_order_acquire); }
	uint32_t Session() const { return session_; }

	uint32_t Generation() const { return generation_.load(std::memory_order_acquire); }
	uint32_t PageGeneration(size_t page) const { return page < pages_ ? generations_[page].load(std::memory_order_acquire) : UINT32_MAX; }
	// True if the page may differ from a checkpoint taken at boundary `since`.
	bool Changed(size_t page, uint32_t since) const { return MarkerPage(page) || PageGeneration(page) >= since; }
	size_t Pages() const { return pages_; }
	size_t PageSize() const { return pageSize_; }
	size_t Bytes() const { return bytes_; }
	uint64_t Faults() const { return faults_.load(); }
	uint64_t Prepares() const { return prepares_.load(); }
	uint64_t Intervals() const { return intervals_; }
	std::shared_mutex &HostWriteLock() { return hostWrites_; }

private:
	bool Locate(uintptr_t address, size_t *offset) const {
		for (size_t i = 0; i < viewCount_; ++i) {
			const uintptr_t begin = (uintptr_t)views_[i];
			if (address >= begin && address - begin < bytes_) { *offset = address - begin; return true; }
		}
		return false;
	}
	// Protection runs: every page except marker pages.
	void RebuildRuns() {
		runs_.clear();
		size_t start = SIZE_MAX;
		for (size_t page = 0; page <= pages_; ++page) {
			const bool protect = page < pages_ && !marker_[page].load(std::memory_order_acquire);
			if (protect && start == SIZE_MAX) start = page;
			if (!protect && start != SIZE_MAX) { runs_.push_back({start, page - start}); start = SIZE_MAX; }
		}
		runsDirty_ = false;
	}
	void MarkAndUnprotect(size_t page) {
		uint32_t generation = arming_.load(std::memory_order_acquire);
		if (!generation) generation = generation_.load(std::memory_order_acquire);
		// Never lower a page's generation (a racing later interval keeps its mark).
		uint32_t previous = generations_[page].load(std::memory_order_relaxed);
		while (previous < generation && !generations_[page].compare_exchange_weak(previous, generation)) {}
		for (size_t i = 0; i < viewCount_; ++i) protect_(views_[i] + page * pageSize_, pageSize_, true);
	}

	std::atomic<bool> attached_{false}, armed_{false};
	uint8_t *views_[MAX_VIEWS] = {};
	size_t viewCount_ = 0, bytes_ = 0, pageSize_ = 0, pages_ = 0;
	ProtectFn protect_ = nullptr;
	std::unique_ptr<std::atomic<uint32_t>[]> generations_;
	std::unique_ptr<std::atomic<uint8_t>[]> marker_;
	std::atomic<uint64_t> markerPages_{0};
	std::vector<std::pair<size_t, size_t>> runs_;  // (first page, pages) to protect
	bool runsDirty_ = false;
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
inline bool HandleFault(uintptr_t address) { return Global().OnFault(address); }
inline void PrepareHostWrite(const void *address, size_t bytes) { Global().PrepareHostWrite(address, bytes); }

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
	HostWriteScope(const void *address, size_t bytes) : lock_(Global().HostWriteLock()) {
		Global().PrepareHostWrite(address, bytes);
	}
	HostWriteScope(const HostWriteScope &) = delete;
	HostWriteScope &operator=(const HostWriteScope &) = delete;
private:
	std::shared_lock<std::shared_mutex> lock_;
};

}  // namespace RollbackWriteTracker
