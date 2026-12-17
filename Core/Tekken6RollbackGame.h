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
#include <cmath>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

#include "Core/Tekken6RollbackInput.h"

namespace Tekken6Rollback {

// ULUS10466's native input-copy return. This identifies a selected input record,
// not a display flip, network session, writable prediction slot or safe restore.
enum class InputMode : uint32_t { Offline = 0, Online = 1 };
struct ConsumerRegisters {
	uint32_t pc = 0;
	uint32_t manager = 0;  // s1
	uint32_t slot = 0;     // s2, native slot 1/2
	uint32_t record = 0;   // v0, result of the native getter
};
struct ConsumerCut {
	uint32_t manager = 0;
	uint32_t slot = 0;
	uint32_t localSlot = 0;  // Zero in offline mode, whose manager does not define a network owner.
	uint32_t sequence = 0;
	uint32_t producer = 0;
	uint32_t record = 0;
	uint32_t ringCapacity = 0;
	uint8_t flags = 0;
	bool remote = false;
};
inline constexpr uint32_t CONSUMER_PC = 0x088AA0FC;
inline constexpr uint32_t INPUT_MANAGER_POINTER = 0x08C19CCC;
inline constexpr std::array<uint32_t, 8> CONSUMER_SIGNATURE{
	0x0E26DFD2, 0x02402821, 0x1040FFF7, 0x00404021,
	0x8C420004, 0x8D040008, 0x8D030000, 0xAE020094,
};

// Reader must implement CanRead(address,size), Word(address), Byte(address) and
// Instruction(address), resolving JIT/replacement instructions for the latter.
// Call on the CPU owner: checks and reads must not race guest execution.
template <typename Reader>
bool InspectConsumer(std::string_view discID, uint32_t memoryBytes, InputMode mode, uint32_t expectedSlot,
	const ConsumerRegisters &regs, const Reader &memory, ConsumerCut *out) {
	if (!out || discID != "ULUS10466" || memoryBytes != 32 * 1024 * 1024 ||
		(mode != InputMode::Offline && mode != InputMode::Online) || regs.pc != CONSUMER_PC ||
		expectedSlot < 1 || expectedSlot > 2 || regs.slot != expectedSlot) {
		return false;
	}
	auto userRange = [&](uint32_t address, uint32_t size) {
		return address >= 0x08800000 && address < 0x0A000000 && size <= 0x0A000000 - address && memory.CanRead(address, size);
	};
	if (!userRange(CONSUMER_PC - 8, (uint32_t)CONSUMER_SIGNATURE.size() * 4) || !userRange(INPUT_MANAGER_POINTER, 4)) {
		return false;
	}
	for (size_t i = 0; i < CONSUMER_SIGNATURE.size(); ++i) {
		if (memory.Instruction(CONSUMER_PC - 8 + (uint32_t)i * 4) != CONSUMER_SIGNATURE[i]) {
			return false;
		}
	}
	if (!userRange(regs.manager, 112) || memory.Word(INPUT_MANAGER_POINTER) != regs.manager ||
		memory.Word(regs.manager + 8) != 1 || memory.Word(regs.manager + 16) != (uint32_t)mode) {
		return false;
	}
	const uint32_t localSlot = mode == InputMode::Online ? memory.Word(regs.manager + 20) : 0;
	if (mode == InputMode::Online && (localSlot < 1 || localSlot > 2)) {
		return false;
	}
	const uint32_t index = expectedSlot - 1;
	const uint32_t capacity = mode == InputMode::Online ? 300 : 60;
	const uint32_t first = memory.Word(regs.manager + 28 + 16 * index);
	const uint32_t end = memory.Word(regs.manager + 32 + 16 * index);
	const uint32_t flags = memory.Word(regs.manager + 60 + 16 * index);
	const uint32_t sequence = memory.Word(regs.manager + 96 + 4 * index);
	const uint32_t producer = memory.Word(regs.manager + 88 + 4 * index);
	const uint32_t distance = producer - sequence;  // Native counters wrap at 2^32.
	if (!userRange(first, capacity * 76) || end != first + capacity * 76 || !userRange(flags, capacity) ||
		!distance || distance > capacity) {
		return false;
	}
	const uint32_t ringIndex = sequence % capacity;
	const uint8_t recordFlags = memory.Byte(flags + ringIndex);
	if ((recordFlags & 3) != 3 || (mode == InputMode::Online && (recordFlags & 4)) ||
		regs.record != first + ringIndex * 76) {
		return false;
	}
	*out = {regs.manager, expectedSlot, localSlot, sequence, producer, regs.record, capacity,
		recordFlags, mode == InputMode::Online && expectedSlot != localSlot};
	return true;
}

// One native input consumption owns one scene, including before GGPO starts.
// A second consumption cannot replace an outstanding scene ticket.
class ConsumedSceneTicket {
public:
	bool Consumed(uint32_t manager, uint32_t sequence) {
		if (!manager || pending_ || (manager_ && (manager_ != manager || sequence != sequence_ + 1))) return false;
		manager_ = manager; sequence_ = sequence; pending_ = true; return true;
	}
	bool Pending() const { return pending_; }
	bool Matches(uint32_t manager, uint32_t sequence) const { return pending_ && manager_ == manager && sequence_ == sequence; }
	bool Complete(uint32_t manager, uint32_t sequence) {
		if (!Matches(manager, sequence)) return false;
		pending_ = false; return true;
	}
private:
	uint32_t manager_ = 0, sequence_ = 0;
	bool pending_ = false;
};

// This reset clears queues, but a preceding mode setter can clear them earlier.
// Callers distinguish online/offline setup; they do not prove a shared new round.
enum class InputResetKind { OnlineSetup, OfflineCleanup };
struct InputResetRegisters { uint32_t pc = 0, manager = 0, caller = 0; };
struct InputResetCut {
	InputResetKind kind = InputResetKind::OnlineSetup;
	uint32_t manager = 0, localSlot = 0;
	uint32_t modeBefore = 0, modeAfter = 0;
	std::array<uint32_t, 2> sequence{}, producer{};
};
// The retired terminal scene may poll inputs before requesting queue cleanup.
// Only a short, forward, locally paired cursor is supported by this profile.
inline bool RetiredResetCursor(uint32_t terminalSequence, const InputResetCut &cut) {
	return cut.sequence[0] == cut.sequence[1] && cut.sequence[0] >= terminalSequence &&
		cut.sequence[0] - terminalSequence <= 8;
}
inline constexpr uint32_t INPUT_RESET_PC = 0x089B83B0;
inline constexpr uint32_t ONLINE_RESET_CALLER = 0x08A2A8FC;
inline constexpr uint32_t OFFLINE_RESET_CALLER = 0x08A2B654;
inline constexpr std::array<uint32_t, 19> INPUT_RESET_SIGNATURE{
	0x27BDFFF0, 0xAFB00000, 0x24050001, 0xAFBF0004, 0x0E26E036, 0x00808021,
	0x02002021, 0xAE000058, 0x24050002, 0xAE000060, 0x0E26E036, 0xAE000068,
	0xAE00006C, 0xAE00005C, 0xAE000064, 0x8FBF0004, 0x8FB00000, 0x03E00008, 0x27BD0010,
};
template <typename Reader>
bool InspectInputReset(std::string_view discID, uint32_t memoryBytes, const InputResetRegisters &regs,
	const Reader &memory, InputResetCut *out) {
	if (!out || discID != "ULUS10466" || memoryBytes != 32 * 1024 * 1024 || regs.pc != INPUT_RESET_PC ||
		(regs.caller != ONLINE_RESET_CALLER && regs.caller != OFFLINE_RESET_CALLER)) return false;
	auto range = [&](uint32_t address, uint32_t size) {
		return !(address & 3) && address >= 0x08800000 && address < 0x0A000000 &&
			size <= 0x0A000000 - address && memory.CanRead(address, size);
	};
	if (!range(INPUT_RESET_PC, (uint32_t)INPUT_RESET_SIGNATURE.size() * 4) ||
		!range(INPUT_MANAGER_POINTER, 4) || !range(regs.manager, 112) || !range(regs.caller - 8, 8)) return false;
	for (size_t i = 0; i < INPUT_RESET_SIGNATURE.size(); ++i)
		if (memory.Instruction(INPUT_RESET_PC + (uint32_t)i * 4) != INPUT_RESET_SIGNATURE[i]) return false;
	const bool online = regs.caller == ONLINE_RESET_CALLER;
	const uint32_t local = memory.Word(regs.manager + 20);
	if (memory.Instruction(regs.caller - 8) != 0x0E26E0EC || memory.Instruction(regs.caller - 4) != 0x02002021 ||
		memory.Word(INPUT_MANAGER_POINTER) != regs.manager || memory.Word(regs.manager + 8) != 1 ||
		memory.Word(regs.manager + 16) != (online ? 1U : 0U) || local < 1 || local > 2) return false;
	InputResetCut cut;
	cut.kind = online ? InputResetKind::OnlineSetup : InputResetKind::OfflineCleanup;
	cut.manager = regs.manager; cut.localSlot = local;
	cut.modeBefore = cut.modeAfter = online ? 1U : 0U;
	for (uint32_t i = 0; i < 2; ++i) {
		cut.sequence[i] = memory.Word(regs.manager + 96 + 4 * i);
		cut.producer[i] = memory.Word(regs.manager + 88 + 4 * i);
	}
	*out = cut;
	return true;
}

// This setter precedes the reset call and can clear both queues itself when
// the mode changes. Fence its entry before any old-epoch counters are lost.
struct InputModeResetRegisters { uint32_t pc = 0, manager = 0, caller = 0, targetMode = 0; };
inline constexpr uint32_t INPUT_MODE_RESET_PC = 0x089B8C2C;
inline constexpr uint32_t ONLINE_MODE_RESET_CALLER = 0x08A2A8F4;
inline constexpr uint32_t OFFLINE_MODE_RESET_CALLER = 0x08A2B64C;
inline constexpr std::array<uint32_t, 44> INPUT_MODE_RESET_SIGNATURE{
	0x27BDFFF0, 0xAFB10004, 0x00A08821, 0xAFB00000, 0xAFBF0008, 0x8C820010,
	0x10450019, 0x00808021, 0x0E26E29A, 0xAE050010, 0x02002021, 0x02203021,
	0x0E26E225, 0x24050001, 0x02203021, 0x02002021, 0x0E26E225, 0x24050002,
	0x02002021, 0x0E26E036, 0x24050001, 0x02002021, 0x0E26E036, 0x24050002,
	0xAE000058, 0xAE000060, 0xAE000068, 0xAE00005C, 0xAE000064, 0x12200007,
	0xAE00006C, 0xAE00000C, 0x8FBF0008, 0x8FB10004, 0x8FB00000, 0x03E00008,
	0x27BD0010, 0x24020001, 0xAE02000C, 0x8FBF0008, 0x8FB10004, 0x8FB00000,
	0x03E00008, 0x27BD0010,
};
template <typename Reader>
bool InspectInputModeReset(std::string_view discID, uint32_t memoryBytes, const InputModeResetRegisters &regs,
	const Reader &memory, InputResetCut *out) {
	if (!out || discID != "ULUS10466" || memoryBytes != 32 * 1024 * 1024 || regs.pc != INPUT_MODE_RESET_PC ||
		(regs.caller != ONLINE_MODE_RESET_CALLER && regs.caller != OFFLINE_MODE_RESET_CALLER)) return false;
	auto range = [&](uint32_t address, uint32_t bytes) {
		return !(address & 3) && address >= 0x08800000 && address < 0x0A000000 &&
			bytes <= 0x0A000000 - address && memory.CanRead(address, bytes);
	};
	if (!range(INPUT_MODE_RESET_PC, (uint32_t)INPUT_MODE_RESET_SIGNATURE.size() * 4) ||
		!range(INPUT_RESET_PC, (uint32_t)INPUT_RESET_SIGNATURE.size() * 4) ||
		!range(INPUT_MANAGER_POINTER, 4) || !range(regs.manager, 112) || !range(regs.caller - 8, 16)) return false;
	for (size_t i = 0; i < INPUT_MODE_RESET_SIGNATURE.size(); ++i)
		if (memory.Instruction(INPUT_MODE_RESET_PC + (uint32_t)i * 4) != INPUT_MODE_RESET_SIGNATURE[i]) return false;
	for (size_t i = 0; i < INPUT_RESET_SIGNATURE.size(); ++i)
		if (memory.Instruction(INPUT_RESET_PC + (uint32_t)i * 4) != INPUT_RESET_SIGNATURE[i]) return false;
	const bool online = regs.caller == ONLINE_MODE_RESET_CALLER;
	const uint32_t local = memory.Word(regs.manager + 20), mode = memory.Word(regs.manager + 16);
	if (regs.targetMode != (online ? 1U : 0U) || mode > 1 ||
		memory.Instruction(regs.caller - 8) != 0x0E26E30B ||
		memory.Instruction(regs.caller - 4) != (online ? 0U : 0x00002821U) ||
		memory.Instruction(regs.caller) != 0x0E26E0EC || memory.Instruction(regs.caller + 4) != 0x02002021 ||
		memory.Word(INPUT_MANAGER_POINTER) != regs.manager || memory.Word(regs.manager + 8) != 1 || local < 1 || local > 2) return false;
	InputResetCut cut;
	cut.kind = online ? InputResetKind::OnlineSetup : InputResetKind::OfflineCleanup;
	cut.manager = regs.manager; cut.localSlot = local; cut.modeBefore = mode; cut.modeAfter = regs.targetMode;
	for (uint32_t i = 0; i < 2; ++i) {
		cut.sequence[i] = memory.Word(regs.manager + 96 + 4 * i);
		cut.producer[i] = memory.Word(regs.manager + 88 + 4 * i);
	}
	*out = cut;
	return true;
}

// Read-only local ring evidence at the verified pre-clear reset. The producer
// interval identifies retained generations; presence bits alone do not. This
// snapshot neither authenticates a remote epoch nor authorizes packet sending.
struct RetainedLocalTail {
	static constexpr uint32_t CAPACITY = 32;
	struct Record {
		uint32_t sequence = 0;
		uint8_t flags = 0;
		std::array<uint8_t, 76> raw{};
		Input input;  // Native type-5 projection; local-only analog bytes stay in raw.
	};
	uint32_t manager = 0, localSlot = 0, consumed = 0, producer = 0, sent = 0, count = 0;
	std::array<Record, CAPACITY> records{};
};
namespace Detail {
template <typename Reader, typename Inspect>
bool InspectRetainedLocalTailAtCut(const Reader &memory, const Inspect &inspect, uint32_t expectedManager,
	uint32_t expectedLocal, uint32_t firstSequence, uint32_t maxUpdates, RetainedLocalTail *out) {
	InputResetCut cut;
	if (!out || maxUpdates < 600 || maxUpdates > 3600 ||
		!inspect(&cut) || cut.kind != InputResetKind::OnlineSetup ||
		cut.manager != expectedManager || cut.localSlot != expectedLocal || cut.sequence[0] != cut.sequence[1]) return false;
	auto range = [&](uint32_t address, uint32_t bytes) {
		return address >= 0x08800000 && address < 0x0A000000 && bytes <= 0x0A000000 - address && memory.CanRead(address, bytes);
	};
	const uint32_t local = cut.localSlot - 1;
	RetainedLocalTail tail;
	tail.manager = cut.manager; tail.localSlot = cut.localSlot;
	tail.consumed = cut.sequence[local]; tail.producer = cut.producer[local];
	tail.sent = memory.Word(cut.manager + 104 + 4 * local);
	const uint32_t produced = tail.producer - firstSequence;
	const uint32_t first = memory.Word(cut.manager + 28 + 16 * local);
	const uint32_t end = memory.Word(cut.manager + 32 + 16 * local);
	const uint32_t flags = memory.Word(cut.manager + 60 + 16 * local);
	if (tail.consumed - firstSequence > maxUpdates || produced > maxUpdates + 300 ||
		tail.producer - tail.consumed > 300 || tail.producer - tail.sent > 300 || (first & 3) ||
		!range(first, 300 * 76) || end != first + 300 * 76 || !range(flags, 300)) return false;
	tail.count = produced < tail.CAPACITY ? produced : tail.CAPACITY;
	for (uint32_t i = 0; i < tail.count; ++i) {
		auto &record = tail.records[i];
		record.sequence = tail.producer - tail.count + i;
		const uint32_t index = record.sequence % 300;
		record.flags = memory.Byte(flags + index);
		if (!(record.flags & 1) || (record.flags & ~0x0F)) return false;
		std::array<uint8_t, 76> wire{};
		for (uint32_t j = 0; j < record.raw.size(); ++j) {
			record.raw[j] = memory.Byte(first + index * 76 + j);
			if (j < 24 || j >= 72) wire[j] = record.raw[j];
		}
		if (!Input::FromNormalized(wire.data(), wire.size(), &record.input)) return false;
	}
	InputResetCut after;
	if (!inspect(&after) || after.kind != cut.kind ||
		after.manager != cut.manager || after.localSlot != cut.localSlot || after.modeBefore != cut.modeBefore ||
		after.modeAfter != cut.modeAfter || after.sequence != cut.sequence ||
		after.producer != cut.producer || memory.Word(cut.manager + 104 + 4 * local) != tail.sent) return false;
	*out = tail;
	return true;
}

}  // namespace Detail

template <typename Reader>
bool InspectRetainedLocalTail(std::string_view discID, uint32_t memoryBytes, const InputResetRegisters &regs,
	const Reader &memory, uint32_t expectedManager, uint32_t expectedLocal, uint32_t firstSequence,
	uint32_t maxUpdates, RetainedLocalTail *out) {
	return Detail::InspectRetainedLocalTailAtCut(memory, [&](InputResetCut *cut) {
		return InspectInputReset(discID, memoryBytes, regs, memory, cut);
	}, expectedManager, expectedLocal, firstSequence, maxUpdates, out);
}

template <typename Reader>
bool InspectRetainedLocalTailAtModeReset(std::string_view discID, uint32_t memoryBytes, const InputModeResetRegisters &regs,
	const Reader &memory, uint32_t expectedManager, uint32_t expectedLocal, uint32_t firstSequence,
	uint32_t maxUpdates, RetainedLocalTail *out) {
	return Detail::InspectRetainedLocalTailAtCut(memory, [&](InputResetCut *cut) {
		return InspectInputModeReset(discID, memoryBytes, regs, memory, cut) && cut->modeBefore == 1;
	}, expectedManager, expectedLocal, firstSequence, maxUpdates, out);
}

// The match loop checks the manager's readiness before reading either player.
// This descriptor distinguishes a missing queue entry from an invalid boundary.
struct ReadinessRegisters {
	uint32_t pc = 0;
	uint32_t manager = 0;  // a0, preserved by the readiness getter
	uint32_t ready = 0;    // v0, native getter result
};
struct ReadinessSlot {
	uint32_t sequence = 0;
	uint32_t producer = 0;
	uint32_t record = 0;
	uint8_t flags = 0;
	bool present = false;
};
// The online scene's timeout monitor reads the next input's cached readiness.
// A consumed input ticket can own a scene even when that next input is missing.
inline constexpr uint32_t SYNC_SCENE_READY_PC = 0x08A2C160;
inline constexpr std::array<uint32_t, 6> SYNC_SCENE_READY_SIGNATURE{
	0x0E221F1C, 0, 0x0E26DE61, 0x00402021, 0x5040006D, 0x8E04039C};
template <typename Reader>
bool InspectConsumedSceneReadiness(const ReadinessRegisters &regs, uint32_t manager,
	uint32_t localSlot, uint32_t nextSequence, const Reader &memory) {
	return (regs.pc == SYNC_SCENE_READY_PC || regs.pc == 0x08A2C414) &&
		regs.manager == manager && regs.ready <= 1 && localSlot >= 1 && localSlot <= 2 &&
		manager >= 0x08800000 && manager <= 0x0A000000 - 112 && !(manager & 3) &&
		memory.CanRead(INPUT_MANAGER_POINTER, 4) && memory.CanRead(manager, 112) &&
		memory.Word(INPUT_MANAGER_POINTER) == manager && memory.Word(manager + 8) == 1 &&
		memory.Word(manager + 16) == 1 && memory.Word(manager + 20) == localSlot &&
		memory.Word(manager + 96) == nextSequence && memory.Word(manager + 100) == nextSequence;
}

struct ReadinessCut {
	uint32_t manager = 0;
	uint32_t localSlot = 0;
	bool nativeReady = false;
	std::array<ReadinessSlot, 2> slots{};
};
inline constexpr uint32_t READINESS_PC = 0x089D7B98;
inline constexpr std::array<uint32_t, 8> READINESS_SIGNATURE{
	0x10400005, 0x24030001, 0x0E26DE61, 0x00402021,
	0x1440006A, 0x00001821, 0x8E440068, 0x1080000F,
};
inline constexpr uint32_t READINESS_GETTER = 0x089B7984;
inline constexpr std::array<uint32_t, 6> READINESS_GETTER_SIGNATURE{
	0x8C820010, 0x10400002, 0x24030001, 0x8C83000C, 0x03E00008, 0x00601021,
};

// Read-only, CPU-owner inspection. Native readiness does not authenticate inputs
// or authorize bypassing the network wait. Missing records must never be read.
namespace Detail {
template <typename Reader>
bool InspectReadinessQueues(std::string_view discID, uint32_t memoryBytes, const ReadinessRegisters &regs,
	const Reader &memory, uint32_t remoteLagLimit, ReadinessCut *out, bool allowSequenceSkew = false) {
	if (!out || remoteLagLimit > 19 || discID != "ULUS10466" || memoryBytes != 32 * 1024 * 1024 || regs.pc != READINESS_PC) {
		return false;
	}
	auto userRange = [&](uint32_t address, uint32_t size) {
		return address >= 0x08800000 && address < 0x0A000000 && size <= 0x0A000000 - address && memory.CanRead(address, size);
	};
	if ((regs.manager & 3) || !userRange(regs.manager, 112) || !userRange(INPUT_MANAGER_POINTER, 4) ||
		!userRange(READINESS_PC - 16, (uint32_t)READINESS_SIGNATURE.size() * 4) ||
		!userRange(READINESS_GETTER, (uint32_t)READINESS_GETTER_SIGNATURE.size() * 4)) {
		return false;
	}
	for (size_t i = 0; i < READINESS_SIGNATURE.size(); ++i) {
		if (memory.Instruction(READINESS_PC - 16 + (uint32_t)i * 4) != READINESS_SIGNATURE[i]) {
			return false;
		}
	}
	for (size_t i = 0; i < READINESS_GETTER_SIGNATURE.size(); ++i) {
		if (memory.Instruction(READINESS_GETTER + (uint32_t)i * 4) != READINESS_GETTER_SIGNATURE[i]) {
			return false;
		}
	}
	if (memory.Word(INPUT_MANAGER_POINTER) != regs.manager || memory.Word(regs.manager + 8) != 1 ||
		memory.Word(regs.manager + 16) != 1 || regs.ready > 1 || memory.Word(regs.manager + 12) != regs.ready) {
		return false;
	}
	ReadinessCut cut;
	cut.manager = regs.manager;
	cut.nativeReady = regs.ready != 0;
	cut.localSlot = memory.Word(regs.manager + 20);
	if (cut.localSlot < 1 || cut.localSlot > 2) {
		return false;
	}
	for (uint32_t i = 0; i < 2; ++i) {
		const uint32_t first = memory.Word(regs.manager + 28 + 16 * i);
		const uint32_t end = memory.Word(regs.manager + 32 + 16 * i);
		const uint32_t flags = memory.Word(regs.manager + 60 + 16 * i);
		const uint32_t sequence = memory.Word(regs.manager + 96 + 4 * i);
		const uint32_t producer = memory.Word(regs.manager + 88 + 4 * i);
		const uint32_t distance = producer - sequence;
		const bool behind = i + 1 != cut.localSlot && sequence - producer <= remoteLagLimit;
		if ((first & 3) || !userRange(first, 300 * 76) || end != first + 300 * 76 || !userRange(flags, 300) ||
			(distance > 300 && !behind)) {
			return false;
		}
		const uint32_t index = sequence % 300;
		const uint8_t recordFlags = memory.Byte(flags + index);
		// Future ring slots can still contain the previous generation's consumed
		// flag (7). Native sequential insertion clears them before writing. The
		// producer counter, not that old presence bit, identifies a real record.
		const bool stale = remoteLagLimit != 0 && behind && recordFlags == 7;
		const bool present = !stale && (recordFlags & 1) != 0;
		// A present record may be followed by additional locally queued inputs
		// while the peer is catching up after a pause. The bounded distance check
		// above still rejects an overrun; only a zero distance can contradict the
		// presence bit (apart from a bounded remote queue trailing its producer).
		if (!stale && ((recordFlags & ~0x0B) || (present ? distance == 0 : recordFlags != 0))) {
			return false;
		}
		cut.slots[i] = {sequence, producer, first + index * 76, recordFlags, present};
	}
	// At this pre-update cut both players normally refer to the same simulation
	// input. During live transport a peer can briefly observe the other native
	// queue a few updates behind while its PDP receive callback is still
	// inserting records. The caller may inspect that bounded transient state and
	// hold the native update; it must never be used to consume a mismatched pair.
	if (!allowSequenceSkew && cut.slots[0].sequence != cut.slots[1].sequence) {
		return false;
	}
	*out = cut;
	return true;
}

}  // namespace Detail

template <typename Reader>
bool InspectReadinessWithRemoteLag(std::string_view discID, uint32_t memoryBytes, const ReadinessRegisters &regs,
	const Reader &memory, uint32_t remoteLagLimit, ReadinessCut *out) {
	return remoteLagLimit <= 8 && Detail::InspectReadinessQueues(discID, memoryBytes, regs, memory, remoteLagLimit, out);
}

// Read-only view used by the live adapter when one native queue is momentarily
// behind the other. Structural checks and ring bounds remain strict; only the
// final equal-sequence check is relaxed so the caller can hold and retry.
template <typename Reader>
bool InspectReadinessWithRemoteLagAndSequenceSkew(std::string_view discID, uint32_t memoryBytes,
	const ReadinessRegisters &regs, const Reader &memory, uint32_t remoteLagLimit, ReadinessCut *out) {
	return remoteLagLimit <= 8 && Detail::InspectReadinessQueues(discID, memoryBytes, regs, memory, remoteLagLimit, out, true);
}

inline bool HasTransientSequenceSkew(const ReadinessCut &cut, uint32_t maxSkew = 8) {
	if (maxSkew == 0 || maxSkew > 8 || cut.slots[0].sequence == cut.slots[1].sequence) return false;
	const uint32_t forward = cut.slots[0].sequence - cut.slots[1].sequence;
	const uint32_t reverse = cut.slots[1].sequence - cut.slots[0].sequence;
	return forward <= maxSkew || reverse <= maxSkew;
}

// A restored native receive queue can trail the host confirmations already used
// by GGPO. An owned replay may include up to three earlier checkpoint frames;
// that prefix never increases live prediction or marks native input present.
struct ReplayReadinessWindow {
	uint32_t first = 0;
	uint32_t head = 0;
	uint32_t localSlot = 0;
	uint32_t checkpointInterval = 1;
};
template <typename Reader>
bool InspectReplayReadiness(std::string_view discID, uint32_t memoryBytes, const ReadinessRegisters &regs,
	const Reader &memory, const ReplayReadinessWindow &window, ReadinessCut *out) {
	ReadinessCut cut;
	const uint32_t depth = window.head - window.first;
	if (!out || (window.checkpointInterval != 1 && window.checkpointInterval != 2 && window.checkpointInterval != 4) || !depth ||
		depth > 8 + window.checkpointInterval - 1 || window.localSlot < 1 || window.localSlot > 2 ||
		!Detail::InspectReadinessQueues(discID, memoryBytes, regs, memory, 8 + depth, &cut) || cut.localSlot != window.localSlot) return false;
	const uint32_t elapsed = cut.slots[0].sequence - window.first;
	const uint32_t lag = cut.slots[2 - window.localSlot].sequence - cut.slots[2 - window.localSlot].producer;
	if (elapsed > depth || (lag <= 8 + depth && lag > 8 + elapsed)) return false;
	*out = cut;
	return true;
}

// A live update must leave the real native queue inside the same eight-update
// bound at the next cut. Host-confirmed packets can precede native insertion.
inline bool HasNativeRemoteBudget(const ReadinessCut &cut) {
	if (cut.localSlot < 1 || cut.localSlot > 2) return false;
	const auto &remote = cut.slots[2 - cut.localSlot];
	return remote.producer - remote.sequence <= 300 || remote.sequence - remote.producer < 8;
}

struct NativeRecoverySendPlan { uint32_t cursor = 0; uint32_t pending = 0; };
enum class NativeSendQueueState { Unknown, Empty, Pending };
struct NativeStartupAbortState {
	bool automatic = false, continuous = false, routePhase = false;
	bool transportFailed = false, peerRetired = false;
	bool timeline = false, ggpo = false, delayConfigured = false;
	bool framePending = false, sceneTicket = false, warmupScene = false;
	bool shadow = false, reference = false, replaying = false;
	bool nativeOffline = false;
};
// Native startup has not applied 1F inputs or restored a checkpoint. A confirmed
// lost peer or verified native offline cut may take the game's disconnect path
// after removing its startup hold.
// This never permits ordinary native gameplay after committing delayed inputs.
inline bool CanAbortNativeStartup(const NativeStartupAbortState &state) {
	return state.automatic && state.continuous && state.routePhase &&
		((state.transportFailed && state.peerRetired) || state.nativeOffline) &&
		!state.timeline && !state.ggpo && !state.delayConfigured && !state.framePending && !state.sceneTicket &&
		!state.warmupScene && !state.shadow && !state.reference && !state.replaying;
}
// ULUS10466 queues a message before marking its input records sent. The manager's
// send cursor therefore does not prove that the native network worker is idle.
// This read-only inspection authorizes host sleeping only for known empty queues;
// unknown layouts keep running native instructions. It never advances a cursor.
inline constexpr std::array<std::pair<uint32_t, uint32_t>, 7> NATIVE_SEND_QUEUE_SIGNATURE{{
	{0x089BBF70, 0x0A26F7D1}, {0x089BBF74, 0x8C840008},
	{0x089BCCFC, 0x8C840008}, {0x089BCD14, 0x24820014},
	{0x089C067C, 0x8C439D7C}, {0x089C0680, 0x8C700008}, {0x089C0734, 0x2665001C},
}};
template <typename Reader>
NativeSendQueueState InspectNativeSendQueues(std::string_view discID, uint32_t memoryBytes, const Reader &memory) {
	if (discID != "ULUS10466" || memoryBytes != 32 * 1024 * 1024) return NativeSendQueueState::Unknown;
	auto readable = [&](uint32_t address, uint32_t bytes) {
		return !(address & 3) && address >= 0x08800000 && address < 0x0A000000 &&
			bytes <= 0x0A000000 - address && memory.CanRead(address, bytes);
	};
	for (const auto &instruction : NATIVE_SEND_QUEUE_SIGNATURE)
		if (!readable(instruction.first, 4) || memory.Instruction(instruction.first) != instruction.second)
			return NativeSendQueueState::Unknown;
	uint32_t object = 0x08C19D7C;
	for (uint32_t offset : {0U, 8U, 8U}) {
		if (!readable(object, offset + 4)) return NativeSendQueueState::Unknown;
		object = memory.Word(object + offset);
	}
	struct Iterator { uint32_t cursor, first, last, node; };
	auto iterator = [&](uint32_t address, Iterator *out) {
		if (!readable(address, 16)) return false;
		*out = {memory.Word(address), memory.Word(address + 4), memory.Word(address + 8), memory.Word(address + 12)};
		return readable(out->first, 512) && out->last == out->first + 512 &&
			out->cursor >= out->first && out->cursor < out->last && !(out->cursor & 3) &&
			readable(out->node, 4) && memory.Word(out->node) == out->first;
	};
	if (!readable(object, 0x34)) return NativeSendQueueState::Unknown;
	Iterator current{}, end{};
	if (!iterator(object + 0x14, &current) || !iterator(object + 0x24, &end)) return NativeSendQueueState::Unknown;
	for (unsigned peer = 0; peer <= 64; ++peer) {
		if (current.cursor == end.cursor && current.node == end.node) return NativeSendQueueState::Empty;
		if (peer == 64) return NativeSendQueueState::Unknown;
		const uint32_t queue = memory.Word(current.cursor);
		Iterator send{}, sendEnd{};
		if (!readable(queue, 0x48) || !iterator(queue + 0x28, &send) || !iterator(queue + 0x38, &sendEnd))
			return NativeSendQueueState::Unknown;
		if (send.cursor != sendEnd.cursor || send.node != sendEnd.node) return NativeSendQueueState::Pending;
		current.cursor += 4;
		if (current.cursor == current.last) {
			if (!readable(current.node, 8)) return NativeSendQueueState::Unknown;
			current.node += 4;
			current.first = memory.Word(current.node);
			if (!readable(current.first, 512)) return NativeSendQueueState::Unknown;
			current.last = current.first + 512;
			current.cursor = current.first;
		}
	}
	return NativeSendQueueState::Unknown;
}
// Pace empty input polls while the simulation is already waiting. Native guest
// instructions still drive all clocks and retransmissions. A relay-only wait
// may target one quarter of elapsed host time to bound the idle work that a
// later correction must execute again; real readable data wakes immediately.
class NativePollPacer {
public:
	bool Hold(uint32_t sequence, uint64_t nowUs, uint64_t guestUs, bool readable, bool relayWait = false) {
		if (!armed_ || sequence != sequence_ || nowUs < lastUs_ || guestUs < lastGuestUs_ || relayWait != relayWait_) {
			armed_ = true; sequence_ = sequence; relayWait_ = relayWait;
			hostOriginUs_ = nowUs; guestOriginUs_ = guestUs;
			lastUs_ = nowUs; lastGuestUs_ = guestUs;
			nextUs_ = nowUs > UINT64_MAX - 10000 ? UINT64_MAX : nowUs + 10000;
			return false;
		}
		lastUs_ = nowUs; lastGuestUs_ = guestUs;
		const uint64_t hostElapsed = nowUs - hostOriginUs_;
		const uint64_t guestElapsed = guestUs - guestOriginUs_;
		const uint64_t guestTarget = relayWait_ ? hostElapsed / 4 : hostElapsed;
		// A host yield presents a frame (~16ms) and a released poll can run a
		// whole vblank of guest time. The periodic poll must therefore not push
		// a relay wait past its target, or the clock runs at host speed.
		if (readable || (nowUs >= nextUs_ && (!relayWait_ || guestElapsed <= guestTarget))) {
			nextUs_ = nowUs > UINT64_MAX - 10000 ? UINT64_MAX : nowUs + 10000;
			return false;
		}
		if (guestTarget > guestElapsed && guestTarget - guestElapsed > 1000) {
			++guestCatchups_;
			return false;
		}
		return true;
	}
	// A verified replay used host time while returning to the retained guest
	// head. Rebase the next live poll instead of replaying that host pause as
	// additional native timer/controller work at the same input sequence.
	void RebaseAfterReplay() { armed_ = false; }
	uint64_t GuestCatchups() const { return guestCatchups_; }
	uint32_t GuestClockDivisor() const { return relayWait_ ? 4 : 1; }
private:
	bool armed_ = false, relayWait_ = false;
	uint32_t sequence_ = 0;
	uint64_t lastUs_ = 0, lastGuestUs_ = 0, nextUs_ = 0;
	uint64_t hostOriginUs_ = 0, guestOriginUs_ = 0, guestCatchups_ = 0;
};
// Give already-readable native input a bounded opportunity to reach GGPO before
// sealing a correction head. This never waits for a packet that has not arrived.
class CorrectionIngressBudget {
public:
	bool Hold(uint32_t sequence, uint64_t nowUs, bool readable) {
		if (!readable) { Reset(); return false; }
		if (!armed_ || sequence != sequence_) {
			armed_ = true; sequence_ = sequence; firstUs_ = nowUs; polls_ = 0;
		}
		if (nowUs < firstUs_ || nowUs - firstUs_ >= 2000 || polls_ >= 16) return false;
		++polls_;
		return true;
	}
	void Reset() { armed_ = false; }
private:
	bool armed_ = false;
	uint32_t sequence_ = 0, polls_ = 0;
	uint64_t firstUs_ = 0;
};
// Before a new speculative checkpoint, allow a short native receiver handoff.
// No input is submitted during Hold. Expiry is sticky at this input sequence.
class PredictionIngressGrace {
public:
	bool Hold(uint32_t sequence, uint64_t nowUs, uint64_t guestUs, bool checkpointNeeded) {
		if (armed_ && sequence != sequence_) Reset();
		if (!checkpointNeeded) {
			if (armed_ && !closed_) { ++counts_[2]; Close(nowUs); }
			return false;
		}
		if (!armed_) {
			armed_ = true; sequence_ = sequence; firstUs_ = nowUs; firstGuestUs_ = guestUs; polls_ = 0;
			++counts_[0];
		}
		if (closed_) return false;
		if (nowUs < firstUs_ || nowUs - firstUs_ >= 1000 || guestUs < firstGuestUs_ || guestUs - firstGuestUs_ >= 1000 || polls_ >= 16) {
			++counts_[3]; Close(nowUs); return false;
		}
		++polls_; ++counts_[1]; return true;
	}
	void Reset() { armed_ = closed_ = false; }
	// Started, yielded polls, confirmed before capture, expired, elapsed us, max us.
	std::array<uint64_t, 6> Counts() const { return counts_; }
private:
	void Close(uint64_t nowUs) {
		const uint64_t elapsed = nowUs >= firstUs_ ? nowUs - firstUs_ : 0;
		counts_[4] += elapsed;
		if (elapsed > counts_[5]) counts_[5] = elapsed;
		closed_ = true;
	}
	bool armed_ = false, closed_ = false;
	uint32_t sequence_ = 0, polls_ = 0;
	uint64_t firstUs_ = 0, firstGuestUs_ = 0;
	std::array<uint64_t, 6> counts_{};
};
// Walk queued records in consecutive native batches. When prediction stalls,
// periodically retry the retained 32-record prefix instead of only the latest 8.
inline bool PlanNativeRecoverySend(const ReadinessCut &cut, uint32_t pending,
	uint32_t sent, uint32_t polls, NativeRecoverySendPlan *plan, uint32_t addedDelayFrames = 0, uint32_t predictionFrames = 8) {
	if (!plan || addedDelayFrames > 4 || predictionFrames == 0 || predictionFrames > 8 || cut.localSlot < 1 || cut.localSlot > 2 ||
		cut.slots[0].sequence != cut.slots[1].sequence) return false;
	const auto &local = cut.slots[cut.localSlot - 1];
	const auto &remote = cut.slots[2 - cut.localSlot];
	const uint32_t queued = local.producer - sent;
	if (!local.present || local.producer < 32 || queued > 32 || pending != queued) return false;
	if (queued == 0) {
		// The native gap includes negotiated local delay. A smaller prediction
		// window must not wait for the older seven/eight-update barrier before
		// retrying real records. Keep the verified legacy upper bound unchanged.
		const uint32_t barrier = predictionFrames + addedDelayFrames;
		const uint32_t minimumLag = barrier < 8 - addedDelayFrames ? barrier : 8 - addedDelayFrames;
		const uint32_t lag = remote.sequence - remote.producer;
		if (polls < 16 || lag < minimumLag || lag > 8) return false;
		sent = local.producer - 32;
	} else if (queued <= 8) {
		return false;
	}
	*plan = {sent, 8};
	return true;
}

// Host-only update admission identity. GGPO captures a frame before native
// readiness polling may wait for I/O, controls or the prediction budget. Replay
// must consume those retained effects before admitting that same update.
template <size_t Capacity>
class AdmissionHistory {
public:
	static_assert(Capacity > 8);
	enum class Result { Ready, Wait, Missing, Passed };
	struct Mark { uint32_t sequence = 0; uint64_t effects = 0, controls = 0; bool valid = false; uint64_t ticks = 0; };
	// Supplied only after the controller journal validates the scheduled request.
	struct TimedSample { uint64_t position = 0, ticks = 0; bool valid = false; };
	// Includes the occupied slot's sequence so a collision is distinguishable
	// from an empty slot. A returned mark does not authorize admission.
	Mark Recorded(uint32_t sequence) const { return entries_[sequence % Capacity]; }
	// Strict admission uses exact I/O marks; timed inspection also checks the saved CPU cut.
	void Record(uint32_t sequence, uint64_t effects, uint64_t controls, uint64_t ticks = 0) {
		entries_[sequence % Capacity] = {sequence, effects, controls, true, ticks};
	}
	Result Inspect(uint32_t sequence, uint64_t effects, uint64_t controls) const {
		const auto &entry = entries_[sequence % Capacity];
		if (!entry.valid || entry.sequence != sequence) return Result::Missing;
		if (effects > entry.effects || controls > entry.controls) return Result::Passed;
		return effects == entry.effects && controls == entry.controls ? Result::Ready : Result::Wait;
	}
	// Changed input can move a CPU cut across one due sample without changing
	// the scheduled event. Require that exact retained event between both cuts.
	Result InspectTimed(uint32_t sequence, uint64_t effects, uint64_t controls, uint64_t ticks, const TimedSample &sample) const {
		const auto strict = Inspect(sequence, effects, controls);
		if (strict != Result::Passed) return strict;
		const auto &entry = entries_[sequence % Capacity];
		return effects == entry.effects && entry.controls != UINT64_MAX && controls == entry.controls + 1 &&
			sample.valid && sample.position == controls && entry.ticks < sample.ticks && sample.ticks <= ticks ? Result::Ready : strict;
	}
private:
	std::array<Mark, Capacity> entries_{};
};

// Replacement checkpoints inherit corrected admission marks. Diagnostic sessions
// require an independent trace and machine-head comparison; normal play commits
// only after the structural head/transport checks resume live I/O successfully.
// The completion policy is fixed at Begin; a failed verification cannot fall back
// to normal completion. The original root keeps its admission identity.
template <size_t Capacity>
class AdmissionRebase {
public:
	using Mark = typename AdmissionHistory<Capacity>::Mark;
	bool Begin(uint32_t first, uint32_t head, uint32_t checkpointInterval = 1, bool independentVerification = true) {
		first_ = first; length_ = head - first; entries_ = {};
		verifyReference_ = independentVerification;
		valid_ = (checkpointInterval == 1 || checkpointInterval == 2 || checkpointInterval == 4) && length_ > 0 &&
			length_ <= 8 + checkpointInterval - 1 && length_ < Capacity;
		return valid_;
	}
	bool Captured(uint32_t sequence) {
		const auto offset = sequence - first_;
		if (!valid_ || offset > length_) return false;
		if (offset < length_) entries_[offset].captured = true;
		return true;
	}
	bool Observe(bool reference, const Mark &mark) {
		const auto offset = mark.sequence - first_;
		if (!valid_ || !mark.valid || offset >= length_ || (reference && !verifyReference_)) return false;
		auto &target = reference ? entries_[offset].reference : entries_[offset].replay;
		if (target.valid && !Same(target, mark)) return false;
		target = mark; return true;
	}
	bool Commit(AdmissionHistory<Capacity> *history, bool machineHeadVerified, uint32_t *changes) {
		if (!verifyReference_ || !machineHeadVerified || !changes || !Validate(history, true, false)) return false;
		return Apply(history, changes);
	}
	bool CanCommitCorrected(const AdmissionHistory<Capacity> *history, uint32_t completedHead) const {
		return !verifyReference_ && completedHead == first_ + length_ && Validate(history, false, true);
	}
	// Call only after FinishPdpRollbackTimelineAtInputCut succeeds. This path does
	// not claim an independent machine comparison, and cannot complete a session
	// which began with independent verification enabled.
	bool CommitCorrected(AdmissionHistory<Capacity> *history, uint32_t completedHead, uint32_t *changes) {
		if (!changes || !CanCommitCorrected(history, completedHead)) return false;
		return Apply(history, changes);
	}
private:
	bool Validate(const AdmissionHistory<Capacity> *history, bool reference, bool wholeTrace) const {
		if (!valid_ || !history) return false;
		// Sparse replacements own the following marks, including frames without
		// physical checkpoints. Normal completion also requires the root prefix.
		bool replacementSeen = false;
		for (uint32_t i = 0; i < length_; ++i) {
			const auto &entry = entries_[i];
			replacementSeen = replacementSeen || entry.captured;
			if (!replacementSeen && !wholeTrace) continue;
			const auto before = history->Recorded(first_ + i);
			if (!entry.replay.valid || entry.replay.sequence != first_ + i ||
				(reference && !Same(entry.replay, entry.reference)) || !before.valid || before.sequence != first_ + i ||
				before.effects != entry.replay.effects || entry.replay.controls < before.controls ||
				entry.replay.controls - before.controls > 1) return false;
		}
		return true;
	}
	bool Apply(AdmissionHistory<Capacity> *history, uint32_t *changes) {
		*changes = 0;
		bool replacementSeen = false;
		for (uint32_t i = 0; i < length_; ++i) {
			const auto &entry = entries_[i];
			replacementSeen = replacementSeen || entry.captured;
			if (!replacementSeen) continue;
			if (!Same(history->Recorded(first_ + i), entry.replay)) ++*changes;
			history->Record(entry.replay.sequence, entry.replay.effects, entry.replay.controls, entry.replay.ticks);
		}
		valid_ = false; return true;
	}
	static bool Same(const Mark &a, const Mark &b) {
		return a.valid && b.valid && a.sequence == b.sequence && a.effects == b.effects &&
			a.controls == b.controls && a.ticks == b.ticks;
	}
	struct Entry { Mark replay{}, reference{}; bool captured = false; };
	std::array<Entry, Capacity> entries_{};
	uint32_t first_ = 0, length_ = 0;
	bool valid_ = false, verifyReference_ = true;
};

// The public observer retains its strict native queue bounds. Only a bounded
// simulation adapter may inspect consumption ahead of the real remote producer.
template <typename Reader>
bool InspectReadiness(std::string_view discID, uint32_t memoryBytes, const ReadinessRegisters &regs,
	const Reader &memory, ReadinessCut *out) {
	return InspectReadinessWithRemoteLag(discID, memoryBytes, regs, memory, 0, out);
}

// Ordered zero-input decisions following the latest saved readiness cut. This
// trace authorizes only reproducing recorded holds, never admitting an update.
template <size_t Capacity>
class TerminalPollTrace {
public:
	void Reset(uint64_t capture, uint32_t sequence) {
		capture_ = capture; sequence_ = sequence; count_ = cursor_ = 0;
		valid_ = capture != 0; replay_ = false;
	}
	bool Record(uint32_t sequence, uint64_t effects, uint64_t controls) {
		if (!valid_ || replay_) return false;
		if (sequence != sequence_ || count_ == Capacity || (count_ &&
			(effects < records_[count_ - 1].effects || controls < records_[count_ - 1].controls))) {
			valid_ = false; return false;
		}
		records_[count_++] = {effects, controls}; return true;
	}
	bool BeginReplay(uint64_t capture, uint32_t sequence) {
		if (!valid_ || replay_ || !count_ || capture != capture_ || sequence != sequence_) return false;
		replay_ = true; cursor_ = 0; return true;
	}
	bool ReplayPoll(uint32_t sequence, uint64_t effects, uint64_t controls) {
		if (!valid_ || !replay_ || cursor_ == count_ || sequence != sequence_ ||
			records_[cursor_].effects != effects || records_[cursor_].controls != controls) { valid_ = false; return false; }
		++cursor_; return true;
	}
	bool Complete() const { return valid_ && replay_ && cursor_ == count_; }
	size_t Count() const { return count_; }
	size_t Cursor() const { return cursor_; }
	uint64_t ExpectedEffects() const { return cursor_ < count_ ? records_[cursor_].effects : UINT64_MAX; }
	uint64_t ExpectedControls() const { return cursor_ < count_ ? records_[cursor_].controls : UINT64_MAX; }
private:
	struct Position { uint64_t effects = 0, controls = 0; };
	std::array<Position, Capacity> records_{};
	uint64_t capture_ = 0;
	uint32_t sequence_ = 0;
	size_t count_ = 0, cursor_ = 0;
	bool valid_ = false, replay_ = false;
};

// Host-only preparation. Publish the next history only after input application
// succeeds; preparing a pair never changes guest memory, readiness or ACK state.
template <size_t Capacity>
struct PreparedInputs {
	uint64_t frame = 0;
	uint32_t localSlot = 0;
	bool nativeReady = false;
	bool remotePredicted = false;
	std::array<std::array<uint8_t, 76>, 2> records{};
	RemoteInputs<Capacity> nextHistory;
};

template <size_t Capacity, typename Reader>
bool PrepareInputs(std::string_view discID, uint32_t memoryBytes, const ReadinessRegisters &regs,
	const Reader &memory, const RemoteInputs<Capacity> &history, PreparedInputs<Capacity> *out) {
	ReadinessCut cut;
	if (!out || !InspectReadiness(discID, memoryBytes, regs, memory, &cut) ||
		uint32_t(history.NextFrame()) != cut.slots[0].sequence || !cut.slots[cut.localSlot - 1].present) {
		return false;
	}
	PreparedInputs<Capacity> plan;
	plan.frame = history.NextFrame();
	plan.localSlot = cut.localSlot;
	plan.nativeReady = cut.nativeReady;
	plan.nextHistory = history;
	Input remote;
	if (!plan.nextHistory.TakeNext(&remote, &plan.remotePredicted)) {
		return false;
	}
	const uint32_t localIndex = cut.localSlot - 1;
	const uint32_t remoteIndex = 1 - localIndex;
	if (!remote.ToNormalized(plan.records[remoteIndex].data(), 76)) {
		return false;
	}
	if (cut.slots[remoteIndex].present) {
		// A native record must agree with a confirmation already routed into the
		// host history. A coincidentally matching prediction is insufficient.
		if (plan.remotePredicted) {
			return false;
		}
		for (uint32_t i = 0; i < 76; ++i) {
			if (memory.Byte(cut.slots[remoteIndex].record + i) != plan.records[remoteIndex][i]) {
				return false;
			}
		}
	}
	for (uint32_t i = 0; i < 76; ++i) {
		plan.records[localIndex][i] = memory.Byte(cut.slots[localIndex].record + i);
	}
	*out = std::move(plan);
	return true;
}

inline constexpr uint32_t SHADOW_COPY_PC = 0x088AA0AC;
inline constexpr std::array<uint32_t, 8> SHADOW_COPY_PC_SIGNATURE{
	0x27BDFFF0, 0xAFB00000, 0x00808021, 0x00A02021, 0xAFB20008, 0x00E09021, 0xAFB10004, 0xAFBF000C,
};
inline constexpr uint32_t SHADOW_CONSUME_PC = 0x089B833C;
inline constexpr std::array<uint32_t, 8> SHADOW_CONSUME_PC_SIGNATURE{
	0x27BDFFF0, 0xAFB00000, 0x00001821, 0xAFBF0004, 0x8C820008, 0x1040000B, 0x00808021, 0x8C820010,
};
inline constexpr uint32_t SHADOW_FINISH_PC = 0x089B8380;
inline constexpr std::array<uint32_t, 5> SHADOW_FINISH_PC_SIGNATURE{
	0x8FBF0004, 0x8FB00000, 0x00601021, 0x03E00008, 0x27BD0010,
};

inline constexpr uint32_t SHADOW_BYTES = 112 + 2 * 300 * 76 + 2 * 300;
using InputPair = std::array<std::array<uint8_t, 76>, 2>;

// One simulation update uses a private, game-readable input manager. Native
// getters/copies/consumers still execute; transport continues using the original
// manager. Prediction never sets its presence flags or overwrites its payload.
struct ShadowInputTransaction {
	uint32_t manager = 0;
	uint32_t arena = 0;
	uint32_t sequence = 0;
	uint32_t localSlot = 0;
	uint8_t copied = 0;
	bool consuming = false;
	bool active = false;
	ReplayReadinessWindow replay{};
};

template <typename Reader>
bool ValidateShadowInstructions(const Reader &memory) {
	auto match = [&](uint32_t address, const auto &words) {
		if (!memory.CanRead(address, (uint32_t)words.size() * 4)) return false;
		for (size_t i = 0; i < words.size(); ++i) {
			if (memory.Instruction(address + (uint32_t)i * 4) != words[i]) return false;
		}
		return true;
	};
	return match(SHADOW_COPY_PC, SHADOW_COPY_PC_SIGNATURE) &&
		match(SHADOW_CONSUME_PC, SHADOW_CONSUME_PC_SIGNATURE) && match(SHADOW_FINISH_PC, SHADOW_FINISH_PC_SIGNATURE);
}

// Writer adds WriteBytes(address,data,size), returning false on failure. Scratch
// writes can fail before activation; a failed commit requires discarding the
// owned experiment because original consumption may have been partly changed.
// Explicitly negotiated application window of `frames` updates (1..3, agreed
// per round). The first `frames` updates are agreed neutral padding; later
// local inputs must equal the consumed native sample `frames` updates earlier,
// including all local analog bytes.
struct NativeDelayWindow {
	uint32_t first = 0;
	uint32_t frames = 1;
};

// Previous round's lag, measured on this device, to propose the next round's
// input delay. Corrections replay the input lateness left after delay, so the
// delay that round used is added back to estimate the raw lateness.
struct RoundLagSample {
	uint64_t frames = 0, corrections = 0, replayedFrames = 0, waitSleepMs = 0;
	int delayFrames = 1;
	double avgCorrectionMs = 0.0;  // This device's average correction (restore + replay).
};
// 1F normally; 2F when inputs typically arrive ~3.5+ frames late (or waits
// pile up), 3F at ~5+ frames. Lower exit thresholds keep a round from bouncing
// between delays. Too little data (a short or quiet round) proposes 1F.
inline int ProposeRelayDelayFrames(const RoundLagSample &last) {
	if (last.frames < 600 || last.delayFrames < 1 || last.delayFrames > 4) return 1;
	const double minutes = (double)last.frames / 3600.0;
	const double waitMsPerMinute = (double)last.waitSleepMs / minutes;
	const double lateness = last.corrections >= 20 ?
		(double)last.replayedFrames / (double)last.corrections + (last.delayFrames - 1) : 0.0;
	const double up3 = last.delayFrames >= 3 ? 4.5 : 5.0, up2 = last.delayFrames >= 2 ? 3.0 : 3.5;
	if (lateness >= up3 || waitMsPerMinute >= 4000.0) return 3;
	if (lateness >= up2 || waitMsPerMinute >= 1500.0) return 2;
	return 1;
}

// Rollback profiles (Tekken 8-inspired). Every profile uses the same automatic
// input-delay controller; the profile only shifts its responsiveness-versus-
// fluidity balance. The value is the saved setting and the UI option order.
enum class RollbackProfile : int { STANDARD = 0, RESPONSE = 1, FLUIDITY = 2 };
inline RollbackProfile ToRollbackProfile(int value) {
	return value == 1 ? RollbackProfile::RESPONSE : value == 2 ? RollbackProfile::FLUIDITY : RollbackProfile::STANDARD;
}
inline const char *RollbackProfileName(RollbackProfile profile) {
	return profile == RollbackProfile::RESPONSE ? "Response" : profile == RollbackProfile::FLUIDITY ? "Fluidity" : "Standard";
}
// The native input path already needs one update: 0F is not possible here.
constexpr int MIN_AUTO_DELAY_FRAMES = 1;
// 4F only with an opponent that announced support (older builds reject >3F).
constexpr int MAX_AUTO_DELAY_FRAMES = 4, LEGACY_MAX_DELAY_FRAMES = 3;
// 4F is on. The first live 4F round (v0.4, PC vs Samsung at ~135 ms) failed
// its round start because the PC's relay link dropped 22 times (both sides'
// logs), not because of 4F; the full 4F round start is covered by tests. That
// failure now hands the match to the game instead of stopping emulation.
constexpr int ENABLED_MAX_DELAY_FRAMES = 4;
// v1.0.6 capped automatic delay at 2F with Ultra Low-Latency on. v1.0.6.2:
// Ultra Low-Latency only changes frame timing; the delay follows the selected
// Rollback Profile, the same as with it off. v1.0.6/v1.0.6.1 players with it
// on still announce 2F, and AgreedMaxDelayFrames keeps the lower limit.
inline int LocalMaxDelayFrames(bool ultraLowLatency) {
	(void)ultraLowLatency;
	return ENABLED_MAX_DELAY_FRAMES;
}
// Both sides play the larger proposal, so a cap only holds if both honor it:
// the round's limit is the lower of this build's own limit and the limit the
// opponent announced (DelayCapabilityMessage). An opponent with no recent
// announcement is an older build: 3F at most. v1.0.5 builds announce 4 and do
// not read a lower announcement, so against them the cap is one-sided.
inline int AgreedMaxDelayFrames(int localMax, bool peerAnnounced, int peerMax) {
	int frames = std::min(localMax, peerAnnounced && peerMax >= MAX_AUTO_DELAY_FRAMES ? MAX_AUTO_DELAY_FRAMES : LEGACY_MAX_DELAY_FRAMES);
	if (peerAnnounced && peerMax >= MIN_AUTO_DELAY_FRAMES) frames = std::min(frames, peerMax);
	return std::max(MIN_AUTO_DELAY_FRAMES, frames);
}

// Round-trip time and jitter from the opponent's probe echoes (one a second,
// through the same relay path as the inputs), over the last 32 samples. RTT is
// the median and jitter the median absolute deviation from it: occasional
// spikes or a lost echo cannot swing the choice (an average-based meter pushed
// a 20 ms link to 4F with one 250 ms spike every 15 s in simulation).
class NetConditionMeter {
public:
	static constexpr uint32_t MinSamples = 5;
	static constexpr size_t Window = 32;
	void Reset() { *this = NetConditionMeter{}; }
	void AddRtt(double ms) {
		if (!(ms >= 0.0) || ms > 2000.0) return;
		window_[next_] = ms;
		next_ = (next_ + 1) % Window;
		if (count_ < Window) ++count_;
		++samples_;
		std::array<double, Window> sorted{};
		std::copy_n(window_.begin(), count_, sorted.begin());
		rtt_ = Median(sorted, count_);
		for (size_t i = 0; i < count_; ++i) sorted[i] = std::fabs(window_[i] - rtt_);
		jitter_ = Median(sorted, count_);
	}
	bool Valid() const { return samples_ >= MinSamples; }
	double RttMs() const { return rtt_; }
	double JitterMs() const { return jitter_; }
	uint32_t Samples() const { return samples_; }
private:
	static double Median(std::array<double, Window> &values, size_t count) {
		std::sort(values.begin(), values.begin() + count);
		return count % 2 ? values[count / 2] : (values[count / 2 - 1] + values[count / 2]) * 0.5;
	}
	std::array<double, Window> window_{};
	size_t next_ = 0, count_ = 0;
	double rtt_ = 0.0, jitter_ = 0.0;
	uint32_t samples_ = 0;
};

// Network part of the recommendation: one-way latency (half the RTT) plus the
// jitter allowance, in 60 FPS frames, floored, minus the frames rollback is
// left to absorb: Standard one frame, Response two, Fluidity none (the
// pre-v1.0.3 Standard). Like Tekken 6's native online port (fixed small delay,
// rollback for the rest), so ~100 ms plays at 2F instead of 3F. marginFrames
// biases toward the higher choice (hysteresis when lowering).
inline int RollbackAbsorbFrames(RollbackProfile profile) {
	return profile == RollbackProfile::RESPONSE ? 2 : profile == RollbackProfile::STANDARD ? 1 : 0;
}
// Highest delay a profile picks from latency alone (freezes may still go up to
// the negotiated maximum).
inline int ProfileDelayCap(RollbackProfile profile) {
	return profile == RollbackProfile::RESPONSE ? 2 : profile == RollbackProfile::STANDARD ? 3 : 4;
}
inline int NetworkDelayFrames(RollbackProfile profile, double rttMs, double jitterMs, double marginFrames = 0.0) {
	const double oneWayFrames = (std::max(0.0, rttMs) * 0.5 + std::max(0.0, jitterMs)) / (1000.0 / 60.0) + marginFrames;
	const int base = (int)std::floor(oneWayFrames + 1e-6);
	return base - RollbackAbsorbFrames(profile);
}

struct DelayControllerInputs {
	RollbackProfile profile = RollbackProfile::STANDARD;
	bool netValid = false;  // Enough recent RTT samples from this opponent.
	double rttMs = 0.0, jitterMs = 0.0;
	bool lagValid = false;  // A recent previous round with this opponent.
	RoundLagSample lag;
	int previousDelay = 0;  // That round's agreed delay (0 = none).
	int maxFrames = LEGACY_MAX_DELAY_FRAMES;
};

// Automatic input delay for the next round (always on with rollback). Inputs:
// smoothed RTT and jitter, plus the previous round's real rollback depth,
// correction rate and prediction-barrier waits. Lowering is limited to one frame
// per round and needs a margin, so the delay cannot oscillate.
inline int RecommendRelayDelayFrames(const DelayControllerInputs &in) {
	const int maxFrames = std::max(MIN_AUTO_DELAY_FRAMES, std::min(MAX_AUTO_DELAY_FRAMES, in.maxFrames));
	const int cap = std::min(maxFrames, ProfileDelayCap(in.profile));
	auto clampFrames = [&](int frames, int upper) { return std::max(MIN_AUTO_DELAY_FRAMES, std::min(upper, frames)); };
	// No measurement yet (a match's first round): the profile's starting point.
	int frames = in.profile == RollbackProfile::FLUIDITY ? 2 : 1;
	if (in.netValid) frames = NetworkDelayFrames(in.profile, in.rttMs, in.jitterMs);
	const bool roundData = in.lagValid && in.lag.frames >= 600;
	double minutes = 0.0, correctionsPerMinute = 0.0, waitMsPerMinute = 0.0;
	if (roundData) {
		// Measured lateness of the last round (1..3), less what this profile
		// leaves to rollback.
		const int evidence = ProposeRelayDelayFrames(in.lag);
		minutes = (double)in.lag.frames / 3600.0;
		correctionsPerMinute = (double)in.lag.corrections / minutes;
		waitMsPerMinute = (double)in.lag.waitSleepMs / minutes;
		if (in.profile == RollbackProfile::FLUIDITY)
			frames = std::max(frames, evidence + (correctionsPerMinute >= 30.0 ? 1 : 0));
		else
			frames = std::max(frames, evidence - RollbackAbsorbFrames(in.profile));
	}
	frames = clampFrames(frames, cap);
	if (roundData) {
		// Freezes are worse than delay: a round that kept waiting for the
		// opponent's inputs goes one frame up, past the profile cap if needed.
		if (waitMsPerMinute >= 1500.0)
			frames = std::max(frames, clampFrames(in.lag.delayFrames + 1, maxFrames));
		// A slow device (each correction ~3 frames or more) cannot hide many
		// rollbacks; one more frame of delay makes them rarer.
		if (in.lag.avgCorrectionMs >= 45.0 && correctionsPerMinute >= 20.0)
			frames = clampFrames(frames + 1, maxFrames);
	}
	if (in.previousDelay >= MIN_AUTO_DELAY_FRAMES && frames < in.previousDelay) {
		const int cautious = in.netValid ? clampFrames(NetworkDelayFrames(in.profile, in.rttMs, in.jitterMs, 0.35), cap) : frames;
		frames = clampFrames(std::max({frames, cautious, in.previousDelay - 1}), maxFrames);
	}
	return frames;
}

// Announces the largest input delay this build can run (and its profile, for
// reports). 28 bytes, distinct from the other host controls; older builds
// ignore unknown control sizes, so it is safe to send to them.
struct DelayCapabilityMessage {
	static constexpr size_t BYTES = 28;
	using Packet = std::array<uint8_t, BYTES>;
	uint8_t maxDelayFrames = MAX_AUTO_DELAY_FRAMES;
	uint8_t profile = 0;
	bool Encode(Packet *out) const {
		if (!out || maxDelayFrames < 1 || maxDelayFrames > 8 || profile > 2) return false;
		Packet packet{};
		packet[0] = 'T'; packet[1] = '6'; packet[2] = 'D'; packet[3] = 'C'; packet[4] = 1;
		packet[5] = maxDelayFrames; packet[6] = profile;
		*out = packet; return true;
	}
	static bool Decode(const uint8_t *bytes, size_t size, DelayCapabilityMessage *out) {
		if (!bytes || !out || size != BYTES || bytes[0] != 'T' || bytes[1] != '6' || bytes[2] != 'D' || bytes[3] != 'C' ||
			bytes[4] != 1 || bytes[5] < 1 || bytes[5] > 8 || bytes[6] > 2) return false;
		for (size_t i = 7; i < BYTES; ++i) if (bytes[i]) return false;
		DelayCapabilityMessage message;
		message.maxDelayFrames = bytes[5];
		message.profile = bytes[6];
		*out = message; return true;
	}
};

// Canonical P1/P2 wire records before and at the held startup cut. Native
// analog bytes are local-only; hash only the fields actually sent to the peer.
// This observes real samples without changing either native ring.
using DelayStartupInputs = std::array<InputPair, 2>;
template <typename Reader>
bool InspectDelayStartupInputs(const ReadinessCut &cut, const Reader &memory, DelayStartupInputs *out) {
	if (!out || !cut.slots[0].present || !cut.slots[1].present || cut.slots[0].sequence != cut.slots[1].sequence ||
		!memory.CanRead(cut.manager, 112)) return false;
	DelayStartupInputs inputs{};
	for (uint32_t slot = 0; slot < 2; ++slot) {
		const uint32_t previous = cut.slots[0].sequence - 1, distance = cut.slots[slot].producer - previous;
		const uint32_t flags = memory.Word(cut.manager + 60 + 16 * slot);
		if (!distance || distance > 300 || !memory.CanRead(flags, 300)) return false;
		const uint8_t beforeFlags = memory.Byte(flags + previous % 300);
		if ((beforeFlags & 7) != 7 || (beforeFlags & ~0x0F)) return false;
		const uint32_t base = memory.Word(cut.manager + 28 + 16 * slot);
		if (!memory.CanRead(base, 300 * 76)) return false;
		const std::array<uint32_t, 2> addresses{base + previous % 300 * 76, cut.slots[slot].record};
		for (size_t sample = 0; sample < addresses.size(); ++sample) {
			if (!memory.CanRead(addresses[sample], 76)) return false;
			auto &normalized = inputs[sample][slot];
			for (uint32_t i = 0; i < 24; ++i) normalized[i] = memory.Byte(addresses[sample] + i);
			for (uint32_t i = 72; i < 76; ++i) normalized[i] = memory.Byte(addresses[sample] + i);
			Input decoded;
			if (!Input::FromNormalized(normalized.data(), normalized.size(), &decoded)) return false;
		}
	}
	*out = inputs; return true;
}

template <typename Writer>
bool StageShadowInputs(std::string_view discID, uint32_t memoryBytes, const ReadinessRegisters &regs,
	Writer &memory, uint32_t arena, const InputPair &records, ShadowInputTransaction *out, const ReplayReadinessWindow *replay = nullptr,
	const NativeDelayWindow *delay = nullptr) {
	ReadinessCut cut;
	Input remote;
	if (!out || out->active || !(replay ? InspectReplayReadiness(discID, memoryBytes, regs, memory, *replay, &cut) :
		InspectReadinessWithRemoteLag(discID, memoryBytes, regs, memory, 8, &cut)) ||
		(!replay && !HasNativeRemoteBudget(cut)) ||
		(replay && cut.slots[0].sequence == replay->head) ||
		!cut.slots[cut.localSlot - 1].present || !ValidateShadowInstructions(memory) ||
		!Input::FromNormalized(records[2 - cut.localSlot].data(), 76, &remote) || (arena & 15) ||
		arena < 0x08800000 || arena > 0x0A000000 - SHADOW_BYTES || !memory.CanRead(arena, SHADOW_BYTES)) return false;
	auto overlaps = [&](uint32_t address, uint32_t size) { return arena < address + size && address < arena + SHADOW_BYTES; };
	if (overlaps(cut.manager, 112) || overlaps(INPUT_MANAGER_POINTER, 4) ||
		overlaps(READINESS_PC - 16, 32) || overlaps(READINESS_GETTER, 24) ||
		overlaps(SHADOW_COPY_PC, 32) || overlaps(SHADOW_CONSUME_PC, 32) || overlaps(SHADOW_FINISH_PC, 20)) return false;
	for (uint32_t i = 0; i < 2; ++i) {
		if (overlaps(memory.Word(cut.manager + 28 + 16 * i), 300 * 76) ||
			overlaps(memory.Word(cut.manager + 60 + 16 * i), 300)) return false;
	}
	const uint32_t sequence = cut.slots[0].sequence;
	uint32_t localSource = cut.slots[cut.localSlot - 1].record;
	if (delay && (delay->frames < 1 || delay->frames > 4)) return false;
	const bool padding = delay && sequence - delay->first < delay->frames;
	if (delay && !padding) {
		if (sequence - delay->first > 0x7FFFFF7FU) return false;
		const uint32_t local = cut.localSlot - 1, sample = sequence - delay->frames;
		const uint32_t distance = cut.slots[local].producer - sample;
		const uint32_t flags = memory.Word(cut.manager + 60 + 16 * local);
		const uint8_t sampleFlags = memory.Byte(flags + sample % 300);
		if (!distance || distance > 300 || (sampleFlags & 7) != 7 || (sampleFlags & ~0x0F)) return false;
		localSource = memory.Word(cut.manager + 28 + 16 * local) + sample % 300 * 76;
	}
	for (uint32_t i = 0; i < 76; ++i) {
		if (records[cut.localSlot - 1][i] != (padding ? 0 : memory.Byte(localSource + i))) return false;
	}
	std::array<uint8_t, 112> manager{};
	for (uint32_t i = 0; i < 112; ++i) manager[i] = memory.Byte(cut.manager + i);
	WriteWord(manager.data() + 12, 1);
	std::array<uint8_t, 600> flags{};
	for (uint32_t i = 0; i < 2; ++i) {
		const uint32_t first = arena + 112 + i * 300 * 76;
		WriteWord(manager.data() + 28 + 16 * i, first);
		WriteWord(manager.data() + 32 + 16 * i, first + 300 * 76);
		WriteWord(manager.data() + 60 + 16 * i, arena + 112 + 2 * 300 * 76 + i * 300);
		WriteWord(manager.data() + 88 + 4 * i, sequence + 1);
		flags[i * 300 + sequence % 300] = 1;
		if (!memory.WriteBytes(first + sequence % 300 * 76, records[i].data(), 76)) return false;
	}
	if (!memory.WriteBytes(arena + 112 + 2 * 300 * 76, flags.data(), (uint32_t)flags.size()) ||
		!memory.WriteBytes(arena, manager.data(), (uint32_t)manager.size())) return false;
	*out = {cut.manager, arena, sequence, cut.localSlot, 0, false, true, replay ? *replay : ReplayReadinessWindow{}};
	return true;
}

template <typename Reader>
bool RouteShadowCopy(ShadowInputTransaction *transaction, uint32_t manager, uint32_t slot,
	const Reader &memory, uint32_t *selectedManager) {
	if (!transaction || !transaction->active || transaction->consuming || !selectedManager ||
		manager != transaction->manager || !memory.CanRead(manager, 112) || !memory.CanRead(transaction->arena, SHADOW_BYTES) ||
		slot < 1 || slot > 2 || (transaction->copied & (1 << (slot - 1))) ||
		!ValidateShadowInstructions(memory) || memory.Word(INPUT_MANAGER_POINTER) != manager ||
		memory.Word(manager + 96) != transaction->sequence || memory.Word(manager + 100) != transaction->sequence) return false;
	transaction->copied |= uint8_t(1 << (slot - 1));
	*selectedManager = transaction->arena;
	return true;
}

template <typename Reader>
bool RouteShadowConsume(ShadowInputTransaction *transaction, uint32_t manager,
	const Reader &memory, uint32_t *selectedManager) {
	if (!transaction || !transaction->active || transaction->consuming || transaction->copied != 3 || !selectedManager ||
		manager != transaction->manager || !memory.CanRead(manager, 112) || !memory.CanRead(transaction->arena, SHADOW_BYTES) ||
		!ValidateShadowInstructions(memory) ||
		memory.Word(INPUT_MANAGER_POINTER) != manager) return false;
	transaction->consuming = true;
	*selectedManager = transaction->arena;
	return true;
}

template <typename Writer>
bool FinishShadowInputs(ShadowInputTransaction *transaction, uint32_t manager, Writer &memory) {
	if (!transaction || !transaction->active || !transaction->consuming || transaction->copied != 3 ||
		manager != transaction->arena || !memory.CanRead(manager, SHADOW_BYTES) || !memory.CanRead(transaction->manager, 112) ||
		!ValidateShadowInstructions(memory) ||
		memory.Word(INPUT_MANAGER_POINTER) != transaction->manager ||
		memory.Word(transaction->manager + 8) != 1 || memory.Word(transaction->manager + 16) != 1 ||
		memory.Word(transaction->manager + 20) != transaction->localSlot) return false;
	ReadinessCut cut;
	const ReadinessRegisters regs{READINESS_PC, transaction->manager, memory.Word(transaction->manager + 12)};
	if (!(transaction->replay.localSlot ? InspectReplayReadiness("ULUS10466", 32 * 1024 * 1024, regs, memory, transaction->replay, &cut) :
		InspectReadinessWithRemoteLag("ULUS10466", 32 * 1024 * 1024, regs, memory, 8, &cut))) return false;
	std::array<uint32_t, 2> nativeFlags{};
	std::array<uint8_t, 2> flags{};
	const uint32_t sequence = transaction->sequence;
	for (uint32_t i = 0; i < 2; ++i) {
		const uint32_t nativeBase = memory.Word(transaction->manager + 60 + 16 * i);
		const uint32_t shadowBase = manager + 112 + 2 * 300 * 76 + i * 300;
		if (nativeBase < 0x08800000 || nativeBase > 0x0A000000 - 300 || !memory.CanRead(nativeBase, 300) ||
			memory.Word(manager + 60 + 16 * i) != shadowBase) return false;
		nativeFlags[i] = nativeBase + sequence % 300;
		const uint32_t shadowFlags = shadowBase + sequence % 300;
		flags[i] = memory.Byte(nativeFlags[i]);
		if (cut.slots[i].sequence != sequence || memory.Word(manager + 96 + 4 * i) != sequence + 1 ||
			memory.Byte(shadowFlags) != 7 || (i + 1 == transaction->localSlot && !cut.slots[i].present)) return false;
	}
	// Real records gain the native read/consume flags. Missing records and stale
	// ring generations retain their bytes/flags for native sequential insertion.
	std::array<uint8_t, 8> consumed{};
	for (uint32_t i = 0; i < 2; ++i) {
		if (cut.slots[i].present) {
			flags[i] |= 6;
			if (!memory.WriteBytes(nativeFlags[i], &flags[i], 1)) return false;
		}
		WriteWord(consumed.data() + 4 * i, sequence + 1);
	}
	if (!memory.WriteBytes(transaction->manager + 96, consumed.data(), 8)) return false;
	transaction->active = false;
	return true;
}

// Per-second summary of the performance events, for network spike tests
// (v1.0.5): which seconds lost frames, and whether to rollback cost, opponent
// waits or capture time. Fixed storage, like PerformanceEventLog.
class SpikeTimeline {
public:
	struct Second {
		uint32_t second = 0;          // host seconds (time_now_d)
		uint16_t liveFrames = 0;      // new (non-replay) frames prepared
		uint16_t corrections = 0, maxDepth = 0, waits = 0;
		uint32_t correctionUs = 0, maxCorrectionUs = 0;
		uint32_t waitUs = 0, maxWaitUs = 0, captureUs = 0;
		uint16_t fps100 = 0, vps100 = 0;  // last PPSSPP fps/vps sample in the second
		uint16_t rttMs = 0, jitterMs = 0, simDelayMs = 0;
		uint16_t maxPace1000 = 0;     // largest frame-time factor x1000 (1000 = full speed)
	};
	static constexpr size_t Capacity = 180;

	Second &At(uint64_t hostUs) {
		const uint32_t second = (uint32_t)(hostUs / 1000000ULL);
		if (count_ == 0 || second > Back().second) {
			// One slot per second, so empty seconds (a long stall) show as gaps.
			const uint32_t from = count_ == 0 ? second : std::max(Back().second + 1, second >= Capacity ? second - (uint32_t)Capacity + 1 : 0);
			for (uint32_t s = from; s <= second; ++s) {
				Second &slot = seconds_[count_ % Capacity];
				slot = Second{};
				slot.second = s;
				++count_;
			}
		}
		// An older second (never expected) counts into the newest.
		return seconds_[(count_ - 1) % Capacity];
	}
	static void Add(uint32_t &total, uint32_t us) { total = total > 0xFFFFFFFFU - us ? 0xFFFFFFFFU : total + us; }
	static uint16_t Clamp16(double v) { return v <= 0 ? 0 : v >= 65535.0 ? 65535 : (uint16_t)(v + 0.5); }

	uint64_t Count() const { return count_; }
	size_t Size() const { return count_ < Capacity ? (size_t)count_ : Capacity; }
	const Second &Index(size_t index) const {
		const uint64_t first = count_ < Capacity ? 0 : count_ - Capacity;
		return seconds_[(first + index) % Capacity];
	}

private:
	const Second &Back() const { return seconds_[(count_ - 1) % Capacity]; }
	std::array<Second, Capacity> seconds_{};
	uint64_t count_ = 0;
};

// Host-only timestamped performance events. Record() only writes into fixed
// storage, so it is safe on the emulation thread during correction and replay.
// Formatting happens when a report is built, which callers keep out of replay.
class PerformanceEventLog {
public:
	enum Kind : uint32_t {
		CORRECTION_START = 1,  // frame=head, a=root capture
		RESTORE = 2,           // duration=restore incl. recovery head, a=1 if replay restart
		CAPTURE = 3,           // duration=checkpoint capture, a=1 if replaying
		CORRECTION_END = 4,    // frame=head, a=replayed frames, b=prediction waits+sleeps since start, guestUs=replayed PSP time
		PREDICTION_WAIT = 5,   // frame=sequence, a=waits in episode, b=sleeps in episode, duration=episode, guestUs=PSP time
		REPORT_BUILD = 6,      // duration=JSON build on the emulation thread, a=1 if deferred from replay
		FPS = 7,               // a=actual fps*100, b=vps*100
	};
	struct Event {
		uint64_t hostUs = 0;
		uint32_t kind = 0, frame = 0, a = 0, b = 0;
		uint32_t durationUs = 0, guestUs = 0;
	};
	static constexpr size_t Capacity = 256;

	void Record(uint32_t kind, uint64_t hostUs, uint32_t frame, uint32_t a, uint32_t b, double durationUs, uint64_t guestUs = 0) {
		Event &e = events_[count_ % Capacity];
		e.hostUs = hostUs; e.kind = kind; e.frame = frame; e.a = a; e.b = b;
		e.durationUs = durationUs <= 0 ? 0 : durationUs >= 4294967295.0 ? 0xFFFFFFFFU : (uint32_t)durationUs;
		e.guestUs = guestUs > 0xFFFFFFFFULL ? 0xFFFFFFFFU : (uint32_t)guestUs;
		++count_;
		SpikeTimeline::Second &s = timeline_.At(hostUs);
		switch (kind) {
		case CAPTURE:
			SpikeTimeline::Add(s.captureUs, e.durationUs);
			break;
		case CORRECTION_END:
			++s.corrections;
			s.maxDepth = std::max<uint16_t>(s.maxDepth, (uint16_t)std::min<uint32_t>(a, 65535));
			SpikeTimeline::Add(s.correctionUs, e.durationUs);
			s.maxCorrectionUs = std::max(s.maxCorrectionUs, e.durationUs);
			break;
		case PREDICTION_WAIT:
			++s.waits;
			SpikeTimeline::Add(s.waitUs, e.durationUs);
			s.maxWaitUs = std::max(s.maxWaitUs, e.durationUs);
			break;
		case FPS:
			s.fps100 = SpikeTimeline::Clamp16(a);
			s.vps100 = SpikeTimeline::Clamp16(b);
			break;
		default:
			break;
		}
	}
	// Once a second or so: frame rate and network conditions for the timeline.
	void NoteSample(uint64_t hostUs, double fps, double vps, double rttMs, double jitterMs, int simDelayMs) {
		SpikeTimeline::Second &s = timeline_.At(hostUs);
		s.fps100 = SpikeTimeline::Clamp16(fps * 100.0);
		s.vps100 = SpikeTimeline::Clamp16(vps * 100.0);
		s.rttMs = SpikeTimeline::Clamp16(rttMs);
		s.jitterMs = SpikeTimeline::Clamp16(jitterMs);
		s.simDelayMs = SpikeTimeline::Clamp16(simDelayMs);
	}
	void NoteLiveFrame(uint64_t hostUs) {
		SpikeTimeline::Second &s = timeline_.At(hostUs);
		if (s.liveFrames < 65535) ++s.liveFrames;
	}
	void NotePace(uint64_t hostUs, double factor) {
		SpikeTimeline::Second &s = timeline_.At(hostUs);
		s.maxPace1000 = std::max(s.maxPace1000, SpikeTimeline::Clamp16(factor * 1000.0));
	}
	const SpikeTimeline &Timeline() const { return timeline_; }
	uint64_t Count() const { return count_; }
	size_t Size() const { return count_ < Capacity ? (size_t)count_ : Capacity; }
	// Oldest first.
	const Event &At(size_t index) const {
		const uint64_t first = count_ < Capacity ? 0 : count_ - Capacity;
		return events_[(first + index) % Capacity];
	}

private:
	std::array<Event, Capacity> events_{};
	uint64_t count_ = 0;
	SpikeTimeline timeline_;
};

// Relay receive watchdog for a prediction wait. While stalled, the peer keeps
// resending its recent inputs (about every 1.6 s of host time even at its
// slowest stalled pace), so a receive stream that delivers no byte for
// SilenceSeconds during a wait at one sequence is a silent relay route.
// Test 76: a relay stream stayed open for 77 s without data; the next
// reconnect restored delivery at once. Kicks are spaced and capped until data.
class RelaySilenceWatchdog {
public:
	static constexpr double SilenceSeconds = 3.0;
	static constexpr int MaxKicksWithoutData = 8;
	// Returns true when the caller should reconnect the receive stream now.
	bool Observe(uint32_t sequence, uint32_t bytesReceived, double now) {
		if (!valid_ || bytesReceived != bytes_) {
			valid_ = true;
			bytes_ = bytesReceived;
			dataAt_ = now;
			kicksWithoutData_ = 0;
		}
		if (!waiting_ || sequence != sequence_) {
			waiting_ = true;
			sequence_ = sequence;
			waitAt_ = now;
		}
		return now - waitAt_ >= SilenceSeconds && now - dataAt_ >= SilenceSeconds && now >= nextKickAt_ &&
			kicksWithoutData_ < MaxKicksWithoutData;
	}
	void Kicked(double now, bool reconnected) {
		nextKickAt_ = now + SilenceSeconds;
		++kicksWithoutData_;
		if (reconnected) ++kicks_;
		else ++failures_;
	}
	uint32_t Kicks() const { return kicks_; }
	uint32_t Failures() const { return failures_; }
private:
	bool valid_ = false, waiting_ = false;
	uint32_t bytes_ = 0, sequence_ = 0, kicks_ = 0, failures_ = 0;
	int kicksWithoutData_ = 0;
	double dataAt_ = 0.0, waitAt_ = 0.0, nextKickAt_ = 0.0;
};

// Test 91: the opponent quit (app closed) during a rollback wait. The relay
// stays up, so no transport error ever fires and the match froze at one frame.
// Declare the opponent gone only when the match is stuck at one sequence AND no
// byte at all (inputs, pace reports, pings) has arrived for GoneSeconds. A live
// opponent that is itself waiting still sends control traffic, so it never trips.
class OpponentGoneWatchdog {
public:
	static constexpr double GoneSeconds = 10.0;
	// bytesKnown: false when the transport cannot count received bytes.
	bool Observe(uint32_t sequence, bool bytesKnown, uint32_t bytesReceived, double now) {
		if (!waiting_ || sequence != sequence_) {
			waiting_ = true;
			sequence_ = sequence;
			waitAt_ = now;
		}
		if (!bytesKnown) {
			// No byte counter: the frozen sequence alone decides.
			bytesValid_ = false;
			dataAt_ = waitAt_;
		} else if (!bytesValid_ || bytesReceived != bytes_) {
			bytesValid_ = true;
			bytes_ = bytesReceived;
			dataAt_ = now;
		}
		observedAt_ = now;
		return now - waitAt_ >= GoneSeconds && now - dataAt_ >= GoneSeconds;
	}
	// How long the current wait has had neither a new input nor relay data.
	// 0 unless a wait was observed within the last second (a stale wait from
	// earlier in the round never counts).
	double SilentSeconds(double now) const {
		if (!waiting_ || now < observedAt_ || now - observedAt_ > 1.0) return 0.0;
		return std::max(0.0, std::min(now - waitAt_, now - dataAt_));
	}
private:
	bool waiting_ = false, bytesValid_ = false;
	uint32_t sequence_ = 0, bytes_ = 0;
	double waitAt_ = 0.0, dataAt_ = 0.0, observedAt_ = 0.0;
};

// Adaptive drawing for a device that cannot hold full speed during a live
// rollback match. Rollback keeps both players on the same frame, so a phone
// stuck near 40 FPS makes a 60 FPS opponent wait at its prediction barrier.
// Always on: a device that keeps full speed never triggers it. While this
// device is slow it skips only as much drawing as it needs, one level at a
// time: 1 frame in 4, 1 in 3, 1 in 2, then 2 in 3 for very weak phones.
// A skipped frame's draws are dropped at the backend
// flush, after all GE timing is computed, and it is not presented, so the game
// itself keeps full speed. Slowness is judged from per-frame host duration, not
// lateness: a network wait or one long correction is a single long frame.
class AdaptiveDrawThinning {
public:
	static constexpr int Window = 30, SlowFrames = 20, RelapseWindow = 10, MaxLevel = 4;
	// Per level: frames dropped and cycle length (level 0 draws everything).
	static constexpr int Dropped[MaxLevel + 1] = {0, 1, 1, 1, 2};
	static constexpr int Cycle[MaxLevel + 1] = {1, 4, 3, 2, 3};
	static constexpr double SlowFactor = 1.15, BehindFactor = 1.10;
	static constexpr double BaseHoldSeconds = 3.0, MaxHoldSeconds = 60.0, RelapseSeconds = 2.0, CalmSeconds = 10.0;
	// Call once per frame end. Returns true when the next frame's draws should be
	// dropped (and that frame not presented).
	// waited: this frame included a rollback wait for the opponent's input. Such
	// a frame measures the network, not this device (Test 86: waits on mobile
	// data pushed it to the top level), so it is left out of the measurement.
	bool OnFrameEnd(bool live, double now, double timestep, bool waited = false) {
		const double duration = lastEnd_ > 0.0 && now >= lastEnd_ ? now - lastEnd_ : 0.0;
		lastEnd_ = now;
		if (discardNext_) ++thinnedFrames_;  // The frame that just ended was dropped.
		if (!live || timestep <= 0.0) {
			if (level_) steppedAt_ = now;
			level_ = 0;
			ResetWindow();
			discardNext_ = false;
			return false;
		}
		if (waited) ++skippedWaitFrames_;
		else {
			++window_; sum_ += duration;
			if (duration > timestep * SlowFactor) ++slow_;
		}
		// Right after any step down, a device that is still too slow steps back
		// up within ten frames (~0.25 s), and waits twice as long to retry.
		const bool retrying = now - steppedAt_ < RelapseSeconds;
		const int size = retrying ? RelapseWindow : Window;
		if (!waited && window_ >= size) {
			const bool slow = level_ == 0 ? slow_ * 3 >= size * 2 : sum_ / window_ > timestep * BehindFactor;
			if (slow && level_ < MaxLevel) {
				if (retrying) holdSeconds_ = std::min(MaxHoldSeconds, holdSeconds_ * 2.0);
				else if (now - steppedAt_ > CalmSeconds) holdSeconds_ = BaseHoldSeconds;
				if (level_ == 0) ++activations_; else ++escalations_;
				++level_; holdUntil_ = now + holdSeconds_; cycle_ = 0;
			}
			ResetWindow();
		}
		if (level_ > 0 && now >= holdUntil_) {
			// Step down one level and measure again.
			--level_;
			steppedAt_ = now;
			if (level_ > 0) holdUntil_ = now + holdSeconds_;
			cycle_ = 0;
			ResetWindow();
		}
		if (level_ == 0) {
			discardNext_ = false;
			return false;
		}
		// Drop the first Dropped[level] frames of every Cycle[level]; draw the rest.
		cycle_ = (cycle_ + 1) % Cycle[level_];
		discardNext_ = cycle_ != 0 && cycle_ <= Dropped[level_];
		return discardNext_;
	}
	bool Active() const { return level_ > 0; }
	int Level() const { return level_; }
	uint64_t Activations() const { return activations_; }
	uint64_t Escalations() const { return escalations_; }
	uint64_t ThinnedFrames() const { return thinnedFrames_; }
	uint64_t SkippedWaitFrames() const { return skippedWaitFrames_; }
	double HoldSeconds() const { return holdSeconds_; }
private:
	void ResetWindow() { window_ = slow_ = 0; sum_ = 0.0; }
	bool discardNext_ = false;
	int level_ = 0, cycle_ = 0, window_ = 0, slow_ = 0;
	double sum_ = 0.0, lastEnd_ = 0.0, holdUntil_ = 0.0, steppedAt_ = -1e9, holdSeconds_ = BaseHoldSeconds;
	uint64_t activations_ = 0, escalations_ = 0, thinnedFrames_ = 0, skippedWaitFrames_ = 0;
};

// How fast this device can really run the game, for the opponent's time sync.
// Measured only on frames without a rollback wait (those measure the network),
// against the paced frame time. A device keeping its pace reports full speed,
// even while time sync paces it slower for a slower opponent.
class LocalPaceMeter {
public:
	// v1.0.5: judged over whole windows of frames. A rollback frame (~45 ms on
	// a phone) is followed by short catch-up frames that restore the schedule;
	// the old per-frame average (smoothing 0.05) reported ~55 fps right after
	// each one and the PC's time sync slowed for half a second (2026-11-12:
	// most PC FPS dips). A device that really falls behind still reports it.
	static constexpr double FullSpeed = 60.0, Margin = 1.05;
	static constexpr int WindowFrames = 60;
	void OnFrame(bool live, double now, double pacedTimestep, bool waited) {
		const double duration = lastEnd_ > 0.0 && now >= lastEnd_ ? now - lastEnd_ : 0.0;
		lastEnd_ = now;
		if (!live || pacedTimestep <= 0.0) { ratio_ = 1.0; pacedFps_ = FullSpeed; sumDuration_ = sumStep_ = 0.0; frames_ = 0; return; }
		if (waited || duration <= 0.0 || duration > 0.5) return;
		sumDuration_ += duration; sumStep_ += pacedTimestep;
		if (++frames_ < WindowFrames) return;
		ratio_ = sumDuration_ / sumStep_;
		pacedFps_ = frames_ / sumStep_;
		sumDuration_ = sumStep_ = 0.0; frames_ = 0;
	}
	double CapabilityFps() const {
		if (ratio_ <= Margin) return FullSpeed;
		return std::max(10.0, std::min(FullSpeed, pacedFps_ / ratio_));
	}
private:
	double lastEnd_ = 0.0, ratio_ = 1.0, pacedFps_ = FullSpeed, sumDuration_ = 0.0, sumStep_ = 0.0;
	int frames_ = 0;
};

// Each device reports its own speed to the opponent about twice a second
// (host control channel, never a Tekken packet). 24 bytes, distinct from the
// other host controls (40, 80, 96, 116, 144).
struct PaceReport {
	static constexpr size_t BYTES = 24;
	using Packet = std::array<uint8_t, BYTES>;
	uint32_t sequence = 0;
	uint16_t fpsX100 = 6000;
	bool Encode(Packet *out) const {
		if (!out || fpsX100 < 1000 || fpsX100 > 6000) return false;
		Packet packet{};
		packet[0] = 'T'; packet[1] = '6'; packet[2] = 'P'; packet[3] = 'C'; packet[4] = 1;
		WriteWord(packet.data() + 8, sequence);
		packet[12] = uint8_t(fpsX100 & 0xFF); packet[13] = uint8_t(fpsX100 >> 8);
		*out = packet; return true;
	}
	static bool Decode(const uint8_t *bytes, size_t size, PaceReport *out) {
		if (!bytes || !out || size != BYTES || bytes[0] != 'T' || bytes[1] != '6' || bytes[2] != 'P' || bytes[3] != 'C' || bytes[4] != 1) return false;
		for (size_t i = 5; i < 8; ++i) if (bytes[i]) return false;
		for (size_t i = 14; i < BYTES; ++i) if (bytes[i]) return false;
		PaceReport report;
		report.sequence = ReadWord(bytes + 8);
		report.fpsX100 = uint16_t(bytes[12] | (bytes[13] << 8));
		if (report.fpsX100 < 1000 || report.fpsX100 > 6000) return false;
		*out = report; return true;
	}
};

// Round-trip probe for the network statistics overlay (host control channel,
// never a Tekken packet). The opponent echoes a ping as a pong with the same
// nonce; the sender times it. 20 bytes, distinct from the other host controls
// (24, 40, 80, 96, 116, 144). The echo is sent at the opponent's next emulator
// poll, so the measured RTT includes up to about one frame of its processing.
struct PingMessage {
	static constexpr size_t BYTES = 20;
	static constexpr uint8_t PING = 1, PONG = 2;
	using Packet = std::array<uint8_t, BYTES>;
	uint8_t kind = PING;
	uint64_t nonce = 0;
	bool Encode(Packet *out) const {
		if (!out || (kind != PING && kind != PONG) || !nonce) return false;
		Packet packet{};
		packet[0] = 'T'; packet[1] = '6'; packet[2] = 'P'; packet[3] = 'G'; packet[4] = 1; packet[5] = kind;
		WriteWord(packet.data() + 8, uint32_t(nonce)); WriteWord(packet.data() + 12, uint32_t(nonce >> 32));
		*out = packet; return true;
	}
	static bool Decode(const uint8_t *bytes, size_t size, PingMessage *out) {
		if (!bytes || !out || size != BYTES || bytes[0] != 'T' || bytes[1] != '6' || bytes[2] != 'P' || bytes[3] != 'G' ||
			bytes[4] != 1 || (bytes[5] != PING && bytes[5] != PONG) || bytes[6] || bytes[7]) return false;
		for (size_t i = 16; i < BYTES; ++i) if (bytes[i]) return false;
		PingMessage message;
		message.kind = bytes[5];
		message.nonce = uint64_t(ReadWord(bytes + 8)) | (uint64_t(ReadWord(bytes + 12)) << 32);
		if (!message.nonce) return false;
		*out = message; return true;
	}
};

// Time sync for a live rollback match. If the opponent reports that its device
// cannot run the game at full speed (even with adaptive drawing), this device
// paces its frames to the opponent's speed: both games run at the same steady,
// slightly slower pace instead of this one running ahead and freezing at the
// prediction barrier. Network delay never slows the game: the opponent's speed
// is measured on its frames without waits. Test 86 used the local wait share,
// which slowed a whole round to ~42 FPS on mobile-data jitter.
class PeerPaceSync {
public:
	static constexpr double SlowerBelowFps = 57.0, MaxFactor = 1.5, StaleSeconds = 2.0, RatePerSecond = 2.0;
	// Returns the frame-time factor (1.0 = full speed; 1.2 = frames 20% longer).
	double Update(double now, double peerFps, double peerAt, bool live) {
		if (!live) { factor_ = 1.0; lastAt_ = now; return factor_; }
		const bool fresh = peerAt > 0.0 && now >= peerAt && now - peerAt <= StaleSeconds;
		target_ = fresh && peerFps > 0.0 && peerFps < SlowerBelowFps ? std::min(MaxFactor, std::max(1.0, 60.0 / peerFps)) : 1.0;
		const double dt = lastAt_ > 0.0 && now >= lastAt_ ? std::min(0.25, now - lastAt_) : 0.0;
		lastAt_ = now;
		// Glide toward the target (about a third of a second), never a jump.
		factor_ += (target_ - factor_) * std::min(1.0, dt * RatePerSecond);
		if (std::abs(factor_ - target_) < 0.001) factor_ = target_;
		maxFactor_ = std::max(maxFactor_, factor_);
		return factor_;
	}
	double Factor() const { return factor_; }
	double Target() const { return target_; }
	double MaxFactorSeen() const { return maxFactor_; }
private:
	double factor_ = 1.0, target_ = 1.0, maxFactor_ = 1.0, lastAt_ = 0.0;
};

// Soft pacing near the prediction barrier (v1.0.5 network spike work). GGPO
// stops dead once the next frame would run predictionFrames past the newest
// opponent input; during a latency spike that is a visible freeze. In the
// last two frames before the barrier, frames are paced up to 20% longer
// instead, so a short spike becomes a slight slowdown and the opponent's
// inputs can catch up. It does not change input delay or predict further,
// and returns to full speed (faster than it slowed) once the lead drops.
class PredictionLeadPacer {
public:
	// v1.0.5 retune (2026-11-12 busy-lobby match): starting at six of eight
	// frames, on single-frame blips, with a 0.25 s glide back, paced 20-25% of
	// fight frames by 1-5% and showed as 58-59 fps. Now only the last frame
	// before the barrier, held for HoldSeconds, and back to full speed in ~0.1 s.
	static constexpr double MaxFactor = 1.2, RiseRate = 12.0, FallRate = 20.0, HoldSeconds = 0.05;
	static constexpr int SoftFrames = 1;
	// lead/limit from GGPORollback::Session; lead < 0 keeps the current factor.
	double Update(double now, int lead, int limit, bool live) {
		const double dt = lastAt_ > 0.0 && now >= lastAt_ ? std::min(0.25, now - lastAt_) : 0.0;
		lastAt_ = now;
		if (!live || limit <= SoftFrames + 1) { factor_ = target_ = 1.0; zoneSince_ = -1.0; return factor_; }
		if (lead >= 0) {
			const int softStart = limit - SoftFrames;  // 8 -> lead 7 only
			if (lead < softStart) zoneSince_ = -1.0;
			else if (zoneSince_ < 0.0) zoneSince_ = now;
			target_ = zoneSince_ >= 0.0 && now - zoneSince_ >= HoldSeconds ? MaxFactor : 1.0;
		}
		const double rate = target_ > factor_ ? RiseRate : FallRate;
		factor_ += (target_ - factor_) * std::min(1.0, dt * rate);
		if (std::abs(factor_ - target_) < 0.001) factor_ = target_;
		if (factor_ > 1.0) ++pacedFrames_;
		maxFactor_ = std::max(maxFactor_, factor_);
		return factor_;
	}
	double Factor() const { return factor_; }
	double Target() const { return target_; }
	double MaxFactorSeen() const { return maxFactor_; }
	uint64_t PacedFrames() const { return pacedFrames_; }
private:
	double factor_ = 1.0, target_ = 1.0, maxFactor_ = 1.0, lastAt_ = 0.0, zoneSince_ = -1.0;
	uint64_t pacedFrames_ = 0;
};

// Relay upload watchdog for a prediction wait. Test 82 (Vivo): the upload
// stream stopped being acknowledged, the opponent stalled for our inputs and
// stopped sending, and only the 2.5 s unacknowledged-data timeout plus the next
// send noticed it - a 5.2 s freeze. While waiting at one sequence, data that
// stays unacknowledged with no new acknowledgement for StallSeconds means the
// upload is stuck. Kicks are spaced and capped until acknowledgements resume.
class RelaySendStallWatchdog {
public:
	static constexpr double StallSeconds = 1.0;
	static constexpr double KickSpacingSeconds = 2.0;
	static constexpr int MaxKicksWithoutProgress = 4;
	// Returns true when the caller should reconnect the upload stream now.
	bool Observe(uint32_t sequence, bool known, uint64_t acked, uint32_t inflight, double now) {
		if (!waiting_ || sequence != sequence_) {
			waiting_ = true;
			sequence_ = sequence;
			waitAt_ = now;
		}
		if (!known) {
			valid_ = false;
			return false;
		}
		if (!valid_ || acked != acked_ || inflight == 0) {
			if (valid_ && acked != acked_) kicksWithoutProgress_ = 0;
			valid_ = true;
			acked_ = acked;
			progressAt_ = now;
			if (inflight == 0) return false;
		}
		return now - waitAt_ >= StallSeconds && now - progressAt_ >= StallSeconds && now >= nextKickAt_ &&
			kicksWithoutProgress_ < MaxKicksWithoutProgress;
	}
	void Kicked(double now, bool reconnected) {
		nextKickAt_ = now + KickSpacingSeconds;
		++kicksWithoutProgress_;
		valid_ = false;  // A new connection restarts its acknowledgement count.
		if (reconnected) ++kicks_;
		else ++failures_;
	}
	uint32_t Kicks() const { return kicks_; }
	uint32_t Failures() const { return failures_; }
private:
	bool valid_ = false, waiting_ = false;
	uint32_t sequence_ = 0, kicks_ = 0, failures_ = 0;
	uint64_t acked_ = 0;
	int kicksWithoutProgress_ = 0;
	double waitAt_ = 0.0, progressAt_ = 0.0, nextKickAt_ = 0.0;
};

// Prediction-wait episodes at one sequence. Counts only; no allocation.
class PredictionWaitEpisode {
public:
	// Returns true when a previous episode ended because the sequence changed.
	bool Observe(uint32_t sequence, uint64_t nowUs, uint64_t guestUs) {
		bool ended = false;
		if (active_ && sequence != sequence_) {
			End(nowUs, guestUs);
			ended = true;
		}
		if (!active_) {
			active_ = true; sequence_ = sequence; startUs_ = nowUs; startGuestUs_ = guestUs; waits_ = 0; sleeps_ = 0;
		}
		++waits_;
		return ended;
	}
	void AddSleep() { if (active_) ++sleeps_; }
	// Ends an open episode at a live (non-waiting) cut.
	bool Finish(uint64_t nowUs, uint64_t guestUs) {
		if (!active_) return false;
		End(nowUs, guestUs);
		return true;
	}
	struct Summary { uint32_t sequence = 0, waits = 0, sleeps = 0; uint64_t durationUs = 0, guestUs = 0; };
	const Summary &Last() const { return last_; }

private:
	void End(uint64_t nowUs, uint64_t guestUs) {
		// A restore inside the episode can move guest time backwards.
		last_ = {sequence_, waits_, sleeps_, nowUs >= startUs_ ? nowUs - startUs_ : 0, guestUs >= startGuestUs_ ? guestUs - startGuestUs_ : 0};
		active_ = false;
	}
	bool active_ = false;
	uint32_t sequence_ = 0, waits_ = 0, sleeps_ = 0;
	uint64_t startUs_ = 0, startGuestUs_ = 0;
	Summary last_;
};

}  // namespace Tekken6Rollback
