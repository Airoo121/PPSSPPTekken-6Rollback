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

// How many updates the native remote queue may trail the update being run. The
// ring holds 300 records; this is our own check, not a limit of the game. Eight
// covers 8 predicted updates up to 4F of delay. Above that (Fluidity at very high
// ping, sample-lead sessions only) older records are applied, so it grows with the
// delay: delay + 3 at the prediction barrier, plus the two-update native batches.
constexpr uint32_t BASE_REMOTE_LAG = 8, MAX_HIGH_PING_DELAY = 12, MAX_REMOTE_LAG = MAX_HIGH_PING_DELAY + 5;
constexpr uint32_t NativeRemoteLag(uint32_t delayFrames, uint32_t lead) {
	return lead && delayFrames > 4 && delayFrames <= MAX_HIGH_PING_DELAY ? delayFrames + 5 : BASE_REMOTE_LAG;
}

// Read-only, CPU-owner inspection. Native readiness does not authenticate inputs
// or authorize bypassing the network wait. Missing records must never be read.
namespace Detail {
template <typename Reader>
bool InspectReadinessQueues(std::string_view discID, uint32_t memoryBytes, const ReadinessRegisters &regs,
	const Reader &memory, uint32_t remoteLagLimit, ReadinessCut *out, bool allowSequenceSkew = false, bool verifySignature = true) {
	if (!out || remoteLagLimit > MAX_REMOTE_LAG + 11 || discID != "ULUS10466" || memoryBytes != 32 * 1024 * 1024 || regs.pc != READINESS_PC) {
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
	if (verifySignature) {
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
	return remoteLagLimit <= MAX_REMOTE_LAG && Detail::InspectReadinessQueues(discID, memoryBytes, regs, memory, remoteLagLimit, out);
}

// Read-only view used by the live adapter when one native queue is momentarily
// behind the other. Structural checks and ring bounds remain strict; only the
// final equal-sequence check is relaxed so the caller can hold and retry.
template <typename Reader>
bool InspectReadinessWithRemoteLagAndSequenceSkew(std::string_view discID, uint32_t memoryBytes,
	const ReadinessRegisters &regs, const Reader &memory, uint32_t remoteLagLimit, ReadinessCut *out) {
	return remoteLagLimit <= MAX_REMOTE_LAG && Detail::InspectReadinessQueues(discID, memoryBytes, regs, memory, remoteLagLimit, out, true);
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
	uint32_t remoteLag = BASE_REMOTE_LAG;  // NativeRemoteLag of the round.
};
template <typename Reader>
bool InspectReplayReadiness(std::string_view discID, uint32_t memoryBytes, const ReadinessRegisters &regs,
	const Reader &memory, const ReplayReadinessWindow &window, ReadinessCut *out) {
	ReadinessCut cut;
	const uint32_t depth = window.head - window.first;
	if (!out || (window.checkpointInterval != 1 && window.checkpointInterval != 2 && window.checkpointInterval != 4) || !depth ||
		depth > 8 + window.checkpointInterval - 1 || window.localSlot < 1 || window.localSlot > 2 ||
		window.remoteLag < BASE_REMOTE_LAG || window.remoteLag > MAX_REMOTE_LAG ||
		!Detail::InspectReadinessQueues(discID, memoryBytes, regs, memory, window.remoteLag + depth, &cut) || cut.localSlot != window.localSlot) return false;
	const uint32_t elapsed = cut.slots[0].sequence - window.first;
	const uint32_t lag = cut.slots[2 - window.localSlot].sequence - cut.slots[2 - window.localSlot].producer;
	if (elapsed > depth || (lag <= window.remoteLag + depth && lag > window.remoteLag + elapsed)) return false;
	*out = cut;
	return true;
}

// A live update must leave the real native queue inside the round's (eight-update)
// bound at the next cut. Host-confirmed packets can precede native insertion.
inline bool HasNativeRemoteBudget(const ReadinessCut &cut, uint32_t remoteLag = BASE_REMOTE_LAG) {
	if (cut.localSlot < 1 || cut.localSlot > 2) return false;
	const auto &remote = cut.slots[2 - cut.localSlot];
	return remote.producer - remote.sequence <= 300 || remote.sequence - remote.producer < remoteLag;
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
// addedDelayFrames is the native gap the delay adds: the agreed delay minus
// the sample lead (-4 for v1.0.7 at 1F).
inline bool PlanNativeRecoverySend(const ReadinessCut &cut, uint32_t pending,
	uint32_t sent, uint32_t polls, NativeRecoverySendPlan *plan, int addedDelayFrames = 0, uint32_t predictionFrames = 8,
	uint32_t sampleLead = 0, uint32_t sweep = 0) {
	if (!plan || addedDelayFrames < -8 || addedDelayFrames > (sampleLead ? (int)(MAX_HIGH_PING_DELAY - sampleLead) : 4) || predictionFrames == 0 || predictionFrames > 8 || cut.localSlot < 1 || cut.localSlot > 2 ||
		cut.slots[0].sequence != cut.slots[1].sequence) return false;
	const auto &local = cut.slots[cut.localSlot - 1];
	const auto &remote = cut.slots[2 - cut.localSlot];
	const uint32_t queued = local.producer - sent;
	if (!local.present || local.producer < 32 || queued > 32 || pending != queued) return false;
	if (queued == 0) {
		// The native gap includes negotiated local delay. A smaller prediction
		// window must not wait for the older seven/eight-update barrier before
		// retrying real records. Keep the verified legacy upper bound unchanged.
		const uint32_t barrier = (uint32_t)std::max(1, (int)predictionFrames + addedDelayFrames);
		const uint32_t remoteLag = NativeRemoteLag((uint32_t)std::max(0, addedDelayFrames + (int)sampleLead), sampleLead);
		const uint32_t cap = remoteLag > BASE_REMOTE_LAG ? remoteLag : (uint32_t)(8 - addedDelayFrames);
		const uint32_t minimumLag = barrier < cap ? barrier : cap;
		const uint32_t lag = remote.sequence - remote.producer;
		// sweep: both sides hold at the round end; the peer may be the one missing a
		// record while we are not lagging, so cycle the whole retained window.
		if (polls < 16 || (!(sampleLead && sweep) && (lag < minimumLag || lag > remoteLag))) return false;
		sent = local.producer - 32;
		if (sampleLead && sweep) {
			*plan = {sent + 8 * ((sweep - 1) % 4), 8};
			return true;
		}
		if (sampleLead) {
			// A retry goes on in batches of 8 up to the newest record (116 of 117 retries
			// in 602 match reports, 2026-12-24; the other one was overtaken by live play).
			// So it reaches the record the opponent waits for if it starts at or before
			// that one, and never if it starts after it. The opponent stops when its queue
			// trails by remoteLag at the latest, on record consumed - remoteLag, and its
			// producer is at most one record further than the lead. If our copy of its
			// producer is old, the start is only earlier.
			// Before, the start was 2 records later, with random picks beside it. Since
			// early inputs (2026-12-23) that was too late: a peer stuck on 3013 got
			// 3015-3036 again and again for 10.5 s.
			const uint32_t start = remote.producer - sampleLead - 1 - remoteLag;
			const uint32_t oldest = local.producer - 32, newest = local.producer - 8;
			sent = (int32_t)(start - oldest) < 0 ? oldest : (int32_t)(start - newest) > 0 ? newest : start;
		}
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
	struct TimedSample {
		uint64_t position = 0, ticks = 0; bool valid = false;  // The last sample this replay delivered.
		uint64_t nextTicks = 0; bool nextValid = false;        // The next recorded one it will deliver.
	};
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
		const auto &entry = entries_[sequence % Capacity];
		// The mirror case (2026-12-23, two online matches ended): the replay reaches
		// its cut up to 0.1 ms before a sample that the live game took just before it.
		// Waiting there resumes a whole frame later, past the next network effects.
		// Admit when only that sample is missing and it is due between both cuts.
		if (strict == Result::Wait)
			return effects == entry.effects && controls != UINT64_MAX && controls + 1 == entry.controls && sample.nextValid &&
				ticks < sample.nextTicks && sample.nextTicks <= entry.ticks ? Result::Ready : strict;
		if (strict != Result::Passed) return strict;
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
				before.effects != entry.replay.effects || entry.replay.controls + 1 < before.controls ||
				entry.replay.controls > before.controls + 1) return false;  // One due sample either side.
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
	uint32_t remoteLag = BASE_REMOTE_LAG;
	bool localKept = false;  // The ring held another version of the local record.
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
// Explicitly negotiated application window of `frames` updates (1..12, agreed
// per round). The first `frames` updates are agreed neutral padding; later
// local inputs must equal the consumed native sample `frames` updates earlier,
// including all local analog bytes.
struct NativeDelayWindow {
	uint32_t first = 0;
	uint32_t frames = 1;
	uint32_t lead = 0;  // NATIVE_SAMPLE_LEAD for v1.0.7 sessions, 0 for the older mapping.
};

// v1.0.7 input mapping. The game consumes at the readiness cut, then inserts
// this frame's sample; its own local queue cap (6) keeps the producer 5 records
// ahead, so the newest local record at the cut for update S is S + 4, sampled
// last frame. Update S applies record S + lead - delayFrames: the newest record
// at 1F, one record older per extra delay frame. Measured 2026-11-15: 1F = +2F
// after Practice (the older mapping, record S - delayFrames, was +7F). The
// sample taken during S itself exists only after the cut, so it can't be used
// without waiting a frame per update. Lowering the game's cap instead stalled
// both peers under sustained input. Lead 0 is the older mapping.
inline constexpr uint32_t NATIVE_SAMPLE_LEAD = 5;
inline uint32_t NativeSampleForUpdate(uint32_t update, uint32_t delayFrames, uint32_t lead) {
	return update + lead - delayFrames;
}

// Previous round's lag, measured on this device, to propose the next round's
// input delay. Corrections replay the input lateness left after delay, so the
// delay that round used is added back to estimate the raw lateness.
struct RoundLagSample {
	uint64_t frames = 0, corrections = 0, replayedFrames = 0, waitSleepMs = 0;
	int delayFrames = 1;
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
// v1.0.6: Ultra Low-Latency keeps automatic delay at 1-2F (freeze and slow
// device bumps included). High ping then means more rollback, not more delay.
// Ultra Low-Latency Mode cuts local render-queue latency; online rollback delay
// is no longer hard-capped to 2F so high-ping and Android matches can use 3-4F cleanly.
constexpr int ULTRA_LOW_LATENCY_MAX_DELAY_FRAMES = 4;
// Standard goes to 5F by its table, Prioritize Fluidity further at very high ping
// (user decisions 2026-12-23). Each side announces its own limit and the lower one
// counts, so both players have to allow it.
inline int LocalMaxDelayFrames(RollbackProfile profile) {
	return profile == RollbackProfile::FLUIDITY ? (int)MAX_HIGH_PING_DELAY :
		profile == RollbackProfile::STANDARD ? 5 : ENABLED_MAX_DELAY_FRAMES;
}
// Both sides play the larger proposal, so a cap only holds if both honor it:
// the round's limit is the lower of this build's own limit and the limit the
// opponent announced (DelayCapabilityMessage). An opponent with no recent
// announcement is an older build: 3F at most. v1.0.5 builds announce 4 and do
// not read a lower announcement, so against them the cap is one-sided.
inline int AgreedMaxDelayFrames(int localMax, bool peerAnnounced, int peerMax) {
	int frames = std::min(localMax, peerAnnounced && peerMax >= MAX_AUTO_DELAY_FRAMES ? peerMax : LEGACY_MAX_DELAY_FRAMES);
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
	static constexpr uint32_t MinSamples = 3;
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
		std::array<double, Window> away{};
		for (size_t i = 0; i < count_; ++i) away[i] = std::fabs(window_[i] - rtt_);
		jitter_ = Median(away, count_);
		steadyRtt_ = rtt_; steadyJitter_ = jitter_;
		if (count_ < Window / 2) return;
		// The faster half, as in the round 1 ping test: a bad spell that is over does
		// not move it, a connection that stays worse does.
		const size_t half = (count_ + 1) / 2;
		steadyRtt_ = Median(sorted, half);
		for (size_t i = 0; i < half; ++i) sorted[i] = std::fabs(sorted[i] - steadyRtt_);
		steadyJitter_ = Median(sorted, half);
	}
	bool Valid() const { return samples_ >= MinSamples; }
	bool HasSamples() const { return samples_ >= 1; }
	double RttMs() const { return rtt_; }
	double JitterMs() const { return jitter_; }
	// What the input delay of a round is chosen from. Fluidity prefers more delay to
	// more rollback, so it keeps counting the bad spells.
	double RttFor(RollbackProfile profile) const { return profile == RollbackProfile::FLUIDITY ? rtt_ : steadyRtt_; }
	double JitterFor(RollbackProfile profile) const { return profile == RollbackProfile::FLUIDITY ? jitter_ : steadyJitter_; }
	uint32_t Samples() const { return samples_; }
private:
	static double Median(std::array<double, Window> &values, size_t count) {
		std::sort(values.begin(), values.begin() + count);
		return count % 2 ? values[count / 2] : (values[count / 2 - 1] + values[count / 2]) * 0.5;
	}
	std::array<double, Window> window_{};
	size_t next_ = 0, count_ = 0;
	double rtt_ = 0.0, jitter_ = 0.0, steadyRtt_ = 0.0, steadyJitter_ = 0.0;
	uint32_t samples_ = 0;
};

// Network part of the recommendation: one-way latency (half the RTT) plus the
// jitter allowance, in 60 FPS frames, floored, minus the frames rollback is
// left to absorb: Response two, Fluidity none. Standard has the user's own table
// (2026-12-23), by the ping alone: 0F to 66 ms (played at 1F, the minimum here),
// 1F to 100, 2F to 133, 3F to 200, 4F to 233, then 5F.
// marginFrames biases toward the higher choice (hysteresis when lowering).
constexpr int STANDARD_MAX_DELAY_FRAMES = 5;
inline int StandardDelayFrames(long pingMs) {
	return pingMs <= 100 ? 1 : pingMs <= 133 ? 2 : pingMs <= 200 ? 3 : pingMs <= 233 ? 4 : STANDARD_MAX_DELAY_FRAMES;
}
// Highest delay a profile picks from latency alone (freezes may still go up to
// the negotiated maximum).
inline int ProfileDelayCap(RollbackProfile profile) {
	return profile == RollbackProfile::RESPONSE ? 2 : profile == RollbackProfile::STANDARD ? STANDARD_MAX_DELAY_FRAMES : 4;
}
inline int NetworkDelayFrames(RollbackProfile profile, double rttMs, double jitterMs, double marginFrames = 0.0) {
	if (profile == RollbackProfile::STANDARD)  // Whole ms, as shown on screen.
		return StandardDelayFrames(std::lround(std::max(0.0, rttMs) + marginFrames * 2.0 * (1000.0 / 60.0)));
	const double oneWayFrames = (std::max(0.0, rttMs) * 0.5 + std::max(0.0, jitterMs)) / (1000.0 / 60.0) + marginFrames;
	const int base = (int)std::floor(oneWayFrames + 1e-6);
	return profile == RollbackProfile::RESPONSE ? base - 2 : base;
}

// Very high ping. An update can run while the opponent's inputs are at most
// delay + 7 updates old (8 predicted; measured 2026-12-23: 4F at 514 ms ran at 41-42
// fps, 11 updates per one-way trip), so at 4F full speed ends near 300 ms.
constexpr double HIGH_PING_MS = 280.0;
inline double OneWayUpdates(double rttMs, double jitterMs) {
	return (std::max(0.0, rttMs) * 0.5 + std::max(0.0, jitterMs)) / (1001.0 / 60.0);
}
// The delay that keeps full speed, with two updates to spare (frame polling and
// uneven arrival). 0 below HIGH_PING_MS.
inline int HighPingDelayFrames(double rttMs, double jitterMs) {
	if (rttMs < HIGH_PING_MS) return 0;
	return std::max(0, (int)std::ceil(OneWayUpdates(rttMs, jitterMs) + 2.0 - 1e-6) - 7);
}
// User decision 2026-12-23: everything for very high ping belongs to Prioritize
// Fluidity, and needs both players on it. peerProfile is -1 until it is known.
inline bool UsesHighPingRules(RollbackProfile profile, int peerProfile) {
	return profile == RollbackProfile::FLUIDITY && peerProfile == (int)RollbackProfile::FLUIDITY;
}
// When the agreed delay is too small for the ping, both games run at the speed the
// connection allows. Without it they ran at full speed into the barrier and stopped
// for 0.3-0.5 s, and each stop came back from the other side one round trip later.
class HighPingPacer {
public:
	static constexpr double MaxFactor = 1.5, RatePerSecond = 2.0;
	static double Target(double rttMs, double jitterMs, int delayFrames) {
		if (rttMs < HIGH_PING_MS || delayFrames < 1) return 1.0;
		return std::max(1.0, std::min(MaxFactor, (OneWayUpdates(rttMs, jitterMs) + 0.5) / (delayFrames + 7)));
	}
	double Update(double now, bool valid, double rttMs, double jitterMs, int delayFrames, bool live) {
		const double dt = lastAt_ > 0.0 && now >= lastAt_ ? std::min(0.25, now - lastAt_) : 0.0;
		lastAt_ = now;
		if (!live) { factor_ = 1.0; return factor_; }
		const double target = valid ? Target(rttMs, jitterMs, delayFrames) : 1.0;
		factor_ += (target - factor_) * std::min(1.0, dt * RatePerSecond);
		if (std::abs(factor_ - target) < 0.001) factor_ = target;
		if (factor_ > 1.0) seconds_ += dt;
		maxFactor_ = std::max(maxFactor_, factor_);
		return factor_;
	}
	double MaxFactorSeen() const { return maxFactor_; }
	double Seconds() const { return seconds_; }
private:
	double factor_ = 1.0, maxFactor_ = 1.0, seconds_ = 0.0, lastAt_ = 0.0;
};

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
// correction rate and prediction-barrier waits. The device's speed never changes
// it (user decision 2026-12-23). Lowering is limited to one frame
// per round and needs a margin, so the delay cannot oscillate.
inline int RecommendRelayDelayFrames(const DelayControllerInputs &in) {
	const int limit = std::max(MIN_AUTO_DELAY_FRAMES, std::min((int)MAX_HIGH_PING_DELAY, in.maxFrames));
	const int highPing = in.profile == RollbackProfile::FLUIDITY && in.netValid ?
		std::min(limit, HighPingDelayFrames(in.rttMs, in.jitterMs)) : 0;
	const int maxFrames = highPing > MAX_AUTO_DELAY_FRAMES ? limit : std::min(limit, MAX_AUTO_DELAY_FRAMES);
	const int cap = std::min(in.profile == RollbackProfile::STANDARD ? limit : maxFrames, ProfileDelayCap(in.profile));
	auto clampFrames = [&](int frames, int upper) { return std::max(MIN_AUTO_DELAY_FRAMES, std::min(upper, frames)); };
	// No measurement yet (a match's first round): the profile's starting point.
	int frames = in.profile == RollbackProfile::FLUIDITY ? 2 : 1;
	if (in.netValid) frames = NetworkDelayFrames(in.profile, in.rttMs, in.jitterMs);
	const bool roundData = in.lagValid && in.lag.frames >= 600;
	double minutes = 0.0, correctionsPerMinute = 0.0, waitMsPerMinute = 0.0;
	if (roundData) {
		// Fluidity also follows the last round's measured lateness (1..3).
		// Response and Standard leave it to rollback.
		const int evidence = ProposeRelayDelayFrames(in.lag);
		minutes = (double)in.lag.frames / 3600.0;
		correctionsPerMinute = (double)in.lag.corrections / minutes;
		waitMsPerMinute = (double)in.lag.waitSleepMs / minutes;
		if (in.profile == RollbackProfile::FLUIDITY)
			frames = std::max(frames, evidence + (correctionsPerMinute >= 30.0 ? 1 : 0));
	}
	frames = clampFrames(frames, cap);
	// Fluidity: a round that kept waiting for the opponent's inputs goes one frame
	// up. Not Response or Standard: a frame covers 16.7 ms of a stop but delays every
	// press (2026-12-24: 16 stops averaged 337 ms), and the stops are often over.
	const bool fluidity = in.profile == RollbackProfile::FLUIDITY;
	if (roundData && fluidity && waitMsPerMinute >= 1500.0)
		frames = std::max(frames, clampFrames(in.lag.delayFrames + 1, maxFrames));
	frames = std::max(frames, highPing);
	if (in.previousDelay >= MIN_AUTO_DELAY_FRAMES && frames < in.previousDelay) {
		const int cautious = in.netValid ? clampFrames(NetworkDelayFrames(in.profile, in.rttMs, in.jitterMs, 0.35), cap) : frames;
		// Response and Standard follow the ping down at once, Fluidity one frame per round.
		frames = clampFrames(std::max({frames, cautious, fluidity ? in.previousDelay - 1 : 0}), limit);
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
		if (!out || maxDelayFrames < 1 || maxDelayFrames > MAX_HIGH_PING_DELAY || profile > 2) return false;
		Packet packet{};
		packet[0] = 'T'; packet[1] = '6'; packet[2] = 'D'; packet[3] = 'C'; packet[4] = 1;
		packet[5] = maxDelayFrames; packet[6] = profile;
		*out = packet; return true;
	}
	static bool Decode(const uint8_t *bytes, size_t size, DelayCapabilityMessage *out) {
		if (!bytes || !out || size != BYTES || bytes[0] != 'T' || bytes[1] != '6' || bytes[2] != 'D' || bytes[3] != 'C' ||
			bytes[4] != 1 || bytes[5] < 1 || bytes[5] > MAX_HIGH_PING_DELAY || bytes[6] > 2) return false;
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
	const NativeDelayWindow *delay = nullptr, const LocalInputLedger *ledger = nullptr) {
	ReadinessCut cut;
	Input remote;
	const uint32_t remoteLag = delay ? NativeRemoteLag(delay->frames, delay->lead) : BASE_REMOTE_LAG;
	if (!out || out->active || !(replay ? InspectReplayReadiness(discID, memoryBytes, regs, memory, *replay, &cut) :
		InspectReadinessWithRemoteLag(discID, memoryBytes, regs, memory, remoteLag, &cut)) ||
		(!replay && !HasNativeRemoteBudget(cut, remoteLag)) ||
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
	uint32_t localSource = cut.slots[cut.localSlot - 1].record, localSample = sequence;
	if (delay && (delay->frames < 1 || delay->frames > (delay->lead ? MAX_HIGH_PING_DELAY : 4) || delay->lead > 8)) return false;
	const bool padding = delay && sequence - delay->first < delay->frames - (delay->lead ? 1 : 0);
	if (delay && !padding) {
		if (sequence - delay->first > 0x7FFFFF7FU) return false;
		const uint32_t local = cut.localSlot - 1, sample = NativeSampleForUpdate(sequence, delay->frames, delay->lead);
		const uint32_t distance = cut.slots[local].producer - sample;
		const uint32_t flags = memory.Word(cut.manager + 60 + 16 * local);
		const uint8_t sampleFlags = memory.Byte(flags + sample % 300);
		// Older samples were consumed natively (7); this update's own and newer
		// ones are present but not yet consumed.
		const bool consumed = (int32_t)(sequence - sample) > 0;
		if (!distance || distance > 300 || (consumed ? (sampleFlags & 7) != 7 : !(sampleFlags & 1)) ||
			(sampleFlags & ~0x0F)) return false;
		localSource = memory.Word(cut.manager + 28 + 16 * local) + sample % 300 * 76;
		localSample = sample;
	}
	const auto &localRecord = records[cut.localSlot - 1];
	bool localKept = false;
	for (uint32_t i = 0; i < 76 && !localKept; ++i) localKept = localRecord[i] != (padding ? 0 : memory.Byte(localSource + i));
	if (localKept) {
		// A replay samples the pad again on slightly different guest timing, so near
		// a button change the ring can hold another version of this sample. The update
		// must keep the first one, which the opponent was sent (2026-12-24: this check
		// ended a match in a replay instead). The ledger proves it is that one.
		const Input *first = !padding && ledger ? ledger->Find(localSample) : nullptr;
		if (!first || first->auxiliary != ReadWord(localRecord.data() + 72)) return false;
		for (size_t i = 0; i < first->words.size(); ++i)
			if (first->words[i] != ReadWord(localRecord.data() + 4 * i)) return false;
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
	*out = {cut.manager, arena, sequence, cut.localSlot, 0, false, true, replay ? *replay : ReplayReadinessWindow{}, remoteLag, localKept};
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
		InspectReadinessWithRemoteLag("ULUS10466", 32 * 1024 * 1024, regs, memory, transaction->remoteLag, &cut))) return false;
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
		uint16_t droppedMs = 0;       // time this device gave up catching up on
		uint16_t slowCoreFrames = 0;  // live frames prepared on a slow CPU core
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
	void NoteLiveFrame(uint64_t hostUs, bool slowCore = false) {
		SpikeTimeline::Second &s = timeline_.At(hostUs);
		if (s.liveFrames < 65535) ++s.liveFrames;
		if (slowCore && s.slowCoreFrames < 65535) ++s.slowCoreFrames;
	}
	void NoteDropped(uint64_t hostUs, double ms) {
		SpikeTimeline::Second &s = timeline_.At(hostUs);
		s.droppedMs = SpikeTimeline::Clamp16(s.droppedMs + ms);
	}
	void NotePace(uint64_t hostUs, double factor) {
		SpikeTimeline::Second &s = timeline_.At(hostUs);
		s.maxPace1000 = std::max(s.maxPace1000, SpikeTimeline::Clamp16(factor * 1000.0));
	}
	const SpikeTimeline &Timeline() const { return timeline_; }
	// Real game speed: new fight frames per second of wall time, over whole
	// seconds of fighting. The FPS counter also counts repeated pictures, so it
	// showed ~60 while fights ran at ~58.5 (2026-12-21).
	double GameSpeedFps() const {
		uint32_t frames = 0, seconds = 0;
		for (size_t i = 1; i + 1 < timeline_.Size(); ++i) {
			const auto &s = timeline_.Index(i);
			if (s.liveFrames < 45 || timeline_.Index(i - 1).liveFrames < 45 || timeline_.Index(i + 1).liveFrames < 45) continue;
			frames += s.liveFrames; ++seconds;
		}
		return seconds ? (double)frames / seconds : 0.0;
	}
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

// Which part went quiet while this game waited for the opponent's inputs, from what
// this side can see: its own polls, and whether the relay server still confirmed
// what was sent. Both devices' reports together name the place (2026-12-24).
class FreezeLinkProbe {
public:
	enum class Side : uint32_t { UNKNOWN = 0, THIS_DEVICE = 1, THIS_LINK = 2, OTHER_SIDE = 3 };
	void Start(double now) { *this = FreezeLinkProbe{}; startedAt_ = lastPollAt_ = now; }
	// known: TCP upload progress of the stream that carries this side's inputs.
	// serverSilentMs: since the UDP relay last sent anything; -1 where unknown.
	void Poll(double now, bool known, uint64_t acked, uint32_t inflight, int serverSilentMs) {
		pollGap_ = std::max(pollGap_, now - lastPollAt_);
		lastPollAt_ = now;
		if (known) {
			if (!seen_ || acked < acked_) { seen_ = true; pendingSince_ = now; }  // A new connection counts from zero.
			else if (acked != acked_) { ++confirms_; pendingSince_ = now; }
			acked_ = acked;
			if (!inflight) pendingSince_ = now;
			unconfirmed_ = std::max(unconfirmed_, now - pendingSince_);
		}
		if (serverSilentMs >= 0) {
			silentMs_ = std::max(silentMs_, serverSilentMs);
			heardAt_ = std::max(heardAt_, now - serverSilentMs / 1000.0);
		}
	}
	Side Judge(double now, double pingMs) const {
		const double length = now - startedAt_, ping = std::max(0.0, pingMs) / 1000.0;
		if (length <= 0.0) return Side::UNKNOWN;
		if (pollGap_ >= 0.05 && pollGap_ >= length * 0.5) return Side::THIS_DEVICE;
		// The server is about half a ping away, so it confirms well within one.
		if (seen_) {
			if (unconfirmed_ >= std::max(length * 0.5, ping + 0.02)) return Side::THIS_LINK;
			return confirms_ ? Side::OTHER_SIDE : Side::UNKNOWN;
		}
		// The UDP relay answers a ping every 500 ms, so only longer stops can tell.
		if (silentMs_ >= 0) {
			if (silentMs_ / 1000.0 >= std::max(length * 0.5, 0.6 + ping)) return Side::THIS_LINK;
			if (heardAt_ > startedAt_ + ping) return Side::OTHER_SIDE;
		}
		return Side::UNKNOWN;
	}
	uint32_t PollGapMs() const { return (uint32_t)(pollGap_ * 1000.0 + 0.5); }
	uint32_t UnconfirmedMs() const { return (uint32_t)(unconfirmed_ * 1000.0 + 0.5); }
	uint32_t Confirms() const { return confirms_; }
	int ServerSilentMs() const { return silentMs_; }
private:
	double startedAt_ = 0.0, lastPollAt_ = 0.0, pollGap_ = 0.0, pendingSince_ = 0.0, unconfirmed_ = 0.0, heardAt_ = 0.0;
	uint64_t acked_ = 0;
	uint32_t confirms_ = 0;
	int silentMs_ = -1;
	bool seen_ = false;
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
	static constexpr int Window = 45, SlowFrames = 30, RelapseWindow = 15, MaxLevel = 2;
	// Per level: frames dropped and cycle length (level 0 draws everything; never drop below 40 FPS).
	static constexpr int Dropped[MaxLevel + 1] = {0, 1, 1};
	static constexpr int Cycle[MaxLevel + 1] = {1, 4, 3};
	static constexpr double SlowFactor = 1.15, BehindFactor = 1.15, CleanP90TriggerMs = 18.0;
	static constexpr double BaseHoldSeconds = 3.0, MaxHoldSeconds = 10.0, RelapseSeconds = 2.0, CalmSeconds = 10.0;
	// Call once per frame end. Returns true when the next frame's draws should be
	// dropped (and that frame not presented).
	// waited: this frame included a rollback/network wait, capture, correction, or
	// multi-vblank stall, so it measures network/rollback rather than device speed.
	// measuredWorkMs: when > 0, clean single-frame CPU/GPU work time (ms) from
	// FrameTiming; thinning then requires real CPU pressure (clean p90 > 18 ms)
	// and never counts frames it thinned in its own measurement window.
	bool OnFrameEnd(bool live, double now, double timestep, bool waited = false, double measuredWorkMs = 0.0) {
		const double duration = lastEnd_ > 0.0 && now >= lastEnd_ ? now - lastEnd_ : 0.0;
		lastEnd_ = now;
		const bool wasThinned = discardNext_;
		if (wasThinned) ++thinnedFrames_;  // The frame that just ended was dropped.
		if (!live || timestep <= 0.0) {
			if (level_) steppedAt_ = now;
			level_ = 0;
			ResetWindow();
			discardNext_ = false;
			return false;
		}
		if (wasThinned) {
			// Never count thinned frames in our own escalation window.
		} else if (waited) {
			++skippedWaitFrames_;
		} else {
			if (measuredWorkMs > 0.0) {
				hasWorkSamples_ = true;
				if (window_ < Window) workSamples_[window_] = measuredWorkMs;
				const double workSec = measuredWorkMs / 1000.0;
				sum_ += std::max(timestep, workSec);
				if (measuredWorkMs > CleanP90TriggerMs || workSec > timestep * SlowFactor) ++slow_;
			} else {
				if (window_ < Window) workSamples_[window_] = duration * 1000.0;
				sum_ += duration;
				if (duration > timestep * SlowFactor) ++slow_;
			}
			++window_;
		}
		// Right after any step down, a device that is still too slow steps back
		// up within RelapseWindow frames (~0.25 s), and waits twice as long to retry.
		const bool retrying = now - steppedAt_ < RelapseSeconds;
		const int size = retrying ? RelapseWindow : Window;
		if (!waited && !wasThinned && window_ >= size) {
			bool slow = false;
			if (hasWorkSamples_) {
				std::array<double, Window> sorted{};
				const int count = std::min(window_, Window);
				std::copy_n(workSamples_.begin(), count, sorted.begin());
				std::sort(sorted.begin(), sorted.begin() + count);
				const double p90WorkMs = sorted[std::min(count - 1, (count * 9) / 10)];
				// Require real clean CPU pressure (p90 > 18 ms) and sustained frame-budget overrun.
				slow = p90WorkMs > CleanP90TriggerMs && (level_ == 0
					? (sum_ / window_ > timestep * 1.05)
					: (sum_ / window_ > timestep * BehindFactor));
			} else {
				// Fallback when caller does not supply FrameTiming workMs (legacy unit tests).
				slow = level_ == 0
					? (sum_ / window_ > timestep * 1.20 && slow_ * 3 >= size * 2)
					: (sum_ / window_ > timestep * BehindFactor);
			}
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
	void ResetWindow() { window_ = slow_ = 0; sum_ = 0.0; hasWorkSamples_ = false; }
	bool discardNext_ = false, hasWorkSamples_ = false;
	int level_ = 0, cycle_ = 0, window_ = 0, slow_ = 0;
	std::array<double, Window> workSamples_{};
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
	void OnFrame(bool live, double now, double pacedTimestep, bool waited, double measuredWorkMs = 0.0) {
		const double duration = lastEnd_ > 0.0 && now >= lastEnd_ ? now - lastEnd_ : 0.0;
		lastEnd_ = now;
		if (!live || pacedTimestep <= 0.0) { ratio_ = 1.0; pacedFps_ = FullSpeed; sumDuration_ = sumStep_ = 0.0; frames_ = 0; return; }
		if (waited || duration <= 0.0 || duration > 0.5) return;
		// When clean single-frame CPU/GPU work is supplied, measure CPU capability
		// against the frame budget so network/host stalls never drop PaceReport FPS.
		if (measuredWorkMs > 0.0) {
			const double baseStep = std::min(pacedTimestep, 1.001 / FullSpeed);
			// One frame counts for at most two: a single 150 ms hiccup (reconnect,
			// disk, the OS) is not a slow device. A device that is really slow is
			// slow on every frame and still reads the same.
			const double cpuDur = std::min(2.0 * baseStep, std::max(baseStep, measuredWorkMs / 1000.0));
			sumDuration_ += cpuDur; sumStep_ += baseStep;
		} else {
			sumDuration_ += duration; sumStep_ += pacedTimestep;
		}
		if (++frames_ < WindowFrames) return;
		ratio_ = sumDuration_ / sumStep_;
		pacedFps_ = frames_ / sumStep_;
		sumDuration_ = sumStep_ = 0.0; frames_ = 0;
		windowAt_ = now;
	}
	// 2026-12-21, 160 ms ENet: one bad window said 52.7 FPS, then no window filled
	// for 26 s (every frame carried rollback work) and the opponent was slowed the
	// whole time. An old reading says nothing about the device now.
	static constexpr double StaleSeconds = 5.0;
	double CapabilityFps() const {
		if (ratio_ <= Margin || lastEnd_ - windowAt_ > StaleSeconds) return FullSpeed;
		return std::max(10.0, std::min(FullSpeed, pacedFps_ / ratio_));
	}
private:
	double lastEnd_ = 0.0, ratio_ = 1.0, pacedFps_ = FullSpeed, sumDuration_ = 0.0, sumStep_ = 0.0, windowAt_ = 0.0;
	int frames_ = 0;
};

// Lightweight ~0.5 s (30-frame) device performance probe that runs continuously
// on normal throttled frames (not gated on RollbackActive) and strictly filters
// out network waits, multi-vblank adhoc stalls, and loading hitches.
// Used at round start to detect slower PC/Android devices before the fight begins.
enum class DevicePerfTier : uint8_t {
	FAST = 0,       // Sustains 60 FPS with ample rollback headroom
	SLOW = 1,       // Borderline/slow CPU/GPU; benefits from +1F buffer
	VERY_SLOW = 2,  // Heavy frame-time pressure; benefits from +1..2F buffer
};

struct DevicePerfSnapshot {
	bool valid = false;
	DevicePerfTier tier = DevicePerfTier::FAST;
	double capFps = 60.0;
	double p90WorkMs = 0.0;
	int unstablePct = 0;
	int samples = 0;
	double lastSampleAt = 0.0;
};

class DevicePerfMonitor {
public:
	static constexpr int WindowFrames = 48;  // ~0.8 seconds at 60 FPS
	static constexpr double FullSpeed = 60.0;
	static constexpr double StaleSeconds = 5.0;

	void Reset() {
		count_ = 0;
		cursor_ = 0;
		lastEnd_ = 0.0;
		lastSampleAt_ = 0.0;
	}

	// Call once per presented/throttled non-replay frame:
	// - measuredWorkMs: actual non-wait frame work time (ms) from FrameTiming (0 = fallback)
	// - frameEnd: timestamp right after DoFrameTiming() returns
	// - pacedTimestep: expected frame interval (seconds)
	// - waited: true if this frame included a rollback/network wait
	// - vblanksSinceFlip: >1 means guest stalled in native adhoc wait or loading
	void OnFrame(bool active, double measuredWorkMs, double frameEnd, double pacedTimestep, bool waited, int vblanksSinceFlip) {
		const double prevEnd = lastEnd_;
		lastEnd_ = frameEnd;
		if (!active || pacedTimestep <= 0.0 || prevEnd <= 0.0 || frameEnd <= prevEnd) return;
		if (waited || vblanksSinceFlip > 1) return;
		const double duration = frameEnd - prevEnd;
		const bool hasWork = measuredWorkMs > 0.0;
		const double workMs = hasWork ? measuredWorkMs : (duration * 1000.0);
		if (duration <= 0.0 || duration > 0.1 || workMs <= 0.0 || workMs > 100.0) return;

		// Derive capability FPS from clean single-frame CPU/GPU work when available
		// so host/network waiting between flips can never classify a fast device as SLOW.
		const double baseStep = hasWork ? std::min(pacedTimestep, 1.001 / FullSpeed) : pacedTimestep;
		// As in LocalPaceMeter: one hiccup counts for at most two frames, so it can
		// no longer label a fast device SLOW (seen on two equal PCs, 2026-12-21).
		const double cpuDur = hasWork ? std::min(2.0 * baseStep, std::max(baseStep, workMs / 1000.0)) : duration;
		durations_[cursor_] = cpuDur;
		steps_[cursor_] = baseStep;
		workMs_[cursor_] = workMs;
		cursor_ = (cursor_ + 1) % WindowFrames;
		if (count_ < WindowFrames) ++count_;
		lastSampleAt_ = frameEnd;
	}

	DevicePerfSnapshot Read(double now) const {
		DevicePerfSnapshot snap;
		snap.samples = count_;
		snap.lastSampleAt = lastSampleAt_;
		if (count_ < WindowFrames || lastSampleAt_ <= 0.0 || (now > lastSampleAt_ && now - lastSampleAt_ > StaleSeconds)) {
			return snap;
		}
		double sumDur = 0.0, sumStep = 0.0;
		int unstable = 0;
		std::array<double, WindowFrames> sortedWork{};
		for (int i = 0; i < WindowFrames; ++i) {
			sumDur += durations_[i];
			sumStep += steps_[i];
			sortedWork[i] = workMs_[i];
			if (workMs_[i] > 16.5) ++unstable;
		}
		std::sort(sortedWork.begin(), sortedWork.end());
		const double ratio = sumStep > 0.0 ? sumDur / sumStep : 1.0;
		const double pacedFps = sumStep > 0.0 ? (double)WindowFrames / sumStep : FullSpeed;
		snap.capFps = ratio <= 1.04 ? FullSpeed : std::max(10.0, std::min(FullSpeed, pacedFps / ratio));
		snap.p90WorkMs = sortedWork[WindowFrames - 5];  // ~90th percentile of 48 frames
		snap.unstablePct = (unstable * 100) / WindowFrames;
		snap.valid = true;

		// Hysteresis (2026-12-16): one hard 14.0 ms line made a device whose p90 sits at
		// 13.5-14.8 ms (Vivo) flip FAST/SLOW between rounds, and its input delay with it.
		// Entering a slower tier needs a clear margin; leaving it needs a clear recovery.
		// The last tier survives Reset(), so it carries over from round to round.
		const bool wasSlow = lastTier_ != DevicePerfTier::FAST;
		const bool wasVerySlow = lastTier_ == DevicePerfTier::VERY_SLOW;
		const double verySlowCap = wasVerySlow ? 54.0 : 52.0;
		const double verySlowP90 = wasVerySlow ? 18.0 : 20.0;
		const double slowCap = wasSlow ? 57.5 : 56.5;
		const double slowP90 = wasSlow ? 13.0 : 14.5;
		const int slowUnstable = wasSlow ? 20 : 30;
		if (snap.capFps < verySlowCap || snap.p90WorkMs >= verySlowP90) {
			snap.tier = DevicePerfTier::VERY_SLOW;
		} else if (snap.capFps < slowCap || snap.p90WorkMs >= slowP90 || snap.unstablePct >= slowUnstable) {
			snap.tier = DevicePerfTier::SLOW;
		} else {
			snap.tier = DevicePerfTier::FAST;
		}
		lastTier_ = snap.tier;
		return snap;
	}

private:
	std::array<double, WindowFrames> durations_{};
	std::array<double, WindowFrames> steps_{};
	std::array<double, WindowFrames> workMs_{};
	int count_ = 0, cursor_ = 0;
	double lastEnd_ = 0.0, lastSampleAt_ = 0.0;
	mutable DevicePerfTier lastTier_ = DevicePerfTier::FAST;  // hysteresis; kept across Reset()
};

// Host control message (36 bytes, distinct from 20, 24, 28, 32, 40, 80, 96, 116, 144)
// carrying each device's ~0.5 s pre-round performance assessment so both sides can
// display accurate local/peer slow-device indicators. Older builds ignore it cleanly.
// Tekken 6's own messages between two rounds ("syncing"): a packet holds numbered
// parts, and the sender repeats a numbered part once a second until it is answered,
// giving up after 6 s. Layout (little endian), checked on 3448 recorded packets:
//   packet: u16 size, 00 00 00 01 00 00 00 00, u16 parts, parts..., AD DE
//   part:   u16 size, u16 number (0 = needs no answer), u16 type, 00 00, u16 words, ..., AF BE
struct RoundSyncPacket {
	static constexpr size_t ANSWER_BYTES = 28;
	static constexpr uint16_t READY_TYPE = 0x2F;  // "ready for the next round", 24 bytes
	using Answer = std::array<uint8_t, ANSWER_BYTES>;
	// The numbers of the "ready" parts in a packet; none when it is anything else.
	static std::vector<uint16_t> ReadyNumbers(const uint8_t *p, size_t size) {
		std::vector<uint16_t> numbers;
		const auto u16 = [p](size_t at) { return uint16_t(p[at] | (p[at + 1] << 8)); };
		if (!p || size < 14 || u16(0) != size || u16(2) != 0 || u16(4) != 0x0100 || u16(6) != 0 || u16(8) != 0 || u16(size - 2) != 0xDEAD)
			return {};
		size_t at = 12;
		for (uint16_t left = u16(10); left; --left) {
			if (at + 12 > size - 2) return {};
			const size_t part = u16(at);
			if (part < 12 || at + part > size - 2 || u16(at + part - 2) != 0xBEAF) return {};
			if (part == 24 && u16(at + 4) == READY_TYPE && u16(at + 6) == 0 && u16(at + 2) != 0) numbers.push_back(u16(at + 2));
			at += part;
		}
		return at == size - 2 ? numbers : std::vector<uint16_t>{};
	}
	// What the game sends back for one numbered part.
	static Answer AnswerTo(uint16_t number) {
		return {28, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 14, 0, 0, 0, 1, 0, 0, 0, 2, 0, uint8_t(number), uint8_t(number >> 8), 0xAF, 0xBE, 0xAD, 0xDE};
	}
};
struct DevicePerfMessage {
	static constexpr size_t BYTES = 36;
	using Packet = std::array<uint8_t, BYTES>;
	uint8_t tier = 0;           // DevicePerfTier (0=Fast, 1=Slow, 2=VerySlow)
	uint8_t unstablePct = 0;    // 0..100
	uint16_t capFpsX100 = 6000; // 1000..6000
	uint16_t p90WorkMsX10 = 0;  // 0..1000 (0.0..100.0 ms)

	bool Encode(Packet *out) const {
		if (!out || tier > 2 || unstablePct > 100 || capFpsX100 < 1000 || capFpsX100 > 6000 || p90WorkMsX10 > 1000)
			return false;
		Packet p{};
		p[0] = 'T'; p[1] = '6'; p[2] = 'D'; p[3] = 'P';
		p[4] = 1;
		p[5] = tier;
		p[6] = unstablePct;
		p[8] = uint8_t(capFpsX100 & 0xFF); p[9] = uint8_t(capFpsX100 >> 8);
		p[10] = uint8_t(p90WorkMsX10 & 0xFF); p[11] = uint8_t(p90WorkMsX10 >> 8);
		*out = p;
		return true;
	}
	static bool Decode(const uint8_t *bytes, size_t size, DevicePerfMessage *out) {
		if (!bytes || !out || size != BYTES) return false;
		if (bytes[0] != 'T' || bytes[1] != '6' || bytes[2] != 'D' || bytes[3] != 'P' || bytes[4] != 1) return false;
		if (bytes[7]) return false;
		for (size_t i = 12; i < BYTES; ++i) if (bytes[i]) return false;
		DevicePerfMessage msg;
		msg.tier = bytes[5];
		msg.unstablePct = bytes[6];
		msg.capFpsX100 = uint16_t(bytes[8] | (bytes[9] << 8));
		msg.p90WorkMsX10 = uint16_t(bytes[10] | (bytes[11] << 8));
		if (msg.tier > 2 || msg.unstablePct > 100 || msg.capFpsX100 < 1000 || msg.capFpsX100 > 6000 || msg.p90WorkMsX10 > 1000)
			return false;
		*out = msg;
		return true;
	}
};

// Each device reports its own speed and smoothed frame advantage to the opponent
// (host control channel, never a Tekken packet). 24 bytes, distinct from the
// other host controls (40, 80, 96, 116, 144).
// Version 1: fpsX100 only (bytes 14..23 zero).
// Version 2: adds signed advantageX100 (int16_t, bytes 14..15) for GGPO time-sync.
struct PaceReport {
	static constexpr size_t BYTES = 24;
	using Packet = std::array<uint8_t, BYTES>;
	uint32_t sequence = 0;
	uint16_t fpsX100 = 6000;
	bool hasAdvantage = false;
	int16_t advantageX100 = 0;
	bool Encode(Packet *out) const {
		if (!out || fpsX100 < 1000 || fpsX100 > 6000) return false;
		if (hasAdvantage && (advantageX100 < -2000 || advantageX100 > 2000)) return false;
		Packet packet{};
		packet[0] = 'T'; packet[1] = '6'; packet[2] = 'P'; packet[3] = 'C';
		packet[4] = hasAdvantage ? 2 : 1;
		WriteWord(packet.data() + 8, sequence);
		packet[12] = uint8_t(fpsX100 & 0xFF); packet[13] = uint8_t(fpsX100 >> 8);
		if (hasAdvantage) {
			const uint16_t raw = (uint16_t)advantageX100;
			packet[14] = uint8_t(raw & 0xFF); packet[15] = uint8_t(raw >> 8);
		}
		*out = packet; return true;
	}
	static bool Decode(const uint8_t *bytes, size_t size, PaceReport *out) {
		if (!bytes || !out || size != BYTES || bytes[0] != 'T' || bytes[1] != '6' || bytes[2] != 'P' || bytes[3] != 'C') return false;
		const uint8_t version = bytes[4];
		if (version != 1 && version != 2) return false;
		for (size_t i = 5; i < 8; ++i) if (bytes[i]) return false;
		const size_t zeroFrom = version == 2 ? 16 : 14;
		for (size_t i = zeroFrom; i < BYTES; ++i) if (bytes[i]) return false;
		PaceReport report;
		report.sequence = ReadWord(bytes + 8);
		report.fpsX100 = uint16_t(bytes[12] | (bytes[13] << 8));
		if (report.fpsX100 < 1000 || report.fpsX100 > 6000) return false;
		if (version == 2) {
			report.hasAdvantage = true;
			report.advantageX100 = (int16_t)uint16_t(bytes[14] | (bytes[15] << 8));
			if (report.advantageX100 < -2000 || report.advantageX100 > 2000) return false;
		}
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

// The ping test before a match's first round. Several pings are in flight at once,
// so slow links still match every echo, and copies of an echo count once.
// Anything that delays an echo can only make the ping look higher, and the choice
// used to be made from two echoes: one slow echo started ~60 ms matches at 2F
// (11 of 12 on 2026-12-23). So pings sent before the opponent reached its own
// round start are not counted, and the faster half of the rest decides.
class PreProbeTracker {
public:
	static constexpr size_t Capacity = 20;  // The whole test: 0.85 s, one ping per 50 ms.
	static constexpr size_t WantedReplies = 5;
	static constexpr double SendIntervalSeconds = 0.05;
	// Five echoes at 510 ms need about a second (2026-12-23: 0.85 s gave none or four).
	static constexpr double NormalSeconds = 0.85, SlowLinkSeconds = 2.0;
	bool TimeUp(double elapsed, bool havePeerLimit) const {
		return elapsed >= (Counted() >= WantedReplies && havePeerLimit ? NormalSeconds : SlowLinkSeconds);
	}
	struct Reply { double rttMs = 0.0; bool counted = false; };
	void Reset() { *this = PreProbeTracker{}; }
	// Any message from the opponent: from now on it answers at once.
	void NotePeer(double now) { if (peerSince_ < 0.0) peerSince_ = now; }
	void RecordSent(uint64_t nonce, double sentAt) {
		if (!nonce) return;
		slots_[next_] = {nonce, sentAt, false};
		next_ = (next_ + 1) % Capacity;
	}
	bool MatchReply(uint64_t nonce, double now, double *rttMsOut) {
		if (!nonce) return false;
		for (auto &slot : slots_) {
			if (slot.nonce == nonce && !slot.matched && slot.sentAt > 0.0 && now >= slot.sentAt) {
				slot.matched = true;
				const double rttMs = (now - slot.sentAt) * 1000.0;
				if (rttMs > 2000.0) return false;
				if (count_ < Capacity) replies_[count_++] = {rttMs, peerSince_ >= 0.0 && slot.sentAt >= peerSince_};
				if (rttMsOut) *rttMsOut = rttMs;
				return true;
			}
		}
		return false;
	}
	// A direct UDP path came up: echoes over the relay say nothing about it.
	void KeepOnlyNewestReply() {
		if (count_ > 1) { replies_[0] = replies_[count_ - 1]; count_ = 1; }
	}
	size_t Counted() const {
		return (size_t)std::count_if(replies_.begin(), replies_.begin() + count_, [](const Reply &r) { return r.counted; });
	}
	size_t Replies() const { return count_; }
	const Reply &At(size_t i) const { return replies_[i]; }
	// Replaces the meter's samples. Without a counted reply the fastest one is
	// still a better start than none.
	bool Fill(NetConditionMeter *meter) const {
		if (!meter || !count_) return false;
		const bool counted = Counted() > 0;
		std::array<double, Capacity> ms{};
		size_t n = 0;
		for (size_t i = 0; i < count_; ++i) if (replies_[i].counted || !counted) ms[n++] = replies_[i].rttMs;
		std::sort(ms.begin(), ms.begin() + n);
		meter->Reset();
		for (size_t i = 0; i < (counted ? (n + 1) / 2 : 1); ++i) meter->AddRtt(ms[i]);
		return true;
	}
private:
	struct Slot { uint64_t nonce = 0; double sentAt = 0.0; bool matched = false; };
	std::array<Slot, Capacity> slots_{};
	std::array<Reply, Capacity> replies_{};
	size_t next_ = 0, count_ = 0;
	double peerSince_ = -1.0;
};

// Only a later round of the same match may reuse the ping. The opponent's address
// says nothing about the path: on 2026-12-23 the same phone moved from a 67 ms TCP
// server to a ~475 ms UDP one, and the old samples gave 2F where 4F was right.
inline bool CanReusePing(bool sameMatch, bool samePeer, double ageSeconds, uint32_t samples) {
	return sameMatch && samePeer && ageSeconds < 600.0 && samples >= PreProbeTracker::WantedReplies;
}

// Time sync for a live rollback match. If the opponent reports that its device
// cannot run the game at full speed (even with adaptive drawing), this device
// paces its frames to the opponent's speed: both games run at the same steady,
// slightly slower pace instead of this one running ahead and freezing at the
// prediction barrier. Network delay never slows the game: the opponent's speed
// is measured on its frames without waits. Test 86 used the local wait share,
// which slowed a whole round to ~42 FPS on mobile-data jitter.
class PeerPaceSync {
public:
	// R34: Close the 54-57 FPS deadband so slightly-slow peers pace smoothly without oscillating.
	static constexpr double SlowerBelowFps = 57.5, MaxFactor = 1.08, StaleSeconds = 2.0, RatePerSecond = 2.0;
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
	static constexpr double MaxFactor = 1.08, RiseRate = 12.0, FallRate = 20.0, HoldSeconds = 0.05;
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

// GGPO-style frame-advantage balancing (v1.0.7 2.0):
// Each peer smooths how late the opponent's inputs arrive and exchanges it in
// PaceReport v2. Network latency and the agreed input delay cancel out in
// (localLate - peerLate) / 2, so a positive difference means this peer is
// running ahead in wall-clock phase. Gently slowing only the ahead peer by up
// to 3% (~58 FPS) moves the phase back; its average speed stays the slower
// peer's, which the prediction barrier enforces anyway.
//
// v1.0.7 fix (2026-12-20 PC vs Vivo logs): the gauge was GGPO PredictionLead,
// which reads ~0.1 frame at the poll point while PC inputs from the Vivo
// arrived 4.9 frames late on average (Vivo: PC inputs 1.9 frames early, RTT
// 3 frames). The Vivo runs ~59.5 game FPS, so the PC drifted ~0.5 frame/s
// ahead until the soft pacer held it at the prediction barrier: 5-6 frame
// corrections on the PC ("the Vivo teleports"). The gauge is now the measured
// arrival lateness of every remote input (GGPORollback::Stats arrivals).
class FrameAdvantageSync {
public:
	// 2026-12-16 PC↔PC (UDP, 17 ms): round-end smoothed leads were 0.02-0.19 frames
	// apart, yet every round hit the 5% cap and the game averaged 58.5 FPS. Poll-level
	// lead jitter inside rollbacks crossed a half-frame deadzone. Act only on a whole
	// frame of advantage, and never slow below ~58 FPS.
	// v1.0.7 (2026-12-21): applied only against a peer that reports a slower
	// device tier (Tekken6RollbackSession), so PC vs PC never slows. A 2-frame
	// dead zone (PC vs Vivo on TCP, 19:19) parked the PC ~2.3 frames ahead at the
	// same game speed: PC depth 4-5.6 vs Vivo ~2. One frame evens the split.
	static constexpr double DeadzoneFrames = 1.0;
	static constexpr double GainPerFrame = 0.045;
	static constexpr double MaxSlowdown = 0.03;
	// ~1 s wall-time EMA (poll-rate independent): arrival lateness spreads over
	// a few frames from one input to the next.
	static constexpr double SmoothRatePerSecond = 1.0;
	static constexpr double RiseRate = 5.0, FallRate = 6.0;
	static constexpr double StaleSeconds = 1.5;

	// localValid: localLate is the average arrival lateness (frames) of the
	// remote inputs received since the previous call; it may be negative.
	double Update(double now, bool localValid, double localLate, bool peerValid, double peerLead, double peerAt, bool live) {
		const double dt = lastAt_ > 0.0 && now >= lastAt_ ? std::min(0.25, now - lastAt_) : 0.0;
		lastAt_ = now;
		if (!live) {
			factor_ = target_ = 1.0;
			return factor_;
		}
		if (localValid) {
			if (!hasLocalLead_) {
				localLead_ = localLate;
				hasLocalLead_ = true;
			} else if (dt > 0.0) {
				localLead_ += (localLate - localLead_) * std::min(1.0, dt * SmoothRatePerSecond);
			}
		}
		const bool fresh = peerValid && peerAt > 0.0 && now >= peerAt && now - peerAt <= StaleSeconds;
		if (hasLocalLead_ && fresh) {
			const double aheadFrames = (localLead_ - peerLead) * 0.5;
			if (aheadFrames > DeadzoneFrames) {
				target_ = 1.0 + std::min(MaxSlowdown, (aheadFrames - DeadzoneFrames) * GainPerFrame);
			} else {
				target_ = 1.0;
			}
		} else {
			target_ = 1.0;
		}
		const double rate = target_ > factor_ ? RiseRate : FallRate;
		factor_ += (target_ - factor_) * std::min(1.0, dt * rate);
		if (std::abs(factor_ - target_) < 0.0005) factor_ = target_;
		if (factor_ > 1.0) ++pacedFrames_;
		maxFactor_ = std::max(maxFactor_, factor_);
		return factor_;
	}
	bool HasLocalLead() const { return hasLocalLead_; }
	double LocalSmoothedLead() const { return localLead_; }
	double Factor() const { return factor_; }
	double Target() const { return target_; }
	double MaxFactorSeen() const { return maxFactor_; }
	uint64_t PacedFrames() const { return pacedFrames_; }
private:
	bool hasLocalLead_ = false;
	double localLead_ = 0.0;
	double factor_ = 1.0, target_ = 1.0, maxFactor_ = 1.0, lastAt_ = 0.0;
	uint64_t pacedFrames_ = 0;
};

// Phase nudge (2026-12-22). One-sided rollback (1F vs 6-8F) is the two games
// running apart in wall-clock time: over 26 PC vs PC rounds the measured gap and
// (localLate - peerLate) / 2 matched with r = 0.985. Nothing pulled them back
// together. Both sides now move, each by at most 1%: the side ahead runs at
// ~59.4 FPS and the side behind at ~60.5 until they meet, instead of one side
// dropping to 57-58. A side that cannot run faster (60 Hz display, or a device
// without headroom) only skips its half. Host timing only: inputs, delay and
// game state are unchanged.
class PhaseNudge {
public:
	static constexpr double StartFrames = 0.6, StopFrames = 0.25;  // gap where it acts / rests
	static constexpr double FullFrames = 1.5;                      // gap that gets the full change
	static constexpr double MaxChange = 0.01;
	// 2026-12-23, PC vs Vivo: a phone that rolls back ~6 times a second loses ~0.8
	// frames per second, more than 1% (0.6) gives back, so the PC stayed 1.1-1.5
	// frames ahead and saw the Vivo's moves jump. After StrongSeconds at a whole
	// frame or more ahead, only the side ahead may go to 2%. It does not slow the
	// fight below the pace the phone already sets.
	static constexpr double StrongChange = 0.02, StrongFrames = 1.0, StrongStopFrames = 0.5, StrongSeconds = 3.0;
	static constexpr double RatePerSecond = 4.0;
	static constexpr size_t TimelineCapacity = 240;
	// aheadFrames: how far this side runs ahead (negative = behind).
	double Update(double now, bool valid, double aheadFrames, bool canSpeedUp, bool live) {
		const double dt = lastAt_ > 0.0 && now >= lastAt_ ? std::min(0.25, now - lastAt_) : 0.0;
		lastAt_ = now;
		if (!live) { factor_ = 1.0; active_ = strong_ = false; aheadTime_ = 0.0; return factor_; }
		double target = 1.0;
		if (valid) {
			const double gap = std::abs(aheadFrames);
			if (gap >= StartFrames) active_ = true;
			else if (gap <= StopFrames) active_ = false;
			aheadTime_ = aheadFrames >= StrongFrames ? aheadTime_ + dt : 0.0;
			if (aheadTime_ >= StrongSeconds) strong_ = true;
			else if (aheadFrames <= StrongStopFrames) strong_ = false;
			if (active_) {
				const double share = std::min(1.0, gap / FullFrames);
				if (aheadFrames > 0.0) target = 1.0 + (strong_ ? StrongChange : MaxChange) * share;
				else if (canSpeedUp) target = 1.0 - MaxChange * share;
			}
			if (strong_) strongTime_ += dt;
			gapSum_ += gap * dt; gapTime_ += dt;
			if (gap > 1.0) overOneTime_ += dt;
			if (gap > 2.0) overTwoTime_ += dt;
			if (now >= nextMarkAt_) {
				nextMarkAt_ = now + 1.0;
				if (timeline_.size() < TimelineCapacity)
					timeline_.push_back((int16_t)std::lround(std::max(-99.0, std::min(99.0, aheadFrames)) * 10.0));
			}
		} else {
			active_ = strong_ = false; aheadTime_ = 0.0;
		}
		factor_ += (target - factor_) * std::min(1.0, dt * RatePerSecond);
		if (std::abs(factor_ - target) < 0.0002) factor_ = target;
		if (factor_ != 1.0) nudgedTime_ += dt;
		return factor_;
	}
	double Factor() const { return factor_; }
	double GapAverage() const { return gapTime_ > 0.0 ? gapSum_ / gapTime_ : 0.0; }
	double OverOnePercent() const { return gapTime_ > 0.0 ? 100.0 * overOneTime_ / gapTime_ : 0.0; }
	double OverTwoPercent() const { return gapTime_ > 0.0 ? 100.0 * overTwoTime_ / gapTime_ : 0.0; }
	double NudgedSeconds() const { return nudgedTime_; }
	double StrongNudgeSeconds() const { return strongTime_; }
	// Once a second, frames ahead x 10.
	const std::vector<int16_t> &Timeline() const { return timeline_; }
private:
	bool active_ = false, strong_ = false;
	double aheadTime_ = 0.0, strongTime_ = 0.0;
	double factor_ = 1.0, lastAt_ = 0.0, nextMarkAt_ = 0.0;
	double gapSum_ = 0.0, gapTime_ = 0.0, overOneTime_ = 0.0, overTwoTime_ = 0.0, nudgedTime_ = 0.0;
	std::vector<int16_t> timeline_;
};

// D6 (2026-12-18): frame-advantage balancing by one-frame holds, not a constant
// slowdown. PC/Samsung vs Vivo logs: total rollback depth of both sides matched
// PC vs PC (6-7 frames), but split ~5.5 : 1.5 because the faster device ran
// ~2 frames ahead in wall-clock phase. The side ahead waits one extra frame
// (GGPO's frame-advantage wait). Timing only: inputs and game state are unchanged.
//
// D6b (2026-12-18 evening): the gauge is rollback depth, not prediction lead.
// PC relay logs with D6: the prediction lead averaged ~0.1 frame on both sides
// while the side ahead replayed 5-6 frames per correction and the other ~1.5,
// so holds fired on spikes and the split stayed. A late input costs a replay as
// deep as it was late: depth(A) ~ d + gap and depth(B) ~ d - gap, so
// gap ~ (depth(A) - depth(B)) / 2 without knowing the network delay d. Each
// side smooths its own correction depths and sends them (DepthReport).
class FrameAdvantageHold {
public:
	static constexpr double DepthSmoothing = 0.1;       // per correction (~10 corrections)
	static constexpr double QuietAfterSeconds = 1.0;    // no corrections: this side is not late,
	static constexpr double QuietDecaySeconds = 4.0;    // so its depth decays toward zero
	static constexpr double WarmupSeconds = 3.0;
	static constexpr double HoldThresholdFrames = 1.0;  // depth difference of 2 frames
	static constexpr double CooldownSeconds = 1.0;
	static constexpr double FastCooldownSeconds = 0.5;  // ahead by 2 frames or more
	static constexpr double CreditSeconds = 3.0;        // a hold reaches both averages in ~3 s
	static constexpr double StaleSeconds = 1.5;
	static constexpr size_t TraceCapacity = 32;
	static constexpr double TraceAfterSeconds = 3.0;

	// One finished correction that replayed `replayedFrames` frames.
	void NoteCorrection(double now, uint32_t replayedFrames) {
		const double depth = std::min(30.0, (double)replayedFrames);
		if (!hasLocal_) { local_ = depth; hasLocal_ = true; }
		else local_ += (depth - local_) * DepthSmoothing;
		lastCorrectionAt_ = now;
	}
	// This side's smoothed depth, for the opponent (0 before any correction).
	double LocalDepth() const { return hasLocal_ ? local_ : 0.0; }
	double PeerDepth() const { return peer_; }

	// peerDepth: the opponent's smoothed depth from its DepthReport. Returns true
	// when this side should hold one extra frame now. enabled=false measures only.
	bool Update(double now, bool peerValid, double peerDepth, double peerAt, bool live, bool enabled = true) {
		const double dt = lastAt_ > 0.0 && now >= lastAt_ ? std::min(0.25, now - lastAt_) : 0.0;
		lastAt_ = now;
		if (!live) {
			liveSince_ = 0.0;
			ahead_ = raw_ = credit_ = 0.0;
			return false;
		}
		if (liveSince_ <= 0.0) liveSince_ = now;
		if (hasLocal_ && now - lastCorrectionAt_ > QuietAfterSeconds)
			local_ -= local_ * std::min(1.0, dt / QuietDecaySeconds);
		credit_ = std::max(0.0, credit_ - dt / CreditSeconds);
		const bool fresh = peerValid && peerAt > 0.0 && now >= peerAt && now - peerAt <= StaleSeconds;
		if (!fresh || now - liveSince_ < WarmupSeconds) return false;
		peer_ = peerDepth;
		raw_ = (LocalDepth() - peer_) * 0.5;
		// Holds already taken have not reached the averages yet.
		ahead_ = raw_ - credit_;
		aheadMax_ = std::max(aheadMax_, raw_);
		aheadSum_ += raw_ * dt;
		aheadTime_ += dt;
		for (size_t i = traceCount_ > TraceCapacity ? traceCount_ - TraceCapacity : 0; i < traceCount_; ++i) {
			TraceEntry &e = trace_[i % TraceCapacity];
			if (!e.measured && now >= e.at + TraceAfterSeconds) { e.after = raw_; e.measured = true; }
		}
		if (!enabled || ahead_ < HoldThresholdFrames || now < nextHoldAt_) return false;
		nextHoldAt_ = now + (ahead_ >= 2.0 ? FastCooldownSeconds : CooldownSeconds);
		credit_ += 1.0;
		trace_[traceCount_ % TraceCapacity] = {now, raw_, LocalDepth(), peer_, 0.0, false};
		++traceCount_;
		++holds_;
		return true;
	}
	struct TraceEntry {
		double at = 0.0, before = 0.0, localDepth = 0.0, peerDepth = 0.0, after = 0.0;
		bool measured = false;
	};
	// Oldest first: each hold's gap when taken and TraceAfterSeconds later.
	std::vector<TraceEntry> Trace() const {
		std::vector<TraceEntry> out;
		for (size_t i = traceCount_ > TraceCapacity ? traceCount_ - TraceCapacity : 0; i < traceCount_; ++i)
			out.push_back(trace_[i % TraceCapacity]);
		return out;
	}
	uint64_t Holds() const { return holds_; }
	double Ahead() const { return raw_; }
	double AheadMax() const { return aheadMax_; }
	double AheadAverage() const { return aheadTime_ > 0.0 ? aheadSum_ / aheadTime_ : 0.0; }
private:
	bool hasLocal_ = false;
	double local_ = 0.0, peer_ = 0.0, ahead_ = 0.0, raw_ = 0.0, credit_ = 0.0;
	double lastAt_ = 0.0, liveSince_ = 0.0, nextHoldAt_ = 0.0, lastCorrectionAt_ = 0.0;
	double aheadMax_ = -100.0, aheadSum_ = 0.0, aheadTime_ = 0.0;
	uint64_t holds_ = 0;
	std::array<TraceEntry, TraceCapacity> trace_{};
	size_t traceCount_ = 0;
};

// Smoothed rollback depth for D6b, sent beside PaceReport. Same size, own tag:
// a build without it rejects the tag and keeps reading PaceReports.
struct DepthReport {
	static constexpr size_t BYTES = 24;
	using Packet = std::array<uint8_t, BYTES>;
	uint32_t sequence = 0;
	uint16_t depthX100 = 0;  // 0..3000
	bool Encode(Packet *out) const {
		if (!out || depthX100 > 3000) return false;
		Packet packet{};
		packet[0] = 'T'; packet[1] = '6'; packet[2] = 'D'; packet[3] = 'P';
		packet[4] = 1;
		WriteWord(packet.data() + 8, sequence);
		packet[12] = uint8_t(depthX100 & 0xFF); packet[13] = uint8_t(depthX100 >> 8);
		*out = packet; return true;
	}
	static bool Decode(const uint8_t *bytes, size_t size, DepthReport *out) {
		if (!bytes || !out || size != BYTES || bytes[0] != 'T' || bytes[1] != '6' || bytes[2] != 'D' || bytes[3] != 'P' || bytes[4] != 1) return false;
		for (size_t i = 5; i < 8; ++i) if (bytes[i]) return false;
		for (size_t i = 14; i < BYTES; ++i) if (bytes[i]) return false;
		DepthReport report;
		report.sequence = ReadWord(bytes + 8);
		report.depthX100 = uint16_t(bytes[12] | (bytes[13] << 8));
		if (report.depthX100 > 3000) return false;
		*out = report; return true;
	}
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
