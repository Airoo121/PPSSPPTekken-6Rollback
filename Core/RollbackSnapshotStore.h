// Copyright (c) 2012- PPSSPP Project.
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, version 2.0 or later versions.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License 2.0 for more details.
//
// A copy of the GPL 2.0 should have been included with the program.
// If not, see http://www.gnu.org/licenses/

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

// Single-owner-thread storage for opaque serialized states. Identical pages at
// the same offset share storage with the previous snapshot. Every retained state
// can be restored independently, even after its predecessor has been discarded.
// Verified full zero pages also share one immutable page across offsets.
// The page budget excludes allocator metadata, page tables and the caller's
// capture/materialization buffers. This does not make savestates network-safe.
class RollbackSnapshotStore {
public:
	static constexpr size_t SNAPSHOT_PAGE_BYTES = 4096;
	enum class Result { Stored, InvalidState, FrameOrder, Full, BudgetExceeded };

	RollbackSnapshotStore(size_t maxSnapshots, size_t pageBudgetBytes)
		: maxSnapshots_(maxSnapshots), maxPages_(pageBudgetBytes / SNAPSHOT_PAGE_BYTES) {}
	RollbackSnapshotStore(const RollbackSnapshotStore &) = delete;
	RollbackSnapshotStore &operator=(const RollbackSnapshotStore &) = delete;

	// Opaque proof of pages compared while a serializer's source was quiescent.
	// It owns no pages and is valid only for this store generation and buffer.
	class CopyReuse {
		friend class RollbackSnapshotStore;
		const RollbackSnapshotStore *owner_ = nullptr;
		const uint8_t *buffer_ = nullptr;
		size_t bytes_ = 0;
		uint64_t serial_ = 0, previousFrame_ = 0;
		bool previous_ = false;
		enum class PageProof : uint8_t { Unknown, SamePrevious, DifferentPrevious };
		std::vector<PageProof> pages_;
	};

	// Copy a source range into a pending serialized state. Full identical pages
	// remain in the immutable previous snapshot instead of being copied twice.
	// Until Capture(), read this buffer only through its CopyReuse; it may have
	// stale bytes for those pages. All later writes to a proven full page must
	// also go through this method, including pages proved different. Partial
	// overlaps materialize untouched bytes and invalidate either comparison.
	// After a zero-byte call initializes reuse on the owner thread, quiescent
	// callers may copy disjoint serialized pages concurrently. Join all copies
	// before any store mutation, resize, overlapping write, or Capture().
	bool CopyForCapture(std::vector<uint8_t> &state, size_t offset, const uint8_t *source, size_t bytes, CopyReuse *reuse) const {
		if (!reuse || state.empty() || offset > state.size() || bytes > state.size() - offset || (!source && bytes)) return false;
		const Snapshot *previous = snapshots_.empty() ? nullptr : &snapshots_.back();
		if (!reuse->owner_) {
			reuse->owner_ = this; reuse->buffer_ = state.data(); reuse->bytes_ = state.size();
			reuse->serial_ = captureSerial_; reuse->previous_ = previous != nullptr;
			reuse->previousFrame_ = previous ? previous->frame : 0;
			reuse->pages_.resize((state.size() - 1) / SNAPSHOT_PAGE_BYTES + 1, CopyReuse::PageProof::Unknown);
		}
		if (!ValidReuse(state, *reuse)) return false;
		while (bytes) {
			const size_t index = offset / SNAPSHOT_PAGE_BYTES, within = offset % SNAPSHOT_PAGE_BYTES;
			const size_t count = std::min(bytes, SNAPSHOT_PAGE_BYTES - within);
			const bool full = within == 0 && count == SNAPSHOT_PAGE_BYTES;
			const bool same = full && previous && index < previous->pages.size() &&
				previous->bytes - offset >= count && memcmp(previous->pages[index]->data(), source, count) == 0;
			if (!same) {
				if (reuse->pages_[index] == CopyReuse::PageProof::SamePrevious && !full) {
					memcpy(state.data() + index * SNAPSHOT_PAGE_BYTES, previous->pages[index]->data(), SNAPSHOT_PAGE_BYTES);
				}
				memcpy(state.data() + offset, source, count);
			}
			reuse->pages_[index] = !full ? CopyReuse::PageProof::Unknown :
				same ? CopyReuse::PageProof::SamePrevious : CopyReuse::PageProof::DifferentPrevious;
			offset += count; source += count; bytes -= count;
		}
		return true;
	}

	Result Capture(uint64_t frame, const std::vector<uint8_t> &state, const CopyReuse *reuse = nullptr) {
		if (state.empty() || captureSerial_ == UINT64_MAX || (reuse && !ValidReuse(state, *reuse))) {
			return Result::InvalidState;
		}
		if (!snapshots_.empty() && frame <= snapshots_.back().frame) {
			return Result::FrameOrder;
		}
		if (snapshots_.size() >= maxSnapshots_) {
			return Result::Full;
		}
		const size_t pageCount = (state.size() - 1) / SNAPSHOT_PAGE_BYTES + 1;
		const Snapshot *previous = snapshots_.empty() ? nullptr : &snapshots_.back();
		Snapshot snapshot{frame, state.size(), {}};
		snapshot.pages.reserve(pageCount);
		size_t additionalPages = 0;
		auto zeroPage = zeroPage_.lock();
		bool needsZeroPage = false;
		std::vector<bool> zeroPages(pageCount, false);
		for (size_t i = 0; i < pageCount; ++i) {
			const auto proof = reuse ? reuse->pages_[i] : CopyReuse::PageProof::Unknown;
			if (proof == CopyReuse::PageProof::SamePrevious ||
				(proof == CopyReuse::PageProof::Unknown && Matches(previous, i, state))) {
				snapshot.pages.push_back(previous->pages[i]);
			} else {
				snapshot.pages.push_back(nullptr);
				const size_t offset = i * SNAPSHOT_PAGE_BYTES;
				zeroPages[i] = state.size() - offset >= SNAPSHOT_PAGE_BYTES && IsZeroPage(state.data() + offset);
				if (zeroPages[i]) {
					if (!zeroPage && !needsZeroPage) { ++additionalPages; needsZeroPage = true; }
				} else {
					++additionalPages;
				}
			}
		}
		if (additionalPages > maxPages_ - uniquePages_) {
			return Result::BudgetExceeded;
		}

		if (needsZeroPage) {
			static constexpr std::array<uint8_t, SNAPSHOT_PAGE_BYTES> zero{};
			zeroPage = std::make_shared<Page>(zero.data(), zero.size());
			zeroPage_ = zeroPage;
		}
		// Reuse the exact comparisons from the budget preflight. Allocate new
		// pages only after the complete capture fits within the retained budget.
		for (size_t i = 0; i < pageCount; ++i) {
			if (zeroPages[i]) {
				snapshot.pages[i] = zeroPage;
			} else if (!snapshot.pages[i]) {
				const size_t bytes = std::min(SNAPSHOT_PAGE_BYTES, state.size() - i * SNAPSHOT_PAGE_BYTES);
				snapshot.pages[i] = std::make_shared<Page>(state.data() + i * SNAPSHOT_PAGE_BYTES, bytes);
			}
		}
		snapshots_.push_back(std::move(snapshot));
		uniquePages_ += additionalPages;
		++captureSerial_;
		return Result::Stored;
	}

	bool Restore(uint64_t frame, std::vector<uint8_t> *state) const {
		if (!state) {
			return false;
		}
		const auto it = Find(frame);
		if (it == snapshots_.end() || it->frame != frame) {
			return false;
		}
		state->resize(it->bytes);
		for (size_t i = 0; i < it->pages.size(); ++i) {
			const size_t bytes = std::min(SNAPSHOT_PAGE_BYTES, it->bytes - i * SNAPSHOT_PAGE_BYTES);
			memcpy(state->data() + i * SNAPSHOT_PAGE_BYTES, it->pages[i]->data(), bytes);
		}
		return true;
	}

	// GGPO retires ring entries individually, including old predicted branches.
	// Keys must be unique capture IDs, not reused simulation frame numbers.
	bool ReleaseFrame(uint64_t frame) {
		auto it = std::lower_bound(snapshots_.begin(), snapshots_.end(), frame,
			[](const Snapshot &s, uint64_t f) { return s.frame < f; });
		if (it == snapshots_.end() || it->frame != frame) return false;
		Release(*it);
		snapshots_.erase(it);
		return true;
	}

	// Call only after the session has confirmed it no longer needs earlier states.
	void DiscardBefore(uint64_t frame) {
		auto end = std::lower_bound(snapshots_.begin(), snapshots_.end(), frame,
			[](const Snapshot &s, uint64_t f) { return s.frame < f; });
		for (auto it = snapshots_.begin(); it != end; ++it) {
			Release(*it);
		}
		snapshots_.erase(snapshots_.begin(), end);
	}

	// Invalidate the old predicted future before capturing a corrected branch.
	void DiscardAfter(uint64_t frame) {
		auto begin = std::upper_bound(snapshots_.begin(), snapshots_.end(), frame,
			[](uint64_t f, const Snapshot &s) { return f < s.frame; });
		for (auto it = begin; it != snapshots_.end(); ++it) {
			Release(*it);
		}
		snapshots_.erase(begin, snapshots_.end());
	}

	void Clear() { snapshots_.clear(); zeroPage_.reset(); uniquePages_ = 0; }
	size_t Count() const { return snapshots_.size(); }
	size_t PageBytes() const { return uniquePages_ * SNAPSHOT_PAGE_BYTES; }
	size_t PageBudgetBytes() const { return maxPages_ * SNAPSHOT_PAGE_BYTES; }
	size_t MaxSnapshots() const { return maxSnapshots_; }
	uint64_t UnsharedBytes() const {
		uint64_t bytes = 0;
		for (const auto &snapshot : snapshots_) {
			bytes += snapshot.bytes;
		}
		return bytes;
	}
	uint64_t PageTableBytes() const {
		uint64_t bytes = 0;
		for (const auto &snapshot : snapshots_) {
			bytes += snapshot.pages.capacity() * sizeof(std::shared_ptr<const Page>);
		}
		return bytes;
	}
	uint64_t FirstFrame() const { return snapshots_.empty() ? 0 : snapshots_.front().frame; }
	uint64_t LastFrame() const { return snapshots_.empty() ? 0 : snapshots_.back().frame; }

private:
	static bool IsZeroPage(const uint8_t *source) {
		static constexpr std::array<uint8_t, SNAPSHOT_PAGE_BYTES> zero{};
		return memcmp(source, zero.data(), zero.size()) == 0;
	}
	struct Page : std::array<uint8_t, SNAPSHOT_PAGE_BYTES> {
		Page(const uint8_t *source, size_t bytes) {
			// Only valid bytes are read by Matches() and Restore(). Avoid clearing
			// a full page before overwriting it with captured bytes.
			memcpy(data(), source, bytes);
		}
	};
	struct Snapshot {
		uint64_t frame;
		size_t bytes;
		std::vector<std::shared_ptr<const Page>> pages;
	};
	bool ValidReuse(const std::vector<uint8_t> &state, const CopyReuse &reuse) const {
		return !state.empty() && reuse.pages_.size() == (state.size() - 1) / SNAPSHOT_PAGE_BYTES + 1 &&
			reuse.owner_ == this && reuse.buffer_ == state.data() && reuse.bytes_ == state.size() &&
			reuse.serial_ == captureSerial_ && reuse.previous_ == !snapshots_.empty() &&
			(!reuse.previous_ || reuse.previousFrame_ == snapshots_.back().frame);
	}
	static bool Matches(const Snapshot *previous, size_t index, const std::vector<uint8_t> &state) {
		if (!previous || index >= previous->pages.size()) {
			return false;
		}
		const size_t offset = index * SNAPSHOT_PAGE_BYTES;
		const size_t bytes = std::min(SNAPSHOT_PAGE_BYTES, state.size() - offset);
		// A partial last page can only be shared with another equally sized page.
		if (std::min(SNAPSHOT_PAGE_BYTES, previous->bytes - offset) != bytes) {
			return false;
		}
		return memcmp(previous->pages[index]->data(), state.data() + offset, bytes) == 0;
	}
	std::vector<Snapshot>::const_iterator Find(uint64_t frame) const {
		return std::lower_bound(snapshots_.begin(), snapshots_.end(), frame,
			[](const Snapshot &s, uint64_t f) { return s.frame < f; });
	}
	void Release(Snapshot &snapshot) {
		for (auto &page : snapshot.pages) {
			if (page.use_count() == 1) {
				--uniquePages_;
			}
			page.reset();
		}
	}
	const size_t maxSnapshots_;
	const size_t maxPages_;
	size_t uniquePages_ = 0;
	uint64_t captureSerial_ = 0;
	std::weak_ptr<const Page> zeroPage_;
	std::vector<Snapshot> snapshots_;
};

// Complete immutable serialized states for bounded rollback windows. Capture
// takes ownership without a second copy; only released buffers may be recycled.
// The budget charges retained and recycled capacities; caller buffers and leases
// surviving record removal are excluded.
class RollbackFlatSnapshotStore {
public:
	using Result = RollbackSnapshotStore::Result;
	using ReadLease = std::shared_ptr<const std::vector<uint8_t>>;

	RollbackFlatSnapshotStore(size_t maxSnapshots, size_t byteBudget, size_t maxSpareBuffers = 1)
		: maxSnapshots_(maxSnapshots), byteBudget_(byteBudget),
		  maxSpareBuffers_(std::min({maxSnapshots, maxSpareBuffers, MAX_SPARE_BUFFERS})) {}
	RollbackFlatSnapshotStore(const RollbackFlatSnapshotStore &) = delete;
	RollbackFlatSnapshotStore &operator=(const RollbackFlatSnapshotStore &) = delete;

	// Keep the released vector's size so the serializer's resize does not clear
	// bytes that it will immediately overwrite. Never replace a live caller buffer.
	// R8: Optional rank callback lets callers pick the spare with the newest
	// write-tracker generation instead of an arbitrary stale buffer.
	template <typename RankFn>
	void PrepareCaptureBufferRanked(std::vector<uint8_t> *state, RankFn &&rankOf) {
		if (!state || !state->empty() || !spareCount_) {
			return;
		}
		size_t index = 0;
		auto bestRank = rankOf(spares_[0].data());
		for (size_t i = 1; i < spareCount_; ++i) {
			const auto r = rankOf(spares_[i].data());
			if (r > bestRank || (r == bestRank && spares_[i].size() > spares_[index].size())) {
				bestRank = r;
				index = i;
			}
		}
		spareCapacityBytes_ -= spares_[index].capacity();
		std::vector<uint8_t> old;
		old.swap(*state);
		state->swap(spares_[index]);
		--spareCount_;
		if (index != spareCount_) spares_[index].swap(spares_[spareCount_]);
	}
	void PrepareCaptureBuffer(std::vector<uint8_t> *state) {
		PrepareCaptureBufferRanked(state, [](const uint8_t *) { return uint32_t(0); });
	}

	size_t SpareCount() const { return spareCount_; }
	size_t MaxSpareBuffers() const { return maxSpareBuffers_; }

	// Cache only an owned, initialized work buffer. It is never a saved frame;
	// the next serializer must overwrite every byte before CaptureOwned().
	// Rejection leaves caller storage and existing cached buffers unchanged.
	bool RecycleCaptureBuffer(std::vector<uint8_t> &state) {
		if (state.empty() || !maxSpareBuffers_) return false;
		const size_t capacity = state.capacity();
		if (spareCount_ == maxSpareBuffers_) {
			size_t smallest = 0;
			for (size_t i = 1; i < spareCount_; ++i) {
				if (spares_[i].capacity() < spares_[smallest].capacity()) smallest = i;
			}
			if (capacity <= spares_[smallest].capacity() ||
				capacity > byteBudget_ - retainedCapacityBytes_ - spareCapacityBytes_ + spares_[smallest].capacity()) return false;
			DropSpare(smallest);
		} else if (capacity > byteBudget_ - retainedCapacityBytes_ - spareCapacityBytes_) return false;
		spares_[spareCount_++].swap(state);
		spareCapacityBytes_ += capacity;
		return true;
	}

	// The caller must provide every serialized byte, without deferred page proofs.
	// Failed preflight leaves both the caller's buffer and retained states intact.
	Result CaptureOwned(uint64_t frame, std::vector<uint8_t> &state) {
		if (state.empty()) {
			return Result::InvalidState;
		}
		if (!snapshots_.empty() && frame <= snapshots_.back().frame) {
			return Result::FrameOrder;
		}
		if (snapshots_.size() >= maxSnapshots_) {
			return Result::Full;
		}
		if (state.capacity() > byteBudget_ - retainedCapacityBytes_) {
			return Result::BudgetExceeded;
		}

		// Allocate the record before transferring ownership. The remaining swaps
		// and accounting cannot throw after the caller has surrendered its bytes.
		auto bytes = std::make_shared<std::vector<uint8_t>>();
		snapshots_.push_back({frame, bytes});
		bytes->swap(state);
		uniqueBytes_ += bytes->size();
		retainedCapacityBytes_ += bytes->capacity();
		// A caller may supply a larger new allocation instead of a recycled one.
		// Trim only after successful ownership transfer, preserving failed preflight.
		while (spareCapacityBytes_ > byteBudget_ - retainedCapacityBytes_) {
			DropSpare(spareCount_ - 1);
		}
		return Result::Stored;
	}

	// A replay root can be read without materializing a second complete image.
	// The lease keeps bytes immutable across record removal, capture and Clear().
	// Like Restore() output, a lease retained after removal is caller storage.
	ReadLease ReadFrame(uint64_t frame) const {
		const auto it = Find(frame);
		return it != snapshots_.end() && it->frame == frame ? it->bytes : nullptr;
	}

	bool Restore(uint64_t frame, std::vector<uint8_t> *state) const {
		if (!state) {
			return false;
		}
		const auto it = Find(frame);
		if (it == snapshots_.end() || it->frame != frame) {
			return false;
		}
		*state = *it->bytes;
		return true;
	}

	bool ReleaseFrame(uint64_t frame) {
		auto it = std::lower_bound(snapshots_.begin(), snapshots_.end(), frame,
			[](const Snapshot &s, uint64_t f) { return s.frame < f; });
		if (it == snapshots_.end() || it->frame != frame) {
			return false;
		}
		Release(*it);
		snapshots_.erase(it);
		return true;
	}

	void DiscardBefore(uint64_t frame) {
		auto end = std::lower_bound(snapshots_.begin(), snapshots_.end(), frame,
			[](const Snapshot &s, uint64_t f) { return s.frame < f; });
		for (auto it = snapshots_.begin(); it != end; ++it) {
			Release(*it);
		}
		snapshots_.erase(snapshots_.begin(), end);
	}

	void DiscardAfter(uint64_t frame) {
		auto begin = std::upper_bound(snapshots_.begin(), snapshots_.end(), frame,
			[](uint64_t f, const Snapshot &s) { return f < s.frame; });
		for (auto it = begin; it != snapshots_.end(); ++it) {
			Release(*it);
		}
		snapshots_.erase(begin, snapshots_.end());
	}

	void Clear() {
		snapshots_.clear();
		while (spareCount_) DropSpare(spareCount_ - 1);
		uniqueBytes_ = 0;
		retainedCapacityBytes_ = 0;
	}

	size_t Count() const { return snapshots_.size(); }
	size_t MaxSnapshots() const { return maxSnapshots_; }
	size_t UniqueBytes() const { return uniqueBytes_; }
	size_t PageBytes() const { return UniqueBytes(); }
	size_t RetainedCapacityBytes() const { return retainedCapacityBytes_; }
	size_t SpareBytes() const { return spareCapacityBytes_; }
	uint64_t FirstFrame() const { return snapshots_.empty() ? 0 : snapshots_.front().frame; }
	uint64_t LastFrame() const { return snapshots_.empty() ? 0 : snapshots_.back().frame; }

private:
	struct Snapshot {
		uint64_t frame;
		std::shared_ptr<std::vector<uint8_t>> bytes;
	};

	std::vector<Snapshot>::const_iterator Find(uint64_t frame) const {
		return std::lower_bound(snapshots_.begin(), snapshots_.end(), frame,
			[](const Snapshot &s, uint64_t f) { return s.frame < f; });
	}

	void Release(Snapshot &snapshot) {
		uniqueBytes_ -= snapshot.bytes->size();
		retainedCapacityBytes_ -= snapshot.bytes->capacity();
		// A live replay lease keeps its immutable image after record retirement.
		if (snapshot.bytes.use_count() != 1) return;
		RecycleCaptureBuffer(*snapshot.bytes);
	}

	void DropSpare(size_t index) {
		spareCapacityBytes_ -= spares_[index].capacity();
		std::vector<uint8_t>().swap(spares_[index]);
		--spareCount_;
		if (index != spareCount_) spares_[index].swap(spares_[spareCount_]);
	}

	static constexpr size_t MAX_SPARE_BUFFERS = 16;
	const size_t maxSnapshots_;
	const size_t byteBudget_;
	const size_t maxSpareBuffers_;
	size_t uniqueBytes_ = 0;
	size_t retainedCapacityBytes_ = 0;
	size_t spareCapacityBytes_ = 0;
	size_t spareCount_ = 0;
	std::array<std::vector<uint8_t>, MAX_SPARE_BUFFERS> spares_;
	std::vector<Snapshot> snapshots_;
};
