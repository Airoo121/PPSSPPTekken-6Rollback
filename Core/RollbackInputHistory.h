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

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>

// Input bookkeeping only. The caller owns prediction policy, state snapshots,
// sequence-number expansion, transport, and re-simulation. Use on one owner thread.
// No live integration yet.
template <typename Input, size_t Capacity>
class RollbackInputHistory {
public:
	static_assert(Capacity > 0);
	enum class ReceiveResult { Accepted, Duplicate, Conflict, OutsideWindow };

	bool Reset(uint64_t firstFrame = 0) {
		if (firstFrame > std::numeric_limits<uint64_t>::max() - Capacity)
			return false;
		entries_ = {};
		oldest_ = next_ = confirmedEnd_ = firstFrame;
		correction_.reset();
		return true;
	}

	ReceiveResult Receive(uint64_t frame, const Input &actual) {
		if (!InWindow(frame))
			return ReceiveResult::OutsideWindow;
		Entry &entry = entries_[frame % Capacity];
		if (entry.actual)
			return *entry.actual == actual ? ReceiveResult::Duplicate : ReceiveResult::Conflict;
		entry.actual = actual;
		if (entry.used && !(*entry.used == actual) && (!correction_ || frame < *correction_))
			correction_ = frame;
		while (InWindow(confirmedEnd_) && entries_[confirmedEnd_ % Capacity].actual)
			++confirmedEnd_;
		return ReceiveResult::Accepted;
	}

	// Call before each simulated frame, with a prediction based only on information
	// available for that frame. A pending correction must be handled first.
	bool TakeNext(const Input &prediction, Input *chosen, bool *predicted = nullptr) {
		if (!chosen || correction_ || !InWindow(next_))
			return false;
		Entry &entry = entries_[next_ % Capacity];
		entry.used = entry.actual ? *entry.actual : prediction;
		*chosen = *entry.used;
		if (predicted)
			*predicted = !entry.actual.has_value();
		++next_;
		return true;
	}

	// Invoke only after the caller has successfully restored the corresponding state.
	// Confirmed inputs survive so corrected simulation can consume them again.
	bool Rewind(uint64_t frame) {
		if (frame < oldest_ || frame > next_ || (correction_ && frame > *correction_))
			return false;
		for (uint64_t f = frame; f < next_; ++f)
			entries_[f % Capacity].used.reset();
		next_ = frame;
		correction_.reset();
		return true;
	}

	// The caller must retain a checkpoint at frame before discarding older inputs.
	bool DiscardBefore(uint64_t frame) {
		if (frame < oldest_ || frame > next_ || frame > confirmedEnd_ ||
			(correction_ && frame > *correction_) ||
			frame > std::numeric_limits<uint64_t>::max() - Capacity)
			return false;
		for (uint64_t f = oldest_; f < frame; ++f)
			entries_[f % Capacity] = {};
		oldest_ = frame;
		return true;
	}

	uint64_t NextFrame() const { return next_; }
	uint64_t ConfirmedEnd() const { return confirmedEnd_; }
	std::optional<uint64_t> CorrectionFrame() const { return correction_; }

private:
	struct Entry {
		std::optional<Input> actual;
		std::optional<Input> used;
	};
	bool InWindow(uint64_t frame) const { return frame >= oldest_ && frame - oldest_ < Capacity; }
	std::array<Entry, Capacity> entries_{};
	uint64_t oldest_ = 0;
	uint64_t next_ = 0;
	uint64_t confirmedEnd_ = 0;
	std::optional<uint64_t> correction_;
};
