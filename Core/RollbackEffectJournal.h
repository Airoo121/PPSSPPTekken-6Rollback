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

#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>
#include <vector>

// Single-owner-thread effect recording. Payloads must be bounded value types,
// without host pointers. This does not serialize sockets or restore emulated waits.
// Request divergence is sticky until abort; later matching calls cannot conceal it.
// The caller owns state checkpoints and must restore the live head before aborting
// replay. No HLE integration is enabled by this component.
template <typename Request, typename Result, size_t Capacity>
class RollbackEffectJournal {
public:
	static_assert(Capacity > 0);
	static_assert(std::is_nothrow_copy_assignable<Request>::value);
	static_assert(std::is_nothrow_copy_assignable<Result>::value);
	struct Position {
		const RollbackEffectJournal *owner;
		uint64_t epoch;
		uint64_t index;
	};
	enum class Status { Live, Replayed, Full, Diverged, Exhausted, InvalidOutput };

	RollbackEffectJournal() : entries_(Capacity) {}
	RollbackEffectJournal(const RollbackEffectJournal &) = delete;
	RollbackEffectJournal &operator=(const RollbackEffectJournal &) = delete;
	Position Mark() const { return {this, epoch_, replaying_ ? cursor_ : end_}; }
	bool IsReplaying() const { return replaying_; }
	bool HasDiverged() const { return diverged_; }
	bool IsRetained(Position position) const { return Contains(position); }
	// Owning-thread diagnostic; valid only until the next journal mutation.
	const Request *NextReplayRequest() const { return replaying_ && cursor_ < end_ ? &entries_[cursor_ % Capacity].request : nullptr; }

	// The callback performs one external operation and returns its result, including
	// errors such as WOULD_BLOCK. It is never invoked in replay or when history is full.
	template <typename LiveOperation>
	Status Call(const Request &request, Result *result, LiveOperation live) {
		static_assert(std::is_nothrow_invocable_r<Result, LiveOperation>::value);
		if (!result)
			return Status::InvalidOutput;
		if (replaying_) {
			if (diverged_)
				return Status::Diverged;
			if (cursor_ == end_)
				return Status::Exhausted;
			const Entry &entry = entries_[cursor_ % Capacity];
			if (!(entry.request == request)) {
				diverged_ = true;
				return Status::Diverged;
			}
			*result = entry.result;
			++cursor_;
			return Status::Replayed;
		}
		if (end_ - begin_ == Capacity || end_ == (std::numeric_limits<uint64_t>::max)())
			return Status::Full;
		Entry &entry = entries_[end_ % Capacity];
		entry.request = request;
		entry.result = live();
		*result = entry.result;
		++end_;
		return Status::Live;
	}

	bool BeginReplay(Position position) {
		if (replaying_ || !Contains(position))
			return false;
		cursor_ = position.index;
		replaying_ = true;
		return true;
	}

	// Discard an uncommitted branch only after it consumed every recorded effect.
	// The provider must restore the complete machine before restarting the cursor.
	// This never switches to live mode or clears a divergence.
	bool RestartReplay(Position position) {
		if (!replaying_ || diverged_ || cursor_ != end_ || !Contains(position))
			return false;
		cursor_ = position.index;
		return true;
	}

	// Reaching the recorded end does not automatically authorize live operations.
	// The caller must also establish that game-state catch-up has completed.
	bool FinishReplay() {
		if (!replaying_ || diverged_ || cursor_ != end_)
			return false;
		replaying_ = false;
		return true;
	}

	// Only after the caller has recovered its pre-replay state.
	void AbortReplay() { replaying_ = false; diverged_ = false; }

	bool DiscardBefore(Position position) {
		if (replaying_ || !Contains(position))
			return false;
		for (uint64_t i = begin_; i < position.index; ++i)
			entries_[i % Capacity] = {};
		begin_ = position.index;
		return true;
	}

	bool Reset() {
		if (replaying_ || epoch_ == (std::numeric_limits<uint64_t>::max)())
			return false;
		for (auto &entry : entries_) entry = {};
		begin_ = end_ = cursor_ = 0;
		++epoch_;
		return true;
	}

private:
	struct Entry { Request request{}; Result result{}; };
	bool Contains(Position position) const {
		return position.owner == this && position.epoch == epoch_ && position.index >= begin_ && position.index <= end_;
	}
	// Allocate the fixed entry budget once, keeping large packet journals out
	// of aggregate initialization and stack storage. Never resize this vector.
	std::vector<Entry> entries_;
	uint64_t epoch_ = 1;
	uint64_t begin_ = 0;
	uint64_t end_ = 0;
	uint64_t cursor_ = 0;
	bool replaying_ = false;
	bool diverged_ = false;
};
