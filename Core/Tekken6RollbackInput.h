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

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "Core/RollbackInputHistory.h"

// ULUS10466's extracted type-5 BODY, not a PDP/relay packet. No live hook or
// session negotiation is installed here. Dark Resurrection uses a separate profile.
namespace Tekken6Rollback {

inline uint32_t ReadWord(const uint8_t *p) {
	return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

inline void WriteWord(uint8_t *p, uint32_t word) {
	for (size_t i = 0; i < 4; ++i) {
		p[i] = uint8_t(word >> (8 * i));
	}
}

// Tekken 6's own button repeat (0x088AB0B0), used to predict a held input. A record
// has two groups, raw and mapped buttons, of three words: held, just pressed and
// repeat. A press sets all three bits; while the button stays down the repeat bit
// comes back 20 updates later and then every 6. Predicting no repeat made a held
// button cost the opponent ten rollbacks a second (2026-12-23: 265 for 12 changes).
struct HoldRepeat {
	static constexpr uint8_t FIRST = 20, NEXT = 6;
	static constexpr size_t STATE_BYTES = 64;  // Updates until the next repeat, per button and group.
	static void Observe(uint8_t *state, const uint8_t *record) {
		for (size_t group = 0; group < 2; ++group) {
			const uint32_t held = ReadWord(record + 12 * group), pressed = ReadWord(record + 12 * group + 4), repeat = ReadWord(record + 12 * group + 8);
			for (size_t bit = 0; bit < 32; ++bit) {
				uint8_t &left = state[group * 32 + bit];
				const uint32_t mask = 1u << bit;
				if (!(held & mask) || (pressed & mask)) left = FIRST;
				else if (repeat & mask) left = NEXT;
				// Due but not seen: the game skipped a sample, and its timer went on.
				else left = left > 1 ? left - 1 : NEXT - 1;
			}
		}
	}
	// The held buttons stay down: this update's record becomes the next one's.
	static void Predict(uint8_t *state, uint8_t *record) {
		for (size_t group = 0; group < 2; ++group) {
			const uint32_t held = ReadWord(record + 12 * group);
			uint32_t repeat = 0;
			for (size_t bit = 0; bit < 32; ++bit) {
				uint8_t &left = state[group * 32 + bit];
				if (!((held >> bit) & 1)) left = FIRST;
				else if (left > 1) --left;
				else { left = NEXT; repeat |= 1u << bit; }
			}
			WriteWord(record + 12 * group + 4, 0);
			WriteWord(record + 12 * group + 8, repeat);
		}
	}
};

struct Input {
	std::array<uint32_t, 6> words{};
	uint32_t auxiliary = 0;
	bool operator==(const Input &other) const { return words == other.words && auxiliary == other.auxiliary; }

	// Experimental hold-last policy supported by the captured remote ring.
	// The caller must still validate analog/repeat/auxiliary behavior in gameplay.
	Input PredictHeld() const { return {{words[0], 0, 0, words[3], 0, 0}, auxiliary}; }

	bool ToNormalized(uint8_t *bytes, size_t size) const {
		if (!bytes || size != 76 || auxiliary > 1) {
			return false;
		}
		for (size_t i = 0; i < 6; ++i) {
			WriteWord(bytes + 4 * i, words[i]);
		}
		for (size_t i = 24; i < 72; ++i) {
			bytes[i] = 0;
		}
		WriteWord(bytes + 72, auxiliary);
		return true;
	}

	static bool FromNormalized(const uint8_t *bytes, size_t size, Input *out) {
		if (!bytes || !out || size != 76 || ReadWord(bytes + 72) > 1) {
			return false;
		}
		for (size_t i = 24; i < 72; ++i) {
			if (bytes[i]) {
				return false;
			}
		}
		Input input;
		for (size_t i = 0; i < 6; ++i) {
			input.words[i] = ReadWord(bytes + 4 * i);
		}
		input.auxiliary = ReadWord(bytes + 72);
		*out = input;
		return true;
	}
};

struct Batch {
	static constexpr size_t MAX_INPUTS = 8;
	static constexpr size_t MAX_BYTES = 8 + 24 * MAX_INPUTS;
	uint8_t tag = 0;  // Unresolved game dispatcher tag; not a player ID.
	uint8_t count = 0;
	uint8_t unusedFlags = 0;
	uint8_t reserved = 0;
	uint32_t sequence = 0;
	std::array<Input, MAX_INPUTS> inputs{};

	static bool Decode(const uint8_t *bytes, size_t size, Batch *out) {
		if (!bytes || !out || size < 8 || bytes[1] > MAX_INPUTS || size != 8 + size_t(bytes[1]) * 24) {
			return false;
		}
		Batch batch;
		batch.tag = bytes[0];
		batch.count = bytes[1];
		batch.unusedFlags = uint8_t(bytes[2] & (0xFFU << batch.count));
		batch.reserved = bytes[3];
		batch.sequence = ReadWord(bytes + 4);
		for (size_t i = 0; i < batch.count; ++i) {
			for (size_t w = 0; w < 6; ++w) {
				batch.inputs[i].words[w] = ReadWord(bytes + 8 + 24 * i + 4 * w);
			}
			batch.inputs[i].auxiliary = (bytes[2] >> i) & 1;
		}
		*out = batch;
		return true;
	}

	bool Encode(uint8_t *bytes, size_t size, size_t *written) const {
		if (!bytes || !written || count > MAX_INPUTS || size < 8 + size_t(count) * 24 ||
			(unusedFlags & ((1U << count) - 1)) != 0) {
			return false;
		}
		uint8_t flags = unusedFlags;
		for (size_t i = 0; i < count; ++i) {
			if (inputs[i].auxiliary > 1) {
				return false;
			}
			flags |= uint8_t(inputs[i].auxiliary << i);
		}
		bytes[0] = tag;
		bytes[1] = count;
		bytes[2] = flags;
		bytes[3] = reserved;
		WriteWord(bytes + 4, sequence);
		for (size_t i = 0; i < count; ++i) {
			for (size_t w = 0; w < 6; ++w) {
				WriteWord(bytes + 8 + 24 * i + 4 * w, inputs[i].words[w]);
			}
		}
		*written = 8 + size_t(count) * 24;
		return true;
	}
};

// Regular game datagram framing verified against ULUS10466's writer/parser
// and captured UDP payloads. Unknown message types remain opaque; this parser
// does not acknowledge, retire or suppress the game's control messages.
struct WirePacket {
	static constexpr size_t MAX_BYTES = 1024;
	static constexpr size_t MESSAGE_CAPACITY = (MAX_BYTES - 14) / 12;
	struct Message {
		uint16_t sequence = 0;
		uint16_t type = 0;
		uint16_t properties = 0;
		uint16_t flags = 0;
		uint16_t bodyOffset = 0;
		uint16_t bodyBytes = 0;
	};
	uint16_t flags = 0;
	uint16_t reserved = 0;
	uint16_t count = 0;
	std::array<Message, MESSAGE_CAPACITY> messages{};

	static bool Decode(const uint8_t *bytes, size_t size, WirePacket *out) {
		if (!bytes || !out || size < 26 || size > MAX_BYTES || ReadWord(bytes) != size) {
			return false;
		}
		auto half = [&](size_t offset) { return uint16_t(bytes[offset] | (uint16_t(bytes[offset + 1]) << 8)); };
		if (half(4) != 0x100 || (half(6) & 1) != 0 || half(size - 2) != 0xDEAD) {
			return false;
		}
		WirePacket packet;
		packet.flags = half(6);
		packet.reserved = half(8);
		packet.count = half(10);
		if (!packet.count || packet.count > MESSAGE_CAPACITY) {
			return false;
		}
		size_t offset = 12;
		for (size_t i = 0; i < packet.count; ++i) {
			if (size - 2 - offset < 12) {
				return false;
			}
			const auto length = half(offset);
			if (length < 12 || length > size - 2 - offset || half(offset + length - 2) != 0xBEAF) {
				return false;
			}
			packet.messages[i] = {half(offset + 2), half(offset + 4), half(offset + 6), half(offset + 8),
				uint16_t(offset + 10), uint16_t(length - 12)};
			offset += length;
		}
		if (offset != size - 2) {
			return false;
		}
		*out = packet;
		return true;
	}
};

// First version of every local input this round, by native sequence. A rollback
// replay samples the pad again on slightly different guest timing, so the ring
// can end up with another record for a sequence that was already sent or already
// used here. The opponent keeps what it received first, so a later resend of the
// changed record ended the match ("Conflicting confirmed remote input", 160 ms
// ENet, 2026-12-21). Host memory only: the guest ring is never written.
class LocalInputLedger {
public:
	static constexpr size_t CAPACITY = 512;  // More than the game's 300-record ring.
	// Keeps the first version. Returns true if `input` differed and was put back.
	bool Pin(uint32_t sequence, Input *input) {
		if (!input) return false;
		Entry &entry = entries_[sequence % CAPACITY];
		if (!entry.valid || entry.sequence != sequence) {
			// Never let a very old retransmission evict a newer record.
			if (entry.valid && int32_t(sequence - entry.sequence) < 0) return false;
			entry = {*input, sequence, true};
			return false;
		}
		if (entry.input == *input) return false;
		*input = entry.input;
		++restored_;
		lastRestored_ = sequence;
		return true;
	}
	// Pins every input of one outgoing game datagram (with or without the 32-byte
	// private-room header) and rewrites changed ones in place. The format has no
	// checksum. Returns the number of inputs put back.
	// Sequences before `first` belong to the round's start-up and are left alone.
	size_t PinPacket(uint8_t *bytes, size_t size, uint8_t tag, uint32_t first) {
		if (!bytes) return 0;
		if (size >= 32 && ReadWord(bytes) == 0x50473654 && ReadWord(bytes + 4) == 0x2001 && ReadWord(bytes + 28) == size - 32) {
			bytes += 32; size -= 32;
		}
		WirePacket packet;
		if (!WirePacket::Decode(bytes, size, &packet)) return 0;
		size_t changed = 0;
		for (size_t m = 0; m < packet.count; ++m) {
			const auto &message = packet.messages[m];
			Batch batch;
			if (message.type != 5 || !Batch::Decode(bytes + message.bodyOffset, message.bodyBytes, &batch) || batch.tag != tag) continue;
			size_t batchChanged = 0;
			for (uint32_t i = 0; i < batch.count; ++i) {
				if (batch.sequence + i - first < 0x40000000U && Pin(batch.sequence + i, &batch.inputs[i])) ++batchChanged;
			}
			size_t written = 0;
			if (batchChanged && batch.Encode(bytes + message.bodyOffset, message.bodyBytes, &written)) changed += batchChanged;
		}
		return changed;
	}
	// The first version of `sequence`, or null when it was never used or sent.
	const Input *Find(uint32_t sequence) const {
		const Entry &entry = entries_[sequence % CAPACITY];
		return entry.valid && entry.sequence == sequence ? &entry.input : nullptr;
	}
	uint64_t Restored() const { return restored_; }
	uint32_t LastRestored() const { return lastRestored_; }
private:
	struct Entry { Input input; uint32_t sequence = 0; bool valid = false; };
	std::array<Entry, CAPACITY> entries_{};
	uint64_t restored_ = 0;
	uint32_t lastRestored_ = 0;
};

// Single simulation owner. Host confirmations survive guest rewind. The caller
// restores the matching machine snapshot before RewindAfterRestore and retains
// that snapshot before RetireBefore. This class never edits the game's input ring.
template <size_t Capacity>
class RemoteInputs {
public:
	static_assert(Capacity >= Batch::MAX_INPUTS && Capacity < 0x80000000ULL);
	enum class ReceiveResult { Accepted, Duplicate, Empty, Malformed, WrongTag, OutsideWindow, Conflict, Inactive };

	bool Reset(std::string_view discID, uint32_t firstSequence, uint8_t tag, size_t predictionLimit, const Input &seed = {}) {
		if (discID != "ULUS10466" || predictionLimit >= Capacity || seed.auxiliary > 1) {
			return false;
		}
		if (!history_.Reset(firstSequence)) {
			return false;
		}
		oldest_ = firstSequence;
		seed_ = seed;
		used_ = {};
		tag_ = tag;
		predictionLimit_ = predictionLimit;
		active_ = true;
		return true;
	}

	void Deactivate() {
		history_.Reset();
		used_ = {};
		seed_ = {};
		oldest_ = 0;
		active_ = false;
	}

	ReceiveResult ReceiveBody(const uint8_t *bytes, size_t size) {
		if (!active_) {
			return ReceiveResult::Inactive;
		}
		Batch batch;
		if (!Batch::Decode(bytes, size, &batch)) {
			return ReceiveResult::Malformed;
		}
		if (batch.tag != tag_) {
			return ReceiveResult::WrongTag;
		}
		if (!batch.count) {
			return ReceiveResult::Empty;
		}
		// Expand inside the retained window, allowing a retransmitted prefix whose
		// inputs were already retired. Only its still-retained suffix is ingested.
		const uint32_t delta = batch.sequence - uint32_t(oldest_);
		uint64_t first = oldest_;
		size_t skip = 0;
		if (delta < Capacity) {
			if (size_t(delta) + batch.count > Capacity) {
				return ReceiveResult::OutsideWindow;
			}
			first += delta;
		} else {
			const uint32_t behind = uint32_t(oldest_) - batch.sequence;
			if (behind >= batch.count) {
				return ReceiveResult::OutsideWindow;
			}
			skip = behind;
		}
		auto candidate = history_;
		bool accepted = false;
		for (size_t i = skip; i < batch.count; ++i) {
			const auto result = candidate.Receive(first + i - skip, batch.inputs[i]);
			if (result == History::ReceiveResult::Conflict) {
				return ReceiveResult::Conflict;
			}
			if (result == History::ReceiveResult::OutsideWindow) {
				return ReceiveResult::OutsideWindow;
			}
			accepted |= result == History::ReceiveResult::Accepted;
		}
		// An invalid tail cannot partially confirm the front of a packet.
		history_ = candidate;
		return accepted ? ReceiveResult::Accepted : ReceiveResult::Duplicate;
	}

	// Call only after validating the negotiated opponent/session outside this class.
	// Return values concern input messages; all other messages still belong to the
	// normal game protocol. A malformed/conflicting tail commits no earlier inputs.
	ReceiveResult ReceivePacket(const uint8_t *bytes, size_t size) {
		if (!active_) {
			return ReceiveResult::Inactive;
		}
		WirePacket packet;
		if (!WirePacket::Decode(bytes, size, &packet)) {
			return ReceiveResult::Malformed;
		}
		auto candidate = *this;
		bool accepted = false;
		bool duplicate = false;
		for (size_t i = 0; i < packet.count; ++i) {
			const auto &message = packet.messages[i];
			if (message.type != 5) {
				continue;
			}
			const auto result = candidate.ReceiveBody(bytes + message.bodyOffset, message.bodyBytes);
			if (result == ReceiveResult::Accepted) {
				accepted = true;
			} else if (result == ReceiveResult::Duplicate) {
				duplicate = true;
			} else if (result != ReceiveResult::Empty) {
				return result;
			}
		}
		*this = candidate;
		return accepted ? ReceiveResult::Accepted : duplicate ? ReceiveResult::Duplicate : ReceiveResult::Empty;
	}

	bool TakeNext(Input *chosen, bool *predicted = nullptr) {
		if (!active_ || !chosen) {
			return false;
		}
		const uint64_t frame = history_.NextFrame();
		const uint64_t confirmed = history_.ConfirmedEnd();
		if (frame >= confirmed && frame - confirmed >= predictionLimit_) {
			return false;
		}
		const Input &previous = frame == oldest_ ? seed_ : used_[(frame - 1) % Capacity];
		if (!history_.TakeNext(previous.PredictHeld(), chosen, predicted)) {
			return false;
		}
		used_[frame % Capacity] = *chosen;
		return true;
	}

	bool RewindAfterRestore(uint64_t frame) { return active_ && history_.Rewind(frame); }

	bool RetireBefore(uint64_t frame) {
		if (!active_ || !history_.DiscardBefore(frame)) {
			return false;
		}
		if (frame > oldest_) {
			seed_ = used_[(frame - 1) % Capacity];
		}
		oldest_ = frame;
		return true;
	}

	uint64_t NextFrame() const { return history_.NextFrame(); }
	uint64_t ConfirmedEnd() const { return history_.ConfirmedEnd(); }
	std::optional<uint64_t> CorrectionFrame() const { return history_.CorrectionFrame(); }

private:
	using History = RollbackInputHistory<Input, Capacity>;
	History history_;
	std::array<Input, Capacity> used_{};
	Input seed_{};
	uint64_t oldest_ = 0;
	size_t predictionLimit_ = 0;
	uint8_t tag_ = 0;
	bool active_ = false;
};

}  // namespace Tekken6Rollback
