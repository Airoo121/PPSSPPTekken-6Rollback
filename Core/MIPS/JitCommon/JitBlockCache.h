// Copyright (c) 2012- PPSSPP Project / Dolphin Project.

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

#include <cstdint>
#include <map>
#include <unordered_map>
#include <vector>
#include <string>

#include "ppsspp_config.h"
#include "Common/CommonTypes.h"
#include "Common/CodeBlock.h"
#include "Core/MIPS/MIPS.h"
#include "Core/MemMap.h"

// Can probably reduce to 2 now that block continuation is gone.
const int MAX_JIT_BLOCK_EXITS = 4;

constexpr bool JIT_USE_COMPILEDHASH = true;

struct BlockCacheStats {
	int numBlocks;
	float avgBloat;  // In code bytes, not instructions!
	float minBloat;
	u32 minBloatBlock;
	float maxBloat;
	u32 maxBloatBlock;
};

enum class DestroyType {
	DESTROY,
	INVALIDATE,
	// Skips jit unlink, since it'll be poisoned anyway.
	CLEAR,
};

// We should be careful not to access these block structures during runtime as they are large.
// Fine to mess with them at block compile time though.
struct JitBlock {
	bool ContainsAddress(u32 address) const;
	void DoIntegrityCheck(u32 emAddress, int blockNum, const char *reason) const;

	const u8 *checkedEntry;  // const, we have to translate to writable.
	const u8 *normalEntry;

	u8 *exitPtrs[MAX_JIT_BLOCK_EXITS];      // to be able to rewrite the exit jump
	u32 exitAddress[MAX_JIT_BLOCK_EXITS];   // 0xFFFFFFFF == unknown
	u32 sentinel;

	u32 originalAddress;
	MIPSOpcode originalFirstOpcode; //to be able to restore

	uint64_t compiledHash;

	u32 codeSize;      // in bytes, so it doesn't fit in a u16 for a long block
	u16 originalSize;  // in instructions, bounded by MAX_BLOCK_INSTRUCTIONS
	u16 blockNum;

	bool invalid;
	bool linkStatus[MAX_JIT_BLOCK_EXITS];
};

typedef void (*CompiledCode)();

struct JitBlockDebugInfo {
	uint32_t originalAddress;
	std::vector<std::string> origDisasm;
	std::vector<std::string> irDisasm;  // if any
	std::vector<std::string> targetDisasm;
};

struct JitBlockProfileStats {
	int64_t executions;
	int64_t totalNanos;
};

// Only used for debugging, so keeping it tight is not that important.
struct JitBlockMeta {
	bool valid;
	uint32_t addr;
	uint32_t sizeInBytes;
};

class JitBlockCacheDebugInterface {
public:
	virtual int GetNumBlocks() const = 0;
	virtual int GetBlockNumberFromStartAddress(u32 em_address) const = 0;
	virtual JitBlockDebugInfo GetBlockDebugInfo(int blockNum) const = 0; // Expensive
	virtual JitBlockMeta GetBlockMeta(int blockNum) const = 0;
	virtual JitBlockProfileStats GetBlockProfileStats(int blockNum) const = 0;
	virtual void ComputeStats(BlockCacheStats &bcStats) const = 0;
	virtual bool IsValidBlock(int blockNum) const = 0;
	virtual bool SupportsProfiling() const { return false; }

	virtual ~JitBlockCacheDebugInterface() {}
};

class JitBlockCache : public JitBlockCacheDebugInterface {
public:
	JitBlockCache(MIPSState *mipsState, CodeBlockCommon *codeBlock);
	~JitBlockCache();

	int AllocateBlock(u32 emAddress);
	void FinalizeBlock(int block_num, bool block_link);
	void SetRollbackSource(int block_num, std::vector<Memory::InstructionRead> reads, u32 policy);
	// Recheck every recorded compiler instruction read after a complete load.
	// During a kept-code rollback restore (Core/RollbackRestoreSkip.h), blocks
	// wholly inside untouched RAM keep their tag and proof.
	int RestoreRollbackSources(u32 policy);
	// v1.0.6: after a merged rollback restore kept 16 KiB blocks that differed
	// only by emuhack words (marks == 2): true if each such word is the tag of a
	// valid block whose original first instruction equals the checkpoint's word
	// there, and their number equals emuhackDiffs.
	bool VerifyKeptRollbackTags(const uint8_t *root, const uint8_t *guest, const uint8_t *marks, size_t bytes, size_t emuhackDiffs) const;
	std::pair<int, int> LastRollbackRetention() const { return {lastRollbackRetained_, lastRollbackCandidates_}; }
	std::pair<int, int> LastRollbackRawSourceProofs() const { return {lastRollbackRawMatches_, lastRollbackRawCandidates_}; }

	void Clear();
	void Init();
	void Shutdown();
	void Reset();

	bool IsFull() const;
	void ComputeStats(BlockCacheStats &bcStats) const override;

	// Code Cache
	JitBlock *GetBlock(int no) { return &blocks_[no]; }
	const JitBlock *GetBlock(int no) const { return &blocks_[no]; }

	// Fast way to get a block. Only works on the first source-cpu instruction of a block.
	int GetBlockNumberFromStartAddress(u32 em_address) const override;

	// slower, but can get numbers from within blocks, not just the first instruction.
	// WARNING! WILL NOT WORK WITH JIT INLINING ENABLED (not yet a feature but will be soon)
	// Returns a list of block numbers - only one block can start at a particular address, but they CAN overlap.
	// This one is slow so should only be used for one-shots from the debugger UI, not for anything during runtime.
	void GetBlockNumbersFromAddress(u32 em_address, std::vector<int> *block_numbers) const;
	// Similar to above, but only the first matching address.
	int GetBlockNumberFromAddress(u32 em_address) const;
	int GetBlockNumberFromEmuHackOp(MIPSOpcode inst, bool ignoreBad = false) const;

	u32 GetAddressFromBlockPtr(const u8 *ptr) const;

	MIPSOpcode GetOriginalFirstOp(int block_num) const;

	bool RangeMayHaveEmuHacks(u32 start, u32 end) const;

	// DOES NOT WORK CORRECTLY WITH JIT INLINING
	void InvalidateICache(u32 address, const u32 length);
	void InvalidateChangedBlocks();
	void DestroyBlock(int block_num, DestroyType type);

	// No jit operations may be run between these calls.
	// Meant to be used to make memory safe for savestates, memcpy, etc.
	std::vector<u32> SaveAndClearEmuHackOps();
	void RestoreSavedEmuHackOps(const std::vector<u32> &saved);

	int GetNumBlocks() const override { return num_blocks_; }
	bool IsValidBlock(int blockNum) const override { return blockNum >= 0 && blockNum < num_blocks_ && !blocks_[blockNum].invalid; }
	JitBlockMeta GetBlockMeta(int blockNum) const override {
		JitBlockMeta meta{};
		if (IsValidBlock(blockNum)) {
			meta.valid = true;
			meta.addr = blocks_[blockNum].originalAddress;
			meta.sizeInBytes = blocks_[blockNum].originalSize;
		}
		return meta;
	}
	JitBlockProfileStats GetBlockProfileStats(int blockNum) const override {
		return JitBlockProfileStats{};
	}

	static int GetBlockExitSize();

	void StripEmuHackOpsInBuffer(u8 *ram, size_t ramBytes) const;
	// v1.0.7: the same, only for blocks starting in the RAM byte ranges
	// [first, second), sorted. A partial checkpoint strips only what it copied;
	// the rest of its buffer was stripped when copied and has not changed since.
	void StripEmuHackOpsInBuffer(u8 *ram, size_t ramBytes, const std::vector<std::pair<size_t, size_t>> &ranges) const;

	JitBlockDebugInfo GetBlockDebugInfo(int blockNum) const override;

	enum {
		MAX_BLOCK_INSTRUCTIONS = 0x4000,
	};

private:
	void LinkBlockExits(int i);
	void LinkBlock(int i);
	void UnlinkBlock(int i);

	void AddBlockMap(int block_num);
	void RemoveBlockMap(int block_num);

	MIPSOpcode GetEmuHackOpForBlock(int block_num) const;

	struct RollbackSource {
		std::vector<Memory::InstructionRead> reads;
		std::vector<u32_le> rawWords;
		u32 policy = 0;
		// Lowest and highest instruction address read (v1.0.6 kept-code restore).
		u32 readLo = 0xFFFFFFFF, readHi = 0;
	};
	std::vector<RollbackSource> rollbackSources_;
	// R3: O(2048 B) summary of which 16 KiB RAM blocks hold compiled JIT code + 4-bit bitmask of compiled policies.
	std::array<uint8_t, 2048> codeBlockMarks_{};
	u8 codeBlockPolicyMask_ = 0;
	int lastRollbackRetained_ = 0, lastRollbackCandidates_ = 0;
	int lastRollbackRawMatches_ = 0, lastRollbackRawCandidates_ = 0;
	int num_blocks_ = 0;
	CodeBlockCommon *codeBlock_;
	JitBlock *blocks_ = nullptr;
	std::unordered_multimap<u32, int> links_to_;
	std::map<std::pair<u32,u32>, u32> block_map_; // (end_addr, start_addr) -> number
	u32 maxBlockBytes_ = 0;  // longest block added to block_map_ since the last Clear (range strip margin)

	enum {
		JITBLOCK_RANGE_SCRATCH = 0,
		JITBLOCK_RANGE_RAMBOTTOM = 1,
		JITBLOCK_RANGE_RAMTOP = 2,
		JITBLOCK_RANGE_COUNT = 3,
	};
	std::pair<u32, u32> blockMemRanges_[JITBLOCK_RANGE_COUNT];

	enum {
		// Where does this number come from?
		MAX_NUM_BLOCKS = 65536 * 4
	};
};
